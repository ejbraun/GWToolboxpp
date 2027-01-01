#include <algorithm>
#include <array>
#include <bitset>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Windows.h>
#include <Keys.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Camera.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/GameEntities/Attribute.h>
#include <Action.h>
#include <CharacteristicIO.h>
#include <CharacteristicImpls.h>
#include <ConditionImpls.h>
#include <InstanceInfo.h>
#include <QuestInfo.h>
#include <ScriptVariables.h>

namespace {
    constexpr int currentVersion = 11;
    GW::AgentLiving player{}, enemy{}, other{};
    GW::AgentLiving* target = nullptr;
    GW::Array<GW::Agent*> agents;
    GW::PartyInfo party{};
    GW::Skill skill{};
    GW::Skillbar bar{};
    GW::Array<GW::Skillbar> bars;
    GW::Array<GW::Buff> buffs;
    GW::Effect effect{};
    GW::Camera camera{};
    GW::Quest quest{};
    GW::Bag bag{};
    GW::MapAgent mapAgent{};
    struct { int morale = 100; } world;
    uint32_t changed = 0, forbidden = 0, scans = 0, players = 0, names = 0;
    bool pending = false, hasSkill = true, hasQuest = true, hasCamera = true;
    std::array<short, 256> keysDown{};
    constexpr int ImGuiMod_Ctrl = 1, ImGuiMod_Alt = 2, ImGuiMod_Shift = 4;
    int TestKeyState(int k) { return k == 'H' ? 0x8000 : 0; }
    std::string makeHotkeyDescription(Hotkey) { return {}; }

    template<class T>
    void Bind(GW::Array<T>& array, T* data, uint32_t size)
    {
        array.m_buffer = data;
        array.m_size = array.m_capacity = size;
    }
}

namespace ImGui { bool IsKeyDown(int) { return false; } }
namespace GW {
    void FatalAssert(const char*, const char*, unsigned, const char*) { std::abort(); }
    auto* GetWorldContext() { return &world; }
    uint32_t SkillbarSkill::GetRecharge() const { return 0; }
    SkillbarSkill* Skillbar::GetSkillById(Constants::SkillID id, size_t*) {
        for (auto& slot : skills) if (slot.skill_id == id) return &slot;
        return nullptr;
    }
    DWORD Effect::GetTimeRemaining() const { return 1000; }
    namespace GameThread { void Enqueue(auto f) { f(); } }
    namespace Agents {
        auto* GetControlledCharacter() { ++players; return &player; }
        auto* GetTargetAsAgentLiving() { return target; }
        auto* GetAgentArray() { ++scans; return &agents; }
        auto* GetMapAgentByID(uint32_t) { return &mapAgent; }
        Agent* GetAgentByID(uint32_t id) {
            for (auto* a : agents) if (a && a->agent_id == id) return a;
            return nullptr;
        }
        uint32_t GetAgentIdByLoginNumber(uint32_t n) { return n; }
        bool CanTargetAgent(const Agent* a) { return a && a->agent_id != forbidden; }
        bool ChangeTarget(uint32_t id) { changed = id; return true; }
    }
    namespace Chat { bool GetIsTyping() { return false; } }
    namespace PartyMgr {
        auto* GetPartyInfo() { return &party; }
        auto GetPartySize() { return party.GetPartySize(); }
        Attribute* GetAgentAttributes(uint32_t) { return nullptr; }
    }
    namespace Effects {
        Array<Effect>* GetAgentEffects(uint32_t) { return nullptr; }
        auto* GetPlayerBuffs() { return &buffs; }
        Effect* GetPlayerEffectBySkillId(Constants::SkillID id) { return id == effect.skill_id ? &effect : nullptr; }
    }
    namespace CameraMgr { Camera* GetCamera() { return hasCamera ? &camera : nullptr; } }
    namespace SkillbarMgr {
        Skill* GetSkillConstantData(Constants::SkillID) { return hasSkill ? &skill : nullptr; }
        auto* GetPlayerSkillbar() { return &bar; }
        auto* GetSkillbarArray() { return &bars; }
    }
    namespace Map {
        auto GetMapID() { return Constants::MapID::The_Underworld; }
        auto GetInstanceType() { return Constants::InstanceType::Explorable; }
        uint32_t GetInstanceTime() { return 10000; }
        uint32_t GetFoesToKill() { return 3; }
    }
    namespace Items { Bag* GetBag(Constants::Bag id) { return static_cast<uint32_t>(id) == bag.index ? &bag : nullptr; } }
    namespace QuestMgr { Quest* GetQuest(Constants::QuestID) { return hasQuest ? &quest : nullptr; } }
}
std::optional<bool> InstanceInfo::matchesAgentName(const GW::AgentLiving& a, std::string_view value) {
    ++names;
    if (pending && a.agent_id == enemy.agent_id) return std::nullopt;
    return a.agent_id == enemy.agent_id && value == "Benton";
}
std::string InstanceInfo::getDecodedAgentName(GW::AgentID id) { return id == 1 ? "Player" : ""; }
void InstanceInfo::initialize() { ++instanceId; }
bool InstanceInfo::canPopAgent() const { return true; }
std::optional<float> InstanceInfo::getInstanceProgress() const { return 0.5f; }
QuestStatus QuestInfo::getMissionObjectiveStatus(uint32_t) const { return QuestStatus::Completed; }
std::optional<QuestInfo::Quest> QuestInfo::getQuest(std::string_view name) const {
    if (name == "Quest") return Quest{"Quest", {}};
    return std::nullopt;
}
std::vector<QuestInfo::Objective> QuestInfo::listObjectives(GW::Constants::QuestID) const { return {{"Goal", false}}; }
std::vector<QuestInfo::Objective> QuestInfo::listMissionObjectives() const { return {{"Mission", true}}; }

#define GetAsyncKeyState TestKeyState
#include "Criteria.inc"
#undef GetAsyncKeyState

namespace GW::Map {
    struct MapInfo { bool GetIsPvP() const { return false; } } map;
    auto* GetMapInfo() { return &map; }
}
void logMessage(std::string_view, std::string_view) {}
std::string toString(ActionType) { return "Action"; }
struct ToolboxPlugin { void Update(float) {} };
struct SpeedrunScriptingTools : ToolboxPlugin {
    std::vector<Group> m_groups;
    std::vector<Script> m_scripts, m_currentScripts;
    bool terminating = false, isInLoadingScreen = false, runInOutposts = false, alwaysBlockHotkeyKeys = false;
    int framesSinceLoadingFinished = 1;
    Hotkey clearScriptsKey;
    std::unordered_set<Hotkey> disabledKeys;
    void clear();
    void Update(float);
    bool WndProc(UINT, WPARAM, LPARAM);
    void refreshDisabledKeys() {}
    bool triggerScripts(Trigger, std::function<bool(const Script&)> = [](const Script&) { return true; }, bool = true);
};
void QuestInfo::update() {}
#define GetKeyState(k) keysDown[k]
#include "Scheduler.inc"
#undef GetKeyState

namespace {
    int failures = 0;
    void Expect(bool ok, const std::string& label)
    {
        if (ok) return;
        ++failures;
        std::cerr << "FAIL " << label << '\n';
    }

    ConditionPtr ConditionFrom(const std::string& data)
    {
        InputStream stream{data + " \x7f"};
        return readCondition(stream);
    }

    void Replay()
    {
        const std::string encoded = "vtPoJo08dtXdtX9ho1mBhm3oZFFhXnFeWZnXmdrWDGXm3eZmJe0J_grr1Gqqqqqqq#zgNdUgHSqqSf#ygXKuuu7HvgHcWxUfygbbcWxUgbwg0gsWx9";
        const auto decoded = decodeString(std::string(encoded));
        InputStream stream{decoded.value()};
        int version = 0;
        stream >> version;
        Expect(version == 11 && stream.get() == 'S', "script header");
        auto script = deserializeScript(stream, version).value();
        Expect(script.enabled && script.trigger == Trigger::Hotkey && script.triggerData.hotkey == Hotkey{'H', 0}, "hotkey");
        Expect(script.conditions.size() == 1 && script.actions.size() == 1, "export layout");
        Expect(encodeString("11 " + serialize(script)) == encoded, "lossless script round trip");
        const auto& condition = script.conditions.front();
        player.primary = GW::Constants::ProfessionByte::Monk;
        Expect(!condition->check(), "Mesmer gate excludes Monk");
        player.primary = GW::Constants::ProfessionByte::Mesmer;
        Expect(condition->check(), "Mesmer gate");
        const auto run = [&](GW::AgentLiving* selected) {
            changed = 0;
            target = selected;
            auto& action = script.actions.front();
            action->initialAction();
            action->finalAction();
            return changed;
        };
        Expect(run(nullptr) == enemy.agent_id, "hostile alive at 1250");
        enemy.pos.x = 1251;
        Expect(!run(nullptr), "outside 1250");
        enemy.pos.x = 1249;
        enemy.effects = 0x10;
        Expect(!run(nullptr), "dead");
        enemy.effects = 0;
        enemy.allegiance = GW::Constants::Allegiance::Neutral;
        Expect(!run(nullptr), "neutral");
        enemy.allegiance = GW::Constants::Allegiance::Enemy;
        Expect(run(&other) != enemy.agent_id, "same model gate");
        auto crossModel = decoded.value();
        crossModel.replace(crossModel.find("A 5 3 1 1 1"), 11, "A 5 3 1 0 1");
        const auto alternate = encodeString(crossModel).value();
        InputStream alternateStream{decodeString(std::string(alternate)).value()};
        alternateStream >> version;
        Expect(alternateStream.get() == 'S', "alternate header");
        SpeedrunScriptingTools engine;
        engine.m_scripts.push_back(deserializeScript(alternateStream, version).value());
        Expect(engine.WndProc(WM_KEYDOWN, 'H', 0), "alternate hotkey");
        engine.Update(0);
        engine.Update(0);
        Expect(changed == enemy.agent_id, "cross-model rotation");
        std::cout << "Across models " << alternate << '\n';
        engine.clear();
        other.player_number = enemy.player_number;
        other.pos.x = 10;
        other.allegiance = enemy.allegiance;
        Expect(run(&other) == enemy.agent_id, "rotate to alternate");
        changed = 0;
        engine.m_scripts = {script};
        Expect(engine.WndProc(WM_KEYDOWN, 'H', 0), "original hotkey");
        engine.Update(0);
        engine.Update(0);
        Expect(changed == enemy.agent_id, "original hotkey through selection");
        engine.clear();

        auto rebound = script;
        rebound.triggerData.hotkey = {'J', ModKey_Control | ModKey_Shift};
        const auto exported = encodeString("11 " + serialize(rebound)).value();
        InputStream restored{decodeString(std::string(exported)).value()};
        restored >> version;
        Expect(restored.get() == 'S', "rebound script header");
        engine.m_scripts = {deserializeScript(restored, version).value()};
        Expect(engine.m_scripts.front().triggerData.hotkey == rebound.triggerData.hotkey, "persist replacement hotkey");
        Expect(!engine.WndProc(WM_KEYDOWN, 'H', 0), "old binding no longer fires");
        Expect(!engine.WndProc(WM_KEYDOWN, 'J', 0), "replacement requires its modifiers");
        keysDown[VK_CONTROL] = keysDown[VK_SHIFT] = -1;
        Expect(!engine.WndProc(WM_KEYDOWN, 'J', 1L << 30), "held key does not fire after rebinding");
        Expect(!engine.WndProc(WM_SYSKEYDOWN, 'J', 1L << 30), "held system key does not fire after rebinding");
        Expect(engine.WndProc(WM_KEYDOWN, 'J', 0), "replacement chord triggers after reload");
        keysDown.fill(0);
        engine.clear();

        enemy.effects = 0x800;
        Expect(run(&other) == enemy.agent_id, "rotation escapes a lone unhexed current target");
        enemy.effects = 0;
        forbidden = other.agent_id;
        Expect(run(nullptr) == enemy.agent_id, "skip ineligible target");
        forbidden = 0;
        target = &other;
        other.player_number = 99;
        other.hp = .5f;
        for (int sort = 0; sort < 8; ++sort) {
            InputStream spec{std::format("{} 0 0 0 X 11 4 0 \x05\x7f", sort)};
            ChangeTargetAction action(spec);
            changed = 0;
            action.initialAction();
            const uint32_t expected[]{2, 3, 2, 3, 2, 3, 2, 2};
            Expect(changed == expected[sort], std::format("sort {}", sort));
            action.finalAction();
        }
        enemy.effects = 0x400;
        InputStream prefer{"0 1 0 0 X 11 4 0 \x05\x7f"};
        ChangeTargetAction byId(prefer);
        byId.initialAction();
        Expect(changed == other.agent_id, "prefer non-hexed with agent ID sort");
        byId.finalAction();
        enemy.effects = 0;
        pending = true;
        changed = 0;
        InputStream nameFilter{"0 0 0 0 X 5 Benton < 0 \x05\x7f"};
        ChangeTargetAction delayed(nameFilter);
        delayed.initialAction();
        Expect(changed == 0 && delayed.checkCompletion() == ActionStatus::Running, "pending name");
        pending = false;
        Expect(delayed.checkCompletion() == ActionStatus::Complete && changed == enemy.agent_id, "resolved name");
        delayed.finalAction();
        changed = 0;
        enemy.pos.x = 1251;
        other.pos.x = 1500;
        InputStream distanceFilter{"0 0 0 0 X 11 4 0 \x05X 2 1250 3 \x05\x7f"};
        ChangeTargetAction entering(distanceFilter);
        entering.initialAction();
        Expect(changed == 0 && entering.checkCompletion() == ActionStatus::Running, "no initial match");
        enemy.pos.x = 1250;
        Expect(entering.checkCompletion() == ActionStatus::Complete && changed == enemy.agent_id, "new position on next scan");
        entering.finalAction();
        enemy.pos.x = 1250;
        target = &other;
    }


    void Characteristics()
    {
        std::unordered_set<CharacteristicType> checked;
        const auto test = [&](const std::string& payload, bool expected = true) {
            InputStream stream{payload + " \x7f"};
            const auto criterion = readCharacteristic(stream);
            if (!criterion) return Expect(false, payload);
            checked.insert(criterion->type());
            OutputStream output;
            criterion->serialize(output);
            InputStream copy{output.str() + "\x7f"};
            Expect(copy.get() == 'X', "characteristic header");
            const auto roundTrip = readCharacteristic(copy);
            Expect(criterion->check(enemy) == expected && roundTrip && roundTrip->check(enemy) == expected, "X " + payload);
        };
        test("0 1250 0 0 0");
        test("1 4 1200 -10 1300 -10 1300 10 1200 10 0");
        test("1 2 0 0 1 1 1", false);
        for (int op = 0; op < 6; ++op) {
            for (const int limit : {1249, 1250, 1251}) {
                const bool expected[]{1250 == limit, 1250 < limit, 1250 > limit, 1250 <= limit, 1250 >= limit, 1250 != limit};
                test(std::format("2 {} {}", limit, op), expected[op]);
            }
        }
        test("3 250 0");
        target = nullptr;
        test("3 250 1", false);
        target = &other;
        enemy.primary = GW::Constants::ProfessionByte::Mesmer;
        test("4 5 0 0");
        test("4 0 3 1");
        test("5 Benton < 0");
        test("6 100 0");
        enemy.velocity.x = 3;
        enemy.velocity.y = 4;
        test("7 5 0");
        enemy.max_hp = 200;
        enemy.hp_pips = -0.01f;
        test("8 -1 0");
        enemy.weapon_type = 10;
        test("9 9 0");
        test("10 42 0");
        test("11 4 0");
        test("11 0 1", false);
        test("11 1 1");
        test("11 3 0", false);
        enemy.login_number = 9;
        test("11 2 0", false);
        GW::PlayerPartyMember member{9, 0, 1};
        Bind(party.players, &member, 1);
        test("11 2 0");
        party.players.clear();
        enemy.login_number = 0;
        const uint32_t masks[]{0x80, 0x8000, 0, 1, 10, 0x20, 0x40, 0x400};
        for (unsigned i = 0; i < std::size(masks); ++i) {
            enemy.effects = masks[i];
            test(std::format("12 {} 0 0", i));
            test(std::format("12 {} 1 0", i), false);
        }
        enemy.effects = 0;
        const uint32_t states[]{68, 16, 8, 96, 1};
        for (unsigned i = 0; i < std::size(states); ++i) {
            enemy.model_state = states[i];
            test(std::format("12 {} 0 0", i + 8));
        }
        enemy.skill = 5;
        skill.type = GW::Constants::SkillType::Spell;
        hasSkill = false;
        test("12 12 0 1", false);
        hasSkill = true;
        test("12 12 0 1");
        test("13 5 0");
        GW::Buff bond{};
        bond.skill_id = static_cast<GW::Constants::SkillID>(5);
        bond.target_agent_id = enemy.agent_id;
        Bind(buffs, &bond, 1);
        test("14 5 0");
        buffs.clear();
        test("14 5 1");
        test("15 0 0");
        camera.look_at_target.y = 1;
        test("16 90 3");
        hasCamera = false;
        test("16 0 0", false);
        hasCamera = true;
        test("17 99 250 0");
        test("17 100 0 2", false);
        auto& info = InstanceInfo::getInstance();
        info.storeTarget(&enemy, 5);
        test("18 0 0 0");
        test("18 0 1 5");
        test("18 1 1 6");
        test("18 1 1 5", false);
        test("19 X 11 3 0 \x05");
        test("20 X 2 1250 3 \x05X 11 4 0 \x05");
        test("21 X 11 3 0 \x05X 11 4 0 \x05");
        pending = true;
        test("19 X 5 Benton < 0 \x05", false);
        test("21 X 5 Benton < 0 \x05X 11 4 0 \x05");
        test("20 X 5 Benton < 0 \x05X 11 4 0 \x05", false);
        pending = false;
        Expect(checked.size() == static_cast<size_t>(CharacteristicType::Count), "characteristic coverage");
        enemy.skill = enemy.model_state = 0;
    }


    void Conditions()
    {
        InstanceInfo::getInstance().initialize();
        std::unordered_set<ConditionType> checked;
        const auto test = [&](const std::string& data, bool expected = true) {
            const auto criterion = ConditionFrom(data);
            if (!criterion) return Expect(false, data);
            checked.insert(criterion->type());
            OutputStream output;
            criterion->serialize(output);
            const auto roundTrip = ConditionFrom(output.str().substr(2));
            Expect(criterion->check() == expected && roundTrip && roundTrip->check() == expected, "C " + data);
        };

        test("0 C 37");
        test("1 2 C 37 \x04" "C 38 \x04");
        test("2 2 C 38 \x04" "C 37 \x04", false);
        test(std::format("3 {}", static_cast<int>(GW::Map::GetMapID())));
        test("4 146 2");
        GW::PlayerPartyMember member{1, 0, 1};
        Bind(party.players, &member, 1);
        test("5 1 0");
        test("6 2 Player <");
        test("7 Player <");
        test("8 50 0");
        test("9 10 0");
        test("10");
        test("11");
        effect.skill_id = static_cast<GW::Constants::SkillID>(5);
        test("13 5 1000 1000 1 1");
        test("13 5 0 999 1 1", false);
        player.energy = 0.5f;
        player.max_energy = 40;
        bar.agent_id = player.agent_id;
        bar.skills[7].skill_id = effect.skill_id;
        test("14 5 1");
        test("17 20 0");
        GW::Item item{};
        item.model_id = 123;
        item.bag = &bag;
        auto* entry = &item;
        Bind(bag.items, &entry, 1);
        bag.index = static_cast<uint32_t>(GW::Constants::Bag::Equipped_Items);
        test("19 123");
        test("20 72 0 0");
        test("28 1 1");
        test("28 1 0", false);
        test("28 1 2", false);
        bag.index = static_cast<uint32_t>(GW::Constants::Bag::Backpack);
        bag.bag_type = GW::Constants::BagType::Inventory;
        test("29 123");
        item.bag = nullptr;
        test("29 123", false);
        test("33 1");
        test("34 5 1 1 0 0");
        test("35 3 0");
        test("36 0 0");
        test("37", false);
        test("38");
        test("39 C 38", false);
        test("40 C 38");
        test("41 1 C 38 \x04" "C 37 \x04");
        test("42 C 38");
        test("44 1000");
        test("46 X 4 5 0 0 \x05");
        test("47 X 10 99 0 \x05");
        for (int op = 0; op < 6; ++op) {
            for (int n = 0; n < 4; ++n) {
                const bool expected[]{2 == n, 2 < n, 2 > n, 2 <= n, 2 >= n, 2 != n};
                test(std::format("48 {} {} X 11 4 0 \x05", op, n), expected[op]);
            }
        }
        pending = true;
        test("48 0 0 X 5 Benton < 0 \x05", false);
        test("48 5 0 X 5 Benton < 0 \x05", false);
        test("48 3 1 X 5 Benton < 0 \x05");
        pending = false;
        test("48 0 1 X 5 Benton < 0 \x05");
        names = 0;
        test("48 0 0 X 5 Benton < 0 \x05X 2 1 1 \x05X 11 4 0 \x05");
        Expect(names == 0, "unnecessary decodes");
        ScriptVariableManager::getInstance().set("value", {42, false});
        test("49 value < 42 0");
        test("50 8 2");
        test("50 9 2", false);
        test("51 value < 0");
        test("52 45420 1 0");
        test("53 0 0");
        test("54 Quest < 1");
        test("54 Missing < 0");
        hasQuest = false;
        test("54 Quest < 1", false);
        hasQuest = true;
        test("55 Quest < Goal < 1 0");
        test("55 Quest < Mission < 2 1");
        GW::HeroPartyMember hero{};
        hero.agent_id = other.agent_id;
        hero.hero_id = GW::Constants::HeroID::Norgu;
        hero.owner_player_id = player.login_number;
        Bind(party.heroes, &hero, 1);
        GW::Skillbar heroBar{};
        heroBar.skills[7].skill_id = effect.skill_id;
        heroBar.agent_id = other.agent_id;
        Bind(bars, &heroBar, 1);
        skill.energy_cost = 10;
        mapAgent.max_energy = 40;
        mapAgent.cur_energy = 5;
        test("56 1 5 2", false);
        player.energy = 0.f;
        mapAgent.cur_energy = 15;
        test("56 1 5 2");
        Expect(checked.size() == 41, "condition coverage");
        bag.items.clear();
        party.heroes.clear();
        party.players.clear();
        bars.clear();
    }


    void Scheduling()
    {
        struct Pulse : Condition {
            bool active = true;
            mutable int reads = 0;
            ConditionType type() const override { return ConditionType::True; }
            bool check() const override { ++reads; return active; }
        };
        struct ActionProbe : Action {
            int starts = 0;
            ActionType type() const override { return ActionType::Wait; }
            void drawSettings() override {}
            void initialAction() override { Action::initialAction(); ++starts; }
        };
        for (const auto trigger : {Trigger::None, Trigger::Hotkey, Trigger::BeginCooldown, Trigger::InstanceLoad}) {
            SpeedrunScriptingTools engine;
            auto& script = engine.m_scripts.emplace_back();
            script.trigger = trigger;
            script.triggerData.hotkey.keyData = 'H';
            const auto pulse = std::make_shared<Pulse>();
            const auto action = std::make_shared<ActionProbe>();
            script.conditions = {pulse, ConditionFrom("2 1 C 10 \x04")};
            script.actions = {action};
            if (trigger == Trigger::Hotkey) {
                Expect(engine.WndProc(WM_KEYDOWN, 'H', 0), "accepted H");
                pulse->active = false;
                engine.WndProc(WM_KEYDOWN, 'H', 0);
            }
            else if (trigger == Trigger::BeginCooldown) {
                Expect(!engine.triggerScripts(trigger, [](auto&) { return false; }) && pulse->reads == 0, "unrelated packet");
                Expect(engine.triggerScripts(trigger), "accepted packet");
                pulse->active = false;
            }
            else if (trigger == Trigger::InstanceLoad) {
                engine.triggerScripts(trigger, [](auto&) { return true; }, false);
                Expect(pulse->reads == 0, "deferred map conditions");
            }
            engine.Update(0);
            pulse->active = false;
            engine.Update(0);
            Expect(action->starts == 1, std::format("one-update match for trigger {}", static_cast<int>(trigger)));
            Expect(pulse->reads == (trigger == Trigger::Hotkey ? 2 : 1), "no repeated launch check");
            engine.clear();
        }
    }

    void Workload()
    {
        std::vector<GW::AgentLiving> actors(400, GW::AgentLiving{});
        std::vector<GW::Agent*> list;
        for (auto& a : actors) {
            a.type = 0xdb;
            a.agent_id = static_cast<uint32_t>(list.size()) + 1;
            a.player_number = 2;
            a.pos.x = float(a.agent_id);
            a.allegiance = GW::Constants::Allegiance::Enemy;
            list.push_back(&a);
        }
        actors.back().player_number = 99;
        Bind(agents, list.data(), static_cast<uint32_t>(list.size()));
        for (const std::string payload : {"48 4 1 X 11 4 0 \x05X 2 1250 3 \x05", "48 0 400 X 17 99 1000 3 \x05"}) {
            const auto condition = ConditionFrom(payload);
            scans = players = 0;
            const auto start = std::chrono::steady_clock::now();
            int matched = 0;
            for (int i = 0; i < 100; ++i) matched += condition->check();
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
            Expect(matched == 100, "workload outcome");
            Expect(scans <= 200 && players <= 100, "bounded repeated lookups");
            std::cout << "100 x 400 " << (payload[3] == '4' ? "hostile" : "model") << " array lookups=" << scans
                      << " player lookups=" << players << " time=" << elapsed.count() << " us\n";
        }
        agents.clear();
    }
}

int main()
{
    player.type = enemy.type = other.type = 0xdb;
    player.agent_id = player.login_number = 1;
    player.allegiance = GW::Constants::Allegiance::Ally_NonAttackable;
    player.rotation_cos = 1.f;
    player.hp = enemy.hp = other.hp = 1.f;
    enemy.agent_id = 2;
    enemy.allegiance = GW::Constants::Allegiance::Enemy;
    enemy.player_number = 42;
    enemy.pos.x = 1250;
    other.agent_id = 3;
    other.player_number = 99;
    other.pos.x = 1500;
    GW::Agent* list[]{nullptr, &player, &enemy, &other};
    Bind(agents, list, 4);
    Replay();
    Characteristics();
    Conditions();
    Scheduling();
    Workload();
    if (!failures) std::cout << "PASS SST criteria\n";
    return failures != 0;
}
