#pragma once

// ENV_HAZARD_ENDPOINT_20261020: pure end point selection geometry.
//
// No game headers on purpose: this file is the whole decision logic and is
// unit tested stand-alone (campfire/test/env_hazard_test.cpp). The game glue
// (trap cache, grid search, per-bot cache) lives in EnvHazardEndpoint.h.
//
// Model: every hazard is a circle (x, y, z, reach). reach already contains
// the trap activation radius, the spell radius and the object sizes. A point
// is safe when its 2d distance to every hazard is at least reach + margin.
// Hazards more than (reach + kZSlack) above/below the point are ignored
// (other floor / bridge / cliff).
//
// Selection is fully deterministic for the same inputs, so re-running it can
// never flip between two answers (no random rolls, fixed candidate order).

#include <cmath>
#include <cstdint>
#include <cstddef>
#include <ctime>
#include <vector>

namespace ai
{
namespace env_hazard
{
    struct Circle { float x, y, z, reach; };
    struct Point  { float x, y, z; };

    enum class Pick : uint8_t
    {
        NoHazard = 0,   // nothing dangerous near: original point, untouched
        Original,       // hazards near, but the original point is safe
        Rotated,        // same stable offset, angle + k*45 deg (or 2nd ring)
        PushedOut,      // pushed out along hazard -> point, inside range
        LeastDanger,    // nothing safe in range: best clearance candidate
        KeptOriginal    // nothing better than the original in range
    };

    struct Result
    {
        Point p;
        Pick how;
        int k;            // rotation step (Rotated) or candidate index
        float clearance;  // min(dist - reach - margin); >= 0 means safe
    };

    constexpr float kZSlack = 4.0f;
    constexpr float kPi = 3.14159265358979323846f;

    inline float Clearance(Point const& p, std::vector<Circle> const& hz, float margin)
    {
        float best = 1.0e9f;
        for (Circle const& c : hz)
        {
            if (std::fabs(p.z - c.z) > c.reach + kZSlack)
                continue;
            float const d = std::sqrt((p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y));
            float const cl = d - c.reach - margin;
            if (cl < best)
                best = cl;
        }
        return best;
    }

    inline float Dist2d(Point const& a, Point const& b)
    {
        return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
    }

    // center       : the thing the bot must stay near (NPC spawn / object / corpse)
    // original     : the end point the native code chose
    // ringAngle    : the native stable offset angle (radians)
    // ringRadius   : the native stable offset radius (yards from center)
    // maxFromCenter: hard limit, never leave this distance to center
    //                (interaction distance, corpse reclaim distance)
    // margin       : extra yards outside the hazard reach
    inline Result SelectSafePoint(Point const& center, Point const& original,
        float ringAngle, float ringRadius, float maxFromCenter,
        std::vector<Circle> const& hz, float margin)
    {
        if (hz.empty())
            return { original, Pick::NoHazard, 0, 1.0e9f };

        float const origCl = Clearance(original, hz, margin);
        if (origCl >= 0.0f)
            return { original, Pick::Original, 0, origCl };

        // Candidate list in a fixed order. Ring 1 keeps the native radius;
        // ring 2 (only if larger) uses the max allowed radius.
        static int const order[8] = { 0, 1, -1, 2, -2, 3, -3, 4 };
        float const step = kPi / 4.0f;
        float radii[2] = { ringRadius, maxFromCenter * 0.95f };
        int const nRadii = (radii[1] > radii[0] + 0.25f) ? 2 : 1;

        Result best = { original, Pick::KeptOriginal, 0, origCl };
        int idx = 0;
        for (int r = 0; r < nRadii; ++r)
        {
            if (radii[r] <= 0.05f)
                continue;
            for (int i = 0; i < 8; ++i, ++idx)
            {
                float const a = ringAngle + order[i] * step;
                Point const p = { center.x + std::cos(a) * radii[r],
                                  center.y + std::sin(a) * radii[r], center.z };
                float const cl = Clearance(p, hz, margin);
                if (cl >= 0.0f)
                    return { p, Pick::Rotated, r * 100 + order[i], cl };
                if (cl > best.clearance)
                    best = { p, Pick::LeastDanger, idx, cl };
            }
        }

        // Push the original point straight out of the hazards it violates
        // (largest violation first, a few passes), keep it inside range.
        Point p = original;
        for (int pass = 0; pass < 4; ++pass)
        {
            Circle const* worst = nullptr;
            float worstCl = 0.0f;
            for (Circle const& c : hz)
            {
                if (std::fabs(p.z - c.z) > c.reach + kZSlack)
                    continue;
                float const d = std::sqrt((p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y));
                float const cl = d - c.reach - margin;
                if (cl < worstCl) { worstCl = cl; worst = &c; }
            }
            if (!worst)
                break;
            float dx = p.x - worst->x, dy = p.y - worst->y;
            float d = std::sqrt(dx * dx + dy * dy);
            if (d < 0.01f)
            {
                // Exactly on the hazard: push away from the center direction.
                dx = center.x - worst->x; dy = center.y - worst->y;
                d = std::sqrt(dx * dx + dy * dy);
                if (d < 0.01f) { dx = std::cos(ringAngle); dy = std::sin(ringAngle); d = 1.0f; }
            }
            float const need = worst->reach + margin + 0.05f;
            p = { worst->x + dx / d * need, worst->y + dy / d * need, p.z };
        }
        float const pushedCl = Clearance(p, hz, margin);
        if (Dist2d(p, center) <= maxFromCenter)
        {
            if (pushedCl >= 0.0f)
                return { p, Pick::PushedOut, 0, pushedCl };
            if (pushedCl > best.clearance)
                best = { p, Pick::LeastDanger, -1, pushedCl };
        }
        return best;
    }

    // Per bot, per action: the last decision. Not re-evaluated while the
    // target key, target position (1 yd) and the native end point (0.5 yd)
    // stay the same, and at most once per kRefreshSeconds otherwise.
    struct EndpointCache
    {
        static constexpr std::time_t kRefreshSeconds = 300;

        bool valid = false;
        std::uint64_t key = 0;
        Point center = { 0, 0, 0 };
        Point native = { 0, 0, 0 };
        std::size_t memorySize = 0;
        std::time_t chosenAt = 0;
        Point chosen = { 0, 0, 0 };
        Pick how = Pick::NoHazard;

        bool Matches(std::uint64_t k, Point const& c, Point const& n, std::size_t mem, std::time_t now) const
        {
            return valid && key == k && memorySize == mem && now - chosenAt < kRefreshSeconds &&
                Dist2d(center, c) < 1.0f && std::fabs(center.z - c.z) < 2.0f && Dist2d(native, n) < 0.5f;
        }
    };

    // Hysteresis for a previously chosen point: keep it while it stays at
    // least half the margin outside every hazard. A fresh selection needs
    // the full margin, so a point never flips on a sub-margin change.
    inline bool StillAcceptable(Point const& p, std::vector<Circle> const& hz, float margin)
    {
        return Clearance(p, hz, margin * 0.5f) >= 0.0f;
    }
}
}
