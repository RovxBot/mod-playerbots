/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_RAIDREWARDPOLICY_H
#define PLAYERBOTS_RAIDREWARDPOLICY_H

#include <cstddef>
#include <cstdint>
#include <vector>
#include <unordered_map>

namespace Playerbots::RaidRewards
{
struct Cost
{
    std::uint32_t Entry;
    std::uint32_t Count;
    bool Farmable;
};

enum class Mode
{
    Redeem,
    Award,
    Roll,
    Plan
};

// A roll provides only the offered item. A quest material may be collected later.
template <class Count>
bool HasCosts(std::vector<Cost> const& costs, Count owned, Mode mode, std::uint32_t offered = 0,
              bool allowFarmable = false)
{
    for (std::size_t i = 0; i < costs.size(); ++i)
    {
        Cost const& cost = costs[i];
        if (!cost.Entry || !cost.Count)
            return false;
        for (std::size_t j = 0; j < i; ++j)
            if (costs[j].Entry == cost.Entry)
                return false;

        std::uint64_t available = owned(cost.Entry);
        if (mode == Mode::Roll && cost.Entry == offered)
            ++available;
        if (available < cost.Count &&
            !((mode == Mode::Roll || mode == Mode::Plan) && allowFarmable && cost.Farmable))
            return false;
    }
    return !costs.empty();
}

// Reserve budget for already held awards before evaluating another roll.
using Budget = std::unordered_map<std::uint32_t, std::uint32_t>;

template <class Count>
std::uint32_t Remaining(Budget const& used, Count owned, std::uint32_t id)
{
    auto const found = used.find(id);
    auto const count = owned(id);
    return found == used.end() ? count : (found->second < count ? count - found->second : 0);
}

template <class Count>
bool Reserve(std::vector<Cost> const& costs, Count owned, Budget& used)
{
    if (!HasCosts(costs, [&](std::uint32_t id) { return Remaining(used, owned, id); }, Mode::Redeem))
        return false;
    for (Cost const& cost : costs)
        used[cost.Entry] += cost.Count;
    return true;
}

// Place the preflighted reward before committing the exact payment.
template <class Place, class Pay>
bool CommitPreparedExchange(Place place, Pay pay)
{
    if (!place())
        return false;
    pay();
    return true;
}

// A headless session without an attached AI is not an active playerbot.
inline bool CanReconcile(bool enabled, bool aiAttached, bool headless)
{
    return enabled && aiAttached && headless;
}

// A new roll needs a positive upgrade; an already owned award can be
// converted into valid gear even if it is not an immediate upgrade.
inline bool AcceptGain(Mode mode, float gain)
{
    return mode == Mode::Award || gain > 0.0f;
}

inline bool PreferAward(float gain, std::uint32_t item, float bestGain, std::uint32_t bestItem)
{
    return !bestItem || gain > bestGain || (gain == bestGain && item < bestItem);
}

inline float UpgradeGain(float candidate, float bestOwned)
{
    return candidate > bestOwned ? candidate - bestOwned : 0.0f;
}

inline bool Prefer(float gain, std::uint32_t item, float bestGain, std::uint32_t bestItem)
{
    return gain > 0.0f && (gain > bestGain || (gain == bestGain && item < bestItem));
}
}  // namespace Playerbots::RaidRewards

#endif
