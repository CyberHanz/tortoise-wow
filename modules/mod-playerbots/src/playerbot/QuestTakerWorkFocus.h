#pragma once

#include <cstddef>
#include <cstdint>

// QUESTTAKER_WORK_FOCUS_20261122 (tmp/IMPL_QUESTTAKER_WORK_FINAL_20261122.md)
// Pure rules for a bot in WORK at its own quest taker (travel target: not a
// group copy, not forced, no real player master). Standalone:
// tests/QuestTakerWorkFocusTest.cpp.
//
// T  direct turn-in: in interaction range of the destination npc with a quest
//    it can turn in there, the travel strategy runs the existing "talk to
//    quest giver" (core checks included) without the rpg target choice.
//    A failing hand-in ends the WORK through the normal recovery.
// B  range guard: a taker WORK the bot has left (arrival limit + margin)
//    goes back to READY, so the existing travel move approaches again.
// C  check mail: success only when a mail was actually processed.
// A  taker activation (QUESTITEM_TAKER_20261122): an item use that makes the
//    taker able to talk comes before the turn-in (see below).
namespace ai
{
namespace questtaker_work
{
    // ---- T: direct turn-in --------------------------------------------
    // Trigger interval (seconds, Trigger::needCheck): a hibernated bot
    // (one update per ~14 s) checks every update, a normal one every 2 s.
    constexpr int TURNIN_CHECK_INTERVAL_S = 2;
    // Failed hand-ins (core refused: e.g. no bag space for the reward) in one
    // WORK before the trip is handed to the travel recovery (COOLDOWN).
    constexpr std::uint8_t MAX_TURNIN_FAILURES = 3;

    struct TurnInInput
    {
        bool ownTakerWork = false;   // WORK, QuestTaker purpose, own trip
        bool alive = true;
        bool inCombat = false;
        bool onTransportOrTaxi = false;
        bool failuresSpent = false;  // MAX_TURNIN_FAILURES reached in this WORK
        bool canTurnIn = false;      // "can turn in quest npc" for the destination entry
        bool npcFound = false;       // that npc (alive) next to the bot
        bool inRange = false;        // 2D distance <= INTERACTION_DISTANCE (QuestAction::ProcessQuests)
        bool lineOfSight = true;     // npc_los_fix (QuestAction::ProcessQuests)
    };

    // Order of the checks in TravelTarget::OwnTakerTurnInObject: the cheap
    // status gate first, the npc lookup only after the turn-in value.
    inline bool TurnInDue(TurnInInput const& in)
    {
        if (!in.ownTakerWork || in.failuresSpent)
            return false;
        if (!in.alive || in.inCombat || in.onTransportOrTaxi)
            return false;
        if (!in.canTurnIn)
            return false;
        return in.npcFound && in.inRange && in.lineOfSight;
    }

    enum class TurnInStep { Done, Retry, Recover };

    // After one attempt. failuresAfter: the WORK's failure count including
    // this attempt when it failed.
    inline TurnInStep AfterTurnInAttempt(bool handedIn, std::uint8_t failuresAfter)
    {
        if (handedIn)
            return TurnInStep::Done;
        return failuresAfter >= MAX_TURNIN_FAILURES ? TurnInStep::Recover : TurnInStep::Retry;
    }

    // ---- B: range guard -----------------------------------------------
    constexpr float WORK_RANGE_MARGIN = 15.0f;          // yards beyond the arrival limit
    constexpr std::int32_t WORK_RANGE_GRACE_MS = 10000; // the turn-in gets this long first

    // Arrival is WithinUseRange(radius) (default radius = INTERACTION_DISTANCE),
    // so the guard limit lies well outside it: no flapping on the border.
    inline float WorkRangeLimit(float radius, float interactionDistance)
    {
        float const base = radius > interactionDistance ? radius : interactionDistance;
        return base + WORK_RANGE_MARGIN;
    }

    struct WorkRangeInput
    {
        bool ownTakerWork = false;   // WORK, QuestTaker purpose, own trip
        bool alive = true;
        bool inCombat = false;
        bool onTransportOrTaxi = false;
        bool moving = false;         // a running move is not interrupted
        bool sameMap = true;
        bool withTakerNpc = false;   // the taker npc stands next to the bot (a walking npc)
        bool retryMaxed = false;     // IsMaxRetry(false)
        bool travelAllowed = true;   // AllowActivity(TRAVEL_ACTIVITY): a minimal-tick bot would not walk anyway
        std::int32_t workElapsedMs = 0;
        float distance = 0.0f;       // to the destination point
        float limit = 0.0f;          // WorkRangeLimit
    };

    inline bool WorkOutOfRange(WorkRangeInput const& in)
    {
        if (!in.ownTakerWork || in.retryMaxed)
            return false;
        if (!in.alive || in.inCombat || in.onTransportOrTaxi || in.moving || !in.sameMap)
            return false;
        if (in.workElapsedMs < WORK_RANGE_GRACE_MS)
            return false;
        if (in.withTakerNpc || !in.travelAllowed)
            return false;
        return in.limit > 0.0f && in.distance > in.limit;
    }

    // ---- C: check mail --------------------------------------------------
    inline bool CheckMailSucceeded(std::size_t processedMails) { return processedMails > 0; }

    // ---- A: taker activation (QUESTITEM_TAKER_20261122) ------------------
    // tmp/IMPL_QUESTITEM_TAKER_20261122.md. A quest taker the core will not
    // talk to (Player::CanInteractWithNPC: dead, ...) while a quest item's
    // on-use spell names that entry in spell_script_target, in the state the
    // npc is in (type DEAD: its corpse; type CREATURE: alive). Example of the
    // pattern: a taker spawned dead (SPAWN_FLAG_DEAD) that an item spell
    // restores to life. The bot uses that item on it first (the existing
    // UseAction cast, core spell checks), the normal turn-in follows once the
    // npc talks again. No quest, item, spell or creature id in these rules.
    constexpr std::uint8_t MAX_ACTIVATION_ATTEMPTS = 3;

    struct ActivationInput
    {
        bool ownTakerWork = false;   // WORK, QuestTaker purpose, own trip
        bool alive = true;
        bool inCombat = false;
        bool onTransportOrTaxi = false;
        bool canTurnIn = false;      // "can turn in quest npc": there is something to hand in
        bool linked = false;         // an item spell names the taker entry (static data)
        bool takerBlocked = false;   // the taker found next to the bot, the core refuses talk
        bool stateMatches = false;   // its state is the one the link's spell accepts
        bool haveItem = false;       // such an item in the bags
        bool casting = false;        // a cast is running (the item's own cast time)
        bool attemptsSpent = false;  // MAX_ACTIVATION_ATTEMPTS reached in this WORK
        bool inRange = false;        // within the item's script use range
        bool lineOfSight = true;
    };

    enum class ActivationStep { None, Activate, Wait, Recover };

    // None: nothing for this rule (the normal turn-in, travel or B decide).
    inline ActivationStep NextActivation(ActivationInput const& in)
    {
        if (!in.ownTakerWork || !in.alive || in.inCombat || in.onTransportOrTaxi)
            return ActivationStep::None;
        if (!in.canTurnIn || !in.linked || !in.takerBlocked || !in.stateMatches)
            return ActivationStep::None;
        // The bot cannot wake the taker: normal travel recovery (the taker is
        // suppressed for a while; a chain step that gives the item can run).
        if (!in.haveItem || in.attemptsSpent)
            return ActivationStep::Recover;
        if (in.casting)
            return ActivationStep::Wait;
        if (!in.inRange || !in.lineOfSight)
            return ActivationStep::None;
        return ActivationStep::Activate;
    }

    // After one use. attemptsAfter: this WORK's count including this use.
    // A use that worked is seen on the next check: the taker talks, the
    // turn-in runs (and NoteTakerTurnInAttempt ends the step).
    inline bool ActivationExhausted(std::uint8_t attemptsAfter)
    {
        return attemptsAfter >= MAX_ACTIVATION_ATTEMPTS;
    }
}
}
