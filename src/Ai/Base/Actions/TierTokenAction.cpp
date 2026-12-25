/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TierTokenAction.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "DBCStores.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "RandomItemMgr.h"
#include "StatsWeightCalculator.h"
#include "WorldPacket.h"
#include "WorldSession.h"

namespace
{
struct TierReward
{
    uint32 ItemId;
    uint32 ExtendedCost;
};

// Populated on startup, before map updates begin; readers never modify this cache.
std::unordered_map<uint32, std::vector<TierReward>> tierTokenRewards;
std::unordered_set<uint32> tierRequirements;

bool IsTierToken(ItemTemplate const* item)
{
    return item && item->Class == ITEM_CLASS_MISC && item->SubClass == ITEM_SUBCLASS_JUNK &&
           item->Quality == ITEM_QUALITY_EPIC && item->GetMaxStackSize() == 1;
}

bool CanAffordTierReward(Player* bot, uint32 tokenId, TierReward const& reward)
{
    ItemExtendedCostEntry const* cost = sItemExtendedCostStore.LookupEntry(reward.ExtendedCost);
    if (!cost || cost->reqhonorpoints || cost->reqarenapoints || cost->reqpersonalarenarating)
        return false;

    bool hasToken = false;
    for (uint8 i = 0; i < MAX_ITEM_EXTENDED_COST_REQUIREMENTS; ++i)
    {
        uint32 const entry = cost->reqitem[i];
        if (!entry)
            continue;
        uint32 const count = cost->reqitemcount[i];
        if (!count || !bot->HasItemCount(entry, count))
            return false;
        // Reject malformed costs where two rows could pass against the same stack.
        for (uint8 previous = 0; previous < i; ++previous)
            if (cost->reqitem[previous] == entry)
                return false;

        if (entry == tokenId)
        {
            if (count != 1)
                return false;
            hasToken = true;
            continue;
        }

        ItemTemplate const* part = sObjectMgr->GetItemTemplate(entry);
        if (!part || entry == reward.ItemId)
            return false;
        if (part->Class == ITEM_CLASS_ARMOR)
        {
            // Never choose between two copies with different gems or enchants.
            if (!part->ItemSet || count != 1 || bot->GetItemCount(entry) != 1)
                return false;
            Item* base = bot->GetItemByEntry(entry);
            if (!base || (base->IsEquipped() && bot->CanUnequipItem(base->GetPos(), false) != EQUIP_ERR_OK))
                return false;
        }
    }

    return hasToken && !bot->HasItemCount(reward.ItemId, 1, true) &&
           bot->CanTakeMoreSimilarItems(reward.ItemId, 1) == EQUIP_ERR_OK;
}

TierReward const* SelectTierReward(Player* bot, uint32 tokenId)
{
    PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
    if (!botAI)
        return nullptr;

    auto const tokenRewards = tierTokenRewards.find(tokenId);
    if (tokenRewards == tierTokenRewards.end())
        return nullptr;

    float bestScore = std::numeric_limits<float>::lowest();
    TierReward const* bestReward = nullptr;
    StatsWeightCalculator calculator(bot, true);
    calculator.SetItemSetBonus(true);
    calculator.SetOverflowPenalty(false);

    for (TierReward const& candidate : tokenRewards->second)
    {
        ItemTemplate const* reward = sObjectMgr->GetItemTemplate(candidate.ItemId);
        if (!reward || bot->CanUseItem(reward) != EQUIP_ERR_OK ||
            !sRandomItemMgr.CanEquipArmor(reward, bot->getClass(), bot->GetLevel()) ||
            !CanAffordTierReward(bot, tokenId, candidate))
            continue;

        uint8 const slot = botAI->FindEquipSlot(reward, NULL_SLOT, true);
        if (slot == NULL_SLOT)
            continue;

        float const score = calculator.CalculateItem(candidate.ItemId, 0, slot);
        if (score <= 0.0f)
            continue;

        // Redemption uses the spec and set score. The equip action applies its own upgrade threshold.
        if (score > bestScore)
        {
            bestScore = score;
            bestReward = &candidate;
        }
    }

    return bestReward;
}

bool ConvertTierToken(Player* bot, Item* token)
{
    uint32 const tokenId = token->GetEntry();
    TierReward const* selected = SelectTierReward(bot, tokenId);
    if (!selected)
        return false;

    std::unique_ptr<Item> reward(Item::CreateItem(selected->ItemId, 1, bot));
    if (!reward)
        return false;

    // Validate the replacement before consuming anything, including when the bags are full.
    ItemPosCountVec dest;
    if (bot->CanStoreItem(token->GetBagSlot(), token->GetSlot(), dest, reward.get(), true) != EQUIP_ERR_OK ||
        dest.size() != 1 || dest.front().pos != token->GetPos() || dest.front().count != 1)
        return false;

    ItemExtendedCostEntry const* cost = sItemExtendedCostStore.LookupEntry(selected->ExtendedCost);
    bot->DestroyItem(token->GetBagSlot(), token->GetSlot(), true);
    for (uint8 requirement = 0; requirement < MAX_ITEM_EXTENDED_COST_REQUIREMENTS; ++requirement)
        if (cost->reqitem[requirement] && cost->reqitem[requirement] != tokenId)
            bot->DestroyItemCount(cost->reqitem[requirement], cost->reqitemcount[requirement], true);

    Item* storedReward = bot->StoreItem(dest, reward.release(), true);
    bot->AdditionalSavingAddMask(ADDITIONAL_SAVING_INVENTORY_AND_GOLD);
    bot->ItemAddedQuestCheck(selected->ItemId, 1);
    bot->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_RECEIVE_EPIC_ITEM, selected->ItemId, 1);
    bot->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_OWN_ITEM, selected->ItemId, 1);
    bot->SendNewItem(storedReward, 1, true, false);
    LOG_DEBUG("playerbots", "Converted tier token {} into reward {} for bot {}", tokenId, selected->ItemId,
              bot->GetName());
    return true;
}
}  // namespace

bool IsConvertibleTierToken(uint32 entry)
{
    return tierTokenRewards.find(entry) != tierTokenRewards.end();
}

bool TryConvertTierToken(Player* bot, Item* token)
{
    PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
    if (!botAI || !sPlayerbotAIConfig.AutoConvertTierTokens || !bot->GetSession() ||
        !bot->GetSession()->IsHeadless() || IsSelfBot(bot) || !token || token->GetOwner() != bot ||
        !Player::IsInventoryPos(token->GetBagSlot(), token->GetSlot()) || token->GetCount() != 1 ||
        bot->GetItemByPos(token->GetBagSlot(), token->GetSlot()) != token || !bot->IsAlive() || !bot->IsInWorld() ||
        bot->IsBeingTeleported() || bot->IsInCombat() || bot->GetTradeData() || !ConvertTierToken(bot, token))
        return false;

    botAI->DoSpecificAction("equip upgrades packet action", Event(), true);
    return true;
}

void InitializeTierTokenRewards()
{
    for (auto const& [entry, creature] : *sObjectMgr->GetCreatureTemplates())
    {
        VendorItemData const* vendor = sObjectMgr->GetNpcVendorItemList(entry);
        if (!vendor)
            continue;

        for (uint32 slot = 0; slot < vendor->GetItemCount(); ++slot)
        {
            VendorItem const* vendorItem = vendor->GetItem(slot);
            ItemTemplate const* reward = sObjectMgr->GetItemTemplate(vendorItem->item);
            ItemExtendedCostEntry const* cost = sItemExtendedCostStore.LookupEntry(vendorItem->ExtendedCost);
            if (!cost || !reward || reward->Class != ITEM_CLASS_ARMOR || !reward->ItemSet ||
                (vendorItem->IsGoldRequired(reward) && reward->BuyPrice) || cost->reqhonorpoints ||
                cost->reqarenapoints || cost->reqpersonalarenarating)
                continue;

            for (uint8 requirement = 0; requirement < MAX_ITEM_EXTENDED_COST_REQUIREMENTS; ++requirement)
            {
                uint32 const tokenId = cost->reqitem[requirement];
                if (cost->reqitemcount[requirement] != 1 || !IsTierToken(sObjectMgr->GetItemTemplate(tokenId)))
                    continue;

                for (uint8 i = 0; i < MAX_ITEM_EXTENDED_COST_REQUIREMENTS; ++i)
                    if (cost->reqitem[i])
                        tierRequirements.insert(cost->reqitem[i]);

                auto& rewards = tierTokenRewards[tokenId];
                if (std::none_of(rewards.begin(), rewards.end(),
                                 [vendorItem](TierReward const& candidate)
                                 {
                                     return candidate.ItemId == vendorItem->item &&
                                            candidate.ExtendedCost == vendorItem->ExtendedCost;
                                 }))
                    rewards.push_back({vendorItem->item, vendorItem->ExtendedCost});
            }
        }
    }

    for (auto& [tokenId, rewards] : tierTokenRewards)
        std::sort(rewards.begin(), rewards.end(),
                  [](TierReward const& left, TierReward const& right)
                  {
                      return left.ItemId < right.ItemId ||
                             (left.ItemId == right.ItemId && left.ExtendedCost < right.ExtendedCost);
                  });

    LOG_INFO("playerbots", "Loaded tier-token rewards for {} tokens", tierTokenRewards.size());
}

void ScheduleTierTokenConversion(Player* bot, Item* token)
{
    if (!bot || !token || !sPlayerbotAIConfig.AutoConvertTierTokens ||
        tierTokenRewards.find(token->GetEntry()) == tierTokenRewards.end())
        return;

    // The loot path still owns the item pointer. The next AI update reads the bags afresh.
    if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
        botAI->RequestTierTokenCheck();
}

void ScheduleTierTokenConversionFromPacket(Player* bot, WorldPacket const& packet)
{
    if (!bot || !sPlayerbotAIConfig.AutoConvertTierTokens || packet.GetOpcode() != SMSG_ITEM_PUSH_RESULT)
        return;

    WorldPacket award(packet);
    award.rpos(0);
    ObjectGuid owner;
    uint32 received;
    uint32 created;
    uint32 sendChatMessage;
    uint8 bag;
    uint32 slot;
    uint32 entry;
    award >> owner >> received >> created >> sendChatMessage >> bag >> slot >> entry;
    if (owner == bot->GetGUID() && tierRequirements.count(entry))
        if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
            botAI->RequestTierTokenCheck();
}
