#pragma once

// LOCAL_PULL_SAFETY_20261123: bounded arithmetic shared by target choice and
// route clipping. Live objects and native aggro/assist predicates stay in the
// adapter; no spatial query, path search, persistent state or shared writes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace ai { namespace local_pull {
constexpr std::size_t MaxCandidates = 8;
constexpr std::size_t MaxMobs = 64;
constexpr std::size_t MaxSegments = 4;
constexpr float Clearance = 2.0f;

struct Point { float x, y, z; };
inline float DistanceSq(Point a, Point b)
{
    return (a.x-b.x)*(a.x-b.x) + (a.y-b.y)*(a.y-b.y) + (a.z-b.z)*(a.z-b.z);
}

// First intersection of a walked segment with an aggro sphere. An actor
// already inside may leave monotonically; crossing the centre is not egress.
inline float Entry(Point a, Point b, Point centre, float radius)
{
    Point const d{b.x-a.x, b.y-a.y, b.z-a.z};
    Point const v{a.x-centre.x, a.y-centre.y, a.z-centre.z};
    float const lengthSq = DistanceSq(a, b);
    float const dot = v.x*d.x + v.y*d.y + v.z*d.z;
    float const c = DistanceSq(a, centre) - radius*radius;
    if (c < 0.0f)
        return dot >= 0.0f && DistanceSq(b, centre) > DistanceSq(a, centre) ? 1.0f : 0.0f;
    if (lengthSq < 0.0001f)
        return 1.0f;
    float const discriminant = dot*dot - lengthSq*c;
    if (discriminant <= 0.0f)
        return 1.0f;
    float const t = (-dot - std::sqrt(discriminant)) / lengthSq;
    return t >= 0.0f && t < 1.0f ? t : 1.0f;
}

struct Risk
{
    std::uint32_t adds = 0;
    bool complete = false;
    bool avoided = false;
    bool Allowed(std::uint32_t limit) const { return complete && !avoided && adds <= limit; }
};

// Keep the nearest bounded set within the existing objective-priority tiers.
// Unassessed candidates never become a fallback after the budget is spent.
template<class T> class Candidates
{
public:
    struct Candidate { T target{}; unsigned priority = 0; float distance = 0; };
    void Add(T target, unsigned priority, float distance)
    {
        Candidate next{target, priority, distance};
        std::size_t i = 0;
        while (i < size && (entries[i].priority > priority ||
            (entries[i].priority == priority && entries[i].distance <= distance)))
            ++i;
        if (i == MaxCandidates)
            return;
        for (std::size_t j = std::min(size, MaxCandidates-1); j > i; --j)
            entries[j] = entries[j-1];
        entries[i] = next;
        size = std::min(size+1, MaxCandidates);
    }
    template<class Assess, class Accept> T Select(Assess assess, Accept accept) const
    {
        T best{};
        unsigned priority = 0;
        std::uint32_t adds = 0;
        for (std::size_t i = 0; i < size; ++i)
        {
            Candidate const& candidate = entries[i];
            if (best && candidate.priority < priority)
                break;
            Risk const risk = assess(candidate.target);
            if (!accept(candidate.target, risk))
                continue;
            if (!best || risk.adds < adds)
            {
                best = candidate.target;
                priority = candidate.priority;
                adds = risk.adds;
            }
        }
        return best;
    }
private:
    std::array<Candidate, MaxCandidates> entries{};
    std::size_t size = 0;
};
} }
