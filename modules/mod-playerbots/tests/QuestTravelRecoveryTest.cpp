#include "playerbot/QuestTravelRecovery.h"

#include <cstdint>
#include <iostream>

// Standalone test for QuestTravelRecovery.h (QUEST_TRAVEL_RECOVERY_20261016).
// Build: g++ -std=c++17 -I src tests/QuestTravelRecoveryTest.cpp -o /tmp/qtr && /tmp/qtr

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
    using namespace ai::quest_travel_recovery;

    Settings const settings;
    Key const gakin{ 1685, 6122, Kind::Taker };
    Key const thomas{ 35, 261, Kind::Taker };

    // --- Problem 1: blocker policy ---
    expect(FailedSearchBlocksQuestTravel(false), "a failed ordinary quest search still sets the quest block");
    expect(!FailedSearchBlocksQuestTravel(true), "a failed hand-in-only search does not set the quest block");
    expect(MayUseTurnInOnlySearch(false, true), "hand-in-only search allowed without back-off when a taker is on offer");
    expect(!MayUseTurnInOnlySearch(true, true), "no hand-in-only search while backing off");
    expect(!MayUseTurnInOnlySearch(false, false), "no hand-in-only search when every taker is suppressed or none exists");

    // --- Turn-in back-off: grows, caps, resets, never permanent ---
    {
        TurnInBackoff backoff;
        std::uint32_t now = 1000;
        expect(!backoff.IsActive(now), "back-off starts inactive");
        expect(backoff.OnFailedSearch(now, settings) == 5 * MIN, "first back-off is 5 minutes");
        expect(backoff.IsActive(now + 4 * MIN), "back-off active inside its window");
        expect(!backoff.IsActive(now + 5 * MIN), "back-off over after its window");
        expect(backoff.OnFailedSearch(now, settings) == 10 * MIN, "second back-off doubles");
        for (int i = 0; i < 10; ++i)
            backoff.OnFailedSearch(now, settings);
        expect(backoff.OnFailedSearch(now, settings) == 60 * MIN, "back-off caps at 60 minutes: hand-ins are retried");
        backoff.OnTargetSelected();
        expect(!backoff.IsActive(now) && backoff.Failures() == 0, "a selected hand-in target clears the back-off");
        expect(backoff.OnFailedSearch(now, settings) == 5 * MIN, "after a success the back-off starts small again");
    }

    // --- Problem 2: route failure memory ---
    {
        Memory memory;
        std::uint32_t now = 5000;
        expect(memory.Note(gakin, Failure::Unreachable, now, settings) == 0, "one route failure does not suppress");
        expect(!memory.IsSuppressed(gakin, now), "not suppressed after one failure");
        expect(memory.Note(gakin, Failure::Stalled, now + MIN, settings) == 10 * MIN, "second real failure suppresses for 10 minutes");
        expect(memory.IsSuppressed(gakin, now + 2 * MIN), "suppressed inside the cooldown");
        expect(!memory.IsSuppressed(thomas, now + 2 * MIN), "another quest taker stays available");
        expect(memory.AnySuppressed(1685, Kind::Taker, now + 2 * MIN), "quest-level lookup sees the suppressed taker");
        expect(!memory.AnySuppressed(1685, Kind::Giver, now + 2 * MIN), "quest-level lookup separates kinds");
        expect(!memory.AnySuppressed(35, Kind::Taker, now + 2 * MIN), "quest-level lookup separates quests");
        expect(!memory.IsSuppressed(gakin, now + MIN + 10 * MIN), "suppression ends: the bot tries again");

        // Failing again after the retry doubles the cooldown.
        memory.Note(gakin, Failure::Unreachable, now + 20 * MIN, settings);
        expect(memory.Note(gakin, Failure::Unreachable, now + 21 * MIN, settings) == 20 * MIN, "repeat suppression doubles");
        expect(memory.Suppressions(gakin) == 2, "suppression count kept");

        // Reaching the point clears everything.
        memory.Arrived(gakin);
        expect(!memory.IsSuppressed(gakin, now + 22 * MIN) && memory.Suppressions(gakin) == 0, "arrival clears the record");
        expect(memory.Note(gakin, Failure::Unreachable, now + 23 * MIN, settings) == 0, "after arrival one failure is again not enough");
    }

    // --- Cooldown cap ---
    {
        Memory memory;
        std::uint32_t now = 0;
        std::uint32_t last = 0;
        for (int i = 0; i < 20; ++i)
        {
            memory.Note(thomas, Failure::Stalled, now, settings);
            last = memory.Note(thomas, Failure::Stalled, now, settings);
            now += last + 1;
        }
        expect(last == 2 * 60 * MIN, "suppression caps at 2 hours: never permanent");
    }

    // --- Forgetting and the size cap never drop an active suppression ---
    {
        Memory memory;
        std::uint32_t now = 100;
        memory.Note(gakin, Failure::Stalled, now, settings);
        memory.Note(gakin, Failure::Stalled, now, settings);          // active suppression
        memory.Note(thomas, Failure::Stalled, now, settings);         // single failure, idle later
        for (std::uint32_t i = 0; i < 100; ++i)
            memory.Note(Key{ 50000 + i, 1, Kind::Objective }, Failure::Unreachable, now + i, settings);
        expect(memory.Size() <= settings.maxRecords, "record count is capped per bot");
        expect(memory.IsSuppressed(gakin, now + 200), "the cap never drops an active suppression");

        std::uint32_t const later = now + 3 * 60 * MIN;
        memory.Note(Key{ 1, 1, Kind::Giver }, Failure::Unreachable, later, settings); // triggers pruning
        expect(memory.Size() == 1, "idle records are forgotten after 2 hours");
    }

    // --- Timer wrap-around (getMSTime wraps after ~49 days) ---
    {
        Memory memory;
        std::uint32_t const now = 0xFFFFFFFFu - MIN;
        memory.Note(gakin, Failure::Stalled, now, settings);
        memory.Note(gakin, Failure::Stalled, now, settings);
        expect(memory.IsSuppressed(gakin, now + 5 * MIN), "suppression survives the timer wrap");
        expect(!memory.IsSuppressed(gakin, now + 11 * MIN), "suppression ends after the timer wrap");

        TurnInBackoff backoff;
        backoff.OnFailedSearch(now, settings);
        expect(backoff.IsActive(now + 4 * MIN) && !backoff.IsActive(now + 6 * MIN), "back-off survives the timer wrap");
    }

    // --- Real route failure versus ordinary interruption ---
    expect(IsStalledTrip(1000.0f, 990.0f), "barely closer after the budget: stalled");
    expect(IsStalledTrip(1000.0f, 1200.0f), "further away after the budget: stalled");
    expect(!IsStalledTrip(1000.0f, 600.0f), "40% closer: progress, not stalled");
    expect(!IsStalledTrip(1000.0f, 724.0f), "just over a quarter plus 25 yards closer: not stalled");
    expect(!IsStalledTrip(0.0f, 500.0f), "unknown start distance never counts");
    expect(!IsStalledTrip(30.0f, 10.0f), "short trip that got close: not stalled");
    // --- QUEST_TAKER_DEADZONE_20261020: 7-25 yards short of a giver/taker ---
    expect(IsDeadzoneTrip(Kind::Taker, 12.0f, 12.0f), "taker: standing 12 yards short, no progress: deadzone");
    expect(IsDeadzoneTrip(Kind::Giver, 20.0f, 16.5f), "giver: under 5 yards of progress: deadzone");
    expect(IsDeadzoneTrip(Kind::Taker, 7.0f, 7.0f) && IsDeadzoneTrip(Kind::Taker, 25.0f, 25.0f), "band edges 7 and 25 yards count");
    expect(IsDeadzoneTrip(Kind::Taker, 10.0f, 14.0f), "drifted further away inside the band: deadzone");
    expect(!IsDeadzoneTrip(Kind::Taker, 25.0f, 20.0f), "exactly 5 yards of progress: not a deadzone");
    expect(!IsDeadzoneTrip(Kind::Taker, 300.0f, 20.0f), "long trip that got close: progress, not a deadzone");
    expect(!IsDeadzoneTrip(Kind::Taker, 8.0f, 6.9f), "closer than 7 yards: not a deadzone");
    expect(!IsDeadzoneTrip(Kind::Taker, 26.0f, 25.5f), "beyond 25 yards: left to the stalled rule");
    expect(!IsDeadzoneTrip(Kind::Objective, 12.0f, 12.0f), "objectives keep the stalled rule only");
    expect(!IsDeadzoneTrip(Kind::Taker, 0.0f, 12.0f), "unknown start distance never counts");
    for (float d = 7.0f; d <= 25.0f; d += 0.5f)
        if (IsStalledTrip(d, d) && IsDeadzoneTrip(Kind::Taker, d, d))
            expect(false, "stalled and deadzone never both apply");
    {
        Memory memory;
        std::uint32_t const now = 7000;
        Key const ledge{ 40000, 60000, Kind::Taker }; // synthetic ids
        expect(memory.Note(ledge, Failure::Deadzone, now, settings) == 0, "one deadzone trip does not suppress");
        expect(memory.Note(ledge, Failure::Deadzone, now + MIN, settings) == 10 * MIN, "second deadzone trip suppresses for 10 minutes");
        expect(memory.IsSuppressed(ledge, now + 5 * MIN) && !memory.IsSuppressed(gakin, now + 5 * MIN), "only that taker is skipped");
    }

    expect(IsInterruption(true, true, false, false), "combat is an interruption");
    expect(IsInterruption(false, false, false, false), "death is an interruption");
    expect(IsInterruption(false, true, true, false), "taxi or transport is an interruption");
    expect(IsInterruption(false, true, false, true), "a pending loot attempt is an interruption");
    expect(!IsInterruption(false, true, false, false), "idle, alive, on foot: not an interruption");

    // --- Disabled threshold never suppresses ---
    {
        Settings off;
        off.failuresBeforeSuppress = 0;
        Memory memory;
        for (int i = 0; i < 10; ++i)
            expect(memory.Note(gakin, Failure::Unreachable, 1, off) == 0, "threshold 0 never suppresses");
    }

    std::cout << (failed ? std::to_string(failed) + " failed" : std::string("all passed")) << std::endl;
    return failed ? 1 : 0;
}
