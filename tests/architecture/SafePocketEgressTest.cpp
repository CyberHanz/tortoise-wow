// SAFE_POCKET_EGRESS_FIX_20261118 (+ _P1) regression test (standalone, C++17).
//
// Models the live Grom'gol / Booty Bay situation with synthetic data only:
// a town cell without hostile spawns inside a high-level area, reached by a
// vessel whose arrival there is judged unsafe for a low-level bot. The graph
// walk below mirrors TravelNodeMap::safeReachable: forward and backward
// least-fare traversals (unknown taxi and fare > money - spent return before
// the danger check), the unchanged round trip, then the _P1 third pass that
// only accepts danger-refused hops entering the round-trip area.
#include "../../modules/mod-playerbots/src/playerbot/RouteSafety.h"

#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

using namespace ai::route_safety;

namespace
{
    enum class Kind { Walk, Hop, Flight };
    struct Edge { int from, to; Kind kind; LinkDanger danger; uint32_t fare; bool known; };

    struct Graph
    {
        std::vector<Edge> edges;
        void walk(int a, int b, LinkDanger d) { edges.push_back({a, b, Kind::Walk, d, 0, true}); edges.push_back({b, a, Kind::Walk, d, 0, true}); }
        void hop(int a, int b, LinkDanger d) { edges.push_back({a, b, Kind::Hop, d, 0, true}); }
        void flight(int a, int b, uint32_t fare, bool known) { LinkDanger d; d.known = true; edges.push_back({a, b, Kind::Flight, d, fare, known}); }
    };

    LinkDanger Safe() { LinkDanger d; d.known = true; return d; }

    std::set<int> Reachable(Graph const& g, int start, Context const& ctx, Config const& cfg, uint32_t money)
    {
        bool dangerReturn = false;
        std::set<int> const* relaxInto = nullptr;
        auto traverse = [&](bool reverse)
        {
            std::map<int, uint32_t> best{ { start, 0 } };
            for (bool changed = true; changed; )
            {
                changed = false;
                for (Edge const& e : g.edges)
                {
                    int const node = reverse ? e.to : e.from;
                    int const next = reverse ? e.from : e.to;
                    auto const at = best.find(node);
                    if (at == best.end())
                        continue;
                    uint32_t const spent = at->second;
                    if (e.kind == Kind::Flight && !e.known)
                        continue;                       // unknown taxi node
                    if (e.fare > money - spent)
                        continue;                       // fare / gold
                    if (Judge(e.danger, ctx, cfg) != Verdict::Safe)
                    {
                        bool const hop = e.kind != Kind::Walk;
                        if (reverse && hop && !relaxInto)
                            dangerReturn = true;
                        if (!reverse || !relaxInto || !LiftsReturnObligation(LinkRefusal::Danger, hop, relaxInto->count(node) != 0))
                            continue;
                    }
                    uint32_t const total = spent + e.fare;
                    auto [it, inserted] = best.emplace(next, total);
                    if (inserted || total < it->second)
                    {
                        it->second = total;
                        changed = true;
                    }
                }
            }
            return best;
        };
        auto const forward = traverse(false);
        auto const backward = traverse(true);
        std::set<int> result;
        for (auto const& [n, fare] : forward)
        {
            auto const back = backward.find(n);
            if (back != backward.end() && CanAffordRoundTrip(money, fare, back->second))
                result.insert(n);
        }
        if (dangerReturn && result.size() < forward.size())
        {
            std::set<int> const roundTrip = result;
            relaxInto = &roundTrip;
            auto const relaxed = traverse(true);
            relaxInto = nullptr;
            for (auto const& [n, fare] : forward)
            {
                auto const back = relaxed.find(n);
                if (!roundTrip.count(n) && back != relaxed.end() && CanAffordRoundTrip(money, fare, back->second))
                    result.insert(n);
            }
        }
        return result;
    }
}

int main()
{
    Config cfg;

    // 1. Danger grid: a town cell with no hostile spawns in its 3x3 block,
    //    jungle cells two cells away with level-36 mobs.
    DangerGrid grid;
    constexpr uint32_t map = 0;
    for (int cx = -6; cx <= 6; ++cx)
        for (int cy = -6; cy <= 6; ++cy)
            if (std::abs(cx) >= 2 || std::abs(cy) >= 2)
                for (int i = 0; i < 3; ++i)
                    grid.AddMob(map, cx * 100.0f + 50.0f, cy * 100.0f + 50.0f, 36, 3);
    for (int i = 0; i < 6; ++i)
        grid.AddMob(1, 5050.0f, 5050.0f, 10, 3); // remote dock area, level 10
    grid.Finish(cfg.minSpawns);

    Context low{true, TEAM_HORDE_VIEW, 5, false};
    Context high{true, TEAM_HORDE_VIEW, 30, false};

    CHECK(!grid.StartsInDanger(map, 50.0f, 50.0f, low, cfg));
    CHECK(grid.StartsInDanger(map, 350.0f, 50.0f, low, cfg));
    LinkDanger const townArrival = grid.ArrivalDanger(map, 50.0f, 50.0f, cfg.arrivalRadius);
    CHECK(Judge(townArrival, low, cfg) == Verdict::Mob);
    CHECK(Judge(townArrival, high, cfg) == Verdict::Safe);
    LinkDanger const remoteArrival = grid.ArrivalDanger(1, 5050.0f, 5050.0f, cfg.arrivalRadius);
    CHECK(Judge(remoteArrival, low, cfg) == Verdict::Safe);
    LinkDanger const jungleWalk = grid.WalkDanger(map, {{50.0f, 50.0f}, {650.0f, 50.0f}}, cfg.densify);
    CHECK(Judge(jungleWalk, low, cfg) == Verdict::Mob);

    // 2. Graph: 1 town dock, 2 innkeeper, 3 jungle, 4 vessel at town,
    //    5 vessel at remote, 6 remote dock, 7 remote quest area.
    auto pocket = [&](Graph& g)
    {
        g.walk(1, 2, Safe());
        g.walk(2, 3, jungleWalk);
        g.hop(1, 4, Safe());          // dock -> vessel: not judged
        g.hop(4, 5, Safe());
        g.hop(5, 4, Safe());
        g.hop(5, 6, remoteArrival);   // arrival at remote dock
        g.hop(6, 5, Safe());
        g.hop(4, 1, townArrival);     // arrival back in town: danger
        g.walk(6, 7, Safe());
    };
    Graph g;
    pocket(g);

    // Low-level bot in town: egress kept, unsafe jungle walk excluded.
    std::set<int> r = Reachable(g, 2, low, cfg, 0);
    CHECK(r.count(6) && r.count(7));
    CHECK(!r.count(3));
    // High-level bot: return is safe, plain round trip.
    r = Reachable(g, 2, high, cfg, 0);
    CHECK(r.count(7) && r.count(3));
    // Low-level bot at the remote side may never enter the town.
    r = Reachable(g, 7, low, cfg, 0);
    CHECK(!r.count(1) && !r.count(2));
    CHECK(r.count(6) && r.count(7));

    // 3. _P1 counterexample A: a local two-way hop inside the pocket
    //    (2 <-> 8, a safe local boat) plus the danger-refused return.
    //    The local hop must not block the egress.
    Graph local;
    pocket(local);
    local.hop(2, 8, Safe());
    local.hop(8, 2, Safe());
    r = Reachable(local, 2, low, cfg, 0);
    CHECK(r.count(8));
    CHECK(r.count(6) && r.count(7));
    CHECK(!r.count(3));
    //    Same with a known, affordable two-way taxi inside the pocket.
    Graph localTaxi;
    pocket(localTaxi);
    localTaxi.flight(2, 9, 10, true);
    localTaxi.flight(9, 2, 10, true);
    r = Reachable(localTaxi, 2, low, cfg, 100);
    CHECK(r.count(9) && r.count(6) && r.count(7));

    // 4. _P1 counterexample B: egress by flight whose return is refused
    //    only by fare, gold or an unknown taxi node keeps the round trip.
    //    1 town fm, 2 remote fm, 3 remote area.
    auto flightPocket = [&](Graph& f, uint32_t backFare, bool backKnown)
    {
        f.walk(1, 3, jungleWalk);     // walk exit unsafe
        f.flight(1, 2, 10, true);
        f.flight(2, 1, backFare, backKnown);
        f.walk(2, 4, Safe());
    };
    Graph unknownBack;
    flightPocket(unknownBack, 10, false);           // return taxi node unknown
    r = Reachable(unknownBack, 1, low, cfg, 100);
    CHECK(r == (std::set<int>{1}));
    Graph poorBack;
    flightPocket(poorBack, 10, true);               // 10 out + 10 back > 15
    r = Reachable(poorBack, 1, low, cfg, 15);
    CHECK(r == (std::set<int>{1}));
    Graph dearBack;
    flightPocket(dearBack, 500, true);              // return fare too high
    r = Reachable(dearBack, 1, low, cfg, 100);
    CHECK(r == (std::set<int>{1}));
    Graph fineBack;
    flightPocket(fineBack, 10, true);               // control: affordable both ways
    r = Reachable(fineBack, 1, low, cfg, 100);
    CHECK(r == (std::set<int>{1, 2, 4}));
    //    A danger-refused vessel return elsewhere does not lift a node whose
    //    only return is the unaffordable flight.
    Graph mixed;
    flightPocket(mixed, 500, true);
    mixed.hop(1, 5, Safe());
    mixed.hop(5, 6, remoteArrival);
    mixed.hop(6, 5, Safe());
    mixed.hop(5, 1, townArrival);
    r = Reachable(mixed, 1, low, cfg, 100);
    CHECK(r.count(6));
    CHECK(!r.count(2) && !r.count(4));

    // 5. A valley without hops and a safe two-way city hop: unchanged.
    Graph valley;
    valley.walk(1, 2, Safe());
    valley.walk(2, 3, jungleWalk);
    CHECK(Reachable(valley, 1, low, cfg, 0) == (std::set<int>{1, 2}));
    Graph city;
    city.walk(1, 2, Safe());
    city.hop(2, 3, remoteArrival);
    city.hop(3, 2, remoteArrival);
    city.walk(3, 4, Safe());
    CHECK(Reachable(city, 1, low, cfg, 0) == (std::set<int>{1, 2, 3, 4}));

    // 6. Pure rule.
    CHECK(LiftsReturnObligation(LinkRefusal::Danger, true, true));
    CHECK(!LiftsReturnObligation(LinkRefusal::Fare, true, true));
    CHECK(!LiftsReturnObligation(LinkRefusal::None, true, true));
    CHECK(!LiftsReturnObligation(LinkRefusal::Danger, false, true));
    CHECK(!LiftsReturnObligation(LinkRefusal::Danger, true, false));

    std::cout << "PASS SAFE_POCKET_EGRESS_FIX_20261118_P1\n";
    return 0;
}
