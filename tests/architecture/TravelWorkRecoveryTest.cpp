#include "../../modules/mod-playerbots/src/playerbot/TravelWorkRecovery.h"

#include <cstdlib>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

using namespace ai::travel_work_recovery;

int main()
{
    // F1: quest givers must share the map only inside a real instance.
    CHECK(QuestGiverMustShareMap(true));     // dungeon / raid / battleground
    CHECK(!QuestGiverMustShareMap(false));   // continent, or transit map such as the Deeprun Tram (369)

    // F2: no cooldown restart for a target that cools down already or is empty.
    CHECK(MayCoolDownGroupTarget(false, true));
    CHECK(!MayCoolDownGroupTarget(true, true));   // already cooling down: was restarted to 300 s forever
    CHECK(!MayCoolDownGroupTarget(false, false)); // empty target (no destination)
    CHECK(!MayCoolDownGroupTarget(true, false));

    // F3: expired WORK/COOLDOWN.
    CHECK(IsExpiredTimedStatus(true, 0));
    CHECK(IsExpiredTimedStatus(true, -259000));
    CHECK(!IsExpiredTimedStatus(true, 1));
    CHECK(!IsExpiredTimedStatus(false, -7000));   // PREPARE/NONE/EXPIRED: negative is normal there

    // Inactive READY still blocks a new search until CheckStatus runs.
    CHECK(ReadyTargetNeedsRelease(true, false, true, false, true));   // destination already inactive
    CHECK(ReadyTargetNeedsRelease(true, false, true, true, false));   // conditions already false
    CHECK(ReadyTargetNeedsRelease(true, false, true, false, false));
    CHECK(!ReadyTargetNeedsRelease(true, false, true, true, true));   // valid READY
    CHECK(!ReadyTargetNeedsRelease(true, true, true, false, false));  // forced
    CHECK(!ReadyTargetNeedsRelease(true, false, false, false, false)); // no destination
    CHECK(!ReadyTargetNeedsRelease(false, false, true, false, false)); // TRAVEL/WORK/COOLDOWN

    // READY outside the leash. TRAVEL only once retries are spent and the block remains.
    // isReady, isTravel, forced, groupCopy, classTrainer, retriesExhausted, freeMoveAllowed, followerLeash
    CHECK(LeashedOwnTargetNeedsRelease(true, false, false, false, false, false, false, false));  // free-move false
    CHECK(LeashedOwnTargetNeedsRelease(true, false, false, false, false, false, true, true));    // follower leash
    CHECK(LeashedOwnTargetNeedsRelease(true, false, false, false, false, true, false, false));   // retries and still blocked
    CHECK(LeashedOwnTargetNeedsRelease(false, true, false, false, false, true, false, false));   // TRAVEL, retries, still blocked
    CHECK(!LeashedOwnTargetNeedsRelease(true, false, false, false, false, true, true, false));   // in range: MoveTo can still reset
    CHECK(!LeashedOwnTargetNeedsRelease(true, false, false, false, false, false, true, false));  // valid READY
    CHECK(!LeashedOwnTargetNeedsRelease(false, true, false, false, false, true, true, false));   // TRAVEL can still be walked
    CHECK(!LeashedOwnTargetNeedsRelease(false, true, false, false, false, false, false, true));  // TRAVEL still retrying
    CHECK(!LeashedOwnTargetNeedsRelease(false, false, false, false, false, true, false, true));  // WORK/COOLDOWN
    CHECK(!LeashedOwnTargetNeedsRelease(true, false, true, false, false, true, false, true));    // forced
    CHECK(!LeashedOwnTargetNeedsRelease(true, false, false, true, false, true, false, true));    // group copy
    CHECK(!LeashedOwnTargetNeedsRelease(true, false, false, false, true, true, false, true));    // class trainer

    // F4: progress.
    Progress start{ 2, 100, 50 };
    CHECK(!MadeProgress(start, Progress{ 2, 100, 50 }));
    CHECK(MadeProgress(start, Progress{ 2, 140, 50 }));     // xp
    CHECK(MadeProgress(start, Progress{ 3, 0, 50 }));       // level up resets xp
    CHECK(MadeProgress(start, Progress{ 2, 100, 51 }));     // money (loot, vendor)
    CHECK(!MadeProgress(start, Progress{ 2, 100, 40 }));    // spending money is no progress

    // F4: what counts as a failed WORK.
    CHECK(IsFailedWork(WorkEnd::Timeout, false, false));
    CHECK(!IsFailedWork(WorkEnd::Timeout, true, true));
    CHECK(IsFailedWork(WorkEnd::Inactive, false, true));    // grind spot without free mobs
    CHECK(!IsFailedWork(WorkEnd::Inactive, false, false));  // quest giver: quest accepted
    CHECK(!IsFailedWork(WorkEnd::Inactive, true, true));
    CHECK(IsFailedWork(WorkEnd::Crowded, true, false));

    // F4: memory with doubling, cap, success and wrap-around.
    {
        Settings settings;
        Memory memory;
        std::uint64_t const key = 0x1234;
        std::uint32_t now = 1000;

        CHECK(!memory.IsSuppressed(key, now));
        CHECK(memory.NoteFailure(0, now, settings) == 0);   // key 0 (temporary/empty destination) is never recorded
        CHECK(memory.Size() == 0);

        CHECK(memory.NoteFailure(key, now, settings) == settings.baseSuppressMs);
        CHECK(memory.IsSuppressed(key, now));
        CHECK(memory.IsSuppressed(key, now + settings.baseSuppressMs - 1));
        CHECK(!memory.IsSuppressed(key, now + settings.baseSuppressMs));
        CHECK(!memory.IsSuppressed(0x9999, now));

        now += settings.baseSuppressMs;
        CHECK(memory.NoteFailure(key, now, settings) == settings.baseSuppressMs * 2);
        CHECK(memory.NoteFailure(key, now, settings) == settings.baseSuppressMs * 4);
        CHECK(memory.NoteFailure(key, now, settings) == settings.maxSuppressMs);   // 80 min capped at 60
        CHECK(memory.NoteFailure(key, now, settings) == settings.maxSuppressMs);
        CHECK(memory.Failures(key) == 5);
        CHECK(memory.RemainingMs(key, now) == settings.maxSuppressMs);

        memory.NoteSuccess(key);
        CHECK(!memory.IsSuppressed(key, now));
        CHECK(memory.Failures(key) == 0);

        // getMSTime wrap-around.
        std::uint32_t const nearWrap = 0xFFFFFFFFu - 1000;
        CHECK(memory.NoteFailure(key, nearWrap, settings) == settings.baseSuppressMs);
        CHECK(memory.IsSuppressed(key, nearWrap + 5000));      // wrapped past 0
        CHECK(!memory.IsSuppressed(key, nearWrap + settings.baseSuppressMs));
    }

    // F4: bounded per bot.
    {
        Settings settings;
        Memory memory;
        for (std::uint64_t key = 1; key <= 100; ++key)
            memory.NoteFailure(key, 1000 + std::uint32_t(key), settings);
        CHECK(memory.Size() <= settings.maxRecords);
        CHECK(memory.IsSuppressed(100, 2000));                 // the newest survives
    }

    // F4: the refresh count belongs to its destination.
    CHECK(RefreshCountAfterCopy(true, 5, 0) == 5);    // same destination again: the old loop reset this to 0
    CHECK(RefreshCountAfterCopy(false, 5, 0) == 0);   // a different destination starts fresh

    // F5: kill destination exhausted only while working there, inside, after the grace.
    CHECK(!KillDestinationExhausted(true, true, 0, FREE_TARGET_GRACE_MS - 1));
    CHECK(KillDestinationExhausted(true, true, 0, FREE_TARGET_GRACE_MS));
    CHECK(!KillDestinationExhausted(true, true, 1, 10 * 60 * 1000));   // a free mob is there
    CHECK(!KillDestinationExhausted(false, true, 0, 10 * 60 * 1000));  // not working on it (search, other bots)
    CHECK(!KillDestinationExhausted(true, false, 0, 10 * 60 * 1000));  // still on the way in

    // F6: crowding.
    CHECK(SkipCrowdedRpgTarget(5, false, 5));         // native random limit for ordinary candidates
    CHECK(!SkipCrowdedRpgTarget(4, false, 5));
    CHECK(!SkipCrowdedRpgTarget(10, true, 5));        // own travel target: not before the fixed limit
    CHECK(!SkipCrowdedRpgTarget(TRAVEL_TARGET_CROWD_LIMIT - 1, true, 5));
    CHECK(SkipCrowdedRpgTarget(TRAVEL_TARGET_CROWD_LIMIT, true, 15));

    std::cout << "TravelWorkRecoveryTest passed\n";
    return 0;
}
