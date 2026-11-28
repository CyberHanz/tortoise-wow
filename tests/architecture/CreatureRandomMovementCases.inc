// Storage, pathfinding and dispatch stand-ins; all timer, spline advancement,
// owner motion, random-generator and MotionMaster update bodies are extracted
// from production. This fixture does not certify terrain or the Classic client.
using Vector3 = G3D::Vector3;
constexpr uint32 IN_MILLISECONDS = 1000;
enum MovementGeneratorType { IDLE_MOTION_TYPE, RANDOM_MOTION_TYPE, WAYPOINT_MOTION_TYPE, DISTRACT_MOTION_TYPE };
enum { MMCF_UPDATE = 1, MMCF_RESET = 2 };
namespace MaNGOS { inline bool IsValidMapCoord(float, float, float) { return true; } }
namespace TurtleDiagnostics { enum { Motion }; struct Scope { explicit Scope(int) {} }; }
namespace DetailedWork
{
enum { RandomPoint, RandomLaunch, RandomPath, RandomLock };
struct Scope { Scope(int, uint32) {} void Finish() {} };
}
namespace ExecutionWatch
{
enum { RandomDestination, RandomMotionLock };
struct Scope { Scope(int, uint32, uint32, uint32) {} void Finish() {} };
}
class Player : public Unit
{
public:
    void SetFallInformation(int) {}
    void SetPosition(float x, float y, float z, float o) { position.x=x; position.y=y; position.z=z; position.orientation=o; }
};
class Creature : public Unit
{
public:
    explicit Creature(Movement::MoveSpline* spline)
    {
        movespline = spline;
        position.x = 1.f;
        position.y = 1.f;
    }
    bool CanFly() const { return flying; }
    uint32 GetGUIDLow() const { return 7; }
    uint32 GetMapId() const { return 0; }
    uint32 GetInstanceId() const { return 0; }
    void PauseOutOfCombatMovement(uint32 pauseTime=180000);
    void GetPosition(float& x, float& y, float& z) const { x=position.x; y=position.y; z=position.z; }
    void GetRespawnCoord(float& x, float& y, float& z, float* = nullptr, float* wander = nullptr) const
    { GetPosition(x,y,z); if(wander) *wander=5.f; }
    bool GetRandomPoint(float x, float y, float z, float, float& dx, float& dy, float& dz)
    { dx=x+10.f; dy=y; dz=z; return randomPointOK; }
};
struct TestMap
{
    void CreatureRelocation(Creature* creature, float x, float y, float z, float o)
    { creature->position.x=x; creature->position.y=y; creature->position.z=z; creature->position.orientation=o; }
};
inline TestMap* Unit::GetMap() { static TestMap map; return &map; }
inline Player* Unit::ToPlayer() { return IsPlayer() ? static_cast<Player*>(this) : nullptr; }
class MovementGenerator
{
public:
    virtual ~MovementGenerator() = default;
    virtual void Initialize(Unit&) = 0;
    virtual void Reset(Unit&) = 0;
    virtual void Interrupt(Unit&) = 0;
    virtual void Finalize(Unit&) = 0;
    virtual bool Update(Unit&, uint32 const&) = 0;
    virtual void UpdateAsync(Unit&, uint32) {}
    virtual MovementGeneratorType GetMovementGeneratorType() const = 0;
};
template<class T, class D> class MovementGeneratorMedium : public MovementGenerator
{
public:
    void Initialize(Unit& unit) override { static_cast<D*>(this)->Initialize(static_cast<T&>(unit)); }
    void Reset(Unit& unit) override { static_cast<D*>(this)->Reset(static_cast<T&>(unit)); }
    void Interrupt(Unit& unit) override { static_cast<D*>(this)->Interrupt(static_cast<T&>(unit)); }
    void Finalize(Unit& unit) override { static_cast<D*>(this)->Finalize(static_cast<T&>(unit)); }
    bool Update(Unit& unit, uint32 const& diff) override { return static_cast<D*>(this)->Update(static_cast<T&>(unit),diff); }
    void UpdateAsync(Unit& unit, uint32 diff) override { static_cast<D*>(this)->UpdateAsync(static_cast<T&>(unit),diff); }
};
class MotionMaster
{
public:
    explicit MotionMaster(Unit* owner) : m_owner(owner) {}
    Unit* m_owner;
    bool m_needsAsyncUpdate = false;
    uint32 m_cleanFlag = 0, expired = 0;
    std::vector<MovementGenerator*> stack;
    std::vector<MovementGenerator*>* m_expList = nullptr;
    bool empty() const { return stack.empty(); }
    MovementGenerator* top() { return stack.back(); }
    MovementGenerator const* GetCurrent() const { return stack.back(); }
    MovementGeneratorType GetCurrentMovementGeneratorType() const
    { return stack.empty() ? IDLE_MOTION_TYPE : stack.back()->GetMovementGeneratorType(); }
    bool isStatic(MovementGenerator*) const { return false; }
    void Initialize() {}
    void MovementExpired() { ++expired; stack.pop_back(); }
    void SetNeedAsyncUpdate() { m_needsAsyncUpdate = true; }
    void UpdateMotion(uint32);
    void UpdateMotionAsync(uint32);
};
struct ShortTimeTracker
{
    explicit ShortTimeTracker(int32 expiry=0) : remaining(expiry) {}
    int32 remaining;
    void Reset(int32 value) { remaining=value; }
    void Update(int32 diff) { remaining-=diff; }
    int32 GetExpiry() const { return remaining; }
    bool Passed() const { return remaining<=0; }
};
class PathFinder
{
public:
    explicit PathFinder(Creature* creature) : owner(creature) {}
    Creature* owner;
    Vector3 destination;
    void ResetForNewRequest() {}
    void ExcludeSteepSlopes() {}
    void calculate(float x,float y,float z) { destination=Vector3(x,y,z); }
};
// Inspect the native private timer in this isolated fixture; no test accessor
// or additional public gameplay API is added to the production generator.
#define private public
#include "NativeRandomMovementClass.inc"
#undef private
namespace Movement
{
using PointsArray = std::vector<Vector3>;
class MoveSplineInit
{
public:
    MoveSplineInit(Unit& owner, char const*) : unit(owner) {}
    Unit& unit;
    MoveSplineInitArgs args;
    void SetFly() { args.flags.flying=true; }
    void SetWalk(bool walk) { args.flags.runmode=!walk; }
    void SetFirstPointId(int32 id) { args.path_Idx_offset=id; }
    void SetTransport(uint32 guid) { args.transportGuid=guid; }
    void SetStop() { args.flags.done=true; }
    void MovebyPath(PointsArray const& path) { args.path=path; }
    void Move(PathFinder const* finder)
    { args.path={Vector3(unit.position),finder->destination}; }
    int32 Launch()
    {
        if (unit.rejectLaunch && !args.flags.done)
        { unit.StopMoving(); return 0; }
        static uint32 nextId = 10000;
        args.splineId=++nextId;
#include "NativeSplineTimingReset.inc"
        if (args.path.empty()) args.path={Vector3(unit.position),Vector3(unit.position)};
        unit.movespline->Initialize(args);
        // Deterministic control data; actual advancement and completion are native.
        if (args.path.size()==2) unit.movespline->spline.timestamps.back()=2000;
        if (!args.flags.done) ++unit.launches;
        return unit.movespline->Duration();
    }
};
}
#include "NativeMotionTimeScope.inc"
#include "NativeMotionDispatch.inc"
#include "NativeOwnerSplineUpdate.inc"
#include "NativeMotionStop.inc"
#include "NativeMotionDisable.inc"
#include "NativeRandomMovement.inc"
template<class T> struct WaypointMovementGenerator { void AddPauseTime(int32) {} };
#include "NativeRandomInteractionPause.inc"

static void NativeCastPauseRelease(Unit* m_casterUnit)
{
#include "NativeCastPauseRelease.inc"
}
static void NativeFinishPauseRelease(Unit* m_casterUnit)
{
    constexpr int SPELL_STATE_FINISHED=1;
    int m_spellState=0;
#include "NativeFinishPauseRelease.inc"
    Check(m_spellState==SPELL_STATE_FINISHED);
}
struct OtherMovement final : MovementGenerator
{
    uint32 received=0;
    MovementGeneratorType type=WAYPOINT_MOTION_TYPE;
    void Initialize(Unit&) override {}
    void Reset(Unit&) override {}
    void Interrupt(Unit&) override {}
    void Finalize(Unit&) override {}
    bool Update(Unit&, uint32 const& diff) override { received=diff; return true; }
    MovementGeneratorType GetMovementGeneratorType() const override { return type; }
};
struct RandomFixture
{
    Movement::MoveSpline spline;
    Creature creature{&spline};
    MotionMaster motion{&creature};
    RandomMovementGenerator random;
    int32 lastArrival=-1;
    bool workers=false;
    explicit RandomFixture(uint32 expire=0) : random(creature,false,0.f,expire)
    {
        WorldTimer::now=0;
        sWorld.timeRate=1.f;
        creature.motion=&motion;
        motion.stack.push_back(&random);
        random.Initialize(creature);
    }
    // Sequencing matches Unit::Update and is checked separately by the wiring
    // test. The called timing, owner spline, MM and random bodies are production.
    void Tick(uint32 elapsed, uint32 logical,
        std::function<void()> duringEvents={}, std::function<void()> afterSpline={},
        std::function<void()> beforeAsync={})
    {
        WorldTimer::now+=elapsed;
        uint32 real=uint32(std::min(double(elapsed)*sWorld.timeRate,double(UINT32_MAX)));
        creature.BeginMotionUpdate(real,logical);
        if(duringEvents) duringEvents();
        creature.ClearSplineArrivalIdle();
        creature.UpdateSplineMovement();
        if(afterSpline) afterSpline();
        lastArrival=creature.GetSplineArrivalIdleMs();
        motion.UpdateMotion(logical);
        creature.EndMotionUpdate();
        if(motion.m_needsAsyncUpdate)
        {
            if(beforeAsync) beforeAsync();
            if(workers) { std::thread worker([&]{motion.UpdateMotionAsync(logical);}); worker.join(); }
            else motion.UpdateMotionAsync(logical);
        }
    }
    void Start() { Tick(50,50); Check(creature.launches==1); }
    int32 Remaining() const { return random.i_nextMoveTime.GetExpiry(); }
    void Arrive() { Tick(2000,40); Check(lastArrival==0 && Remaining()==10000); }
};

static void TestRandomMovementPauseClock()
{
    using namespace Movement;
    for(bool workers : {false,true})
    {
        RandomFixture f; f.workers=workers; f.Start();
        f.Tick(5000,1000);
        Check(f.lastArrival==3000 && f.Remaining()==7000 && f.creature.launches==1);
        f.Tick(6999,40); Check(f.Remaining()==1 && f.creature.launches==1);
        f.Tick(1,1); Check(f.creature.launches==2 && f.Remaining()==10000);
        for(int cycle=0;cycle<3;++cycle)
        {
            f.Arrive();
            f.Tick(5000,1000); Check(f.Remaining()==5000);
            f.Tick(4999,40); Check(f.Remaining()==1);
            uint32 launches=f.creature.launches;
            f.Tick(1,1); Check(f.creature.launches==launches+1);
        }
        f.Tick(UINT32_MAX,40); // Only one launch, never missed-cycle replay.
        Check(f.creature.launches==6 && f.Remaining()==10000);
        std::unique_lock<std::mutex> released(f.creature.asyncMovesplineLock,std::try_to_lock);
        Check(released.owns_lock());
        Check(!f.creature.HasMotionRealDiff() && f.creature.GetMotionRealDiff()==0 && f.creature.GetSplineArrivalIdleMs()==-1);
    }
    // Snapshot, active, interrupted, cyclic, wrap, scale, and saturated return values.
    {
        MoveSpline spline;
        Check(spline.UpdateFromTime(5000,1.f)==-1);
        MoveSplineInitArgs args; args.path={{0,0,0},{1,0,0}};
        auto initialize=[&](uint32 now) {
            WorldTimer::now=now; spline.Initialize(args); spline.spline.timestamps.back()=2000;
        };
        initialize(0);
        Check(spline.UpdateFromTime(1000,1.f)==-1 && !spline.Finalized());
        Check(spline.UpdateFromTime(5000,1.f)==3000 && spline.Finalized());
        Check(spline.UpdateFromTime(8000,1.f)==-1);
        initialize(0); spline._Interrupt();
        Check(spline.UpdateFromTime(5000,1.f)==-1);
        initialize(UINT32_MAX-999);
        Check(spline.UpdateFromTime(uint32(UINT32_MAX-999+uint32(5000)),1.f)==3000);
        initialize(0); Check(spline.UpdateFromTime(2500,2.f)==3000);
        initialize(0); Check(spline.UpdateFromTime(10000,0.5f)==3000);
        initialize(0); Check(spline.UpdateFromTime(3334,1.5f)==3001);
        initialize(0); Check(spline.UpdateFromTime(5000,0.f)==-1 && spline.timePassed()==0);
        initialize(0); Check(spline.UpdateFromTime(UINT32_MAX,2.f)==INT32_MAX);
        args.flags.cyclic=true;
        initialize(0); Check(spline.UpdateFromTime(200000,1.f)==-1 && !spline.Finalized());
    }
    for(uint32 block : {uint32(UNIT_STAT_STUNNED),uint32(UNIT_STAT_ROOT),uint32(UNIT_STAT_FEIGN_DEATH)})
    {
        RandomFixture f; f.Start(); f.Arrive(); f.Tick(1000,40);
        f.creature.AddUnitState(block); f.Tick(5000,40);
        Check(f.Remaining()==9000);
        f.Tick(5000,40,[&]{f.creature.ClearUnitState(block);});
        Check(f.Remaining()==8960); // No 5-second blocked-gap credit on release.
        f.creature.AddUnitState(block); f.Tick(5000,40);
        f.creature.ClearUnitState(block); // Release outside Unit::Update also protected.
        f.Tick(5000,40); Check(f.Remaining()==8920);
        f.Tick(1000,40); Check(f.Remaining()==7920);
    }
    {
        RandomFixture f; f.Start(); f.Arrive();
        f.creature.AddUnitState(UNIT_STAT_STUNNED);
        // Exercise the entry snapshot separately from the state-release hook.
        f.Tick(5000,40,[&]{f.creature.m_stateFlags &= ~UNIT_STAT_STUNNED;});
        Check(f.Remaining()==9960);
        f.creature.casting=true;
        f.Tick(5000,40,[&]{f.creature.casting=false;});
        Check(f.Remaining()==9920);
    }
    {
        RandomFixture f; f.Start();
        f.Tick(1000,40);
        Check(f.lastArrival==-1 && f.Remaining()==10000);
        f.creature.AddUnitState(UNIT_STAT_ROOT);
        f.Tick(5000,40,[&]{f.creature.ClearUnitState(UNIT_STAT_ROOT);});
        // Even a natural arrival in the release update cannot import the
        // preceding blocked interval into the waiting timer.
        Check(f.lastArrival==0 && f.Remaining()==9960 && f.creature.launches==1);
    }
    {
        RandomFixture f; f.Start(); f.Arrive(); f.Tick(1000,40);
        f.creature.casting=true; f.Tick(5000,40); Check(f.Remaining()==9000);
        f.Tick(5000,40,[&]{ NativeCastPauseRelease(&f.creature); f.creature.casting=false; });
        Check(f.Remaining()==8960);
        NativeCastPauseRelease(&f.creature); // Unrelated nonblocking cast does not invalidate.
        f.Tick(1000,40); Check(f.Remaining()==7960);
        f.creature.casting=true;
        NativeFinishPauseRelease(&f.creature); f.creature.casting=false;
        f.Tick(5000,40); Check(f.Remaining()==7920);
    }
    {
        RandomFixture f; f.Start(); f.Arrive();
        f.creature.AddUnitState(UNIT_STAT_DISTRACTED);
        f.Tick(5000,40);
        Check(f.Remaining()==0 && f.creature.launches==1); // Existing random branch.
        f.creature.ClearUnitState(UNIT_STAT_DISTRACTED);
        f.random.Reset(f.creature);
        f.Tick(5000,40); Check(f.Remaining()==10 && f.creature.launches==1);
        f.Tick(10,10); Check(f.creature.launches==2);
    }
    {
        RandomFixture f; f.Start(); f.Arrive();
        OtherMovement distract; distract.type=DISTRACT_MOTION_TYPE;
        f.random.Interrupt(f.creature);
        f.motion.stack.push_back(&distract);
        f.creature.AddUnitState(UNIT_STAT_DISTRACTED);
        f.Tick(5000,40); Check(distract.received==40 && f.Remaining()==10000);
        f.Tick(5000,40,[&]{
            f.motion.stack.pop_back();
            f.creature.ClearUnitState(UNIT_STAT_DISTRACTED);
            f.random.Reset(f.creature);
        });
        Check(f.Remaining()==10 && f.creature.launches==1);
    }
    for(bool afterSpline : {false,true})
    {
        RandomFixture f; f.Start();
        auto reset=[&]{f.random.Reset(f.creature);};
        f.Tick(5000,40,afterSpline ? std::function<void()>{} : reset,
            afterSpline ? std::function<void()>{reset} : std::function<void()>{});
        Check(f.Remaining()==10 && f.creature.launches==1);
        f.Tick(10,10); Check(f.creature.launches==2);
    }
    {
        RandomFixture f; f.Start();
        std::unique_ptr<RandomMovementGenerator> replacement;
        f.Tick(5000,40,{},[&]{
            replacement=std::make_unique<RandomMovementGenerator>(f.creature);
            f.motion.stack.back()=replacement.get();
            replacement->Initialize(f.creature);
        });
        Check(replacement->i_nextMoveTime.GetExpiry()==10 && f.creature.launches==1);
    }
    {
        RandomFixture f; f.Start();
        f.Tick(5000,40,{},[&]{
            MoveSplineInit replacement(f.creature,"replacement");
            replacement.args.path={{1,1,0},{11,1,0}}; replacement.Launch();
        });
        Check(f.lastArrival==-1 && f.Remaining()==10000 && f.creature.launches==2);
        f.Tick(5000,40); Check(f.lastArrival==3000 && f.Remaining()==7000);
    }
    {
        RandomFixture f; f.Start();
        f.Tick(5000,40,[&]{
            MoveSplineInit replacement(f.creature,"event replacement");
            replacement.args.path={{1,1,0},{11,1,0}}; replacement.Launch();
        });
        Check(f.lastArrival==-1 && f.Remaining()==10000 && f.creature.launches==2);
        f.Tick(5000,40); Check(f.lastArrival==3000 && f.Remaining()==7000);
    }
    for(int stopKind : {0,1,2})
    {
        RandomFixture f; f.Start();
        f.Tick(500,40,[&]{
            if(stopKind==0) f.creature.StopMoving();
            else if(stopKind==1) f.creature.DisableSpline();
            else { MoveSplineInit stop(f.creature,"direct stop"); stop.SetStop(); stop.Launch(); }
        });
        Check(f.lastArrival==-1 && f.Remaining()==9960);
    }
    {
        RandomFixture f; f.Start();
        f.Tick(5000,40,{},[&]{f.creature.StopMoving();});
        Check(f.lastArrival==-1 && f.Remaining()==9960);
        f.random.AddPauseTime(180000);
        f.random.AddPauseTime(1000); Check(f.Remaining()==180000);
        f.Tick(5000,40); Check(f.Remaining()==179960);
        f.Tick(179959,40); Check(f.Remaining()==1 && f.creature.launches==1);
        f.Tick(1,1); Check(f.creature.launches==2);
    }
    for(bool duringEvents : {false,true})
    {
        RandomFixture f; f.Start();
        auto pause=[&]{f.creature.PauseOutOfCombatMovement();};
        f.Tick(5000,40,duringEvents ? std::function<void()>{pause} : std::function<void()>{},
            duringEvents ? std::function<void()>{} : std::function<void()>{pause});
        Check(f.lastArrival==-1 && f.Remaining()==179960 && f.creature.launches==1);
    }
    {
        RandomFixture f; f.creature.flying=true; f.Start(); Check(f.Remaining()==0);
        f.Tick(uint32(f.spline.Duration())+5000,40);
        Check(f.creature.launches==2 && f.Remaining()==0);
    }
    for(float rate : {0.5f,2.f})
    {
        RandomFixture f; f.Start(); sWorld.timeRate=rate;
        f.Tick(uint32(5000/rate),40);
        Check(f.lastArrival==3000 && f.Remaining()==7000);
        sWorld.timeRate=1.f;
    }
    {
        RandomFixture f; f.Start(); f.Arrive();
        f.random.i_nextMoveTime.Reset(INT32_MAX);
        f.Tick(UINT32_MAX,40); Check(f.creature.launches==2 && f.Remaining()==10000);
        for(int32 expired : {int32(-1),int32(INT32_MIN)})
        {
            f.Arrive(); f.random.i_nextMoveTime.Reset(expired);
            uint32 previous=f.creature.launches;
            f.Tick(UINT32_MAX,40); Check(f.creature.launches==previous+1 && f.Remaining()==10000);
        }
    }
    {
        RandomFixture f; f.creature.randomPointOK=false;
        f.Tick(50,50); Check(f.creature.launches==0 && f.Remaining()==1007);
        f.Tick(1006,40); Check(f.Remaining()==1);
        f.Tick(1,1); Check(f.creature.launches==0 && f.Remaining()==1007);
    }
    {
        RandomFixture f; f.creature.rejectLaunch=true;
        f.Tick(50,50); Check(f.creature.launches==0 && f.Remaining()==10000);
        f.Tick(5000,40); Check(f.lastArrival==-1 && f.Remaining()==9960);
    }
    for(bool workers : {false,true})
    {
        RandomFixture f; f.workers=workers; f.Start(); f.Arrive();
        f.Tick(10000,40,{},{},[&]{f.creature.AddUnitState(UNIT_STAT_STUNNED);});
        Check(f.creature.launches==1 && f.Remaining()==0 && !f.motion.m_needsAsyncUpdate);
        f.creature.ClearUnitState(UNIT_STAT_STUNNED);
        f.Tick(40,40); Check(f.creature.launches==2);
    }
    for(bool workers : {false,true})
    {
        RandomFixture f; f.workers=workers; f.Start(); f.Arrive();
        f.Tick(10000,40,{},{},[&]{f.random.Reset(f.creature);});
        Check(f.creature.launches==1 && f.Remaining()==50);
        f.Tick(40,40); Check(f.Remaining()==10);
        f.Tick(10,10); Check(f.creature.launches==2);
    }
    {
        RandomFixture f; f.Start();
        f.creature.m_motionRealDiff=123;
        f.creature.m_splineArrivalIdleMs=777;
        uint32 previousClock=f.spline.m_lastUpdateMs;
        WorldTimer::now+=5000;
        UpdateData observer;
        f.creature.BuildSplineMovementUpdate(&observer);
        Check(!f.spline.Finalized() && f.spline.timePassed()==0 && f.spline.m_lastUpdateMs==previousClock);
        Check(f.creature.GetMotionRealDiff()==123 && f.creature.GetSplineArrivalIdleMs()==777);
    }
    {
        RandomFixture f; f.Start(); f.Arrive();
        f.motion.UpdateMotion(10); // modules/mod-playerbots DebugAction direct caller.
        Check(f.Remaining()==9990);
        OtherMovement other; f.motion.stack.back()=&other;
        f.Tick(5000,40); Check(other.received==40);
    }
    {
        RandomFixture f(100); f.Start();
        f.Tick(5000,40); Check(f.random.i_expireTime==10);
        f.Tick(5000,10); Check(f.motion.expired==1); // Lifetime remains logical.
    }
    std::cout << "PASS: native random pause, completion idle, blocks/resume, resets/replacement, interaction, flying, wrap/overflow, time rate and async dispatch\n";
}
