#pragma once

// EXPLORATION_QUEST_TRAVEL_FIX_20261106
// Exploration/event quests complete when the player walks into an areatrigger
// listed in areatrigger_involvedrelation (core: HandleAreaTriggerOpcode ->
// AreaExploredOrEventHappens). Travel destinations were built only from
// creature/GO/item objective rows, so those quests had giver+taker only and
// bots never reached the trigger. Encode each involved areatrigger as a
// destination entry (outside the real gameobject id space), attach the
// trigger's DB/DBC position, and keep NeedQuestObjective true until explored.
// No quest-id list: every involvedrelation row is a destination.
//
// EXPLORATION_QUEST_TRAVEL_FIX2_20261106
// AT travel points must not be typed as HIGHGUID_GAMEOBJECT. That made
// QuestGameObjectPointReady Observe a non-existent GO (shared counter=1) and
// GetPartitions dropped every AT objective. Points use a synthetic non-GO
// guid (unique per trigger); NoteQuestGameObjectSpawn skips AT entries;
// QuestGameObjectPointReady treats IsAreaTriggerQuestEntry like entry>=0.

#include <cstdint>
#include <limits>

namespace ai
{
namespace exploration_quest_travel
{
    // Gameobject travel entries use -goId with goId typically << 1e6.
    // Place areatrigger keys far above that so -Entry never collides with a GO.
    constexpr std::int32_t kAreaTriggerEntryBase = 1900000000;

    inline bool TriggerIdFitsEntry(std::uint32_t triggerId)
    {
        return triggerId <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max() - kAreaTriggerEntryBase);
    }

    inline std::int32_t EntryForAreaTrigger(std::uint32_t triggerId)
    {
        return -(kAreaTriggerEntryBase + static_cast<std::int32_t>(triggerId));
    }

    inline bool IsAreaTriggerQuestEntry(std::int32_t entry)
    {
        if (entry >= 0)
            return false;
        return static_cast<std::uint32_t>(-entry) >= static_cast<std::uint32_t>(kAreaTriggerEntryBase);
    }

    inline std::uint32_t AreaTriggerIdFromEntry(std::int32_t entry)
    {
        return static_cast<std::uint32_t>(-entry) - static_cast<std::uint32_t>(kAreaTriggerEntryBase);
    }

    // EXPLORATION_QUEST_TRAVEL_FIX2_20261106: unique ObjectGuid raw for AT
    // travel points. High 16 bits stay 0 so IsGameObject() is false; low bits
    // carry triggerId so pointsMap keys do not collide across triggers.
    inline std::uint64_t TravelGuidRawForAreaTrigger(std::uint32_t triggerId)
    {
        return (static_cast<std::uint64_t>(triggerId) << 32) | static_cast<std::uint64_t>(triggerId);
    }

    // HighGuid nibble of a packed ObjectGuid (same shift as ObjectGuid::GetHigh).
    inline std::uint16_t ObjectGuidHighNibble(std::uint64_t raw)
    {
        return static_cast<std::uint16_t>((raw >> 48) & 0xFFFFu);
    }

    // Blizzard HIGHGUID_GAMEOBJECT = 0xF110. AT travel raws must never use it.
    constexpr std::uint16_t kGameObjectHighGuid = 0xF110;

    inline bool TravelGuidRawIsGameObject(std::uint64_t raw)
    {
        return ObjectGuidHighNibble(raw) == kGameObjectHighGuid;
    }

    // Mirrors TravelMgr::QuestGameObjectPointReady early-outs for creatures
    // and AT-encoded destinations (real negative GO entries still go through
    // availability). Pure for unit tests.
    inline bool QuestObjectiveSkipsGameObjectReady(std::int32_t destinationEntry)
    {
        return destinationEntry >= 0 || IsAreaTriggerQuestEntry(destinationEntry);
    }

    // Pure: still need the explore step (objective destinations stay active).
    // hasExploreFlag: QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT (or equivalent).
    // isIncomplete / explored: from the player quest status row.
    inline bool NeedsExploreObjective(bool hasExploreFlag, bool isIncomplete, bool explored)
    {
        return hasExploreFlag && isIncomplete && !explored;
    }

    // Pure: fire CMSG_AREATRIGGER while working an areatrigger objective that
    // still needs explore and the bot is inside the core's accept delta.
    inline bool ShouldFireAreaTrigger(bool isAreaTriggerEntry, bool stillNeedsExplore, bool insideTriggerZone)
    {
        return isAreaTriggerEntry && stillNeedsExplore && insideTriggerZone;
    }

    // NEED_QUEST_OBJECTIVE_SPLIT_20261106
    // Index-based "need quest objective" must not OR quest-wide !m_explored onto
    // kill/item/GO rows: that kept creature destinations IsActive after counts
    // were met (mixed explore+kill quests). Concrete rows use counts only;
    // empty rows (explore-only) may still use needExplore. AT destinations
    // are gated by NeedsExploreObjective / IsAreaTriggerQuestEntry in IsActive.
    inline bool ObjectiveHasConcreteReq(bool hasItemReq, bool hasCreatureOrGoReq)
    {
        return hasItemReq || hasCreatureOrGoReq;
    }

    inline bool NeedQuestObjectiveIndex(bool needItems, bool needCreatures, bool needExplore,
        bool objectiveHasConcreteReq)
    {
        if (objectiveHasConcreteReq)
            return needItems || needCreatures;
        return needItems || needCreatures || needExplore;
    }

    // Travel fetch: AT destinations are registered as QuestObjective1 (index 0).
    // Keep that purpose searchable while explore remains, even when concrete
    // counts on index 0 are already met.
    inline bool FetchQuestObjective1ForExplore(bool needExplore)
    {
        return needExplore;
    }

    // Destination IsActive: AT stays until explored; concrete uses index need.
    inline bool AreaTriggerObjectiveDestinationActive(bool isAreaTriggerEntry, bool needExplore)
    {
        return isAreaTriggerEntry && needExplore;
    }
}
}
