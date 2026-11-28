#include "playerbot/TravelWorkRecovery.h"

#include <cstdint>
#include <iostream>

// Standalone test for the gather-quest part of TravelWorkRecovery.h.
// Build: g++ -std=c++17 -I src tests/TravelWorkRecoveryTest.cpp -o /tmp/twr && /tmp/twr

namespace
{
    int failed = 0;

    void expect(bool condition, const char* name)
    {
        std::cout << (condition ? "PASS " : "FAIL ") << name << std::endl;
        if (!condition)
            failed++;
    }

    constexpr std::uint32_t MIN = 60 * 1000;

    ai::travel_work_recovery::Progress Snapshot(std::uint32_t level, std::uint32_t xp, std::uint32_t money, std::uint32_t questItems)
    {
        ai::travel_work_recovery::Progress progress;
        progress.level = level;
        progress.xp = xp;
        progress.money = money;
        progress.questItems = questItems;
        return progress;
    }
}

int main()
{
    using namespace ai::travel_work_recovery;

    Progress const start = Snapshot(5, 100, 50, 3);

    // Quest items are WORK progress on their own. A drop or a turn-in is not.
    expect(MadeProgress(start, Snapshot(5, 100, 50, 4)), "quest item increase is progress");
    expect(!MadeProgress(start, Snapshot(5, 100, 50, 3)), "unchanged quest items are not progress");
    expect(!MadeProgress(start, Snapshot(5, 100, 50, 2)), "losing quest items is not progress");
    expect(QuestGatherIncreased(0, 1), "a gather count that rises is a gather");
    expect(!QuestGatherIncreased(4, 4), "an equal gather count is not a gather");
    expect(!QuestGatherIncreased(8, 0), "handing a quest in is not a gather");

    // The older progress rules stay.
    expect(MadeProgress(start, Snapshot(6, 100, 50, 3)), "a level change is still progress");
    expect(MadeProgress(start, Snapshot(5, 101, 50, 3)), "experience is still progress");
    expect(MadeProgress(start, Snapshot(5, 100, 51, 3)), "money gained is still progress");
    expect(!MadeProgress(start, Snapshot(5, 100, 49, 3)), "money spent is still not progress");
    expect(!MadeProgress(start, start), "an empty WORK is still not progress");

    // A finished gather is never a failed WORK. A miss still is.
    expect(!IsFailedWork(WorkEnd::Timeout, true, true), "timeout after a gather is not a failure");
    expect(IsFailedWork(WorkEnd::Timeout, false, true), "timeout with nothing gathered is still a failure");
    expect(!IsFailedWork(WorkEnd::Gathered, true, true), "an explicit gather is not a failure");
    expect(!IsFailedWork(WorkEnd::Gathered, false, true), "gather is not a failure even without the other counters");
    expect(IsFailedWork(WorkEnd::Inactive, false, true), "an empty kill destination going inactive is still a failure");
    expect(!IsFailedWork(WorkEnd::Inactive, false, false), "a quest giver going inactive is still not a failure");
    expect(!IsFailedWork(WorkEnd::Inactive, true, true), "inactive after progress is still not a failure");
    expect(IsFailedWork(WorkEnd::Crowded, true, true), "crowded stays a failure even after progress");

    // Only this bot's own quest-gameobject trip, and only after a real increase.
    expect(ReleaseGatherWork(true, 3, 4), "own quest gameobject with a gather is released");
    expect(!ReleaseGatherWork(false, 3, 4), "a grind, a forced trip or a group copy is not released");
    expect(!ReleaseGatherWork(true, 3, 3), "no gather stays on the old cooldown");
    expect(!ReleaseGatherWork(true, 4, 3), "a lost item stays on the old cooldown");

    // A success wipes the 10-60 minute record. The next real miss starts at 10 again.
    {
        Settings const settings;
        Memory memory;
        std::uint64_t const chest = 42;
        std::uint32_t const now = 1000;

        expect(memory.NoteFailure(chest, now, settings) == 10 * MIN, "first miss suppresses for 10 minutes");
        expect(memory.IsSuppressed(chest, now + MIN), "the destination stays suppressed");
        expect(memory.NoteFailure(chest, now + MIN, settings) == 20 * MIN, "a second miss doubles");

        memory.NoteSuccess(chest);
        expect(!memory.IsSuppressed(chest, now + MIN), "a successful gather clears the suppression");
        expect(memory.Failures(chest) == 0, "a successful gather forgets the failure count");
        expect(memory.NoteFailure(chest, now + 2 * MIN, settings) == 10 * MIN, "the next miss starts at 10 minutes, not 20");
        expect(!memory.IsSuppressed(chest + 1, now + 2 * MIN), "another destination is not suppressed");
    }

    // A quest objective with no counter change is counted once, then suppressed
    // on the same 10-minute schedule. Progress still clears that record.
    {
        Settings const settings;
        Memory memory;
        std::uint64_t const wolf = 7;
        std::uint32_t const now = 5000;

        expect(memory.NoteDryObjectiveVisit(wolf, now, settings) == 0, "the first dry visit does not suppress");
        expect(!memory.IsSuppressed(wolf, now), "the objective stays available after one dry visit");
        expect(memory.NoteDryObjectiveVisit(wolf, now + MIN, settings) == 10 * MIN, "the second dry visit suppresses for 10 minutes");
        expect(memory.IsSuppressed(wolf, now + MIN), "the objective is suppressed after repeated dry visits");
        memory.NoteSuccess(wolf);
        expect(!memory.IsSuppressed(wolf, now + MIN), "objective progress clears a dry suppression");
        expect(memory.NoteDryObjectiveVisit(wolf, now + 2 * MIN, settings) == 0, "the streak starts again after progress");
    }

    if (failed)
        std::cout << failed << " failed" << std::endl;
    else
        std::cout << "all passed" << std::endl;
    return failed ? 1 : 0;
}
