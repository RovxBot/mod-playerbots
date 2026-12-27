/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */
#ifndef PLAYERBOTS_BOT_DUEL_FAKES_H
#define PLAYERBOTS_BOT_DUEL_FAKES_H
#include <cstdint>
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
       BOT_STATE_COMBAT, SPELL_EFFECT_DUEL, SPELL_CAST_OK, DUEL_INTERRUPTED, UNIT_STATE_LOST_CONTROL };
struct AreaTableEntry { uint32 flags = AREA_FLAG_ALLOW_DUELS; };
inline struct AreaStore { AreaTableEntry Area; AreaTableEntry const* LookupEntry(uint32) { return &Area; } } sAreaTableStore;
struct MapEntry { bool IsContinent() const { return true; } };
struct Map { MapEntry Entry; MapEntry* GetEntry() { return &Entry; } };
struct WorldSession { uint32 Account = 0; uint32 GetAccountId() const { return Account; } };
struct PlayerbotAI
{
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
    float Health = 100;
    unsigned Casts = 0, Ends = 0, Interrupts = 0;
    uint32 Team = 0;
    explicit Player(uint32 guid) : Guid{guid}, Session{guid} {}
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
    bool IsMounted() const { return false; }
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
