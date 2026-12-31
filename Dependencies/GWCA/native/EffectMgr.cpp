#include <GWCA/stdafx.h>

#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"

namespace {
    using DropBuffRoutine = void (__thiscall*)(void* buff_context, void* action);

    constexpr char kDropBuffPattern[] = "\xf6\x40\x04\x01\x74\x10\xff\x76\x14";
    constexpr char kDropBuffMask[] = "xxxxxxxxx";

    DropBuffRoutine g_drop_buff = nullptr;
    GW::HookEntry g_post_process_ui_entry;
    float g_alcohol_amount = 0.f;
    uint32_t g_post_process_tint = 0;

    void OnPostProcessingEffect(GW::HookStatus* status, const GW::UI::UIMessage message,
        void* wparam, void*)
    {
        if (message != GW::UI::UIMessage::kPostProcessingEffect || !status || status->blocked || !wparam)
            return;
        const auto* effect = static_cast<const GW::UI::UIPacket::kPostProcessingEffect*>(wparam);
        g_post_process_tint = effect->tint;
        g_alcohol_amount = effect->amount;
    }
}

namespace GW::Internal {
    bool InitializeEffects()
    {
        UI::RegisterUIMessageCallback(&g_post_process_ui_entry,
            UI::UIMessage::kPostProcessingEffect, &OnPostProcessingEffect, 1);
        const auto reference = Scanner::Find(kDropBuffPattern, kDropBuffMask,
            0, ScannerSection::Section_TEXT);
        const auto target = Scanner::ToFunctionStart(reference, 0xff);
        if (target && Scanner::IsValidPtr(target, ScannerSection::Section_TEXT))
            g_drop_buff = reinterpret_cast<DropBuffRoutine>(target);
        return g_drop_buff != nullptr;
    }

    void ExitEffects()
    {
        UI::RemoveUIMessageCallback(&g_post_process_ui_entry);
        g_drop_buff = nullptr;
        g_alcohol_amount = 0.f;
        g_post_process_tint = 0;
    }
}

namespace GW::Effects {
    uint32_t GetAlcoholLevel()
    {
        return static_cast<uint32_t>(std::round(g_alcohol_amount * 5.f));
    }

    void GetDrunkAf(const float intensity, const uint32_t tint)
    {
        UI::UIPacket::kPostProcessingEffect packet{tint, intensity};
        UI::SendUIMessage(UI::UIMessage::kPostProcessingEffect, &packet);
    }

    AgentEffectsArray* GetPartyEffectsArray()
    {
        auto* world = GetWorldContext();
        return world && world->party_effects.valid() ? &world->party_effects : nullptr;
    }

    AgentEffects* GetAgentEffectsArray(const uint32_t agent_id)
    {
        auto* party_effects = GetPartyEffectsArray();
        if (!party_effects) return nullptr;
        for (auto& agent_effects : *party_effects) {
            if (agent_effects.agent_id == agent_id) return &agent_effects;
        }
        return nullptr;
    }

    AgentEffects* GetPlayerEffectsArray()
    {
        return GetAgentEffectsArray(Agents::GetControlledCharacterId());
    }

    EffectArray* GetAgentEffects(const uint32_t agent_id)
    {
        auto* agent_effects = GetAgentEffectsArray(agent_id);
        return agent_effects && agent_effects->effects.valid() ? &agent_effects->effects : nullptr;
    }

    BuffArray* GetAgentBuffs(const uint32_t agent_id)
    {
        auto* agent_effects = GetAgentEffectsArray(agent_id);
        return agent_effects && agent_effects->buffs.valid() ? &agent_effects->buffs : nullptr;
    }

    EffectArray* GetPlayerEffects()
    {
        return GetAgentEffects(Agents::GetControlledCharacterId());
    }

    BuffArray* GetPlayerBuffs()
    {
        return GetAgentBuffs(Agents::GetControlledCharacterId());
    }

    bool DropBuff(const uint32_t buff_id)
    {
        auto* party_effects = GetPartyEffectsArray();
        if (!party_effects || !g_drop_buff) return false;

        struct BuffContext {
            uint32_t h0000 = 0;
            uint32_t h0004 = 0;
            uint32_t agent_id;
            Buff buff;
        };
        struct BuffAction {
            uint32_t h0000 = 0;
            uint32_t action = 1;
            uint32_t h0008 = 0;
            uint32_t h000c = 0;
            uint32_t active = 1;
        } action;

        for (const auto& agent_effects : *party_effects) {
            if (!agent_effects.buffs.valid()) continue;
            for (const auto& buff : agent_effects.buffs) {
                if (buff.buff_id != buff_id) continue;
                BuffContext context{0, 0, agent_effects.agent_id, buff};
                g_drop_buff(&context, &action);
                return true;
            }
        }
        return false;
    }

    Effect* GetPlayerEffectBySkillId(const Constants::SkillID skill_id)
    {
        auto* effects = GetPlayerEffects();
        if (!effects) return nullptr;
        for (auto& effect : *effects) {
            if (effect.skill_id == skill_id) return &effect;
        }
        return nullptr;
    }

    Buff* GetPlayerBuffBySkillId(const Constants::SkillID skill_id)
    {
        auto* buffs = GetPlayerBuffs();
        if (!buffs) return nullptr;
        for (auto& buff : *buffs) {
            if (buff.skill_id == skill_id) return &buff;
        }
        return nullptr;
    }
}

namespace GW {
    DWORD Effect::GetTimeElapsed() const
    {
        return MemoryMgr::GetSkillTimer() - timestamp;
    }

    DWORD Effect::GetTimeRemaining() const
    {
        return static_cast<DWORD>(duration * 1000.f) - GetTimeElapsed();
    }
}

extern "C" {
    uint32_t GetAlcoholLevel() { return GW::Effects::GetAlcoholLevel(); }
    void GetDrunkAf(const float intensity, const uint32_t tint) { GW::Effects::GetDrunkAf(intensity, tint); }
    void* GetAgentEffectsArray(const uint32_t agent_id) { return GW::Effects::GetAgentEffectsArray(agent_id); }
    void* GetPlayerEffectsArray() { return GW::Effects::GetPlayerEffectsArray(); }
    bool DropBuff(const uint32_t buff_id) { return GW::Effects::DropBuff(buff_id); }
    void* GetPlayerEffectBySkillId(const uint32_t skill_id) {
        return GW::Effects::GetPlayerEffectBySkillId(static_cast<GW::Constants::SkillID>(skill_id));
    }
    void* GetPlayerBuffBySkillId(const uint32_t skill_id) {
        return GW::Effects::GetPlayerBuffBySkillId(static_cast<GW::Constants::SkillID>(skill_id));
    }
}
