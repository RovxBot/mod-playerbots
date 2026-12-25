/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TierTokenAction.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Bag.h"
#include "Creature.h"
#include "ConditionMgr.h"
#include "DBCStores.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "QuestDef.h"
#include "RaidRewardPolicy.h"
#include "RandomItemMgr.h"
#include "ReputationMgr.h"
#include "StatsWeightCalculator.h"
#include "WorldPacket.h"
#include "WorldSession.h"

namespace
{
using Playerbots::RaidRewards::Budget;
using Playerbots::RaidRewards::Cost;
using Playerbots::RaidRewards::Mode;

enum class Source
{
    Vendor,
    Quest
};

struct Reward
{
    Source Type;
    uint32 ItemId;
    uint32 SourceId; // Creature entry or quest ID.
    uint32 CostId;   // Extended cost or quest reward choice index.
    std::vector<Cost> Costs;
};

struct Plan
{
    Reward const* Choice = nullptr;
    float Gain = 0.0f;
    uint8 Slot = NULL_SLOT;
};

// Immutable after startup. Index by every required item, not by a raid name.
std::vector<Reward> rewards;
std::unordered_map<uint32, std::vector<size_t>> byCost;
std::unordered_set<uint32> vendorRewards;
std::unordered_set<uint32> rewardOutputs;
std::unordered_set<uint32> rewardQuests;
std::unordered_map<uint32, std::vector<uint32>> questStarters;
std::unordered_map<uint32, std::vector<uint32>> questEnders;

bool IsHeadlessRewardCharacter(Player* bot)
{
    return bot && sPlayerbotAIConfig.AutoConvertTierTokens && bot->GetSession() &&
           bot->GetSession()->IsHeadless();
}

bool IsGear(ItemTemplate const* proto)
{
    return proto && (proto->Class == ITEM_CLASS_ARMOR || proto->Class == ITEM_CLASS_WEAPON) &&
           proto->InventoryType != INVTYPE_NON_EQUIP;
}

bool IsQuestToken(ItemTemplate const* proto)
{
    return proto && !IsGear(proto) && proto->Quality >= ITEM_QUALITY_RARE &&
           (proto->Bonding == BIND_WHEN_PICKED_UP || proto->Class == ITEM_CLASS_QUEST ||
            (proto->Class == ITEM_CLASS_MISC && proto->Quality == ITEM_QUALITY_EPIC));
}

bool IsAwardCost(Cost const& cost)
{
    return cost.Count == 1 && !cost.Farmable && IsQuestToken(sObjectMgr->GetItemTemplate(cost.Entry));
}

bool HasOwnedAward(Player* bot, Reward const& reward)
{
    return std::any_of(reward.Costs.begin(), reward.Costs.end(),
                       [bot](Cost const& cost) { return IsAwardCost(cost) && bot->HasItemCount(cost.Entry, 1, true); });
}

void AddReward(Reward reward)
{
    if (reward.Costs.empty())
        return;
    for (size_t i = 0; i < reward.Costs.size(); ++i)
    {
        Cost const& cost = reward.Costs[i];
        if (!cost.Entry || !cost.Count || cost.Entry == reward.ItemId || !sObjectMgr->GetItemTemplate(cost.Entry))
            return;
        for (size_t j = 0; j < i; ++j)
            if (reward.Costs[j].Entry == cost.Entry)
                return;
    }

    size_t const index = rewards.size();
    for (Cost const& cost : reward.Costs)
        byCost[cost.Entry].push_back(index);
    rewardOutputs.insert(reward.ItemId);
    if (reward.Type == Source::Quest)
        rewardQuests.insert(reward.SourceId);
    else
        vendorRewards.insert(reward.ItemId);
    rewards.push_back(std::move(reward));
}

template <class Visit>
void VisitBags(Player* bot, Visit visit)
{
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            visit(item);

    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
        if (Bag* bag = static_cast<Bag*>(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot)))
            for (uint32 index = 0; index < bag->GetBagSize(); ++index)
                if (Item* item = bag->GetItemByPos(index))
                    visit(item);
}

FactionTemplateEntry const* FriendlySource(Player* bot, uint32 entry)
{
    CreatureTemplate const* source = sObjectMgr->GetCreatureTemplate(entry);
    if (!source)
        return nullptr;
    FactionTemplateEntry const* faction = sFactionTemplateStore.LookupEntry(source->faction);
    if (!faction || Unit::GetFactionReactionTo(bot->GetFactionTemplateEntry(), faction) < REP_NEUTRAL)
        return nullptr;
    if (FactionEntry const* reputation = sFactionStore.LookupEntry(faction->faction))
        if (reputation->CanHaveReputation() && bot->GetReputationRank(faction->faction) < REP_NEUTRAL)
            return nullptr;
    return faction;
}

bool HasFriendlyQuestSource(Player* bot, uint32 quest,
                            std::unordered_map<uint32, std::vector<uint32>> const& relations)
{
    auto const found = relations.find(quest);
    if (found == relations.end())
        return false;
    return std::any_of(found->second.begin(), found->second.end(),
                       [bot](uint32 entry) { return FriendlySource(bot, entry) != nullptr; });
}

bool VendorTerms(Player* bot, Reward const& reward, uint32& price)
{
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(reward.ItemId);
    FactionTemplateEntry const* faction = FriendlySource(bot, reward.SourceId);
    VendorItemData const* list = sObjectMgr->GetNpcVendorItemList(reward.SourceId);
    if (!proto || !faction || !list || proto->BuyCount != 1)
        return false;

    for (uint32 slot = 0; slot < list->GetItemCount(); ++slot)
    {
        VendorItem const* item = list->GetItem(slot);
        if (!item || item->item != reward.ItemId || item->ExtendedCost != reward.CostId || item->maxcount)
            continue;
        // A source-dependent condition without an NPC target fails closed.
        if (!sConditionMgr->IsObjectMeetToConditions(
                bot, sConditionMgr->GetConditionsForNpcVendorEvent(reward.SourceId, reward.ItemId)))
            continue;
        price = item->IsGoldRequired(proto)
                    ? uint32(std::floor(double(proto->BuyPrice) * bot->GetReputationPriceDiscount(faction)))
                    : 0;
        return price <= uint32(std::numeric_limits<int32>::max()) && bot->GetMoney() >= price;
    }
    return false;
}

// Class/race compatibility is stable across the acquisition and exchange
// phases. Reputation, money, quest status prerequisites and possession are not.
bool CompatibleReward(Player* bot, Reward const& reward)
{
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(reward.ItemId);
    if (!IsGear(proto) || !(proto->AllowableClass & bot->getClassMask()) ||
        !(proto->AllowableRace & bot->getRaceMask()) || bot->HasItemCount(reward.ItemId, 1, true))
        return false;
    if (reward.Type == Source::Quest)
    {
        Quest const* quest = sObjectMgr->GetQuestTemplate(reward.SourceId);
        if (!quest || !bot->SatisfyQuestClass(quest, false) || !bot->SatisfyQuestRace(quest, false) ||
            (!quest->IsRepeatable() && bot->GetQuestRewardStatus(reward.SourceId)))
            return false;
    }
    return true;
}

bool PlanEligible(Player* bot, Reward const& reward)
{
    if (!CompatibleReward(bot, reward))
        return false;
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(reward.ItemId);
    if (proto->RequiredLevel > bot->GetLevel())
        return false;

    // Class-specific tier gear has its own class mask. For general armor
    // avoid rolling for incompatible armor types; jewelry and cloaks are exempt.
    uint32 const allowedClasses = proto->AllowableClass & CLASSMASK_ALL_PLAYABLE;
    if (allowedClasses == CLASSMASK_ALL_PLAYABLE &&
        proto->Class == ITEM_CLASS_ARMOR && proto->SubClass != ITEM_SUBCLASS_ARMOR_MISC &&
        proto->InventoryType != INVTYPE_CLOAK &&
        !(bot->getClass() == CLASS_DEATH_KNIGHT && proto->SubClass == ITEM_SUBCLASS_ARMOR_PLATE) &&
        !sRandomItemMgr.CanEquipArmor(proto, bot->getClass(), bot->GetLevel()))
        return false;
    if (proto->Class == ITEM_CLASS_WEAPON && !sRandomItemMgr.CanEquipWeapon(proto, bot->getClass()))
        return false;
    return true;
}

bool QuestEligible(Player* bot, Quest const* quest)
{
    if (!quest || !bot->SatisfyQuestClass(quest, false) || !bot->SatisfyQuestRace(quest, false) ||
        !bot->SatisfyQuestLevel(quest, false) || !bot->SatisfyQuestSkill(quest, false))
        return false;
    if (!quest->IsRepeatable() && bot->GetQuestRewardStatus(quest->GetQuestId()))
        return false;
    if (quest->GetRewOrReqMoney() < 0 && bot->GetMoney() < uint32(-int64(quest->GetRewOrReqMoney())))
        return false;
    if (quest->GetRepObjectiveFaction() &&
        bot->GetReputationMgr().GetReputation(quest->GetRepObjectiveFaction()) < quest->GetRepObjectiveValue())
        return false;

    uint32 const id = quest->GetQuestId();
    if (!HasFriendlyQuestSource(bot, id, questEnders))
        return false;
    QuestStatus const status = bot->GetQuestStatus(id);
    return status == QUEST_STATUS_INCOMPLETE || status == QUEST_STATUS_COMPLETE ||
           (HasFriendlyQuestSource(bot, id, questStarters) && bot->CanTakeQuest(quest, false));
}

bool Eligible(Player* bot, Reward const& reward)
{
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(reward.ItemId);
    if (!PlanEligible(bot, reward) || bot->CanUseItem(proto) != EQUIP_ERR_OK)
        return false;
    if (proto->RequiredReputationFaction &&
        (!sFactionStore.LookupEntry(proto->RequiredReputationFaction) ||
         bot->GetReputationRank(proto->RequiredReputationFaction) <
             static_cast<ReputationRank>(proto->RequiredReputationRank)))
        return false;
    if (reward.Type == Source::Quest)
        return QuestEligible(bot, sObjectMgr->GetQuestTemplate(reward.SourceId));
    uint32 price = 0;
    return VendorTerms(bot, reward, price);
}

bool Affordable(Player* bot, Reward const& reward, Mode mode, uint32 offered, Budget const& used)
{
    bool const planning = Playerbots::RaidRewards::IsPlanning(mode);
    auto const owned = [bot, planning](uint32 id) { return bot->GetItemCount(id, planning); };
    if (!Playerbots::RaidRewards::HasCosts(
            reward.Costs, [&](uint32 id) { return Playerbots::RaidRewards::Remaining(used, owned, id); },
            mode, offered))
        return false;

    if (planning)
        return true;

    for (Cost const& cost : reward.Costs)
    {
        ItemTemplate const* part = sObjectMgr->GetItemTemplate(cost.Entry);
        if (!part || cost.Entry == reward.ItemId)
            return false;
        if (IsGear(part))
        {
            // Avoid any ambiguous destruction of an enchanted copy.
            if (cost.Count != 1 || bot->GetItemCount(cost.Entry) != 1)
                return false;
            Item* base = bot->GetItemByEntry(cost.Entry);
            if (!base || base->IsInTrade() ||
                (base->IsEquipped() && bot->CanUnequipItem(base->GetPos(), false) != EQUIP_ERR_OK))
                return false;
        }
    }
    return true;
}

// Compare rewards against the equipped item and usable gear already in bags.
float ScoreGain(Player* bot, Reward const& reward, uint8 slot)
{
    PlayerbotAI* ai = GET_PLAYERBOT_AI(bot);
    StatsWeightCalculator calc(bot, true);
    calc.SetItemSetBonus(true);
    calc.SetOverflowPenalty(false);
    float const score = calc.CalculateItem(reward.ItemId, 0, slot);
    float baseline = 0.0f;
    if (Item* equipped = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
        baseline = calc.CalculateItem(equipped->GetEntry(), equipped->GetItemRandomPropertyId(), slot);

    // A bagged upgrade already covers this slot. Do not spend another token on it.
    VisitBags(bot, [&](Item* item)
    {
        ItemTemplate const* owned = item->GetTemplate();
        if (!IsGear(owned) || bot->CanUseItem(owned) != EQUIP_ERR_OK ||
            ai->FindEquipSlot(owned, slot, true) != slot)
            return;
        baseline = std::max(baseline, calc.CalculateItem(item->GetEntry(), item->GetItemRandomPropertyId(), slot));
    });

    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(reward.ItemId);
    if (proto->InventoryType == INVTYPE_2HWEAPON && !bot->CanTitanGrip() && slot == EQUIPMENT_SLOT_MAINHAND)
        if (Item* offhand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND))
            baseline += calc.CalculateItem(offhand->GetEntry(), offhand->GetItemRandomPropertyId(), EQUIPMENT_SLOT_OFFHAND);

    return score - baseline;
}

// A held upgrade token can make a prerequisite worth obtaining first. Only follow
// ascending gear exchanges on the same slot; every other cost must already be owned.
float ChainGain(Player* bot, Reward const& start, uint8 slot, Budget const& used, Mode mode, uint8 remaining = 4)
{
    if (!remaining)
        return 0.0f;
    auto const next = byCost.find(start.ItemId);
    if (next == byCost.end())
        return 0.0f;

    ItemTemplate const* base = sObjectMgr->GetItemTemplate(start.ItemId);
    float gain = 0.0f;
    Budget consumed = used;
    for (Cost const& cost : start.Costs)
        consumed[cost.Entry] += cost.Count;

    for (size_t index : next->second)
    {
        Reward const& upgrade = rewards[index];
        ItemTemplate const* output = sObjectMgr->GetItemTemplate(upgrade.ItemId);
        if (!output || upgrade.Type != Source::Vendor || output->ItemLevel <= base->ItemLevel ||
            !(Playerbots::RaidRewards::IsPlanning(mode) ? PlanEligible(bot, upgrade) : Eligible(bot, upgrade)) ||
            GET_PLAYERBOT_AI(bot)->FindEquipSlot(output, slot, true) != slot)
            continue;
        if (!Playerbots::RaidRewards::HasCosts(upgrade.Costs, [&](uint32 id)
            {
                if (id == start.ItemId)
                    return 1u;
                return Playerbots::RaidRewards::Remaining(consumed,
                    [bot](uint32 key) { return bot->GetItemCount(key); }, id);
            }, Playerbots::RaidRewards::IsPlanning(mode) ? Mode::Plan : Mode::Redeem))
            continue;
        gain = std::max(gain, ScoreGain(bot, upgrade, slot));
        gain = std::max(gain, ChainGain(bot, upgrade, slot, consumed, mode, remaining - 1));
    }
    return gain;
}

// Use the same spec/slot calculation for an offered token and an owned token.
Plan Evaluate(Player* bot, Reward const& reward, Mode mode, uint32 offered, uint32 excludedSlots,
              Budget const& used)
{
    bool const planning = Playerbots::RaidRewards::IsPlanning(mode);
    if (!(planning ? PlanEligible(bot, reward) : Eligible(bot, reward)) ||
        !Affordable(bot, reward, mode, offered, used))
        return {};

    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(reward.ItemId);
    uint8 const first = GET_PLAYERBOT_AI(bot)->FindEquipSlot(proto, NULL_SLOT, true);
    if (first == NULL_SLOT || first >= EQUIPMENT_SLOT_END)
        return {};

    bool const heldAward = planning && HasOwnedAward(bot, reward);
    Plan best;
    for (uint8 slot = 0; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        if (GET_PLAYERBOT_AI(bot)->FindEquipSlot(proto, slot, true) != slot ||
            (excludedSlots & (uint32(1) << slot)) ||
            (slot == EQUIPMENT_SLOT_OFFHAND && bot->IsTwoHandUsed()))
            continue;

        float gain = ScoreGain(bot, reward, slot);
        float const chain = ChainGain(bot, reward, slot, used, mode);
        if (chain > 0.0f)
            gain = std::max(gain, chain);
        if (Playerbots::RaidRewards::AcceptGain(mode, gain, heldAward) && (!best.Choice || gain > best.Gain))
            best = {&reward, gain, slot};
    }
    return best;
}

Plan Select(Player* bot, std::vector<size_t> const& indices, Mode mode, uint32 offered = 0,
            uint32 excludedSlots = 0, Budget const& used = {})
{
    Plan best;
    for (size_t index : indices)
    {
        Plan const candidate = Evaluate(bot, rewards[index], mode, offered, excludedSlots, used);
        if (candidate.Choice && Playerbots::RaidRewards::PreferAward(candidate.Gain, candidate.Choice->ItemId,
                best.Gain, best.Choice ? best.Choice->ItemId : 0))
            best = candidate;
    }
    return best;
}

std::vector<size_t> OwnedCandidates(Player* bot)
{
    std::unordered_set<size_t> seen;
    std::vector<size_t> result;
    VisitBags(bot, [&](Item* item)
    {
        auto const found = byCost.find(item->GetEntry());
        if (found == byCost.end() || IsGear(item->GetTemplate()))
            return;
        for (size_t index : found->second)
            if (seen.insert(index).second)
                result.push_back(index);
    });
    std::sort(result.begin(), result.end());
    return result;
}

uint32 ReserveOwnedPlans(Player* bot, Budget& used, Budget* demand = nullptr,
                         std::unordered_set<uint32>* outputs = nullptr)
{
    std::vector<Plan> choices;
    for (size_t index : OwnedCandidates(bot))
    {
        Reward const& reward = rewards[index];
        if (!HasOwnedAward(bot, reward))
            continue;
        Plan const plan = Evaluate(bot, reward, Mode::Plan, 0, 0, used);
        if (plan.Choice)
            choices.push_back(plan);
    }
    std::stable_sort(choices.begin(), choices.end(), [](Plan const& a, Plan const& b)
    {
        return a.Gain != b.Gain ? a.Gain > b.Gain : a.Choice->ItemId < b.Choice->ItemId;
    });

    uint32 slots = 0;
    std::unordered_set<uint32> quests;
    for (Plan const& plan : choices)
    {
        Reward const& reward = *plan.Choice;
        uint32 const bit = uint32(1) << plan.Slot;
        if ((slots & bit) || (reward.Type == Source::Quest && quests.count(reward.SourceId)))
            continue;
        auto const owned = [bot](uint32 id) { return bot->GetItemCount(id, true); };
        bool const unreservedAward = std::any_of(reward.Costs.begin(), reward.Costs.end(),
            [&](Cost const& cost)
            {
                return IsAwardCost(cost) && Playerbots::RaidRewards::Remaining(used, owned, cost.Entry) > 0;
            });
        if (!unreservedAward)
            continue;
        Playerbots::RaidRewards::ReserveAvailable(reward.Costs, owned, used, demand);
        if (outputs)
            outputs->insert(reward.ItemId);
        if (plan.Gain > 0.0f)
            slots |= bit;
        if (reward.Type == Source::Quest)
            quests.insert(reward.SourceId);
    }
    return slots;
}

bool IsSafeToExchange(Player* bot)
{
    return IsRaidRewardBot(bot) && bot->IsAlive() && bot->IsInWorld() && !bot->IsBeingTeleported() &&
           !bot->IsInCombat() && !bot->GetTradeData() && !bot->GetSession()->IsLoggingOut();
}

struct Payment
{
    Item* Stack;
    uint32 Count;
};

// Resolve exact accessible stacks before any mutation. Bank contents are not payment.
bool PreparePayment(Player* bot, Reward const& reward, std::vector<Payment>& payment)
{
    for (Cost const& cost : reward.Costs)
    {
        uint32 remaining = cost.Count;
        auto addStack = [&](Item* item)
        {
            if (!remaining || !item || item->GetEntry() != cost.Entry || item->GetOwner() != bot ||
                item->IsInTrade() || (item->IsEquipped() &&
                    bot->CanUnequipItem(item->GetPos(), false) != EQUIP_ERR_OK))
                return;
            uint32 const count = std::min(remaining, item->GetCount());
            payment.push_back({item, count});
            remaining -= count;
        };
        VisitBags(bot, addStack);
        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
            addStack(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
        if (remaining)
            return false;
    }
    return true;
}

bool TryVendor(Player* bot, Reward const& reward)
{
    uint32 price = 0;
    if (!IsSafeToExchange(bot) || !Eligible(bot, reward) ||
        !Affordable(bot, reward, Mode::Redeem, 0, {}) || !VendorTerms(bot, reward, price))
        return false;

    std::vector<Payment> payment;
    if (!PreparePayment(bot, reward, payment))
        return false;

    // Require a free destination, even if the consumed token would free a slot.
    // No payment is made until the reward has been successfully placed.
    std::unique_ptr<Item> output(Item::CreateItem(reward.ItemId, 1, bot));
    if (!output)
        return false;
    ItemPosCountVec dest;
    if (bot->CanStoreItem(NULL_BAG, NULL_SLOT, dest, output.get(), false) != EQUIP_ERR_OK ||
        dest.size() != 1 || dest.front().count != 1 ||
        bot->GetItemByPos(dest.front().pos))
        return false;

    Item* stored = nullptr;
    return Playerbots::RaidRewards::CommitPreparedExchange(
        [&]()
        {
            stored = bot->StoreItem(dest, output.release(), true);
            return stored != nullptr;
        },
        [&]()
        {
            // All stacks were validated on this map thread. No asynchronous work intervenes.
            for (Payment const& part : payment)
            {
                uint32 count = part.Count;
                bot->DestroyItemCount(part.Stack, count, true);
            }
            if (price)
                bot->ModifyMoney(-static_cast<int32>(price));
            bot->AdditionalSavingAddMask(ADDITIONAL_SAVING_INVENTORY_AND_GOLD);
            bot->ItemAddedQuestCheck(reward.ItemId, 1);
            bot->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_RECEIVE_EPIC_ITEM, reward.ItemId, 1);
            bot->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_OWN_ITEM, reward.ItemId, 1);
            bot->SendNewItem(stored, 1, true, false);
        });
}

bool TryQuest(Player* bot, Reward const& reward, Creature* npc = nullptr)
{
    Quest const* quest = sObjectMgr->GetQuestTemplate(reward.SourceId);
    if (!IsSafeToExchange(bot) || !quest || !Eligible(bot, reward) ||
        !Affordable(bot, reward, Mode::Redeem, 0, {}))
        return false;
    uint32 const id = quest->GetQuestId();
    QuestStatus status = bot->GetQuestStatus(id);
    if (status == QUEST_STATUS_NONE || status == QUEST_STATUS_REWARDED)
    {
        if (!bot->CanTakeQuest(quest, false) || !bot->SatisfyQuestLog(false) ||
            !bot->CanAddQuest(quest, false))
            return false;

        if (npc && npc->hasQuest(id))
        {
            WorldPacket accept(CMSG_QUESTGIVER_ACCEPT_QUEST);
            accept << npc->GetGUID() << id << uint32(0);
            accept.rpos(0);
            bot->GetSession()->HandleQuestgiverAcceptQuestOpcode(accept);
        }
        else
        {
            if (quest->GetSrcSpell())
                return false;
            // Creature start/end relations were validated from the quest data.
            bot->AddQuest(quest, bot);
        }
        status = bot->GetQuestStatus(id);
    }

    if (status == QUEST_STATUS_INCOMPLETE && bot->CanCompleteQuest(id))
        bot->CompleteQuest(id);
    if (bot->GetQuestStatus(id) != QUEST_STATUS_COMPLETE)
        return false;

    if (!Affordable(bot, reward, Mode::Redeem, 0, {}) ||
        !bot->CanRewardQuest(quest, reward.CostId, false))
        return false;

    uint32 const previous = bot->GetItemCount(reward.ItemId);
    if (npc)
        bot->RewardQuest(quest, reward.CostId, npc, true);
    else
        bot->RewardQuest(quest, reward.CostId, bot, true);
    return bot->GetItemCount(reward.ItemId) > previous;
}
}  // namespace

bool IsRaidRewardBot(Player* bot)
{
    return bot && Playerbots::RaidRewards::CanReconcile(
                      sPlayerbotAIConfig.AutoConvertTierTokens, GET_PLAYERBOT_AI(bot) != nullptr,
                      bot->GetSession() && bot->GetSession()->IsHeadless());
}

bool IsRaidRewardRequirement(uint32 entry)
{
    return byCost.count(entry) != 0;
}

bool IsConvertibleTierToken(uint32 entry)
{
    return byCost.find(entry) != byCost.end() && !IsGear(sObjectMgr->GetItemTemplate(entry));
}

bool IsRaidRewardQuest(uint32 quest)
{
    return rewardQuests.count(quest) != 0;
}

bool IsRaidVendorReward(uint32 entry)
{
    return vendorRewards.count(entry) != 0;
}

bool IsRaidRewardOutput(uint32 entry)
{
    return rewardOutputs.count(entry) != 0;
}

bool ShouldNeedRaidReward(Player* bot, uint32 offered)
{
    auto const found = byCost.find(offered);
    if (!IsRaidRewardBot(bot) || found == byCost.end())
        return false;
    ItemTemplate const* token = sObjectMgr->GetItemTemplate(offered);
    if (!token ||
        ((token->AllowableClass & CLASSMASK_ALL_PLAYABLE) && !(token->AllowableClass & bot->getClassMask())))
        return false;
    if (IsGear(token) && bot->CanUseItem(token) != EQUIP_ERR_OK)
        return false;

    Budget used;
    Budget demand;
    std::unordered_set<uint32> plannedOutputs;
    uint32 const slots = ReserveOwnedPlans(bot, used, &demand, &plannedOutputs);
    uint32 const count = bot->GetItemCount(offered, true);
    if (IsGear(token) && count)
        return false;
    auto const heldDemand = demand.find(offered);
    if (heldDemand != demand.end() && heldDemand->second > count)
        return true;

    // A missing part is useful before any other part is acquired. Costs
    // reserved for held awards are not counted toward an additional plan.
    auto const owned = [bot](uint32 id) { return bot->GetItemCount(id, true); };
    uint32 const remaining = Playerbots::RaidRewards::Remaining(used, owned, offered);
    for (size_t index : found->second)
    {
        Reward const& reward = rewards[index];
        if (plannedOutputs.count(reward.ItemId))
            continue;
        bool const missing = std::any_of(reward.Costs.begin(), reward.Costs.end(),
            [offered, remaining](Cost const& cost) { return cost.Entry == offered && remaining < cost.Count; });
        if (!missing)
            continue;

        // A preceding or following armor exchange may share its slot with
        // an already planned reward, e.g. normal and heroic upgrade marks.
        bool const linked = demand.count(reward.ItemId) ||
            std::any_of(reward.Costs.begin(), reward.Costs.end(),
                       [&](Cost const& cost) { return plannedOutputs.count(cost.Entry) != 0; });
        if (Evaluate(bot, reward, Mode::Roll, offered, linked ? 0 : slots, used).Choice)
            return true;
    }
    return false;
}

bool IsReservedRaidRewardItem(Player* bot, uint32 entry)
{
    auto const found = byCost.find(entry);
    if (!IsHeadlessRewardCharacter(bot) || found == byCost.end() || !bot->HasItemCount(entry, 1, true))
        return false;

    for (size_t index : found->second)
    {
        Reward const& reward = rewards[index];
        for (Cost const& cost : reward.Costs)
            if (cost.Entry == entry && IsAwardCost(cost))
                return true;
        if (CompatibleReward(bot, reward))
            return true;
    }
    return false;
}

bool PreserveRaidRewardOnReset(Player* bot, uint32 entry)
{
    return IsHeadlessRewardCharacter(bot) &&
           (IsRaidRewardOutput(entry) || IsReservedRaidRewardItem(bot, entry));
}

bool ReconcileRaidRewards(Player* bot, bool& pending)
{
    if (!IsSafeToExchange(bot))
        return false;

    std::vector<size_t> const owned = OwnedCandidates(bot);
    if (owned.empty())
        return false;

    // An already won token is an award, not a new Need roll. Prefer a real
    // upgrade, but also redeem eligible sidegrades or off-spec gear.
    std::vector<Plan> awardPlans;
    std::vector<size_t> currencyPlans;
    Budget reserved;
    bool hasAward = false;
    for (size_t index : owned)
    {
        Reward const& reward = rewards[index];
        if (!HasOwnedAward(bot, reward))
        {
            currencyPlans.push_back(index);
            continue;
        }
        hasAward = true;
        Plan const plan = Evaluate(bot, reward, Mode::Award, 0, 0, {});
        if (plan.Choice)
            awardPlans.push_back(plan);
    }

    std::stable_sort(awardPlans.begin(), awardPlans.end(), [](Plan const& left, Plan const& right)
    {
        return Playerbots::RaidRewards::PreferAward(left.Gain, left.Choice->ItemId,
                                                    right.Gain, right.Choice->ItemId);
    });

    auto redeem = [bot](Plan const& plan)
    {
        Reward const& reward = *plan.Choice;
        if (!(reward.Type == Source::Vendor ? TryVendor(bot, reward) : TryQuest(bot, reward)))
            return false;
        bot->AdditionalSavingAddMask(ADDITIONAL_SAVING_INVENTORY_AND_GOLD);
        GET_PLAYERBOT_AI(bot)->DoSpecificAction("equip upgrades packet action", Event(), true);
        LOG_DEBUG("playerbots", "Redeemed raid reward {} for {}", reward.ItemId, bot->GetName());
        return true;
    };

    pending = hasAward;
    // A blocked exchange must not prevent redemption of another owned award.
    for (Plan const& plan : awardPlans)
        if (redeem(plan))
            return true;

    // Ordinary currency is not an awarded token. Only spend it on an upgrade
    // or an affordable link in a held token's prerequisite chain.
    ReserveOwnedPlans(bot, reserved);
    Plan const currency = Select(bot, currencyPlans, Mode::Redeem, 0, 0, reserved);
    if (currency.Choice)
    {
        pending = true;
        return redeem(currency);
    }
    return false;
}

bool TryRaidRewardQuest(Player* bot, uint32 id, ObjectGuid const& giver)
{
    if (!IsSafeToExchange(bot) || !IsRaidRewardQuest(id))
        return false;

    Creature* npc = bot->GetNPCIfCanInteractWith(giver, UNIT_NPC_FLAG_QUESTGIVER);
    if (!npc || !npc->hasInvolvedQuest(id))
        return false;

    std::vector<size_t> candidates;
    for (size_t index : OwnedCandidates(bot))
        if (rewards[index].Type == Source::Quest && rewards[index].SourceId == id)
            candidates.push_back(index);

    Plan const plan = Select(bot, candidates, Mode::Award);
    if (!plan.Choice || !TryQuest(bot, *plan.Choice, npc))
        return false;

    bot->AdditionalSavingAddMask(ADDITIONAL_SAVING_INVENTORY_AND_GOLD);
    GET_PLAYERBOT_AI(bot)->RequestTierTokenCheck();
    GET_PLAYERBOT_AI(bot)->DoSpecificAction("equip upgrades packet action", Event(), true);
    return true;
}

void InitializeTierTokenRewards()
{
    if (!rewards.empty())
        return;

    for (auto const& relation : *sObjectMgr->GetCreatureQuestRelationMap())
        questStarters[relation.second].push_back(relation.first);
    for (auto const& relation : *sObjectMgr->GetCreatureQuestInvolvedRelationMap())
        questEnders[relation.second].push_back(relation.first);

    for (auto const& [entry, creature] : *sObjectMgr->GetCreatureTemplates())
    {
        VendorItemData const* vendor = sObjectMgr->GetNpcVendorItemList(entry);
        if (!vendor)
            continue;
        for (uint32 slot = 0; slot < vendor->GetItemCount(); ++slot)
        {
            VendorItem const* item = vendor->GetItem(slot);
            ItemTemplate const* output = sObjectMgr->GetItemTemplate(item->item);
            ItemExtendedCostEntry const* extended = sItemExtendedCostStore.LookupEntry(item->ExtendedCost);
            if (item->maxcount || !IsGear(output) || !output->ItemSet || output->BuyCount != 1 || !extended || extended->reqhonorpoints ||
                extended->reqarenapoints || extended->reqpersonalarenarating)
                continue;
            Reward reward{Source::Vendor, item->item, entry, item->ExtendedCost, {}};
            for (uint8 i = 0; i < MAX_ITEM_EXTENDED_COST_REQUIREMENTS; ++i)
                if (extended->reqitem[i])
                    reward.Costs.push_back({extended->reqitem[i], extended->reqitemcount[i], false});
            AddReward(std::move(reward));
        }
    }

    for (auto const& [id, quest] : sObjectMgr->GetQuestTemplates())
    {
        bool delivery = questStarters.count(id) && questEnders.count(id);
        for (uint8 i = 0; i < QUEST_OBJECTIVES_COUNT; ++i)
            if (quest->RequiredNpcOrGo[i])
                delivery = false;
        if (!delivery)
            continue;

        std::vector<Cost> costs;
        bool hasToken = false;
        for (uint8 i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
        {
            uint32 const entry = quest->RequiredItemId[i];
            if (!entry)
                continue;
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);
            bool const token = IsQuestToken(proto);
            hasToken |= token;
            costs.push_back({entry, quest->RequiredItemCount[i], proto && !token && !IsGear(proto)});
        }
        if (!hasToken)
            continue;

        uint32 const choices = quest->GetRewChoiceItemsCount();
        uint32 const count = choices ? choices : quest->GetRewItemsCount();
        for (uint32 i = 0; i < count; ++i)
        {
            uint32 const entry = choices ? quest->RewardChoiceItemId[i] : quest->RewardItemId[i];
            ItemTemplate const* output = sObjectMgr->GetItemTemplate(entry);
            if (IsGear(output) && (output->ItemSet || output->Quality >= ITEM_QUALITY_EPIC))
                AddReward({Source::Quest, entry, id, choices ? i : 0, costs});
        }
    }

    size_t vendorPaths = 0;
    size_t questPaths = 0;
    size_t armorCosts = 0;
    size_t multiCosts = 0;
    for (Reward const& reward : rewards)
    {
        if (reward.Type == Source::Vendor)
            ++vendorPaths;
        else
            ++questPaths;
        if (reward.Costs.size() > 1)
            ++multiCosts;
        if (std::any_of(reward.Costs.begin(), reward.Costs.end(),
                [](Cost const& cost) { return IsGear(sObjectMgr->GetItemTemplate(cost.Entry)); }))
            ++armorCosts;
    }
    LOG_INFO("playerbots", "Raid reward catalogue: {} vendor paths, {} quest paths, {} requirements, "
             "{} multi-cost paths, {} equipment-cost paths", vendorPaths, questPaths, byCost.size(), multiCosts,
             armorCosts);
}

void ScheduleTierTokenConversion(Player* bot, Item* token)
{
    if (IsRaidRewardBot(bot) && token && byCost.count(token->GetEntry()))
        GET_PLAYERBOT_AI(bot)->RequestTierTokenCheck();
}

void ScheduleTierTokenConversionFromPacket(Player* bot, WorldPacket const& packet)
{
    if (!IsRaidRewardBot(bot) || packet.GetOpcode() != SMSG_ITEM_PUSH_RESULT)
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
    if (owner == bot->GetGUID() && byCost.count(entry))
        GET_PLAYERBOT_AI(bot)->RequestTierTokenCheck();
}
