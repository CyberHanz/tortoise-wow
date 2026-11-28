// GROUP_OBJECTIVE_PROGRESS_20261121
// Rules of GroupObjectiveProgress.h, driven through the WORK end decision of
// TravelTarget::NoteWorkEnd (objective moved -> NoteSuccess, otherwise a dry
// visit) with the real TravelWorkRecovery.h memory.
#include "../../modules/mod-playerbots/src/playerbot/GroupObjectiveProgress.h"
#include "../../modules/mod-playerbots/src/playerbot/TravelWorkRecovery.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

namespace gop = ai::group_objective_progress;
namespace twr = ai::travel_work_recovery;

namespace
{
    constexpr std::uint64_t Ravanne = 970;
    constexpr std::uint64_t Malurith = 2190;
    constexpr std::uint64_t Third = 3000;

    // Quest 319 "A Favor for Evershine", objective 3 (Snow Leopard, 8 kills).
    constexpr std::uint32_t NeedLeopards = 8;

    struct Member
    {
        std::uint64_t guid;
        bool holds;          // quest in the log, not rewarded
        bool incomplete;
        std::uint32_t credits;
    };

    // TakeSnapshot: holders only, one entry per member, never summed.
    gop::Snapshot Snapshot(std::vector<Member> const& members)
    {
        gop::Snapshot snapshot;
        for (Member const& m : members)
            if (m.holds)
                snapshot.push_back({ m.guid, gop::MemberObjectiveCount(0, m.credits) });
        return snapshot;
    }

    // AnyNearMemberShort over the same members.
    bool AnyShort(std::vector<Member> const& members, bool started)
    {
        for (Member const& m : members)
        {
            if (!m.holds)
                continue;
            bool const s = started ? gop::MemberStartedShort(m.incomplete, 0, 0, m.credits, NeedLeopards) :
                gop::MemberShort(m.incomplete, 0, 0, m.credits, NeedLeopards);
            if (s)
                return true;
        }
        return false;
    }

    // TravelTarget::NoteWorkEnd for a creature objective WORK that timed out:
    // moved -> NoteSuccess, otherwise a dry visit. Returns the suppression.
    std::uint32_t EndWork(twr::Memory& memory, std::uint64_t key, std::uint32_t now,
        gop::Snapshot const& atWork, gop::Snapshot const& atEnd)
    {
        if (gop::AnyMemberProgressed(atWork, atEnd))
        {
            memory.NoteSuccess(key);
            return 0;
        }
        return memory.NoteDryObjectiveVisit(key, now, twr::Settings{});
    }
}

int main()
{
    // Solo bot: the old own counter, unchanged.
    CHECK(gop::AnyMemberProgressed({ { Malurith, 5 } }, { { Malurith, 6 } }));
    CHECK(!gop::AnyMemberProgressed({ { Malurith, 5 } }, { { Malurith, 5 } }));
    CHECK(!gop::AnyMemberProgressed({}, {}));

    // Leader without the quest (the reported case): Ravanne holds no 319,
    // Malurith goes 5 -> 6. Old own counter: 0 -> 0, no progress. Now: progress.
    std::vector<Member> group = { { Ravanne, false, false, 0 }, { Malurith, true, true, 5 } };
    gop::Snapshot const atWork = Snapshot(group);
    CHECK(atWork.size() == 1 && atWork[0].guid == Malurith);
    group[1].credits = 6;
    CHECK(gop::AnyMemberProgressed(atWork, Snapshot(group)));
    CHECK(!gop::AnyMemberProgressed(gop::Snapshot{}, gop::Snapshot{})); // old leader-only view

    // Shared kill: both holders get the credit. One kill is one step per
    // member; the per-member rule needs no sum.
    std::vector<Member> both = { { Ravanne, true, true, 3 }, { Malurith, true, true, 5 } };
    gop::Snapshot const sharedBefore = Snapshot(both);
    both[0].credits = 4;
    both[1].credits = 6;
    CHECK(gop::AnyMemberProgressed(sharedBefore, Snapshot(both)));

    // No double count of completion: Ravanne 8/8, Malurith 7/8. A sum (15)
    // would call the objective done; per member Malurith is still short.
    std::vector<Member> nearlyDone = { { Ravanne, true, true, 8 }, { Malurith, true, true, 7 } };
    CHECK(AnyShort(nearlyDone, false));
    nearlyDone[1].credits = 8;
    CHECK(!AnyShort(nearlyDone, false));

    // Membership changes are not progress: Malurith leaves the range (gone
    // from the snapshot) and a third member joins with a higher counter. A
    // sum would rise 5 -> 7.
    CHECK(!gop::AnyMemberProgressed({ { Malurith, 5 } }, { { Third, 7 } }));
    // Quest dropped and taken again: counter fell, no progress.
    CHECK(!gop::AnyMemberProgressed({ { Malurith, 5 } }, { { Malurith, 0 } }));
    // One member falls back (retaken), another rises: progress.
    CHECK(gop::AnyMemberProgressed({ { Ravanne, 5 }, { Malurith, 3 } }, { { Ravanne, 0 }, { Malurith, 4 } }));

    // WORK end with the real recovery memory. Stagnation still suppresses
    // after two dry visits; member progress clears the record.
    {
        twr::Memory memory;
        std::uint64_t const key = 0x319;
        gop::Snapshot const s5 = { { Malurith, 5 } };
        gop::Snapshot const s6 = { { Malurith, 6 } };

        // Old behaviour for the leader (own counter only): two dry visits.
        CHECK(EndWork(memory, key, 1000, {}, {}) == 0);
        CHECK(EndWork(memory, key, 2000, {}, {}) > 0);
        CHECK(memory.IsSuppressed(key, 2001));

        // Group progress: NoteSuccess clears the suppression.
        twr::Memory groupMemory;
        CHECK(EndWork(groupMemory, key, 1000, s5, s5) == 0);   // one dry visit
        CHECK(EndWork(groupMemory, key, 2000, s5, s6) == 0);   // Malurith progressed
        CHECK(!groupMemory.IsSuppressed(key, 2001));
        CHECK(EndWork(groupMemory, key, 3000, s6, s6) == 0);   // counted again from zero
        CHECK(!groupMemory.IsSuppressed(key, 3001));

        // Real stagnation (unreachable or empty spot): nobody progresses.
        CHECK(EndWork(groupMemory, key, 4000, s6, s6) > 0);
        CHECK(groupMemory.IsSuppressed(key, 4001));
    }

    // Started and short (grey trip exemption): 0/8 not started, 5/8 yes,
    // 8/8 done, complete status not short.
    CHECK(!gop::MemberStartedShort(true, 0, 0, 0, NeedLeopards));
    CHECK(gop::MemberStartedShort(true, 0, 0, 5, NeedLeopards));
    CHECK(!gop::MemberStartedShort(true, 0, 0, 8, NeedLeopards));
    CHECK(!gop::MemberStartedShort(false, 0, 0, 5, NeedLeopards));
    CHECK(gop::MemberShort(true, 0, 0, 0, NeedLeopards));
    CHECK(gop::MemberShort(true, 2, 5, 0, 0));      // item objective
    CHECK(!gop::MemberShort(true, 0, 0, 0, 0));     // nothing required on this index

    // Grind exemption: only the creature of the active objective trip, only
    // while a member is short. A member without the quest helps (the caller
    // passes the group's shortness, not its own log).
    CHECK(gop::HelpsActiveObjective(1201, 1201, true));
    CHECK(!gop::HelpsActiveObjective(1201, 1202, true));  // other grey creature: old filters
    CHECK(!gop::HelpsActiveObjective(1201, 1201, false)); // objective done for everybody
    CHECK(!gop::HelpsActiveObjective(0, 1201, true));     // no objective trip
    CHECK(!gop::HelpsActiveObjective(-1201, 1201, true)); // gameobject objective

    // Grey objective trip: group + objective + started/short. Solo and givers unchanged.
    CHECK(gop::GreyObjectiveTripAllowed(true, true, true));
    CHECK(!gop::GreyObjectiveTripAllowed(false, true, true));
    CHECK(!gop::GreyObjectiveTripAllowed(true, false, true));
    CHECK(!gop::GreyObjectiveTripAllowed(true, true, false));

    // Grey clean-up keeps the quest of the group's active objective trip.
    CHECK(gop::KeepGreyQuestOfGroupTrip(true, 319, 319));
    CHECK(!gop::KeepGreyQuestOfGroupTrip(true, 320, 319));
    CHECK(!gop::KeepGreyQuestOfGroupTrip(false, 319, 319));
    CHECK(!gop::KeepGreyQuestOfGroupTrip(true, 0, 0));

    std::cout << "GroupObjectiveProgressTest passed\n";
    return 0;
}
