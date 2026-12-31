#pragma once

#include <Modules/PluginSettingsModule.h>

#include <IconsFontAwesome5.h>
#include <GWCA/GameEntities/Item.h>

struct SkinInventoryItem 
{
    uint32_t modelID = 0;
    std::wstring encodedName;
    std::vector<GW::ItemModifier> modifiers = {};
};

struct ItemChange 
{
    SkinInventoryItem item;
    std::string modelFileID = "0x";

    bool enableDyes = false;
    std::array<GW::DyeColor, 4> dyes{};
    uint8_t tint = 255;
};

struct NpcTransmog 
{
    std::string nameToApply = "";

    int npcID = 0;
    int scale = 0;

    std::string npcModelFileID = "0x";
    std::string npcModelFileData = "0x";
    std::string flags = "0x";
};

struct MinipetTransmog 
{
    uint32_t itemToReplaceModelID = 0;
    uint32_t agentToReplaceModelID = 0;
    std::string replacementItemModelFileID = "0x";

    // Agent transmo model information
    NpcTransmog npcTransmog;
};

class SkinChanger : public PluginSettingsModule<SkinChanger, ToolboxModule> {
public:
    using Parent = PluginSettingsModule<SkinChanger, ToolboxModule>;
    SkinChanger() {}
    ~SkinChanger() override = default;

    const char* Name() const override { return "SkinChanger"; }
    const char* Icon() const override { return ICON_FA_PEOPLE_ARROWS; }

    void DrawSettingsInternal() override;
    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override;
    void SaveSettings(SettingsDoc& doc) override;

    void Initialize() override;
    void SignalTerminate() override;
    bool CanTerminate() override;

    void Update(float) override;

    void loadFromIniFile(const ToolboxIni& ini);

    std::vector<ItemChange> itemChanges;
    std::vector<MinipetTransmog> minipetTransmogs;

private:
    // Fixed: moved from public to private — this is an internal helper called only from
    // within the class (packet callbacks and instance-load hooks) and should not be part
    // of the public plugin interface.
    bool applyOverrideToItem(GW::Item* item) const;
};
