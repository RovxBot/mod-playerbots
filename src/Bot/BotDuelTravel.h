/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_BOT_DUEL_TRAVEL_H
#define PLAYERBOTS_BOT_DUEL_TRAVEL_H

#include <cstdint>

class Player;
class PlayerbotAI;

namespace Playerbots::BotDuel
{
inline constexpr unsigned PracticeContractVersion = 1;

struct PracticePoint
{
    uint32_t Map = 0, Zone = 0;
    float X = 0, Y = 0, Z = 0;
};

struct PracticeGoal
{
    uint64_t Lease = 0;
    PracticePoint Point;
    bool Rest = false;
};

// World-thread calls: resolve terrain and select a point, assign or revoke an
// exact lease. Per-bot goal storage is consumed during the subsequent map tick.
bool CanAttend(Player* player);
bool ResolvePracticePoint(Player* player, uint32_t map, uint32_t zone, float x, float y, PracticePoint& point);
bool SetPracticeGoal(Player* player, uint64_t lease, PracticePoint const& point, bool rest);
void ClearPracticeGoal(Player* player, uint64_t lease);
bool PracticeArrived(Player* player, uint64_t lease);
bool PracticeRecovered(Player* player);

// Map-thread call: run ordinary travel or rest instead of the idle RPG engine.
// Combat, death, native duels and human control always take precedence.
bool UpdatePractice(PlayerbotAI* ai);
}  // namespace Playerbots::BotDuel
#endif
