#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <iostream>
#include "PartyOrder.h"

namespace {
    using namespace PartyOrder;
    using P = GW::Constants::Profession;
    using Party = std::vector<Member>;
    using Order = std::vector<size_t>;

    Member Player(const uint32_t id, const P primary, const P secondary)
    {
        return {id, static_cast<uint8_t>(primary), static_cast<uint8_t>(secondary), std::to_wstring(id)};
    }

    const auto terra = Player(1, P::Ranger, P::Assassin);
    const auto emo = Player(2, P::Elementalist, P::Monk);
    const auto lab = Player(3, P::Mesmer, P::Assassin);
    const auto me1 = Player(4, P::Mesmer, P::Elementalist);
    const auto me2 = Player(5, P::Mesmer, P::Elementalist);
    const auto ele = Player(6, P::Elementalist, P::Mesmer);
    const auto dn = Player(7, P::Dervish, P::Necromancer);
    const auto memo = Player(8, P::Mesmer, P::Monk);
    const auto mer = Player(9, P::Mesmer, P::Ranger);
    const auto rtr = Player(10, P::Ritualist, P::Ranger);
    const auto nr = Player(11, P::Necromancer, P::Ranger);
    const auto rn = Player(12, P::Ranger, P::Necromancer);
    const auto dr = Player(13, P::Dervish, P::Ranger);

    void CheckMoves(const Plan& plan)
    {
        const auto schedule = ScheduleMoves(plan);
        auto current = schedule.original;
        Order others;
        for (const auto& step : schedule.steps) {
            switch (step.action) {
            case Action::Kick:
                assert(step.player != 0 && !std::ranges::contains(plan.fixed, step.player));
                if (schedule.Handoff()) assert(std::ranges::find(schedule.target, step.player) < std::ranges::find(schedule.target, 0u));
                assert(current.size() == schedule.original.size());
                assert(std::erase(current, step.player) == 1);
                break;
            case Action::Invite:
                assert(step.player != 0 && !std::ranges::contains(current, step.player));
                current.push_back(step.player);
                break;
            case Action::Leave:
                assert(step.player == 0 && current.front() == 0 && current.size() == schedule.original.size());
                others.assign(current.begin() + 1, current.end());
                current = {0};
                break;
            case Action::Rejoin:
                assert(!others.empty() && step.player == others.front() && step.player != 0);
                current = others;
                current.push_back(0);
                break;
            }
            assert(current == step.after);
        }
        if (schedule.NeedsFollowup()) {
            const auto leader = std::ranges::find(schedule.target, 0u);
            std::erase_if(current, [&](const size_t i) { return std::find(leader + 1, schedule.target.end(), i) != schedule.target.end(); });
            assert(std::ranges::equal(current, std::span(schedule.target.begin(), leader + 1)));
        }
        else assert(current == schedule.target);
    }
}

int main()
{
    for (const auto& spiker : {dr, mer, memo, Player(14, P::Dervish, P::None), Player(15, P::Dervish, P::Warrior)}) {
        for (const auto& off : {rtr, nr, rn}) {
            Party party{terra, emo, me1, lab, off, ele, spiker};
            for (const auto size : {7u, 8u}) {
                if (size == 8) party.push_back(me2);
                const auto p = Underworld(party);
                assert(!p.NeedsLabTank() && p.movable == Order({6, 4, 3, 1}));
                assert(p.fixed == (size == 8 ? Order{0, 2, 5, 7} : Order{0, 2, 5}));
                assert(p.labels[6] == "Spiker" && p.labels[4] == "Offdamage");
                CheckMoves(p);
            }
        }
    }

    const Sequence roles{"UWSC", {}, {}, true};
    const Sequence legacy{"UWSC", {}, {{5, 2, "Spiker"}, {8, 2, "SoS"}, {5, 7, "LT"}, {6, 3, "Emo"}}, false};
    Party necro{terra, Player(21, P::Ranger, P::Assassin), Player(22, P::Ranger, P::Assassin), me1, dn, nr, lab, emo};
    assert(ScheduleMoves(*AssignSlots(roles, necro)).steps.empty());
    const Sequence custom{"UWSC", {}, {{4, 2, "Custom first"}, {10, 0, "Derv"}}, false};
    const auto arranged = AssignSlots(custom, necro);
    assert(arranged && !arranged->used_underworld_roles && arranged->movable == Order({5, 4}));
    auto unrelated = legacy;
    unrelated.name = "Custom";
    size_t missing = 0;
    assert(!AssignSlots(unrelated, necro, &missing) && missing == 0);
    unrelated.slots.front() = {4, 2, "Necro"};
    assert(!AssignSlots(unrelated, necro, &missing) && missing == 1);
    std::ranges::sort(necro, {}, &Member::login_number);
    unsigned necro_permutations = 0;
    do {
        for (const auto* sequence : {&roles, &legacy}) {
            const auto plan = AssignSlots(*sequence, necro);
            assert(plan && plan->used_underworld_roles && plan->fixed.size() == 4 && plan->movable.size() == 4);
            assert(std::ranges::is_sorted(plan->fixed));
            for (const auto i : plan->fixed) assert(plan->labels[i] == "Terra");
            assert(necro[plan->movable[0]] == dn && necro[plan->movable[1]] == nr);
            assert(necro[plan->movable[2]] == lab && necro[plan->movable[3]] == emo);
            CheckMoves(*plan);
        }
        ++necro_permutations;
    } while (std::ranges::next_permutation(necro, {}, &Member::login_number).found);
    assert(necro_permutations == 40320);

    Party eight{terra, emo, me1, lab, memo, ele, dn, me2};
    unsigned permutations = 0;
    std::ranges::sort(eight, {}, &Member::login_number);
    do {
        const auto p = Underworld(eight);
        assert(p.movable.size() == 4 && p.fixed.size() == 4 && std::ranges::is_sorted(p.fixed));
        assert(eight[p.movable[0]] == dn && eight[p.movable[1]] == memo);
        assert(eight[p.movable[2]] == lab && eight[p.movable[3]] == emo);
        CheckMoves(p);
        ++permutations;
    } while (std::ranges::next_permutation(eight, {}, &Member::login_number).found);
    assert(permutations == 40320);

    const Party lead{lab, terra, emo, me1, memo, ele, dn};
    const auto handoff = ScheduleMoves(Underworld(lead));
    assert(handoff.NeedsFollowup() && handoff.steps.back().player == 1);
    assert(handoff.steps.back().after == Order({1, 2, 3, 5, 6, 4, 0}));
    assert(handoff.target == Order({1, 3, 5, 6, 4, 0, 2}));
    const auto finish = ScheduleMoves(Underworld(Party{terra, emo, me1, ele, dn, memo, lab}));
    assert(finish.steps.size() == 2 && finish.steps.front().player == 1 && !finish.Handoff());
    assert(ScheduleMoves(Underworld(Party{terra, me1, ele, dn, memo, lab, emo})).steps.empty());
    auto changed = lead;
    changed[3] = me2;
    assert(!Matches(lead, changed, handoff.original));
    changed = lead;
    changed[4].secondary = 0;
    assert(!Matches(lead, changed, handoff.original));

    for (const auto& damage : {dr, rtr, mer}) {
        Party low{terra, emo, me1, damage};
        assert(Underworld(low).movable == Order({3, 2, 1}));
        low.push_back(me2);
        assert(Underworld(low).NeedsLabTank() && ScheduleMoves(Underworld(low)).steps.empty());
        assert(Underworld(low, 999).NeedsLabTank());
        assert(Underworld(low, me2.login_number).movable == Order({3, 4, 1}));
        low.push_back(ele);
        const auto p = Underworld(low, me1.login_number);
        assert(p.fixed == Order({0, 4, 5}) && p.movable == Order({3, 2, 1}));
        CheckMoves(p);
    }
    const auto no_damage = Underworld(Party{terra, emo, me1, ele});
    assert(no_damage.movable == Order({2, 1}));
    CheckMoves(no_damage);
    const auto two_mesmers = Underworld(Party{terra, emo, lab, me1});
    assert(two_mesmers.movable == Order({3, 1}) && two_mesmers.labels[3] == "Lab Tank");
    const auto no_me_e = Underworld(Party{terra, emo, lab, ele});
    assert(no_me_e.movable == Order({2, 1}));
    const auto emo_lead = Underworld(Party{emo, terra, me1, ele});
    assert(ScheduleMoves(emo_lead).Handoff() && !ScheduleMoves(emo_lead).NeedsFollowup());
    CheckMoves(emo_lead);
    auto edited = Underworld(lead);
    std::ranges::sort(edited.movable);
    do {
        CheckMoves(edited);
    } while (std::ranges::next_permutation(edited.movable).found);
    const auto manual_eight = Underworld(Party{lab, terra, me1, me2, ele, dn, memo, mer});
    assert(manual_eight.manual && manual_eight.fixed == Order{0} && manual_eight.movable.size() == 7);
    const auto self_lab = Underworld(Party{me1, terra, emo, me2, mer}, me1.login_number);
    assert(self_lab.movable == Order({4, 0, 2}) && ScheduleMoves(self_lab).NeedsFollowup());
    CheckMoves(self_lab);
    auto manual = Underworld(Party{terra, me1, lab, me2, ele, mer});
    assert(manual.manual && !manual.NeedsLabTank() && manual.fixed == Order{0});
    assert(manual.movable == Order({1, 2, 3, 4, 5}));
    do {
        CheckMoves(manual);
    } while (std::ranges::next_permutation(manual.movable).found);
    assert(Underworld(Party{terra, emo, me1}).movable.empty());
    const auto unknown = Player(24, P::Monk, P::Warrior);
    assert(Underworld(Party{terra, emo, lab, me1, ele, dn, unknown}).manual);
    assert(Underworld(Party{terra, emo, lab, me1, ele, dn, dr, nr}).manual);
    auto pick = ManualOrder(8);
    pick.SelectMember(0, true);
    pick.SelectMember(8, true);
    assert(pick.movable.empty() && ScheduleMoves(pick).steps.empty());
    for (const auto i : {6u, 1u, 1u, 5u, 3u}) pick.SelectMember(i, true);
    assert(pick.fixed == Order({0, 2, 4, 7}) && pick.movable == Order({6, 1, 5, 3}));
    CheckMoves(pick);
    pick.SelectMember(5, false);
    pick.SelectMember(1, false);
    assert(pick.fixed == Order({0, 1, 2, 4, 5, 7}) && pick.movable == Order({6, 3}));
    CheckMoves(pick);
    for (unsigned mask = 0; mask < 128; ++mask) {
        auto selected = ManualOrder(8);
        for (size_t i = 7; i > 0; --i) {
            if (mask & (1u << (i - 1))) selected.SelectMember(i, true);
        }
        CheckMoves(selected);
        assert(!ScheduleMoves(selected).Handoff());
    }
    std::cout << "Passed two sets of 40,320 full-party permutations, profession variants, lowman, leader handoff and manual ordering\n";
}
