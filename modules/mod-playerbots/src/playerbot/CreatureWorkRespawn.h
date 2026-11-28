#pragma once

#include <array>
#include <cstdint>

// CREATURE_WORK_RESPAWN_FIX_20261115
namespace ai::creature_work
{
    constexpr std::uint32_t WaitMs = 30'000;
    constexpr std::uint32_t MinimumOpportunityMs = 10'000;

    inline bool Applies(bool ownTrip, bool autonomous, bool worldMap, bool creatureObjective)
    {
        return ownTrip && autonomous && worldMap && creatureObjective;
    }

    enum class Availability : std::uint8_t { Unknown, Free, Empty, Tapped, Unusable };

    struct Observation
    {
        Availability availability = Availability::Unknown;
        std::uint32_t since = 0;
        std::uint32_t waitSince = 0;

        bool NeedsPresenceQuery(bool hasFree) const
        {
            return !hasFree && (availability == Availability::Unknown || availability == Availability::Free);
        }

        void Observe(Availability next, std::uint32_t now)
        {
            if (next != availability)
            {
                if (availability == Availability::Unknown || availability == Availability::Free)
                    waitSince = now;
                availability = next;
                since = now;
            }
        }

        bool Waiting(std::uint32_t now) const { return now - waitSince < WaitMs; }
        bool Failed(std::uint32_t now) const
        {
            return (availability == Availability::Free && now - since >= MinimumOpportunityMs) ||
                ((availability == Availability::Unusable || availability == Availability::Tapped) && now - since >= WaitMs);
        }
    };

    struct Point
    {
        std::uint32_t map = 0;
        std::uint32_t spawn = 0;
        std::uint32_t worldPartition = 0;

        bool operator==(Point other) const
        {
            return map == other.map && spawn == other.spawn && worldPartition == other.worldPartition;
        }
    };

    struct PointRank
    {
        std::uint32_t exhaustedAge = 0;
        float distance = 0;
        std::uint32_t tie = 0;
    };

    inline bool Prefer(PointRank candidate, PointRank current)
    {
        if (bool(candidate.exhaustedAge) != bool(current.exhaustedAge))
            return !candidate.exhaustedAge;
        if (candidate.exhaustedAge != current.exhaustedAge)
            return candidate.exhaustedAge > current.exhaustedAge;
        if (candidate.distance != current.distance)
            return candidate.distance < current.distance;
        return candidate.tie < current.tie;
    }

    template<class RankedPoints, class IsUsable>
    auto FirstUsablePoint(RankedPoints const& ranked, IsUsable usable) -> decltype(ranked.front().first)
    {
        for (auto const& candidate : ranked)
            if (usable(candidate.first))
                return candidate.first;
        return nullptr;
    }

    struct Memory
    {
        std::array<Point, 4> points{};
        std::array<std::uint32_t, 4> observed{};

        bool HasRecent(std::uint32_t now) const
        {
            for (std::size_t i = 0; i < points.size(); ++i)
                if (points[i].spawn && now - observed[i] < WaitMs * 3)
                    return true;
            return false;
        }

        std::uint32_t Age(Point point, std::uint32_t now) const
        {
            for (std::size_t i = 0; point.spawn && i < points.size(); ++i)
                if (points[i] == point)
                {
                    auto const age = now - observed[i];
                    return age < WaitMs * 3 ? age + 1 : 0;
                }
            return 0;
        }

        void Forget(Point point)
        {
            for (auto& stored : points)
                if (stored == point)
                    stored = {};
        }

        void Remember(Point point, std::uint32_t now)
        {
            if (!point.spawn)
                return;
            Forget(point);
            std::size_t slot = 0;
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                if (!points[i].spawn)
                {
                    slot = i;
                    break;
                }
                if (now - observed[i] > now - observed[slot])
                    slot = i;
            }
            points[slot] = point;
            observed[slot] = now;
        }
    };

    static_assert(sizeof(Memory) == 64);

    inline std::uint32_t Tie(std::uint32_t spawn, std::uint32_t bot)
    {
        std::uint32_t mixed = spawn ^ bot;
        mixed ^= mixed >> 16;
        mixed *= 0x7feb352dU;
        return mixed ^ (mixed >> 15);
    }
}
