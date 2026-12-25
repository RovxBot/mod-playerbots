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

    // AQ delivery: class/reputation are adapter checks, materials may be farmed after winning.
    std::vector<Cost> aq{{token, 1, false}, {material, 5, true}, {repMaterial, 2, true}};
    assert(HasCosts(aq, owned, Mode::Roll, token, true));
    assert(!HasCosts(aq, owned, Mode::Plan, 0, true));
    assert(!HasCosts(aq, owned, Mode::Redeem, 0, true));
    assert(!HasCosts(aq, owned, Mode::Award, 0, true));
    counts[token] = 1;
    assert(HasCosts(aq, owned, Mode::Plan, 0, true));
    assert(HasCosts(aq, owned, Mode::Roll, material, true));
    assert(!HasCosts(aq, owned, Mode::Redeem, 0, true));
    assert(!HasCosts(aq, owned, Mode::Award, 0, true));
    counts[material] = 5;
    counts[repMaterial] = 2;
    assert(HasCosts(aq, owned, Mode::Redeem));
    assert(HasCosts(aq, owned, Mode::Award));

    // T4/5/6, T7/8, heroic T9: one class token, same evaluator for every slot.
    std::vector<Cost> single{{token, 1, false}};
    counts.clear();
    assert(HasCosts(single, owned, Mode::Roll, token));
    assert(!HasCosts(single, owned, Mode::Redeem));
    counts[token] = 1;
    assert(HasCosts(single, owned, Mode::Redeem));

    // ToGC trophy and emblems: no spend or Need until both requirements can be met.
    std::vector<Cost> toc{{trophy, 1, false}, {emblem, 45, false}};
    counts.clear();
    counts[emblem] = 44;
    assert(!HasCosts(toc, owned, Mode::Roll, trophy));
    counts[emblem] = 45;
    assert(HasCosts(toc, owned, Mode::Roll, trophy));
    counts[trophy] = 1;
    Budget used;
    assert(Reserve(toc, owned, used));
    assert(!Reserve(toc, owned, used)); // no duplicate purchase from the same budget
    assert(Remaining(used, owned, emblem) == 0);

    // ICC: 251 -> 264 -> 277. Missing worn/bag prerequisite blocks even if a mark is held.
    std::vector<Cost> iccBase{{emblem, 60, false}};
    std::vector<Cost> iccNormal{{base, 1, false}, {normalMark, 1, false}};
    std::vector<Cost> iccHeroic{{normal, 1, false}, {heroicMark, 1, false}};
    counts.clear();
    counts[emblem] = 60;
    counts[heroicMark] = 1;
    assert(HasCosts(iccBase, owned, Mode::Redeem));
    assert(!HasCosts(iccNormal, owned, Mode::Roll, normalMark));
    assert(!HasCosts(iccHeroic, owned, Mode::Redeem));
    assert(!HasCosts(iccHeroic, owned, Mode::Award));
    counts[base] = 1;
    assert(HasCosts(iccNormal, owned, Mode::Roll, normalMark));
    assert(!HasCosts(iccHeroic, owned, Mode::Roll, heroicMark));
    counts[normalMark] = 1;
    assert(HasCosts(iccNormal, owned, Mode::Redeem));
    counts[base] = counts[normalMark] = 0;
    counts[normal] = 1;
    assert(HasCosts(iccHeroic, owned, Mode::Redeem));
    used.clear();
    assert(Reserve(iccHeroic, owned, used));
    assert(!Reserve(iccHeroic, owned, used));
    counts[normal] = counts[heroicMark] = 0;
    counts[heroic] = 1;
    assert(!HasCosts(iccHeroic, owned, Mode::Redeem));
    assert(!HasCosts(iccHeroic, owned, Mode::Award));

    // Repeated/malformed rows must never be charged twice. Missing material stays in inventory.
    assert(!HasCosts({{token, 1, false}, {token, 1, false}}, owned, Mode::Roll, token));
    assert(!HasCosts({{token, 0, false}}, owned, Mode::Roll, token));
    assert(!HasCosts({{0, 1, true}}, owned, Mode::Plan, 0, true));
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
