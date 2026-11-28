// GHOST_WATER_PATH_PROGRESS_20261120 route regression harness.
// Built by WaterPathRouteTest.py: it extracts the production TravelPath
// functions cutTo, shouldMoveToNextPoint, getNextPoint and ClipPath from
// src/playerbot/TravelNode.cpp into route_fragment.inc, and MoveTo2's surface
// lift and DispatchMovement's GHOST_WATER_PATH_PROGRESS block from
// MovementActions.cpp into lift_block.inc / guard_block.inc, and compiles them
// against the deterministic stand-ins below. With -DWPR_NAVMESH it also
// builds a route on the real Lordamere Lake navmesh (Detour) and reads the
// real liquid levels from the map files.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <list>
#include <string>
#include <utility>
#include <vector>

#include "RouteOrderJoin.h" // ROUTE_ORDER_JOIN_20261121
#include "LocalPullSafety.h"
#ifndef WPR_PRE
#include "WaterPathProgress.h"
#endif

typedef uint8_t uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;
typedef int32_t int32;
#define MANGOS_ASSERT(x) do { if (!(x)) { std::fprintf(stderr, "assert %s\n", #x); std::abort(); } } while (0)

// ---------------------------------------------------------------- liquid ---
// Mirrors GridMap::getLiquidStatus: in water when the level is above z,
// under water when more than 2 yards above it (int delta * 10).
struct LiquidModel
{
    virtual ~LiquidModel() {}
    virtual bool Level(uint32 map, float x, float y, float& level) const = 0;
};
static LiquidModel const* gLiquid = nullptr;
// WorldPosition water/map queries (getTerrain + liquid status in production).
static int gWaterQueries = 0;

struct FlatLiquid : LiquidModel
{
    float level; float minX, maxX, minY, maxY;
    FlatLiquid(float l, float x0 = -1e9f, float x1 = 1e9f, float y0 = -1e9f, float y1 = 1e9f) : level(l), minX(x0), maxX(x1), minY(y0), maxY(y1) {}
    bool Level(uint32, float x, float y, float& l) const override
    {
        if (x < minX || x > maxX || y < minY || y > maxY) return false;
        l = level; return true;
    }
};
struct NoLiquid : LiquidModel { bool Level(uint32, float, float, float&) const override { return false; } };

static int LiquidDelta(uint32 map, float x, float y, float z, bool& has, float* level = nullptr)
{
    float l = 0.0f;
    has = gLiquid && gLiquid->Level(map, x, y, l);
    if (level) *level = l;
    return has ? int((l - z) * 10) : -1000;
}

// --------------------------------------------------------- world position ---
class Unit;
class WorldPosition
{
public:
    uint32 mapid = 0; float coord_x = 0, coord_y = 0, coord_z = 0, orientation = 0;
    WorldPosition() {}
    WorldPosition(uint32 m, float x, float y, float z, float o = 0) : mapid(m), coord_x(x), coord_y(y), coord_z(z), orientation(o) {}
    WorldPosition(Unit const* u);
    uint32 getMapId() const { return mapid; }
    float getX() const { return coord_x; } float getY() const { return coord_y; } float getZ() const { return coord_z; }
    void setZ(float z) { coord_z = z; }
    bool operator==(WorldPosition const& p) const { return mapid == p.mapid && coord_x == p.coord_x && coord_y == p.coord_y && coord_z == p.coord_z && orientation == p.orientation; }
    float sqDistance2d(WorldPosition const& t) const { return (coord_x - t.coord_x) * (coord_x - t.coord_x) + (coord_y - t.coord_y) * (coord_y - t.coord_y); }
    float sqDistance(WorldPosition const& t) const { return sqDistance2d(t) + (coord_z - t.coord_z) * (coord_z - t.coord_z); }
    float distance(WorldPosition const& t) const { return mapid == t.mapid ? std::sqrt(sqDistance(t)) : 200000.0f; }
    // Copy of WorldPosition::projectOnSegment.
    float projectOnSegment(WorldPosition const& p1, WorldPosition const& p2) const
    {
        if (p1.getMapId() != p2.getMapId() || p1.getMapId() != getMapId()) return 0.0f;
        float dx = p2.coord_x - p1.coord_x, dy = p2.coord_y - p1.coord_y, dz = p2.coord_z - p1.coord_z;
        float lenSq = dx * dx + dy * dy + dz * dz;
        if (lenSq == 0.0f) return 0.0f;
        return ((coord_x - p1.coord_x) * dx + (coord_y - p1.coord_y) * dy + (coord_z - p1.coord_z) * dz) / lenSq;
    }
    bool isInWater() const { ++gWaterQueries; bool h; return LiquidDelta(mapid, coord_x, coord_y, coord_z, h) > 0 && h; }
    bool isUnderWater() const { ++gWaterQueries; bool h; return LiquidDelta(mapid, coord_x, coord_y, coord_z, h) > 20 && h; }
    float getWaterLevel() const { ++gWaterQueries; bool h; float l; LiquidDelta(mapid, coord_x, coord_y, coord_z, h, &l); return h ? l : -200000.0f; }
    // Copy of WorldPosition::setAtWaterSurface.
    bool setAtWaterSurface()
    {
        if (!isInWater() && !isUnderWater()) return false;
        float w = getWaterLevel();
        if (w > -100000.0f) { coord_z = w + 0.5f; return true; }
        return false;
    }
};

// ------------------------------------------------------------- AI stand-ins ---
enum TypeID { TYPEID_UNIT = 3, TYPEID_PLAYER = 4 };
enum MovementFlags { MOVEFLAG_SWIMMING = 0x00200000 };
struct MovementInfo { uint32 flags = 0; bool HasMovementFlag(MovementFlags f) const { return (flags & f) != 0; } };
struct MoveSpline { bool Initialized() const { return false; } bool Finalized() const { return true; } };
// A player bot. Like Player, IsInWater/IsUnderwater are the environment flags
// the server keeps on relocation (no WorldPosition query).
struct GridMapLiquidData { float level = 0; unsigned type_flags = 0; };
#define MAP_LIQUID_TYPE_MAGMA 1
#define MAP_LIQUID_TYPE_SLIME 4
#define SMOOTH_PATH_STEP_SIZE 2.0f
#define MAX_POINT_PATH_LENGTH 256
struct Terrain
{
    bool IsSwimmable(float x, float y, float z, float = 1.5f, GridMapLiquidData* data = nullptr) const
    {
        float level;
        bool const ok = gLiquid && gLiquid->Level(0, x, y, level) && level > z;
        if (data) { data->level = ok ? level : 0; data->type_flags = 0; }
        return ok;
    }
};
class Unit
{
public:
    bool CanSwim() const { return true; }
    Terrain const* GetTerrain() const { static Terrain terrain; return &terrain; }
    struct ModelMap { bool FindCollisionModel(float,float,float,float,float,float) const { return false; } };
    ModelMap const* GetMap() const { static ModelMap map; return &map; }
    WorldPosition pos;
    MovementInfo m_movementInfo;
    MoveSpline* movespline = nullptr;
    TypeID GetTypeId() const { return TYPEID_PLAYER; }
    bool IsInWater() const { bool h; return LiquidDelta(pos.mapid, pos.coord_x, pos.coord_y, pos.coord_z + 0.01f, h) > 0 && h; }
    bool IsUnderwater() const { bool h; return LiquidDelta(pos.mapid, pos.coord_x, pos.coord_y, pos.coord_z, h) > 20 && h; }
    bool HasMovementFlag(MovementFlags f) const { return m_movementInfo.HasMovementFlag(f); }
    bool IsFlying() const { return false; }
    bool IsFreeFlying() const { return false; }
    void* GetTransport() const { return nullptr; }
    bool IsDead() const { return true; }
    uint32 GetLevel() const { return 1; }
    uint32 GetMapId() const { return pos.getMapId(); }
    float GetAttackDistance(Unit const*) const { return 0.0f; }
    bool CanAttackOnSight(Unit const*) const { return false; }
    bool IsWithinLOSInMap(Unit const*) const { return false; }
};
WorldPosition::WorldPosition(Unit const* u) : WorldPosition(u->pos) {}
struct ObjectGuid { bool IsCreature() const { return false; } };
typedef std::pair<WorldPosition, float> HazardPosition;
enum class BotState { BOT_STATE_COMBAT };
struct UntypedValue { virtual ~UntypedValue() {} };
struct PossibleTargetsValue : UntypedValue
{
    std::list<ObjectGuid> const* CachedTargets() const { return nullptr; }
};
class AiObjectContext
{
public:
    UntypedValue* GetUntypedValue(char const*) { return nullptr; }
    bool HasValue(char const*) const { return false; }
};
class PlayerbotAI
{
public:
    Unit* bot = nullptr;
    AiObjectContext ctx;
    AiObjectContext* GetAiObjectContext() { return &ctx; }
    bool IsStateActive(BotState) const { return false; }
    Unit* GetBot() const { return bot; }
    Unit* GetUnit(ObjectGuid) const { return nullptr; }
};
#define AI_VALUE_LAZY(type, name) type()
#define AI_VALUE(type, name) type()
struct PlayerbotAIConfig { float reactDistance = 150.0f; float targetPosRecalcDistance = 0.1f; };
static PlayerbotAIConfig sPlayerbotAIConfig;
struct ServerFacade { bool IsUnderwater(Unit const* u) const { return u->IsUnderwater(); } };
static ServerFacade sServerFacade;

enum class PathNodeType : uint8 { NODE_PREPATH = 0, NODE_PATH = 1, NODE_NODE = 2, NODE_AREA_TRIGGER = 3, NODE_TRANSPORT = 4, NODE_FLIGHTPATH = 5, NODE_TELEPORT = 6, NODE_STATIC_PORTAL = 7 };
struct PathNodePoint
{
    WorldPosition point; PathNodeType type = PathNodeType::NODE_PATH; uint32 entry = 0;
    bool operator==(PathNodePoint const& p) const { return point == p.point && type == p.type && entry == p.entry; }
    bool isWalkable() const { return (uint8)type <= (uint8)PathNodeType::NODE_NODE; }
};

class TravelPath
{
public:
    std::vector<PathNodePoint> fullPath;
    bool startSnap = false;
    bool surfaceLifted = false;
    bool HasStartSnap() const { return startSnap; }
    bool IsSurfaceLifted() const { return surfaceLifted; }
    void MarkSurfaceLifted() { surfaceLifted = true; }
    std::vector<PathNodePoint>& getPath() { return fullPath; }
    WorldPosition getFront() { return fullPath.front().point; }
    std::vector<WorldPosition> getPointPath() { std::vector<WorldPosition> r; for (auto& p : fullPath) r.push_back(p.point); return r; }
    bool cutTo(PathNodePoint point, bool including);
    bool shouldMoveToNextPoint(WorldPosition startPos, std::vector<PathNodePoint>::iterator beg, std::vector<PathNodePoint>::iterator ed, std::vector<PathNodePoint>::iterator p, float& moveDist, float maxDist);
#ifdef WPR_OLD_SIGNATURE
    std::vector<PathNodePoint>::iterator getNextPoint(WorldPosition startPos, float maxDist, bool onTransport);
    std::vector<PathNodePoint>::iterator getNextPoint(WorldPosition startPos, float maxDist, bool onTransport, Unit const*) { return getNextPoint(startPos, maxDist, onTransport); }
#else
    std::vector<PathNodePoint>::iterator getNextPoint(WorldPosition startPos, float maxDist, bool onTransport, Unit const* mover = nullptr);
#endif
#ifdef WPR_LOCAL_PULL_SIGNATURE
    void ClipPath(PlayerbotAI* ai, Unit* mover, bool ignoreEnemyTargets, bool localPullSafety = true);
#else
    void ClipPath(PlayerbotAI* ai, Unit* mover, bool ignoreEnemyTargets);
#endif
};
// Elevator stops need GameObject templates; none on these routes.
static bool IsVerticalElevatorStop(std::vector<PathNodePoint>::const_iterator, std::vector<PathNodePoint>::const_iterator) { return false; }

// This fixture only has dead ghosts. Living-bot assessment and the native
// recovery gate are compiled/exercised by LocalPullSafetyRegressionTest.py.
// Keep those services unavailable here; fail if a water scenario ever tries
// to use them, rather than silently treating a living route as safe.
namespace ai { namespace local_pull {
inline bool Applies(PlayerbotAI* ai)
{
    MANGOS_ASSERT(ai->GetBot()->IsDead());
    return false;
}
inline Point Position(Unit const* u) { return {u->pos.getX(), u->pos.getY(), u->pos.getZ()}; }
struct Assessment
{
    Assessment(PlayerbotAI*, std::list<ObjectGuid> const&) { MANGOS_ASSERT(false); }
    bool Empty() const { MANGOS_ASSERT(false); return false; }
    float WalkFraction(Point,Point) { MANGOS_ASSERT(false); return 0.0f; }
};
} }
using namespace ai;
#include "route_fragment.inc"

// ---------------------------------------------------------------- driver ---
static int failures = 0;
#define CHECK(expr) do { if (!(expr)) { std::printf("  FAIL line %d: %s\n", __LINE__, #expr); ++failures; } } while (0)

static TravelPath Route(std::vector<WorldPosition> const& pts, std::vector<PathNodeType> const& types = {}, uint32 entry = 0)
{
    TravelPath t;
    for (size_t i = 0; i < pts.size(); ++i)
        t.fullPath.push_back(PathNodePoint{ pts[i], i < types.size() ? types[i] : PathNodeType::NODE_PATH,
            (i < types.size() && types[i] == PathNodeType::NODE_TRANSPORT) ? entry : 0 });
    return t;
}
static long NextIndex(TravelPath t, WorldPosition bot, bool onTransport = false)
{
    Unit u; u.pos = bot; // ClipPath passes the mover
    return long(t.getNextPoint(bot, 0.0f, onTransport, &u) - t.fullPath.begin());
}

// One MoveTo2 tick: ClipPath from the live position, then MoveTo2's
// production surface-lift block (lift_block.inc).
static TravelPath Leg(TravelPath route, Unit& bot, WorldPosition const& endPos)
{
    PlayerbotAI ai; ai.bot = &bot;
    route.ClipPath(&ai, &bot, false);
    TravelPath movePath = route;
    if (movePath.fullPath.empty())
        return movePath;
#include "lift_block.inc"
    (void)td31WaterAdj;
    return movePath;
}

// DispatchMovement's production GHOST_WATER_PATH_PROGRESS block
// (guard_block.inc) for a bot at rest: true when it refuses the leg.
static bool DispatchRefuses(TravelPath movePath, Unit* bot, WorldPosition const* requestEnd)
{
    std::vector<WorldPosition> path = movePath.getPointPath();
    bool const startSnap = movePath.HasStartSnap();
    (void)path; (void)startSnap; (void)bot; (void)requestEnd;
    auto run = [&]() -> bool
    {
#include "guard_block.inc"
        return true;
    };
    return !run();
}
static bool DispatchRefuses(TravelPath const& movePath, WorldPosition const& botPos, WorldPosition const& request)
{
    Unit u; u.pos = botPos;
    return DispatchRefuses(movePath, &u, &request);
}

// Where the mover ends after a launched leg: its last point. A point that
// MoveTo2 lifted onto the surface (level + 0.5) leaves a swimmer at swim
// depth (level - 2), as the Lordamere ghosts stand at 30.93 under 32.93.
static WorldPosition Arrive(WorldPosition p)
{
    float const w = p.getWaterLevel();
    if (w > -100000.0f && std::fabs(p.getZ() - (w + 0.5f)) < 0.01f)
        p.setZ(w - 2.0f);
    return p;
}

struct Walk { int ticks = 0, refused = 0, fake = 0; bool arrived = false; WorldPosition end; };
// Repeats MoveTo2 ticks on the stored route. "fake" counts legs that were
// dispatched (reported as movement) but left the bot where it was.
static Walk Simulate(TravelPath const& route, WorldPosition start, WorldPosition dest, int maxTicks, float arriveXY = 2.0f, bool verbose = false)
{
    Walk w; Unit bot; bot.pos = start;
    for (w.ticks = 0; w.ticks < maxTicks; ++w.ticks)
    {
        if (std::sqrt(bot.pos.sqDistance2d(dest)) <= arriveXY) { w.arrived = true; break; }
        TravelPath const legPath = Leg(route, bot, dest);
        auto leg = TravelPath(legPath).getPointPath();
        if (leg.empty()) break;
        if (DispatchRefuses(legPath, &bot, &dest)) { ++w.refused; break; }
        WorldPosition const next = Arrive(leg.back());
        if (verbose) std::printf("    tick %d bot %.2f,%.2f,%.2f leg %zu%s -> %.2f,%.2f,%.2f\n", w.ticks, bot.pos.getX(), bot.pos.getY(), bot.pos.getZ(), leg.size(), legPath.IsSurfaceLifted() ? " lifted" : "", leg.back().getX(), leg.back().getY(), leg.back().getZ());
        if (std::sqrt(next.sqDistance(bot.pos)) < 0.1f) ++w.fake; // launched, moved nothing
        if (w.fake >= 3) break;
        bot.pos = next;
    }
    w.end = bot.pos;
    return w;
}

static void SyntheticScenarios()
{
    std::puts("synthetic scenarios");
    NoLiquid dry; FlatLiquid lake(0.0f);

    // P1-a (review): underwater route to an underwater destination keeps its
    // order and heights; the clip starts at (5,0,-5) like before.
    {
        gLiquid = &lake;
        TravelPath r = Route({ {0,0,0,-5}, {0,5,0,-5}, {0,5,0,-15}, {0,0,0,-15}, {0,-10,0,-15} });
        WorldPosition bot(0, 0, 0, -5);
        CHECK(NextIndex(r, bot) == 1);
        Unit u; u.pos = bot; PlayerbotAI ai; ai.bot = &u; TravelPath c = r; c.ClipPath(&ai, &u, false);
        CHECK(!c.fullPath.empty() && c.fullPath.front().point == WorldPosition(0, 5, 0, -5));
        CHECK(c.fullPath.size() == 4);
    }
    // P1-a with the destination ashore (surface route): still no skipping.
    {
        gLiquid = &lake;
        TravelPath r = Route({ {0,0,0,-5}, {0,5,0,-5}, {0,5,0,-15}, {0,0,0,-15}, {0,-10,0,-15}, {0,-20,0,1} });
        CHECK(NextIndex(r, WorldPosition(0, 0, 0, -5)) == 1);
        // At the surface above index 0 and 3: route order wins. Standing above
        // index 0 counts as reaching it (the old 3D rule stayed on index 0,
        // the Lordamere fault); the detour (index 1, 2) is kept and nothing
        // jumps to index 3 or 4.
        CHECK(NextIndex(r, WorldPosition(0, 0, 0, -2)) == 1);
        Unit u; u.pos = WorldPosition(0, 0, 0, -2); PlayerbotAI ai; ai.bot = &u; TravelPath c = r; c.ClipPath(&ai, &u, false);
        CHECK(!c.fullPath.empty() && c.fullPath.front().point == WorldPosition(0, 5, 0, -5));
    }
    // P1-b (review): transport nodes before later walk points below.
    {
        gLiquid = &lake;
        TravelPath r = Route({ {0,0,0,0}, {0,0,0,0}, {0,0,0,-20}, {0,0,0,-20}, {0,10,0,-20} },
            { PathNodeType::NODE_PATH, PathNodeType::NODE_TRANSPORT, PathNodeType::NODE_TRANSPORT, PathNodeType::NODE_PATH, PathNodeType::NODE_PATH }, 176495);
        CHECK(NextIndex(r, WorldPosition(0, 0, 0, -1)) == 0);
        CHECK(NextIndex(r, WorldPosition(0, 0, 0, 0.5f)) == 0);
        Unit u; u.pos = WorldPosition(0, 0, 0, -1); PlayerbotAI ai; ai.bot = &u; TravelPath c = r; c.ClipPath(&ai, &u, false);
        if (getenv("WPR_VERBOSE")) for (auto& p : c.fullPath) std::printf("    clip %d %.1f,%.1f,%.1f\n", int(p.type), p.point.getX(), p.point.getY(), p.point.getZ());
        CHECK(c.fullPath.size() == 2 && c.fullPath[0].type == PathNodeType::NODE_PATH && c.fullPath[1].type == PathNodeType::NODE_TRANSPORT);
    }
    // P2 (first review): native buildSurfaceSwimPath start/up/over/end to an
    // underwater goal, start deep. The first leg is the pure ascent.
    {
        gLiquid = &lake;
        WorldPosition const end(0, 20, 0, -10);
        TravelPath r = Route({ {0,0,0,-10}, {0,0,0,-1}, {0,20,0,-1}, end });
        Unit u; u.pos = WorldPosition(0, 0, 0, -10);
        TravelPath leg = Leg(r, u, end);
        CHECK(leg.fullPath.size() == 1 && leg.fullPath.back().point.getZ() == -1.0f && !leg.IsSurfaceLifted());
        CHECK(!DispatchRefuses(leg, u.pos, end));
        Walk w = Simulate(r, u.pos, end, 10, 0.5f, getenv("WPR_VERBOSE") != nullptr);
        CHECK(w.arrived && w.refused == 0 && w.fake == 0);
    }
    // P1 re-review, finding 1 (exact counterexample): the same native route
    // starting in the shallow band, start (0,0,-2), up (0,0,-1),
    // over (20,0,-1), end (20,0,-10), water 0. The bot is in water and not
    // under water; the ascent to -1 must still be dispatched.
    {
        gLiquid = &lake;
        WorldPosition const end(0, 20, 0, -10);
        TravelPath r = Route({ {0,0,0,-2}, {0,0,0,-1}, {0,20,0,-1}, end });
        Unit u; u.pos = WorldPosition(0, 0, 0, -2);
        CHECK(u.pos.isInWater() && !u.pos.isUnderWater());
        TravelPath leg = Leg(r, u, end);
        CHECK(leg.fullPath.size() == 1 && leg.fullPath.back().point == WorldPosition(0, 0, 0, -1) && !leg.IsSurfaceLifted());
        CHECK(!DispatchRefuses(leg, u.pos, end));
        Walk w = Simulate(r, u.pos, end, 10, 0.5f, getenv("WPR_VERBOSE") != nullptr);
        CHECK(w.arrived && w.refused == 0 && w.fake == 0);
    }
    // Ascent from depth to a destination ashore (water to land).
    {
        gLiquid = &lake;
        WorldPosition const shore(0, 30, 0, 2);
        TravelPath r = Route({ {0,0,0,-10}, {0,0,0,-1}, {0,20,0,-1}, {0,28,0,0.5f}, shore });
        WorldPosition const bot(0, 0, 0, -10);
        Unit u; u.pos = bot;
        TravelPath leg = Leg(r, u, shore);
        CHECK(!leg.fullPath.empty() && std::sqrt(leg.fullPath.front().point.sqDistance2d(bot)) < 0.1f && leg.fullPath.front().point.getZ() > bot.getZ());
        CHECK(!DispatchRefuses(leg, bot, shore));
    }
    // The shallow-band ascent toward a destination ashore: "up" at -1 is in
    // water but not under water, so it is not lifted and is dispatched.
    {
        gLiquid = &lake;
        WorldPosition const shore(0, 30, 0, 2);
        TravelPath r = Route({ {0,0,0,-2}, {0,0,0,-1}, {0,20,0,-1}, {0,28,0,0.5f}, shore });
        WorldPosition const bot(0, 0, 0, -2);
        Unit u; u.pos = bot;
        TravelPath leg = Leg(r, u, shore);
        CHECK(!leg.fullPath.empty() && !leg.IsSurfaceLifted());
        CHECK(!DispatchRefuses(leg, bot, shore));
    }
    // Dive: a swimmer at the surface whose leg goes straight down (route to an
    // underwater goal further away) is dispatched.
    {
        gLiquid = &lake;
        WorldPosition const goal(0, 15, 0, -12);
        TravelPath r = Route({ {0,0,0,-2}, {0,0,0,-12}, goal });
        WorldPosition const bot(0, 0, 0, -2);
        Unit u; u.pos = bot;
        TravelPath leg = Leg(r, u, goal);
        CHECK(!leg.fullPath.empty() && leg.fullPath.front().point.getZ() < bot.getZ());
        CHECK(!DispatchRefuses(leg, bot, goal));
    }
    // A lifted surface point straight above a bot deep under water is a real
    // ascent (vertical escape) and is kept.
    {
        gLiquid = &lake;
        TravelPath leg = Route({ {0,0,0,0.5f} }); leg.MarkSurfaceLifted();
        CHECK(!DispatchRefuses(leg, WorldPosition(0, 0, 0, -8), WorldPosition(0, 40, 0, 3)));
    }
    // Land: none of the rules apply. P1 re-review, finding 2 (exact
    // counterexample): no liquid, bot (0,0,12), route (0,0,10) -> (10,0,5)
    // -> (20,0,0). No WorldPosition water query in getNextPoint, with or
    // without a mover, nor in ClipPath.
    {
        gLiquid = &dry;
        TravelPath r = Route({ {0,0,0,10}, {0,10,0,5}, {0,20,0,0} });
        WorldPosition const bot(0, 0, 0, 12);
        gWaterQueries = 0;
        CHECK(NextIndex(r, bot) == 0); // as before the fix
        CHECK(gWaterQueries == 0);
        gWaterQueries = 0;
        { TravelPath t = r; t.getNextPoint(bot, 0.0f, false); }
        CHECK(gWaterQueries == 0);
        gWaterQueries = 0;
        { Unit u; u.pos = bot; PlayerbotAI ai; ai.bot = &u; TravelPath c = r; c.ClipPath(&ai, &u, false); }
        CHECK(gWaterQueries == 0);
        // Horizontally between two points below the bot: the 2D fallback would
        // pick index 1, the land rule (3D) keeps index 0, without a query.
        gWaterQueries = 0;
        CHECK(NextIndex(r, WorldPosition(0, 4, 0, 30)) == 0);
        CHECK(gWaterQueries == 0);
        CHECK(!DispatchRefuses(Route({ {0,0,0,14} }), bot, WorldPosition(0, 20, 0, 0)));
    }
    // ROUTE_ORDER_JOIN_20261121: a ridge vertex closer in 3D than the road
    // does not become the spline target. The detour stays in front of it.
    {
        gLiquid = &dry;
        TravelPath r = Route({ {0,-80,0,75}, {0,-200,-80,70}, {0,-200,400,60}, {0,15,20,95} });
        CHECK(NextIndex(r, WorldPosition(0, 0, 0, 75)) == 0);
        // Already on the far vertex: resume there, do not walk the detour back.
        CHECK(NextIndex(r, WorldPosition(0, 15, 20, 95)) == 3);
    }
    // Beside a segment, the next route point is the segment end.
    {
        gLiquid = &dry;
        TravelPath r = Route({ {0,0,0,0}, {0,10,0,0}, {0,20,0,0}, {0,30,0,0} });
        CHECK(NextIndex(r, WorldPosition(0, 15, 1, 0)) == 2);
    }
    // ROUTE_CLIP_GAP_20261121: a vertex 0.81 yard above the bot, then the road
    // 20 yards on. The raw compare against sqDistance kept only the overhead
    // vertex. The road stays. A long climb past 52 degrees does not, a short
    // stair does, and a drop is not treated as a climb.
    {
        gLiquid = &dry;
        Unit u; u.pos = WorldPosition(0, 0, 0, 75.0f);
        PlayerbotAI ai; ai.bot = &u;
        TravelPath road = Route({ {0,0,0,75.81f}, {0,20,0,75.0f}, {0,40,0,74.0f} });
        road.ClipPath(&ai, &u, false);
        CHECK(road.fullPath.size() >= 2 && road.fullPath[1].point.getY() == 20.0f);
        TravelPath climb = Route({ {0,0,0,76.0f}, {0,20,0,116.0f} });
        climb.ClipPath(&ai, &u, false);
        CHECK(climb.fullPath.size() == 1);
        TravelPath stair = Route({ {0,0,0,76.0f}, {0,2,0,79.0f} });
        stair.ClipPath(&ai, &u, false);
        CHECK(stair.fullPath.size() == 2);
        TravelPath drop = Route({ {0,0,0,90.0f}, {0,20,0,70.0f} });
        Unit d; d.pos = WorldPosition(0, 0, 0.2f, 90.0f);
        ai.bot = &d;
        drop.ClipPath(&ai, &d, false);
        CHECK(drop.fullPath.size() == 2);
    }
    // Lordamere vertices from navmesh tile 0003030 (vertex 8951 and the bed
    // below it), water 32.93, destination ashore.
    {
        FlatLiquid lordamere(32.9309f);
        gLiquid = &lordamere;
        WorldPosition const k(0, 929.333f, 924.533f, 25.254f), deeper(0, 925.067f, 925.067f, 13.004f), on(0, 905.0f, 945.0f, 13.5f), shore(0, 880.0f, 970.0f, 40.0f);
        TravelPath r = Route({ {0, 934.0f, 918.0f, 26.0f}, k, deeper, on, shore });
        WorldPosition const bot(0, 929.333f, 924.533f, 30.9309f);
        CHECK(bot.isInWater() && !bot.isUnderWater());
        Unit u; u.pos = bot;
        TravelPath leg = Leg(r, u, shore);
        CHECK(!leg.fullPath.empty() && std::sqrt(leg.fullPath.front().point.sqDistance2d(bot)) > 1.0f);
        Walk w = Simulate(r, bot, shore, 20);
        CHECK(w.arrived && w.fake == 0 && w.refused == 0);
        // The old selection's leg: vertex k lifted by MoveTo2 straight above
        // the surface swimmer. Refused, not reported as movement.
        TravelPath lifted = Route({ k });
        {
            TravelPath movePath = lifted; WorldPosition const endPos = shore;
#include "lift_block.inc"
            (void)td31WaterAdj;
            lifted = movePath;
        }
        CHECK(lifted.IsSurfaceLifted() && std::fabs(lifted.fullPath[0].point.getZ() - 33.4309f) < 0.001f);
        CHECK(DispatchRefuses(lifted, bot, shore));
    }
}

#ifdef WPR_NAVMESH
#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"
#include "DetourCommon.h"
struct MmapTileHeader { uint32 mmapMagic, dtVersion, mmapVersion, size, usesLiquids; };
struct GridMapFileHeader { uint32 mapMagic, versionMagic, areaMapOffset, areaMapSize, heightMapOffset, heightMapSize, liquidMapOffset, liquidMapSize, holesOffset, holesSize; };
struct GridMapLiquidHeader { uint32 fourcc; uint8 flags, liquidFlags; uint16 liquidType; uint8 offsetX, offsetY, width, height; float liquidLevel; };

// Liquid levels from the .map files, same cell math as GridMap.
struct MapLiquid : LiquidModel
{
    struct Grid { bool ok = false; uint8 globalFlags = 0, offX = 0, offY = 0, w = 0, h = 0; float level = 0; std::vector<uint8> flags; std::vector<float> map; };
    Grid grids[64][64];
    void Load(std::string const& dir)
    {
        for (int gy = 28; gy <= 32; ++gy) for (int gx = 28; gx <= 32; ++gx)
        {
            char fn[64]; std::snprintf(fn, sizeof(fn), "000%02d%02d.map", gy, gx);
            FILE* f = std::fopen((dir + fn).c_str(), "rb");
            if (!f) continue;
            GridMapFileHeader fh; GridMapLiquidHeader lh;
            if (std::fread(&fh, sizeof(fh), 1, f) == 1 && fh.liquidMapOffset)
            {
                std::fseek(f, fh.liquidMapOffset, SEEK_SET);
                if (std::fread(&lh, sizeof(lh), 1, f) == 1)
                {
                    Grid& g = grids[gx][gy];
                    g.ok = true; g.globalFlags = lh.liquidFlags; g.offX = lh.offsetX; g.offY = lh.offsetY; g.w = lh.width; g.h = lh.height; g.level = lh.liquidLevel;
                    if (!(lh.flags & 0x01)) { std::vector<uint16> e(256); std::fread(e.data(), 2, 256, f); g.flags.resize(256); std::fread(g.flags.data(), 1, 256, f); }
                    if (!(lh.flags & 0x02)) { g.map.resize(size_t(g.w) * g.h); std::fread(g.map.data(), 4, g.map.size(), f); }
                }
            }
            std::fclose(f);
        }
    }
    bool Level(uint32, float x, float y, float& l) const override
    {
        float const S = 533.3333f;
        int gx = int(32 - y / S), gy = int(32 - x / S);
        if (gx < 0 || gx > 63 || gy < 0 || gy > 63) return false;
        Grid const& g = grids[gx][gy];
        if (!g.ok) return false;
        float cx = 128 * (32 - x / S), cy = 128 * (32 - y / S);
        int xi = int(cx) & 127, yi = int(cy) & 127;
        uint8 type = g.flags.empty() ? g.globalFlags : g.flags[(xi >> 3) * 16 + (yi >> 3)];
        if (!type) return false;
        int lx = xi - g.offY, ly = yi - g.offX;
        if (lx < 0 || lx >= g.h || ly < 0 || ly >= g.w) return false;
        l = g.map.empty() ? g.level : g.map[size_t(lx) * g.w + ly];
        return true;
    }
};

static bool NavmeshRoute(std::string const& mmaps, WorldPosition from, WorldPosition to, std::vector<WorldPosition>& out, int& polyCount)
{
    FILE* f = std::fopen((mmaps + "000.mmap").c_str(), "rb");
    if (!f) return false;
    dtNavMeshParams params; std::fread(&params, sizeof(params), 1, f); std::fclose(f);
    dtNavMesh* mesh = dtAllocNavMesh();
    if (dtStatusFailed(mesh->init(&params))) return false;
    char const* tiles[] = { "0002929", "0002930", "0003029", "0003030", "0003129", "0003130" };
    for (char const* t : tiles)
    {
        f = std::fopen((mmaps + t + ".mmtile").c_str(), "rb");
        if (!f) return false;
        MmapTileHeader h; std::fread(&h, sizeof(h), 1, f);
        unsigned char* d = (unsigned char*)dtAlloc(h.size, DT_ALLOC_PERM); std::fread(d, h.size, 1, f); std::fclose(f);
        if (dtStatusFailed(mesh->addTile(d, h.size, DT_TILE_FREE_DATA, 0, nullptr))) return false;
    }
    dtNavMeshQuery* q = dtAllocNavMeshQuery(); q->init(mesh, 65535);
    dtQueryFilter flt; flt.setIncludeFlags(0x01 | 0x08); flt.setExcludeFlags(0); // player: ground + water
    float s[3] = { from.getY(), from.getZ(), from.getX() }, e[3] = { to.getY(), to.getZ(), to.getX() }, ext[3] = { 3, 5, 3 };
    dtPolyRef sp = 0, ep = 0; float ns[3], ne[3];
    q->findNearestPoly(s, ext, &flt, &sp, ns); q->findNearestPoly(e, ext, &flt, &ep, ne);
    if (!sp || !ep) return false;
    static dtPolyRef polys[4096]; int np = 0;
    if (dtStatusFailed(q->findPath(sp, ep, ns, ne, &flt, polys, &np, 4096))) return false;
    static float pts[3 * 1024]; unsigned char fl[1024]; dtPolyRef refs[1024]; int n = 0;
    q->findStraightPath(ns, ne, polys, np, pts, fl, refs, &n, 1024);
    for (int i = 0; i < n; ++i) out.emplace_back(0, pts[i * 3 + 2], pts[i * 3], pts[i * 3 + 1]);
    polyCount = np;
    return n > 1;
}


// ---- Machine-driven planner (GHOST_STEEP_START_POCKET_20261120) -------------
// The core PathFinder steps for a player bot with AiPlayerbot.ExcludeSteepSlopes
// (live config): getPolyByLocation (extents 5/10/5, nothing more than 3 yd
// above), the BOT_STEEP_SLOPES_C1 tie rule, findPath with NAV_STEEP_SLOPES
// excluded, the production GHOST_STEEP_START_POCKET block from PathFinder.cpp
// (pocket_block.inc) and findSmoothPath (2 yd steps), ported 1:1.
#define VERTEX_SIZE 3
#define MAX_PATH_LENGTH 256
#define STEEP_START_TIE_DIST 1.0f
#define INVALID_POLYREF 0
enum { NAV_GROUND = 0x01, NAV_MAGMA = 0x02, NAV_SLIME = 0x04, NAV_WATER = 0x08, NAV_STEEP_SLOPES = 0x10 };
static dtNavMesh* gMesh = nullptr;
static dtNavMeshQuery* gQuery = nullptr;
static bool LoadMesh(std::string const& mmaps)
{
    FILE* f = std::fopen((mmaps + "000.mmap").c_str(), "rb");
    if (!f) return false;
    dtNavMeshParams params; std::fread(&params, sizeof(params), 1, f); std::fclose(f);
    gMesh = dtAllocNavMesh();
    if (dtStatusFailed(gMesh->init(&params))) return false;
    char const* tiles[] = { "0002929", "0002930", "0003029", "0003030", "0003129", "0003130" };
    for (char const* t : tiles)
    {
        f = std::fopen((mmaps + t + ".mmtile").c_str(), "rb");
        if (!f) return false;
        MmapTileHeader h; std::fread(&h, sizeof(h), 1, f);
        unsigned char* d = (unsigned char*)dtAlloc(h.size, DT_ALLOC_PERM); std::fread(d, h.size, 1, f); std::fclose(f);
        if (dtStatusFailed(gMesh->addTile(d, h.size, DT_TILE_FREE_DATA, 0, nullptr))) return false;
    }
    gQuery = dtAllocNavMeshQuery();
    return dtStatusSucceed(gQuery->init(gMesh, 3072));
}
static bool InRangeYZX(const float* v1, const float* v2, float r, float h)
{
    float const dx = v2[0] - v1[0], dy = v2[1] - v1[1], dz = v2[2] - v1[2];
    return (dx * dx + dz * dz) < r * r && fabsf(dy) < h;
}
static uint32 FixupCorridor(dtPolyRef* path, uint32 npath, uint32 maxPath, const dtPolyRef* visited, uint32 nvisited)
{
    int32 furthestPath = -1, furthestVisited = -1;
    for (int32 i = npath - 1; i >= 0; --i)
    {
        bool found = false;
        for (int32 j = nvisited - 1; j >= 0; --j)
            if (path[i] == visited[j]) { furthestPath = i; furthestVisited = j; found = true; }
        if (found) break;
    }
    if (furthestPath == -1 || furthestVisited == -1) return npath;
    uint32 req = nvisited - furthestVisited;
    uint32 orig = uint32(furthestPath + 1) < npath ? furthestPath + 1 : npath;
    uint32 size = npath > orig ? npath - orig : 0;
    if (req + size > maxPath) size = maxPath - req;
    if (size) memmove(path + req, path + orig, size * sizeof(dtPolyRef));
    for (uint32 i = 0; i < req; ++i) path[i] = visited[(nvisited - 1) - i];
    return req + size;
}
static int FixupShortcuts(dtPolyRef* path, int npath)
{
    if (npath < 3) return npath;
    dtPolyRef neis[16]; int nneis = 0;
    const dtMeshTile* tile = nullptr; const dtPoly* poly = nullptr;
    if (dtStatusFailed(gMesh->getTileAndPolyByRef(path[0], &tile, &poly))) return npath;
    for (unsigned int k = poly->firstLink; k != DT_NULL_LINK; k = tile->links[k].next)
        if (tile->links[k].ref && nneis < 16) neis[nneis++] = tile->links[k].ref;
    int cut = 0;
    for (int i = std::min(6, npath) - 1; i > 1 && cut == 0; i--)
        for (int j = 0; j < nneis; j++) if (path[i] == neis[j]) { cut = i; break; }
    if (cut > 1) { int offset = cut - 1; npath -= offset; for (int i = 1; i < npath; i++) path[i] = path[i + offset]; }
    return npath;
}
static bool SteerTarget(const float* startPos, const float* endPos, const dtPolyRef* path, uint32 pathSize, float* steerPos, unsigned char& flag)
{
    float steerPath[9]; unsigned char flags[3]; dtPolyRef polys[3]; int n = 0;
    if (dtStatusFailed(gQuery->findStraightPath(startPos, endPos, path, pathSize, steerPath, flags, polys, &n, 3)) || !n) return false;
    int ns = 0;
    while (ns < n) { if ((flags[ns] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) || !InRangeYZX(&steerPath[ns * 3], startPos, 0.4f, 1000.0f)) break; ns++; }
    if (ns >= n) return false;
    dtVcopy(steerPos, &steerPath[ns * 3]); steerPos[1] = startPos[1]; flag = flags[ns];
    return true;
}
static int SmoothPath(dtQueryFilter const& filter, const float* startPos, const float* endPos, const dtPolyRef* polyPath, uint32 polyPathSize, float* out, uint32 maxPoints)
{
    uint32 n = 0; dtPolyRef polys[MAX_PATH_LENGTH]; memcpy(polys, polyPath, sizeof(dtPolyRef) * polyPathSize); uint32 npolys = polyPathSize;
    float iterPos[3], targetPos[3];
    if (dtStatusFailed(gQuery->closestPointOnPolyBoundary(polys[0], startPos, iterPos))) return 0;
    if (dtStatusFailed(gQuery->closestPointOnPolyBoundary(polys[npolys - 1], endPos, targetPos))) return 0;
    dtVcopy(&out[n * 3], iterPos); n++;
    while (npolys && n < maxPoints)
    {
        float steerPos[3]; unsigned char flag = 0;
        if (!SteerTarget(iterPos, targetPos, polys, npolys, steerPos, flag)) break;
        bool const endOfPath = (flag & DT_STRAIGHTPATH_END) != 0;
        float delta[3]; dtVsub(delta, steerPos, iterPos);
        float len = sqrtf(dtVdot(delta, delta));
        if (endOfPath && len < 2.0f) len = 1.0f; else if (len < 8.0f) len = 2.0f / len; else len = 8.0f / len;
        float moveTgt[3]; dtVmad(moveTgt, iterPos, delta, len);
        float result[3]; dtPolyRef visited[16]; int nvisited = 0;
        if (dtStatusFailed(gQuery->moveAlongSurface(polys[0], iterPos, moveTgt, &filter, result, visited, &nvisited, 16))) return 0;
        npolys = FixupCorridor(polys, npolys, MAX_PATH_LENGTH, visited, nvisited);
        npolys = FixupShortcuts(polys, npolys);
        gQuery->getPolyHeight(polys[0], result, &result[1]);
        result[1] += 0.5f;
        dtVcopy(iterPos, result);
        if (endOfPath && InRangeYZX(iterPos, steerPos, 0.4f, 1.0f))
        {
            if (dtStatusSucceed(gQuery->getPolyHeight(polys[0], targetPos, &targetPos[1]))) { targetPos[1] += 0.5f; dtVcopy(iterPos, targetPos); }
            if (n < maxPoints) { dtVcopy(&out[n * 3], iterPos); n++; }
            break;
        }
        if (n < maxPoints) { dtVcopy(&out[n * 3], iterPos); n++; }
    }
    return int(n);
}
struct Vector3 {
 float x,y,z; Vector3(float x,float y,float z):x(x),y(y),z(z){}
 Vector3 operator-(Vector3 const& b)const{return {x-b.x,y-b.y,z-b.z};}
 Vector3 operator+(Vector3 const& b)const{return {x+b.x,y+b.y,z+b.z};}
 Vector3 operator*(float t)const{return {x*t,y*t,z*t};}
 float length()const{return std::sqrt(x*x+y*y+z*z);}
 operator WorldPosition() const { return WorldPosition(0,x,y,z); }
};
using PointsArray = std::vector<WorldPosition>;
using PathType = int;
struct Planner
{
    dtNavMesh* m_navMesh = gMesh;
    dtNavMeshQuery* m_navMeshQuery = gQuery;
    dtQueryFilter m_filter;
    int m_type = 0;
    bool m_smoothPathStalled = false;
    uint32 m_pointPathLimit = MAX_POINT_PATH_LENGTH;
    PointsArray m_pathPoints;
    dtStatus findSmoothPath(const float* a,const float* b,const dtPolyRef* refs,uint32 count,float* out,int* n,uint32 limit)
    { *n=SmoothPath(m_filter,a,b,refs,count,out,limit);return *n>1?DT_SUCCESS:DT_FAILURE; }
    dtPolyRef getPolyByLocation(const float* point,float* distance,uint32,unsigned short exclude)
    { return PolyByLocation(point,distance,exclude); }
    bool swimLineCutsTerrain(Vector3 const&, Vector3 const&) const { return false; }
    bool buildSurfaceSwimPath(Vector3 const& start, Vector3 const& end)
    {
        float length = std::hypot(end.x - start.x, end.y - start.y);
        int steps = std::max(1, int(std::ceil(length)));
        for (int i = 0; i <= steps; ++i)
        {
            float const t = float(i) / steps, x = start.x + t * (end.x - start.x), y = start.y + t * (end.y - start.y);
            float level;
            if (!gLiquid || !gLiquid->Level(0, x, y, level) || level <= start.z)
                return false;
        }
        float startLevel = 0, endLevel = 0;
        gLiquid->Level(0, start.x, start.y, startLevel);
        gLiquid->Level(0, end.x, end.y, endLevel);
        m_pathPoints = {WorldPosition(0,start.x,start.y,start.z),
            WorldPosition(0,start.x,start.y,std::max(start.z,startLevel-1)),
            WorldPosition(0,end.x,end.y,std::max(end.z,endLevel-1)), WorldPosition(0,end.x,end.y,end.z)};
        m_polyLength = 0;
        return true;
    }
    dtPolyRef m_pathPolyRefs[MAX_PATH_LENGTH];
    uint32 m_polyLength = 0;
    bool noSteepSlopes() const { return true; }
    dtPolyRef PolyByLocation(const float* point, float* distance, unsigned short exclude)
    {
        dtQueryFilter f; f.setIncludeFlags(NAV_GROUND | NAV_WATER); f.setExcludeFlags(exclude);
        float extents[3] = { 5.0f, 10.0f, 5.0f }, closest[3]; dtPolyRef ref = 0;
        if (dtStatusFailed(m_navMeshQuery->findNearestPoly(point, extents, &f, &ref, closest)) || !ref || closest[1] > point[1] + 3.0f) return 0;
        *distance = dtVdist(closest, point);
        return ref;
    }
    // true: corridor reaches the destination polygon.
    bool Plan(WorldPosition const& from, WorldPosition const& to, std::vector<WorldPosition>& points)
    {
        points.clear(); m_polyLength = 0;
        m_filter.setIncludeFlags(NAV_GROUND | NAV_WATER); m_filter.setExcludeFlags(NAV_STEEP_SLOPES);
        float startPoint[3] = { from.getY(), from.getZ(), from.getX() }, endPoint[3] = { to.getY(), to.getZ(), to.getX() };
        float distToStartPoly = 0, distToEndPoly = 0;
        dtPolyRef startPoly = PolyByLocation(startPoint, &distToStartPoly, 0);
        dtPolyRef endPoly = PolyByLocation(endPoint, &distToEndPoly, NAV_STEEP_SLOPES);
        if (!startPoly || !endPoly) return false;
        bool startOnSteep = false;
        unsigned short flags = 0;
        if (dtStatusSucceed(m_navMesh->getPolyFlags(startPoly, &flags)) && (flags & NAV_STEEP_SLOPES))
        {
            float distToNormal = 0; dtPolyRef normal = PolyByLocation(startPoint, &distToNormal, NAV_STEEP_SLOPES);
            if (normal && distToNormal <= distToStartPoly + STEEP_START_TIE_DIST) { startPoly = normal; distToStartPoly = distToNormal; }
            else startOnSteep = true;
        }
        if (dtStatusFailed(m_navMeshQuery->findPath(startPoly, endPoly, startPoint, endPoint, &m_filter, m_pathPolyRefs, (int*)&m_polyLength, MAX_PATH_LENGTH)) || !m_polyLength)
            return false;
        Unit source; source.pos = from;
        Unit const* m_sourceUnit = &source;
        Vector3 const startPos(from.getX(), from.getY(), from.getZ());
#include "pocket_block.inc"
        (void)startOnSteep;
        static float pts[MAX_POINT_PATH * 3];
        uint32 const limit = std::min<uint32>(MAX_POINT_PATH, uint32(from.distance(to) / 2.0f));
#ifdef WPR_POCKET_SWIM
        if (!pocketSwimPrefix.empty()) // only newly substituted corridors; preserve native actual-steep starts
            for (uint32 i = 0; i < m_polyLength; ++i)
            {
                unsigned short flags = 0;
                m_navMesh->getPolyFlags(m_pathPolyRefs[i], &flags);
                CHECK(!(flags & NAV_STEEP_SLOPES));
            }
        float const* pointStart = pocketSwimPrefix.empty() ? startPoint : pocketStartPoint;
        points = pocketSwimPrefix;
#else
        float const* pointStart = startPoint;
#endif
        int const n = SmoothPath(m_filter, pointStart, endPoint, m_pathPolyRefs, m_polyLength, pts, limit);
        for (int i = 0; i < n; ++i) points.emplace_back(0, pts[i * 3 + 2], pts[i * 3], pts[i * 3 + 1]);
        return m_pathPolyRefs[m_polyLength - 1] == endPoly;
    }
    static constexpr uint32 MAX_POINT_PATH = 256;
};

// Re-plans every AI tick from the live position (TD30 rejects the old path
// when the bed is far below), ClipPath + lift + guard from production, and
// moves the bot along the launched spline for one tick. MovePath points are
// clamped to swim depth as Player::UpdateAllowedPositionZ does for a unit
// without water walking (ResolveWalkZ in DispatchMovement).
// The swim part ends at the first point of the first plan that lies outside
// the water (the shore exit); the replica has no ground model beyond it.
struct LiveWalk { int ticks = 0, refused = 0, partial = 0; bool ashore = false; WorldPosition end, shore; };
static LiveWalk LiveReplica(WorldPosition start, WorldPosition const& anchor, int maxTicks, bool verbose)
{
    LiveWalk w; Unit bot; bot.pos = start; Planner planner;
    {
        std::vector<WorldPosition> first;
        planner.Plan(start, anchor, first);
        for (auto const& p : first)
            if (!p.isInWater() && !p.isUnderWater()) { w.shore = p; break; }
    }
    float const step = 7.0f * 1.5f; // run speed x AI tick
    for (w.ticks = 0; w.ticks < maxTicks; ++w.ticks)
    {
        if (w.shore.getMapId() == 0 && w.shore.getX() != 0.0f && std::sqrt(bot.pos.sqDistance2d(w.shore)) <= 6.0f) { w.ashore = true; break; }
        std::vector<WorldPosition> pts;
        bool const complete = planner.Plan(bot.pos, anchor, pts);
        if (!complete) ++w.partial;
        if (pts.empty()) break;
        TravelPath const legPath = Leg(Route(pts), bot, anchor);
        auto leg = TravelPath(legPath).getPointPath();
        bool const refused = !leg.empty() && DispatchRefuses(legPath, &bot, &anchor);
        if (verbose) std::printf("    t%d bot %.2f,%.2f,%.2f path %zu%s leg %zu%s\n", w.ticks, bot.pos.getX(), bot.pos.getY(), bot.pos.getZ(),
            pts.size(), complete ? "" : " PARTIAL", leg.size(), refused ? " REFUSED" : "");
        if (leg.empty() || refused) { w.refused += refused; break; }
        std::vector<WorldPosition> spline{ bot.pos };
        for (WorldPosition p : leg)
        {
            float const level = p.getWaterLevel();
            if (leg.size() >= 1 && level > -100000.0f && p.getZ() > level - 2.0f) p.setZ(level - 2.0f);
            spline.push_back(p);
        }
        float budget = step; WorldPosition cur = bot.pos;
        for (size_t i = 1; i < spline.size() && budget > 0.0f; ++i)
        {
            float const d = cur.distance(spline[i]);
            if (d <= budget) { budget -= d; cur = spline[i]; continue; }
            float const f = budget / d;
            cur = WorldPosition(0, cur.getX() + (spline[i].getX() - cur.getX()) * f, cur.getY() + (spline[i].getY() - cur.getY()) * f,
                cur.getZ() + (spline[i].getZ() - cur.getZ()) * f);
            budget = 0.0f;
        }
        bot.pos = cur;
    }
    w.end = bot.pos;
    return w;
}

static void NavmeshScenario(std::string const& data)
{
    std::puts("real Lordamere navmesh (tiles 0002929..0003130, maps 0003029/0003030...)");
    MapLiquid* liquid = new MapLiquid(); liquid->Load(data + "maps/"); gLiquid = liquid;
    WorldPosition const alorian(0, 929.333f, 924.533f, 30.9309f), anchor(0, 516.194f, 1589.810f, 128.204f);
    std::vector<WorldPosition> pts; int polys = 0;
    bool const ok = NavmeshRoute(data + "mmaps/", alorian, anchor, pts, polys);
    CHECK(ok);
    if (!ok) return;
    std::printf("  route: %d polys, %zu corners, first %.3f,%.3f,%.3f then %.3f,%.3f,%.3f, water %.4f\n", polys, pts.size(),
        pts[0].getX(), pts[0].getY(), pts[0].getZ(), pts[1].getX(), pts[1].getY(), pts[1].getZ(), alorian.getWaterLevel());
    CHECK(alorian.isInWater() && !alorian.isUnderWater());
    CHECK(std::fabs(pts[0].getX() - 929.333f) < 0.01f && std::fabs(pts[0].getY() - 924.533f) < 0.01f && pts[0].getZ() < alorian.getZ());
    TravelPath route = Route(pts);
    // Densified copy, like a smoothed server path (points at most 4 yards apart).
    std::vector<WorldPosition> dense;
    for (size_t i = 0; i + 1 < pts.size(); ++i)
    {
        float d = std::sqrt(pts[i].sqDistance(pts[i + 1])); int steps = std::max(1, int(std::ceil(d / 4.0f)));
        for (int s = 0; s < steps; ++s) { float t = float(s) / steps;
            dense.emplace_back(0, pts[i].getX() + (pts[i + 1].getX() - pts[i].getX()) * t, pts[i].getY() + (pts[i + 1].getY() - pts[i].getY()) * t, pts[i].getZ() + (pts[i + 1].getZ() - pts[i].getZ()) * t); }
    }
    dense.push_back(pts.back());
    TravelPath denseRoute = Route(dense);
    for (auto* r : { &route, &denseRoute })
    {
        Walk w = Simulate(*r, alorian, anchor, 400, 3.0f, getenv("WPR_VERBOSE") != nullptr);
        bool const ashore = !w.end.isInWater();
        std::printf("  %s route (%zu pts): ticks %d, fake %d, refused %d, ended %.2f,%.2f,%.2f %s, arrived %d\n", r == &route ? "straight" : "dense", r->fullPath.size(),
            w.ticks, w.fake, w.refused, w.end.getX(), w.end.getY(), w.end.getZ(), ashore ? "ashore" : "in water", int(w.arrived));
        CHECK(w.fake == 0 && w.refused == 0);
        CHECK(std::sqrt(w.end.sqDistance2d(alorian)) > 100.0f && ashore);
    }
    // Live config: machine-driven bots plan without NAV_STEEP_SLOPES. Under
    // Alorian (exactly above lake-bed vertex 929.333,924.533) the nearest or
    // tie-swapped start polygon is a water pocket enclosed by steep bed
    // polygons; GHOST_STEEP_START_POCKET_20261120 starts from the steep
    // polygon meeting it there. Both live positions must swim ashore.
    if (LoadMesh(data + "mmaps/"))
    {
        bool const verbose = getenv("WPR_VERBOSE") != nullptr;
        for (WorldPosition const& start : { alorian, WorldPosition(0, 930.077f, 924.583f, 30.9309f) })
        {
            Planner planner; std::vector<WorldPosition> pts;
            bool const complete = planner.Plan(start, anchor, pts);
            std::printf("  steep-free plan from %.3f,%.3f: %u polys, %zu points, %s\n", start.getX(), start.getY(),
                planner.m_polyLength, pts.size(), complete ? "complete" : "PARTIAL");
            CHECK(complete && pts.size() > 2);
            LiveWalk const w = LiveReplica(start, anchor, 60, verbose);
            std::printf("  live replica from %.3f,%.3f: ticks %d, partial %d, refused %d, ended %.2f,%.2f (shore exit %.2f,%.2f) %s\n", start.getX(), start.getY(),
                w.ticks, w.partial, w.refused, w.end.getX(), w.end.getY(), w.shore.getX(), w.shore.getY(), w.ashore ? "ashore" : "NOT ashore");
            CHECK(w.partial == 0 && w.refused == 0 && w.ashore && std::sqrt(w.end.sqDistance2d(start)) > 150.0f);
        }
    }
    else
        CHECK(false);
}
#endif

int main(int argc, char** argv)
{
    SyntheticScenarios();
#ifdef WPR_NAVMESH
    if (argc > 1) NavmeshScenario(argv[1]);
#else
    (void)argc; (void)argv;
#endif
    std::printf(failures ? "FAIL WaterPathRouteTest (%d)\n" : "PASS WaterPathRouteTest\n", failures);
    return failures ? 1 : 0;
}
