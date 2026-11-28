#include "playerbot/TravelDeadlockRecovery.h"
#include "playerbot/TravelWorkRecovery.h"

#include <atomic>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// Standalone test for TRAVEL_DEADLOCK_RECOVERY_20261024 (TravelDeadlockRecovery.h).
// Build: g++ -std=c++17 -pthread -I src tests/TravelDeadlockRecoveryTest.cpp -o /tmp/tdr && /tmp/tdr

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
}

int main()
{
    using namespace ai::travel_deadlock_recovery;

    // Follower leash: same rule as NeedsLeashedRelease / MoveTo "group_member".
    expect(IsLeashedFollower(true, false, false, true, false, false), "a wandering group member is leashed (Malurith)");
    expect(IsLeashedFollower(true, false, true, false, false, false), "a following group member is leashed");
    expect(IsLeashedFollower(true, false, false, false, true, false), "a staying group member is leashed");
    expect(IsLeashedFollower(true, false, false, false, false, true), "a guarding group member is leashed");
    expect(!IsLeashedFollower(true, true, true, true, true, true), "the group leader is never leashed (Ravanne)");
    expect(!IsLeashedFollower(false, false, true, true, true, true), "a solo bot is never leashed");
    expect(!IsLeashedFollower(true, false, false, false, false, false), "a group member without follow/wander/stay/guard is free");

    // Exempt named requests: forced trips and the class trainer.
    expect(IsLeashExemptNamedRequest("trainer class"), "class trainer request stays allowed");
    expect(IsLeashExemptNamedRequest("pvp"), "pvp request (forced) stays allowed");
    expect(IsLeashExemptNamedRequest("guild meeting"), "guild meeting request (forced) stays allowed");
    expect(IsLeashExemptNamedRequest("guild order"), "guild order request (forced) stays allowed");
    expect(!IsLeashExemptNamedRequest("ammo vendor"), "ammo vendor request is not exempt (Malurith vendor 791)");
    expect(!IsLeashExemptNamedRequest("vendor"), "vendor request is not exempt");
    expect(!IsLeashExemptNamedRequest("trainer mount"), "other trainers are not exempt");
    expect(!IsLeashExemptNamedRequest(""), "empty name is not exempt");

    // Request gate.
    expect(!SkipFollowerRequest(false, true, false), "config off: nothing is skipped");
    expect(SkipFollowerRequest(true, true, false), "config on: a leashed follower's own request is skipped");
    expect(!SkipFollowerRequest(true, true, true), "config on: an exempt request of a leashed follower runs");
    expect(!SkipFollowerRequest(true, false, false), "config on: a leader or solo bot is never skipped");

    // Route failure memory selection.
    expect(!NoteNonQuestRouteFailure(false, false, true, false), "config off: no non-quest route memory");
    expect(NoteNonQuestRouteFailure(true, false, true, false), "config on: a failed vendor route is remembered");
    expect(!NoteNonQuestRouteFailure(true, true, true, false), "quest destinations stay with the quest memory");
    expect(!NoteNonQuestRouteFailure(true, false, false, false), "temporary / null destinations are not remembered");
    expect(!NoteNonQuestRouteFailure(true, false, true, true), "the class trainer is never remembered");

    // The remembered route uses the existing work memory: 10 min, doubling, cap 60.
    {
        using namespace ai::travel_work_recovery;
        Settings const settings;
        Memory memory;
        std::uint64_t const vendor791 = 0x791;
        std::uint32_t now = 1000;
        expect(memory.NoteFailure(vendor791, now, settings) == 10 * MIN, "first route failure suppresses 10 minutes");
        expect(memory.IsSuppressed(vendor791, now + 9 * MIN), "the vendor is skipped by the next searches");
        expect(!memory.IsSuppressed(vendor791, now + 11 * MIN), "the vendor is allowed again after 10 minutes");
        now += 11 * MIN;
        expect(memory.NoteFailure(vendor791, now, settings) == 20 * MIN, "a repeated route failure doubles");
        now += 21 * MIN;
        expect(memory.NoteFailure(vendor791, now, settings) == 40 * MIN, "third failure 40 minutes");
        now += 41 * MIN;
        expect(memory.NoteFailure(vendor791, now, settings) == 60 * MIN, "capped at 60 minutes");
        expect(!memory.IsSuppressed(0x792, now), "another destination is not affected");
    }

    // Leash reason.
    expect(std::string(LeashReason(true)) == "follower_leash", "follower leash reason name");
    expect(std::string(LeashReason(false)) == "free_move_blocked", "free move reason name");

    // Aggregate: at most one summary per window, only on events.
    {
        Aggregate aggregate;
        std::uint32_t snapshot[COUNTER_COUNT] = {};
        std::uint32_t elapsed = 0;
        expect(!aggregate.Note(FollowerLeash, 1000, 300, snapshot, elapsed), "first event opens the window");
        expect(!aggregate.Note(FreeMoveBlocked, 1100, 300, snapshot, elapsed), "no summary inside the window");
        expect(!aggregate.Note(FollowerRequestSkipped, 1299, 300, snapshot, elapsed), "no summary one second before the end");
        expect(aggregate.Note(RouteSuppressed, 1300, 300, snapshot, elapsed), "summary at the end of the window");
        expect(elapsed == 300, "summary reports the window length");
        expect(snapshot[FollowerLeash] == 1 && snapshot[FreeMoveBlocked] == 1 &&
            snapshot[FollowerRequestSkipped] == 1 && snapshot[RouteSuppressed] == 1, "summary counts every event once");
        expect(!aggregate.Note(FollowerLeash, 1301, 300, snapshot, elapsed), "counters restart after a summary");
        expect(aggregate.Note(FollowerLeash, 1700, 300, snapshot, elapsed) && snapshot[FollowerLeash] == 2 &&
            snapshot[RouteSuppressed] == 0, "next summary only has the new events");
    }

    // Aggregate across threads: exactly one writer per window, no lost counts.
    {
        Aggregate aggregate;
        std::uint32_t warm[COUNTER_COUNT] = {};
        std::uint32_t elapsed = 0;
        aggregate.Note(FollowerLeash, 100, 300, warm, elapsed);
        std::atomic<int> writers{0};
        std::atomic<std::uint32_t> counted{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 8; ++t)
            threads.emplace_back([&]()
            {
                for (int i = 0; i < 1000; ++i)
                {
                    std::uint32_t snap[COUNTER_COUNT] = {};
                    std::uint32_t el = 0;
                    if (aggregate.Note(FreeMoveBlocked, 500, 300, snap, el))
                    {
                        writers++;
                        counted += snap[FollowerLeash] + snap[FreeMoveBlocked];
                    }
                }
            });
        for (auto& thread : threads)
            thread.join();
        expect(writers == 1, "one summary per window across threads");
        std::uint32_t rest[COUNTER_COUNT] = {};
        aggregate.Note(RouteSuppressed, 900, 300, rest, elapsed);
        expect(counted + rest[FollowerLeash] + rest[FreeMoveBlocked] == 8001, "no event lost across threads");
    }

    if (failed)
        std::cout << failed << " failed" << std::endl;
    else
        std::cout << "all passed" << std::endl;
    return failed ? 1 : 0;
}
