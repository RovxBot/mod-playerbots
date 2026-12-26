/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_REAGENTBASKET_H
#define PLAYERBOTS_REAGENTBASKET_H

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace ProfessionPlanning
{
struct Lot
{
    uint32_t Index;
    uint32_t Count;
    uint32_t Buyout;
};

struct Basket
{
    std::vector<uint32_t> Indices;
    uint64_t Count = 0;
    uint64_t Cost = 0;
};

// Bounded heuristic, not a knapsack search. Try the best standalone lot and
// three cheap orderings of the eligible lots. Never buy more than twice the
// shortage or exceed the remaining shared order and gold budgets.
inline std::optional<Basket> SelectReagentBasket(std::vector<Lot> lots, uint32_t needed, uint32_t maxOrders,
                                                 uint64_t budget)
{
    if (!needed || !maxOrders || !budget)
        return std::nullopt;

    uint64_t const limit = uint64_t(needed) * 2;
    std::erase_if(lots, [&](Lot const& lot) {
        return !lot.Count || !lot.Buyout || lot.Count > limit || lot.Buyout > budget;
    });
    std::optional<Basket> best;
    auto consider = [&](Basket const& basket)
    {
        if (basket.Count >= needed &&
            (!best || basket.Cost < best->Cost || (basket.Cost == best->Cost && basket.Count < best->Count)))
            best = basket;
    };
    for (Lot const& lot : lots)
        if (lot.Count >= needed)
            consider({{lot.Index}, lot.Count, lot.Buyout});

    auto greedy = [&](auto compare)
    {
        std::sort(lots.begin(), lots.end(), compare);
        Basket basket;
        for (Lot const& lot : lots)
        {
            if (basket.Indices.size() >= maxOrders || basket.Count >= needed)
                break;
            if (lot.Count > limit - basket.Count || lot.Buyout > budget - basket.Cost ||
                std::find(basket.Indices.begin(), basket.Indices.end(), lot.Index) != basket.Indices.end())
                continue;
            basket.Indices.push_back(lot.Index);
            basket.Count += lot.Count;
            basket.Cost += lot.Buyout;
        }
        consider(basket);
    };
    greedy([](Lot const& a, Lot const& b) {
        uint64_t const left = uint64_t(a.Buyout) * b.Count;
        uint64_t const right = uint64_t(b.Buyout) * a.Count;
        return left != right ? left < right : a.Index < b.Index;
    });
    greedy([](Lot const& a, Lot const& b) {
        return a.Buyout != b.Buyout ? a.Buyout < b.Buyout : a.Index < b.Index;
    });
    greedy([](Lot const& a, Lot const& b) {
        return a.Count != b.Count ? a.Count > b.Count : a.Index < b.Index;
    });
    return best;
}
}  // namespace ProfessionPlanning

#endif
