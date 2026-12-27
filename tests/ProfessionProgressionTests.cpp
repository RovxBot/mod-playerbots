/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "../src/Mgr/Profession/ProfessionProgressionPolicy.h"
#include "../src/Mgr/Profession/ProfessionTraining.h"
#include "../src/Mgr/Profession/RecipeUsage.h"

#include <cassert>

int main()
{
    using RecipeUsage::State;
    using RecipeUsage::Classify;
    using RecipeUsage::KeepOne;

    Player bot;
    bot.Skills.insert(SKILL_ENCHANTING);
    fakeSpellMgr.Spells[100] = {};
    fakeSpellMgr.Spells[200] = {};
    fakeSpellMgr.Spells[300] = {};
    ItemTemplate recipe;
    recipe.Spells[0].SpellId = RecipeUsage::SPELL_LEARNING_1;
    recipe.Spells[1].SpellId = 100;
    recipe.Spells[2].SpellId = 200;

    // The second item spell is taught; a known third slot does not imply a known recipe.
    bot.Spells.insert(200);
    assert(Classify(&bot, &recipe) == State::LearnNow);
    assert(KeepOne(Classify(&bot, &recipe)));
    bot.Spells.insert(100);
    assert(Classify(&bot, &recipe) == State::Known);
    assert(!KeepOne(Classify(&bot, &recipe)));
    bot.Spells.erase(100);
    bot.CanUse = false;
    assert(Classify(&bot, &recipe) == State::Future);
    assert(KeepOne(State::Future));
    bot.CanUse = true;
    recipe.Spells[0].SpellId = RecipeUsage::SPELL_LEARNING_2;
    assert(Classify(&bot, &recipe) == State::LearnNow);
    bot.Skills.clear();
    assert(Classify(&bot, &recipe) == State::OtherProfession);
    assert(!KeepOne(State::OtherProfession));

    recipe.SubClass = ITEM_SUBCLASS_JEWELCRAFTING_RECIPE;
    bot.Skills.insert(SKILL_JEWELCRAFTING);
    assert(Classify(&bot, &recipe) == State::LearnNow);

    // Legacy wrappers can teach more than one spell and use any effect slot.
    recipe.Spells[0].SpellId = 300;
    fakeSpellMgr.Spells[300].Effects[1] = {SPELL_EFFECT_LEARN_SPELL, 100};
    fakeSpellMgr.Spells[300].Effects[2] = {SPELL_EFFECT_LEARN_SPELL, 200};
    assert(Classify(&bot, &recipe) == State::LearnNow);
    bot.Spells.insert(100);
    assert(Classify(&bot, &recipe) == State::Known);
    fakeSpellMgr.Spells[300].Effects[2].TriggerSpell = 999;
    assert(Classify(&bot, &recipe) == State::Unknown);
    assert(KeepOne(State::Unknown));
    recipe.StartQuest = 1;
    assert(Classify(&bot, &recipe) == State::NotRecipe);
    recipe.StartQuest = 0;
    recipe.Class = 0;
    assert(Classify(&bot, &recipe) == State::NotRecipe);

    // Direct and wrapped rank spells may not exceed the configured expansion cap.
    fakeSpellMgr.Ranks[100] = {SKILL_ENCHANTING, 375};
    fakeSpellMgr.Ranks[200] = {SKILL_ENCHANTING, 450};
    fakeSpellMgr.Spells[300].Effects[2].TriggerSpell = 200;
    assert(ProfessionTraining::RankCap(100, SKILL_ENCHANTING) == 375);
    assert(ProfessionTraining::RankCap(300, SKILL_ENCHANTING) == 450);
    assert(ProfessionTraining::WithinCap({100, 275}, SKILL_ENCHANTING, 375));
    assert(!ProfessionTraining::WithinCap({300, 350}, SKILL_ENCHANTING, 375));
    assert(!ProfessionTraining::WithinCap({100, 400}, SKILL_ENCHANTING, 375));
    assert(ProfessionTraining::WithinCap({300, 350}, SKILL_ENCHANTING, 450));

    using namespace ProfessionProgression;
    static_assert(SkillCap(0, 60) == 300);
    static_assert(SkillCap(0, 70) == 375);
    static_assert(SkillCap(0, 80) == 450);
    static_assert(SkillCap(375, 80) == 375);
    static_assert(SkillCap(999, 80) == 450);
    static_assert(EligibleMaterials(true, false, 20));
    static_assert(!EligibleMaterials(false, false, 1));
    static_assert(EligibleMaterials(false, true, 1));
    static_assert(!EligibleMaterials(false, true, 2));
    static_assert(GatherPriority(150, 225, 150, 375) == 3);
    static_assert(GatherPriority(175, 225, 150, 375) == 2);
    static_assert(GatherPriority(200, 225, 150, 375) == 1);
    static_assert(GatherPriority(250, 300, 150, 375) == 0);
    static_assert(GatherPriority(225, 225, 200, 375) == 0);
    static_assert(GatherPriority(375, 450, 350, 375) == 0);
}
