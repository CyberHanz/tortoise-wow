#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <ctime>
#include <cmath>
#include <limits>

namespace ai
{
    // SPIRIT_HEALER_APPROACH_FIX_20261115: bounded, per-recovery approach
    // memory. Direct interaction always takes precedence over these retries.
    class SpiritHealerApproach
    {
    public:
        void BeginRecovery(std::uint32_t corpse, std::time_t released, std::uint64_t mapGeneration)
        {
            if (corpse == corpseId && released == releaseTime && mapGeneration == map)
                return;
            *this = SpiritHealerApproach{};
            corpseId = corpse;
            releaseTime = released;
            map = mapGeneration;
        }

        std::uint64_t Target() const { return target; }

        void Start(std::uint64_t healer, float distance, std::time_t now)
        {
            ResetAnchor();
            target = healer;
            bestDistance = distance;
            lastProgress = now;
        }

        bool Continue(float distance, bool moving, std::time_t now)
        {
            if (!target || !moving)
                return false;
            if (distance <= bestDistance - 1.0f)
            {
                bestDistance = distance;
                lastProgress = now;
            }
            return now - lastProgress < 30;
        }

        struct AnchorPosition
        {
            std::uint32_t map;
            float x, y, z;
            bool operator==(AnchorPosition const& other) const
            {
                return map == other.map && x == other.x && y == other.y && z == other.z;
            }
        };

        void ResetAnchor() { anchorActive = false; }

        // GHOST_HEALER_ANCHOR_PROGRESS_20261120: measure the remaining native
        // route as well as direct distance, so a real detour counts. A new
        // route alone is not movement. Only a new best plus actual displacement
        // can renew the budget; back-and-forth requests cannot renew it forever.
        bool AnchorProgress(AnchorPosition const& anchor, AnchorPosition const& position,
            float distance, float routeRemaining, bool waiting, std::time_t now)
        {
            if (waiting)
            {
                ResetAnchor();
                return true;
            }
            if (!anchorActive || !(anchor == anchorTarget) || position.map != anchorPosition.map)
            {
                anchorActive = true;
                anchorTarget = anchor;
                anchorPosition = position;
                anchorBest = distance;
                anchorRouteBest = routeRemaining;
                anchorLastProgress = now;
            }
            if (now < anchorLastProgress)
                anchorLastProgress = now;
            if (anchorRouteBest < 0.0f && routeRemaining >= 0.0f)
                anchorRouteBest = routeRemaining;
            float const dx = position.x - anchorPosition.x, dy = position.y - anchorPosition.y;
            float const dz = position.z - anchorPosition.z;
            bool const routeProgress = std::isfinite(routeRemaining) && routeRemaining >= 0.0f &&
                routeRemaining <= anchorRouteBest - 1.0f;
            if (dx * dx + dy * dy + dz * dz >= 1.0f &&
                (distance <= anchorBest - 1.0f || routeProgress))
            {
                anchorBest = std::min(anchorBest, distance);
                if (routeRemaining >= 0.0f)
                    anchorRouteBest = std::min(anchorRouteBest, routeRemaining);
                anchorPosition = position;
                anchorLastProgress = now;
            }
            if (now - anchorLastProgress < 30)
                return true;
            ResetAnchor();
            return false;
        }

        // Read the already planned path, never run another path search here.
        // Projection stays on ordinary same-map segments; transport/portal
        // edges contribute native distance but cannot be skipped by projection.
        template<class Position, class Path>
        static float RemainingRouteDistance(Position const& position, Path const& path, bool surfaceSwim)
        {
            float remaining = -1.0f, suffix = 0.0f;
            float closest = std::numeric_limits<float>::max();
            for (std::size_t i = path.size(); i-- > 0;)
            {
                auto const& a = path[i].point;
                if (a.getMapId() == position.getMapId())
                {
                    float dx = position.getX() - a.getX(), dy = position.getY() - a.getY();
                    float dz = position.getZ() - a.getZ();
                    if (surfaceSwim && dz > 0.0f)
                        dz = 0.0f;
                    float score = dx * dx + dy * dy + dz * dz;
                    float candidate = suffix;
                    if (i + 1 < path.size() && path[i].isWalkable() && path[i + 1].isWalkable() &&
                        path[i + 1].point.getMapId() == a.getMapId())
                    {
                        auto const& b = path[i + 1].point;
                        float const sx = b.getX() - a.getX(), sy = b.getY() - a.getY();
                        dz = position.getZ() - a.getZ();
                        if (surfaceSwim && a.getZ() <= position.getZ() && b.getZ() <= position.getZ())
                            dz = 0.0f;
                        float const sz = surfaceSwim && a.getZ() <= position.getZ() && b.getZ() <= position.getZ() ?
                            0.0f : b.getZ() - a.getZ();
                        float const lengthSq = sx * sx + sy * sy + sz * sz;
                        float const t = lengthSq > 0.0f ? std::max(0.0f, std::min(1.0f,
                            (dx * sx + dy * sy + dz * sz) / lengthSq)) : 0.0f;
                        dx -= t * sx; dy -= t * sy; dz -= t * sz;
                        score = dx * dx + dy * dy + dz * dz;
                        candidate = suffix - t * a.distance(b);
                    }
                    if (score <= closest)
                    {
                        closest = score;
                        remaining = candidate;
                    }
                }
                if (i)
                    suffix += path[i - 1].point.distance(a);
            }
            return std::isfinite(remaining) ? remaining : -1.0f;
        }

        bool CanApproach(std::uint64_t healer, std::time_t now) const
        {
            return std::none_of(rejected.begin(), rejected.end(), [&](Rejection const& entry)
            {
                return entry.healer == healer && now < entry.until;
            });
        }

        void Reject(std::uint64_t healer, std::time_t until)
        {
            auto slot = std::find_if(rejected.begin(), rejected.end(), [&](Rejection const& entry)
            {
                return entry.healer == healer;
            });
            if (slot == rejected.end())
                slot = std::min_element(rejected.begin(), rejected.end(), [](Rejection const& a, Rejection const& b)
                {
                    return a.until < b.until;
                });
            *slot = {healer, until};
            if (target == healer)
                target = 0;
        }

    private:
        struct Rejection
        {
            std::uint64_t healer = 0;
            std::time_t until = 0;
        };

        std::uint32_t corpseId = 0;
        std::time_t releaseTime = 0;
        std::uint64_t map = 0;
        std::uint64_t target = 0;
        float bestDistance = 0.0f;
        std::time_t lastProgress = 0;
        std::array<Rejection, 4> rejected{};
        bool anchorActive = false;
        AnchorPosition anchorTarget{}, anchorPosition{};
        float anchorRouteBest = -1.0f;
        std::time_t anchorLastProgress = 0;
        float anchorBest = 0.0f;
    };
}
