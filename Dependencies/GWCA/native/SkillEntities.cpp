#include <GWCA/stdafx.h>

#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/MemoryMgr.h>

namespace GW {
    uint32_t SkillbarSkill::GetRecharge() const
    {
        return recharge ? recharge - MemoryMgr::GetSkillTimer() : 0;
    }

    SkillbarSkill* Skillbar::GetSkillById(const Constants::SkillID skill_id, size_t* slot_out)
    {
        for (size_t slot = 0; slot < _countof(skills); ++slot) {
            if (skills[slot].skill_id != skill_id) continue;
            if (slot_out) *slot_out = slot;
            return &skills[slot];
        }
        return nullptr;
    }
}
