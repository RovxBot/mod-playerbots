/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_TIERTOKENACTION_H
#define PLAYERBOTS_TIERTOKENACTION_H

#include "Define.h"

class Item;
class Player;
class WorldPacket;

void InitializeTierTokenRewards();
bool IsConvertibleTierToken(uint32 entry);
bool TryConvertTierToken(Player* bot, Item* token);
void ScheduleTierTokenConversion(Player* bot, Item* token);
void ScheduleTierTokenConversionFromPacket(Player* bot, WorldPacket const& packet);

#endif
