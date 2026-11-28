#pragma once

#include <atomic>
#include <cstdint>
#include <string>

// Travel deadlock recovery (TRAVEL_DEADLOCK_RECOVERY_20261024).
//
// Live case 2026-10-24 (botdiag.log, focus bots):
//   Malurith (2190), a wandering group member, requested its own ammo vendor
//   (791, ~195 yd) 728 times. Each time TravelTarget::ReleaseLeashedOwnTarget
//   (follower leash) put it READY -> COOLDOWN within seconds, without a single
//   step. A vendor is not a quest destination, so nothing remembered the
//   failure and the next request picked the same vendor again. The own dead
//   target also kept "travel target active" true, so "choose group travel
//   target" (only when no target is active) rarely got a turn.
//
// What this adds, on top of the existing recovery (no new system):
//   1. A leashed group member does not start its own travel search. Any own
//      target would be released by NeedsLeashedRelease right away. Forced
//      requests (pvp, guild meeting, guild order) and the class trainer stay
//      allowed; the group copy comes from "choose group travel target".
//   2. A non-quest destination that failed as a route (move retries spent,
//      stalled trip, follower leash / free move) goes into the existing
//      TRAVEL_WORK_RECOVERY_20261018 memory, so the next search skips it for
//      a while (10 min, doubling to 60 min). Quest destinations keep their own
//      QUEST_TRAVEL_RECOVERY_20261016 memory; nothing changes there.
//   3. Diagnostics: one aggregated [TravelDeadlock] line per window for all
//      bots, event lines only for focus and pinned bots.
//
// 1 and 2 are behind AiPlayerbot.TravelDeadlockRecovery (default 0).
// Diagnostics are always on: an atomic increment per event.
//
// Value-only like the other recovery headers: no Player, no database, no log.
namespace ai::travel_deadlock_recovery
{
    // Same gate as MoveToTravelTargetAction::isUseful "group_member" and the
    // followerLeash of TravelTarget::NeedsLeashedRelease.
    inline bool IsLeashedFollower(bool inGroup, bool isLeader, bool follow, bool wander, bool stay, bool guard)
    {
        return inGroup && !isLeader && (follow || wander || stay || guard);
    }

    // Named requests that are never released by the leash: ChooseTravelTarget
    // makes pvp, guild meeting and guild order forced, and the class trainer
    // trip has its own exemption in MoveTo and NeedsLeashedRelease.
    inline bool IsLeashExemptNamedRequest(std::string const& name)
    {
        return name == "trainer class" || name == "pvp" || name == "guild meeting" || name == "guild order";
    }

    // Whether a travel request (purpose, named or quest) is skipped.
    inline bool SkipFollowerRequest(bool enabled, bool leashedFollower, bool exemptRequest)
    {
        return enabled && leashedFollower && !exemptRequest;
    }

    // Whether a route failure goes into the work memory. Quest destinations
    // (hasQuestKey) are left to the quest travel memory. Temporary and null
    // destinations have no work key. Group copies, forced trips and bots of a
    // real player are filtered before this, like every other recovery note.
    inline bool NoteNonQuestRouteFailure(bool enabled, bool hasQuestKey, bool hasWorkKey, bool classTrainer)
    {
        return enabled && !hasQuestKey && hasWorkKey && !classTrainer;
    }

    // Reason of a leash release. The follower leash wins when both apply,
    // because that one releases at any distance.
    inline char const* LeashReason(bool followerLeash)
    {
        return followerLeash ? "follower_leash" : "free_move_blocked";
    }

    enum Counter : std::uint8_t
    {
        FollowerLeash = 0,       // own target released by the follower leash
        FreeMoveBlocked,         // own target released by CanFreeMoveTo
        FollowerRequestSkipped,  // request not started (1., config on)
        RouteSuppressed,         // non-quest destination remembered (2., config on)
        COUNTER_COUNT
    };

    constexpr std::uint32_t AGGREGATE_WINDOW_SEC = 300;

    // Process-wide counters, touched from every map thread. Note() returns
    // true for exactly one caller per window; that caller gets the counts and
    // writes the summary line.
    class Aggregate
    {
    public:
        bool Note(Counter counter, std::uint32_t nowSec, std::uint32_t windowSec,
            std::uint32_t (&snapshot)[COUNTER_COUNT], std::uint32_t& elapsedSec)
        {
            if (counter < COUNTER_COUNT)
                counts[counter].fetch_add(1, std::memory_order_relaxed);

            std::uint32_t start = windowStart.load(std::memory_order_relaxed);
            if (!start)
            {
                windowStart.compare_exchange_strong(start, nowSec ? nowSec : 1, std::memory_order_relaxed);
                return false;
            }

            if (static_cast<std::int32_t>(nowSec - start) < static_cast<std::int32_t>(windowSec))
                return false;

            if (!windowStart.compare_exchange_strong(start, nowSec ? nowSec : 1, std::memory_order_relaxed))
                return false;

            for (std::uint8_t i = 0; i < COUNTER_COUNT; ++i)
                snapshot[i] = counts[i].exchange(0, std::memory_order_relaxed);
            elapsedSec = nowSec - start;
            return true;
        }

    private:
        std::atomic<std::uint32_t> counts[COUNTER_COUNT] = {};
        std::atomic<std::uint32_t> windowStart{0};
    };

    // Defined in TravelMgr.cpp: counts the event and writes the summary line
    // to LOG_BOT_DIAG when a window is over.
    void NoteEvent(Counter counter);
}
