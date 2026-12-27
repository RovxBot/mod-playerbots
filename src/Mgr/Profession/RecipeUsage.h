/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_RECIPEUSAGE_H
#define PLAYERBOTS_RECIPEUSAGE_H

#include <array>

#include "DBCStores.h"
#include "ItemTemplate.h"
#include "Player.h"
#include "SpellInfo.h"
#include "SpellMgr.h"

namespace RecipeUsage
{
enum class State
{
    NotRecipe,
    LearnNow,
    Future,
    Known,
    OtherProfession,
    Unknown
};

constexpr uint32 SPELL_LEARNING_1 = 483;
constexpr uint32 SPELL_LEARNING_2 = 55884;

inline std::array<uint32, MAX_SPELL_EFFECTS> LearnedSpells(ItemTemplate const* proto)
{
    std::array<uint32, MAX_SPELL_EFFECTS> spells{};
    if (!proto || proto->Class != ITEM_CLASS_RECIPE)
        return spells;

    if (proto->Spells[0].SpellId == SPELL_LEARNING_1 || proto->Spells[0].SpellId == SPELL_LEARNING_2)
    {
        if (sSpellMgr->GetSpellInfo(proto->Spells[1].SpellId))
            spells[0] = proto->Spells[1].SpellId;
        return spells;
    }

    if (SpellInfo const* spell = sSpellMgr->GetSpellInfo(proto->Spells[0].SpellId))
        for (uint8 index = 0; index < MAX_SPELL_EFFECTS; ++index)
        {
            auto const& effect = spell->Effects[index];
            if (effect.Effect != SPELL_EFFECT_LEARN_SPELL)
                continue;
            if (!effect.TriggerSpell || !sSpellMgr->GetSpellInfo(effect.TriggerSpell))
                return {};
            spells[index] = effect.TriggerSpell;
        }

    return spells;
}

inline uint32 Skill(ItemTemplate const* proto)
{
    if (proto->RequiredSkill)
        return proto->RequiredSkill;
    switch (proto->SubClass)
    {
        case ITEM_SUBCLASS_LEATHERWORKING_PATTERN:
            return SKILL_LEATHERWORKING;
        case ITEM_SUBCLASS_TAILORING_PATTERN:
            return SKILL_TAILORING;
        case ITEM_SUBCLASS_ENGINEERING_SCHEMATIC:
            return SKILL_ENGINEERING;
        case ITEM_SUBCLASS_BLACKSMITHING:
            return SKILL_BLACKSMITHING;
        case ITEM_SUBCLASS_COOKING_RECIPE:
            return SKILL_COOKING;
        case ITEM_SUBCLASS_ALCHEMY_RECIPE:
            return SKILL_ALCHEMY;
        case ITEM_SUBCLASS_FIRST_AID_MANUAL:
            return SKILL_FIRST_AID;
        case ITEM_SUBCLASS_ENCHANTING_FORMULA:
            return SKILL_ENCHANTING;
        case ITEM_SUBCLASS_FISHING_MANUAL:
            return SKILL_FISHING;
        case ITEM_SUBCLASS_JEWELCRAFTING_RECIPE:
            return SKILL_JEWELCRAFTING;
        default:
            return 0;
    }
}

inline State Classify(Player* bot, ItemTemplate const* proto)
{
    if (!proto || proto->Class != ITEM_CLASS_RECIPE || proto->StartQuest)
        return State::NotRecipe;
    bool found = false;
    bool unknown = false;
    for (uint32 spell : LearnedSpells(proto))
        if (spell)
        {
            found = true;
            unknown |= !bot->HasSpell(spell);
        }
    if (found && !unknown)
        return State::Known;
    uint32 const skill = Skill(proto);
    if (skill && !bot->HasSkill(skill))
        return State::OtherProfession;
    if (!found)
        return State::Unknown;
    return bot->CanUseItem(proto) == EQUIP_ERR_OK ? State::LearnNow : State::Future;
}

inline bool KeepOne(State state)
{
    return state == State::LearnNow || state == State::Future || state == State::Unknown;
}
}  // namespace RecipeUsage

#endif
