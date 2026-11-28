// TRAVEL_PROGRESS_20261122 (tmp/IMPL_TRAVEL_PROGRESS_20261122.md).
// Standalone contract for TravelProgress.h plus a model of one TRAVEL trip:
// budget = 2 x straight-line run time + MaxWaitForMove (TravelTarget::SetStatus),
// CheckStatus samples every `cadence` s, the bot covers `factor` x run speed
// along a route of `routeFactor` x the straight line.
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/TravelProgressTest.cpp -o TravelProgressTest
#include "playerbot/TravelProgress.h"

#include <cmath>
#include <cstdio>
#include <functional>

using namespace ai::travel_progress;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static constexpr float RunSpeed = 7.0f;
static constexpr uint32_t MaxWait = 3000;

struct Result { bool arrived = false; bool expired = false; float distAtEnd = 0; uint32_t extensions = 0; double seconds = 0; };

// position(t) gives (x, y) of the bot after t seconds; target at (0, 0).
// inCombat(t): no credit. maxExt 0 = old behaviour.
static Result Trip(std::function<void(double, float&, float&)> position, std::function<bool(double)> inCombat,
    double cadence, uint32_t maxExt, bool moveRetryMaxed = false, double limitSeconds = 3600)
{
    Result r;
    Tracker t;
    float x, y;
    position(0, x, y);
    float d = std::sqrt(x * x + y * y);
    t.NewBudget(0, x, y, 0, d);
    double budget = (2000.0 * d / RunSpeed + MaxWait) / 1000.0, start = 0;
    for (double now = cadence; now < limitSeconds; now += cadence)
    {
        position(now, x, y);
        d = std::sqrt(x * x + y * y);
        t.Sample(0, x, y, 0, d, !inCombat(now));
        if (d <= 5.0f) { r.arrived = true; r.distAtEnd = d; r.seconds = now; break; }
        if (now - start >= budget)
        {
            if (ExtendOnProgress(t, maxExt, moveRetryMaxed))
            {
                ++t.extensions;
                budget = ExtensionMs(d, RunSpeed, MaxWait) / 1000.0;
                start = now;
                t.NewBudget(0, x, y, 0, d);
                continue;
            }
            r.expired = true; r.distAtEnd = d; r.seconds = now; break;
        }
    }
    r.extensions = t.extensions;
    return r;
}

// straight walk toward the target from (startDist, 0) at factor x run speed
static std::function<void(double, float&, float&)> Straight(float startDist, double factor)
{
    return [=](double t, float& x, float& y) { x = std::max(0.0, startDist - RunSpeed * factor * t); y = 0; };
}
static bool NoCombat(double) { return false; }

int main()
{
    // ---- Tracker basics ------------------------------------------------------
    {
        Tracker t;
        t.NewBudget(0, 100, 0, 0, 100);
        CHECK(!t.MadeProgress());
        t.Sample(0, 90, 0, 0, 90, true);
        CHECK(!t.MadeProgress());                       // 10 yd: below both limits
        t.Sample(0, 80, 0, 0, 80, true);
        CHECK(t.MadeProgress());                        // 20 closer
        t.NewBudget(0, 80, 0, 0, 80);
        CHECK(!t.MadeProgress());
        // moving away along a detour: farther, but moved
        t.Sample(0, 80, 25, 0, 83.8f, true);
        t.Sample(0, 80, 50, 0, 94.3f, true);
        CHECK(t.MadeProgress() && t.best >= 80.0f);
        // no credit in combat / dead / taxi
        Tracker c; c.NewBudget(0, 100, 0, 0, 100);
        c.Sample(0, 50, 0, 0, 50, false);
        CHECK(!c.MadeProgress() && c.lastX == 50.0f);
        // a blink / hearth is capped; a map change counts as moved
        Tracker b; b.NewBudget(0, 0, 0, 0, 1000);
        b.Sample(0, 5000, 0, 0, 1000, true);
        CHECK(b.moved == MaxSampleYards);
        Tracker m; m.NewBudget(0, 0, 0, 0, -1);
        m.Sample(1, 0, 0, 0, -1, true);
        CHECK(m.MadeProgress());
        // first sample without a baseline only sets it
        Tracker f; f.Sample(0, 1, 2, 3, 50, true);
        CHECK(f.hasLast && !f.MadeProgress());
        // reset clears extensions
        f.extensions = 3; f.Reset();
        CHECK(f.extensions == 0 && !f.hasLast);
    }
    // ---- rules ---------------------------------------------------------------
    {
        Tracker t; t.NewBudget(0, 0, 0, 0, 100); t.Sample(0, 0, 0, 0, 50, true);
        CHECK(ExtendOnProgress(t, 6, false));
        CHECK(!ExtendOnProgress(t, 0, false));           // off
        CHECK(!ExtendOnProgress(t, 6, true));            // failed route
        t.extensions = 6;
        CHECK(!ExtendOnProgress(t, 6, false));           // cap
        CHECK(ExtensionMs(0, RunSpeed, MaxWait) == MinExtensionMs);
        CHECK(ExtensionMs(70, RunSpeed, MaxWait) == 23000);
        CHECK(ExtensionMs(100000, RunSpeed, MaxWait) == MaxExtensionMs);
        CHECK(ExtensionMs(70, 0.0f, MaxWait) == MinExtensionMs);
    }

    // ---- 1. valid progress while the TRAVEL clock runs out (the 327 yd case) ----
    // A bot that covers ~40 % of run speed (stops, hibernated updates, route
    // longer than the straight line) used to expire at ~70 yd.
    {
        Result before = Trip(Straight(327, 0.4), NoCombat, 5.0, 0);
        Result after = Trip(Straight(327, 0.4), NoCombat, 5.0, 6);
        std::printf("327 yd at 40%%: before expired=%d at %.0f yd after %.0f s | after arrived=%d ext=%u after %.0f s\n",
            before.expired, before.distAtEnd, before.seconds, after.arrived, after.extensions, after.seconds);
        CHECK(before.expired && before.distAtEnd > 40.0f);
        CHECK(after.arrived && after.extensions >= 1 && after.extensions <= 6);
    }
    // ---- 2. route that first moves away from the destination --------------------
    {
        // 60 s detour sideways (distance grows), then straight in
        auto detour = [](double t, float& x, float& y) {
            if (t < 60) { x = 200; y = float(RunSpeed * 0.8 * t); }
            else { float const y0 = float(RunSpeed * 0.8 * 60); float const k = float(std::max(0.0, 1.0 - RunSpeed * 0.8 * (t - 60) / std::sqrt(200.0 * 200.0 + y0 * y0)));
                   x = 200 * k; y = y0 * k; } };
        Result before = Trip(detour, NoCombat, 5.0, 0);
        Result after = Trip(detour, NoCombat, 5.0, 6);
        CHECK(before.expired);
        CHECK(after.arrived);
    }
    // ---- 3. real standstill --------------------------------------------------------
    {
        auto stuck = [](double, float& x, float& y) { x = 150; y = 0; };
        Result r = Trip(stuck, NoCombat, 5.0, 6);
        CHECK(r.expired && r.extensions == 0);
        // moves 30 yd, then stands: one extension at most, then expires
        auto stops = [](double t, float& x, float& y) { x = float(150 - std::min(30.0, RunSpeed * t)); y = 0; };
        Result s = Trip(stops, NoCombat, 5.0, 6);
        CHECK(s.expired && s.extensions <= 1);
    }
    // ---- 4. maximum: walking in circles never arrives, stops after the cap ---------
    {
        auto circle = [](double t, float& x, float& y) { x = float(300 + 20 * std::cos(t / 3)); y = float(20 * std::sin(t / 3)); };
        Result r = Trip(circle, NoCombat, 5.0, 6);
        CHECK(r.expired && r.extensions == 6);
        CHECK(r.seconds < 900);                            // bounded
        Result m = Trip(Straight(327, 0.4), NoCombat, 5.0, 6, true); // failed route
        CHECK(m.expired && m.extensions == 0);
    }
    // ---- 5. combat interruption -------------------------------------------------------
    {
        // fights in place 40-100 s (no credit), then walks on
        auto pos = [](double t, float& x, float& y) {
            double walked = t < 40 ? t : (t < 100 ? 40 : t - 60);
            x = float(std::max(0.0, 327 - RunSpeed * 0.6 * walked)); y = 0; };
        auto fight = [](double t) { return t >= 40 && t < 100; };
        Result r = Trip(pos, fight, 5.0, 6);
        CHECK(r.arrived);
        // a fight that only moves around in combat earns nothing
        auto dance = [](double t, float& x, float& y) { x = float(300 + 10 * std::cos(t)); y = float(10 * std::sin(t)); };
        Result d = Trip(dance, [](double) { return true; }, 5.0, 6);
        CHECK(d.expired && d.extensions == 0);
    }
    // ---- 6. hibernated cadence (one sample per ~14.5 s) --------------------------------
    {
        Result r = Trip(Straight(327, 0.4), NoCombat, 14.5, 6);
        CHECK(r.arrived);
        Result lng = Trip(Straight(1500, 0.45), NoCombat, 14.5, 6); // long inter-zone walk
        std::printf("1500 yd at 45%%, hibernated: arrived=%d ext=%u %.0f s\n", lng.arrived, lng.extensions, lng.seconds);
        CHECK(lng.arrived && lng.extensions <= 6);
    }
    // ---- 7. a normal-speed trip needs no extension --------------------------------------
    {
        Result r = Trip(Straight(327, 0.9), NoCombat, 5.0, 6);
        CHECK(r.arrived && r.extensions == 0);
    }

    std::printf("%d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
