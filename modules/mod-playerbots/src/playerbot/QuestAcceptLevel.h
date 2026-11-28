#pragma once

#include <cstdint>

// QUEST_ACCEPT_LEVEL_M3_20261025
// One set of level rules for quest acceptance and for TravelMgr objective
// checks. Before this, a giver destination accepted any quest below
// level+5 while the objective destinations of that quest were rejected for
// QuestLevel > level+1 or creatures more than 4 levels above the bot. An
// organic bot then accepted quests it could not work on. The objective rules
// below are the exact old TravelMgr checks; acceptance (organic only) now
// uses them too. Quests already in the log are never dropped by this.

namespace ai
{
namespace quest_accept_level
{
    // QuestObjectiveTravelDestination::IsPossible: quest level above level+1.
    inline bool ObjectiveQuestLevelAllowed(std::uint32_t questLevel, std::uint32_t botLevel)
    {
        return !(questLevel > botLevel + 1);
    }

    // QuestObjectiveTravelDestination::IsPossible: creature max level more than
    // 4 above the bot (signed difference, as before).
    inline bool ObjectiveCreatureLevelAllowed(std::uint32_t creatureMaxLevel, std::uint32_t botLevel)
    {
        return !(std::int32_t(creatureMaxLevel) - std::int32_t(botLevel) > 4);
    }

    // Organic pickup: the quest level rule, plus the easiest objective creature
    // level of the hardest objective (0 = no creature limit known).
    inline bool OrganicPickupAllowed(std::uint32_t questLevel, std::uint32_t hardestObjectiveCreatureLevel, std::uint32_t botLevel)
    {
        if (!ObjectiveQuestLevelAllowed(questLevel, botLevel))
            return false;
        if (hardestObjectiveCreatureLevel && !ObjectiveCreatureLevelAllowed(hardestObjectiveCreatureLevel, botLevel))
            return false;
        return true;
    }

    // Load-time fold. Per objective keep the easiest destination; an objective
    // that also has a non-creature destination (gameobject, vendor) counts as 0.
    inline std::uint32_t FoldObjectiveMin(std::uint32_t current, bool seen, std::uint32_t candidate)
    {
        if (!seen)
            return candidate;
        return candidate < current ? candidate : current;
    }

    // Per quest keep the hardest objective.
    inline std::uint32_t FoldQuestMax(std::uint32_t current, std::uint32_t objectiveMin)
    {
        return objectiveMin > current ? objectiveMin : current;
    }
}
}
