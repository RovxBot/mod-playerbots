/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "ProfessionActions.h"
#include "RecipeUsage.h"
#include "ProfessionTraining.h"
#include "PlayerbotFactory.h"
#include "UseItemAction.h"
#include "TierTokenAction.h"

#include <algorithm>

#include "AuctionHouseMgr.h"
#include "Bag.h"
#include "BudgetValues.h"
#include "CharacterCache.h"
#include "Containers.h"
#include "Event.h"
#include "GameObject.h"
#include "GameTime.h"
#include "ItemUsageValue.h"
#include "LootMgr.h"
#include "LootObjectStack.h"
#include "Mail.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotWorldThreadProcessor.h"
#include "Playerbots.h"
#include "QuestDef.h"
#include "SpellHistory.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "Trainer.h"
#include "WorldPacket.h"
#include "WorldSession.h"

namespace
{
constexpr uint32 MAX_PROFESSION_FAILURES = 3;
constexpr uint32 MAX_LOOT_REFINEMENTS = 4;
constexpr uint32 MAX_RECIPES_PER_RUN = 16;
constexpr uint32 MAX_TRAINER_SPELLS = 8;
constexpr uint32 MAX_TRAINER_DURATION = 10 * MINUTE * IN_MILLISECONDS;
constexpr uint32 REFINEMENT_STACK_SIZE = 5;
constexpr uint32 SPELL_MILLING = 51005;
constexpr uint32 SPELL_PROSPECTING = 31252;
constexpr uint32 AUCTION_DURATION_MINUTES = 12 * HOUR / MINUTE;
constexpr uint32 SERVICE_RESULT_DELAY_MS = 3 * IN_MILLISECONDS;
constexpr uint32 MAX_AUCTION_MAIL = 20;
constexpr uint32 MAX_AUCTION_MAIL_DURATION = 5 * MINUTE * IN_MILLISECONDS;
constexpr uint32 MAX_VENDOR_DURATION = 2 * MINUTE * IN_MILLISECONDS;
constexpr float SERVICE_DISTANCE = 3.0f;

bool HasReagents(Player* bot, ProfessionRecipe const& recipe)
{
    for (auto const& [itemId, count] : recipe.Reagents)
        if (IsReservedRaidRewardItem(bot, itemId) || !bot->HasItemCount(itemId, count))
            return false;
    return true;
}

uint32 GetAuctionAmount(PlayerbotAI* botAI, Item const* item)
{
    if (!ProfessionMgr::CanAuction(item))
        return 0;

    Player* bot = botAI->GetBot();
    ItemTemplate const* proto = item->GetTemplate();
    uint32 const itemId = item->GetEntry();
    if (IsReservedRaidRewardItem(bot, itemId))
        return 0;
    ItemUsageValue usage(botAI);
    usage.Qualify(std::to_string(itemId) + "," + std::to_string(item->GetItemRandomPropertyId()));
    ItemUsage const itemUsage = usage.Calculate();
    if (itemUsage != ITEM_USAGE_NONE && itemUsage != ITEM_USAGE_VENDOR && itemUsage != ITEM_USAGE_AH)
        return 0;

    uint32 keepCount = RecipeUsage::KeepOne(RecipeUsage::Classify(bot, proto)) ? 1u : 0u;
    for (auto const& questPair : botAI->GetCurrentQuestsRequiringItemId(itemId))
    {
        Quest const* quest = questPair.first;
        if (!quest)
            continue;
        for (uint8 index = 0; index < QUEST_ITEM_OBJECTIVES_COUNT; ++index)
            if (quest->RequiredItemId[index] == itemId)
                keepCount += quest->RequiredItemCount[index];
    }

    if (proto->Class == ITEM_CLASS_TRADE_GOODS || proto->Class == ITEM_CLASS_MISC || proto->Class == ITEM_CLASS_REAGENT)
    {
        bool const lowBagSpace = botAI->GetAiObjectContext()->GetValue<uint8>("bag space")->Get() > 50;
        if (usage.IsItemNeededForUsefullSpell(proto, lowBagSpace))
            keepCount = std::max(keepCount, 2u * proto->GetMaxStackSize());
    }

    uint32 const carried = bot->GetItemCount(itemId);
    return carried > keepCount ? std::min(item->GetCount(), carried - keepCount) : 0;
}

bool CanCollectAuctionMail(Mail const* mail, time_t now)
{
    return mail && mail->messageType == MAIL_AUCTION && mail->state != MAIL_STATE_DELETED && !mail->COD &&
           mail->deliver_time <= now && mail->expire_time > now;
}

class ProfessionBuyOperation : public PlayerbotOperation
{
public:
    ProfessionBuyOperation(ObjectGuid buyer, ObjectGuid auctioneer, uint64 generation)
        : _buyer(buyer), _auctioneer(auctioneer), _generation(generation)
    {
    }

    std::string GetName() const override { return "Profession auction buyout"; }
    ObjectGuid GetBotGuid() const override { return _buyer; }

    bool Execute() override
    {
        Player* bot = ObjectAccessor::FindPlayer(_buyer);
        PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
        if (!botAI || botAI->rpgInfo.GetStatus() != RPG_DO_PROFESSIONS)
            return false;
        ProfessionWork& work = botAI->rpgInfo.Profession;
        if (work.Generation != _generation || work.Phase != ProfessionPhase::Buy)
            return false;
        work.Waiting = false;
        if (!ProfessionMgr::CanRun(botAI) || bot->IsBeingTeleported() || bot->IsInFlight() || bot->GetLootGUID() ||
            bot->HasUnitState(UNIT_STATE_LOST_CONTROL) || bot->IsNonMeleeSpellCast(false) ||
            botAI->rpgInfo.HasStatusPersisted(ProfessionMgr::MAX_RUN_DURATION) ||
            (work.ShoppingForGear ? !sPlayerbotAIConfig.ProfessionBuyGear
                                  : !sPlayerbotAIConfig.ProfessionBuyMaterials) ||
            ProfessionMgr::HasOutstandingAuctionItems(bot))
            return false;
        Creature* auctioneer = bot->GetNPCIfCanInteractWith(_auctioneer, UNIT_NPC_FLAG_AUCTIONEER);
        if (!auctioneer || work.AuctionOrders.empty())
            return false;
        AuctionHouseEntry const* entry =
            AuctionHouseMgr::GetAuctionHouseEntryFromFactionTemplate(auctioneer->GetFaction());
        AuctionHouseObject* house = sAuctionMgr->GetAuctionsMap(auctioneer->GetFaction());
        if (!entry || !house)
            return false;
        uint32 const budget = ProfessionMgr::GetAuctionBudget(botAI);
        uint32 total = 0;
        std::vector<Item*> items;
        items.reserve(work.AuctionOrders.size());
        time_t const now = GameTime::GetGameTime().count();
        for (ProfessionAuctionOffer const& offer : work.AuctionOrders)
        {
            AuctionEntry const* auction = house->GetAuction(offer.AuctionId);
            if (offer.HouseId != entry->houseId || !auction || auction->item_guid != offer.Item ||
                auction->item_template != offer.ItemId || auction->itemCount != offer.Count ||
                auction->buyout != offer.Buyout || auction->bid >= offer.Buyout || auction->startbid > offer.Buyout ||
                auction->expire_time <= now || auction->owner == _buyer ||
                sCharacterCache->GetCharacterAccountIdByGuid(auction->owner) == bot->GetSession()->GetAccountId() ||
                offer.Buyout > budget - total)
                return false;
            Item* item = sAuctionMgr->GetAItem(offer.Item);
            if (!item || item->GetCount() != offer.Count ||
                (work.ShoppingForGear && (item->IsBroken() || !ProfessionMgr::IsGearUpgrade(botAI, offer))))
                return false;
            items.push_back(item);
            total += offer.Buyout;
        }
        uint32 limitCategory = 0;
        if (bot->CanStoreItems(items.data(), static_cast<int>(items.size()), &limitCategory) != EQUIP_ERR_OK)
            return false;

        for (ProfessionAuctionOffer const& offer : work.AuctionOrders)
        {
            // Check the full buyout immediately before the handler so the packet cannot place a bid.
            AuctionEntry const* auction = house->GetAuction(offer.AuctionId);
            if (!auction || auction->buyout != offer.Buyout || auction->bid >= offer.Buyout)
                return false;
            WorldPacket packet(CMSG_AUCTION_PLACE_BID);
            packet << _auctioneer << offer.AuctionId << offer.Buyout;
            bot->GetSession()->HandleAuctionPlaceBid(packet);
            if (house->GetAuction(offer.AuctionId))
                return false;
            work.AuctionBudget -= offer.Buyout;
            work.PurchasedItems.push_back(offer.Item);
            ProfessionMgr::RecordOutcome(ProfessionOutcome::Buyout);
            ProfessionMgr::RecordOutcome(ProfessionOutcome::PurchasedUnits, offer.Count);
        }
        work.PurchaseComplete = true;
        return true;
    }

private:
    ObjectGuid _buyer;
    ObjectGuid _auctioneer;
    uint64 _generation;
};
}  // namespace

bool ProfessionAction::isUseful()
{
    ProfessionWork const& work = botAI->rpgInfo.Profession;
    return botAI->rpgInfo.GetStatus() == RPG_DO_PROFESSIONS && work.Phase == _phase && !work.Waiting &&
           bot->IsAlive() && !bot->IsInCombat() && !bot->IsNonMeleeSpellCast(false);
}

bool ProfessionAction::isPossible()
{
    return ProfessionMgr::CanRun(botAI) && !bot->GetLootGUID() && !bot->IsBeingTeleported() && !bot->IsInFlight() &&
           !bot->HasUnitState(UNIT_STATE_LOST_CONTROL);
}

void ProfessionAction::ChangePhase(ProfessionPhase phase)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    work.Phase = phase;
    work.Destination.reset();
    work.Attempts = 0;
    work.InputsChecked = false;
    work.AuctionItemChecked = false;
}

void ProfessionAction::WaitForResult()
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    work.Waiting = true;
    ObjectGuid const botGuid = bot->GetGUID();
    uint64 const generation = work.Generation;
    botAI->AddTimedEvent(
        [botGuid, generation]()
        {
            Player* bot = ObjectAccessor::FindPlayer(botGuid);
            PlayerbotAI* ai = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
            if (ai && ai->rpgInfo.Profession.Generation == generation)
                ai->rpgInfo.Profession.Waiting = false;
        },
        SERVICE_RESULT_DELAY_MS);
}

bool ProfessionAction::Fail()
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (++work.Attempts >= MAX_PROFESSION_FAILURES)
    {
        ProfessionMgr::RecordOutcome(ProfessionOutcome::Failure);
        ProfessionMgr::Finish(botAI);
    }
    else
        botAI->SetNextCheckDelay(sPlayerbotAIConfig.RepeatDelay);
    return true;
}

bool ProfessionAction::Travel(bool& arrived)
{
    arrived = false;
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (!work.Destination)
        return Fail();
    if (work.Destination->Position.GetMapId() != bot->GetMapId())
        return work.Phase == ProfessionPhase::Train ? MoveTo2(work.Destination->Position) : Fail();
    if (bot->GetExactDist(work.Destination->Position) > SERVICE_DISTANCE)
        return MoveFarTo(work.Destination->Position);
    if (bot->isMoving())
    {
        bot->StopMoving();
        return true;
    }
    arrived = true;
    return true;
}

Creature* ProfessionAction::GetDestinationCreature() const
{
    ProfessionWork const& work = botAI->rpgInfo.Profession;
    if (!work.Destination || work.Destination->Position.GetMapId() != bot->GetMapId())
        return nullptr;
    auto const bounds = bot->GetMap()->GetCreatureBySpawnIdStore().equal_range(work.Destination->SpawnId);
    for (auto itr = bounds.first; itr != bounds.second; ++itr)
        if (itr->second && itr->second->IsAlive() && itr->second->GetEntry() == work.Destination->Entry)
            return itr->second;
    return nullptr;
}

bool ProfessionAction::PrepareSpell(ProfessionRecipe const& recipe, bool& ready)
{
    ready = false;
    if (!bot->HasSpell(recipe.SpellId) || recipe.RequiredSkill > sPlayerbotAIConfig.ProfessionMaxSkill ||
        bot->GetPureSkillValue(recipe.SkillId) < recipe.RequiredSkill)
        return Fail();
    if (recipe.Focus)
    {
        ProfessionWork& work = botAI->rpgInfo.Profession;
        if (!work.Destination)
            work.Destination = ProfessionMgr::Instance().FindFocus(bot, recipe.Focus);
        bool arrived;
        bool const result = Travel(arrived);
        if (!arrived)
            return result;
    }
    if (bot->isMoving())
    {
        bot->StopMoving();
        return true;
    }
    SpellInfo const* spell = sSpellMgr->GetSpellInfo(recipe.SpellId);
    if (!spell)
        return Fail();
    if (spell->CheckShapeshift(bot->GetShapeshiftForm()) != SPELL_CAST_OK)
    {
        bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
        return true;
    }
    if (bot->IsMounted())
    {
        bot->RemoveAurasByType(SPELL_AURA_MOUNTED);
        return true;
    }
    ItemPosCountVec destination;
    if (bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, destination, recipe.ItemId, recipe.OutputCount) != EQUIP_ERR_OK)
        return Fail();
    ready = true;
    return true;
}

bool ProfessionAction::CastStep(ProfessionStep& step, bool product)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (work.PendingOutput)
    {
        uint32 const count = bot->GetItemCount(work.PendingOutput);
        uint32 const made = count > work.BeforeCount ? count - work.BeforeCount : 0;
        work.PendingOutput = 0;
        if (!made)
            return Fail();
        if (product)
            work.Products[step.ItemId] += made;
        ProfessionMgr::RecordOutcome(product ? ProfessionOutcome::CraftedUnits : ProfessionOutcome::RefinedUnits, made);
        if (ProfessionRecipe const* recipe = ProfessionMgr::Instance().GetRecipe(step.SpellId))
        {
            uint32 const skill = bot->GetPureSkillValue(recipe->SkillId);
            if (skill > work.BeforeSkill)
                ProfessionMgr::RecordOutcome(ProfessionOutcome::SkillGains, skill - work.BeforeSkill);
        }
        --step.Count;
        work.Attempts = 0;
        work.InputsChecked = false;
        return true;
    }
    ProfessionRecipe const* recipe = ProfessionMgr::Instance().GetRecipe(step.SpellId);
    if (!recipe)
        return Fail();
    uint32 const skill = bot->GetPureSkillValue(recipe->SkillId);
    uint32 const cap = sPlayerbotAIConfig.ProfessionMaxSkill;
    if (step.SkillUp && (skill >= std::min<uint32>(cap, bot->GetPureMaxSkillValue(recipe->SkillId)) ||
                         !ItemUsageValue::SpellGivesSkillUp(step.SpellId, bot)))
    {
        step.Count = 0;
        return true;
    }
    if (skill >= cap && bot->GetPureMaxSkillValue(recipe->SkillId) > cap &&
        ItemUsageValue::SpellGivesSkillUp(step.SpellId, bot))
        return Fail();
    if (!HasReagents(bot, *recipe))
    {
        if (!work.Supplies.empty())
        {
            ChangePhase(ProfessionPhase::Supplies);
            return true;
        }
        return Fail();
    }
    work.InputsChecked = true;
    bool ready;
    bool const result = PrepareSpell(*recipe, ready);
    if (!ready)
        return result;
    uint32 const before = bot->GetItemCount(step.ItemId);
    work.BeforeSkill = bot->GetPureSkillValue(recipe->SkillId);
    Item* target = nullptr;
    if (recipe->TargetItemId)
    {
        target = bot->GetItemByEntry(recipe->TargetItemId);
        SpellInfo const* spell = sSpellMgr->GetSpellInfo(step.SpellId);
        if (!target || !spell || !target->IsFitToSpellRequirements(spell) || target->IsInTrade())
            return Fail();
    }
    if (!botAI->CastSpell(step.SpellId, bot, target))
        return Fail();
    work.PendingOutput = step.ItemId;
    work.BeforeCount = before;
    return true;
}

bool ProfessionMailAction::FinishMail()
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    work.AuctionMail.clear();
    work.MailRequest = ProfessionMailRequest::None;
    if (!work.PurchaseAttempted)
        ChangePhase(ProfessionPhase::Train);
    else if (work.ShoppingForGear)
        ProfessionMgr::Finish(botAI);
    else if (work.PurchaseComplete && work.PurchasedItems.empty())
        ChangePhase(ProfessionPhase::Refine);
    else
        ChangePhase(ProfessionPhase::Auction);
    return true;
}

bool ProfessionMailAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    time_t const now = GameTime::GetGameTime().count();
    if (!work.MailPrepared)
    {
        work.MailStarted = getMSTime();
        for (Mail const* mail : bot->GetMails())
        {
            if (!CanCollectAuctionMail(mail, now))
                continue;
            if (work.PurchaseAttempted &&
                std::none_of(mail->items.begin(), mail->items.end(),
                             [&](MailItemInfo const& attachment)
                             {
                                 auto const item = ObjectGuid::Create<HighGuid::Item>(attachment.item_guid);
                                 return std::ranges::find(work.PurchasedItems, item) != work.PurchasedItems.end();
                             }))
                continue;
            work.AuctionMail.push_back(mail->messageID);
            if (work.AuctionMail.size() >= MAX_AUCTION_MAIL)
                break;
        }
        work.MailPrepared = true;
    }
    if (GetMSTimeDiffToNow(work.MailStarted) > MAX_AUCTION_MAIL_DURATION)
        return FinishMail();
    if (work.AuctionMail.empty())
        return FinishMail();

    auto nextMail = [&]()
    {
        work.AuctionMail.pop_back();
        work.MailRequest = ProfessionMailRequest::None;
        work.Attempts = 0;
        return true;
    };
    Mail const* mail = bot->GetMail(work.AuctionMail.back());
    if (!CanCollectAuctionMail(mail, now))
        return nextMail();

    if (work.MailRequest != ProfessionMailRequest::None)
    {
        bool const completed =
            work.MailRequest == ProfessionMailRequest::Money
                ? !mail->money
                : work.MailRequest == ProfessionMailRequest::Item &&
                      std::none_of(mail->items.begin(), mail->items.end(),
                                   [&](MailItemInfo const& item) { return item.item_guid == work.MailItem; });
        if (completed)
        {
            work.Attempts = 0;
            if (work.MailRequest == ProfessionMailRequest::Item &&
                std::erase(work.PurchasedItems, ObjectGuid::Create<HighGuid::Item>(work.MailItem)) &&
                work.ShoppingForGear)
                botAI->DoSpecificAction("equip upgrades packet action", Event(), true);
        }
        else if (++work.Attempts >= MAX_PROFESSION_FAILURES)
            return nextMail();
        work.MailRequest = ProfessionMailRequest::None;
        return true;
    }

    if (!work.Destination)
        work.Destination = ProfessionMgr::Instance().FindMailbox(bot);
    if (!work.Destination || work.Destination->Position.GetMapId() != bot->GetMapId())
        return FinishMail();
    bool arrived;
    bool const result = Travel(arrived);
    if (!arrived)
        return result;

    GameObject* mailbox = nullptr;
    auto const bounds = bot->GetMap()->GetGameObjectBySpawnIdStore().equal_range(work.Destination->SpawnId);
    for (auto itr = bounds.first; itr != bounds.second; ++itr)
        if (itr->second && itr->second->GetEntry() == work.Destination->Entry)
            if (GameObject* object =
                    bot->GetGameObjectIfCanInteractWith(itr->second->GetGUID(), GAMEOBJECT_TYPE_MAILBOX))
            {
                mailbox = object;
                break;
            }
    if (!mailbox)
    {
        if (++work.Attempts >= MAX_PROFESSION_FAILURES)
            return FinishMail();
        botAI->SetNextCheckDelay(sPlayerbotAIConfig.RepeatDelay);
        return true;
    }

    WorldPacket* packet = nullptr;
    if (mail->money)
    {
        if (uint64(bot->GetMoney()) + mail->money > MAX_MONEY_AMOUNT)
            return nextMail();
        work.MailRequest = ProfessionMailRequest::Money;
        packet = new WorldPacket(CMSG_MAIL_TAKE_MONEY);
        *packet << mailbox->GetGUID() << mail->messageID;
    }
    else if (!mail->items.empty())
    {
        work.MailItem = mail->items.front().item_guid;
        Item* item = bot->GetMItem(work.MailItem);
        ItemPosCountVec destination;
        if (!item || bot->CanStoreItem(NULL_BAG, NULL_SLOT, destination, item, false) != EQUIP_ERR_OK)
            return nextMail();
        work.MailRequest = ProfessionMailRequest::Item;
        packet = new WorldPacket(CMSG_MAIL_TAKE_ITEM);
        *packet << mailbox->GetGUID() << mail->messageID << work.MailItem;
    }
    else
    {
        work.MailRequest = ProfessionMailRequest::Delete;
        packet = new WorldPacket(CMSG_MAIL_DELETE);
        *packet << mailbox->GetGUID() << mail->messageID << uint32(0);
    }
    // Mail opcodes are PROCESS_THREADUNSAFE; normal session dispatch owns the writes.
    bot->GetSession()->QueuePacket(packet);
    WaitForResult();
    return true;
}

bool ProfessionLearnAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (work.PendingRecipe)
    {
        ItemTemplate const* proto = sObjectMgr->GetItemTemplate(work.PendingRecipe);
        if (RecipeUsage::Classify(bot, proto) == RecipeUsage::State::Known)
            ProfessionMgr::RecordOutcome(ProfessionOutcome::RecipesLearned);
        else
            ProfessionMgr::RecordOutcome(ProfessionOutcome::RecipeFailures);
        work.PendingRecipe = 0;
    }
    if (bot->isMoving())
    {
        bot->StopMoving();
        return true;
    }
    if (!work.RecipesPrepared)
    {
        for (Item* item : botAI->GetInventoryItems())
            if (RecipeUsage::Classify(bot, item->GetTemplate()) == RecipeUsage::State::LearnNow)
                work.RecipeItems.push_back(item->GetGUID());
        Acore::Containers::RandomShuffle(work.RecipeItems);
        if (work.RecipeItems.size() > MAX_RECIPES_PER_RUN)
            work.RecipeItems.resize(MAX_RECIPES_PER_RUN);
        work.RecipesPrepared = true;
    }
    while (!work.RecipeItems.empty())
    {
        ObjectGuid const guid = work.RecipeItems.back();
        work.RecipeItems.pop_back();
        Item* item = bot->GetItemByGuid(guid);
        if (!item || item->IsInTrade() || IsReservedRaidRewardItem(bot, item->GetEntry()) ||
            !botAI->GetCurrentQuestsRequiringItemId(item->GetEntry()).empty())
            continue;
        uint32 const itemId = item->GetEntry();
        UseRandomRecipe learn(botAI);
        if (!learn.TryLearn(item))
            continue;
        work.PendingRecipe = itemId;
        WaitForResult();
        return true;
    }
    work.RecipesPrepared = false;
    if (work.EarlyLearn)
    {
        work.EarlyLearn = false;
        ChangePhase(ProfessionPhase::Sell);
    }
    else
        ChangePhase(ProfessionPhase::Plan);
    return true;
}

bool ProfessionTrainAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    auto finish = [&]()
    {
        ChangePhase(ProfessionPhase::Learn);
        return true;
    };
    if (!work.TrainingStarted)
        work.TrainingStarted = getMSTime();
    if (!sPlayerbotAIConfig.AutoLearnTrainerSpells || !sPlayerbotAIConfig.AllowLearnTrainerSpells ||
        work.TrainingCount >= MAX_TRAINER_SPELLS)
        return finish();
    if (GetMSTimeDiffToNow(work.TrainingStarted) >= MAX_TRAINER_DURATION)
    {
        ProfessionMgr::RecordOutcome(ProfessionOutcome::TrainerTimeouts);
        return finish();
    }
    if (!work.Destination)
    {
        FreeMoneyForValue availableBudget(botAI);
        availableBudget.Qualify(std::to_string(static_cast<uint32>(NeedMoneyFor::tradeskill)));
        uint32 const budget = std::min(availableBudget.Calculate(), bot->GetMoney());
        work.Destination = ProfessionMgr::Instance().FindTrainer(bot, budget);
    }
    if (!work.Destination)
        return finish();

    bool arrived;
    bool const result = Travel(arrived);
    if (!arrived)
        return result;
    Creature* creature = GetDestinationCreature();
    if (!creature || !bot->GetNPCIfCanInteractWith(creature->GetGUID(), UNIT_NPC_FLAG_TRAINER))
    {
        if (++work.Attempts >= MAX_PROFESSION_FAILURES)
            return finish();
        botAI->SetNextCheckDelay(sPlayerbotAIConfig.RepeatDelay);
        return true;
    }

    Trainer::Trainer* trainer = sObjectMgr->GetTrainer(creature->GetEntry());
    FreeMoneyForValue availableBudget(botAI);
    availableBudget.Qualify(std::to_string(static_cast<uint32>(NeedMoneyFor::tradeskill)));
    uint32 const budget = std::min(availableBudget.Calculate(), bot->GetMoney());
    Trainer::Spell const* spell = ProfessionMgr::SelectTrainingSpell(bot, trainer, budget);
    if (!spell)
        return finish();

    uint32 const skill = PlayerbotFactory::GetTrainerSpellTradeSkill(spell);
    uint32 const before = bot->GetPureMaxSkillValue(skill);
    uint32 const spellId = spell->SpellId;
    ++work.TrainingCount;
    trainer->TeachSpell(creature, bot, spellId);
    if (bot->GetPureMaxSkillValue(skill) > before || !trainer->CanTeachSpell(bot, spell))
    {
        ProfessionMgr::RecordOutcome(ProfessionOutcome::TrainerSpells);
        if (bot->GetPureMaxSkillValue(skill) > before)
            ProfessionMgr::RecordOutcome(ProfessionOutcome::RankUpgrades);
        work.Attempts = 0;
    }
    else
    {
        ProfessionMgr::RecordOutcome(ProfessionOutcome::Failure);
        // Do not pay repeatedly for a spell the core declined to teach.
        return finish();
    }
    botAI->SetNextCheckDelay(sPlayerbotAIConfig.GlobalCoolDown);
    return true;
}

bool ProfessionPlanAction::Execute(Event /*event*/)
{
    if (bot->isMoving())
    {
        bot->StopMoving();
        return true;
    }
    ProfessionWork& work = botAI->rpgInfo.Profession;
    uint32 const cursor = work.RecipeCursor;
    if (ProfessionMgr::Instance().BuildPlan(botAI))
    {
        // Skill progression takes priority over a speculative or useful non-skill-up craft.
        if (!work.Craft.SkillUp && sPlayerbotAIConfig.ProfessionBuyMaterials)
        {
            uint32 const nextCursor = work.RecipeCursor;
            work.RecipeCursor = cursor;
            if (!ProfessionMgr::Instance().BuildPlan(botAI, true, true))
                work.RecipeCursor = nextCursor;
        }
        return true;
    }

    if (work.Conversions < MAX_LOOT_REFINEMENTS)
    {
        auto tryItem = [&](Item* item)
        {
            if (!item || item->GetCount() < REFINEMENT_STACK_SIZE || IsReservedRaidRewardItem(bot, item->GetEntry()))
                return false;
            ItemTemplate const* proto = item->GetTemplate();
            uint32 spellId = 0;
            if (proto->HasFlag(ITEM_FLAG_IS_MILLABLE) && bot->HasSpell(SPELL_MILLING) &&
                LootTemplates_Milling.HaveLootFor(item->GetEntry()))
                spellId = SPELL_MILLING;
            else if (proto->HasFlag(ITEM_FLAG_IS_PROSPECTABLE) && bot->HasSpell(SPELL_PROSPECTING) &&
                     LootTemplates_Prospecting.HaveLootFor(item->GetEntry()))
                spellId = SPELL_PROSPECTING;
            uint32 const skillId = spellId == SPELL_MILLING ? SKILL_INSCRIPTION : SKILL_JEWELCRAFTING;
            if (!spellId || bot->GetSkillValue(skillId) < proto->RequiredSkillRank ||
                bot->GetSpellHistory()->HasCooldown(spellId))
                return false;
            if (!botAI->GetCurrentQuestsRequiringItemId(item->GetEntry()).empty())
                return false;
            work.PendingItem = item->GetGUID();
            work.PendingInput = item->GetEntry();
            work.BeforeCount = 0;
            work.Craft = {spellId, 0, 1};
            work.Reserved[item->GetEntry()] = REFINEMENT_STACK_SIZE;
            ChangePhase(ProfessionPhase::Refine);
            return true;
        };
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            if (tryItem(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot)))
                return true;
        for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
            if (Bag* bag = bot->GetBagByPos(bagSlot))
                for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                    if (tryItem(bag->GetItemByPos(slot)))
                        return true;
    }
    if (sPlayerbotAIConfig.ProfessionBuyMaterials)
    {
        uint32 const nextCursor = work.RecipeCursor;
        work.RecipeCursor = cursor;
        if (ProfessionMgr::Instance().BuildPlan(botAI, true))
            return true;
        work.RecipeCursor = nextCursor;
    }
    ChangePhase(ProfessionPhase::Auction);
    return true;
}

bool ProfessionSellAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    auto finish = [&]()
    {
        ChangePhase(ProfessionPhase::Mail);
        return true;
    };
    if (botAI->rpgInfo.HasStatusPersisted(MAX_VENDOR_DURATION))
        return finish();
    if (!work.Destination)
        work.Destination = ProfessionMgr::Instance().FindVendor(bot);
    if (!work.Destination)
        return finish();
    bool arrived;
    bool const result = Travel(arrived);
    if (!arrived)
        return result;
    Creature* vendor = GetDestinationCreature();
    if (!vendor || !bot->GetNPCIfCanInteractWith(vendor->GetGUID(), UNIT_NPC_FLAG_VENDOR))
    {
        if (++work.Attempts >= MAX_PROFESSION_FAILURES)
            return finish();
        botAI->SetNextCheckDelay(sPlayerbotAIConfig.RepeatDelay);
        return true;
    }
    botAI->DoSpecificAction("sell", Event("profession sell", "vendor"), true);
    return finish();
}

bool ProfessionRefineAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (work.PendingInput)
    {
        if (work.BeforeCount)
        {
            if (bot->GetItemCount(work.PendingInput) >= work.BeforeCount)
                return Fail();
            work.PendingInput = 0;
            work.PendingItem.Clear();
            work.Reserved.clear();
            ++work.Conversions;
            ChangePhase(ProfessionPhase::Plan);
            return true;
        }
        Item* item = bot->GetItemByGuid(work.PendingItem);
        if (!item || bot->isMoving())
        {
            bot->StopMoving();
            return item ? true : Fail();
        }
        uint32 const before = bot->GetItemCount(work.PendingInput);
        SpellInfo const* spell = sSpellMgr->GetSpellInfo(work.Craft.SpellId);
        if (!spell)
            return Fail();
        if (bot->IsMounted())
        {
            bot->RemoveAurasByType(SPELL_AURA_MOUNTED);
            return true;
        }
        if (spell->CheckShapeshift(bot->GetShapeshiftForm()) != SPELL_CAST_OK)
        {
            bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
            return true;
        }
        LootObject loot;
        loot.guid = work.PendingItem;
        context->GetValue<LootObject>("loot target")->Set(loot);
        if (!botAI->CastSpell(work.Craft.SpellId, bot, item))
            return Fail();
        work.BeforeCount = before;
        return true;
    }
    if (!work.Refinements.empty())
    {
        if (work.Refinements.front().Count)
            return CastStep(work.Refinements.front(), false);
        work.Refinements.erase(work.Refinements.begin());
        work.Destination.reset();
        return true;
    }
    ChangePhase(work.Supplies.empty() ? ProfessionPhase::Craft : ProfessionPhase::Supplies);
    return true;
}

bool ProfessionSupplyAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (work.Supplies.empty())
    {
        ChangePhase(work.Refinements.empty() ? ProfessionPhase::Craft : ProfessionPhase::Refine);
        return true;
    }
    auto supply = work.Supplies.begin();
    uint32 const itemId = supply->first;
    if (!work.Destination)
        work.Destination = ProfessionMgr::Instance().FindVendor(bot, itemId);
    bool arrived;
    bool const result = Travel(arrived);
    if (!arrived)
        return result;
    Creature* vendor = GetDestinationCreature();
    if (!vendor || !bot->GetNPCIfCanInteractWith(vendor->GetGUID(), UNIT_NPC_FLAG_VENDOR))
        return Fail();
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemId);
    VendorItemData const* items = vendor->GetVendorItems();
    if (!proto || !items || proto->BuyPrice <= 0)
        return Fail();
    for (uint32 slot = 0; slot < items->GetItemCount(); ++slot)
    {
        VendorItem const* item = items->GetItem(slot);
        if (!item || item->item != itemId || item->maxcount || item->ExtendedCost)
            continue;
        FreeMoneyForValue availableBudget(botAI);
        availableBudget.Qualify(std::to_string(static_cast<uint32>(NeedMoneyFor::tradeskill)));
        uint32 const availableMoney = availableBudget.Calculate();
        uint32 const price = uint32(proto->BuyPrice * bot->GetReputationPriceDiscount(vendor));
        if (price > availableMoney || price > bot->GetMoney())
            return Fail();
        uint32 const before = bot->GetItemCount(itemId);
        // The core's return value reports limited stock, so inventory confirms a successful purchase.
        bot->BuyItemFromVendorSlot(vendor->GetGUID(), slot, itemId, 1, NULL_BAG, NULL_SLOT);
        uint32 const after = bot->GetItemCount(itemId);
        if (after <= before)
            return Fail();
        supply->second -= std::min(supply->second, after - before);
        work.Attempts = 0;
        if (!supply->second)
        {
            work.Supplies.erase(supply);
            work.Destination.reset();
        }
        return true;
    }
    return Fail();
}

bool ProfessionCraftAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (work.Craft.Count)
        return CastStep(work.Craft, true);
    work.Reserved.clear();
    ChangePhase(ProfessionPhase::Auction);
    return true;
}

bool ProfessionAuctionAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    if (work.PendingItem)
    {
        ObjectGuid const itemGuid = work.PendingItem;
        Item* item = bot->GetItemByGuid(work.PendingItem);
        uint32 const remaining = item ? item->GetCount() : 0;
        work.PendingItem.Clear();
        if (remaining >= work.BeforeCount)
            return Fail();
        ProfessionMgr::RecordOutcome(ProfessionOutcome::ListedUnits, work.BeforeCount - remaining);
        work.AuctionItems.pop_back();
        work.AuctionSales.erase(itemGuid);
        work.Attempts = 0;
        work.AuctionItemChecked = false;
        return true;
    }
    if (ProfessionMgr::Instance().GetActiveAuctionCount(bot->GetGUID()) >= sPlayerbotAIConfig.ProfessionMaxAuctions)
    {
        ChangePhase(ProfessionPhase::ShopGear);
        return true;
    }
    if (!work.AuctionsPrepared)
    {
        work.Products.clear();
        work.Reserved.clear();
        for (Item* item : botAI->GetInventoryItems())
            if (ProfessionMgr::CanAuction(item))
                work.AuctionItems.push_back(item->GetGUID());
        Acore::Containers::RandomShuffle(work.AuctionItems);
        work.AuctionsPrepared = true;
    }
    if (work.AuctionItems.empty())
    {
        ChangePhase(ProfessionPhase::ShopGear);
        return true;
    }

    auto skipItem = [&]()
    {
        ProfessionMgr::AuctionAttempted(botAI, work.AuctionItems.back());
        work.AuctionItems.pop_back();
        work.AuctionItemChecked = false;
        return true;
    };
    Item* item = bot->GetItemByGuid(work.AuctionItems.back());
    if (!work.AuctionItemChecked)
    {
        if (!GetAuctionAmount(botAI, item))
            return skipItem();
        work.AuctionItemChecked = true;
    }
    if (!work.Destination)
        work.Destination = ProfessionMgr::Instance().FindAuctioneer(bot);
    bool arrived;
    bool const result = Travel(arrived);
    if (!arrived)
        return result;
    uint32 amount = GetAuctionAmount(botAI, item);
    if (!amount)
        return skipItem();
    Creature* auctioneer = GetDestinationCreature();
    if (!auctioneer || !bot->GetNPCIfCanInteractWith(auctioneer->GetGUID(), UNIT_NPC_FLAG_AUCTIONEER))
        return Fail();
    AuctionHouseEntry const* house = AuctionHouseMgr::GetAuctionHouseEntryFromFactionTemplate(auctioneer->GetFaction());
    if (!house)
        return Fail();
    uint32 const unitPrice =
        ProfessionMgr::Instance().GetAuctionUnitPrice(item->GetTemplate(), house, item->GetItemRandomPropertyId());
    if (!unitPrice)
        return skipItem();
    amount = std::min(amount, MAX_MONEY_AMOUNT / unitPrice);
    if (!amount)
        return skipItem();
    FreeMoneyForValue availableBudget(botAI);
    availableBudget.Qualify(std::to_string(static_cast<uint32>(NeedMoneyFor::tradeskill)));
    if (AuctionHouseMgr::GetAuctionDeposit(house, AUCTION_DURATION_MINUTES * MINUTE, item, amount) >
        std::min(availableBudget.Calculate(), bot->GetMoney()))
        return skipItem();
    uint32 const buyout = unitPrice * amount;
    uint32 const bid = ProfessionMgr::GetAuctionStartingBid(item->GetTemplate(), house, amount, buyout);
    if (!bid)
        return skipItem();
    WorldPacket* packet = new WorldPacket(CMSG_AUCTION_SELL_ITEM);
    *packet << auctioneer->GetGUID() << uint32(1) << item->GetGUID() << amount;
    *packet << bid << buyout << AUCTION_DURATION_MINUTES;
    work.PendingItem = item->GetGUID();
    ProfessionMgr::AuctionAttempted(botAI, work.PendingItem);
    work.BeforeCount = item->GetCount();
    // This opcode is PROCESS_THREADUNSAFE: normal session dispatch runs it on the world thread.
    bot->GetSession()->QueuePacket(packet);
    WaitForResult();
    return true;
}

bool ProfessionGearAction::Execute(Event /*event*/)
{
    if (sPlayerbotAIConfig.ProfessionBuyGear && !ProfessionMgr::HasOutstandingAuctionItems(bot))
    {
        ProfessionMgr& manager = ProfessionMgr::Instance();
        auto const auctioneer = manager.FindAuctioneer(bot);
        AuctionHouseEntry const* house =
            auctioneer ? AuctionHouseMgr::GetAuctionHouseEntryFromFactionTemplate(auctioneer->Faction) : nullptr;
        if (house)
        {
            auto const offer = manager.FindGearAuction(botAI, house);
            if (offer && manager.FindMailbox(bot))
            {
                ProfessionWork& work = botAI->rpgInfo.Profession;
                ChangePhase(ProfessionPhase::Buy);
                work.Destination = auctioneer;
                work.AuctionOrders = {*offer};
                work.ShoppingForGear = true;
                work.PurchaseAttempted = false;
                work.PurchaseComplete = false;
                return true;
            }
        }
    }
    ProfessionMgr::Finish(botAI);
    return true;
}

bool ProfessionBuyAction::Execute(Event /*event*/)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    auto finish = [&]()
    {
        work.AuctionOrders.clear();
        if (work.PurchasedItems.empty())
        {
            if (work.ShoppingForGear)
                ProfessionMgr::Finish(botAI);
            else
                ChangePhase(ProfessionPhase::Auction);
        }
        else
        {
            work.MailPrepared = false;
            ChangePhase(ProfessionPhase::Mail);
        }
        return true;
    };
    if (work.PurchaseAttempted)
        return finish();
    if (!work.Destination)
        return finish();
    bool arrived;
    bool const result = Travel(arrived);
    if (!arrived)
        return result;
    Creature* auctioneer = GetDestinationCreature();
    if (!auctioneer || !bot->GetNPCIfCanInteractWith(auctioneer->GetGUID(), UNIT_NPC_FLAG_AUCTIONEER))
    {
        if (++work.Attempts >= MAX_PROFESSION_FAILURES)
            return finish();
        botAI->SetNextCheckDelay(sPlayerbotAIConfig.RepeatDelay);
        return true;
    }
    auto operation = std::make_unique<ProfessionBuyOperation>(bot->GetGUID(), auctioneer->GetGUID(), work.Generation);
    if (!PlayerbotWorldThreadProcessor::instance().QueueOperation(std::move(operation)))
        return finish();
    work.PurchaseAttempted = true;
    work.Waiting = true;
    return true;
}
