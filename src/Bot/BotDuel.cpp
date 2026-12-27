/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "BotDuel.h"

#include "DBCStores.h"
#include "LFGMgr.h"
#include "Map.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

namespace Playerbots::BotDuel
{
bool Controlled(Player* player)
{
    PlayerbotAI* ai = player ? GET_PLAYERBOT_AI(player) : nullptr;
    if (!ai || !player->GetSession() || player->IsGameMaster() || IsRealPlayer(player) || IsSelfBot(player) ||
        ai->HasGameClientMaster() || !sRandomPlayerbotMgr.DedicatedAccountSnapshotReady())
        return false;
    uint32 const account = player->GetSession()->GetAccountId();
    return sRandomPlayerbotMgr.IsDedicatedRandomAccount(account) && !sWorldSessionMgr->FindSession(account) &&
           sRandomPlayerbotMgr.GetPlayerBot(player->GetGUID()) == player;
}

bool CanChallenge(Player* player)
{
    if (!Controlled(player) || !player->IsInWorld() || !player->IsAlive() || player->IsInCombat() ||
        player->GetHealthPct() < 90.0f || player->duel || player->GetGroup() || player->GetOriginalGroup() ||
        player->GetGroupInvite() || player->GetTradeData() || player->GetLootGUID() || player->IsBeingTeleported() ||
        player->IsInFlight() || player->IsFlying() || player->IsMounted() || player->IsNonMeleeSpellCast(false) ||
        player->HasUnitState(UNIT_STATE_LOST_CONTROL) || player->InBattlegroundQueue() ||
        sLFGMgr->GetState(player->GetGUID()) != lfg::LFG_STATE_NONE || !player->GetMap() ||
        !player->GetMap()->GetEntry()->IsContinent())
        return false;

    AreaTableEntry const* area = sAreaTableStore.LookupEntry(player->GetAreaId());
    PlayerbotAI* ai = GET_PLAYERBOT_AI(player);
    return area && (area->flags & AREA_FLAG_ALLOW_DUELS) &&
           ai->rpgInfo.GetStatus() != RPG_DO_PROFESSIONS &&
           ai->HasStrategy("duel", BOT_STATE_NON_COMBAT) && ai->HasStrategy("duel", BOT_STATE_COMBAT);
}

bool Challenge(Player* initiator, Player* recipient)
{
    if (initiator == recipient || !CanChallenge(initiator) || !CanChallenge(recipient) ||
        initiator->GetTeamId() != recipient->GetTeamId() ||
        initiator->GetSession()->GetAccountId() == recipient->GetSession()->GetAccountId() ||
        !initiator->IsWithinDistInMap(recipient, 10.0f) ||
        !initiator->InSamePhase(recipient) || !initiator->IsWithinLOSInMap(recipient))
        return false;

    // Ordinary untriggered duel spell. The core creates the flag, sends the
    // request packets and validates the area; the recipient's existing duel
    // strategy accepts. Do not manufacture DuelInfo or mark either bot hostile.
    constexpr uint32 duelSpellId = 7266;
    SpellInfo const* spell = sSpellMgr->GetSpellInfo(duelSpellId);
    return spell && spell->HasEffect(SPELL_EFFECT_DUEL) &&
           initiator->CastSpell(recipient, duelSpellId, false) == SPELL_CAST_OK;
}

ObjectGuid FindFlag(Player* initiator, Player* recipient)
{
    if (!initiator || !recipient || !initiator->duel || !recipient->duel ||
        initiator->duel->Opponent != recipient || recipient->duel->Opponent != initiator ||
        initiator->duel->Initiator != initiator || recipient->duel->Initiator != initiator)
        return ObjectGuid::Empty;
    ObjectGuid const flag = initiator->GetGuidValue(PLAYER_DUEL_ARBITER);
    return flag == recipient->GetGuidValue(PLAYER_DUEL_ARBITER) ? flag : ObjectGuid::Empty;
}

bool Interrupt(Player* initiator, Player* recipient, ObjectGuid flag)
{
    if (!flag || !Controlled(initiator) || !Controlled(recipient) || FindFlag(initiator, recipient) != flag ||
        !initiator->IsInWorld() || !recipient->IsInWorld() || !initiator->IsInMap(recipient))
        return false;
    // An operational timeout is not a surrender and must not award a win.
    // The core ends only combat belonging to the two duel sides.
    initiator->EndDuelCombat();
    initiator->DuelComplete(DUEL_INTERRUPTED);
    return FindFlag(initiator, recipient).IsEmpty();
}
}  // namespace Playerbots::BotDuel
