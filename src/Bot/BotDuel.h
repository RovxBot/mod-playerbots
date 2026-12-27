/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_BOT_DUEL_H
#define PLAYERBOTS_BOT_DUEL_H

#include "ObjectGuid.h"

class Player;

namespace Playerbots::BotDuel
{
inline constexpr unsigned ContractVersion = 1;
// World-thread capability for two already-present free dedicated bots. Callers
// own scheduling, geography, reservations and timeouts. Never retains Players.
bool Controlled(Player* player);
bool CanChallenge(Player* player);
bool Challenge(Player* initiator, Player* recipient);
ObjectGuid FindFlag(Player* initiator, Player* recipient);
bool Interrupt(Player* initiator, Player* recipient, ObjectGuid flag);
}  // namespace Playerbots::BotDuel

#endif
