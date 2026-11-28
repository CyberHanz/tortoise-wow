#pragma once

#include <cstdint>

namespace ai
{
    // QuestTaker destinations are stored by quest id. GetQuestRewardStatus is
    // true only for a non-repeatable quest this bot has already been rewarded
    // for, which is the same test QuestStageActiveValue and TurnInQuest use.
    // A party member who can still hand that quest in must not put it back on
    // this bot's list. Quests this bot has not been rewarded for stay eligible,
    // and the existing group turn-in check still decides those.
    inline bool TravelerMaySelectQuestTaker(bool travelerAlreadyRewarded)
    {
        return !travelerAlreadyRewarded;
    }

    enum class MemberQuestFetchResult
    {
        Skip,
        Taker,
        Objectives
    };

    // FOLLOWER_TURNIN_V2_20261029: a traveler (normally the group leader) that
    // was already rewarded for a quest may still offer that quest's taker for a
    // party member who can hand THIS quest id in right now, but only bounded:
    // at most MEMBER_TAKER_OFFER_MAX offers per quest id, MEMBER_TAKER_OFFER_COOLDOWN_S
    // apart, and the budget refills after MEMBER_TAKER_OFFER_RESET_S. Stamps are
    // time(nullptr) seconds (0 = never offered), as AmmoRestock already stores.
    constexpr std::uint32_t MEMBER_TAKER_OFFER_COOLDOWN_S = 10u * 60u;
    constexpr std::uint32_t MEMBER_TAKER_OFFER_RESET_S = 60u * 60u;
    constexpr std::int32_t MEMBER_TAKER_OFFER_MAX = 3;

    inline std::int32_t MemberTakerOffersUsed(std::uint32_t now, std::uint32_t last, std::int32_t used)
    {
        return (last == 0 || now < last || now - last >= MEMBER_TAKER_OFFER_RESET_S) ? 0 : used;
    }

    inline bool MemberTakerOfferDue(std::uint32_t now, std::uint32_t last, std::int32_t used)
    {
        if (last == 0 || now < last || now - last >= MEMBER_TAKER_OFFER_RESET_S)
            return true;
        return now - last >= MEMBER_TAKER_OFFER_COOLDOWN_S && used < MEMBER_TAKER_OFFER_MAX;
    }

    // FOLLOWER_TURNIN_V2_20261029: the bounded exception is for organic TESTBOT
    // group leaders only. RNDBOTs, bots with a real-player master and followers
    // keep the old behaviour (a rewarded traveler never offers the taker).
    inline bool BoundedMemberTakerApplies(bool travelerOrganic, bool travelerHasRealPlayerMaster, bool travelerIsGroupLeader)
    {
        return travelerOrganic && !travelerHasRealPlayerMaster && travelerIsGroupLeader;
    }

    // Only another organic TESTBOT party member on the traveler's map counts.
    inline bool BoundedMemberTakerMemberCounts(bool memberIsTraveler, bool memberIsBot, bool memberOrganic, bool memberOnTravelerMap)
    {
        return !memberIsTraveler && memberIsBot && memberOrganic && memberOnTravelerMap;
    }

    // FOLLOWER_TURNIN_V4_20261029: the budget above counts actual trip starts
    // to a member taker for (traveler, quest id), not offers in the member
    // fetch. A member-taker trip: the traveler is a gated organic TESTBOT
    // leader (BoundedMemberTakerApplies), the destination is a QuestTaker and
    // the traveler was already rewarded for that quest id. Every entry point
    // that starts such a trip (own search, group copy of a member's target,
    // refresh/resume of the old destination) asks ClassifyMemberTakerTrip:
    // Refuse when the budget is not due, Start (stamp it) when it is. A target
    // that is still the running trip (continuation) is not a new start.
    // QuestRelationTravelDestination::IsActive keeps the per-quest check, so
    // the trip still ends when the member hands in, leaves the group or map.
    inline bool IsMemberTakerTrip(bool boundedApplies, bool questTakerDestination, bool travelerRewarded)
    {
        return boundedApplies && questTakerDestination && travelerRewarded;
    }

    enum class MemberTakerTripStep
    {
        NotCounted,
        Start,
        Refuse
    };

    inline MemberTakerTripStep ClassifyMemberTakerTrip(bool memberTakerTrip, bool continuation, bool due)
    {
        if (!memberTakerTrip || continuation)
            return MemberTakerTripStep::NotCounted;
        return due ? MemberTakerTripStep::Start : MemberTakerTripStep::Refuse;
    }

    // memberCanReward must already be false when memberRowRewarded is true, so
    // callers do not run CanRewardQuest on a rewarded row.
    // rewardedTravelerOfferDue: MemberTakerOfferDue() for this quest id (only
    // read when travelerAlreadyRewarded). false keeps the old behaviour.
    inline MemberQuestFetchResult ClassifyMemberQuestFetch(bool memberRowRewarded, bool memberCanReward, bool travelerAlreadyRewarded,
        bool rewardedTravelerOfferDue = false)
    {
        if (memberRowRewarded)
            return MemberQuestFetchResult::Skip;

        if (memberCanReward)
        {
            if (!TravelerMaySelectQuestTaker(travelerAlreadyRewarded) && !rewardedTravelerOfferDue)
                return MemberQuestFetchResult::Skip;

            return MemberQuestFetchResult::Taker;
        }

        return MemberQuestFetchResult::Objectives;
    }

    // LOW_ACTIVITY_FIX_20261104: an autonomous bot (TESTBOT or RNDBOT, no real
    // player master) plans a quest taker trip only for a quest in its OWN log
    // that it can hand in now (Player::CanRewardQuest: complete, not rewarded,
    // items present). The old entry-wide "group or, following party, can turn
    // in quest npc::<entry>" also activated the trip for a quest the bot does
    // not have, because a party member (or another quest of the same npc) could
    // hand in there; the bot then stood at the npc with target_mismatch.
    // Party hand-in help stays follow behaviour (followers walk with the
    // leader, FOLLOWER_TURNIN_V4_20261029 picks a follower's own taker on the
    // way); the only member-based trip left is the existing quest-id bounded
    // organic TESTBOT leader case (BoundedMemberTakerApplies +
    // PartyMemberCanRewardQuestId). Bots with a real player master keep the
    // old test.
    inline bool OwnTakerStatusJustifies(bool questInOwnLog, bool ownCanReward)
    {
        return questInOwnLog && ownCanReward;
    }

    inline bool AutonomousTakerTripAllowed(bool ownJustified, bool boundedLeaderAssist)
    {
        return ownJustified || boundedLeaderAssist;
    }

    // LOW_ACTIVITY_FIX_20261104: at the npc of its own taker trip the rpg target
    // is not the own quest target (target_mismatch) and the trip is no longer
    // active for this bot: end it. Group copies (their member decides),
    // forced trips and real-master bots are left alone.
    inline bool EndInvalidTakerTrip(bool autonomous, bool takerTrip, bool atTripNpc, bool targetMatch,
        bool groupCopy, bool forced, bool stillActive)
    {
        return autonomous && takerTrip && atTripNpc && !targetMatch && !groupCopy && !forced && !stillActive;
    }
}
