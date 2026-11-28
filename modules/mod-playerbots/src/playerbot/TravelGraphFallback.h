#pragma once

#include <cstdint>
#include <cmath>
#include <string>
#include <cstddef>

// TRAVEL_GRAPH_FALLBACK_M1_20261025
// Pure rules for partial walks and organic-only travel nodes. No server types:
// callers pass what they already know, so this is testable on its own.
//
// 1. Travel nodes carrying the historical ORGANIC_NODE_TAG are available
//    to synthetic bots, including the walking connections to gossip nodes.
// 2. When getFullPath finds no node route on the same map, a bot may
//    walk the navmesh start path it already computed (no extra pathfinding),
//    if that path really gets it closer. A per-bot progress memory refuses the
//    fallback for a cooldown when it stops making progress.

namespace ai
{
namespace travel_fallback
{
    // Suffix used in ai_playerbot_travelnode.name for walk-only nodes that are
    // generated for organic TESTBOTs (see the Blackstone Island SQL).
    inline char const* OrganicNodeTag() { return "(organic walk)"; }

    inline bool IsOrganicOnlyNodeName(std::string const& name)
    {
        std::string const tag = OrganicNodeTag();
        return name.size() >= tag.size() && name.compare(name.size() - tag.size(), tag.size(), tag) == 0;
    }

    // Only up to this straight distance; further than that a node route is required.
    constexpr float kMaxFallbackDistance = 1000.0f;
    // The partial path must bring the bot at least this much closer.
    constexpr float kMinProgress = 20.0f;
    // Cooldown after the fallback stalled (ms).
    constexpr std::uint32_t kCooldownMs = 10000;

    // Decide whether the computed start path may stand in for an empty route.
    // progress = startDistance - remainingDistance of the path end.
    inline bool ShouldUsePartialPath(bool eligibleBot, bool sameMap, float totalDistance, float progress, std::size_t pathPoints)
    {
        if (!eligibleBot || !sameMap)
            return false;
        if (totalDistance > kMaxFallbackDistance)
            return false;
        if (pathPoints < 2)
            return false;
        return progress >= kMinProgress;
    }

    // A walk fallback that stops getting the bot closer is refused for a while,
    // so a bot stuck at the end of the navmesh does not retry it every check.
    constexpr float kMinGain = 5.0f;            // yards of real progress
    constexpr std::uint32_t kStallMs = 30000;   // no gain for this long -> cooldown

    // Target key: 10-yard XY cells and 3-yard vertical bands.
    inline std::uint64_t TargetKey(std::uint32_t mapId, float x, float y, float z = 0.f)
    {
        auto cell = [](float v) { return std::uint64_t(std::uint32_t(std::int32_t(v >= 0.0f ? v / 10.0f : v / 10.0f - 1.0f)) & 0xFFFFFu); };
        auto const layer = std::uint64_t(std::uint32_t(std::int32_t(std::floor(z / 3.f))) & 0xFFFu);
        return (layer << 52) | (std::uint64_t(mapId & 0xFFFu) << 40) | (cell(x) << 20) | cell(y);
    }

    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A3: one target per AI owner.
    // There is no shared cache or eviction across bots.
    class ProgressState
    {
    public:
        bool Allow(std::uint64_t target, float remaining, std::uint32_t nowMs)
        {
            stalled = false; // UNREACHABLE_DEST_MEMORY_20261127
            if (!initialized || currentTarget != target)
            {
                initialized = true;
                currentTarget = target;
                bestRemaining = remaining;
                since = nowMs;
                blockedUntil = nowMs;
                return true;
            }
            if (std::int32_t(nowMs - blockedUntil) < 0)
                return false;
            if (remaining <= bestRemaining - kMinGain)
            {
                bestRemaining = remaining;
                since = nowMs;
                return true;
            }
            if (std::uint32_t(nowMs - since) > kStallMs)
            {
                blockedUntil = nowMs + kCooldownMs;
                since = blockedUntil;
                bestRemaining = remaining;
                stalled = true; // UNREACHABLE_DEST_MEMORY_20261127
                return false;
            }
            return true;
        }

        // UNREACHABLE_DEST_MEMORY_20261127: the last Allow() refused because the
        // walk stopped getting closer (not merely because a cooldown runs).
        bool LastCallStalled() const { return stalled; }

    private:
        std::uint64_t currentTarget = 0;
        float bestRemaining = 0.f;
        std::uint32_t since = 0;
        std::uint32_t blockedUntil = 0;
        bool initialized = false;
        bool stalled = false;
    };

    // UNREACHABLE_DEST_MEMORY_20261127: a goal still this far from where the
    // path ends (or from the bot) counts as not reached. Closer goals (an NPC
    // behind a counter, a few yards up a ledge) are interaction-reachable and
    // never become evidence.
    inline bool IsDeadEndGoalDistance(float goalDistance, float reachDistance)
    {
        return goalDistance == goalDistance && goalDistance > reachDistance;
    }

    // UNREACHABLE_DEST_MEMORY_20261127
    // Per-bot memory of destinations that the bot's own movement proved it
    // cannot reach from where it was: the computed path ended on the bot (or
    // the partial walk stopped gaining) while the goal was still far away.
    // Repeated dead ends towards the same goal, spread over some time, mark
    // that goal unreachable for a while. Movement then no longer walks a
    // partial path towards it, and the rpg / travel choice skips it, so a bot
    // is not drawn back to the end of the navmesh below an unreachable spot.
    // A complete path to the goal is still used (see MovementAction::MoveTo2).
    // One owner (the bot's own AI update); no locking.
    class UnreachableMemory
    {
    public:
        static constexpr std::size_t kSlots = 8;
        static constexpr float kMatchRadius = 15.0f;          // same goal: within this 3D distance
        static constexpr std::uint32_t kConfirmEvents = 3;    // dead ends needed ...
        static constexpr std::uint32_t kConfirmSpanMs = 20000; // ... spread over at least this long
        static constexpr std::uint32_t kPendingResetMs = 120000; // pending evidence older than this is dropped
        static constexpr std::uint32_t kForgetMs = 30 * 60 * 1000; // how long a goal stays unreachable

        // One dead end towards (mapId, x, y, z). Returns true when this
        // confirmed the goal as unreachable.
        bool NoteDeadEnd(std::uint32_t mapId, float x, float y, float z, std::uint32_t nowMs)
        {
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
                return false;

            if (pending.count && (!Same(pending.goal, mapId, x, y, z) ||
                std::uint32_t(nowMs - pending.lastMs) > kPendingResetMs))
                pending = Pending();

            if (!pending.count)
            {
                pending.goal = Goal{ mapId, x, y, z, 0 };
                pending.firstMs = nowMs;
            }
            pending.lastMs = nowMs;
            if (pending.count < kConfirmEvents)
                ++pending.count;

            if (pending.count < kConfirmEvents || std::uint32_t(nowMs - pending.firstMs) < kConfirmSpanMs)
                return false;

            Goal confirmed = pending.goal;
            confirmed.untilMs = nowMs + kForgetMs;
            if (!confirmed.untilMs)
                confirmed.untilMs = 1;
            pending = Pending();

            // Refresh a slot for the same goal, else take a free/expired slot,
            // else the one that expires first.
            std::size_t pick = kSlots;
            for (std::size_t i = 0; i < kSlots; ++i)
                if (slots[i].untilMs && Same(slots[i], mapId, x, y, z))
                {
                    pick = i;
                    break;
                }
            if (pick == kSlots)
                for (std::size_t i = 0; i < kSlots; ++i)
                    if (!slots[i].untilMs || std::int32_t(slots[i].untilMs - nowMs) <= 0)
                    {
                        pick = i;
                        break;
                    }
            if (pick == kSlots)
            {
                pick = 0;
                for (std::size_t i = 1; i < kSlots; ++i)
                    if (std::int32_t(slots[i].untilMs - slots[pick].untilMs) < 0)
                        pick = i;
            }
            slots[pick] = confirmed;
            return true;
        }

        bool IsUnreachable(std::uint32_t mapId, float x, float y, float z, std::uint32_t nowMs) const
        {
            for (Goal const& slot : slots)
                if (slot.untilMs && std::int32_t(slot.untilMs - nowMs) > 0 && Same(slot, mapId, x, y, z))
                    return true;
            return false;
        }

        // The bot got near the goal after all: drop it (and pending evidence).
        void Forget(std::uint32_t mapId, float x, float y, float z)
        {
            for (Goal& slot : slots)
                if (slot.untilMs && Same(slot, mapId, x, y, z))
                    slot = Goal();
            if (pending.count && Same(pending.goal, mapId, x, y, z))
                pending = Pending();
        }

        bool Empty(std::uint32_t nowMs) const
        {
            for (Goal const& slot : slots)
                if (slot.untilMs && std::int32_t(slot.untilMs - nowMs) > 0)
                    return false;
            return true;
        }

    private:
        struct Goal
        {
            std::uint32_t mapId = 0;
            float x = 0.f, y = 0.f, z = 0.f;
            std::uint32_t untilMs = 0; // 0 = free
        };
        struct Pending
        {
            Goal goal;
            std::uint32_t count = 0;
            std::uint32_t firstMs = 0;
            std::uint32_t lastMs = 0;
        };

        static bool Same(Goal const& goal, std::uint32_t mapId, float x, float y, float z)
        {
            if (goal.mapId != mapId)
                return false;
            float const dx = goal.x - x, dy = goal.y - y, dz = goal.z - z;
            return dx * dx + dy * dy + dz * dz <= kMatchRadius * kMatchRadius;
        }

        Goal slots[kSlots];
        Pending pending;
    };
}
}
