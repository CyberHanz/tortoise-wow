#pragma once

#include <cstddef>
#include <cstdint>

// QUEST_REQSOURCE_TRAVEL_FIX_20261107
// A quest's ReqSourceId item that an objective needs (its use spell is the
// objective's ReqSpellCast on the objective creature/gameobject) gets its drop
// sources as travel destinations of that objective, like ReqItemId drops.
// Such a drop destination is only active while the objective is open and the
// bag holds fewer than ReqSourceCount of the item, so a bot that has the item
// goes to the objective instead of farming more. Test case from the world
// database: Marla's Last Wish (ReqSourceId1 Samuel's Remains, dropped by
// Samuel Fipps; ReqSpellCast1 = the item's spell on Marla's Grave). Nothing
// here knows an id; pure rules only, the data lookups live in QuestValues.cpp
// and TravelMgr.cpp.

namespace ai
{
namespace quest_source
{
    // The source item serves this objective: the objective names a target and
    // a spell, the quest wants at least one of the item, and one of the item's
    // spells is that spell.
    inline bool SourceItemServesObjective(std::int32_t reqCreatureOrGO, std::uint32_t reqSpell, std::uint32_t sourceItem,
        std::uint32_t reqSourceCount, std::uint32_t const* itemSpells, std::size_t count)
    {
        if (!reqCreatureOrGO || !reqSpell || !sourceItem || !reqSourceCount)
            return false;
        for (std::size_t i = 0; i < count; ++i)
            if (itemSpells[i] == reqSpell)
                return true;
        return false;
    }

    // This destination entry is a drop source of the item, not the objective
    // target itself.
    inline bool IsSourceDropEntry(std::int32_t entry, std::int32_t reqCreatureOrGO, bool entryDropsSource)
    {
        return entry != 0 && entry != reqCreatureOrGO && entryDropsSource;
    }

    // Keep farming the drop source only while the objective is open and the
    // bag is short of the item.
    inline bool SourceDropActive(bool objectiveOpen, std::uint32_t carried, std::uint32_t needed)
    {
        return objectiveOpen && needed > 0 && carried < needed;
    }
}
}
