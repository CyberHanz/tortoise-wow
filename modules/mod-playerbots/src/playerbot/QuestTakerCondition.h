#pragma once

#include <cstdint>

// QUEST_TAKER_CONDITION_20261122 (tmp/ANALYSE_TRAVEL_PREPARE_20261122.md F4/F5).
//
// Pure decision rules, no core types, so tests/QuestTakerConditionTest.cpp
// builds this standalone. Callers convert Player/Quest data to these inputs.
//
// Observed loop: an auto-complete chain step Q (PrevQuestId = -A, giver ==
// taker, repeatable, e.g. a "replacement item" quest) stayed an open chain step
// while A was already COMPLETE. Its taker was selected as a nearby class
// "hand-in", its travel condition (dialog status REWARD2) could never hold for
// a repeatable auto-complete quest (the core shows REWARD_REP), the trip cooled
// down without any memory and the same search chose it again, displacing the
// real hand-in of A.
namespace ai::quest_taker_condition
{
    // F4a. Is an auto-complete chain step toward quest A (in the log, see
    // quest_chain_fix) still needed? Not when A is rewarded, and not when A is
    // already COMPLETE: its objectives are done, the step adds nothing. One
    // exception: A whose every taker is a gameobject only a script spawns
    // (quest_chain_fix rule (b)) still needs the step that spawns it.
    inline bool AutoStepTargetNeedsStep(bool targetRewarded, bool targetComplete, bool targetTakerScriptOnly)
    {
        if (targetRewarded)
            return false;
        if (!targetComplete)
            return true;
        return targetTakerScriptOnly;
    }

    // QUESTITEM_TAKER_20261122. A COMPLETE quest A whose takers only spawn
    // dead and wake through a quest item's spell (QuestTakerWorkFocus.h part
    // A) cannot be handed in without that item. While the bot carries none,
    // the auto-complete chain step that gives it is still needed (it counts
    // like rule (b) above); once the item is in the bags it is not.
    inline bool TakerActivationMissing(bool takerNeedsActivation, bool carriesActivationItem)
    {
        return takerNeedsActivation && !carriesActivationItem;
    }

    // F4b. The core gives a repeatable auto-complete quest the taker dialog
    // status REWARD_REP, every other rewardable quest REWARD2/REWARD. The
    // travel condition of such a taker trip must accept REWARD_REP ("can
    // repeat quest npc"), or a valid trip is always dropped at READY.
    inline bool TakerConditionAcceptsRepeat(bool autoComplete, bool repeatable)
    {
        return autoComplete && repeatable;
    }

    // F4c. Order of class-quest points in SetBestTarget: hand-ins first; among
    // hand-ins, a quest that is in the bot's own quest log (finished work)
    // before an auto-complete step that is not in the log; then distance.
    inline int ClassPointRank(bool handIn, bool questInOwnLog)
    {
        if (!handIn)
            return 2;
        return questInOwnLog ? 0 : 1;
    }

    inline bool ClassPointBefore(bool aHandIn, bool aInLog, float aDist, bool bHandIn, bool bInLog, float bDist)
    {
        int const a = ClassPointRank(aHandIn, aInLog);
        int const b = ClassPointRank(bHandIn, bInLog);
        if (a != b)
            return a < b;
        return aDist < bDist;
    }

    // F5a. State of a quest-taker step for the retrip memory.
    //   Open    - the hand-in is still due (a failed visit counts as a miss)
    //   Done    - the hand-in happened (the counter is cleared)
    //   Unknown - no evidence either way (nothing is recorded)
    // A quest row in the status map keeps the old rule exactly: open while
    // COMPLETE and not rewarded, otherwise done. A quest without any row was
    // never handed in: it is open only for an auto-complete quest the bot can
    // still reward now, and never counts as a success.
    enum class TakerStep : std::uint8_t
    {
        Open,
        Done,
        Unknown
    };

    inline TakerStep ClassifyTakerStep(bool questRowKnown, bool rowComplete, bool rowRewarded,
        bool autoComplete, bool canRewardNow)
    {
        if (questRowKnown)
            return (rowComplete && !rowRewarded) ? TakerStep::Open : TakerStep::Done;
        if (autoComplete && canRewardNow)
            return TakerStep::Open;
        return TakerStep::Unknown;
    }

    // F5b. A selected quest-taker trip whose destination is still active but
    // whose real turn-in condition failed is a failed taker selection. It is
    // recorded in the existing quest_travel_recovery memory (hysteresis and
    // time-bounded suppression, cleared on arrival). Group copies, forced
    // trips and trips of a real player's bot are left out by the caller
    // (TravelTarget::NoteQuestTravelFailure).
    inline bool IsTakerConditionFailure(bool takerTrip, bool destinationInactive, bool conditionsInactive)
    {
        return takerTrip && !destinationInactive && conditionsInactive;
    }
}
