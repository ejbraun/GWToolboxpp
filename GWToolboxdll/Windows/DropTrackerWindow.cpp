#include "stdafx.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/Managers/GameThreadMgr.h>

#include <GWToolbox.h>
#include <Timer.h>
#include <Utils/GuiUtils.h>
#include <ImGuiAddons.h>
#include <Windows/DropTrackerWindow.h>
#include <Modules/ItemDrops.h>
#include <atomic>
#include <list>
#include <memory>
#include <map>
#include <fstream>
#include <unordered_map>
#include <Modules/Resources.h>

#include "Utils/TextUtils.h"
#include "Utils/TextUtils_Time.h"


namespace {
    using GroupMode = ItemDrops::GroupMode;

    GroupMode current_group_mode = GroupMode::None;
    const char* group_mode_names[] = {"None", "Item Name", "Map", "Rarity", "Type", "Weapon"};
    DropTrackerWindow::Settings settings;

    // Uniform view over a drop row, whether it's a live in-memory PendingDrop (recent window) or a row
    // parsed back out of the session CSV (older, already trimmed from memory). icon is null for
    // disk-sourced rows — the original GW::Item is long gone, so there's nothing to look an icon up from.
    struct DisplayRow {
        time_t system_time = 0;
        GwTexture icon = nullptr;
        std::wstring item_name;
        GW::Constants::MapID map_id = GW::Constants::MapID::None;
        uint32_t quantity = 0;
        uint32_t value = 0;
        GW::Constants::ItemType type = GW::Constants::ItemType::Unknown;
        GW::Constants::Rarity rarity = GW::Constants::Rarity::Unknown;
        GW::Constants::DamageType damage_type = GW::Constants::DamageType::None;
        uint16_t min_damage = 0;
        uint16_t max_damage = 0;
        GW::Constants::AttributeByte requirement_attribute = GW::Constants::AttributeByte::None;
        uint8_t requirement_value = 0;
    };

    // Called only for rows an ImGuiListClipper actually draws (see DrawDefaultTable) - GetIcon() does a
    // cache lookup/fetch, so this keeps that scoped to what's visible rather than the whole window.
    DisplayRow ToDisplayRow(ItemDrops::PendingDrop* drop)
    {
        return {
            drop->system_time, drop->GetIcon(), drop->GetItemName()->wstring(), drop->map_id,
            drop->quantity, drop->value, drop->type, drop->rarity, drop->damage_type,
            drop->min_damage, drop->max_damage, drop->requirement_attribute, drop->requirement_value
        };
    }

    // Per-key-type overloads instead of a GroupMode switch: each tally dimension now uses its native
    // game identifier as the key (see ItemDrops::GetTallyBy*), so there's no single "key" type to
    // switch on any more. LabelFor turns a key into its display text. Each tally indexes its own
    // CSV row numbers, so drill-down needs no second name decode or group comparison.
    std::string LabelFor(const std::string& key) { return key.empty() ? "(Unknown)" : key; }
    std::string LabelFor(GW::Constants::MapID key) { auto name = Resources::GetMapName(key)->string(); return name.empty() ? "(Unknown)" : name; }
    std::string LabelFor(GW::Constants::Rarity key) { return GW::Items::GetRarityName(key); }
    std::string LabelFor(GW::Constants::ItemType key) { return GW::Items::GetItemTypeName(key); }
    std::string LabelFor(const ItemDrops::WeaponKey& key) { return ItemDrops::WeaponCategoryName(key.type, key.damage_type); }

    // RFC4180-ish: only ItemName is ever quoted (TextUtils::SanitizeForCSV), but a generic quote-aware
    // splitter handles that without needing to know which column it is.
    std::vector<std::wstring> SplitCsvLine(const std::wstring& line)
    {
        std::vector<std::wstring> cols;
        std::wstring cur;
        bool in_quotes = false;
        for (size_t i = 0; i < line.size(); ++i) {
            const wchar_t c = line[i];
            if (in_quotes) {
                if (c == L'"') {
                    if (i + 1 < line.size() && line[i + 1] == L'"') {
                        cur += L'"';
                        ++i;
                    }
                    else {
                        in_quotes = false;
                    }
                }
                else {
                    cur += c;
                }
            }
            else if (c == L'"') {
                in_quotes = true;
            }
            else if (c == L',') {
                cols.push_back(std::move(cur));
                cur.clear();
            }
            else {
                cur += c;
            }
        }
        cols.push_back(std::move(cur));
        return cols;
    }

    // Column order per ItemDrops::PendingDrop::GetCSVHeader():
    // SystemTime,InstanceTime,Map,ItemName,Quantity,Value,ItemType,Rarity,DamageType,MinDamage,MaxDamage,
    // RequirementAttribute,RequirementValue,PlayerCount,HeroCount,HenchmanCount,HardMode,ModelFileID
    bool ParseCsvRow(const std::wstring& line, DisplayRow& out)
    {
        const auto cols = SplitCsvLine(line);
        if (cols.size() < 13) {
            return false;
        }
        try {
            out.system_time = static_cast<time_t>(std::stoll(cols[0]));
            out.map_id = static_cast<GW::Constants::MapID>(std::stoul(cols[2]));
            out.item_name = cols[3];
            out.quantity = static_cast<uint32_t>(std::stoul(cols[4]));
            out.value = static_cast<uint32_t>(std::stoul(cols[5]));
            out.type = static_cast<GW::Constants::ItemType>(std::stoul(cols[6]));
            out.rarity = static_cast<GW::Constants::Rarity>(std::stoul(cols[7]));
            out.damage_type = static_cast<GW::Constants::DamageType>(std::stoul(cols[8]));
            out.min_damage = static_cast<uint16_t>(std::stoul(cols[9]));
            out.max_damage = static_cast<uint16_t>(std::stoul(cols[10]));
            out.requirement_attribute = static_cast<GW::Constants::AttributeByte>(std::stoul(cols[11]));
            out.requirement_value = static_cast<uint8_t>(std::stoul(cols[12]));
        }
        catch (const std::exception&) {
            return false; // malformed/partial line (e.g. a write caught mid-flush); skip it
        }
        return true;
    }

    constexpr size_t page_size = 64;
    constexpr size_t max_pages = 64;
    constexpr size_t max_requests = 16;
    using PageKey = std::pair<GroupMode, size_t>; // Within one grouping each CSV row belongs to exactly one group.

    struct Page {
        PageKey key;
        std::vector<DisplayRow> rows;
    };

    // Only the worker touches stream offsets. A new session gets a new index even if a read is still running.
    struct CsvIndex {
        std::vector<std::streamoff> offsets;
        std::streamoff next = 0;

        bool Extend(const std::filesystem::path& path, const size_t count)
        {
            if (offsets.size() >= count) return true;
            std::ifstream file(path, std::ios::binary);
            file.seekg(next);
            auto position = next;
            // SanitizeForCSV flattens embedded newlines. Index physical records without decoding item names.
            char block[16384];
            while (offsets.size() < count) {
                file.read(block, sizeof(block));
                if (!file.gcount() || file.bad()) return false;
                const std::string_view bytes(block, static_cast<size_t>(file.gcount()));
                for (auto end = bytes.find('\n'); end != bytes.npos; end = bytes.find('\n', end + 1)) {
                    if (next) offsets.push_back(next); // skip the header
                    next = position + end + 1;
                    if (offsets.size() == count) break;
                }
                position += file.gcount();
            }
            return true;
        }
    };

    struct PageRequest {
        PageKey key;
        std::vector<size_t> ordinals;
        std::shared_ptr<const Page> previous;
        std::shared_ptr<Page> result;
    };

    struct ReadBatch {
        std::shared_ptr<CsvIndex> index;
        std::vector<PageRequest> requests;
        std::atomic_bool done = false;
        bool success = false;

        bool Read(const std::filesystem::path& path, const size_t count)
        {
            std::wifstream file(path, std::ios::binary);
            if (!file || !index->Extend(path, count)) return false;
            std::wstring line;
            auto complete = true;
            for (auto& request : requests) {
                auto page = std::make_shared<Page>();
                page->key = request.key;
                if (request.previous) page->rows = request.previous->rows;
                page->rows.reserve(page_size);
                size_t next_row = SIZE_MAX;
                for (const auto ordinal : request.ordinals) {
                    if (ordinal >= index->offsets.size()) return false;
                    if (ordinal != next_row) file.seekg(index->offsets[ordinal]);
                    if (!std::getline(file, line) || !ParseCsvRow(line, page->rows.emplace_back())) {
                        file.clear();
                        page.reset();
                        complete = false;
                        break;
                    }
                    next_row = ordinal + 1;
                }
                request.result = std::move(page);
            }
            return complete;
        }
    };

    // Individual rows for expandable groups come from the durable session CSV even after drop_history
    // trims them. Only publish complete pages, since the tally can lead the CSV writer.
    struct Drilldown {
        uint64_t session = 0;
        size_t committed = 0;
        uint64_t retry_at = 0;
        uint64_t reads = 0;
        uint64_t failures = 0;
        std::shared_ptr<CsvIndex> index;
        std::shared_ptr<ReadBatch> pending;
        std::vector<PageRequest> requests;
        std::list<std::shared_ptr<Page>> pages;

        void Begin(const ItemDrops::CsvStats& csv)
        {
            if (session != csv.session) {
                *this = {};
                session = csv.session;
            }
            committed = csv.committed_rows;
            if (!pending || !pending->done.load()) return;
            for (auto& request : pending->requests) {
                if (!request.result) continue;
                if (request.previous) std::erase(pages, request.previous);
                pages.push_front(std::move(request.result));
                if (pages.size() > max_pages) pages.pop_back();
            }
            if (!pending->success) {
                ++failures;
                retry_at = GetTickCount64() + 5000;
            }
            pending.reset();
        }

        size_t Count(const ItemDrops::DropTally& tally) const
        {
            const auto& rows = tally.csv_rows;
            if (rows.empty() || rows.back() < committed) return rows.size();
            return static_cast<size_t>(std::lower_bound(rows.begin(), rows.end(), committed) - rows.begin());
        }

        const Page* Find(const GroupMode mode, const std::vector<size_t>& rows, const size_t base, const size_t count)
        {
            const PageKey key{mode, rows[base]};
            const auto found = std::ranges::find_if(pages, [&](const auto& page) { return page->key == key; });
            const auto hit = found != pages.end();
            if (hit && found != pages.begin()) pages.splice(pages.begin(), pages, found);
            const auto cached = hit ? pages.front()->rows.size() : 0;
            const auto needed = std::min(page_size, count - base);
            if (cached < needed && !pending && requests.size() < max_requests && GetTickCount64() >= retry_at) {
                auto& request = requests.emplace_back();
                request.key = key;
                if (hit) request.previous = pages.front();
                request.ordinals.assign(rows.begin() + base + cached, rows.begin() + base + needed);
            }
            return hit ? pages.front().get() : nullptr;
        }

        void Submit()
        {
            if (requests.empty()) return;
            const auto path = ItemDrops::Instance().GetSessionCsvPath();
            if (path.empty()) {
                requests.clear();
                return;
            }
            if (!index) index = std::make_shared<CsvIndex>();
            pending = std::make_shared<ReadBatch>();
            pending->index = index;
            pending->requests.swap(requests);
            ++reads;
            Resources::EnqueueWorkerTask([batch = pending, path, count = committed] {
                batch->success = batch->Read(path, count);
                batch->done.store(true);
            });
        }
    };
    Drilldown drilldown;

    void DrawItemIcon(const DisplayRow& row)
    {
        if (settings.icon_size > 0 && row.icon) {
            ImGui::Image((ImTextureID)(intptr_t)*row.icon, ImVec2(settings.icon_size, settings.icon_size));
        }
    }

    void DrawItemNameCell(const DisplayRow& drop)
    {
        ImGui::TextColoredUnformatted(GW::Items::GetRarityColor(drop.rarity), TextUtils::WStringToString(drop.item_name).c_str());
    }

    // Takes the live PendingDrop list (not pre-converted DisplayRows) so ToDisplayRow - and the icon
    // fetch/cache lookup inside it - only runs for rows the clipper actually decides to draw, instead
    // of for the whole (up to ~2000-entry) rolling window every frame regardless of scroll position.
    void DrawDefaultTable(const std::vector<ItemDrops::PendingDrop*>& drops)
    {
        if (ImGui::BeginTable("drops_table", 8, ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Icon", ImGuiTableColumnFlags_WidthFixed, 30.0f);
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 70.0f);
            ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 60.0f);
            ImGui::TableSetupColumn("Rarity", ImGuiTableColumnFlags_WidthFixed, 50.0f);
            ImGui::TableSetupColumn("Qty", ImGuiTableColumnFlags_WidthFixed, 30.0f);
            ImGui::TableSetupColumn("Value(Gold)", ImGuiTableColumnFlags_WidthFixed, 40.0f);
            ImGui::TableSetupColumn("Map", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(drops.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const DisplayRow drop = ToDisplayRow(drops[i]);

                    std::tm tm_buf = TextUtils::Time::SafeLocaltime(drop.system_time);
                    char time_str[32];
                    std::strftime(time_str, sizeof(time_str), "%H:%M:%S", &tm_buf);

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();

                    DrawItemIcon(drop);

                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(time_str);
                    ImGui::TableNextColumn();

                    DrawItemNameCell(drop);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(GW::Items::GetItemTypeName(drop.type));
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(GW::Items::GetRarityName(drop.rarity));
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", drop.quantity);
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", drop.value);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(Resources::GetMapName(drop.map_id)->string().c_str());
                }
            }
            clipper.End();
            ImGui::EndTable();
        }
    }

    void DrawGroupRows(const GroupMode mode, const ItemDrops::DropTally& totals)
    {
        const auto count = drilldown.Count(totals);
        const auto weapon = mode == GroupMode::Weapon;
        const auto height = ImGui::GetTextLineHeight() + (weapon ? 0.f : ImGui::GetTextLineHeightWithSpacing());
        const Page* page = nullptr;
        size_t current_page = SIZE_MAX;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(count));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                // The clipper measures the first row even for groups entirely outside the viewport.
                if (!ImGui::IsRectVisible({1.f, height})) {
                    ImGui::Dummy({1.f, height});
                    continue;
                }
                const auto offset = i % page_size;
                const auto base = i - offset;
                if (current_page != base) {
                    current_page = base;
                    page = drilldown.Find(mode, totals.csv_rows, base, count);
                }
                if (!page || offset >= page->rows.size()) {
                    ImGui::TextDisabled(GetTickCount64() < drilldown.retry_at ? "CSV read failed, retrying..." : "Loading...");
                    if (!weapon) ImGui::TextUnformatted(" ");
                    continue;
                }
                const auto& drop = page->rows[offset];
                ImGui::PushID(i);
                if (!weapon) {
                    const auto time = TextUtils::Time::SafeLocaltime(drop.system_time);
                    char time_str[32];
                    std::strftime(time_str, sizeof(time_str), "%H:%M:%S", &time);
                    if (mode == GroupMode::ItemName) DrawItemIcon(drop);
                    ImGui::TextUnformatted(time_str);
                }
                DrawItemNameCell(drop);
                ImGui::TableNextColumn();
                ImGui::Text("%d", drop.quantity);
                ImGui::TableNextColumn();
                if (weapon) {
                    if (drop.min_damage > 0 && drop.max_damage > 0) ImGui::Text("%d-%d", drop.min_damage, drop.max_damage);
                    ImGui::TableNextColumn();
                    if (drop.requirement_attribute != GW::Constants::AttributeByte::None) {
                        ImGui::Text("%d %s", drop.requirement_value, GW::Items::GetAttributeName(drop.requirement_attribute));
                    }
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", drop.quantity);
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", drop.value);
                }
                ImGui::PopID();
            }
        }
        clipper.End();
    }

    template <typename Key>
    void DrawDefaultGroupTable(GroupMode mode, const std::unordered_map<Key, ItemDrops::DropTally>& tally)
    {
        if (ImGui::BeginTable("grouped_table", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn(group_mode_names[static_cast<int>(mode)], ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 60.0f);
            ImGui::TableSetupColumn("Total Qty", ImGuiTableColumnFlags_WidthFixed, 70.0f);
            ImGui::TableHeadersRow();

            int group_idx = 0;
            for (const auto& [key, totals] : tally) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();

                // Use the index as the ID, not the string content
                ImGui::PushID(group_idx++);

                const std::string label = LabelFor(key);
                bool open = ImGui::TreeNodeEx("##tree", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str());

                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(totals.count));
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(totals.quantity));

                if (open) {
                    DrawGroupRows(mode, totals);
                    ImGui::TreePop();
                }

                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    void DrawWeaponsTable(GroupMode mode, const std::unordered_map<ItemDrops::WeaponKey, ItemDrops::DropTally, ItemDrops::WeaponKeyHash>& tally)
    {
        if (ImGui::BeginTable("grouped_table", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Weapon Type", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 50.0f);
            ImGui::TableSetupColumn("Damage Range", ImGuiTableColumnFlags_WidthFixed, 100.0f);
            ImGui::TableSetupColumn("Requirement", ImGuiTableColumnFlags_WidthFixed, 120.0f);
            ImGui::TableSetupColumn("Total Qty", ImGuiTableColumnFlags_WidthFixed, 70.0f);
            ImGui::TableSetupColumn("Avg Value", ImGuiTableColumnFlags_WidthFixed, 70.0f);
            ImGui::TableHeadersRow();

            int group_idx = 0;
            for (const auto& [key, totals] : tally) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();

                ImGui::PushID(group_idx++);
                const std::string label = LabelFor(key);
                bool open = ImGui::TreeNodeEx("##tree", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str());

                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(totals.count));

                // Damage range / requirement come straight from the running tally now - correct whether
                // this row is expanded or not, no disk read needed just to show the summary.
                ImGui::TableNextColumn();
                if (totals.min_damage != UINT16_MAX && totals.max_damage > 0) {
                    ImGui::Text("%d-%d", totals.min_damage, totals.max_damage);
                }
                else {
                    ImGui::TextUnformatted("-");
                }

                ImGui::TableNextColumn();
                if (!totals.requirements.empty()) {
                    const std::string req_text = TextUtils::Join(std::vector(totals.requirements.begin(), totals.requirements.end()), ", ");
                    ImGui::TextUnformatted(req_text.c_str());
                }
                else {
                    ImGui::TextUnformatted("-");
                }

                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(totals.quantity));

                ImGui::TableNextColumn();
                ImGui::Text("%lld", totals.count ? totals.gold_value / static_cast<int64_t>(totals.count) : 0);

                // The individual rows are still only needed (and only read from disk) when expanded.
                if (open) {
                    DrawGroupRows(mode, totals);
                    ImGui::TreePop();
                }

                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

}

void DropTrackerWindow::Draw(IDirect3DDevice9*)
{
    if (!visible) {
        return;
    }
    ImGui::SetNextWindowCenter(ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(600, 400), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(Name(), GetVisiblePtr(), GetWinFlags())) {
        auto& recent_drops = ItemDrops::Instance().GetDropHistory(); // rolling window; full session is in the tallies + on-disk CSV

        if (!ItemDrops::Instance().IsTrackingEnabled()) {
            ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.0f, 1.0f), "Drop tracking is disabled. Enable it in Item Settings to use this.");
            ImGui::Separator();
        }

        if (ImGui::Button("Clear")) {
            ItemDrops::Instance().ClearDropHistory();
        }
        const auto csv = ItemDrops::Instance().GetCsvStats();
        drilldown.Begin(csv);
        ImGui::SameLine();
        if (ImGui::Button("Save to disk")) {
            std::filesystem::path filename = "drops.csv";
            filename = Resources::GetPath(filename);
            Resources::SaveFileDialog([](const char* chosen_path) {
                if (chosen_path) {
                    Resources::EnqueueMainTask([path = std::string(chosen_path)] {
                        ItemDrops::Instance().AddPendingExport(path);
                    });
                }
            }, "csv", filename.string().c_str());
        }
        ImGui::SameLine();
        ImGui::Text("Total drops: %llu", static_cast<unsigned long long>(ItemDrops::Instance().GetSessionDropCount()));
        ImGui::SameLine();
        ImGui::Text("Group By:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##GroupByCombo", reinterpret_cast<int*>(&current_group_mode), group_mode_names, IM_ARRAYSIZE(group_mode_names));
        ImGui::SameLine();
        ImGui::Text("Total Gold Value:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.0f, 1.0f), "%d", ItemDrops::Instance().GetTotalGoldValue());

        if (GWToolbox::IsProfilingEnabled()) {
            ImGui::TextDisabled("CSV: %llu writer jobs (%llu failed), %llu page batches (%llu failed)",
                                csv.write_jobs, csv.write_failures, drilldown.reads, drilldown.failures);
        }
        ImGui::Separator();

        if (current_group_mode == GroupMode::None) {
            DrawDefaultTable(recent_drops);
        }
        else {
            switch (current_group_mode) {
                case GroupMode::ItemName:
                    DrawDefaultGroupTable(current_group_mode, ItemDrops::Instance().GetTallyByItemName());
                    break;
                case GroupMode::Map:
                    DrawDefaultGroupTable(current_group_mode, ItemDrops::Instance().GetTallyByMap());
                    break;
                case GroupMode::Rarity:
                    DrawDefaultGroupTable(current_group_mode, ItemDrops::Instance().GetTallyByRarity());
                    break;
                case GroupMode::Type:
                    DrawDefaultGroupTable(current_group_mode, ItemDrops::Instance().GetTallyByType());
                    break;
                case GroupMode::Weapon:
                    DrawWeaponsTable(current_group_mode, ItemDrops::Instance().GetTallyByWeapon());
                    break;
                default:
                    break;
            }
        }
        drilldown.Submit();
    }
    ImGui::End();
}

void DropTrackerWindow::Terminate()
{
    drilldown = {};
    ToolboxWindow::Terminate();
}

void DropTrackerWindow::DrawSettingsInternal() {
    ImGui::DragFloat("Item Icon Size", &settings.icon_size, 16, 0, 64);
}

void DropTrackerWindow::Initialize()
{
    ToolboxWindow::Initialize();
    SettingsRegistry::Register(this, settings);
}

void DropTrackerWindow::LoadSettings(SettingsDoc& doc, ToolboxIni* legacy)
{
    ToolboxWindow::LoadSettings(doc, legacy);
    doc.GetStruct(Name(), settings);
}

void DropTrackerWindow::SaveSettings(SettingsDoc& doc)
{
    ToolboxWindow::SaveSettings(doc);
    doc.SetStruct(Name(), settings);
}
