/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "ProfessionMgr.h"
#include "GatherNodeMgr.h"
#include "ProfessionTraining.h"
#include "ProfessionProgressionPolicy.h"
#include "ReagentBasket.h"
#include "TierTokenAction.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <unordered_set>
#include <utility>

#include "AuctionHouseMgr.h"
#include "Bag.h"
#include "BudgetValues.h"
#include "CharacterCache.h"
#include "DBCStores.h"
#include "GameTime.h"
#include "ItemUsageValue.h"
#include "Log.h"
#include "LootObjectStack.h"
#include "Mail.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotFactory.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "QuestDef.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "SpellHistory.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "World.h"
#include "WorldSession.h"

namespace
{
constexpr uint32 MAX_RECIPE_CANDIDATES = 64;
constexpr uint32 MAX_REFINEMENT_STEPS = 16;
constexpr uint32 MAX_REFINEMENT_DEPTH = 3;
constexpr uint32 MAX_PRODUCER_CHOICES = 4;
constexpr uint32 MAX_RECIPE_EXPANSIONS = 128;
constexpr uint32 MAX_DESTINATIONS = 256;
constexpr float MAX_TRAVEL_DISTANCE = 15000.0f;
constexpr float MAX_TRAINER_TRAVEL_DISTANCE = 2500.0f;
constexpr float MAX_RANK_TRAVEL_DISTANCE = 40000.0f;
constexpr uint32 MAX_AUCTION_DEFERRAL = HOUR * IN_MILLISECONDS;
constexpr uint32 MIN_AUCTION_BALANCE = SILVER;
constexpr uint32 MIN_AUCTION_PRICE_SAMPLES = 3;
constexpr uint32 MAX_AUCTION_PRICE_ITEMS = 16384;
constexpr time_t AUCTION_PRICE_LIFETIME = DAY;
constexpr double AUCTION_DEPOSIT_DBC_FACTOR = 0.03;
constexpr uint32 AUCTION_BUDGET_DIVISOR = 10;
constexpr uint32 MAX_REAGENT_OFFERS = 32;
constexpr uint32 MAX_REAGENT_ORDERS = 4;
constexpr uint32 MAX_GEAR_OFFERS = 64;
constexpr uint32 MAX_GEAR_EVALUATIONS = 8;
constexpr uint32 MATERIAL_DEMAND_DURATION = 30 * MINUTE * IN_MILLISECONDS;
std::atomic<uint64> nextProfessionGeneration{1};
std::atomic<uint64> economyCounters[static_cast<size_t>(ProfessionOutcome::Count)]{};
std::atomic<uint32> lastEconomyReport{0};

struct PlanningInventory
{
    std::unordered_map<uint32, uint32> Available;
    std::unordered_map<uint32, uint32> Generated;
    std::map<uint32, uint32> Supplies;
    std::map<uint32, uint32> Reserved;
    std::vector<ProfessionStep> Refinements;
    std::unordered_set<uint32> Path;
    std::vector<ProfessionAuctionOffer> Orders;
    uint64 PurchaseCost = 0;
    uint32 AuctionCost = 0;
    uint64 MaterialCost = 0;
    uint32 RefinementCasts = 0;
    bool UsesCollectedMaterial = false;
};

uint64 AuctionPriceKey(uint32 itemId, int32 randomProperty) { return (uint64(itemId) << 32) | uint32(randomProperty); }

bool CanBuyFrom(Player const* bot, ProfessionAuctionOffer const& offer, time_t now)
{
    return offer.ExpiresAt > now && offer.Owner != bot->GetGUID() &&
           offer.SellerAccount != bot->GetSession()->GetAccountId();
}

double AuctionNetFraction(AuctionHouseEntry const* house)
{
    return house ? 1.0 - std::clamp<double>(house->cutPercent * sWorld->getRate(RATE_AUCTION_CUT) / 100.0, 0.0, 1.0)
                 : 1.0;
}

double EstimateAuctionDeposit(ItemTemplate const* item, AuctionHouseEntry const* house, uint64 count)
{
    if (!house)
        return 0.0;
    double const rate = sWorld->getRate(RATE_AUCTION_DEPOSIT);
    return std::ceil(
        std::max<double>(static_cast<double>(SILVER) * rate,
                         house->depositPercent * AUCTION_DEPOSIT_DBC_FACTOR * item->SellPrice * count * rate));
}
}  // namespace

void ProfessionMgr::Load()
{
    _recipes.clear();
    _recipesByOutput.clear();
    _reagentItems.clear();
    _vendorsByItem.clear();
    _creaturesByEntry.clear();
    _vendorsByMap.clear();
    _trainersByMap.clear();
    _auctioneersByMap.clear();
    _mailboxesByMap.clear();
    _focusesByType.clear();

    std::vector<ItemTemplate const*> vellums;
    for (ItemTemplate const* item : *sObjectMgr->GetItemTemplateStoreFast())
        if (item && (item->IsArmorVellum() || item->IsWeaponVellum()) &&
            item->Bonding != BIND_QUEST_ITEM && item->Bonding != BIND_WHEN_PICKED_UP && !item->Duration)
            vellums.push_back(item);

    auto vellumFor = [&](SpellInfo const* spell)
    {
        ItemTemplate const* best = nullptr;
        auto level = [](ItemTemplate const* item)
        {
            return item->RequiredLevel ? item->RequiredLevel : item->ItemLevel;
        };
        for (ItemTemplate const* item : vellums)
        {
            bool const matches = (spell->EquippedItemClass == ITEM_CLASS_ARMOR && item->IsArmorVellum()) ||
                                 (spell->EquippedItemClass == ITEM_CLASS_WEAPON && item->IsWeaponVellum());
            if (!matches || (!spell->HasAttribute(SPELL_ATTR2_ALLOW_LOW_LEVEL_BUFF) && level(item) < spell->BaseLevel))
                continue;
            if (!best || level(item) < level(best) ||
                (level(item) == level(best) && item->ItemId < best->ItemId))
                best = item;
        }
        return best ? best->ItemId : 0u;
    };

    for (SkillLineAbilityEntry const* ability : sSkillLineAbilityStore)
    {
        SkillLineEntry const* skill = sSkillLineStore.LookupEntry(ability->SkillLine);
        if (!skill || (skill->categoryId != SKILL_CATEGORY_PROFESSION && skill->categoryId != SKILL_CATEGORY_SECONDARY))
            continue;

        SpellInfo const* spell = sSpellMgr->GetSpellInfo(ability->Spell);
        if (!spell || _recipes.contains(spell->Id))
            continue;

        ProfessionRecipe recipe;
        recipe.SpellId = spell->Id;
        recipe.SkillId = ability->SkillLine;
        recipe.RequiredSkill = ability->MinSkillLineRank;
        recipe.Focus = spell->RequiresSpellFocus;
        for (auto const& effect : spell->Effects)
        {
            if (!effect.ItemType || !sObjectMgr->GetItemTemplate(effect.ItemType))
                continue;
            if (effect.Effect == SPELL_EFFECT_CREATE_ITEM)
            {
                recipe.ItemId = effect.ItemType;
                recipe.OutputCount = std::max(1, effect.CalcValue());
                break;
            }
            if (ability->SkillLine == SKILL_ENCHANTING && effect.Effect == SPELL_EFFECT_ENCHANT_ITEM)
            {
                recipe.TargetItemId = vellumFor(spell);
                if (recipe.TargetItemId)
                {
                    recipe.ItemId = effect.ItemType;
                    recipe.OutputCount = 1;
                    break;
                }
            }
        }
        if (!recipe.ItemId)
            continue;
        for (uint8 index = 0; index < MAX_SPELL_REAGENTS; ++index)
            if (spell->Reagent[index] > 0 && spell->ReagentCount[index] > 0)
                recipe.Reagents.emplace_back(spell->Reagent[index], spell->ReagentCount[index]);

        if (recipe.Reagents.empty())
            continue;
        // The enchant effect consumes the target vellum in addition to spell reagents.
        if (recipe.TargetItemId)
            recipe.Reagents.emplace_back(recipe.TargetItemId, 1);

        for (auto const& reagent : recipe.Reagents)
            _reagentItems.insert(reagent.first);
        _recipesByOutput[recipe.ItemId].push_back(recipe.SpellId);
        _recipes.emplace(recipe.SpellId, std::move(recipe));
    }

    std::unordered_set<uint32> vendorEntries;
    for (auto const& [spawnId, data] : sObjectMgr->GetAllCreatureData())
    {
        MapEntry const* map = sMapStore.LookupEntry(data.mapid);
        CreatureTemplate const* creature = sObjectMgr->GetCreatureTemplate(data.id);
        if (!map || !map->IsContinent() || !creature)
            continue;

        uint32 const flags = data.npcflag ? data.npcflag : creature->npcflag;
        if (!(flags & (UNIT_NPC_FLAG_VENDOR | UNIT_NPC_FLAG_AUCTIONEER | UNIT_NPC_FLAG_TRAINER)))
            continue;

        ProfessionDestination destination{WorldPosition(data.mapid, data.posX, data.posY, data.posZ), spawnId, data.id,
                                          creature->faction};
        if (flags & UNIT_NPC_FLAG_TRAINER)
            if (Trainer::Trainer const* trainer = sObjectMgr->GetTrainer(data.id))
                if (trainer->GetTrainerType() == Trainer::Type::Tradeskill)
                    _trainersByMap[data.mapid].push_back(destination);

        if (flags & UNIT_NPC_FLAG_AUCTIONEER)
            _auctioneersByMap[data.mapid].push_back(destination);

        if (!(flags & UNIT_NPC_FLAG_VENDOR))
            continue;

        _creaturesByEntry[data.id].push_back(destination);
        _vendorsByMap[data.mapid].push_back(destination);
        if (!vendorEntries.insert(data.id).second)
            continue;

        VendorItemData const* items = sObjectMgr->GetNpcVendorItemList(data.id);
        if (!items)
            continue;

        for (uint32 slot = 0; slot < items->GetItemCount(); ++slot)
        {
            VendorItem const* item = items->GetItem(slot);
            if (item && !item->maxcount && !item->ExtendedCost)
                _vendorsByItem[item->item].push_back(data.id);
        }
    }

    for (auto const& [spawnId, data] : sObjectMgr->GetAllGOData())
    {
        MapEntry const* map = sMapStore.LookupEntry(data.mapid);
        GameObjectTemplate const* object = sObjectMgr->GetGameObjectTemplate(data.id);
        if (!map || !map->IsContinent() || !object)
            continue;

        if (object->type == GAMEOBJECT_TYPE_MAILBOX)
        {
            GameObjectTemplateAddon const* addon = sObjectMgr->GetGameObjectTemplateAddon(data.id);
            _mailboxesByMap[data.mapid].push_back({WorldPosition(data.mapid, data.posX, data.posY, data.posZ), spawnId,
                                                   data.id, addon ? addon->faction : 0});
        }
        else if (object->type == GAMEOBJECT_TYPE_SPELL_FOCUS)
            _focusesByType[object->spellFocus.focusId].push_back(
                {WorldPosition(data.mapid, data.posX, data.posY, data.posZ), spawnId, data.id, 0});
    }

    LOG_INFO("playerbots", "Loaded {} profession recipes and {} vendor supply entries", _recipes.size(),
             _vendorsByItem.size());
}

ProfessionRecipe const* ProfessionMgr::GetRecipe(uint32 spellId) const
{
    auto const itr = _recipes.find(spellId);
    return itr == _recipes.end() ? nullptr : &itr->second;
}

void ProfessionMgr::InitializeAuctionCounts()
{
    std::lock_guard<std::mutex> lock(_auctionMutex);
    _auctionStock.clear();
    _auctionProperties.clear();
    _gearAuctions.clear();
    _reagentAuctions.clear();
    std::unordered_set<AuctionHouseObject*> visited;
    for (AuctionHouseId houseId : {AuctionHouseId::Alliance, AuctionHouseId::Horde, AuctionHouseId::Neutral})
    {
        AuctionHouseObject* house = sAuctionMgr->GetAuctionsMapByHouseId(houseId);
        if (!house || !visited.insert(house).second)
            continue;
        for (auto const& [auctionId, auction] : house->GetAuctions())
        {
            if (!auction || !auction->owner)
                continue;
            AuctionStock& stock = _auctionStock[auction->owner];
            ++stock.Listings;
            stock.Units[auction->item_template] += auction->itemCount;
            if (Item* item = sAuctionMgr->GetAItem(auction->item_guid))
            {
                _auctionProperties[auction->Id] = item->GetItemRandomPropertyId();
                IndexAuction(*auction, item);
            }
        }
    }
}

void ProfessionMgr::AuctionAdded(AuctionEntry const& auction)
{
    // The core releases the item before the successful-sale hook runs.
    Item* item = sAuctionMgr->GetAItem(auction.item_guid);
    std::lock_guard<std::mutex> lock(_auctionMutex);
    AuctionStock& stock = _auctionStock[auction.owner];
    ++stock.Listings;
    stock.Units[auction.item_template] += auction.itemCount;
    if (item)
    {
        _auctionProperties[auction.Id] = item->GetItemRandomPropertyId();
        IndexAuction(auction, item);
    }
}

void ProfessionMgr::IndexAuction(AuctionEntry const& auction, Item const* item)
{
    if (!sPlayerbotAIConfig.EnableProfessionLoop || !sPlayerbotAIConfig.EnableNewRpgStrategy || !auction.buyout ||
        !auction.itemCount)
        return;

    ItemTemplate const* proto = item->GetTemplate();
    bool const reagent = sPlayerbotAIConfig.ProfessionBuyMaterials && _reagentItems.contains(auction.item_template);
    bool const gear = sPlayerbotAIConfig.ProfessionBuyGear && auction.itemCount == 1 && !item->IsBroken() &&
                      proto->InventoryType != INVTYPE_NON_EQUIP &&
                      (proto->Class == ITEM_CLASS_ARMOR || proto->Class == ITEM_CLASS_WEAPON);
    if (!reagent && !gear)
        return;

    uint32 const houseId = sWorld->getBoolConfig(CONFIG_ALLOW_TWO_SIDE_INTERACTION_AUCTION)
                               ? static_cast<uint32>(AuctionHouseId::Neutral)
                               : static_cast<uint32>(auction.GetHouseId());
    ProfessionAuctionOffer const offer{auction.owner,
                                       auction.item_guid,
                                       auction.Id,
                                       houseId,
                                       auction.item_template,
                                       auction.itemCount,
                                       auction.buyout,
                                       item->GetItemRandomPropertyId(),
                                       sCharacterCache->GetCharacterAccountIdByGuid(auction.owner),
                                       auction.expire_time};
    if (reagent)
        _reagentAuctions[houseId][auction.item_template].emplace(std::pair{auction.buyout, auction.Id}, offer);
    if (gear)
        _gearAuctions[houseId].emplace(auction.Id, offer);
}

void ProfessionMgr::AuctionRemoved(AuctionEntry const& auction)
{
    std::lock_guard<std::mutex> lock(_auctionMutex);
    _auctionProperties.erase(auction.Id);
    uint32 const houseId = sWorld->getBoolConfig(CONFIG_ALLOW_TWO_SIDE_INTERACTION_AUCTION)
                               ? static_cast<uint32>(AuctionHouseId::Neutral)
                               : static_cast<uint32>(auction.GetHouseId());
    auto const gear = _gearAuctions.find(houseId);
    if (gear != _gearAuctions.end())
        gear->second.erase(auction.Id);
    auto const reagents = _reagentAuctions.find(houseId);
    if (reagents != _reagentAuctions.end())
    {
        auto const offers = reagents->second.find(auction.item_template);
        if (offers != reagents->second.end())
        {
            offers->second.erase({auction.buyout, auction.Id});
            if (offers->second.empty())
                reagents->second.erase(offers);
        }
    }
    auto const owner = _auctionStock.find(auction.owner);
    if (owner == _auctionStock.end())
        return;
    auto const item = owner->second.Units.find(auction.item_template);
    if (item != owner->second.Units.end())
    {
        item->second -= std::min(item->second, auction.itemCount);
        if (!item->second)
            owner->second.Units.erase(item);
    }
    if (owner->second.Listings && !--owner->second.Listings)
        _auctionStock.erase(owner);
}

void ProfessionMgr::AuctionSold(AuctionEntry const& auction)
{
    if (!sPlayerbotAIConfig.EnableProfessionLoop || !sPlayerbotAIConfig.EnableNewRpgStrategy || !auction.itemCount ||
        !auction.bid)
        return;
    std::lock_guard<std::mutex> lock(_auctionMutex);
    if (sRandomPlayerbotMgr.DedicatedAccountSnapshotReady() &&
        sRandomPlayerbotMgr.IsDedicatedRandomAccount(sCharacterCache->GetCharacterAccountIdByGuid(auction.owner)))
        RecordOutcome(ProfessionOutcome::AuctionSale);
    auto const property = _auctionProperties.find(auction.Id);
    if (property == _auctionProperties.end())
        return;
    uint32 const houseId = static_cast<uint32>(auction.GetHouseId());
    auto& prices = _auctionPrices[houseId];
    uint64 const key = AuctionPriceKey(auction.item_template, property->second);
    if (!prices.contains(key))
    {
        if (_auctionPriceOrder.size() >= MAX_AUCTION_PRICE_ITEMS)
        {
            auto const oldest = _auctionPriceOrder.front();
            auto const market = _auctionPrices.find(oldest.first);
            if (market != _auctionPrices.end())
                market->second.erase(oldest.second);
            _auctionPriceOrder.pop_front();
        }
        _auctionPriceOrder.emplace_back(houseId, key);
    }
    AuctionPriceHistory& history = prices[key];
    history.Samples[history.Cursor] = {std::max(1u, auction.bid / auction.itemCount), GameTime::GetGameTime().count()};
    history.Cursor = (history.Cursor + 1) % history.Samples.size();
}

uint32 ProfessionMgr::GetActiveAuctionCount(ObjectGuid owner) const
{
    std::lock_guard<std::mutex> lock(_auctionMutex);
    auto const itr = _auctionStock.find(owner);
    return itr == _auctionStock.end() ? 0 : itr->second.Listings;
}

std::vector<ProfessionAuctionOffer> ProfessionMgr::GetReagentAuctions(uint32 houseId, uint32 itemId) const
{
    std::vector<ProfessionAuctionOffer> offers;
    std::lock_guard<std::mutex> lock(_auctionMutex);
    auto const market = _reagentAuctions.find(houseId);
    if (market == _reagentAuctions.end())
        return offers;
    auto const item = market->second.find(itemId);
    if (item == market->second.end())
        return offers;
    offers.reserve(std::min<std::size_t>(item->second.size(), MAX_REAGENT_OFFERS));
    for (auto const& [key, offer] : item->second)
    {
        offers.push_back(offer);
        if (offers.size() == MAX_REAGENT_OFFERS)
            break;
    }
    return offers;
}

uint32 ProfessionMgr::GetAuctionBudget(PlayerbotAI* botAI)
{
    AiObjectContext* context = botAI->GetAiObjectContext();
    std::string const purpose = std::to_string(static_cast<uint32>(NeedMoneyFor::tradeskill));
    TotalMoneyNeededForValue total(botAI);
    total.Qualify(purpose);
    uint32 const reserve = total.Calculate() - context->GetValue<uint32>("money needed for", purpose)->Get();
    uint32 const balance = botAI->GetBot()->GetMoney();
    return balance > reserve ? std::min(balance - reserve, botAI->rpgInfo.Profession.AuctionBudget) : 0;
}

bool ProfessionMgr::HasOutstandingAuctionItems(Player const* bot)
{
    time_t const now = GameTime::GetGameTime().count();
    for (Mail const* mail : bot->GetMails())
        if (mail && mail->messageType == MAIL_AUCTION && mail->state != MAIL_STATE_DELETED && mail->expire_time > now &&
            !mail->items.empty())
            return true;
    return false;
}

bool ProfessionMgr::IsGearUpgrade(PlayerbotAI* botAI, ProfessionAuctionOffer const& offer)
{
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(offer.ItemId);
    Player* bot = botAI->GetBot();
    if (!proto || bot->CanUseItem(proto) != EQUIP_ERR_OK || bot->GetItemCount(offer.ItemId, true))
        return false;

    ItemUpgradeValue upgrade(botAI);
    return upgrade.IsUpgradeForPurchase(proto, offer.RandomProperty);
}

std::optional<ProfessionAuctionOffer> ProfessionMgr::FindGearAuction(PlayerbotAI* botAI,
                                                                     AuctionHouseEntry const* house) const
{
    uint32 const budget = GetAuctionBudget(botAI);
    if (!budget)
        return std::nullopt;
    Player* bot = botAI->GetBot();
    ProfessionWork& work = botAI->rpgInfo.Profession;
    time_t const now = GameTime::GetGameTime().count();
    std::vector<ProfessionAuctionOffer> offers;
    {
        std::lock_guard<std::mutex> lock(_auctionMutex);
        auto const market = _gearAuctions.find(house->houseId);
        if (market == _gearAuctions.end() || market->second.empty())
            return std::nullopt;
        auto const& listings = market->second;
        auto itr = listings.upper_bound(work.GearCursor);
        for (uint32 i = 0; i < std::min<std::size_t>(MAX_GEAR_OFFERS, listings.size()); ++i, ++itr)
        {
            if (itr == listings.end())
                itr = listings.begin();
            offers.push_back(itr->second);
        }
    }
    uint32 evaluated = 0;
    std::optional<ProfessionAuctionOffer> best;
    for (ProfessionAuctionOffer const& offer : offers)
    {
        work.GearCursor = offer.AuctionId;
        if (offer.Buyout > budget || (best && offer.Buyout >= best->Buyout) || !CanBuyFrom(bot, offer, now))
            continue;
        ItemTemplate const* proto = sObjectMgr->GetItemTemplate(offer.ItemId);
        if (!proto || bot->CanUseItem(proto) != EQUIP_ERR_OK ||
            offer.Buyout > GetAuctionUnitPrice(proto, house, offer.RandomProperty))
            continue;
        if (IsGearUpgrade(botAI, offer))
            best = offer;
        if (++evaluated == MAX_GEAR_EVALUATIONS)
            break;
    }
    return best;
}

uint32 ProfessionMgr::GetActiveAuctionItemCount(ObjectGuid owner, uint32 itemId) const
{
    std::lock_guard<std::mutex> lock(_auctionMutex);
    auto const stock = _auctionStock.find(owner);
    if (stock == _auctionStock.end())
        return 0;
    auto const item = stock->second.Units.find(itemId);
    return item == stock->second.Units.end() ? 0 : item->second;
}

uint32 ProfessionMgr::GetAuctionMinimumUnitPrice(ItemTemplate const* item, AuctionHouseEntry const* house)
{
    if (!item)
        return 0;
    double const net = AuctionNetFraction(house);
    if (item->SellPrice && net <= 0.0)
        return 0;
    double const floor = item->SellPrice ? std::ceil(item->SellPrice / net)
                                         : uint64(SILVER) * std::max(1u, item->ItemLevel) * (item->Quality + 1);
    if (floor > MAX_MONEY_AMOUNT)
        return 0;
    return uint32(std::clamp<double>(floor, 1, MAX_MONEY_AMOUNT));
}

uint32 ProfessionMgr::GetAuctionStartingBid(ItemTemplate const* item, AuctionHouseEntry const* house, uint32 count,
                                            uint32 buyout)
{
    uint32 const floor = GetAuctionMinimumUnitPrice(item, house);
    uint64 const minimumBid = uint64(floor) * count;
    if (!floor || !count || minimumBid > buyout)
        return 0;
    return uint32(std::max(minimumBid, uint64(buyout) * 4 / 5));
}

uint32 ProfessionMgr::GetAuctionUnitPrice(ItemTemplate const* item, AuctionHouseEntry const* house,
                                          int32 randomProperty) const
{
    if (!item)
        return 0;
    uint32 const floor = GetAuctionMinimumUnitPrice(item, house);
    if (!floor)
        return 0;
    uint64 const base = item->SellPrice
                            ? item->SellPrice
                            : std::max<uint64>(floor, uint64(item->BuyPrice) / std::max(1u, item->BuyCount));
    double price = base * sPlayerbotAIConfig.ProfessionAuctionPriceMultiplier;
    if (house)
    {
        std::array<AuctionPriceSample, AUCTION_PRICE_SAMPLES> observations{};
        {
            std::lock_guard<std::mutex> lock(_auctionMutex);
            auto const market = _auctionPrices.find(house->houseId);
            if (market != _auctionPrices.end())
            {
                auto const history = market->second.find(AuctionPriceKey(item->ItemId, randomProperty));
                if (history != market->second.end())
                    observations = history->second.Samples;
            }
        }
        time_t const now = GameTime::GetGameTime().count();
        std::array<uint32, AUCTION_PRICE_SAMPLES> samples{};
        std::size_t count = 0;
        for (AuctionPriceSample const& sample : observations)
            if (sample.UnitPrice && now >= sample.SoldAt && now - sample.SoldAt <= AUCTION_PRICE_LIFETIME)
                samples[count++] = sample.UnitPrice;
        if (count >= MIN_AUCTION_PRICE_SAMPLES)
        {
            std::sort(samples.begin(), samples.begin() + count);
            std::size_t const middle = count / 2;
            price = count % 2 ? samples[middle] : (uint64(samples[middle - 1]) + samples[middle]) / 2;
        }
    }
    return uint32(std::clamp<double>(std::max<double>(price, floor), 1, MAX_MONEY_AMOUNT));
}

bool ProfessionMgr::CanRun(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    Player* master = botAI->GetMaster();
    return sPlayerbotAIConfig.EnableProfessionLoop && sRandomPlayerbotMgr.IsRandomBot(bot) &&
           (!master || !IsRealPlayer(master)) && !bot->GetGroup() && bot->IsAlive() && bot->IsInWorld() &&
           !bot->IsInCombat() && !bot->InBattleground() && !bot->GetTradeData() &&
           bot->GetMap()->GetEntry()->IsContinent();
}

bool ProfessionMgr::CanStart(PlayerbotAI* botAI) const
{
    return botAI->rpgInfo.Profession.Ready && CanRun(botAI) && !botAI->GetBot()->GetLootGUID() &&
           !botAI->GetBot()->IsNonMeleeSpellCast(false) && !botAI->GetBot()->IsFlying();
}

void ProfessionMgr::RecordOutcome(ProfessionOutcome outcome, uint32 count)
{
    economyCounters[static_cast<size_t>(outcome)].fetch_add(count, std::memory_order_relaxed);
}

uint32 ProfessionMgr::GetGatherMaterial(PlayerbotAI* botAI)
{
    auto& demand = botAI->rpgInfo.MaterialDemand;
    if (!demand.ItemId)
        return 0;
    if (!sPlayerbotAIConfig.EnableProfessionLoop || GetMSTimeDiffToNow(demand.Started) >= MATERIAL_DEMAND_DURATION)
        demand = {};
    else if (botAI->GetBot()->GetItemCount(demand.ItemId) >= demand.TargetCount)
    {
        if (!demand.Satisfied)
            RecordOutcome(ProfessionOutcome::DemandSatisfied);
        demand.Satisfied = true;
        return 0;
    }
    else
        demand.Satisfied = false;
    return demand.ItemId;
}

void ProfessionMgr::Start(PlayerbotAI* botAI) const
{
    // At most one summary per five minutes, regardless of how many map threads
    // start a profession cycle. Counters are cumulative since process start.
    uint32 last = lastEconomyReport.load(std::memory_order_relaxed);
    uint32 const now = getMSTime();
    if ((!last || GetMSTimeDiffToNow(last) >= 5 * MINUTE * IN_MILLISECONDS) &&
        lastEconomyReport.compare_exchange_strong(last, now, std::memory_order_relaxed))
    {
        auto count = [](ProfessionOutcome outcome) {
            return economyCounters[static_cast<size_t>(outcome)].load(std::memory_order_relaxed);
        };
        LOG_INFO("playerbots.profession", "profession_economy buyouts={} purchased_units={} listed_units={} "
                               "auction_sales={} vendor_units={} crafted_units={} refined_units={} "
                               "material_demands={} demands_satisfied={} failures={} recipes_learned={} "
                               "recipe_failures={} "
                               "trainer_spells={} crafted_skill_gains={} gather_skill_gains={} "
                               "trainer_searches={} trainer_no_destination={} remote_rank_trips={} rank_upgrades={} trainer_timeouts={}",
                 count(ProfessionOutcome::Buyout), count(ProfessionOutcome::PurchasedUnits),
                 count(ProfessionOutcome::ListedUnits), count(ProfessionOutcome::AuctionSale),
                 count(ProfessionOutcome::VendorUnits), count(ProfessionOutcome::CraftedUnits),
                 count(ProfessionOutcome::RefinedUnits), count(ProfessionOutcome::Demand),
                 count(ProfessionOutcome::DemandSatisfied), count(ProfessionOutcome::Failure),
                 count(ProfessionOutcome::RecipesLearned), count(ProfessionOutcome::RecipeFailures),
                 count(ProfessionOutcome::TrainerSpells), count(ProfessionOutcome::SkillGains),
                 count(ProfessionOutcome::GatherSkillGains), count(ProfessionOutcome::TrainerSearches),
                 count(ProfessionOutcome::TrainerNoDestination), count(ProfessionOutcome::RemoteRankTrips),
                 count(ProfessionOutcome::RankUpgrades), count(ProfessionOutcome::TrainerTimeouts));
    }
    ProfessionWork& work = botAI->rpgInfo.Profession;
    uint64 const generation = nextProfessionGeneration.fetch_add(1, std::memory_order_relaxed);
    uint32 const cursor = work.RecipeCursor;
    uint32 const gearCursor = work.GearCursor;
    bool const maintenance = botAI->GetAiObjectContext()->GetValue<uint8>("bag space")->Get() > 80;
    auto sales = std::move(work.AuctionSales);
    work = ProfessionWork{};
    work.AuctionSales = std::move(sales);
    if (!work.AuctionSales.empty())
    {
        std::unordered_set<ObjectGuid> carried;
        for (Item* item : botAI->GetInventoryItems())
            carried.insert(item->GetGUID());
        std::erase_if(work.AuctionSales, [&](auto const& sale) { return !carried.contains(sale.first); });
    }
    work.Generation = generation;
    work.RecipeCursor = cursor;
    work.GearCursor = gearCursor;
    work.AuctionBudget = botAI->GetBot()->GetMoney() / AUCTION_BUDGET_DIVISOR;
    work.Ready = false;
    work.EarlyLearn = maintenance;
    work.Phase = maintenance ? ProfessionPhase::Learn : ProfessionPhase::Mail;
    botAI->GetAiObjectContext()->GetValue<LootObject>("loot target")->Set(LootObject());
    ObjectGuid const botGuid = botAI->GetBot()->GetGUID();
    uint32 const delay = sPlayerbotAIConfig.ProfessionLoopInterval * IN_MILLISECONDS;
    botAI->AddTimedEvent(
        [botGuid, generation]()
        {
            Player* bot = ObjectAccessor::FindPlayer(botGuid);
            PlayerbotAI* ai = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
            if (ai && ai->rpgInfo.Profession.Generation == generation)
                ai->rpgInfo.Profession.Ready = true;
        },
        urand(delay, delay + delay / 4));
}

void ProfessionMgr::Finish(PlayerbotAI* botAI)
{
    ProfessionWork& work = botAI->rpgInfo.Profession;
    work.Phase = ProfessionPhase::Done;
    work.Reserved.clear();
    work.Supplies.clear();
    work.AuctionOrders.clear();
    work.PurchasedItems.clear();
    work.Destination.reset();
    work.Waiting = false;
    LootObject const loot = botAI->GetAiObjectContext()->GetValue<LootObject>("loot target")->Get();
    if (loot.guid == work.PendingItem)
        botAI->GetAiObjectContext()->GetValue<LootObject>("loot target")->Set(LootObject());
    botAI->rpgInfo.ChangeToIdle();
}

bool ProfessionMgr::IsReserved(PlayerbotAI* botAI, uint32 itemId)
{
    auto const& demand = botAI->rpgInfo.MaterialDemand;
    if (sPlayerbotAIConfig.EnableProfessionLoop && demand.ItemId == itemId &&
        GetMSTimeDiffToNow(demand.Started) < MATERIAL_DEMAND_DURATION)
        return true;
    ProfessionWork const& work = botAI->rpgInfo.Profession;
    return work.Phase != ProfessionPhase::Done && (work.Reserved.contains(itemId) || work.Products.contains(itemId));
}

bool ProfessionMgr::CanAuction(Item const* item)
{
    if (!item || item->IsEquipped() || item->IsInTrade() || !item->CanBeTraded() || item->IsNotEmptyBag() ||
        item->GetUInt32Value(ITEM_FIELD_DURATION))
        return false;

    ItemTemplate const* proto = item->GetTemplate();
    return !proto->HasFlag(ITEM_FLAG_CONJURED) && !proto->HasFlag(ITEM_FLAG_IS_BOUND_TO_ACCOUNT);
}

bool ProfessionMgr::ShouldDeferSale(PlayerbotAI* botAI, Item const* item)
{
    if (!sPlayerbotAIConfig.EnableNewRpgStrategy || !CanRun(botAI) || !CanAuction(item) ||
        botAI->GetBot()->GetMoney() < MIN_AUCTION_BALANCE)
        return false;

    auto const sale =
        botAI->rpgInfo.Profession.AuctionSales.try_emplace(item->GetGUID(), AuctionSaleOpportunity{getMSTime(), false})
            .first;
    return !sale->second.Attempted && GetMSTimeDiffToNow(sale->second.FirstSeen) < MAX_AUCTION_DEFERRAL;
}

void ProfessionMgr::AuctionAttempted(PlayerbotAI* botAI, ObjectGuid item)
{
    botAI->rpgInfo.Profession.AuctionSales[item].Attempted = true;
}

std::optional<ProfessionDestination> ProfessionMgr::FindNearest(
    Player* bot, std::vector<ProfessionDestination> const& candidates) const
{
    std::optional<ProfessionDestination> result;
    float bestDistance = MAX_TRAVEL_DISTANCE;
    uint32 examined = 0;
    for (ProfessionDestination const& candidate : candidates)
    {
        if (candidate.Position.GetMapId() != bot->GetMapId())
            continue;

        if (++examined > MAX_DESTINATIONS)
            break;

        if (candidate.Faction)
        {
            FactionTemplateEntry const* faction = sFactionTemplateStore.LookupEntry(candidate.Faction);
            FactionTemplateEntry const* botFaction = bot->GetFactionTemplateEntry();
            if (!faction || !botFaction || faction->IsHostileTo(*botFaction) || botFaction->IsHostileTo(*faction))
                continue;
        }

        float const distance = bot->GetExactDist(candidate.Position);
        if (distance < bestDistance)
        {
            bestDistance = distance;
            result = candidate;
        }
    }
    return result;
}

Trainer::Spell const* ProfessionMgr::SelectTrainingSpell(Player* bot, Trainer::Trainer const* trainer, uint32 budget)
{
    if (!trainer || trainer->GetTrainerType() != Trainer::Type::Tradeskill || !trainer->IsTrainerValidForPlayer(bot))
        return nullptr;

    Trainer::Spell const* best = nullptr;
    bool bestRank = false;
    for (Trainer::Spell const& spell : trainer->GetSpells())
    {
        if (spell.MoneyCost > budget || spell.ReqLevel > bot->GetLevel())
            continue;
        uint32 const skill = PlayerbotFactory::GetTrainerSpellTradeSkill(&spell);
        if (!skill || !ProfessionTraining::WithinCap(spell, skill, sPlayerbotAIConfig.ProfessionMaxSkill))
            continue;
        uint32 const rank = ProfessionTraining::RankCap(spell.SpellId, skill);
        bool const secondary = skill == SKILL_COOKING || skill == SKILL_FIRST_AID || skill == SKILL_FISHING;
        if (!bot->HasSkill(skill) && !(secondary && rank))
            continue;
        bool const rankUpgrade = rank > bot->GetPureMaxSkillValue(skill);
        if ((rank && !rankUpgrade) || !trainer->CanTeachSpell(bot, &spell))
            continue;
        if (!best || (rankUpgrade && !bestRank) || (rankUpgrade == bestRank && spell.MoneyCost < best->MoneyCost))
        {
            best = &spell;
            bestRank = rankUpgrade;
        }
    }
    return best;
}

std::optional<ProfessionDestination> ProfessionMgr::FindTrainer(Player* bot, uint32 budget) const
{
    RecordOutcome(ProfessionOutcome::TrainerSearches);
    std::optional<ProfessionDestination> best;
    float distance = MAX_RANK_TRAVEL_DISTANCE;
    bool bestRank = false;
    std::unordered_map<uint32, Trainer::Spell const*> spells;
    WorldPosition const origin(bot);
    auto search = [&](uint32 map, bool rankOnly)
    {
        auto const candidates = _trainersByMap.find(map);
        if (candidates == _trainersByMap.end())
            return;
        for (ProfessionDestination const& candidate : candidates->second)
        {
            FactionTemplateEntry const* faction = sFactionTemplateStore.LookupEntry(candidate.Faction);
            FactionTemplateEntry const* botFaction = bot->GetFactionTemplateEntry();
            if (candidate.Faction && (!faction || !botFaction || faction->IsHostileTo(*botFaction) ||
                                      botFaction->IsHostileTo(*faction)))
                continue;
            auto const [itr, inserted] = spells.try_emplace(candidate.Entry, nullptr);
            if (inserted)
                itr->second = SelectTrainingSpell(bot, sObjectMgr->GetTrainer(candidate.Entry), budget);
            Trainer::Spell const* spell = itr->second;
            if (!spell)
                continue;
            uint32 const skill = PlayerbotFactory::GetTrainerSpellTradeSkill(spell);
            bool const rank = ProfessionTraining::RankCap(spell->SpellId, skill) > bot->GetPureMaxSkillValue(skill);
            if (rankOnly && !rank)
                continue;
            float const candidateDistance = map == bot->GetMapId() ? bot->GetExactDist(candidate.Position) :
                sTravelMgr.fastMapTransDistance(origin, candidate.Position);
            if (!std::isfinite(candidateDistance) || candidateDistance >= MAX_RANK_TRAVEL_DISTANCE ||
                (!rank && candidateDistance >= MAX_TRAINER_TRAVEL_DISTANCE))
                continue;
            if (!best || (rank && !bestRank) || (rank == bestRank && candidateDistance < distance))
            {
                best = candidate;
                distance = candidateDistance;
                bestRank = rank;
            }
        }
    };
    // Prefer a teachable rank on the current continent. Grand Master
    // trainers are never considered on a TBC-capped realm.
    search(bot->GetMapId(), false);
    if (!bestRank)
    {
        for (uint32 map : {0u, 1u, 530u, 571u})
        {
            if (map == bot->GetMapId() || (map == 530 && (bot->GetLevel() < 50 ||
                sPlayerbotAIConfig.ProfessionMaxSkill < 375)) || (map == 571 && (bot->GetLevel() < 65 ||
                sPlayerbotAIConfig.ProfessionMaxSkill < 450)))
                continue;
            search(map, true);
        }
    }
    if (!best)
        RecordOutcome(ProfessionOutcome::TrainerNoDestination);
    else if (best->Position.GetMapId() != bot->GetMapId())
        RecordOutcome(ProfessionOutcome::RemoteRankTrips);
    return best;
}

std::optional<ProfessionDestination> ProfessionMgr::FindVendor(Player* bot, uint32 itemId) const
{
    if (!itemId)
    {
        auto const vendors = _vendorsByMap.find(bot->GetMapId());
        return vendors == _vendorsByMap.end() ? std::nullopt : FindNearest(bot, vendors->second);
    }
    auto const vendors = _vendorsByItem.find(itemId);
    if (vendors == _vendorsByItem.end())
        return std::nullopt;

    std::vector<ProfessionDestination> candidates;
    for (uint32 entry : vendors->second)
    {
        auto const spawns = _creaturesByEntry.find(entry);
        if (spawns == _creaturesByEntry.end())
            continue;
        for (ProfessionDestination const& spawn : spawns->second)
        {
            if (spawn.Position.GetMapId() == bot->GetMapId())
                candidates.push_back(spawn);
            if (candidates.size() >= MAX_DESTINATIONS)
                return FindNearest(bot, candidates);
        }
    }
    return FindNearest(bot, candidates);
}

std::optional<ProfessionDestination> ProfessionMgr::FindAuctioneer(Player* bot) const
{
    auto const itr = _auctioneersByMap.find(bot->GetMapId());
    return itr == _auctioneersByMap.end() ? std::nullopt : FindNearest(bot, itr->second);
}

std::optional<ProfessionDestination> ProfessionMgr::FindMailbox(Player* bot) const
{
    auto const itr = _mailboxesByMap.find(bot->GetMapId());
    return itr == _mailboxesByMap.end() ? std::nullopt : FindNearest(bot, itr->second);
}

std::optional<ProfessionDestination> ProfessionMgr::FindFocus(Player* bot, uint32 focus) const
{
    auto const itr = _focusesByType.find(focus);
    return itr == _focusesByType.end() ? std::nullopt : FindNearest(bot, itr->second);
}

bool ProfessionMgr::BuildPlan(PlayerbotAI* botAI, bool allowAuction, bool skillUpOnly) const
{
    Player* bot = botAI->GetBot();
    ProfessionWork& work = botAI->rpgInfo.Profession;
    uint32 const auctionBudget = allowAuction ? GetAuctionBudget(botAI) : 0;
    if (allowAuction && (!auctionBudget || HasOutstandingAuctionItems(bot)))
        return false;
    PlanningInventory inventory;
    std::unordered_set<uint32> collectedItems;
    auto collect = [&](Item* item)
    {
        ItemTemplate const* proto = item->GetTemplate();
        if (ItemUsageValue::IsProfessionTool(bot, proto))
            return;
        if (!IsReservedRaidRewardItem(bot, item->GetEntry()))
            inventory.Available[item->GetEntry()] += item->GetCount();
        if (!_vendorsByItem.contains(item->GetEntry()))
            collectedItems.insert(item->GetEntry());
    };
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            collect(item);
    for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
        if (Bag* bag = bot->GetBagByPos(bagSlot))
            for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                if (Item* item = bag->GetItemByPos(slot))
                    collect(item);

    auto const carriedCounts = inventory.Available;
    std::map<uint32, uint32> questItems;
    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        Quest const* quest = sObjectMgr->GetQuestTemplate(bot->GetQuestSlotQuestId(slot));
        if (!quest)
            continue;
        for (uint8 index = 0; index < QUEST_ITEM_OBJECTIVES_COUNT; ++index)
            if (quest->RequiredItemId[index])
                questItems[quest->RequiredItemId[index]] += quest->RequiredItemCount[index];
    }
    for (auto const& [itemId, count] : questItems)
        inventory.Available[itemId] -= std::min(inventory.Available[itemId], count);

    std::vector<ProfessionRecipe const*> knownRecipes;
    for (auto const& [spellId, spell] : bot->GetSpellMap())
        if (spell->State != PLAYERSPELL_REMOVED && spell->Active)
            if (ProfessionRecipe const* recipe = GetRecipe(spellId))
                knownRecipes.push_back(recipe);
    if (knownRecipes.empty())
        return false;

    auto const auctioneer = FindAuctioneer(bot);
    AuctionHouseEntry const* house =
        auctioneer ? AuctionHouseMgr::GetAuctionHouseEntryFromFactionTemplate(auctioneer->Faction) : nullptr;
    if (allowAuction)
    {
        if (!house || !FindMailbox(bot))
            return false;
        std::lock_guard<std::mutex> lock(_auctionMutex);
        auto const market = _reagentAuctions.find(house->houseId);
        if (market == _reagentAuctions.end() || market->second.empty())
            return false;
    }
    bool const canPost = house && AuctionNetFraction(house) > 0.0 &&
                         GetActiveAuctionCount(bot->GetGUID()) < sPlayerbotAIConfig.ProfessionMaxAuctions;
    std::unordered_map<uint32, uint32> prices;
    auto itemPrice = [&](uint32 itemId)
    {
        auto const [price, inserted] = prices.try_emplace(itemId);
        if (inserted)
            price->second = GetAuctionUnitPrice(sObjectMgr->GetItemTemplate(itemId), house);
        return price->second;
    };
    uint32 const budget =
        botAI->GetAiObjectContext()
            ->GetValue<uint32>("free money for", std::to_string(static_cast<uint32>(NeedMoneyFor::tradeskill)))
            ->Get();
    std::unordered_map<uint32, std::vector<ProfessionAuctionOffer>> reagentOffers;
    time_t const now = GameTime::GetGameTime().count();
    auto buyReagent = [&](PlanningInventory& trial, uint32 itemId, uint32 count)
    {
        if (!allowAuction || trial.Orders.size() >= MAX_REAGENT_ORDERS ||
            trial.AuctionCost >= auctionBudget || trial.PurchaseCost >= budget)
            return false;
        auto const [offers, inserted] = reagentOffers.try_emplace(itemId);
        if (inserted)
            offers->second = GetReagentAuctions(house->houseId, itemId);
        uint32 const price = itemPrice(itemId);
        uint64 const remaining = std::min<uint64>(auctionBudget - trial.AuctionCost, budget - trial.PurchaseCost);
        std::vector<ProfessionPlanning::Lot> lots;
        for (uint32 index = 0; index < offers->second.size(); ++index)
        {
            ProfessionAuctionOffer const& offer = offers->second[index];
            if (offer.Buyout > remaining)
                break;
            if (offer.Buyout > uint64(price) * offer.Count || !CanBuyFrom(bot, offer, now) ||
                std::any_of(trial.Orders.begin(), trial.Orders.end(),
                            [&](ProfessionAuctionOffer const& order) { return offer.AuctionId == order.AuctionId; }))
                continue;
            lots.push_back({index, offer.Count, offer.Buyout});
        }
        auto basket = ProfessionPlanning::SelectReagentBasket(
            std::move(lots), count, MAX_REAGENT_ORDERS - trial.Orders.size(), remaining);
        if (!basket)
            return false;
        for (uint32 index : basket->Indices)
            trial.Orders.push_back(offers->second[index]);
        trial.AuctionCost += static_cast<uint32>(basket->Cost);
        trial.PurchaseCost += basket->Cost;
        uint32 const surplus = static_cast<uint32>(basket->Count - count);
        trial.Available[itemId] += surplus;
        trial.Generated[itemId] += surplus;
        return true;
    };
    uint32 demandScore = 0;
    uint32 demandItem = 0;
    uint32 demandCount = 0;
    uint32 bestScore = 0;
    double bestUnitCost = 0.0;
    double bestUnitProfit = 0.0;
    PlanningInventory bestPlan;
    ProfessionStep bestCraft;
    uint32 const candidateCount = std::min<uint32>(MAX_RECIPE_CANDIDATES, knownRecipes.size());
    std::unordered_map<uint32, bool> reachableFocuses;
    std::unordered_map<uint32, bool> reachableVendors;
    auto hasFocus = [&](uint32 focus)
    {
        if (!focus)
            return true;
        auto const [itr, inserted] = reachableFocuses.try_emplace(focus, false);
        if (inserted)
            itr->second = FindFocus(bot, focus).has_value();
        return itr->second;
    };
    for (uint32 index = 0; index < candidateCount; ++index)
    {
        ProfessionRecipe const& recipe = *knownRecipes[(work.RecipeCursor + index) % knownRecipes.size()];
        ItemTemplate const* output = sObjectMgr->GetItemTemplate(recipe.ItemId);
        if (!output || recipe.RequiredSkill > sPlayerbotAIConfig.ProfessionMaxSkill ||
            bot->GetPureSkillValue(recipe.SkillId) < recipe.RequiredSkill ||
            bot->GetSpellHistory()->HasCooldown(recipe.SpellId) || !hasFocus(recipe.Focus) ||
            (ItemUsageValue::IsProfessionTool(bot, output) && bot->HasItemCount(recipe.ItemId, 1)))
            continue;

        uint32 const skill = bot->GetPureSkillValue(recipe.SkillId);
        uint32 const skillCap = std::min<uint32>(bot->GetPureMaxSkillValue(recipe.SkillId),
                                                 sPlayerbotAIConfig.ProfessionMaxSkill);
        bool const canGain = ItemUsageValue::SpellGivesSkillUp(recipe.SpellId, bot);
        if (skill >= skillCap && bot->GetPureMaxSkillValue(recipe.SkillId) > skillCap && canGain)
            continue;
        bool const skillUp = skill < skillCap && canGain;
        if (skillUpOnly && !skillUp)
            continue;
        bool const auctionable = output->Bonding != BIND_WHEN_PICKED_UP && output->Bonding != BIND_QUEST_ITEM &&
                                 !output->Duration && !output->HasFlag(ITEM_FLAG_CONJURED) &&
                                 !output->HasFlag(ITEM_FLAG_IS_BOUND_TO_ACCOUNT);
        bool useful = false;
        if (!skillUp || !auctionable)
        {
            ItemUsage const usage =
                botAI->GetAiObjectContext()->GetValue<ItemUsage>("item usage", recipe.ItemId)->Get();
            useful = usage == ITEM_USAGE_EQUIP || usage == ITEM_USAGE_REPLACE || usage == ITEM_USAGE_USE ||
                     usage == ITEM_USAGE_SKILL || usage == ITEM_USAGE_QUEST;
        }
        uint32 const score = skillUp ? 3 : useful ? 2 : auctionable ? 1 : 0;
        if (!score || score < bestScore || (!skillUp && !useful && !auctionable))
            continue;

        uint32 expansionsLeft = MAX_RECIPE_EXPANSIONS;
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(recipe.SpellId);
        bool const singleCast = !auctionable || (spellInfo && spellInfo->GetRecoveryTime());
        bool const hasCollectedInput =
            std::any_of(recipe.Reagents.begin(), recipe.Reagents.end(), [&](auto const& reagent)
                        { return collectedItems.contains(reagent.first) && inventory.Available[reagent.first]; });
        uint32 maximumBatch = (singleCast || allowAuction || (skillUp && !hasCollectedInput))
                                  ? 1
                                  : sPlayerbotAIConfig.ProfessionLoopBatchSize;
        if (score == 1)
        {
            if (!canPost)
                continue;
            auto const carried = carriedCounts.find(recipe.ItemId);
            uint64 const stock = (carried == carriedCounts.end() ? 0 : carried->second) +
                                 uint64(GetActiveAuctionItemCount(bot->GetGUID(), recipe.ItemId));
            uint32 const outputPrice = itemPrice(recipe.ItemId);
            if (!outputPrice)
                continue;
            uint32 const stockLimit = std::min(output->GetMaxStackSize(), MAX_MONEY_AMOUNT / outputPrice);
            if (stock >= stockLimit)
                continue;
            maximumBatch = std::min<uint64>(maximumBatch, (stockLimit - stock) / recipe.OutputCount);
        }
        if (output->MaxCount > 0)
        {
            uint32 const owned = bot->GetItemCount(recipe.ItemId, true);
            if (owned >= uint32(output->MaxCount))
                continue;
            maximumBatch = std::min(maximumBatch, (uint32(output->MaxCount) - owned) / recipe.OutputCount);
        }
        // Only a real, usable one-cast recipe can nominate an outdoor material.
        // Keep ordinary gathering as the fallback; never target speculative sale stock.
        if (!allowAuction && maximumBatch && score >= 2 && score > demandScore)
        {
            for (auto const& [itemId, count] : recipe.Reagents)
            {
                if (inventory.Available[itemId] >= count || questItems.contains(itemId) ||
                    _vendorsByItem.contains(itemId) || IsReservedRaidRewardItem(bot, itemId) ||
                    !sGatherNodeMgr.CanGatherMaterial(bot, itemId))
                    continue;
                demandScore = score;
                demandItem = itemId;
                demandCount = count;
                break;
            }
        }
        for (uint32 batch = maximumBatch; batch; --batch)
        {
            PlanningInventory trial = inventory;
            std::function<bool(uint32, uint32, uint32)> acquire;
            acquire = [&](uint32 itemId, uint32 count, uint32 depth)
            {
                if (!expansionsLeft || depth > MAX_REFINEMENT_DEPTH || trial.Refinements.size() >= MAX_REFINEMENT_STEPS)
                    return false;
                --expansionsLeft;
                uint32 const available = std::min(trial.Available[itemId], count);
                uint32 const generated = std::min(trial.Generated[itemId], available);
                uint32 const carried = available - generated;
                trial.Available[itemId] -= available;
                trial.Generated[itemId] -= generated;
                trial.Reserved[itemId] += count;
                if (carried)
                {
                    ItemTemplate const* material = sObjectMgr->GetItemTemplate(itemId);
                    trial.MaterialCost +=
                        uint64(carried) * std::max(itemPrice(itemId), material ? material->SellPrice : 0u);
                }
                if (carried && collectedItems.contains(itemId))
                    trial.UsesCollectedMaterial = true;
                count -= available;
                if (!count)
                    return true;

                ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemId);
                if (!proto)
                    return false;
                if (_vendorsByItem.contains(itemId) && proto->BuyPrice > 0)
                {
                    auto const [vendor, inserted] = reachableVendors.try_emplace(itemId, false);
                    if (inserted)
                        vendor->second = FindVendor(bot, itemId).has_value();
                    if (vendor->second)
                    {
                        uint32 const buyCount = std::max(1u, proto->BuyCount);
                        uint32 const purchaseCount = (count + buyCount - 1) / buyCount;
                        uint64 const cost = uint64(purchaseCount) * proto->BuyPrice;
                        if (trial.PurchaseCost + cost <= budget)
                        {
                            trial.PurchaseCost += cost;
                            trial.Supplies[itemId] += count;
                            return true;
                        }
                    }
                    return buyReagent(trial, itemId, count);
                }
                auto const producers = _recipesByOutput.find(itemId);
                if (trial.Path.contains(itemId))
                    return false;
                if (producers == _recipesByOutput.end() || proto->Class != ITEM_CLASS_TRADE_GOODS)
                    return buyReagent(trial, itemId, count);

                PlanningInventory const before = trial;
                uint32 choices = 0;
                for (uint32 spellId : producers->second)
                {
                    ProfessionRecipe const& producer = _recipes.at(spellId);
                    if (!bot->HasSpell(spellId) || bot->GetSpellHistory()->HasCooldown(spellId) ||
                        producer.RequiredSkill > sPlayerbotAIConfig.ProfessionMaxSkill ||
                        bot->GetPureSkillValue(producer.SkillId) < producer.RequiredSkill || !hasFocus(producer.Focus))
                        continue;
                    if (++choices > MAX_PRODUCER_CHOICES)
                        break;
                    trial = before;
                    trial.Path.insert(itemId);
                    uint32 const casts = (count + producer.OutputCount - 1) / producer.OutputCount;
                    SpellInfo const* producerSpell = sSpellMgr->GetSpellInfo(spellId);
                    if (casts + trial.RefinementCasts > MAX_REFINEMENT_STEPS ||
                        (casts > 1 && producerSpell && producerSpell->GetRecoveryTime()))
                        continue;
                    bool possible = true;
                    for (auto const& [reagent, amount] : producer.Reagents)
                        if (!acquire(reagent, amount * casts, depth + 1))
                        {
                            possible = false;
                            break;
                        }
                    if (possible && trial.Refinements.size() < MAX_REFINEMENT_STEPS &&
                        trial.RefinementCasts + casts <= MAX_REFINEMENT_STEPS)
                    {
                        trial.Refinements.push_back({spellId, itemId, casts});
                        trial.RefinementCasts += casts;
                        uint32 const surplus = casts * producer.OutputCount - count;
                        trial.Available[itemId] += surplus;
                        trial.Generated[itemId] += surplus;
                        trial.Path.erase(itemId);
                        return true;
                    }
                }
                trial = before;
                return buyReagent(trial, itemId, count);
            };
            bool possible = true;
            trial.Path.insert(recipe.ItemId);
            for (auto const& [itemId, count] : recipe.Reagents)
                if (!acquire(itemId, count * batch, 0))
                {
                    possible = false;
                    break;
                }
            if (!possible || !ProfessionProgression::EligibleMaterials(trial.UsesCollectedMaterial, skillUp, batch) ||
                (allowAuction && trial.Orders.empty()))
                continue;
            double const cost = static_cast<double>(trial.MaterialCost) + trial.PurchaseCost;
            double const unitCost = cost / batch;
            double unitProfit = 0.0;
            if (score == 1)
            {
                uint32 const outputCount = batch * recipe.OutputCount;
                uint32 const buyout = itemPrice(recipe.ItemId) * outputCount;
                uint32 const bid = GetAuctionStartingBid(output, house, outputCount, buyout);
                if (!bid)
                    continue;
                double const revenue = bid * AuctionNetFraction(house);
                unitProfit = (revenue - cost - EstimateAuctionDeposit(output, house, outputCount)) / batch;
                if (unitProfit <= 0.0)
                    continue;
            }
            if (score == bestScore && (score == 1 ? unitProfit <= bestUnitProfit : unitCost >= bestUnitCost))
                continue;
            bestScore = score;
            bestUnitCost = unitCost;
            bestUnitProfit = unitProfit;
            bestPlan = std::move(trial);
            bestCraft = {recipe.SpellId, recipe.ItemId, batch, skillUp};
        }
    }
    work.RecipeCursor = (work.RecipeCursor + candidateCount) % knownRecipes.size();
    if (!bestScore)
    {
        if (!allowAuction)
            GetGatherMaterial(botAI);
        if (!allowAuction && demandItem)
        {
            auto& demand = botAI->rpgInfo.MaterialDemand;
            if (demand.ItemId != demandItem || demand.TargetCount != demandCount)
            {
                demand = {demandItem, demandCount, getMSTime()};
                RecordOutcome(ProfessionOutcome::Demand);
            }
        }
        return false;
    }
    botAI->rpgInfo.MaterialDemand = {};
    work.Refinements = std::move(bestPlan.Refinements);
    work.Supplies = std::move(bestPlan.Supplies);
    work.Reserved = std::move(bestPlan.Reserved);
    work.Craft = bestCraft;
    work.AuctionOrders = std::move(bestPlan.Orders);
    work.Phase = allowAuction ? ProfessionPhase::Buy : ProfessionPhase::Refine;
    work.Destination = allowAuction ? auctioneer : std::nullopt;
    return true;
}
