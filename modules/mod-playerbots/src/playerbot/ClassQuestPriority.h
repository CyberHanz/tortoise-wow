#pragma once

#include <cstdint>

// CLASS_QUEST_PRIORITY_20261121
//
// A class quest already in the log outranks an ordinary quest. A finished
// class quest is handed in before anything else. An unfinished one still
// leaves room for an ordinary quest that adds little travel (the extra
// length of going there first and then on to the class quest). A missing
// reward spell makes that room smaller. The same rule is used for every
// bot type. Forced trips and a player focus list that does not name this
// quest are left to the caller.
namespace ai::class_quest_priority
{
    constexpr float kDetourYards = 120.f;
    constexpr float kMissingSpellDetourYards = 40.f;
    constexpr float kStickYards = 40.f;

    inline bool RewardSpellMissing(std::uint32_t rewSpell, bool knowsRewSpell,
        std::uint32_t rewSpellCast, bool knowsRewSpellCast)
    {
        if (rewSpell && !knowsRewSpell)
            return true;
        if (rewSpellCast && !knowsRewSpellCast)
            return true;
        return false;
    }

    inline float DetourBudget(bool missingRewardSpell, bool currentIsClass, bool currentIsOrdinary)
    {
        float budget = missingRewardSpell ? kMissingSpellDetourYards : kDetourYards;
        if (currentIsClass)
            budget -= kStickYards;
        // A missing reward spell does not keep an ordinary trip just because
        // it is the one already selected.
        else if (currentIsOrdinary && !missingRewardSpell)
            budget += kStickYards;
        return budget < 0.f ? 0.f : budget;
    }

    // Extra yards of going to the ordinary point first, then to the class point.
    inline float DetourYards(float ordinaryDist, float classDist, float separation)
    {
        float detour = ordinaryDist + separation - classDist;
        return detour < 0.f ? 0.f : detour;
    }

    // ordinaryDist < 0: nothing else was chosen. separation is the distance
    // between the two points, from the same centre as the two distances.
    inline bool PreferClassPoint(bool forced, bool focusExcludesClass, bool classHandIn, bool classObjective,
        float ordinaryDist, float classDist, float separation, bool missingRewardSpell,
        bool currentIsClass, bool currentIsOrdinary)
    {
        if (forced || focusExcludesClass)
            return false;
        if (classHandIn)
            return true;
        if (!classObjective)
            return false;
        if (ordinaryDist < 0.f)
            return true;
        return DetourYards(ordinaryDist, classDist, separation) >
            DetourBudget(missingRewardSpell, currentIsClass, currentIsOrdinary);
    }
}
