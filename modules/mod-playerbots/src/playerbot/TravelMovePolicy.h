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
    // QUEST_ITEM_USE_20261122: starting a quest from a carried item. Instant
    // (no cast, no move). Above every quest / trainer / city request (<= 6.89)
    // so the new quest is in the log before the next travel search; below the
    // vendor / repair / guild requests (6.93+), choose (6.98) and loot.
    constexpr float QuestStartItemRelevance = 6.92f;
    static_assert(QuestStartItemRelevance > 6.89f && QuestStartItemRelevance < 6.93f, "start items sit between the quest requests and the vendor band");
    constexpr float TravelMountCheckRelevance = 5.6f;
    // QUESTTAKER_WORK_FOCUS_20261122: the hand-in at the own quest taker in
    // WORK ("turn in at travel taker"). Above routine and rpg actions (check
    // values 1.0, rpg 1.0-5.0), the travel move, food and the timed-out check
    // (6.97); below choose (6.98), reset (6.99), loot and the packet / player
    // interaction actions (100, incl. a check mail that processed mail).
    // Combat and death run in their own engines and are not displaced.
    constexpr float QuestTakerTurnInRelevance = 6.975f;
    static_assert(QuestTakerTurnInRelevance > 6.97f && QuestTakerTurnInRelevance < 6.98f, "turn-in sits between the timed-out check and choose travel target");
    static_assert(QuestTakerTurnInRelevance < LootSelectRelevance, "loot target choice stays above the turn-in");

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

    // TRAVEL_COOLDOWN_STUCK_FIX_20261121: spent move retries are a finished
    // route failure. Expire only when recovery memory actually recorded the
    // point (own trips). Forced / group-copy / real-master / unrecorded
    // non-quest trips keep COOLDOWN as the re-search throttle. Live symptom:
    // Ravanne quest 319, retries 12/10, no_path from a fixed Dun Morogh
    // position — expire clears the COOLDOWN gate; navmesh/no_path is separate.
    constexpr bool RouteFailureShouldExpire(bool moveRetriesExhausted, bool failureRemembered)
    {
        return moveRetriesExhausted && failureRemembered;
    }
}
