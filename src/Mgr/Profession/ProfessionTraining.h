/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_PROFESSIONTRAINING_H
#define PLAYERBOTS_PROFESSIONTRAINING_H

#include <algorithm>

#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Trainer.h"

namespace ProfessionTraining
{
inline uint32 RankCap(uint32 spellId, uint32 skill)
{
    auto rank = [skill](uint32 learned)
    {
        SpellLearnSkillNode const* node = sSpellMgr->GetSpellLearnSkill(learned);
        return node && (!skill || node->skill == skill) ? uint32(node->maxvalue) : 0u;
    };

    uint32 result = rank(spellId);
    if (SpellInfo const* spell = sSpellMgr->GetSpellInfo(spellId))
        for (auto const& effect : spell->Effects)
            if (effect.Effect == SPELL_EFFECT_LEARN_SPELL && effect.TriggerSpell)
                result = std::max(result, rank(effect.TriggerSpell));
    return result;
}

inline bool WithinCap(Trainer::Spell const& spell, uint32 skill, uint32 cap)
{
    return spell.ReqSkillRank <= cap && RankCap(spell.SpellId, skill) <= cap;
}
}  // namespace ProfessionTraining

#endif
