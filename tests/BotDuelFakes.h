/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */
#ifndef PLAYERBOTS_BOT_DUEL_FAKES_H
#define PLAYERBOTS_BOT_DUEL_FAKES_H
#include <cstdint>
#include <cmath>
#include "BotDuelTravel.h"
using uint32 = std::uint32_t;
struct ObjectGuid
{
    uint32 Raw = 0;
    static ObjectGuid const Empty;
    explicit operator bool() const { return Raw != 0; }
    bool IsEmpty() const { return !Raw; }
    bool operator==(ObjectGuid const& other) const { return Raw == other.Raw; }
};
inline ObjectGuid const ObjectGuid::Empty{};
enum { PLAYER_DUEL_ARBITER, AREA_FLAG_ALLOW_DUELS = 1, RPG_DO_PROFESSIONS, BOT_STATE_NON_COMBAT,
       BOT_STATE_COMBAT, SPELL_EFFECT_DUEL, SPELL_CAST_OK, DUEL_INTERRUPTED, UNIT_STATE_LOST_CONTROL, TEAM_ALLIANCE = 0, TEAM_HORDE = 1, POWER_MANA,
       UNIT_STAND_STATE_SIT, UNIT_STAND_STATE_STAND, SPELL_AURA_MOUNTED };
inline constexpr float INVALID_HEIGHT = -100000.0f;
struct AreaTableEntry { uint32 flags = AREA_FLAG_ALLOW_DUELS; };
inline struct AreaStore { AreaTableEntry Area; AreaTableEntry const* LookupEntry(uint32) { return &Area; } } sAreaTableStore;
struct MapEntry { bool IsContinent() const { return true; } };
struct Map
{
    MapEntry Entry;
    bool Water = false;
    float Ground = 92.0f;
    uint32 Zone = 12;
    MapEntry* GetEntry() { return &Entry; }
    float GetGridHeight(float, float) const { return Ground; }
    float GetHeight(uint32, float, float, float, bool, float) const { return Ground; }
    bool IsInWater(uint32, float, float, float, float) const { return Water; }
    void GetZoneAndAreaId(uint32, uint32& zone, uint32& area, float, float, float) const
    {
        zone = Zone;
        area = 1;
    }
};
struct MapMgr
{
    Map Maps[2];
    static bool IsValidMapCoord(uint32 map, float x, float y, float z = 0)
    {
        return map < 2 && std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
    Map* CreateBaseMap(uint32 map) { return map < 2 ? &Maps[map] : nullptr; }
};
inline MapMgr mapMgr;
inline auto* sMapMgr = &mapMgr;
struct Event {};
struct WorldPosition { WorldPosition(uint32, float, float, float) {} };
struct Player;

struct WorldSession { uint32 Account = 0; uint32 GetAccountId() const { return Account; } };
struct PlayerbotAI
{
    Player* Bot = nullptr;
    Playerbots::BotDuel::PracticeGoal practiceGoal;
    unsigned Moves = 0, Eats = 0, Drinks = 0;
    Player* GetBot() { return Bot; }
    void SetNextCheckDelay(uint32) {}
    bool DoSpecificAction(char const* name, Event, bool)
    {
        if (name[0] == 'e')
            ++Eats;
        else
            ++Drinks;
        return true;
    }
    bool Human = false;
    bool Enabled = true;
    bool HasGameClientMaster() const { return Human; }
    bool HasStrategy(char const*, int) const { return Enabled; }
    struct { int Status = 0; int GetStatus() const { return Status; } } rpgInfo;
};
struct Player;
struct DuelInfo { Player* Opponent; Player* Initiator; };
struct Player
{
    ObjectGuid Guid, Flag;
    WorldSession Session;
    PlayerbotAI AI;
    Map map;
    DuelInfo* duel = nullptr;
    DuelInfo data{};
    bool Real = false, Self = false, Gm = false, World = true, Alive = true, Combat = false, Grouped = false;
    float Health = 100, Mana = 100;
    float X = 0, Y = 0, Z = 92;
    uint32 MapId = 0, Zone = 12;
    bool Mounted = false, Moving = false;
    bool IsMounted() const { return Mounted; }
    bool isMoving() const { return Moving; }
    void StopMoving() { Moving = false; }
    void RemoveAurasByType(int) { Mounted = false; }
    void SetStandState(int) {}
    uint32 GetMapId() const { return MapId; }
    uint32 GetZoneId() const { return Zone; }
    uint32 GetPhaseMask() const { return 1; }
    float GetCollisionHeight() const { return 2; }
    float GetExactDist(float x, float y, float z) const
    {
        return std::sqrt((X-x)*(X-x)+(Y-y)*(Y-y)+(Z-z)*(Z-z));
    }
    float GetPowerPct(int) const { return Mana; }
    uint32 GetMaxPower(int) const { return 100; }
    unsigned Casts = 0, Ends = 0, Interrupts = 0;
    uint32 Team = 0;
    explicit Player(uint32 guid) : Guid{guid}, Session{guid} { AI.Bot = this; }
    WorldSession* GetSession() { return &Session; }
    bool IsGameMaster() const { return Gm; }
    ObjectGuid GetGUID() const { return Guid; }
    ObjectGuid GetGuidValue(int) const { return Flag; }
    bool IsInWorld() const { return World; }
    bool IsAlive() const { return Alive; }
    bool IsInCombat() const { return Combat; }
    float GetHealthPct() const { return Health; }
    bool GetGroup() const { return Grouped; }
    bool GetOriginalGroup() const { return false; }
    bool GetGroupInvite() const { return false; }
    bool GetTradeData() const { return false; }
    bool GetLootGUID() const { return false; }
    bool IsBeingTeleported() const { return false; }
    bool IsInFlight() const { return false; }
    bool IsFlying() const { return false; }
    bool IsNonMeleeSpellCast(bool) const { return false; }
    bool HasUnitState(int) const { return false; }
    bool InBattlegroundQueue() const { return false; }
    Map* GetMap() { return &map; }
    uint32 GetAreaId() const { return 1; }
    uint32 GetTeamId() const { return Team; }
    bool IsWithinDistInMap(Player*, float) const { return true; }
    bool InSamePhase(Player*) const { return true; }
    bool IsWithinLOSInMap(Player*) const { return true; }
    bool IsInMap(Player*) const { return true; }
    int CastSpell(Player* target, uint32, bool triggered)
    {
        if (triggered)
            return -1;
        ++Casts;
        Flag = target->Flag = {100};
        data = {target, this};
        target->data = {this, this};
        duel = &data;
        target->duel = &target->data;
        return SPELL_CAST_OK;
    }
    void EndDuelCombat() { ++Ends; }
    void DuelComplete(int type)
    {
        if (type != DUEL_INTERRUPTED)
            return;
        ++Interrupts;
        duel->Opponent->duel = nullptr;
        duel->Opponent->Flag = {};
        duel = nullptr;
        Flag = {};
    }
};
class MovementAction
{
protected:
    PlayerbotAI* AI;
    bool MoveTo2(WorldPosition) { ++AI->Moves; return true; }
public:
    MovementAction(PlayerbotAI* ai, char const*) : AI(ai) {}
    virtual bool Execute(Event) = 0;
    virtual ~MovementAction() = default;
};
#define GET_PLAYERBOT_AI(p) (&(p)->AI)
inline bool IsRealPlayer(Player* p) { return p->Real; }
inline bool IsSelfBot(Player* p) { return p->Self; }
inline struct RandomMgr
{
    bool Ready = true;
    Player* First = nullptr;
    Player* Second = nullptr;
    bool DedicatedAccountSnapshotReady() const { return Ready; }
    bool IsDedicatedRandomAccount(uint32 account) const { return account == 1 || account == 2; }
    Player* GetPlayerBot(ObjectGuid guid) const { return guid.Raw == 1 ? First : Second; }
} sRandomPlayerbotMgr;
inline struct SessionMgr
{
    uint32 HumanAccount = 0;
    bool FindSession(uint32 account) const { return account == HumanAccount; }
} sessionMgr;
inline auto* sWorldSessionMgr = &sessionMgr;
namespace lfg { enum { LFG_STATE_NONE }; }
inline struct LfgManager { int GetState(ObjectGuid) const { return lfg::LFG_STATE_NONE; } } lfgMgr;
inline auto* sLFGMgr = &lfgMgr;
struct SpellInfo { bool HasEffect(int) const { return true; } };
inline struct SpellManager { SpellInfo Info; SpellInfo const* GetSpellInfo(uint32) const { return &Info; } } spellMgr;
inline auto* sSpellMgr = &spellMgr;
#endif
