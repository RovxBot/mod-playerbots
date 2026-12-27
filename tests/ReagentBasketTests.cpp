/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */
#include "../src/Mgr/Profession/ReagentBasket.h"

#include <cassert>
#include <set>

using ProfessionPlanning::Lot;
using ProfessionPlanning::SelectReagentBasket;

int main()
{
    auto multi = SelectReagentBasket({{0, 2, 4}, {1, 3, 6}, {2, 5, 20}}, 5, 4, 20);
    assert(multi && multi->Count == 5 && multi->Cost == 10 && multi->Indices.size() == 2);

    auto cheapSingle = SelectReagentBasket({{0, 2, 5}, {1, 3, 6}, {2, 5, 9}}, 5, 4, 20);
    assert(cheapSingle && cheapSingle->Indices == std::vector<uint32_t>{2});

    assert(!SelectReagentBasket({{0, 2, 5}, {1, 3, 6}}, 5, 1, 20));
    assert(!SelectReagentBasket({{0, 2, 5}, {1, 3, 6}}, 5, 4, 10));
    assert(!SelectReagentBasket({{0, 11, 1}}, 5, 4, 100));
    assert(!SelectReagentBasket({{0, 2, 1}, {0, 2, 1}}, 4, 4, 100));
    assert(!SelectReagentBasket({{0, 4, 0}}, 4, 4, 100));
    assert(!SelectReagentBasket({}, 4, 4, 100));

    auto nearLimit = SelectReagentBasket({{0, 3, 1}, {1, 6, 2}, {2, 2, 3}}, 5, 2, 50);
    assert(nearLimit && nearLimit->Cost == 2 && nearLimit->Count == 6);

    // Check combined caps over many varied, deterministic candidate sets.
    for (uint32_t seed = 1; seed < 500; ++seed)
    {
        std::vector<Lot> lots;
        for (uint32_t i = 0; i < 32; ++i)
            lots.push_back({i, 1 + (seed * (i + 1)) % 20, 1 + (seed * (i + 3)) % 100});
        uint32_t const need = 1 + seed % 40;
        uint32_t const cap = 1 + seed % 4;
        uint32_t const money = 1 + seed % 300;
        auto basket = SelectReagentBasket(lots, need, cap, money);
        if (!basket)
            continue;
        assert(basket->Indices.size() <= cap);
        assert(basket->Count >= need && basket->Count <= 2 * need);
        assert(basket->Cost <= money);
        std::set<uint32_t> ids(basket->Indices.begin(), basket->Indices.end());
        assert(ids.size() == basket->Indices.size());
        uint64_t count = 0;
        uint64_t cost = 0;
        for (uint32_t index : basket->Indices)
        {
            count += lots[index].Count;
            cost += lots[index].Buyout;
        }
        assert(count == basket->Count && cost == basket->Cost);
    }
}
