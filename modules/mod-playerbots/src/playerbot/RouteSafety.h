#pragma once
// TRAVEL_GRAPH_REPAIR_20261031: spawn-level safety for bot travel.
//
// Pure rules and the read-only danger grid. No server types, so the same code
// is compiled by the server and by tests/RouteSafetyTest.cpp. The rule is the
// one validated offline on the live export (route-audit-live-20261031.md,
// tests/route_regression.py):
//
//   walk link     unsafe when the mob level reached by >= max(3, 25%) of its
//                 (densified) path points is > L + mobMargin, mob level per
//                 point = median of team-hostile spawns in the 3x3 block of
//                 100 yd cells (>= minSpawns spawns), triggers excluded;
//                 or when any point lies within the 3x3 block of a hostile
//                 GUARD (CREATURE_FLAG_EXTRA_GUARD) of level >= L + guardMargin.
//   vessel hop    a ship/zeppelin/tram/elevator hop that ARRIVES at a dock is
//                 judged by the dock it arrives at (median of team-hostile
//                 spawns within arrivalRadius, plus hostile guards there),
//                 never by the areas the vessel passes.
//   other links   (flight, portal, area trigger, teleport, gossip taxi) are
//                 not judged here, as today.
//
// No exceptions for cities at departure or destination and no fallback to an
// unsafe route: an unsafe link is simply not part of the bot's graph.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace ai
{
namespace route_safety
{
    inline char const* Marker() { return "TRAVEL_GRAPH_REPAIR_20261031"; }

    enum Team : uint8_t { TEAM_ALLIANCE_VIEW = 0, TEAM_HORDE_VIEW = 1 };

    struct Config
    {
        bool enabled = true;          // AiPlayerbot.RouteSafety.Enable
        uint32_t mobMargin = 10;      // AiPlayerbot.RouteSafety.MobMargin
        uint32_t guardMargin = 5;     // AiPlayerbot.RouteSafety.GuardMargin
        uint32_t minSpawns = 5;       // AiPlayerbot.RouteSafety.MinSpawns
        float densify = 50.0f;        // AiPlayerbot.RouteSafety.DensifyYards
        float arrivalRadius = 600.0f; // AiPlayerbot.RouteSafety.ArrivalRadius
        float graveyardTrapRadius = 120.0f; // AiPlayerbot.RouteSafety.GraveyardTrapRadius
        float destinationNodeRange = 1000.0f; // AiPlayerbot.RouteSafety.DestinationNodeRange
        uint32_t logIntervalSeconds = 300;    // AiPlayerbot.RouteSafety.LogIntervalSeconds
    };

    template<class Mask>
    bool KnowsTaxiNode(Mask const& known, uint32_t node)
    {
        return node && (node - 1) / 32 < known.size() &&
            (known[(node - 1) / 32] & (uint32_t(1) << ((node - 1) % 32)));
    }

    inline bool CanAffordRoundTrip(uint32_t money, uint32_t outbound, uint32_t inbound)
    {
        return outbound <= money && inbound <= money - outbound;
    }

    // SAFE_POCKET_EGRESS_FIX_20261118: a start that is not in danger itself
    // (so no escape) can still be a closed pocket: its walk exits are unsafe
    // and the vessel hop back into it is unsafe (vessel hops are judged by
    // the dock they arrive at). The round-trip rule then keeps only the
    // pocket and no destination outside it can ever be chosen.
    // SAFE_POCKET_EGRESS_FIX_20261118_P1: the return obligation of a node
    // outside the round-trip area is lifted only when its return is refused
    // by a RouteSafety danger verdict on a hop that enters the round-trip
    // area. Hops inside that area (local two-way boats, taxis) are never a
    // reason. A return refused for its fare, the gold left, an unknown taxi
    // node or any other non-danger reason keeps the obligation.
    enum class LinkRefusal : uint8_t { None, Fare, Danger }; // _P1: Fare also covers unknown taxi nodes

    inline bool LiftsReturnObligation(LinkRefusal refusal, bool hop, bool entersRoundTripArea) // _P1
    {
        return refusal == LinkRefusal::Danger && hop && entersRoundTripArea;
    }

    // Who the rule applies to, decided on the bot's own thread.
    struct Context
    {
        bool active = false;
        uint8_t team = TEAM_ALLIANCE_VIEW;
        uint32_t level = 0;           // lowest level of the travelling group
        bool escapeOnly = false;      // an unsafe origin may leave, never re-enter
    };

    // Level reached by at least max(3, 25%) of the points; 0 when the path has
    // fewer points than that (a short link cannot be "mostly" dangerous).
    inline uint8_t RobustLevel(std::vector<uint8_t> levels)
    {
        if (levels.empty())
            return 0;
        std::sort(levels.begin(), levels.end(), [](uint8_t a, uint8_t b) { return a > b; });
        size_t const k = std::max<size_t>(3, levels.size() / 4);
        return levels.size() >= k ? levels[k - 1] : 0;
    }

    // Extra points every <step> yards on straight legs (x, y pairs).
    inline std::vector<std::pair<float, float>> Densify(std::vector<std::pair<float, float>> const& pts, float step)
    {
        if (pts.size() < 2 || step <= 0.0f)
            return pts;
        std::vector<std::pair<float, float>> out;
        out.push_back(pts.front());
        for (size_t i = 1; i < pts.size(); ++i)
        {
            float const x0 = pts[i - 1].first, y0 = pts[i - 1].second, x1 = pts[i].first, y1 = pts[i].second;
            float const d = std::hypot(x1 - x0, y1 - y0);
            int const n = int(d / step);
            for (int k = 1; k <= n; ++k)
                if (k * step < d)
                    out.emplace_back(x0 + (x1 - x0) * k * step / d, y0 + (y1 - y0) * k * step / d);
            out.push_back(pts[i]);
        }
        return out;
    }

    // Danger of one link, per team view. 0 = nothing known / safe.
    struct LinkDanger
    {
        uint8_t mob[2] = { 0, 0 };
        uint8_t guard[2] = { 0, 0 };
        bool known = false;
        uint8_t peakMob[2] = { 0, 0 };
    };

    // Element-wise maximum (a walk link and its reverse share one danger).
    inline LinkDanger Merge(LinkDanger const& a, LinkDanger const& b)
    {
        LinkDanger m;
        m.known = a.known || b.known;
        for (int t = 0; t < 2; ++t)
        {
            m.mob[t] = std::max(a.mob[t], b.mob[t]);
            m.peakMob[t] = std::max(a.peakMob[t], b.peakMob[t]);
            m.guard[t] = std::max(a.guard[t], b.guard[t]);
        }
        return m;
    }

    enum class Verdict : uint8_t { Safe = 0, Mob, Guard };

    inline Verdict Judge(LinkDanger const& d, Context const& c, Config const& cfg)
    {
        if (!c.active || !d.known)
            return Verdict::Safe;
        if (d.mob[c.team] && d.mob[c.team] > c.level + cfg.mobMargin)
            return Verdict::Mob;
        if (d.guard[c.team] && d.guard[c.team] >= c.level + cfg.guardMargin)
            return Verdict::Guard;
        return Verdict::Safe;
    }

    // Graveyard trap: a hostile guard of level >= L + guardMargin within
    // graveyardTrapRadius of the spirit healer / graveyard anchor.
    inline bool IsTrapGuardLevel(uint8_t guardLevel, uint32_t level, Config const& cfg)
    {
        return guardLevel && guardLevel >= level + cfg.guardMargin;
    }

    // Spawn classification flags (CreatureInfo, kept numeric so the tests need no core headers).
    constexpr uint32_t kUnitFlagNotSelectable = 0x02000000; // UNIT_FLAG_NOT_SELECTABLE
    constexpr uint32_t kExtraInvisible = 0x00000080;        // CREATURE_FLAG_EXTRA_INVISIBLE (trigger)
    constexpr uint32_t kExtraGuard = 0x00000400;            // CREATURE_FLAG_EXTRA_GUARD

    inline bool IsTriggerSpawn(uint32_t unitFlags, uint32_t extraFlags, char const* name)
    {
        if ((unitFlags & kUnitFlagNotSelectable) || (extraFlags & kExtraInvisible))
            return true;
        static char const* const words[] = { "Trigger", "Credit Marker", "Spotlight", "Bunny", "Invisible" };
        if (name)
            for (char const* w : words)
                if (std::strstr(name, w))
                    return true;
        return false;
    }

    // Seasonal / event NPCs carry guard-like flags in some data sets; they are
    // no permanent threat.
    inline bool IsEventSpawn(char const* name)
    {
        static char const* const words[] = { "Reveler", "Fireeater", "Flamekeeper", "Festival", "Holiday", "Spirit Guide", "Lunar" };
        if (name)
            for (char const* w : words)
                if (std::strstr(name, w))
                    return true;
        return false;
    }

    // Read-only after Finish(); every query is const and lock free.
    class DangerGrid
    {
    public:
        static constexpr float kCell = 100.0f;

        // hostileTo bit 0: hostile to the Alliance view, bit 1: hostile to the Horde view.
        void AddMob(uint32_t map, float x, float y, uint8_t level, uint8_t hostileTo)
        {
            for (int t = 0; t < 2; ++t)
                if (hostileTo & (1 << t))
                    m_mobs[t][Key(map, Cell(x), Cell(y))].push_back(level);
        }

        void AddGuard(uint32_t map, float x, float y, uint8_t level, uint8_t hostileTo)
        {
            for (int t = 0; t < 2; ++t)
                if (hostileTo & (1 << t))
                {
                    uint8_t& top = m_guardCell[t][Key(map, Cell(x), Cell(y))];
                    top = std::max(top, level);
                    m_guards[t][Key(map, Cell(x), Cell(y))].push_back(Guard{ x, y, level });
                }
        }

        void Finish(uint32_t minSpawns)
        {
            m_minSpawns = minSpawns;
            for (int t = 0; t < 2; ++t)
            {
                m_walk[t].clear();
                // Every cell next to a cell with spawns can have a 3x3 median.
                std::vector<uint64_t> keys;
                keys.reserve(m_mobs[t].size() * 9);
                for (auto const& kv : m_mobs[t])
                    for (int dx = -1; dx <= 1; ++dx)
                        for (int dy = -1; dy <= 1; ++dy)
                            keys.push_back(Shift(kv.first, dx, dy));
                for (uint64_t k : keys)
                {
                    if (m_walk[t].count(k))
                        continue;
                    std::vector<uint8_t> near;
                    for (int dx = -1; dx <= 1; ++dx)
                        for (int dy = -1; dy <= 1; ++dy)
                        {
                            auto it = m_mobs[t].find(Shift(k, dx, dy));
                            if (it != m_mobs[t].end())
                                near.insert(near.end(), it->second.begin(), it->second.end());
                        }
                    m_walk[t][k] = near.size() >= minSpawns ? Median(near) : 0;
                }
                m_guardNear[t].clear();
                for (auto const& kv : m_guardCell[t])
                    for (int dx = -1; dx <= 1; ++dx)
                        for (int dy = -1; dy <= 1; ++dy)
                        {
                            uint8_t& top = m_guardNear[t][Shift(kv.first, dx, dy)];
                            top = std::max(top, kv.second);
                        }
            }
            m_finished = true;
        }

        bool IsFinished() const { return m_finished; }

        uint8_t WalkLevel(uint8_t team, uint32_t map, float x, float y) const
        {
            auto it = m_walk[team].find(Key(map, Cell(x), Cell(y)));
            return it == m_walk[team].end() ? 0 : it->second;
        }

        uint8_t GuardLevel(uint8_t team, uint32_t map, float x, float y) const
        {
            auto it = m_guardNear[team].find(Key(map, Cell(x), Cell(y)));
            return it == m_guardNear[team].end() ? 0 : it->second;
        }

        // Median of the team-hostile spawns within radius (whole cells), >= minSpawns.
        uint8_t AreaLevel(uint8_t team, uint32_t map, float x, float y, float radius) const
        {
            int const r = std::max(1, int(radius / kCell));
            int32_t const cx = Cell(x), cy = Cell(y);
            std::vector<uint8_t> vals;
            for (int dx = -r; dx <= r; ++dx)
                for (int dy = -r; dy <= r; ++dy)
                {
                    if (dx * dx + dy * dy > r * r)
                        continue;
                    auto it = m_mobs[team].find(Key(map, cx + dx, cy + dy));
                    if (it != m_mobs[team].end())
                        vals.insert(vals.end(), it->second.begin(), it->second.end());
                }
            return vals.size() >= m_minSpawns ? Median(vals) : 0;
        }

        // Highest hostile guard level within an exact radius.
        uint8_t GuardWithin(uint8_t team, uint32_t map, float x, float y, float radius) const
        {
            int const r = int(radius / kCell) + 1;
            int32_t const cx = Cell(x), cy = Cell(y);
            uint8_t top = 0;
            for (int dx = -r; dx <= r; ++dx)
                for (int dy = -r; dy <= r; ++dy)
                {
                    auto it = m_guards[team].find(Key(map, cx + dx, cy + dy));
                    if (it == m_guards[team].end())
                        continue;
                    for (Guard const& g : it->second)
                        if (std::hypot(g.x - x, g.y - y) <= radius)
                            top = std::max(top, g.level);
                }
            return top;
        }

        // GRAVEYARD_SAFETY_FIX_20261115: reuse the precomputed local mob
        // median and the exact-radius guard test. No path sampling or allocation.
        bool IsGraveyardTrap(uint8_t team, uint32_t map, float x, float y, uint32_t level,
            Config const& cfg, bool includeMobs) const
        {
            if (!cfg.enabled || !IsFinished())
                return false;
            return (includeMobs && WalkLevel(team, map, x, y) > level + cfg.mobMargin) ||
                IsTrapGuardLevel(GuardWithin(team, map, x, y, cfg.graveyardTrapRadius), level, cfg);
        }

        size_t CellCount(uint8_t team) const { return m_walk[team].size(); }

        // GENERIC_DANGER_ESCAPE_FIX_20261115: use the same cell thresholds
        // as walk safety. Guard and mob exposure must decrease independently.
        using Exposure = std::pair<uint8_t, uint8_t>;

        Exposure WalkExposure(uint32_t map, float x, float y, Context const& ctx, Config const& cfg) const
        {
            uint8_t const guard = GuardLevel(ctx.team, map, x, y);
            uint8_t const mob = WalkLevel(ctx.team, map, x, y);
            return {IsTrapGuardLevel(guard, ctx.level, cfg) ? guard : uint8_t(0),
                mob > ctx.level + cfg.mobMargin ? mob : uint8_t(0)};
        }

        bool StartsInDanger(uint32_t map, float x, float y, Context const& ctx, Config const& cfg) const
        {
            return ctx.active && IsFinished() && std::isfinite(x) && std::isfinite(y) &&
                WalkExposure(map, x, y, ctx, cfg) != Exposure{};
        }

        bool EscapePoint(uint32_t map, float x, float y, Context const& ctx, Config const& cfg,
            std::pair<float, float>& point) const
        {
            if (!StartsInDanger(map, x, y, ctx, cfg))
                return false;

            Exposure const start = WalkExposure(map, x, y, ctx, cfg);
            float closest = kCell * kCell * 4.0f;
            bool found = false;
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                {
                    float const px = (Cell(x) + dx + 0.5f) * kCell;
                    float const py = (Cell(y) + dy + 0.5f) * kCell;
                    Exposure const next = WalkExposure(map, px, py, ctx, cfg);
                    float const d2 = (px - x) * (px - x) + (py - y) * (py - y);
                    if (next != start && next.first <= start.first && next.second <= start.second && d2 < closest)
                    {
                        point = {px, py};
                        closest = d2;
                        found = true;
                    }
                }
            return found;
        }

        // Danger of a walk path given as (x, y) points on one map.
        LinkDanger WalkDanger(uint32_t map, std::vector<std::pair<float, float>> const& rawPts, float densify) const
        {
            LinkDanger d;
            d.known = true;
            std::vector<std::pair<float, float>> const pts = Densify(rawPts, densify);
            for (int t = 0; t < 2; ++t)
            {
                std::vector<uint8_t> levels;
                levels.reserve(pts.size());
                uint8_t guard = 0;
                for (auto const& p : pts)
                {
                    uint8_t const mob = WalkLevel(uint8_t(t), map, p.first, p.second);
                    levels.push_back(mob);
                    d.peakMob[t] = std::max(d.peakMob[t], mob);
                    guard = std::max(guard, GuardLevel(uint8_t(t), map, p.first, p.second));
                }
                d.mob[t] = RobustLevel(levels);
                d.guard[t] = guard;
            }
            return d;
        }

        // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A3: same threshold as WalkDanger
        // for one traveller, without allocating, sorting or sampling both teams.
        template<class PointAt>
        bool AllowsWalk(uint32_t map, size_t count, PointAt pointAt, Context const& ctx, Config const& cfg) const
        {
            if (!ctx.active || !IsFinished() || !count)
                return true;

            size_t samples = 0, highMobs = 0;
            uint64_t previousCell = 0;
            bool highMobCell = false;
            auto const first = pointAt(0);
            if (!std::isfinite(first.first) || !std::isfinite(first.second))
                return false;
            Exposure const initial = WalkExposure(map, first.first, first.second, ctx, cfg);
            bool const escaping = ctx.escapeOnly && initial != Exposure{};
            Exposure last = initial;
            float const step = escaping || ctx.escapeOnly ?
                (cfg.densify > 0.f ? std::min(cfg.densify, kCell * 0.5f) : kCell * 0.5f) : cfg.densify;
            float escapeLength = 0.0f;
            auto samplePos = first;
            auto sample = [&](float x, float y)
            {
                if (!std::isfinite(x) || !std::isfinite(y))
                    return false;
                if (escaping && last != Exposure{})
                {
                    escapeLength += std::hypot(x - samplePos.first, y - samplePos.second);
                    if (escapeLength > 3.0f * kCell)
                        return false;
                    samplePos = {x, y};
                }
                uint64_t const cell = Key(map, Cell(x), Cell(y));
                if (!samples || cell != previousCell)
                {
                    previousCell = cell;
                    Exposure const next = samples ? WalkExposure(map, x, y, ctx, cfg) : initial;
                    if (escaping)
                    {
                        if (next.first > last.first || next.second > last.second)
                            return false;
                        last = next;
                        ++samples;
                        return true;
                    }
                    if (next.first || (ctx.escapeOnly && next.second))
                        return false;
                    highMobCell = next.second != 0;
                }
                ++samples;
                highMobs += highMobCell;
                return true;
            };

            auto prev = first;
            if (!sample(prev.first, prev.second))
                return false;
            for (size_t i = 1; i < count; ++i)
            {
                auto const next = pointAt(i);
                if (!std::isfinite(next.first) || !std::isfinite(next.second))
                    return false;
                if (step > 0.f)
                {
                    float const dx = next.first - prev.first, dy = next.second - prev.second;
                    float const length = std::hypot(dx, dy);
                    for (size_t k = 1; float(k) * step < length; ++k)
                    {
                        float const d = float(k) * step;
                        if (!sample(prev.first + dx * d / length, prev.second + dy * d / length))
                            return false;
                    }
                }
                if (!sample(next.first, next.second))
                    return false;
                prev = next;
            }
            if (escaping)
            {
                if (last != initial)
                    return true;

                // A clipped native leg may stop inside the departure cell.
                // Permit it only if it moves toward a lower-exposure neighbour.
                std::pair<float, float> exit;
                if (Cell(first.first) != Cell(prev.first) || Cell(first.second) != Cell(prev.second) ||
                    !EscapePoint(map, first.first, first.second, ctx, cfg, exit))
                    return false;
                return std::hypot(prev.first - exit.first, prev.second - exit.second) + 1.0f <
                    std::hypot(first.first - exit.first, first.second - exit.second);
            }
            return highMobs < std::max<size_t>(3, samples / 4);
        }

        // Danger of arriving at a dock.
        LinkDanger ArrivalDanger(uint32_t map, float x, float y, float radius) const
        {
            LinkDanger d;
            d.known = true;
            for (int t = 0; t < 2; ++t)
            {
                d.mob[t] = AreaLevel(uint8_t(t), map, x, y, radius);
                d.guard[t] = GuardLevel(uint8_t(t), map, x, y);
            }
            return d;
        }

    private:
        struct Guard { float x, y; uint8_t level; };

        static int32_t Cell(float v) { return int32_t(std::floor(v / kCell)); }
        static uint64_t Key(uint32_t map, int32_t cx, int32_t cy)
        {
            return (uint64_t(map & 0xFFFF) << 48) | (uint64_t(uint32_t(cx + (1 << 23)) & 0xFFFFFF) << 24) | uint64_t(uint32_t(cy + (1 << 23)) & 0xFFFFFF);
        }
        static uint64_t Shift(uint64_t key, int dx, int dy)
        {
            uint32_t const map = uint32_t(key >> 48);
            int32_t const cx = int32_t((key >> 24) & 0xFFFFFF) - (1 << 23);
            int32_t const cy = int32_t(key & 0xFFFFFF) - (1 << 23);
            return Key(map, cx + dx, cy + dy);
        }
        static uint8_t Median(std::vector<uint8_t> v)
        {
            std::sort(v.begin(), v.end());
            return v[(v.size() - 1) / 2];
        }

        std::unordered_map<uint64_t, std::vector<uint8_t>> m_mobs[2];
        std::unordered_map<uint64_t, uint8_t> m_walk[2];
        std::unordered_map<uint64_t, uint8_t> m_guardCell[2];
        std::unordered_map<uint64_t, uint8_t> m_guardNear[2];
        std::unordered_map<uint64_t, std::vector<Guard>> m_guards[2];
        uint32_t m_minSpawns = 5;
        bool m_finished = false;
    };

    // Uniform cell index for "nearest travel node" lookups from the
    // destination search (read-only after Build).
    template <typename NodeT>
    class NodeIndex
    {
    public:
        static constexpr float kCell = 500.0f;
        void Add(uint32_t map, float x, float y, NodeT node) { m_cells[Key(map, Cell(x), Cell(y))].push_back(Entry{ x, y, node }); }
        void Clear() { m_cells.clear(); }

        // Nearest node within range; rings of 500 yd cells.
        NodeT Nearest(uint32_t map, float x, float y, float range, float* dist = nullptr) const
        {
            int const r = int(range / kCell) + 1;
            int32_t const cx = Cell(x), cy = Cell(y);
            NodeT best{};
            float bestD = range;
            for (int dx = -r; dx <= r; ++dx)
                for (int dy = -r; dy <= r; ++dy)
                {
                    auto it = m_cells.find(Key(map, cx + dx, cy + dy));
                    if (it == m_cells.end())
                        continue;
                    for (Entry const& e : it->second)
                    {
                        float const d = std::hypot(e.x - x, e.y - y);
                        if (d <= bestD)
                        {
                            bestD = d;
                            best = e.node;
                        }
                    }
                }
            if (dist)
                *dist = bestD;
            return best;
        }

        template <typename F>
        void ForEachWithin(uint32_t map, float x, float y, float range, F f) const
        {
            int const r = int(range / kCell) + 1;
            int32_t const cx = Cell(x), cy = Cell(y);
            for (int dx = -r; dx <= r; ++dx)
                for (int dy = -r; dy <= r; ++dy)
                {
                    auto it = m_cells.find(Key(map, cx + dx, cy + dy));
                    if (it == m_cells.end())
                        continue;
                    for (Entry const& e : it->second)
                        if (std::hypot(e.x - x, e.y - y) <= range)
                            f(e.node, std::hypot(e.x - x, e.y - y));
                }
        }

    private:
        struct Entry { float x, y; NodeT node; };
        static int32_t Cell(float v) { return int32_t(std::floor(v / kCell)); }
        static uint64_t Key(uint32_t map, int32_t cx, int32_t cy)
        {
            return (uint64_t(map & 0xFFFF) << 48) | (uint64_t(uint32_t(cx + (1 << 23)) & 0xFFFFFF) << 24) | uint64_t(uint32_t(cy + (1 << 23)) & 0xFFFFFF);
        }
        std::unordered_map<uint64_t, std::vector<Entry>> m_cells;
    };

    // Coverage anchors (G2c): pure selection, same rule as tests/coverage_model.py.
    struct Anchor { uint32_t map; float x, y, z; uint32_t npcFlags; uint32_t entry; };

    constexpr uint32_t kNpcQuestGiver = 0x02;
    constexpr uint32_t kNpcFlightMaster = 0x08;
    constexpr uint32_t kNpcSpiritHealer = 0x20;
    constexpr uint32_t kNpcInnkeeper = 0x80;
    constexpr uint32_t kNpcService = kNpcFlightMaster | kNpcSpiritHealer | kNpcInnkeeper;

    // covered(map, x, y, z, radius) -> is a travel node within radius.
    template <typename Covered>
    std::vector<Anchor> SelectCoverageAnchors(std::vector<Anchor> npcs, Covered covered,
                                              float coverRadius = 300.0f, float mergeRadius = 150.0f,
                                              float questClusterRadius = 120.0f, size_t questClusterMin = 3)
    {
        std::vector<Anchor> out;
        auto taken = [&](Anchor const& a)
        {
            if (covered(a.map, a.x, a.y, a.z, coverRadius))
                return true;
            for (Anchor const& o : out)
                if (o.map == a.map && std::sqrt((o.x - a.x) * (o.x - a.x) + (o.y - a.y) * (o.y - a.y) + (o.z - a.z) * (o.z - a.z)) < mergeRadius)
                    return true;
            return false;
        };

        std::vector<Anchor> service, quest;
        for (Anchor const& a : npcs)
        {
            if (a.npcFlags & kNpcService)
                service.push_back(a);
            else if (a.npcFlags & kNpcQuestGiver)
                quest.push_back(a);
        }
        // Deterministic: map, spirit healers first, then x, y.
        std::sort(service.begin(), service.end(), [](Anchor const& a, Anchor const& b)
        {
            if (a.map != b.map) return a.map < b.map;
            bool const sa = a.npcFlags & kNpcSpiritHealer, sb = b.npcFlags & kNpcSpiritHealer;
            if (sa != sb) return sa;
            if (a.x != b.x) return a.x < b.x;
            return a.y < b.y;
        });
        for (Anchor const& a : service)
            if (!taken(a))
                out.push_back(a);

        std::sort(quest.begin(), quest.end(), [](Anchor const& a, Anchor const& b)
        {
            if (a.map != b.map) return a.map < b.map;
            if (a.x != b.x) return a.x < b.x;
            return a.y < b.y;
        });
        for (Anchor const& a : quest)
        {
            size_t near = 0;
            for (Anchor const& b : quest)
                if (b.map == a.map && std::hypot(b.x - a.x, b.y - a.y) < questClusterRadius)
                    ++near;
            if (near >= questClusterMin && !taken(a))
                out.push_back(a);
        }
        return out;
    }
}
}
