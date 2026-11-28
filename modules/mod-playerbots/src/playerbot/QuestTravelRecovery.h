#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <tuple>

// Quest travel recovery (QUEST_TRAVEL_RECOVERY_20261016).
//
// Two problems this addresses, both measured in quest-travel-blocker-audit.md:
//
// 1. A failed hand-in search used to set "no active travel destinations::quest".
//    That one value also stops the ordinary quest request (objectives, pick-ups),
//    so a bot whose finished quests all had an unusable quest taker went back to
//    grinding cycle after cycle. Now a failed hand-in-only search starts a
//    per-bot back-off for hand-in-only searches instead; the ordinary quest
//    search keeps running and still offers quest takers among everything else.
//
// 2. The nearest active quest point always wins, with a stable shuffle and no
//    memory, so a point the bot cannot reach is chosen again after every
//    one-minute cooldown. Now real route failures are remembered per bot and the
//    point is skipped for a growing cooldown; reaching it clears the record.
//
// Value-only on purpose: no Player, WorldObject, database or timer access, so it
// has no lifetime or threading ties and can be unit tested on its own. Callers
// pass WorldTimer::getMSTime(). Everything here is touched only from the owning
// bot's own update (never from the asynchronous destination search).
//
// Nothing here is permanent: suppressions and back-off expire, records are
// forgotten when idle, and the state lives in memory only (a restart or logout
// starts clean). No teleport, no reward, no progress is ever granted.
namespace ai::quest_travel_recovery
{
    enum class Kind : std::uint8_t
    {
        Giver = 0,
        Objective = 1,
        Taker = 2
    };

    // Only real route failures are counted. Ordinary interruptions (combat,
    // death, looting, waiting for the group, a quest that was finished on the
    // way, a reset by another action) never reach Note().
    enum class Failure : std::uint8_t
    {
        Unreachable, // MoveTo kept failing for this destination (move retry limit)
        Stalled,     // travel budget ran out and the bot got barely closer
        Deadzone,    // QUEST_TAKER_DEADZONE_20261020: budget ran out, standing 7-25 yards from a giver/taker
        ConditionFalse // QUEST_TAKER_CONDITION_20261122: selected taker, real turn-in condition false (QuestTakerCondition.h)
    };

    struct Key
    {
        std::uint32_t questId = 0;
        std::int32_t entry = 0;
        Kind kind = Kind::Giver;

        bool operator<(Key const& other) const
        {
            return std::tie(questId, entry, kind) < std::tie(other.questId, other.entry, other.kind);
        }
    };

    struct Settings
    {
        std::uint8_t failuresBeforeSuppress = 2;            // real failures before a point is skipped
        std::uint32_t baseSuppressMs = 10 * 60 * 1000;      // first suppression
        std::uint32_t maxSuppressMs = 2 * 60 * 60 * 1000;   // cap of the doubling
        std::uint32_t forgetAfterMs = 2 * 60 * 60 * 1000;   // idle, unsuppressed records are dropped
        std::size_t maxRecords = 64;                        // per bot

        std::uint32_t baseTurnInBackoffMs = 5 * 60 * 1000;  // first hand-in-only back-off
        std::uint32_t maxTurnInBackoffMs = 60 * 60 * 1000;  // cap: hand-ins are retried at least hourly
    };

    // getMSTime() wraps after ~49 days; compare through a signed difference.
    inline bool IsBefore(std::uint32_t now, std::uint32_t until)
    {
        return static_cast<std::int32_t>(until - now) > 0;
    }

    inline std::uint32_t Doubled(std::uint32_t base, std::uint32_t cap, std::uint8_t times)
    {
        std::uint64_t value = base;
        for (std::uint8_t i = 0; i < times && value < cap; ++i)
            value *= 2;
        return value > cap ? cap : static_cast<std::uint32_t>(value);
    }

    // A trip whose travel budget ran out counts as stalled only when the bot
    // got less than a quarter (plus 25 yards) closer. The budget is twice the
    // straight-line time, so a bot that fought its way along still made enough
    // progress not to count. A missing start distance never counts, and neither
    // does a bot that is already within 25 yards: that is no route problem.
    inline bool IsStalledTrip(float startDistance, float currentDistance)
    {
        if (!(startDistance > 0.0f) || currentDistance <= 25.0f)
            return false;

        return currentDistance > startDistance * 0.75f - 25.0f;
    }

    // QUEST_TAKER_DEADZONE_20261020: a quest giver or taker the bot cannot
    // reach can leave it standing a few yards short. Arrival needs the
    // destination radius (INTERACTION_DISTANCE, 5 yards) and IsStalledTrip
    // ignores anything within 25 yards, so such a trip was never counted and
    // the NPC won every search again. Inside that band an expired budget with
    // less than 5 yards of progress counts too; the caller also requires the
    // bot to stand still. Objectives keep the stalled rule only.
    inline bool IsDeadzoneTrip(Kind kind, float startDistance, float currentDistance)
    {
        if (kind == Kind::Objective || !(startDistance > 0.0f))
            return false;

        if (currentDistance < 7.0f || currentDistance > 25.0f)
            return false;

        return startDistance - currentDistance < 5.0f;
    }

    // Interruptions that make an expired budget meaningless as route evidence.
    inline bool IsInterruption(bool inCombat, bool alive, bool onTaxiOrTransport, bool lootPending)
    {
        return inCombat || !alive || onTaxiOrTransport || lootPending;
    }

    // Problem 1. A failed search blocks the ordinary quest request only when
    // it WAS the ordinary quest request. A hand-in-only search backs off.
    inline bool FailedSearchBlocksQuestTravel(bool turnInOnlySearch)
    {
        return !turnInOnlySearch;
    }

    // Whether this request may narrow the quest search to quest takers only.
    // Not while the hand-in-only search is backing off, and not when every
    // quest taker on offer is currently suppressed: then the ordinary search
    // (objectives, pick-ups and the remaining takers) runs instead.
    inline bool MayUseTurnInOnlySearch(bool backoffActive, bool anyUnsuppressedTaker)
    {
        return !backoffActive && anyUnsuppressedTaker;
    }

    struct Record
    {
        std::uint8_t failures = 0;       // real failures since the last suppression
        std::uint8_t suppressions = 0;   // drives the doubling; cleared on arrival
        std::uint32_t lastEventMs = 0;
        std::uint32_t suppressUntilMs = 0;
    };

    class Memory
    {
    public:
        bool IsSuppressed(Key const& key, std::uint32_t now) const
        {
            if (records.empty())
                return false;

            auto it = records.find(key);
            return it != records.end() && Active(it->second, now);
        }

        // True when any entry of this quest and kind is suppressed. Taker
        // fetches use TravelTarget's all-candidates check instead, so a failed
        // entry does not hide another ender. Other kinds retain this test.
        bool AnySuppressed(std::uint32_t questId, Kind kind, std::uint32_t now) const
        {
            if (records.empty())
                return false;

            for (auto it = records.lower_bound(Key{ questId, INT32_MIN, Kind::Giver }); it != records.end() && it->first.questId == questId; ++it)
                if (it->first.kind == kind && Active(it->second, now))
                    return true;

            return false;
        }

        // Records a real route failure. Returns the suppression in ms when this
        // failure starts one, 0 otherwise.
        std::uint32_t Note(Key const& key, Failure /*failure*/, std::uint32_t now, Settings const& settings)
        {
            Prune(now, settings);

            Record& record = records[key];
            record.lastEventMs = now;

            if (!settings.failuresBeforeSuppress || ++record.failures < settings.failuresBeforeSuppress)
                return 0;

            std::uint32_t const suppress = Doubled(settings.baseSuppressMs, settings.maxSuppressMs, record.suppressions);
            if (record.suppressions < 255)
                ++record.suppressions;
            record.failures = 0;
            record.suppressUntilMs = now + suppress;
            if (!record.suppressUntilMs)
                record.suppressUntilMs = 1;
            return suppress;
        }

        // The bot got there: whatever went wrong before no longer counts.
        void Arrived(Key const& key)
        {
            if (!records.empty())
                records.erase(key);
        }

        std::uint8_t Suppressions(Key const& key) const
        {
            auto it = records.find(key);
            return it == records.end() ? 0 : it->second.suppressions;
        }

        // QUEST_TURNIN_RETRIP_20261027: failures since the last suppression (log only).
        std::uint8_t Failures(Key const& key) const
        {
            auto it = records.find(key);
            return it == records.end() ? 0 : it->second.failures;
        }

        std::size_t Size() const { return records.size(); }

    private:
        static bool Active(Record const& record, std::uint32_t now)
        {
            return record.suppressUntilMs && IsBefore(now, record.suppressUntilMs);
        }

        void Prune(std::uint32_t now, Settings const& settings)
        {
            for (auto it = records.begin(); it != records.end();)
            {
                if (!Active(it->second, now) && now - it->second.lastEventMs > settings.forgetAfterMs)
                    it = records.erase(it);
                else
                    ++it;
            }

            // Hard cap: drop the oldest record that is not suppressing anything.
            while (records.size() >= settings.maxRecords)
            {
                auto oldest = records.end();
                for (auto it = records.begin(); it != records.end(); ++it)
                {
                    if (Active(it->second, now))
                        continue;
                    if (oldest == records.end() || static_cast<std::int32_t>(it->second.lastEventMs - oldest->second.lastEventMs) < 0)
                        oldest = it;
                }
                if (oldest == records.end())
                    break;
                records.erase(oldest);
            }
        }

        std::map<Key, Record> records;
    };

    // Problem 1: back-off for hand-in-only searches that found nothing usable.
    class TurnInBackoff
    {
    public:
        bool IsActive(std::uint32_t now) const
        {
            return untilMs && IsBefore(now, untilMs);
        }

        // Returns the back-off in ms.
        std::uint32_t OnFailedSearch(std::uint32_t now, Settings const& settings)
        {
            std::uint32_t const delay = Doubled(settings.baseTurnInBackoffMs, settings.maxTurnInBackoffMs, failures);
            if (failures < 255)
                ++failures;
            untilMs = now + delay;
            if (!untilMs)
                untilMs = 1;
            return delay;
        }

        // A hand-in-only search produced a target.
        void OnTargetSelected()
        {
            failures = 0;
            untilMs = 0;
        }

        std::uint8_t Failures() const { return failures; }

    private:
        std::uint8_t failures = 0;
        std::uint32_t untilMs = 0;
    };

    // Per-bot state, kept on the bot's persistent travel target.
    // TURNIN_BACKOFF_N2_20261025: a trip to a quest taker that ended (WORK,
    // COOLDOWN or EXPIRED) and is replaced by another destination while the
    // quest is still complete and not rewarded is a missed hand-in. Live
    // (17:50 run): 37,968 organic taker trips over 5,525 bot/npc pairs, 21,608
    // of them repeated within 5 minutes, 9,174 started < 30 yd from the taker.
    // Organic TESTBOTs only (the caller checks IsOrganicOwnTrip).
    inline bool IsTakerMiss(bool organicOwnTrip, bool oldWasTaker, bool sameDestination,
        bool questComplete, bool questRewarded, bool tripEnded)
    {
        return organicOwnTrip && oldWasTaker && !sameDestination && questComplete && !questRewarded && tripEnded;
    }

    // Separate memory for missed hand-ins: the first miss already suppresses
    // that taker for this quest (5 min), doubling per miss up to 60 min. An
    // arrival does not clear it (the bot arrives every time; the hand-in is
    // what failed), only the quest being rewarded ends it (the taker is then
    // never chosen for it again) or the record ageing out after 2 h idle.
    inline Settings TakerMissSettings()
    {
        Settings settings;
        settings.failuresBeforeSuppress = 1;
        settings.baseSuppressMs = 5 * 60 * 1000;
        settings.maxSuppressMs = 60 * 60 * 1000;
        settings.forgetAfterMs = 2 * 60 * 60 * 1000;
        return settings;
    }

    // Target choice (organic only): a nearer open quest objective goes before
    // a quest taker that was missed before, or before a far taker (> 400 yd)
    // when the objective is less than a third of that distance away. A missed
    // or far hand-in no longer pushes objectives out. objectiveDistance < 0:
    // no open objective point. Timed hand-ins and the kept objective are
    // decided before this rule and are not affected.
    constexpr float FAR_TAKER_DISTANCE = 400.0f;

    inline bool PreferObjectiveOverTaker(bool organic, float takerDistance, float objectiveDistance, bool takerMissed)
    {
        if (!organic || objectiveDistance < 0.0f)
            return false;
        if (takerMissed && objectiveDistance < takerDistance)
            return true;
        return takerDistance > FAR_TAKER_DISTANCE && objectiveDistance * 3.0f < takerDistance;
    }

    // QUEST_TURNIN_RETRIP_20261027: IsTakerMiss above never counts a trip
    // that is followed by the SAME destination again (sameDestination), so a
    // bot that arrives at its giver/taker, fails the step and re-picks the
    // same npc kept travelling there with no back-off (live: Hazu 69 trips to
    // one taker for 'Simple Note', Ignac 83 for 'Rude Awakening', one
    // taker_miss line between them). A failed visit is: the old trip to a
    // quest giver/taker ended (WORK, COOLDOWN or EXPIRED), the next trip is
    // the same destination and the quest step is still open (taker: quest
    // complete, not rewarded; giver: quest not in the quest log). After
    // RetripSettings().failuresBeforeSuppress such visits in a row that
    // giver/taker is skipped by the travel search for a growing cooldown.
    // Organic TESTBOTs only (the caller checks IsOrganicOwnTrip).
    inline bool IsRetripMiss(bool organicOwnTrip, bool questRelation, bool sameDestination,
        bool stepStillOpen, bool tripEnded)
    {
        return organicOwnTrip && questRelation && sameDestination && stepStillOpen && tripEnded;
    }

    // The step got done (hand-in rewarded / quest accepted): the counter for
    // this giver/taker is cleared (Memory::Arrived erases the record).
    inline bool IsRetripSuccess(bool organicOwnTrip, bool questRelation, bool stepStillOpen)
    {
        return organicOwnTrip && questRelation && !stepStillOpen;
    }

    // Hysteresis: two failed visits before the first skip (10 min), doubling
    // per further skip up to 60 min; idle records are forgotten after 2 h.
    // Only the travel search skips the npc; a hand-in at it as an rpg target
    // (passing by) is never blocked.
    inline Settings RetripSettings()
    {
        Settings settings;
        settings.failuresBeforeSuppress = 2;
        settings.baseSuppressMs = 10 * 60 * 1000;
        settings.maxSuppressMs = 60 * 60 * 1000;
        settings.forgetAfterMs = 2 * 60 * 60 * 1000;
        return settings;
    }

    struct State
    {
        Memory memory;
        TurnInBackoff turnIn;
        Memory takerMisses; // TURNIN_BACKOFF_N2_20261025
        Memory retrips;     // QUEST_TURNIN_RETRIP_20261027
    };
}
