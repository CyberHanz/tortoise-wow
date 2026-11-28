#pragma once
// TRAVEL_PROGRESS_20261122 (tmp/IMPL_TRAVEL_PROGRESS_20261122.md).
// A TRAVEL budget (2 x straight-line run time + MaxWaitForMove, set once when
// TRAVEL starts) that runs out while the bot is still demonstrably on its way
// is extended instead of dropping the destination. Pure rules, standalone:
//  - progress = the best straight-line distance improved by MinCloserYards
//    since the current budget started, OR the bot moved MinMovedYards along
//    its way (sum of the 5 s CheckStatus samples, so a route that bends away
//    from the target still counts); a map change counts as moved.
//  - samples in combat, dead or on a taxi/transport only move the baseline
//    (no credit; the existing travel pause already credits combat time).
//  - at most MaxExtensions per destination (reset only at arrival / a new
//    destination), each ExtensionMs (remaining straight-line run time x 2 +
//    MaxWaitForMove, at least MinExtensionMs). No path search, no timers.
//  - real standstill (no closer, no movement) or a failed route (move retry
//    cap) expires exactly as before, so the stalled-trip recovery stays.
#include <cmath>
#include <cstdint>

namespace ai
{
namespace travel_progress
{
    static constexpr float MinCloserYards = 15.0f;
    static constexpr float MinMovedYards = 40.0f;
    static constexpr float MaxSampleYards = 120.0f; // one sample, caps a blink / hearth / port
    static constexpr uint32_t MinExtensionMs = 20000;
    static constexpr uint32_t MaxExtensionMs = 300000;

    struct Tracker
    {
        bool hasLast = false;
        uint32_t lastMap = 0;
        float lastX = 0.f, lastY = 0.f, lastZ = 0.f;
        float best = -1.f;          // best straight-line distance this budget
        float bestAtBudget = -1.f;  // best when this budget began
        float moved = 0.f;          // yards moved since this budget began
        uint32_t extensions = 0;    // per destination

        // A new destination (or arrival): everything starts over.
        void Reset()
        {
            *this = Tracker();
        }

        // TRAVEL (re)starts or a budget was extended: new baseline, the
        // extension count stays.
        void NewBudget(uint32_t map, float x, float y, float z, float distance)
        {
            hasLast = true; lastMap = map; lastX = x; lastY = y; lastZ = z;
            best = distance; bestAtBudget = distance; moved = 0.f;
        }

        // credit: false in combat, dead, taxi or transport (baseline only).
        void Sample(uint32_t map, float x, float y, float z, float distance, bool credit)
        {
            if (!hasLast)
            {
                NewBudget(map, x, y, z, distance);
                return;
            }
            if (credit)
            {
                if (map != lastMap)
                    moved += MinMovedYards;
                else
                {
                    float const dx = x - lastX, dy = y - lastY, dz = z - lastZ;
                    float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (d > MaxSampleYards)
                        d = MaxSampleYards;
                    moved += d;
                }
                if (map == lastMap && distance >= 0.f && (best < 0.f || distance < best))
                    best = distance;
            }
            lastMap = map; lastX = x; lastY = y; lastZ = z;
        }

        bool MadeProgress() const
        {
            bool const closer = bestAtBudget >= 0.f && best >= 0.f && bestAtBudget - best >= MinCloserYards;
            return closer || moved >= MinMovedYards;
        }
    };

    // The TRAVEL clock ran out outside the arrival limit (close-extend and
    // arrival already decided by ExpiredTravelOnTimer).
    inline bool ExtendOnProgress(Tracker const& t, uint32_t maxExtensions, bool moveRetryMaxed)
    {
        return maxExtensions > 0 && !moveRetryMaxed && t.extensions < maxExtensions && t.MadeProgress();
    }

    inline uint32_t ExtensionMs(float remaining, float runSpeed, uint32_t maxWaitForMove)
    {
        double ms = maxWaitForMove;
        if (runSpeed > 0.f && remaining > 0.f)
            ms += 2000.0 * remaining / runSpeed;
        if (ms < MinExtensionMs)
            ms = MinExtensionMs;
        if (ms > MaxExtensionMs)
            ms = MaxExtensionMs;
        return uint32_t(ms);
    }
}
}
