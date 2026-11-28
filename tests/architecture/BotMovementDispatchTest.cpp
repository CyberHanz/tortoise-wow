// Production dispatch + native MovePath and point-generator initialization/update.
// Spline transport, unit data and hazard geometry are deterministic stand-ins.
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>
#include "../../modules/mod-playerbots/src/playerbot/DropGuard.h"
#include "../../modules/mod-playerbots/src/playerbot/RouteSafety.h"
#include "../../modules/mod-playerbots/src/playerbot/TravelMovePolicy.h"
#include "../../modules/mod-playerbots/src/playerbot/RouteOrderJoin.h"
#include "../../modules/mod-playerbots/src/playerbot/WaterPathProgress.h"
using uint32 = uint32_t;
#define DEBUG_FILTER_LOG(...) ((void)0)
enum ForcedMovement { FORCED_MOVEMENT_WALK, FORCED_MOVEMENT_RUN, FORCED_MOVEMENT_FLIGHT };
enum { MOVE_WALK_MODE=1, MOVE_RUN_MODE=2, MOVE_PATHFINDING=4, MOVE_FLY_MODE=8,
       MOVE_FALLING=16, MOVE_CYCLIC=32, UNIT_STAT_ROAMING=64,
       UNIT_STAT_ROAMING_MOVE=128, UNIT_STAT_CAN_NOT_MOVE=256, POINT_MOTION_TYPE=16,
       MOVEFLAG_SWIMMING=0x00200000, LOG_BOT_DIAG=1 };
enum class MovementPriority { MOVEMENT_IDLE, MOVEMENT_NORMAL, MOVEMENT_COMBAT };
enum class MovementLifecycleKind { POINT, PATH };
namespace G3D
{
    struct Vector3
    {
        float x=0,y=0,z=0;
        Vector3 operator-(Vector3 const& other) const { return {x-other.x, y-other.y, z-other.z}; }
    };
}
struct Map
{
    float maxLosEndZ = 100.f;
    bool isInLineOfSight(float, float, float, float, float, float endZ, bool) const
    { return endZ <= maxLosEndZ; }
};
namespace Movement { using PointsArray=std::vector<G3D::Vector3>; }
struct Player;
struct Transport
{
    float offsetX = 0.f;
    void CalculatePassengerPosition(float& x,float&,float&) { x += offsetX; }
    void CalculatePassengerOffset(float&,float&,float&) {}
};
struct Spline
{
    bool done=true,walk=false;
    uint32 launches=0;
    Movement::PointsArray points;
    G3D::Vector3 interpolated;
    G3D::Vector3 ComputePosition() const { return interpolated; }
    bool IsUninterruptible() const { return false; }
    uint32 transportGuid = 0;
    uint32 GetTransportGuid() const { return transportGuid; }
    bool Initialized() const { return launches>0; }
    bool Finalized() const { return done; }
};
template<class T> struct PointMovementGenerator
{
    float m_x,m_y,m_z,m_speed=0,m_o=-10;
    uint32 m_options;
    bool m_recalculateSpeed=false;
    PointMovementGenerator(float x,float y,float z,uint32 options):m_x(x),m_y(y),m_z(z),m_options(options){}
    void Initialize(T&);
    bool Update(T&,uint32 const&);
};
struct MotionMaster
{
    Player* m_owner;
    uint32 clears=0;
    uint32 gen=0;
    bool hasDest=false;
    float dx=0,dy=0,dz=0;
    std::unique_ptr<PointMovementGenerator<Player>> point;
    void Clear(){++clears;point.reset();}
    uint32 GetCurrentMovementGeneratorType() const { return gen; }
    bool GetDestination(float& x,float& y,float& z) const
    { if(!hasDest) return false; x=dx; y=dy; z=dz; return true; }
    void MovePoint(uint32,float,float,float,uint32,float=0,float=-10);
    void MovePath(Movement::PointsArray const&,uint32,bool,bool=false);
};
struct Player
{
    G3D::Vector3 position{1,2,3};
    MotionMaster mm{this};
    Spline spline;
    Spline* movespline=&spline;
    bool freeFlying=false,flying=false,taxi=false,blocked=false,forceStopped=false,collapseToBot=false;
    Transport* transport=nullptr;
    Transport* previousTransport = nullptr;
    Map map;
    float resolvedOffset=0.f;
    float undergroundOffset=0.f;
    Map* GetMap(){return &map;}
    uint32 GetMapId() const{return 0;}
    float GetPositionX() const{return position.x;}
    float GetPositionY() const{return position.y;}
    float GetPositionZ() const{return position.z;}
    bool IsTaxiFlying() const{return taxi;}
    bool inWater=false;
    bool underWater=false;
    bool IsInWater() const{return inWater;}
    bool IsUnderwater() const{return underWater;}
    bool HasMovementFlag(uint32) const{return false;}
    uint32 options=0;
    MotionMaster* GetMotionMaster(){return &mm;}
    bool IsFreeFlying() const{return freeFlying;}
    bool IsFlying() const{return flying || freeFlying;}
    bool IsStopped() const{return spline.done || forceStopped;}
    void StopMoving(){spline.done=true;}
    bool HasUnitState(uint32) const{return blocked;}
    void AddUnitState(uint32){}
    void ClearUnitState(uint32){}
    Transport* GetTransport(){return transport;}
    void UpdateAllowedPositionZ(float&,float&,float&){}
};
struct ServerFacade { bool IsUnderwater(Player* p) const { return p && p->IsUnderwater(); } };
ServerFacade sServerFacade;
namespace Movement
{
    Transport* FindSplineTransport(Player& player, uint32 guid)
    { return guid == 1 ? player.previousTransport : nullptr; }

    struct MoveSplineInit
    {
        Player& owner;
        PointsArray points;
        bool walk=false;
        MoveSplineInit(Player& p,const char*):owner(p){}
        void MovebyPath(const PointsArray& path){points=path;}
        void MoveTo(float x,float y,float z,uint32 options)
        {owner.options=options;points={owner.position,{x,y,z}};}
        void SetWalk(bool value){walk=value;}
        void SetVelocity(float){}
        void SetFly(){}
        void SetFall(){}
        void SetCyclic(){}
        void SetFacing(float){}
        void Launch()
        {
            if(points.empty())throw std::runtime_error("empty spline");
            // Native Launch replaces the first point with the live position
            // and does not start a spline when every point lies on it.
            points.front()=owner.position;
            bool hasMovement=false;
            G3D::Vector3 previous=points.front();
            for(G3D::Vector3 const& point : points)
            {
                float const dx=point.x-previous.x, dy=point.y-previous.y, dz=point.z-previous.z;
                if(dx*dx+dy*dy+dz*dz > 0.0001f)
                    hasMovement=true;
                previous=point;
            }
            if(!hasMovement)
            {
                owner.StopMoving();
                return;
            }
            owner.spline.points=points;owner.spline.walk=walk;
            owner.spline.done=false;++owner.spline.launches;
        }
    };
}
#include "BotNativePointInit.inc"
#include "BotNativePointUpdate.inc"
#include "BotNativeMovePath.inc"
void MotionMaster::MovePoint(uint32,float x,float y,float z,uint32 options,float,float)
{point=std::make_unique<PointMovementGenerator<Player>>(x,y,z,options);point->Initialize(*m_owner);}

struct WorldPosition
{
    G3D::Vector3 value;
    WorldPosition()=default;
    WorldPosition(Player* bot):value(bot->position){}
    WorldPosition(float x,float y,float z):value{x,y,z}{}
    WorldPosition(uint32,float x,float y,float z,float=0):value{x,y,z}{}
    float getX()const{return value.x;}float getY()const{return value.y;}float getZ()const{return value.z;}
    uint32 getMapId()const{return 0;}
    void setZ(float z){value.z=z;}
    G3D::Vector3 getVector3() const{return value;}
    float distance(Player* p)const
    {return std::sqrt(std::pow(getX()-p->position.x,2)+std::pow(getY()-p->position.y,2)+std::pow(getZ()-p->position.z,2));}
    float distance(WorldPosition const& o)const
    {return std::sqrt(std::pow(getX()-o.getX(),2)+std::pow(getY()-o.getY(),2)+std::pow(getZ()-o.getZ(),2));}
    float sqDistance2d(WorldPosition const& o)const
    {float const dx=getX()-o.getX(), dy=getY()-o.getY(); return dx*dx+dy*dy;}
    float getPathLength(const std::vector<WorldPosition>& p)const{return float(p.size()*5);}
    Movement::PointsArray toPointsArray(const std::vector<WorldPosition>& p)const
    {Movement::PointsArray result;for(auto& v:p)result.push_back(v.value);return result;}
};
struct TravelPath
{
    std::vector<WorldPosition> points;
    bool startSnap = false;
    bool partialWalk = false;
    bool surfaceLifted = false;
    bool IsPartialWalk() const { return partialWalk; }
    bool IsSurfaceLifted() const { return surfaceLifted; }
    std::vector<WorldPosition> getPointPath() const { return points; }
    bool HasStartSnap() const { return startSnap; }
};
enum class UnderTerrain { No, Lifted, Uncorrectable };
UnderTerrain LiftUnderTerrainZ(Player* bot, float, float, float& z)
{
    z += bot->undergroundOffset;
    return bot->undergroundOffset == 0.f ? UnderTerrain::No : UnderTerrain::Lifted;
}
void ResolveWalkZ(Player* bot, float& x, float& y, float& z, UnderTerrain* under)
{
    // A resolved ridge leg can land on the live position. Launch then has no
    // displacement. Other tests keep the plain height offset.
    if (bot->collapseToBot)
    {
        x = bot->GetPositionX();
        y = bot->GetPositionY();
        z = bot->GetPositionZ();
    }
    else
        z += bot->resolvedOffset;
    *under = UnderTerrain::No;
}
bool GenericBotFixApplies(Player*) { return true; }
bool DropGuardApplies(Player*) { return true; }
bool DropGuardSafeWater(Player*, float, float, float) { return false; }
void DropGuardLog(Player*, char const*, drop_guard::Result const&, uint32, float, float, float, float, float, float, float) {}
using namespace ai;
using ai::CollapsedTravelPathIsNotProgress;
using ai::GroundMovePathRequiresSpline;
struct LastMovement {};
struct PlayerbotAI {};
struct { float targetPosRecalcDistance=0.5f; bool movementLifecycle=false; bool excludeSteepSlopes=false; ai::route_safety::Config routeSafety; } sPlayerbotAIConfig;
struct { ai::route_safety::DangerGrid grid; auto const& GetRouteDangerGrid() const { return grid; } } sTravelMgr;
struct BotLog { void out(int,char const*,...) {} };
struct Log { static BotLog& Instance(){ static BotLog log; return log; } };
bool RavMoveTrace(Player*) { return false; }
float RavWallDistance2d(WorldPosition const&) { return 0.f; }
MovementPriority LifecycleRequestPriority(PlayerbotAI*, MovementPriority requested) { return requested; }
void LifecycleRecordLaunch(Player*, LastMovement&, WorldPosition const&, WorldPosition const&, MovementPriority, MovementLifecycleKind) {}
LastMovement gLastMovement;
#define AI_VALUE(type, name) (gLastMovement)
struct MovementAction
{
    Player* bot; PlayerbotAI* ai=nullptr; bool hazard=false; uint32 avoids=0,waits=0;
    MovementPriority requestPriority=MovementPriority::MOVEMENT_IDLE;
    bool DispatchMovement(TravelPath,bool,bool,WorldPosition const* =nullptr, LastMovement* =nullptr, ai::route_safety::Context const* =nullptr);
    void GeneratePathAvoidingHazards(std::vector<WorldPosition>& path)
    {++avoids;if(hazard&&path.size()>2)path[1].value.y+=10;}
    void WaitForReach(float){++waits;}
};
#include "BotMoveDispatch.inc"
void Check(bool ok,const char* error){if(!ok)throw std::runtime_error(error);}
int main()
{
    try
    {
        for(bool walk:{false,true})for(bool generate:{false,true})for(bool flying:{false,true})
        {
            Player bot;bot.freeFlying=flying;MovementAction action{&bot};
            action.DispatchMovement({{{5,2,3},{9,3,3},{15,2,3}}},generate,walk);
            Check(bot.spline.launches==1,"one move request launched multiple competing splines");
            Check(bot.spline.walk==walk,"requested walking mode was overwritten");
            const bool direct=!generate||flying;
            Check(bool(bot.mm.point)==direct,"wrong movement owner for direct/generated path");
            Check(action.avoids==(direct?0u:1u),"hazard processing crossed the direct movement branch");
            if(direct)
            {
                bot.mm.point->m_recalculateSpeed=true;
                bot.mm.point->Update(bot,1);
                Check(bot.spline.launches==2,"native point movement must process speed changes");
                Check(bool(bot.options&MOVE_PATHFINDING)==generate,"native pathfinding option lost");
            }
            else
            {
                Check(bot.spline.points.size()==4,"the first route vertex was lost at spline launch");
                Check(bot.spline.points[1].x==5,"first route segment was overwritten");
                Check(!bot.mm.point,"a stale point generator can restart the replaced path");
            }
            bot.StopMoving();action.DispatchMovement({{{20,2,3}}},generate,walk);
            Check(bool(bot.mm.point),"a one-point path must use the native point generator");
            Check(bot.spline.points.back().x==20,"short path did not reach requested destination");
            auto launches=bot.spline.launches;auto clears=bot.mm.clears;
            action.DispatchMovement({},generate,walk);
            Check(bot.spline.launches==launches&&bot.mm.clears==clears,"empty path must not interrupt current movement");
        }
        Player bot;MovementAction action{&bot};action.hazard=true;
        action.DispatchMovement({{{5,2,3},{9,2,3},{15,2,3}}},true,false);
        Check(bot.spline.launches==1,"hazard route double launch");
        Check(bot.spline.points[1].y==12,"hazard detour was discarded");

        Player arrived; arrived.position={15,2,3}; MovementAction arrivedAction{&arrived};
        Check(arrivedAction.DispatchMovement({{{5,2,3},{9,2,3},{15,2,3}}},true,false),
            "already at the path end must still count as dispatched");
        Check(arrived.spline.launches==0&&arrived.mm.clears==0,
            "already at the path end must not tear the current move down");

        Player same; MovementAction sameAction{&same};
        same.mm.gen=POINT_MOTION_TYPE; same.mm.hasDest=true; same.mm.dx=20; same.mm.dy=2; same.mm.dz=3;
        Check(sameAction.DispatchMovement({{{20,2,3}}},false,false),
            "an in-flight point move to the same destination must count as dispatched");
        Check(same.spline.launches==0&&same.mm.clears==0,
            "an in-flight point move to the same destination must not restart");
        TravelPath snap{{{5,2,3},{9,2,3}}, true};
        Player raised; raised.resolvedOffset = 2.f;
        MovementAction raisedAction{&raised};
        Check(!raisedAction.DispatchMovement(snap,true,false) && raised.spline.launches == 0,
            "a corrected upward snap must respect the climb limit");

        Player blockedLos; blockedLos.resolvedOffset = 1.f; blockedLos.map.maxLosEndZ = 4.f;
        MovementAction blockedLosAction{&blockedLos};
        Check(!blockedLosAction.DispatchMovement(snap,true,false) && blockedLos.spline.launches == 0,
            "LOS must use the raised snap vertex");

        Player directRaised; directRaised.undergroundOffset = 2.f;
        MovementAction directRaisedAction{&directRaised};
        Check(!directRaisedAction.DispatchMovement({{{5,2,3}}, true},false,false) && directRaised.spline.launches == 0,
            "the direct branch must check the underground correction");

        Player accepted; accepted.resolvedOffset = 1.f;
        MovementAction acceptedAction{&accepted};
        Check(acceptedAction.DispatchMovement(snap,true,false) && accepted.spline.launches == 1 && accepted.spline.points[1].z == 4.f,
            "a safe corrected snap must launch the validated vertex");
        using namespace ai::route_safety;
        auto& grid = sTravelMgr.grid;
        for (int i = 0; i < 5; ++i)
            grid.AddMob(0, 400.f + i, 0.f, 52, 3); // synthetic high-level corridor
        grid.AddGuard(0, 900.f, 0.f, 55, 1);
        grid.Finish(5);
        Context const low{true, TEAM_ALLIANCE_VIEW, 10};
        Context const veteran{true, TEAM_ALLIANCE_VIEW, 60};
        Context const playerDirected{};

        auto checkCorridor = [&](Context const& ctx, bool generate, bool expectMove)
        {
            Player traveler; MovementAction action{&traveler};
            bool const moved = action.DispatchMovement({{{1,2,3},{750,2,3}}},
                generate, false, nullptr, nullptr, &ctx);
            Check(moved == expectMove && traveler.spline.launches == unsigned(expectMove),
                "both a direct shortcut and the concrete polyline must respect route safety");
        };
        for (bool generate : {false, true})
        {
            checkCorridor(low, generate, false);
            checkCorridor(veteran, generate, true);
            checkCorridor(playerDirected, generate, true);
        }

        // Compare the one-team runtime sampler with the existing graph
        // danger rule at exact/partial steps and across faction views.
        std::vector<std::pair<float,float>> const points{{1,0},{151,0},{401,0},{754,0},{900,0}};
        for (float step : {0.f, 25.f, 50.f, 100.f})
        {
            Config cfg;
            cfg.densify = step;
            auto const danger = grid.WalkDanger(0, points, step);
            for (uint8_t team : {TEAM_ALLIANCE_VIEW, TEAM_HORDE_VIEW})
                for (uint32 level : {10u, 42u, 50u, 60u})
                {
                    Context const ctx{true, team, level};
                    Check(grid.AllowsWalk(0, points.size(), [&](size_t i) { return points[i]; }, ctx, cfg) ==
                        (Judge(danger, ctx, cfg) == Verdict::Safe), "runtime and graph danger disagree");
                }
        }

        Player partial; MovementAction partialAction{&partial};
        Check(partialAction.DispatchMovement({{{30,2,3}}, false, true},true,false) && !partial.mm.point,
            "a clipped M1 walk must still launch a native polyline");
        std::array<std::uint32_t, 2> const taxiMask{1u, 0x80000000u};
        Check(KnowsTaxiNode(taxiMask, 1) && KnowsTaxiNode(taxiMask, 64) &&
            !KnowsTaxiNode(taxiMask, 0) && !KnowsTaxiNode(taxiMask, 65), "native taxi mask bounds");
        Check(CanAffordRoundTrip(15, 7, 8) && !CanAffordRoundTrip(14, 7, 8) &&
            !CanAffordRoundTrip(0, 1, 0), "both flight fares must fit in the budget");

        Context const horde{true, TEAM_HORDE_VIEW, 10};
        Transport ship; ship.offsetX = 900.f;
        Player disembarked;
        disembarked.position = {901, 2, 3};
        disembarked.forceStopped = true;
        disembarked.spline.done = false;
        disembarked.spline.transportGuid = 1;
        disembarked.spline.interpolated = {1, 2, 3};
        disembarked.previousTransport = &ship;
        MovementAction disembarkAction{&disembarked};
        Check(disembarkAction.DispatchMovement({{{901,2,3},{950,2,3}}}, true,false,nullptr,nullptr,&horde),
            "translate a detached transport spline before checking world danger");
        disembarked.spline.transportGuid = 2;
        Check(!disembarkAction.DispatchMovement({{{901,2,3},{950,2,3}}}, true,false,nullptr,nullptr,&horde),
            "an unresolved transport must never be sampled in local coordinates");

        // ROUTE_ORDER_JOIN_20261121: the stored leg is away from the bot, and
        // height resolution pulls every point onto the bot. Launch moves
        // nothing. A ground MovePath must not report success. Taxi, transport
        // and flight keep their previous result.
        auto collapsedLeg = []() { return TravelPath{{{15,20,80},{30,10,80}}}; };
        Player collapsed; collapsed.position = {0,0,75}; collapsed.collapseToBot = true;
        MovementAction collapsedAction{&collapsed};
        Check(!collapsedAction.DispatchMovement(collapsedLeg(), true, false) &&
            collapsed.spline.launches == 0 && collapsedAction.waits == 0,
            "a ground path that launches no spline is not progress");
        Transport dock;
        Player aboard; aboard.position = {0,0,75}; aboard.transport = &dock; aboard.collapseToBot = true;
        MovementAction aboardAction{&aboard};
        Check(aboardAction.DispatchMovement(collapsedLeg(), true, false) && aboard.spline.launches == 0,
            "a transport path keeps its own launch result");
        Player taxiFlight; taxiFlight.position = {0,0,75}; taxiFlight.taxi = true; taxiFlight.collapseToBot = true;
        MovementAction taxiAction{&taxiFlight};
        Check(taxiAction.DispatchMovement(collapsedLeg(), true, false) && taxiFlight.spline.launches == 0,
            "a taxi path keeps its own launch result");
        Player flyer; flyer.position = {0,0,75}; flyer.flying = true; flyer.collapseToBot = true;
        MovementAction flyerAction{&flyer};
        Check(flyerAction.DispatchMovement(collapsedLeg(), true, false) && flyer.spline.launches == 0,
            "a flying path keeps its own launch result");

        // ROUTE_CLIP_GAP_20261121: 0.81 yard straight up starts a spline and
        // used to count as progress. The road after that vertex is a real
        // leg. A swimmer, a taxi, a transport and flight keep the rise.
        auto rise = []() { return TravelPath{{{0,0,75.81f},{0,0,76.62f}}}; };
        Player wall; wall.position = {0,0,75};
        MovementAction wallAction{&wall};
        Check(!wallAction.DispatchMovement(rise(), true, false) &&
            wall.spline.launches == 0 && wallAction.waits == 0,
            "a vertical ground leg is not progress");
        Player roadBot; roadBot.position = {0,0,75};
        MovementAction roadAction{&roadBot};
        Check(roadAction.DispatchMovement({{{0,0,75.81f},{20,0,75}}}, true, false) &&
            roadBot.spline.launches == 1,
            "the walkable continuation after an overhead vertex is launched");
        Player pointRise; pointRise.position = {0,0,75};
        MovementAction pointAction{&pointRise};
        Check(!pointAction.DispatchMovement({{{0,0,75.81f}}}, false, false) &&
            pointRise.spline.launches == 0,
            "a vertical ground point is not progress");
        Player swimmer; swimmer.position = {0,0,75}; swimmer.inWater = true;
        MovementAction swimAction{&swimmer};
        Check(swimAction.DispatchMovement(rise(), true, false) && swimmer.spline.launches == 1,
            "a swimming ascent keeps its vertical leg");
        Player aboardRise; aboardRise.position = {0,0,75}; aboardRise.transport = &dock;
        MovementAction aboardRiseAction{&aboardRise};
        Check(aboardRiseAction.DispatchMovement(rise(), true, false) && aboardRise.spline.launches == 1,
            "a transport keeps a vertical leg");
        Player taxiRise; taxiRise.position = {0,0,75}; taxiRise.taxi = true;
        MovementAction taxiRiseAction{&taxiRise};
        Check(taxiRiseAction.DispatchMovement(rise(), true, false) && taxiRise.spline.launches == 1,
            "a taxi keeps a vertical leg");
        Player flyRise; flyRise.position = {0,0,75}; flyRise.flying = true;
        MovementAction flyRiseAction{&flyRise};
        Check(flyRiseAction.DispatchMovement(rise(), true, false) && flyRise.spline.launches == 1,
            "flight keeps a vertical leg");

        std::cout<<"Native bot movement dispatch boundaries passed.\n";
    }
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
