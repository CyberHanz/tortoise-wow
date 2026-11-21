#pragma once

namespace ai
{
    // LOOT_SELECT_PRIORITY_20261108: "loot available" -> "loot" (choosing the
    // loot target; LootAction itself does not move). It sits above the whole
    // travel band (requests 6.36-6.96, refresh 6.7, choose 6.98, timed-out
    // check 6.97, reset 6.99) and below "move to loot" (7.0) and "open loot"
    // (8.0), so a reachable corpse in "available loot" is chosen before a new
    // travel target. Was 6.5: below every travel request from 6.51 up, which
    // let a travel search win the tick right after a kill.
    constexpr float LootSelectRelevance = 6.995f;
    static_assert(LootSelectRelevance > 6.99f, "loot target choice must stay above every travel action (reset 6.99)");
    static_assert(LootSelectRelevance < 7.0f, "loot target choice must stay below move to loot (7.0)");

    // Quest and one-shot travel share the class-trainer band: above grind and
    // RPG (5) so a READY target can start walking, and below food (6) and
    // loot (LootSelectRelevance and up) so those still interrupt the trip.
    // Flight-master discovery stays at 5.65, above this band.
    constexpr float TravelMoveRelevance = 5.5f;
    // During WORK only. Above grind (5.0), below the travel move (5.5),
    // food and loot. Combat runs in its own engine and is not displaced.
    constexpr float QuestItemUseRelevance = 5.2f;
    constexpr float TravelMountCheckRelevance = 5.6f;

    // DispatchMovement treats a path whose end is already on the bot as
    // arrival and does not move. That is only success when the requested
    // destination is inside the same arrival threshold.
    inline bool CollapsedTravelPathIsNotProgress(float pathEndDistance, float goalDistance, float recalcDistance)
    {
        return pathEndDistance < recalcDistance && goalDistance >= recalcDistance;
    }

    // READY means the destination is chosen and movement has not started.
    // "traveling" is false for that whole wait; it is not a stuck signal.
    inline char const* TravelingStatusText(bool ready, bool traveling)
    {
        if (traveling)
            return "true";
        if (ready)
            return "false (expected while READY)";
        return "FALSE!";
    }

    // TRAVEL_COOLDOWN_STUCK_FIX_20261121: move retries spent are a finished
    // route failure. NoteQuestTravelFailure (or work-route memory) already
    // remembers the point. Ending as COOLDOWN would keep IsActive() true while
    // traveling stays false, so choose_travel_target cannot start and the bot
    // sits on an active destination with an empty lastPath (live: Ravanne
    // quest 319, retries 12/10, no_path from a fixed Dun Morogh position).
    constexpr bool RouteFailureShouldExpire(bool moveRetriesExhausted)
    {
        return moveRetriesExhausted;
    }

    // Same failure already parked in COOLDOWN (older builds, leash release, or
    // any path that cooled down after spent retries while the destination is
    // still active). Expire so a new search is allowed; do not wait out the
    // destination cooldown timer.
    constexpr bool SpentRetryActiveCooldownNeedsExpire(bool isCooldown, bool destinationActive,
        bool moveRetriesExhausted)
    {
        return isCooldown && destinationActive && moveRetriesExhausted;
    }
}
