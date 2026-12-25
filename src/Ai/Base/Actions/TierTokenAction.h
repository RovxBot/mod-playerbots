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
class ObjectGuid;

void InitializeTierTokenRewards();
bool IsRaidRewardBot(Player* bot);
bool IsRaidRewardRequirement(uint32 entry);
bool IsConvertibleTierToken(uint32 entry);
bool IsRaidRewardQuest(uint32 quest);
bool IsRaidVendorReward(uint32 entry);
bool IsRaidRewardOutput(uint32 entry);
bool ShouldNeedRaidReward(Player* bot, uint32 offered);
bool IsReservedRaidRewardItem(Player* bot, uint32 entry);
bool PreserveRaidRewardOnReset(Player* bot, uint32 entry);
bool TryRaidRewardQuest(Player* bot, uint32 id, ObjectGuid const& giver);
bool ReconcileRaidRewards(Player* bot, bool& pending);
void ScheduleTierTokenConversion(Player* bot, Item* token);
void ScheduleTierTokenConversionFromPacket(Player* bot, WorldPacket const& packet);

#endif
