/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "RaidRewardPolicy.h"

#include <cassert>
#include <iostream>
#include <unordered_map>

using namespace Playerbots::RaidRewards;

int main()
{
    // Synthetic entries deliberately do not encode raid IDs.
    constexpr std::uint32_t token = 1, material = 2, repMaterial = 3, trophy = 4, emblem = 5;
    constexpr std::uint32_t base = 6, normal = 7, heroic = 8, normalMark = 9, heroicMark = 10;
    std::unordered_map<std::uint32_t, std::uint32_t> counts;
    auto owned = [&](std::uint32_t id) { return counts[id]; };

    // Direct MC/BWL/RS equipment: marginal gain, including set score in the inputs.
    assert(UpgradeGain(100.0f, 95.0f) == 5.0f);
    assert(Prefer(UpgradeGain(90.0f, 60.0f), 2, UpgradeGain(100.0f, 95.0f), 1));
    assert(!Prefer(UpgradeGain(90.0f, 100.0f), 1, 0.0f, 0));
    assert(Prefer(10.0f, 1, 10.0f, 2));

    // All active headless bots have the same gate. A client-controlled
    // character is excluded even when it has AI attached.
    assert(CanReconcile(true, true, true));
    assert(!CanReconcile(true, true, false));
    assert(!CanReconcile(true, false, true));
    assert(!CanReconcile(false, true, true));
    assert(AcceptGain(Mode::Award, 0.0f));
    assert(AcceptGain(Mode::Award, -15.0f));
    assert(!AcceptGain(Mode::Roll, 0.0f));
    assert(!AcceptGain(Mode::Roll, -15.0f));
    assert(!AcceptGain(Mode::Redeem, -15.0f)); // ordinary currency
    assert(PreferAward(-15.0f, 3, 0.0f, 0));
    assert(PreferAward(-5.0f, 4, -15.0f, 3));
    assert(!PreferAward(-20.0f, 2, -15.0f, 3));

    // AQ helm: materials before the token, token before materials, or any
    // other order. Actual redemption needs every component and external gates.
    constexpr std::uint32_t secondScarab = 11;
    std::vector<Cost> aq{{token, 1, false}, {material, 5, true}, {repMaterial, 2, true},
                         {secondScarab, 5, true}};
    assert(HasCosts(aq, owned, Mode::Plan));
    assert(HasCosts(aq, owned, Mode::Roll, material));
    assert(HasCosts(aq, owned, Mode::Roll, token));
    assert(!HasCosts(aq, owned, Mode::Roll, heroic));
    counts[material] = 5;
    assert(!HasCosts(aq, owned, Mode::Roll, material));
    assert(HasCosts(aq, owned, Mode::Roll, secondScarab));
    counts[repMaterial] = 2;
    counts[secondScarab] = 5;
    assert(HasCosts(aq, owned, Mode::Roll, token));
    assert(!HasCosts(aq, owned, Mode::Award));
    counts[token] = 1;
    assert(HasCosts(aq, owned, Mode::Award));
    for (Cost const& cost : aq)
    {
        --counts[cost.Entry];
        assert(HasCosts(aq, owned, Mode::Roll, cost.Entry));
        assert(!HasCosts(aq, owned, Mode::Redeem));
        assert(!HasCosts(aq, owned, Mode::Award));
        ++counts[cost.Entry];
    }

    // Multiple outstanding rewards may demand the same material. Partial
    // reservations consume only present units, while demand records all units.
    Budget used, demand;
    counts = {{token, 1}, {trophy, 1}, {material, 5}};
    std::vector<Cost> other{{trophy, 1, false}, {material, 5, true}};
    ReserveAvailable(aq, owned, used, &demand);
    ReserveAvailable(other, owned, used, &demand);
    assert(used[material] == 5 && demand[material] == 10);
    assert(used[token] == 1 && used[trophy] == 1);
    assert(Remaining(used, owned, material) == 0);
    assert(Remaining(used, owned, token) == 0);
    assert(HasCosts(other, [&](std::uint32_t id) { return Remaining(used, owned, id); },
                    Mode::Roll, material));
    assert(AcceptGain(Mode::Roll, -3.0f, true));
    assert(!AcceptGain(Mode::Roll, -3.0f, false));

    // T4/5/6, T7/8 and heroic T9: same policy without any raid-specific IDs.
    std::vector<Cost> single{{token, 1, false}};
    counts.clear();
    assert(HasCosts(single, owned, Mode::Roll, token));
    assert(!HasCosts(single, owned, Mode::Redeem));
    counts[token] = 1;
    assert(HasCosts(single, owned, Mode::Redeem));

    // ToGC trophy can be won before emblems; never exchange until both exist.
    std::vector<Cost> toc{{trophy, 1, false}, {emblem, 45, false}};
    counts.clear();
    assert(HasCosts(toc, owned, Mode::Roll, trophy));
    counts[trophy] = 1;
    assert(HasCosts(toc, owned, Mode::Roll, emblem));
    counts[emblem] = 44;
    assert(!HasCosts(toc, owned, Mode::Award));
    counts[emblem] = 45;
    assert(HasCosts(toc, owned, Mode::Award));
    used.clear();
    assert(Reserve(toc, owned, used));
    assert(!Reserve(toc, owned, used));
    assert(Remaining(used, owned, emblem) == 0);

    // ICC marks may come before prerequisite armor, in either order.
    std::vector<Cost> iccBase{{emblem, 60, false}};
    std::vector<Cost> iccNormal{{base, 1, false}, {normalMark, 1, false}};
    std::vector<Cost> iccHeroic{{normal, 1, false}, {heroicMark, 1, false}};
    counts.clear();
    assert(HasCosts(iccHeroic, owned, Mode::Roll, heroicMark));
    counts[heroicMark] = 1;
    assert(HasCosts(iccNormal, owned, Mode::Roll, normalMark));
    counts[normalMark] = 1;
    assert(!HasCosts(iccNormal, owned, Mode::Award));
    assert(!HasCosts(iccHeroic, owned, Mode::Award));
    counts[emblem] = 60;
    assert(HasCosts(iccBase, owned, Mode::Redeem));
    counts[emblem] = 0;
    counts[base] = 1;
    assert(HasCosts(iccNormal, owned, Mode::Award));
    counts[base] = counts[normalMark] = 0;
    counts[normal] = 1;
    assert(HasCosts(iccHeroic, owned, Mode::Award));
    used.clear();
    assert(Reserve(iccHeroic, owned, used));
    assert(!Reserve(iccHeroic, owned, used));
    counts[normal] = counts[heroicMark] = 0;
    assert(!HasCosts(iccHeroic, owned, Mode::Award));

    // Malformed rows are rejected at all stages.
    assert(!HasCosts({{token, 1, false}, {token, 1, false}}, owned, Mode::Roll, token));
    assert(!HasCosts({{token, 0, false}}, owned, Mode::Roll, token));
    assert(!HasCosts({{0, 1, true}}, owned, Mode::Plan));
    // Hyjal/AQ-style remote exchanges do not depend on a loaded creature.
    // Full bags or failed placement must leave every token, material and coin intact.
    counts = {{token, 1}, {material, 5}};
    unsigned gold = 100;
    unsigned rewards = 0;
    auto pay = [&]()
    {
        --counts[token];
        counts[material] -= 5;
        gold -= 25;
    };
    assert(!CommitPreparedExchange([] { return false; }, pay));
    assert(counts[token] == 1 && counts[material] == 5 && gold == 100 && rewards == 0);
    assert(CommitPreparedExchange([&] { ++rewards; return true; }, pay));
    assert(counts[token] == 0 && counts[material] == 0 && gold == 75 && rewards == 1);
    assert(!HasCosts(aq, owned, Mode::Redeem));
    std::cout << "Raid reward policy tests passed\n";
}
