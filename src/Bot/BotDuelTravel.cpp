/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "BotDuelTravel.h"
#include "BotDuel.h"

#include <cmath>

#include "DBCStores.h"
#include "LFGMgr.h"
#include "Map.h"
#include "MapMgr.h"
#include "MovementActions.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"

namespace Playerbots::BotDuel
{
namespace
{
bool Free(Player* player, PlayerbotAI* ai)
{
    return player && ai && player->IsInWorld() && player->IsAlive() && !player->IsGameMaster() &&
           !IsRealPlayer(player) && !IsSelfBot(player) && !ai->HasGameClientMaster() && !player->duel &&
           !player->GetGroup() && !player->GetOriginalGroup() && !player->GetGroupInvite() &&
           !player->GetTradeData() && !player->GetLootGUID() && !player->InBattlegroundQueue() &&
           sLFGMgr->GetState(player->GetGUID()) == lfg::LFG_STATE_NONE && player->GetMap() &&
           player->GetMap()->GetEntry()->IsContinent() && ai->rpgInfo.GetStatus() != RPG_DO_PROFESSIONS;
}

bool AtPoint(Player* player, PracticePoint const& point)
{
    return player->GetMapId() == point.Map && player->GetZoneId() == point.Zone &&
           player->GetExactDist(point.X, point.Y, point.Z) <= 3.0f;
}

class PracticeMoveAction final : public MovementAction
{
public:
    PracticeMoveAction(PlayerbotAI* ai, PracticePoint const& point)
        : MovementAction(ai, "duel practice travel"), _point(point) {}

    bool Execute(Event /*event*/) override
    {
        return MoveTo2(WorldPosition(_point.Map, _point.X, _point.Y, _point.Z));
    }

private:
    PracticePoint _point;
};
}  // namespace

bool CanAttend(Player* player)
{
    if (!Controlled(player))
        return false;
    PlayerbotAI* ai = GET_PLAYERBOT_AI(player);
    return Free(player, ai) && !player->IsInCombat() && !player->IsBeingTeleported() && !player->IsInFlight() &&
           !player->IsFlying() && !player->IsNonMeleeSpellCast(false) &&
           !player->HasUnitState(UNIT_STATE_LOST_CONTROL) && ai->HasStrategy("duel", BOT_STATE_NON_COMBAT) &&
           ai->HasStrategy("duel", BOT_STATE_COMBAT);
}

bool ResolvePracticePoint(Player* player, uint32_t mapId, uint32_t zone, float x, float y, PracticePoint& point)
{
    if (!Controlled(player) || !MapMgr::IsValidMapCoord(mapId, x, y) || mapId > 1 ||
        (mapId == 0 ? zone != 12 || player->GetTeamId() != TEAM_ALLIANCE
                    : zone != 14 || player->GetTeamId() != TEAM_HORDE))
        return false;
    Map* map = sMapMgr->CreateBaseMap(mapId);
    if (!map)
        return false;
    float const ground = map->GetGridHeight(x, y);
    if (!std::isfinite(ground) || ground <= INVALID_HEIGHT)
        return false;
    float const z = map->GetHeight(player->GetPhaseMask(), x, y, ground + 2.0f, true, 5.0f);
    if (!std::isfinite(z) || std::abs(z - ground) > 2.0f || !MapMgr::IsValidMapCoord(mapId, x, y, z) ||
        map->IsInWater(player->GetPhaseMask(), x, y, z, player->GetCollisionHeight()))
        return false;
    uint32_t actualZone = 0, areaId = 0;
    map->GetZoneAndAreaId(player->GetPhaseMask(), actualZone, areaId, x, y, z);
    AreaTableEntry const* area = sAreaTableStore.LookupEntry(areaId);
    if (actualZone != zone || !area || !(area->flags & AREA_FLAG_ALLOW_DUELS))
        return false;
    point = {mapId, zone, x, y, z};
    return true;
}

bool SetPracticeGoal(Player* player, uint64_t lease, PracticePoint const& point, bool rest)
{
    if (!lease || !Controlled(player) || !MapMgr::IsValidMapCoord(point.Map, point.X, point.Y, point.Z) ||
        (player->GetTeamId() == TEAM_ALLIANCE ? point.Map != 0 || point.Zone != 12 :
                                                point.Map != 1 || point.Zone != 14))
        return false;
    PlayerbotAI* ai = GET_PLAYERBOT_AI(player);
    if (!Free(player, ai) || (ai->practiceGoal.Lease && ai->practiceGoal.Lease != lease))
        return false;
    ai->practiceGoal = {lease, point, rest};
    return true;
}

void ClearPracticeGoal(Player* player, uint64_t lease)
{
    PlayerbotAI* ai = player ? GET_PLAYERBOT_AI(player) : nullptr;
    if (ai && ai->practiceGoal.Lease == lease)
        ai->practiceGoal = {};
}

bool PracticeArrived(Player* player, uint64_t lease)
{
    if (!Controlled(player))
        return false;
    PlayerbotAI* ai = GET_PLAYERBOT_AI(player);
    return ai->practiceGoal.Lease == lease && Free(player, ai) && !player->IsInCombat() &&
           !player->IsBeingTeleported() && !player->IsFlying() && !player->IsInFlight() && !player->IsMounted() &&
           !player->isMoving() && AtPoint(player, ai->practiceGoal.Point);
}

bool PracticeRecovered(Player* player)
{
    return player && player->GetHealthPct() >= 90.0f &&
           (!player->GetMaxPower(POWER_MANA) || player->GetPowerPct(POWER_MANA) >= 85.0f);
}

bool UpdatePractice(PlayerbotAI* ai)
{
    Player* player = ai->GetBot();
    PracticeGoal const goal = ai->practiceGoal;
    if (!goal.Lease || !Free(player, ai) || player->IsInCombat() || player->IsBeingTeleported() ||
        player->HasUnitState(UNIT_STATE_LOST_CONTROL))
        return false;
    if (player->IsInFlight() || player->IsNonMeleeSpellCast(false))
    {
        ai->SetNextCheckDelay(1000);
        return true;
    }
    if (!AtPoint(player, goal.Point) || player->IsFlying())
    {
        if (!PracticeMoveAction(ai, goal.Point).Execute(Event()))
            ai->SetNextCheckDelay(1000);
        return true;
    }
    if (player->isMoving())
        player->StopMoving();
    if (player->IsMounted())
        player->RemoveAurasByType(SPELL_AURA_MOUNTED);
    if (goal.Rest && !PracticeRecovered(player))
    {
        if (player->GetHealthPct() < 90.0f && ai->DoSpecificAction("eat", Event(), true))
            return true;
        if (player->GetMaxPower(POWER_MANA) && player->GetPowerPct(POWER_MANA) < 85.0f &&
            ai->DoSpecificAction("drink", Event(), true))
            return true;
        player->SetStandState(UNIT_STAND_STATE_SIT);
    }
    else
        player->SetStandState(UNIT_STAND_STATE_STAND);
    ai->SetNextCheckDelay(1000);
    return true;
}
}  // namespace Playerbots::BotDuel
