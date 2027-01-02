/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */
#include "BotDuelFakes.h"
#include "../src/Bot/BotDuel.h"
#include <cassert>

int main()
{
    using namespace Playerbots::BotDuel;
    Player a(1), b(2), human(3);
    sRandomPlayerbotMgr.First = &a;
    sRandomPlayerbotMgr.Second = &b;
    assert(!Challenge(&a, &a));
    assert(!Challenge(&a, &human));
    b.Health = 89;
    assert(!Challenge(&a, &b));
    b.Health = 100;
    b.Grouped = true;
    assert(!Challenge(&a, &b));
    b.Grouped = false;
    b.AI.Human = true;
    assert(!Challenge(&a, &b));
    b.AI.Human = false;
    sessionMgr.HumanAccount = 2;
    assert(!Challenge(&a, &b));
    sessionMgr.HumanAccount = 0;
    b.Team = 1;
    assert(!Challenge(&a, &b));
    b.Team = 0;
    sAreaTableStore.Area.flags = 0;
    assert(!Challenge(&a, &b));
    sAreaTableStore.Area.flags = AREA_FLAG_ALLOW_DUELS;
    b.AI.rpgInfo.Status = RPG_DO_PROFESSIONS;
    assert(!Challenge(&a, &b));
    b.AI.rpgInfo.Status = 0;
    assert(Challenge(&a, &b));
    assert(a.Casts == 1);
    ObjectGuid const flag = FindFlag(&a, &b);
    assert(flag && FindFlag(&b, &a).IsEmpty());
    assert(!Challenge(&a, &b));
    assert(!Interrupt(&a, &b, {999}));
    b.AI.Human = true;
    assert(!Interrupt(&a, &b, flag));
    b.AI.Human = false;
    assert(Interrupt(&a, &b, flag));
    assert(a.Ends == 1 && a.Interrupts == 1 && !a.duel && !b.duel);
    assert(!Interrupt(&a, &b, flag));

    PracticePoint point;
    assert(CanAttend(&a));
    assert(!CanAttend(&human));
    mapMgr.Maps[0].Water = true;
    assert(!ResolvePracticePoint(&a, 0, 12, -9100, 400, point));
    mapMgr.Maps[0].Water = false;
    assert(ResolvePracticePoint(&a, 0, 12, -9100, 400, point));
    assert(!SetPracticeGoal(&human, 11, point, true));
    assert(SetPracticeGoal(&a, 11, point, true));
    assert(!SetPracticeGoal(&a, 12, point, false));
    assert(!PracticeArrived(&a, 11));
    assert(UpdatePractice(&a.AI) && a.AI.Moves == 1);
    a.Combat = true;
    assert(!UpdatePractice(&a.AI));
    a.Combat = false;
    a.X = point.X;
    a.Y = point.Y;
    a.Z = point.Z;
    a.Mounted = true;
    a.Health = 60;
    assert(UpdatePractice(&a.AI) && !a.Mounted && a.AI.Eats == 1);
    assert(PracticeArrived(&a, 11) && !PracticeRecovered(&a));
    a.Health = 100;
    assert(PracticeRecovered(&a));
    ClearPracticeGoal(&a, 12);
    assert(a.AI.practiceGoal.Lease == 11);
    a.AI.Human = true;
    assert(!UpdatePractice(&a.AI));
    ClearPracticeGoal(&a, 11);
    assert(!a.AI.practiceGoal.Lease);
}
