#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Quest travel selection (QUEST_SELECTION_FIX_20261018).
//
// Findings: claude/patos-quest-3116-selection-analysis.md. A level 1 High Elf
// in Dun Morogh kept travelling to a class quest on Teldrassil it could not
// take, because:
//
//   1. MaxLevel 0 ("no maximum", 97% of quest_template) was read as
//      "maximum 0": every ordinary pick-up was impossible, only class quests
//      passed (and only with the LLM quest plan on).
//   2. Whether a pick-up was active was decided per NPC (any quest of the NPC
//      available), not per quest: race, class and prerequisites of the quest
//      itself were never checked.
//   3. The level-scaled pick-up search passed entries = {0}; destinations are
//      keyed by quest id, so it never returned anything. Only an unbounded
//      10,000 yard fallback found pick-ups.
//   4. Distances across maps added squared legs (a^2 + p^2 + b^2) instead of
//      squaring the summed route (a + p + b)^2, so a trip over a boat looked
//      far shorter than it is.
//
// Value-only on purpose: no Player, Quest, WorldObject or database access, so
// the rules can be unit tested on their own. The callers pass the numbers.
namespace ai::quest_travel_selection
{
    // ---- 1 ------------------------------------------------------------------

    // Level window of a quest pick-up, as Player::CanTakeQuest and
    // Player::SatisfyQuestLevel define it: MaxLevel 0 means no maximum.
    inline bool PickupLevelAllowed(std::uint32_t level, std::uint32_t minLevel, std::uint32_t maxLevel)
    {
        if (level < minLevel)
            return false;
        return maxLevel == 0 || level <= maxLevel;
    }

    // ---- 2 ------------------------------------------------------------------

    // Static race/class check, cheap enough for the asynchronous destination
    // search (Player::SatisfyQuestRace / SatisfyQuestClass with the masks
    // copied into PlayerTravelInfo). A bot in a group is not filtered here:
    // a group member may be the one who can take the quest, which the
    // per-quest "group or" check in IsActive then decides.
    inline bool PickupRaceClassAllowed(std::uint32_t requiredRaces, std::uint32_t raceMask,
        std::uint32_t requiredClasses, std::uint32_t classMask, bool inGroup)
    {
        if (inGroup)
            return true;
        if (requiredRaces && !(requiredRaces & raceMask))
            return false;
        if (requiredClasses && !(requiredClasses & classMask))
            return false;
        return true;
    }

    // ---- 3 ------------------------------------------------------------------

    // Entry filter for TravelMgr::GetDestinations. A quest fetch stores its
    // quest id; 0 means "any quest" and must not filter at all.
    inline std::vector<std::int32_t> QuestFetchEntries(std::int32_t questId)
    {
        if (!questId)
            return {};
        return { questId };
    }

    // The same rule GetDestinations applies: an empty list accepts everything.
    inline bool EntryFilterAccepts(std::vector<std::int32_t> const& entries, std::int32_t key)
    {
        return entries.empty() || std::find(entries.begin(), entries.end(), key) != entries.end();
    }

    // Search radii (unchanged values, moved here so they can be tested).
    inline float PickupSearchRange(std::uint32_t level)
    {
        return std::max(2000.f, 400.f + level * 10.f);
    }

    inline float ActiveQuestRange(std::uint32_t level)
    {
        return std::max(5000.f, 1000.f + (level * level) * 75.f);
    }

    // Fallback pick-up search when nothing else was found. Was the 10,000
    // yard default for every level. Now the active-quest range, capped at the
    // old default: 5,000 yards up to level 8, growing to 10,000 at level 11.
    constexpr float PICKUP_FALLBACK_CAP = 10000.f;

    inline float PickupFallbackRange(std::uint32_t level)
    {
        return std::min(PICKUP_FALLBACK_CAP, ActiveQuestRange(level));
    }

    // ---- 4 ------------------------------------------------------------------

    // Squared length of a route made of legs whose squared lengths are given
    // (plus an optional portal length): (sqrt(a) + portal + sqrt(b))^2.
    // Squaring the sum keeps every caller's "squared distance" contract while
    // the route is no longer shortened to sqrt(a^2 + b^2).
    inline float RouteSqDistance(float firstLegSq, float portalLength, float secondLegSq)
    {
        float const a = firstLegSq > 0.f ? std::sqrt(firstLegSq) : 0.f;
        float const b = secondLegSq > 0.f ? std::sqrt(secondLegSq) : 0.f;
        float const total = a + (portalLength > 0.f ? portalLength : 0.f) + b;
        return total * total;
    }
}
