#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <vector>

namespace ai
{
    // Death loop guard: a bot that keeps dying at one spot stays away from it
    // for a while.
    //
    // "death count" cannot do this. It is a single number with no position,
    // it is cleared by every XP gain (kill, exploration and quest XP all send
    // SMSG_LOG_XPGAIN to XpGainAction), and it only drives the graveyard /
    // spirit healer / repop thresholds. This guard keeps its own memory:
    //
    //   cluster  deaths within `radius` of the cluster centre, each at most
    //            `clusterGapSeconds` after the previous one. XP does not touch
    //            it; a death elsewhere or a long enough gap starts a new one.
    //   zone     created when a cluster reaches `deaths`. Active for
    //            `avoidSeconds`, refreshed by every further death inside it.
    //            Travel targets inside it, and routes into it, are rejected.
    //   avoided  the travel destination the bot was heading for at each death
    //            that created or refreshed a zone. It covers the case where
    //            the deaths happen on the way, not at the destination.
    //
    // Everything here is plain data and arithmetic: no game headers, no locks.
    // The state lives in the bot's own AI context and is only touched from the
    // bot's update (OnDeath, travel target selection, dead-state values), never
    // from the asynchronous destination search.
    struct DeathLoopConfig
    {
        bool enabled = true;
        std::uint32_t deaths = 5;              // deaths in one cluster that create a zone
        float radius = 100.0f;                 // cluster radius (yards)
        std::uint32_t clusterGapSeconds = 1800; // max time between two deaths of one cluster
        std::uint32_t avoidSeconds = 1800;     // how long a zone / destination is avoided
        float avoidRadius = 150.0f;            // zone radius (cluster radius + aggro margin)
        std::uint32_t escalateDeaths = 7;      // deaths in an active zone before the corpse run is given up
        std::uint32_t routeChecks = 3;         // full route checks per travel target selection
        // DEATH_LOOP_CORPSE_GIVEUP_20261030: deaths at one spot (the current
        // cluster, or the active zone the death fell in) after which an
        // organic TESTBOT gives the corpse run up for the spirit healer.
        // Works before a zone exists. 0 = off (old behaviour exactly).
        std::uint32_t corpseGiveUpDeaths = 3;
        // DEATH_LOOP_WEAK_NO_PULL_20261030: an organic TESTBOT with
        // Resurrection Sickness, or with durability-carrying gear at or below
        // weakNoPullDurability percent, starts no fight itself. A mob that
        // attacks it is still fought (self defence / combat engine).
        bool weakNoPull = true;
        std::uint32_t weakNoPullDurability = 20; // percent; 0 = sickness only
    };

    // DEATH_LOOP_WEAK_NO_PULL_20261030: may this bot start this fight?
    // durabilityPct is the "durability" value (equipped items); it is 0 both
    // for broken gear and for no durability-carrying gear at all, so the
    // caller passes hasDurableGear to tell those apart.
    inline bool WeakVoluntaryFightBlocked(bool organic, bool resurrectionSick, bool hasDurableGear,
        std::uint32_t durabilityPct, bool targetAttacksBot, const DeathLoopConfig& cfg)
    {
        if (!cfg.weakNoPull || !organic || targetAttacksBot)
            return false;
        if (resurrectionSick)
            return true;
        return cfg.weakNoPullDurability && hasDurableGear && durabilityPct <= cfg.weakNoPullDurability;
    }

    // DEATH_LOOP_CORPSE_GIVEUP_20261030
    // Live (30 Oct, MaxCatchUpDiff 2500): 89% of the deaths happened before a
    // zone existed (1st-4th death at one spot), so EscalateDeaths (zone deaths
    // >= 7) covered 1.5% of them; 63% of the deaths right after a corpse
    // revive fell within 40 yards of the previous one. spotDeaths is the
    // number of deaths at the spot of the bot's latest death (= its corpse),
    // see DeathLoopState::GetSpotDeaths. Applies to eligible autonomous bots.
    inline bool ShouldGiveUpCorpseRun(bool eligibleAutonomousBot, bool hasActivePlayerMaster, std::uint32_t spotDeaths,
        const DeathLoopConfig& cfg)
    {
        return cfg.enabled && eligibleAutonomousBot && !hasActivePlayerMaster &&
            cfg.corpseGiveUpDeaths && spotDeaths >= cfg.corpseGiveUpDeaths;
    }

    struct DeathZone
    {
        std::uint32_t mapId = 0;
        float x = 0.0f;
        float y = 0.0f;
        std::time_t until = 0;
        std::uint32_t deaths = 0;

        bool IsActive(std::time_t now) const { return until > now; }
    };

    struct DeathLoopPoint
    {
        std::uint32_t mapId = 0;
        float x = 0.0f;
        float y = 0.0f;
        bool walk = true; // false for flight/transport/portal legs: never checked
    };

    enum class DeathLoopResult : std::uint8_t
    {
        Counted = 0,      // death recorded, nothing else changes
        Activated = 1,    // this death created a zone
        InActiveZone = 2  // this death happened inside an already active zone
    };

    inline float DeathLoopDistSq(float ax, float ay, float bx, float by)
    {
        float const dx = ax - bx;
        float const dy = ay - by;
        return dx * dx + dy * dy;
    }

    // Squared 2d distance from point P to segment AB.
    inline float DeathLoopSegmentDistSq(float ax, float ay, float bx, float by, float px, float py)
    {
        float const vx = bx - ax;
        float const vy = by - ay;
        float const len = vx * vx + vy * vy;
        float t = len > 0.0f ? ((px - ax) * vx + (py - ay) * vy) / len : 0.0f;
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        return DeathLoopDistSq(ax + t * vx, ay + t * vy, px, py);
    }

    class DeathLoopState
    {
    public:
        static constexpr std::size_t MAX_ZONES = 3;
        static constexpr std::size_t MAX_DESTINATIONS = 4;

        DeathLoopResult OnDeath(std::uint32_t mapId, float x, float y, std::time_t now,
            const void* destination, const DeathLoopConfig& cfg)
        {
            // A new death always starts a new corpse-run decision.
            spiritHealerCommitted = false;
            ResetRecovery(0, 0);

            // Inside a zone that is still active: refresh it, remember what
            // the bot was heading for, done. The cluster is not needed.
            if (DeathZone* zone = MutableZoneAt(mapId, x, y, now, cfg.avoidRadius))
            {
                zone->deaths++;
                spotDeaths = zone->deaths; // DEATH_LOOP_CORPSE_GIVEUP_20261030
                zone->until = now + cfg.avoidSeconds;
                AvoidDestination(destination, now + cfg.avoidSeconds);
                return DeathLoopResult::InActiveZone;
            }

            bool const sameCluster = clusterCount
                && clusterMap == mapId
                && now - clusterLast <= static_cast<std::time_t>(cfg.clusterGapSeconds)
                && DeathLoopDistSq(clusterX, clusterY, x, y) <= cfg.radius * cfg.radius;

            if (!sameCluster)
            {
                clusterMap = mapId;
                clusterX = x;
                clusterY = y;
                clusterCount = 1;
            }
            else
            {
                // Running mean: the centre follows where the deaths really are.
                clusterCount++;
                clusterX += (x - clusterX) / static_cast<float>(clusterCount);
                clusterY += (y - clusterY) / static_cast<float>(clusterCount);
            }

            clusterLast = now;
            spotDeaths = clusterCount; // DEATH_LOOP_CORPSE_GIVEUP_20261030 (kept when the zone takes over below)

            if (!cfg.deaths || clusterCount < cfg.deaths)
                return DeathLoopResult::Counted;

            DeathZone& slot = OldestZoneSlot();
            slot.mapId = clusterMap;
            slot.x = clusterX;
            slot.y = clusterY;
            slot.until = now + cfg.avoidSeconds;
            slot.deaths = clusterCount;

            AvoidDestination(destination, now + cfg.avoidSeconds);

            // The zone carries the memory from here on.
            clusterCount = 0;
            return DeathLoopResult::Activated;
        }

        const DeathZone* ZoneAt(std::uint32_t mapId, float x, float y, std::time_t now, float radius) const
        {
            for (DeathZone const& zone : zones)
                if (zone.IsActive(now) && zone.mapId == mapId && DeathLoopDistSq(zone.x, zone.y, x, y) <= radius * radius)
                    return &zone;

            return nullptr;
        }

        bool HasActiveZone(std::time_t now) const
        {
            for (DeathZone const& zone : zones)
                if (zone.IsActive(now))
                    return true;

            return false;
        }

        bool IsDestinationAvoided(const void* destination, std::time_t now) const
        {
            if (!destination)
                return false;

            for (auto const& entry : avoided)
                if (entry.destination == destination && entry.until > now)
                    return true;

            return false;
        }

        // Does this route (bot position first, destination last) run into an
        // active zone?
        //
        // A route that starts inside a zone may leave it: the leading points
        // inside the zone the bot stands in are its way out and are not
        // counted. Every segment after that is, also one that re-enters the
        // zone it came from. Only walked segments count: a flight or a boat
        // over a zone is harmless, and the jump from the last point before a
        // flight to the first one after it is not a real segment.
        bool RouteEntersZone(std::vector<DeathLoopPoint> const& route, std::time_t now, float radius) const
        {
            if (route.empty() || !HasActiveZone(now))
                return false;

            float const radiusSq = radius * radius;
            std::size_t first = 0;

            if (const DeathZone* start = ZoneAt(route.front().mapId, route.front().x, route.front().y, now, radius))
            {
                while (first < route.size() && route[first].mapId == start->mapId &&
                    DeathLoopDistSq(start->x, start->y, route[first].x, route[first].y) <= radiusSq)
                    ++first;

                // Never leaves the zone the bot stands in.
                if (first >= route.size())
                    return true;
            }

            for (std::size_t i = first; i < route.size(); ++i)
            {
                DeathLoopPoint const& b = route[i];

                if (b.walk && ZoneAt(b.mapId, b.x, b.y, now, radius))
                    return true;

                if (i == first || i == 0)
                    continue;

                DeathLoopPoint const& a = route[i - 1];

                if (!a.walk || !b.walk || a.mapId != b.mapId)
                    continue;

                for (DeathZone const& zone : zones)
                    if (zone.IsActive(now) && zone.mapId == a.mapId &&
                        DeathLoopSegmentDistSq(a.x, a.y, b.x, b.y, zone.x, zone.y) <= radiusSq)
                        return true;
            }

            return false;
        }

        // LOCAL_PULL_SAFETY_20261123: bounded live walk check against the same
        // three session zones. Unlike a planned full route, a short prefix
        // may end inside its start zone while making monotonic escape progress.
        bool WalkEntersZone(std::uint32_t mapId, float ax, float ay, float bx, float by,
            std::time_t now, float radius) const
        {
            float const radiusSq = radius * radius;
            for (DeathZone const& zone : zones)
            {
                if (!zone.IsActive(now) || zone.mapId != mapId)
                    continue;
                float const startSq = DeathLoopDistSq(ax, ay, zone.x, zone.y);
                if (startSq <= radiusSq)
                {
                    float const dot = (ax-zone.x)*(bx-ax) + (ay-zone.y)*(by-ay);
                    if (dot < 0.0f || DeathLoopDistSq(bx, by, zone.x, zone.y) <= startSq)
                        return true;
                }
                else if (DeathLoopSegmentDistSq(ax, ay, bx, by, zone.x, zone.y) <= radiusSq)
                    return true;
            }
            return false;
        }

        // Set when the corpse run at a zone turned out unsafe; read by
        // "should spirit healer" so the decision does not flip while the
        // ghost moves. Cleared by the next death.
        void CommitSpiritHealer() { spiritHealerCommitted = true; }
        bool IsSpiritHealerCommitted() const { return spiritHealerCommitted; }

        // DEATH_RECOVERY_CONSISTENCY_20261115: retry delay limits healer work.
        // A corpse fallback ends on failure or lack of progress, independent
        // of when another healer interaction would be allowed.
        void BeginRecovery(std::uint32_t corpse, std::time_t released)
        {
            if (!MatchesRecovery(corpse, released))
                ResetRecovery(corpse, released);
        }

        bool MatchesRecovery(std::uint32_t corpse, std::time_t released) const
        {
            return corpse == recoveryCorpse && released == recoveryRelease;
        }

        void NoteHealerFailure(std::time_t now, bool unsafeLanding = false)
        {
            healerRetryAt = now + HealerRetrySeconds;
            healerLandingUnsafe = unsafeLanding;
            // RECOVERY_DESTINATION_LATCH_20261121: the corpse was already the
            // first choice. A healer failure must not walk the ghost back.
        }

        bool IsCorpseFallbackExhausted() const { return corpseFallback == CorpseFallback::Exhausted; }

        // RECOVERY_DESTINATION_LATCH_20261121: a path query can flicker
        // between viable and not. That edge used to restart the corpse walk
        // after the healer was already chosen.
        void ObserveCorpseRetry(bool ready)
        {
            (void)ready;
        }

        void NoteHealerWalk() { healerWalk = true; }
        void NoteCorpseWalk() { healerWalk = false; }
        bool HealerWalkActive() const { return healerWalk; }

        bool CanRetryHealer(std::time_t now) const { return now >= healerRetryAt; }
        static constexpr std::time_t HealerRetrySeconds = 10;
        // GRAVEYARD_SAFETY_FIX_20261115: a safe in-range reclaim may recover
        // after an unsafe healer rejection without restarting corpse movement.
        bool CanReclaimAfterUnsafeHealer(std::time_t now) const
        {
            return healerLandingUnsafe && !CanRetryHealer(now);
        }
        bool IsCorpseFallbackActive() const { return corpseFallback == CorpseFallback::Active; }
        bool NeedsHealerAfterCorpseFailure() const
        {
            return corpseMoveFailures >= 2 || corpseFallback == CorpseFallback::Exhausted;
        }

        void NoteCorpseMove(bool moved, std::time_t now = 0)
        {
            if (moved)
            {
                corpseMoveFailures = 0;
                // An accepted corpse move, including a detour, keeps this run.
                // The 30 second clock only expires when movement is not accepted
                // and the ghost is also not getting closer.
                if (now != 0)
                    lastCorpseProgress = now;
            }
            else if (corpseMoveFailures < 2)
                ++corpseMoveFailures;

            if (IsCorpseFallbackActive() && corpseMoveFailures >= 2)
                corpseFallback = CorpseFallback::Exhausted;
        }

        // atCorpse keeps a ghost who is already in reclaim range on the corpse.
        // The 30 second clock only runs while the walk is not getting closer.
        bool ContinueCorpseFallback(float distance, std::time_t now, bool atCorpse = false)
        {
            if (IsSpiritHealerCommitted() || corpseFallback == CorpseFallback::Exhausted)
                return false;

            if (atCorpse || bestCorpseDistance < 0.0f || distance <= bestCorpseDistance - 2.0f)
            {
                bestCorpseDistance = distance;
                lastCorpseProgress = now;
            }
            if (lastCorpseProgress == 0)
                lastCorpseProgress = now;
            if (now - lastCorpseProgress < 30)
                return true;

            corpseFallback = CorpseFallback::Exhausted;
            return false;
        }

        std::uint32_t GetClusterCount() const { return clusterCount; }

        // DEATH_LOOP_CORPSE_GIVEUP_20261030: deaths at the spot of the latest
        // death (cluster count, or the zone's count for a death inside an
        // active zone). Set by OnDeath only; 0 before the first death.
        std::uint32_t GetSpotDeaths() const { return spotDeaths; }

        // DEATH_LOOP_GIVEUP_AVOID_20261030: the bot gives its corpse run up at
        // this spot (ShouldGiveUpCorpseRun, checked by the caller): the travel
        // destination it was heading for is avoided for avoidSeconds, the same
        // way a zone avoids it, before a zone exists. Returns whether the
        // spot reached the give-up count (the caller then drops the target).
        bool AvoidGiveUpDestination(const void* destination, std::time_t now, const DeathLoopConfig& cfg)
        {
            if (!cfg.enabled || !cfg.corpseGiveUpDeaths || spotDeaths < cfg.corpseGiveUpDeaths)
                return false;
            AvoidDestination(destination, now + cfg.avoidSeconds);
            return true;
        }

        // DEATH_LOOP_GIVEUP_AVOID_20261030: any destination still avoided.
        bool HasAvoidedDestination(std::time_t now) const
        {
            for (auto const& entry : avoided)
                if (entry.destination && entry.until > now)
                    return true;
            return false;
        }

    private:
        struct AvoidedDestination
        {
            const void* destination = nullptr;
            std::time_t until = 0;
        };

        DeathZone* MutableZoneAt(std::uint32_t mapId, float x, float y, std::time_t now, float radius)
        {
            return const_cast<DeathZone*>(ZoneAt(mapId, x, y, now, radius));
        }

        DeathZone& OldestZoneSlot()
        {
            DeathZone* oldest = &zones[0];
            for (DeathZone& zone : zones)
                if (zone.until < oldest->until)
                    oldest = &zone;
            return *oldest;
        }

        void AvoidDestination(const void* destination, std::time_t until)
        {
            if (!destination)
                return;

            AvoidedDestination* slot = &avoided[0];
            for (AvoidedDestination& entry : avoided)
            {
                if (entry.destination == destination)
                {
                    slot = &entry;
                    break;
                }

                if (entry.until < slot->until)
                    slot = &entry;
            }

            slot->destination = destination;
            slot->until = until;
        }

        std::uint32_t clusterMap = 0;
        float clusterX = 0.0f;
        float clusterY = 0.0f;
        std::uint32_t clusterCount = 0;
        std::time_t clusterLast = 0;

        std::array<DeathZone, MAX_ZONES> zones{};
        std::array<AvoidedDestination, MAX_DESTINATIONS> avoided{};

        bool spiritHealerCommitted = false;
        enum class CorpseFallback { Available, Active, Exhausted };

        void ResetRecovery(std::uint32_t corpse, std::time_t released)
        {
            recoveryCorpse = corpse;
            recoveryRelease = released;
            healerRetryAt = 0;
            healerLandingUnsafe = false;
            healerWalk = false;
            corpseFallback = CorpseFallback::Available;
            corpseRetryWasReady = false;
            corpseMoveFailures = 0;
            bestCorpseDistance = -1.0f;
            lastCorpseProgress = 0;
        }

        std::uint32_t recoveryCorpse = 0;
        std::time_t recoveryRelease = 0;
        std::time_t healerRetryAt = 0;
        bool healerLandingUnsafe = false;
        bool healerWalk = false;
        CorpseFallback corpseFallback = CorpseFallback::Available;
        bool corpseRetryWasReady = false;
        std::uint8_t corpseMoveFailures = 0;
        float bestCorpseDistance = -1.0f;
        std::time_t lastCorpseProgress = 0;
        std::uint32_t spotDeaths = 0; // DEATH_LOOP_CORPSE_GIVEUP_20261030
    };
}
