#pragma once

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <span>
#include <string>
#include <vector>

#include <GWCA/Constants/Constants.h>

namespace PartyOrder {
    struct Member {
        uint32_t login_number = 0;
        uint8_t primary = 0;
        uint8_t secondary = 0;
        std::wstring name;

        bool operator==(const Member&) const = default;
    };

    struct Plan {
        std::vector<size_t> fixed, movable;
        std::vector<std::string> labels;
        std::vector<size_t> lab_candidates;
        uint32_t lab_login = 0;
        bool manual = false;

        bool NeedsLabTank() const { return !lab_candidates.empty() && !lab_login; }
    };

    inline Plan Underworld(const std::span<const Member> members, const uint32_t lab_login = 0)
    {
        using P = GW::Constants::Profession;
        Plan plan;
        if (members.size() < 4 || members.size() > 8) return plan;
        const auto lowman = members.size() < 7;
        const auto matches = [](const Member& member, const P primary, const P secondary) {
            return static_cast<P>(member.primary) == primary && static_cast<P>(member.secondary) == secondary;
        };
        bool has_emo = false, has_dn = false;
        for (size_t i = 0; i < members.size(); ++i) {
            const auto& member = members[i];
            has_emo |= matches(member, P::Elementalist, P::Monk);
            has_dn |= matches(member, P::Dervish, P::Necromancer);
            if (lowman && matches(member, P::Mesmer, P::Elementalist)) plan.lab_candidates.push_back(i);
        }
        plan.labels.resize(members.size());
        if (!has_emo) {
            plan.manual = true;
            plan.lab_candidates.clear();
            plan.fixed.push_back(0);
            plan.movable.resize(members.size() - 1);
            std::iota(plan.movable.begin(), plan.movable.end(), 1u);
            return plan;
        }
        for (const auto i : plan.lab_candidates) {
            if (plan.lab_candidates.size() == 1 || members[i].login_number == lab_login) plan.lab_login = members[i].login_number;
        }
        enum Role { Spiker, Offdamage, LabTank, Emo, Fixed };
        std::vector<Role> roles(members.size(), Fixed);
        for (size_t i = 0; i < members.size(); ++i) {
            const auto& member = members[i];
            const auto is = [&](const P primary, const P secondary) { return matches(member, primary, secondary); };
            if (is(P::Elementalist, P::Monk)) {
                roles[i] = Emo;
                plan.labels[i] = "Emo";
            }
            else if ((plan.lab_candidates.empty() && is(P::Mesmer, P::Assassin))
                     || (plan.lab_login && member.login_number == plan.lab_login)) {
                roles[i] = LabTank;
                plan.labels[i] = "Lab Tank";
            }
            else if (is(P::Ranger, P::Assassin) || is(P::Mesmer, P::Elementalist) || is(P::Elementalist, P::Mesmer)) {
                plan.labels[i] = "Terra";
            }
            else if (lowman) {
                if (is(P::Dervish, P::Ranger) || is(P::Ritualist, P::Ranger) || is(P::Mesmer, P::Ranger)) {
                    roles[i] = Spiker;
                    plan.labels[i] = "Damage";
                }
            }
            else if (is(P::Ritualist, P::Ranger) || is(P::Necromancer, P::Ranger) || is(P::Ranger, P::Necromancer)
                     || (has_dn && is(P::Mesmer, P::Monk))) {
                roles[i] = Offdamage;
                plan.labels[i] = "Offdamage";
            }
            else if (static_cast<P>(member.primary) == P::Dervish || is(P::Mesmer, P::Monk) || is(P::Mesmer, P::Ranger)) {
                roles[i] = Spiker;
                plan.labels[i] = "Spiker";
            }
            if (roles[i] == Fixed) {
                plan.fixed.push_back(i);
                if (plan.labels[i].empty()) plan.labels[i] = "Unassigned";
            }
            else {
                plan.movable.push_back(i);
            }
        }
        std::ranges::stable_sort(plan.movable, {}, [&](const size_t i) { return roles[i]; });
        return plan;
    }

    enum class Action { Kick, Invite, Leave, Rejoin };

    struct Step {
        Action action;
        size_t player;
        std::vector<size_t> after;
    };

    struct Schedule {
        std::vector<size_t> original, target;
        std::vector<Step> steps;
        bool Handoff() const { return !steps.empty() && steps.back().action == Action::Rejoin; }
        bool NeedsFollowup() const { return Handoff() && steps.back().after != target; }
    };

    inline Schedule ScheduleMoves(const Plan& plan)
    {
        Schedule result;
        if (plan.NeedsLabTank()) return result;
        result.target = plan.fixed;
        result.target.insert(result.target.end(), plan.movable.begin(), plan.movable.end());
        result.original.resize(result.target.size());
        std::iota(result.original.begin(), result.original.end(), 0u);
        if (result.original == result.target) return result;

        // Rejoining always appends. Keep the longest prefix already in order after the locked players.
        auto current = result.original;
        auto last = plan.fixed.empty() ? 0u : plan.fixed.back();
        bool moving = false;
        for (const auto index : plan.movable) {
            if (index == 0) {
                if (result.target.front() == 0) continue;
                // Everyone after the leader's chosen slot stays in the group for the next leader.
                result.steps.push_back({Action::Leave, 0, {0}});
                std::rotate(current.begin(), current.begin() + 1, current.end());
                result.steps.push_back({Action::Rejoin, current.front(), current});
                break;
            }
            if (!moving && index > last) {
                last = index;
                continue;
            }
            moving = true;
            std::erase(current, index);
            result.steps.push_back({Action::Kick, index, current});
            current.push_back(index);
            result.steps.push_back({Action::Invite, index, current});
        }
        return result;
    }

    inline bool Matches(const std::span<const Member> original, const std::span<const Member> current, const std::span<const size_t> order)
    {
        if (current.size() != order.size()) return false;
        for (size_t i = 0; i < order.size(); ++i) {
            if (original[order[i]] != current[i]) return false;
        }
        return true;
    }
}
