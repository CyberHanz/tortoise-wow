#pragma once

#include <cstdint>
#include <vector>

// GROUP_OBJECTIVE_PROGRESS_20261121
// Quest objective progress of a bot group, judged per member.
//
// The travel target used to read only the traveler's own quest log. A group
// leader working an objective of a member (the leader's search fetches the
// objectives of all members) never saw progress: no WORK extension, every
// WORK a dry visit (suppression after two), the interrupted objective was
// neither remembered nor resumed, the "keep"/"started" preferences of
// SetBestTarget ignored it, and the grey / no-xp grind filters skipped its
// creatures for the members without the quest.
//
// Rules:
//  - Counters are kept per member (guid), never summed. A shared kill raises
//    the counter of every member that gets the credit; summing would count it
//    more than once. Progress = at least one member present in both samples
//    has a higher counter now. A member that joined, left or dropped the
//    quest between the samples is no progress.
//  - Members: the bot itself plus group members on its map within
//    reactDistance (GroupObjectiveProgressWiring.h). Solo bots: exactly the
//    old own counter.
//  - The grey / no-xp grind exemption covers only the creature entry of the
//    bot's active quest objective trip, while a member is still short of it.
//    Every other grey creature keeps the old filters.
//  - A grey objective trip is no longer refused as "far" in a group while a
//    member near the bot (the bot included) has started that objective and is
//    still short. Givers, takers and solo bots keep the old grey rules. The
//    grey quest clean-up keeps the quest of the group's active objective trip.
//  - Timeouts, the extension retry cap, route recovery and dry-visit
//    suppression stay; they now fire when no member makes progress.
//
// Standalone (no server headers): tests/architecture/GroupObjectiveProgressTest.cpp.

namespace ai
{
namespace group_objective_progress
{
    struct MemberCount
    {
        std::uint64_t guid = 0;
        std::uint32_t count = 0;
    };

    using Snapshot = std::vector<MemberCount>;

    // One member's counter of one objective index (items + creature/GO
    // credits), the value TravelTarget::QuestObjectiveCount has for the bot.
    inline std::uint32_t MemberObjectiveCount(std::uint32_t items, std::uint32_t credits)
    {
        return items + credits;
    }

    inline MemberCount const* Find(Snapshot const& snapshot, std::uint64_t guid)
    {
        for (MemberCount const& entry : snapshot)
            if (entry.guid == guid)
                return &entry;
        return nullptr;
    }

    inline bool AnyMemberProgressed(Snapshot const& before, Snapshot const& now)
    {
        for (MemberCount const& entry : now)
        {
            MemberCount const* const old = Find(before, entry.guid);
            if (old && entry.count > old->count)
                return true;
        }
        return false;
    }

    // Same rule as the SetBestTarget "keep" check (KeepPartialObjective) and
    // QuestObjectiveStillShort: the quest is incomplete and the items or the
    // credits of this objective index are below what it asks.
    inline bool MemberShort(bool incomplete, std::uint32_t haveItems, std::uint32_t needItems,
        std::uint32_t haveCredits, std::uint32_t needCredits)
    {
        return incomplete && (needItems > haveItems || needCredits > haveCredits);
    }

    inline bool MemberStartedShort(bool incomplete, std::uint32_t haveItems, std::uint32_t needItems,
        std::uint32_t haveCredits, std::uint32_t needCredits)
    {
        return MemberShort(incomplete, haveItems, needItems, haveCredits, needCredits) && haveItems + haveCredits > 0;
    }

    // objectiveEntry: entry of the bot's quest objective trip in TRAVEL or
    // WORK, 0 without one. Only creature objectives (entry > 0).
    inline bool HelpsActiveObjective(std::int32_t objectiveEntry, std::uint32_t creatureEntry, bool memberShort)
    {
        return objectiveEntry > 0 && std::uint32_t(objectiveEntry) == creatureEntry && memberShort;
    }

    inline bool GreyObjectiveTripAllowed(bool inGroup, bool isObjective, bool memberStartedShort)
    {
        return inGroup && isObjective && memberStartedShort;
    }

    // The grey quest clean-up does not drop the quest of the objective trip
    // the group is on (own or the leader's, TRAVEL/WORK). Solo: unchanged.
    inline bool KeepGreyQuestOfGroupTrip(bool inGroup, std::uint32_t questId, std::uint32_t activeTripQuestId)
    {
        return inGroup && questId && questId == activeTripQuestId;
    }
}
}
