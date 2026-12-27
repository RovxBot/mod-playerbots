/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef PLAYERBOTS_PROFESSIONPROGRESSIONPOLICY_H
#define PLAYERBOTS_PROFESSIONPROGRESSIONPOLICY_H

#include <algorithm>
#include <cstdint>

namespace ProfessionProgression
{
constexpr uint32_t SkillCap(uint32_t configured, uint32_t maxLevel)
{
    return configured ? std::clamp(configured, 75u, 450u) : maxLevel <= 60 ? 300u : maxLevel <= 70 ? 375u : 450u;
}

constexpr bool EligibleMaterials(bool collected, bool skillUp, uint32_t batch)
{
    return collected || (skillUp && batch == 1);
}

constexpr uint32_t GatherPriority(uint32_t skill, uint32_t maxSkill, uint32_t required, uint32_t cap)
{
    if (skill >= std::min(maxSkill, cap) || skill >= required + 100)
        return 0;
    if (skill >= required + 50)
        return 1;
    if (skill >= required + 25)
        return 2;
    return 3;
}
}  // namespace ProfessionProgression

#endif
