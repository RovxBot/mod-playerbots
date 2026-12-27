/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#pragma once
#include <array>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

using uint32 = uint32_t;
using uint8 = uint8_t;
constexpr uint8 MAX_SPELL_EFFECTS = 3;
constexpr uint32 ITEM_CLASS_RECIPE = 9;
constexpr uint32 ITEM_SUBCLASS_LEATHERWORKING_PATTERN = 1;
constexpr uint32 ITEM_SUBCLASS_TAILORING_PATTERN = 2;
constexpr uint32 ITEM_SUBCLASS_ENGINEERING_SCHEMATIC = 3;
constexpr uint32 ITEM_SUBCLASS_BLACKSMITHING = 4;
constexpr uint32 ITEM_SUBCLASS_COOKING_RECIPE = 5;
constexpr uint32 ITEM_SUBCLASS_ALCHEMY_RECIPE = 6;
constexpr uint32 ITEM_SUBCLASS_FIRST_AID_MANUAL = 7;
constexpr uint32 ITEM_SUBCLASS_ENCHANTING_FORMULA = 8;
constexpr uint32 ITEM_SUBCLASS_FISHING_MANUAL = 9;
constexpr uint32 ITEM_SUBCLASS_JEWELCRAFTING_RECIPE = 10;
constexpr uint32 SKILL_LEATHERWORKING = 165;
constexpr uint32 SKILL_TAILORING = 197;
constexpr uint32 SKILL_ENGINEERING = 202;
constexpr uint32 SKILL_BLACKSMITHING = 164;
constexpr uint32 SKILL_COOKING = 185;
constexpr uint32 SKILL_ALCHEMY = 171;
constexpr uint32 SKILL_FIRST_AID = 129;
constexpr uint32 SKILL_ENCHANTING = 333;
constexpr uint32 SKILL_FISHING = 356;
constexpr uint32 SKILL_JEWELCRAFTING = 755;
constexpr uint32 EQUIP_ERR_OK = 0;

struct ItemTemplate
{
    uint32 Class = ITEM_CLASS_RECIPE;
    uint32 SubClass = ITEM_SUBCLASS_ENCHANTING_FORMULA;
    uint32 RequiredSkill = 0;
    uint32 RequiredSkillRank = 0;
    uint32 StartQuest = 0;
    struct ItemSpell { uint32 SpellId = 0; };
    std::array<ItemSpell, 5> Spells{};
};

struct Player
{
    std::unordered_set<uint32> Spells;
    std::unordered_set<uint32> Skills;
    bool CanUse = true;
    bool HasSpell(uint32 spell) const { return Spells.contains(spell); }
    bool HasSkill(uint32 skill) const { return Skills.contains(skill); }
    uint32 CanUseItem(ItemTemplate const*) const { return CanUse ? EQUIP_ERR_OK : 1; }
};

constexpr uint32 SPELL_EFFECT_LEARN_SPELL = 36;
struct SpellInfo
{
    struct SpellEffect
    {
        uint32 Effect = 0;
        uint32 TriggerSpell = 0;
    };
    std::array<SpellEffect, MAX_SPELL_EFFECTS> Effects{};
};

struct SpellLearnSkillNode
{
    uint32 skill = 0;
    uint32 maxvalue = 0;
};

struct SpellMgr
{
    std::unordered_map<uint32, SpellInfo> Spells;
    std::unordered_map<uint32, SpellLearnSkillNode> Ranks;
    SpellInfo const* GetSpellInfo(uint32 spell) const
    {
        auto const itr = Spells.find(spell);
        return itr == Spells.end() ? nullptr : &itr->second;
    }
    SpellLearnSkillNode const* GetSpellLearnSkill(uint32 spell) const
    {
        auto const itr = Ranks.find(spell);
        return itr == Ranks.end() ? nullptr : &itr->second;
    }
};
inline SpellMgr fakeSpellMgr;
inline SpellMgr* sSpellMgr = &fakeSpellMgr;

namespace Trainer
{
struct Spell
{
    uint32 SpellId = 0;
    uint32 ReqSkillRank = 0;
};
}
