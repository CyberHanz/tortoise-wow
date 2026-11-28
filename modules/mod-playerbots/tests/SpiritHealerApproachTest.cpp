// Standalone C++17 test. Add modules/mod-playerbots/src/playerbot to the include path.
#include "DeathLoopGuard.h"
#include "SpiritHealerApproach.h"

#include <cassert>
#include <cmath>
#include <vector>

struct Position
{
    float x, y, z = 0;
    unsigned getMapId() const { return 0; }
    float getX() const { return x; }
    float getY() const { return y; }
    float getZ() const { return z; }
    float distance(Position const& p) const { return std::sqrt((x-p.x)*(x-p.x)+(y-p.y)*(y-p.y)+(z-p.z)*(z-p.z)); }
};
struct Node { Position point; bool walk = true; bool isWalkable() const { return walk; } };

int main()
{
    ai::SpiritHealerApproach approach;
    approach.BeginRecovery(42, 100, 1);
    assert(!approach.Target());
    assert(approach.CanApproach(1, 110));

    approach.Start(1, 20.0f, 110);
    assert(approach.Target() == 1);
    assert(approach.Continue(19.5f, true, 130));
    assert(approach.Continue(18.5f, true, 139));
    assert(approach.Continue(18.4f, true, 168));
    assert(!approach.Continue(18.4f, true, 169));

    constexpr std::time_t retry = ai::DeathLoopState::HealerRetrySeconds;
    approach.Reject(1, 169 + 2 * retry);
    assert(!approach.Target());
    assert(!approach.CanApproach(1, 169 + retry));
    assert(approach.CanApproach(2, 169));
    approach.Start(2, 13.0f, 169);
    assert(!approach.Continue(12.0f, false, 170));
    approach.Reject(2, 170 + 2 * retry);
    assert(approach.CanApproach(1, 169 + 2 * retry));
    assert(!approach.CanApproach(2, 169 + 2 * retry));

    approach.BeginRecovery(42, 100, 1);
    assert(!approach.CanApproach(2, 180));
    approach.BeginRecovery(42, 100, 2);
    assert(approach.CanApproach(2, 180));
    approach.Start(2, 5.0f, 180);
    approach.BeginRecovery(43, 181, 2);
    assert(!approach.Target());

    using Approach = ai::SpiritHealerApproach;
    Approach::AnchorPosition const goal{0, 100, 0, 0}, here{0, 0, 0, 0};
    auto observe = [&](Approach& state, float distance, std::time_t now) {
        return state.AnchorProgress(goal, here, distance, -1, false, now);
    };
    Approach anchor;
    anchor.BeginRecovery(42, 1000, 1);
    assert(observe(anchor, 100, 1000));
    assert(observe(anchor, 100, 1029));
    assert(!observe(anchor, 100, 1030));
    assert(observe(anchor, 100, 1040));

    // A real U-shaped detour first runs 300 yards away from the anchor.
    // Exercise the production projection, not a supplied fake progress value.
    std::vector<Node> const route{{{0,0}}, {{0,300}}, {{100,300}}, {{100,0}}};
    Approach detour;
    for (int t = 0; t <= 42; ++t)
    {
        Position const pos{0, float(t * 7)};
        float const remaining = Approach::RemainingRouteDistance(pos, route, false);
        assert(std::fabs(remaining - (700.0f - t * 7.0f)) < 0.01f);
        assert(detour.AnchorProgress(goal, {0, pos.x, pos.y, pos.z},
            pos.distance({100,0}), remaining, false, 2000 + t));
    }

    // Oscillation cannot accumulate route progress by summing distance moved.
    Approach oscillating;
    bool failed = false;
    for (int t = 0; t <= 40; ++t)
    {
        Position const pos{0, float((t % 2) * 7)};
        if (!oscillating.AnchorProgress(goal, {0,pos.x,pos.y,0}, pos.distance({100,0}),
            Approach::RemainingRouteDistance(pos, route, false), false, 3000 + t))
        { failed = true; break; }
    }
    assert(failed);

    // Replanning without real displacement does not count as progress.
    Approach replanning;
    assert(replanning.AnchorProgress(goal, here, 100, 700, false, 4000));
    for (int t = 1; t < 30; ++t)
        assert(replanning.AnchorProgress(goal, here, 100, 700.0f - t * 2, false, 4000 + t));
    assert(!replanning.AnchorProgress(goal, here, 100, 600, false, 4030));

    // A short wait explicitly pauses the attempt and gives a fresh active window.
    Approach waiting;
    assert(observe(waiting, 100, 5000));
    assert(observe(waiting, 100, 5029));
    assert(waiting.AnchorProgress(goal, here, 100, -1, true, 5030));
    assert(waiting.AnchorProgress(goal, here, 100, -1, true, 5040));
    assert(observe(waiting, 100, 5041));
    assert(observe(waiting, 100, 5070));
    assert(!observe(waiting, 100, 5071));

    // Anchor/phase/corpse changes are new attempts, not sparse-call guesses.
    Approach changed;
    assert(observe(changed, 100, 6000));
    assert(observe(changed, 100, 6029));
    assert(changed.AnchorProgress({0,200,0,0}, here, 200, -1, false, 6030));
    assert(changed.AnchorProgress({0,200,0,0}, here, 200, -1, false, 6059));
    assert(!changed.AnchorProgress({0,200,0,0}, here, 200, -1, false, 6060));
    changed.Start(7, 10, 6070);
    assert(observe(changed, 100, 6070));
    changed.BeginRecovery(43, 6100, 1);
    assert(observe(changed, 100, 6100));
    changed.BeginRecovery(43, 6100, 2);
    assert(observe(changed, 100, 6129));
    Approach sparse;
    assert(observe(sparse, 100, 7000));
    assert(!observe(sparse, 100, 7030));

    // Surface swimmers advance above a descending lake bed in route order.
    std::vector<Node> const bed{{{0,0,-5}}, {{0,100,-20}}, {{100,100,5}}};
    float const before = Approach::RemainingRouteDistance(Position{0,0,0}, bed, true);
    float const after = Approach::RemainingRouteDistance(Position{0,10,0}, bed, true);
    assert(after < before - 9);
    // A special edge is not a projectable walking segment.
    std::vector<Node> const special{{{0,0},false}, {{0,100},false}};
    assert(std::fabs(Approach::RemainingRouteDistance(Position{0,50}, special, false) - 100) < .01f);
}
