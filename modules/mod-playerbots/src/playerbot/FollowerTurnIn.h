#pragma once

#include <cstdint>

// FOLLOWER_TURNIN_V4_20261029
// Why an organic TESTBOT follower that stands near the right quest taker with
// a COMPLETE quest does not hand it in:
//   "choose rpg target" (ChooseRpgTargetAction::isUseful) and "move to rpg
//   target" (MoveToRpgTargetAction::isUseful) both return false while
//   "travel target traveling" is true. For a follower (follow/wander) that
//   value is the LEADER's travel status (LeaderTravelTargetValue), so while
//   the leader walks on to its next trip the follower never picks an rpg
//   target at all. When it does pick one, the free move center is the
//   leader's formation spot shifted to the leader's "last long move" (the
//   leader's destination), so a taker next to the follower is dropped as
//   "outside free movement range", and the choice itself is a weighted
//   random pick among every nearby npc (vendors 1.10 > end quest 1.09).
//
// What this adds, for organic TESTBOT followers only (in a group, not the
// leader, no real player master; RNDBOTs, real-master bots, leaders and real
// players keep every old rule):
//   - a quest taker this follower can hand a quest in to NOW ("can turn in
//     quest npc") within FOLLOWER_TURNIN_RANGE of the follower, while the
//     leader is within FOLLOWER_TURNIN_LEADER_RANGE, is picked directly as the
//     rpg target, also while the leader travels;
//   - "move to rpg target" may walk to exactly that target while the leader
//     travels and does not drop it for the shifted free move center;
//   - "rpg end quest" goes first at that target (QUEST_TURNIN_PRIO rule).
// Bounded: no travel target is set (no own trip, TravelDeadlockRecovery stays
// as it is), at most one direct pick per FOLLOWER_TURNIN_PICK_COOLDOWN_MS, and
// it stops after organic_turnin::MAX_KEEP failed hand-ins in a row (the
// existing "turnin keep" counter, reset by a successful hand-in).
namespace ai
{
namespace follower_turnin
{
    constexpr float FOLLOWER_TURNIN_RANGE = 30.0f;        // follower -> taker, yards
    constexpr float FOLLOWER_TURNIN_LEADER_RANGE = 50.0f; // follower -> leader (wandermax)
    constexpr std::uint32_t FOLLOWER_TURNIN_PICK_COOLDOWN_MS = 20u * 1000u;

    inline bool Applies(bool organic, bool hasRealPlayerMaster, bool inGroup, bool isGroupLeader)
    {
        return organic && !hasRealPlayerMaster && inGroup && !isGroupLeader;
    }

    // validTurnIn: "can turn in quest npc" for the taker entry, not hostile.
    inline bool CandidateValid(bool validTurnIn, float followerToTaker, float followerToLeader)
    {
        return validTurnIn && followerToTaker <= FOLLOWER_TURNIN_RANGE && followerToLeader <= FOLLOWER_TURNIN_LEADER_RANGE;
    }

    // last: getMSTime of the last direct pick (0 = never). Wraps like getMSTime.
    inline bool PickDue(std::uint32_t now, std::uint32_t last)
    {
        return last == 0 || static_cast<std::int32_t>(now - last) >= static_cast<std::int32_t>(FOLLOWER_TURNIN_PICK_COOLDOWN_MS);
    }

    // ChooseRpgTargetAction: pick the taker directly (also while the leader travels).
    inline bool DirectPick(bool applies, bool candidateFound, bool keepActive, bool pickDue)
    {
        return applies && candidateFound && keepActive && pickDue;
    }

    // MoveToRpgTargetAction / RpgActionMultiplier: the current rpg target is
    // this follower's valid in-range taker (keep counter not exhausted). The
    // "travel target traveling" gate and the free move drop are skipped only
    // for such a target; every other target keeps the old rules.
    inline bool ActiveTarget(bool applies, bool keepActive, bool candidateValid)
    {
        return applies && keepActive && candidateValid;
    }
}
}
