#pragma once

#include <cstddef>
#include <cstdint>
#include <map>

// Travel WORK recovery (TRAVEL_WORK_RECOVERY_20261018).
//
// Findings: claude/work-stuck-deeprun-testbot-analysis(-2).md.
//
//   F1  A quest giver on another map is only out of reach inside a real
//       instance (dungeon, raid, battleground). Transit maps such as the
//       Deeprun Tram are neither continent nor instance; a trip through them
//       must keep its quest destination.
//   F2  A group member must not restart the cooldown of a target that is
//       already cooling down or has no destination at all.
//   F3  An expired COOLDOWN or WORK is always finished, also for a bot that
//       moves or follows its group.
//   F4  A WORK phase that ends without any progress is remembered per bot, and
//       that destination is skipped for a growing while (also by refresh).
//   F5  Grind and quest-objective destinations stay active in WORK only while
//       a free (untapped, alive) creature of their entry is around, after a
//       short grace.
//   F6  The bot's own travel-target NPC is skipped only above a fixed crowd
//       limit; it then counts as a failed WORK (F4) instead of waiting.
//
// Value-only on purpose, like QuestTravelRecovery.h: no Player, WorldObject,
// database or timer access, so it can be unit tested on its own. Callers pass
// WorldTimer::getMSTime(). Touched only from the owning bot's own update.
//
// Nothing here is permanent and nothing is granted: records expire, are
// forgotten when idle, and live in memory only. No teleport, no reward.
namespace ai::travel_work_recovery
{
    // ---- F1 -----------------------------------------------------------------

    // Whether a quest giver must stand on the bot's own map. True only inside
    // a real instance; false on continents and on transit maps.
    inline bool QuestGiverMustShareMap(bool mapInstanceable)
    {
        return mapInstanceable;
    }

    // ---- F2 -----------------------------------------------------------------

    // Whether a group member may put another member's target into cooldown
    // because it found that target inactive.
    inline bool MayCoolDownGroupTarget(bool alreadyCoolingDown, bool hasRealDestination)
    {
        return !alreadyCoolingDown && hasRealDestination;
    }

    // ---- F3 -----------------------------------------------------------------

    // A timed status whose time is up and that still waits for CheckStatus.
    inline bool IsExpiredTimedStatus(bool isWorkOrCooldown, std::int32_t timeLeftMs)
    {
        return isWorkOrCooldown && timeLeftMs <= 0;
    }

    // A READY target stays IsActive() for up to an hour, because that only
    // looks at status. CheckStatus would cool it down once the destination or
    // its conditions are no longer true, but MoveTo promotes READY to TRAVEL
    // before it asks, and refuses to start often enough that the ask never
    // happens. TravelAction otherwise samples READY 1/21 at relevance 1, after
    // the follower and movement gates. Forced trips are not this case. TRAVEL
    // and WORK are not this case (isReady is false). An empty target is not
    // this case: CheckStatus would touch a null destination.
    inline bool ReadyTargetNeedsRelease(bool isReady, bool forced, bool hasDestination,
        bool destinationActive, bool conditionsActive)
    {
        return isReady && !forced && hasDestination && (!destinationActive || !conditionsActive);
    }

    // A target MoveTo will not start, so it would stay IsActive() and block a
    // new search: isUseful only returns false. READY releases when free move
    // is false or the follower leash applies. TRAVEL releases only when the
    // move retries are already spent and that same block is still there, so a
    // trip that can still be walked is left alone. Forced, group-copy and
    // class-trainer trips are not this case. followerLeash is MoveTo's
    // group_member gate (follow, wander, stay or guard, and not the leader).
    // freeMoveAllowed is CanFreeMoveTo. Neither widens the leash.
    inline bool LeashedOwnTargetNeedsRelease(bool isReady, bool isTravel, bool forced,
        bool groupCopy, bool classTrainer, bool retriesExhausted, bool freeMoveAllowed,
        bool followerLeash)
    {
        if (forced || groupCopy || classTrainer)
            return false;
        bool const blocked = !freeMoveAllowed || followerLeash;
        if (isReady)
            return blocked;
        if (isTravel)
            return retriesExhausted && blocked;
        return false;
    }

    // ---- F4 -----------------------------------------------------------------

    // Progress made during WORK: anything the bot gained. Level, experience
    // and money cover kills, quest rewards, loot sold and vendor visits.
    // questItems is the gather count for the trip (see QuestGatherIncreased):
    // quest item objectives and gameobject use credits. A chest or goober
    // that pays in items often gives none of the three above.
    struct Progress
    {
        std::uint32_t level = 0;
        std::uint32_t xp = 0;
        std::uint32_t money = 0;
        std::uint32_t questItems = 0;
    };

    // Gather progress only rises. Losing an item, or handing a quest in,
    // is not a successful gather.
    inline bool QuestGatherIncreased(std::uint32_t start, std::uint32_t now)
    {
        return now > start;
    }

    inline bool MadeProgress(Progress const& start, Progress const& now)
    {
        return now.level != start.level || now.xp != start.xp || now.money > start.money
            || QuestGatherIncreased(start.questItems, now.questItems);
    }

    enum class WorkEnd : std::uint8_t
    {
        Timeout = 0,      // the WORK budget ran out
        Inactive = 1,     // the destination stopped being active
        Crowded = 2,      // the travel-target NPC was too crowded (F6)
        Gathered = 3      // a quest gameobject was gathered; never a failure
    };

    // Whether this end of WORK counts as a failure of the destination.
    //   Timeout without progress: nothing could be done there.
    //   Inactive without progress: only for grind/objective destinations (F5:
    //     no free creature left). A quest giver or taker that turns inactive
    //     has done its job (quest accepted / handed in).
    //   Crowded: always.
    //   Gathered: never. The items are the progress; the search picks the
    //     next ready quest gameobject instead of cooling the destination down.
    inline bool IsFailedWork(WorkEnd end, bool madeProgress, bool killDestination)
    {
        switch (end)
        {
            case WorkEnd::Crowded:  return true;
            case WorkEnd::Timeout:  return !madeProgress;
            case WorkEnd::Inactive: return !madeProgress && killDestination;
            case WorkEnd::Gathered: return false;
        }
        return false;
    }

    // Own WORK at a quest gameobject, and the gather count rose on this trip.
    // The target has to leave the active set so the normal quest search can
    // pick the next ready object. A forced trip, a group copy, a destination
    // that is not a quest gameobject, and a trip that gathered nothing stay
    // on the timeout and route cooldowns.
    inline bool ReleaseGatherWork(bool ownQuestGameObjectWork, std::uint32_t startItems, std::uint32_t nowItems)
    {
        return ownQuestGameObjectWork && QuestGatherIncreased(startItems, nowItems);
    }

    struct Settings
    {
        std::uint32_t baseSuppressMs = 10 * 60 * 1000;      // first suppression
        std::uint32_t maxSuppressMs = 60 * 60 * 1000;       // cap of the doubling
        std::uint32_t forgetAfterMs = 2 * 60 * 60 * 1000;   // idle records are dropped
        std::size_t maxRecords = 32;                        // per bot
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

    // Keyed by an opaque destination key (the address of the long-lived
    // destination object in TravelMgr). Temporary destinations are never
    // recorded by the caller.
    class Memory
    {
    public:
        bool IsSuppressed(std::uint64_t key, std::uint32_t now) const
        {
            if (!key || records.empty())
                return false;

            auto it = records.find(key);
            return it != records.end() && Active(it->second, now);
        }

        // Remaining suppression in ms, 0 when none.
        std::uint32_t RemainingMs(std::uint64_t key, std::uint32_t now) const
        {
            auto it = records.find(key);
            if (it == records.end() || !Active(it->second, now))
                return 0;
            return it->second.suppressUntilMs - now;
        }

        // A failed WORK. Returns the suppression in ms.
        std::uint32_t NoteFailure(std::uint64_t key, std::uint32_t now, Settings const& settings)
        {
            if (!key)
                return 0;

            Prune(now, settings);

            Record& record = records[key];
            std::uint32_t const suppress = Doubled(settings.baseSuppressMs, settings.maxSuppressMs, record.failures);
            if (record.failures < 255)
                ++record.failures;
            record.lastEventMs = now;
            record.suppressUntilMs = now + suppress;
            if (!record.suppressUntilMs)
                record.suppressUntilMs = 1;
            return suppress;
        }

        // WORK there made progress: the destination is fine again.
        void NoteSuccess(std::uint64_t key)
        {
            if (!records.empty())
                records.erase(key);
        }

        // QUEST_CYCLE_20261022: a quest-objective visit that did not move that
        // objective's own counter. The first visit is only counted. The second
        // suppresses for the normal 10 minutes, and further dry visits double
        // up to the same cap. Unrelated experience is not a success; NoteSuccess
        // still clears this when the counter does move.
        std::uint32_t NoteDryObjectiveVisit(std::uint64_t key, std::uint32_t now, Settings const& settings)
        {
            if (!key)
                return 0;

            Prune(now, settings);

            Record& record = records[key];
            record.lastEventMs = now;
            if (record.dryVisits < 255)
                ++record.dryVisits;
            if (record.dryVisits < 2)
                return 0;

            std::uint32_t const suppress = Doubled(settings.baseSuppressMs, settings.maxSuppressMs, static_cast<std::uint8_t>(record.dryVisits - 2));
            record.suppressUntilMs = now + suppress;
            if (!record.suppressUntilMs)
                record.suppressUntilMs = 1;
            return suppress;
        }

        std::uint8_t Failures(std::uint64_t key) const
        {
            auto it = records.find(key);
            return it == records.end() ? 0 : it->second.failures;
        }

        std::size_t Size() const { return records.size(); }

    private:
        struct Record
        {
            std::uint8_t failures = 0;
            std::uint8_t dryVisits = 0;
            std::uint32_t lastEventMs = 0;
            std::uint32_t suppressUntilMs = 0;
        };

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

            // Hard cap: drop the record whose suppression ends first.
            while (records.size() >= settings.maxRecords)
            {
                auto oldest = records.begin();
                for (auto it = records.begin(); it != records.end(); ++it)
                    if (static_cast<std::int32_t>(it->second.suppressUntilMs - oldest->second.suppressUntilMs) < 0)
                        oldest = it;
                records.erase(oldest);
            }
        }

        std::map<std::uint64_t, Record> records;
    };

    // The refresh retry count belongs to the destination it was earned on.
    // A target re-selected for the same destination keeps it; only a really
    // different destination starts again at 0.
    inline std::uint32_t RefreshCountAfterCopy(bool sameDestination, std::uint32_t ownCount, std::uint32_t newCount)
    {
        return sameDestination ? ownCount : newCount;
    }

    // ---- F5 -----------------------------------------------------------------

    constexpr std::uint32_t FREE_TARGET_GRACE_MS = 30 * 1000;

    // A kill destination (grind / quest objective) the bot is working at,
    // inside its area, is exhausted when no free creature of its entry has
    // been around for the grace period.
    inline bool KillDestinationExhausted(bool workingOnIt, bool insideArea, std::uint32_t freeTargets,
        std::uint32_t workElapsedMs, std::uint32_t graceMs = FREE_TARGET_GRACE_MS)
    {
        return workingOnIt && insideArea && freeTargets == 0 && workElapsedMs >= graceMs;
    }

    // ---- F6 -----------------------------------------------------------------

    constexpr std::uint32_t TRAVEL_TARGET_CROWD_LIMIT = 15;

    // Whether an rpg candidate is skipped for crowding. `randomLimit` is the
    // native urand(5, 15). The bot's own travel target is only skipped above
    // the fixed upper limit, so a few bots at a quest giver no longer make a
    // traveller wait out its whole WORK phase.
    inline bool SkipCrowdedRpgTarget(std::uint32_t botsOnTarget, bool isTravelTarget, std::uint32_t randomLimit)
    {
        if (isTravelTarget)
            return botsOnTarget >= TRAVEL_TARGET_CROWD_LIMIT;
        return botsOnTarget >= randomLimit;
    }

    // Per-bot state, kept on the bot's persistent travel target.
    struct State
    {
        Memory memory;
        Progress workStart;
    };
}
