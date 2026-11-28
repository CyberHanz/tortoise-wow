#pragma once

#include <cstdint>
#include <string> // QUEST_TURNIN_PRIO_20261027

// TURNIN_RELIABLE_N1_20261025
// Pure rules that keep a valid quest hand-in at the rpg target from being
// lost to the rpg randomness (organic TESTBOTs only, no real player master).
//
// Live log (17:50 run): of 2,299 "rpg end quest" episodes only ~31% handed in
// first. The rest lost to rpg stay/work/emote/cancel: with an empty "next rpg
// action" every RpgEnabled action got a random 0.8-1.0 multiplier, so "rpg
// end quest" (1.090) lost to the 1.001 idle actions about half the time, and
// the 10% "rpg cancel" roll in RpgHelper::AfterExecute then put the quest
// giver on "ignore rpg target".
//
// For an organic bot with a hand-in that is valid now ("can turn in quest
// npc" for the rpg target):
//   - "rpg end quest" gets no random penalty (multiplier 1.0);
//   - the cancel roll after another rpg sub action is skipped;
//   - "rpg cancel" does not put that giver on the ignore list.
// Bounded: every failed hand-in at the target raises a keep counter; after
// MAX_KEEP failures in a row the old rules apply again (no endless loop at
// a giver where the hand-in keeps failing, e.g. full bags). A successful
// hand-in resets it. Every other bot keeps the old rules exactly.
namespace ai
{
namespace organic_turnin
{
    constexpr std::int32_t MAX_KEEP = 6;

    inline bool KeepActive(std::int32_t failures)
    {
        return failures < MAX_KEEP;
    }

    // RpgActionMultiplier: the multiplier for "rpg end quest" with an empty
    // "next rpg action". legacy is the old random value.
    inline float EndQuestMultiplier(bool organic, std::int32_t failures, float legacy)
    {
        return organic && KeepActive(failures) ? 1.0f : legacy;
    }

    // RpgHelper::AfterExecute: may the "go to a different target" roll turn
    // "rpg" into "rpg cancel"?
    inline bool AllowCancelRoll(bool organic, bool validTurnIn, std::int32_t failures)
    {
        return !(organic && validTurnIn && KeepActive(failures));
    }

    // RpgCancelAction: may the rpg target go on the ignore list (old rule
    // still decides when it does)?
    inline bool AllowIgnoreOnCancel(bool organic, bool validTurnIn, std::int32_t failures)
    {
        return !(organic && validTurnIn && KeepActive(failures));
    }

    // RpgEndQuestAction: the keep counter after a hand-in attempt.
    inline std::int32_t NextFailures(std::int32_t failures, bool handedIn)
    {
        if (handedIn)
            return 0;
        return failures < MAX_KEEP ? failures + 1 : MAX_KEEP;
    }
    // QUEST_TURNIN_PRIO_20261027
    // The rpg target is the bot's own quest travel target (quest giver or
    // quest taker of the active trip) and a quest step is valid there now:
    // "rpg end quest" / "rpg start quest" go before every other rpg sub action
    // (sell 1.100, ah sell 1.110, discover 1.110, repair 1.095, train 1.080,
    // ...). Without it the order was decided by the strategy relevances alone:
    // after any generic rpg sub action "next rpg action" is "rpg", every
    // RpgEnabled action then gets the same 0.1 and "rpg sell" (0.110) or
    // "rpg repair" (0.1095) beat "rpg end quest" (0.109) every time; with an
    // empty "next rpg action" the vendor actions still won 1 in 3 rolls.
    // Organic TESTBOTs only (the caller checks IsOrganicRpgBot first); the
    // strategy relevances themselves are unchanged.
    constexpr float QUEST_PRIO_OTHER_FACTOR = 0.5f;

    inline bool IsQuestRpgAction(std::string const& name)
    {
        return name == "rpg end quest" || name == "rpg start quest";
    }

    // travelEntry / rpgEntry: signed (game object < 0). questRelation: the
    // active trip goes to a quest giver or taker; tripActive: TRAVEL or WORK.
    inline bool IsOwnQuestRpgTarget(std::int32_t travelEntry, std::int32_t rpgEntry, bool questRelation, bool tripActive)
    {
        return questRelation && tripActive && travelEntry != 0 && travelEntry == rpgEntry;
    }

    // base: the multiplier without the random part (1.0 with an empty "next
    // rpg action", 0.1 for an action that is not the named next one).
    // native: the old value. namedNext: this action IS the named next rpg
    // action (left alone: an explicit chain keeps its order).
    inline float QuestPrioMultiplier(bool prioActive, bool questAction, bool namedNext, float base, float native)
    {
        if (!prioActive || namedNext)
            return native;
        return questAction ? base : native * QUEST_PRIO_OTHER_FACTOR;
    }

    // QUEST_TURNIN_DIAG_20261027
    // Why a visit at the own quest target does not end in a hand-in/accept
    // (first matching reason). useRange: RpgHelper::InRange distance.
    inline char const* NoQuestStepReason(bool targetMatch, bool takerTrip, bool canTurnIn, bool canAccept,
        bool questComplete, bool questRewarded, bool inCombat, float distance, float useRange, bool chosenIsQuest)
    {
        if (!targetMatch)
            return "target_mismatch";
        if (takerTrip && questRewarded)
            return "already_rewarded";
        if (takerTrip && !questComplete)
            return "quest_not_complete";
        if (takerTrip ? !canTurnIn : !canAccept)
            return "dialog_status_no_step";
        if (inCombat)
            return "combat";
        if (distance > useRange)
            return "out_of_range";
        if (!chosenIsQuest)
            return "other_action_chosen";
        return "none";
    }

    // Per bot, at most one diag line per interval (getMSTime, wraps).
    constexpr std::uint32_t TURNIN_DIAG_INTERVAL_MS = 60 * 1000;

    inline bool TurnInDiagDue(std::uint32_t now, std::uint32_t last, std::uint32_t interval)
    {
        return last == 0 || static_cast<std::int32_t>(now - last) >= static_cast<std::int32_t>(interval);
    }

    // QUEST_TURNIN_EXEC_DIAG_20261027: phase (b)/(c) of "rpg end quest".
    // executed: "talk to quest giver" returned true, which it does only after
    // Player::RewardQuest ran (TalkToQuestGiverAction::TurnInQuest).
    // rewardedInMemory: Player quest status m_rewarded right after the action.
    // character_queststatus.rewarded follows at the next Player::SaveToDB
    // (PlayerSave.Interval), so a DB row with rewarded=0 next to
    // "rewarded_in_memory" is a save delay, not a failed hand-in.
    inline char const* EndQuestExecResult(bool executed, bool rewardedInMemory)
    {
        if (rewardedInMemory)
            return executed ? "rewarded_in_memory" : "rewarded_in_memory_other_path";
        return executed ? "executed_not_rewarded" : "not_executed";
    }
}
}
