#include "LocalPullSafety.h"
#include "DeathLoopGuard.h"
#include "TestbotLeveling.h"
#include "RouteOrderJoin.h"
#include <cassert>
#include <ctime>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

using uint32 = std::uint32_t;
using uint64 = std::uint64_t;
using int32 = std::int32_t;
struct ObjectGuid
{
    unsigned id=0;
    ObjectGuid(unsigned id=0): id(id) {}
    operator unsigned() const { return id; }
    bool IsCreature() const { return id!=0; }
};
using namespace ai;
constexpr unsigned UNIT_FIELD_FLAGS=0, UNIT_FLAG_SPAWNING=1, UNIT_FLAG_NOT_SELECTABLE=2,
    UNIT_FLAG_IMMUNE_TO_NPC=4, CREATURE_FLAG_EXTRA_NO_ASSIST=1, CREATURE_FLAG_EXTRA_NO_AGGRO=2;
constexpr int POWER_MANA=0, TYPEID_PLAYER=1, MOVEFLAG_SWIMMING=1,
    CONFIG_FLOAT_CREATURE_FAMILY_ASSISTANCE_RADIUS=0;
namespace BotState { constexpr int BOT_STATE_COMBAT=1; }
struct Map { bool instance=false; bool Instanceable() const { return instance; } } map, otherMap;
struct Unit
{
    virtual ~Unit() = default;
    ObjectGuid guid=0;
    float x=0,y=0,z=0, health=100;
    int level=19, faction=1;
    bool alive=true, combat=false, inWorld=true, hostile=true, visible=true;
    unsigned flags=0, owner=0;
    Map* mapPtr=&map;
    struct { bool HasMovementFlag(int) const { return false; } } m_movementInfo;
    float GetPositionX() const { return x; } float GetPositionY() const { return y; }
    float GetPositionZ() const { return z; } float GetHealthPercent() const { return health; }
    Map* GetMap() const { return mapPtr; } uint32 GetMapId() const { return 0; }
    bool IsInWorld() const { return inWorld; } bool IsAlive() const { return alive; }
    bool IsDead() const { return !alive; } bool IsInCombat() const { return combat; }
    int GetLevel() const { return level; } virtual int GetTypeId() const { return 0; }
    bool IsInWater() const { return false; } void* GetTransport() const { return nullptr; }
    bool HasFlag(int, unsigned mask) const { return flags & mask; }
    unsigned GetCharmerOrOwnerGuid() const { return owner; }
    int GetFactionTemplateId() const { return faction; }
    bool IsFriendlyTo(Unit const* u) const { return faction==u->faction || faction==2; }
    bool IsHostileTo(Unit const*) const { return hostile; }
    bool CanAttackOnSight(Unit const*) const { return hostile; }
    float GetAttackDistance(Unit const*) const { return 18; }
    bool IsWithinLOSInMap(Unit const* u) const { return visible && u->visible; }
    bool IsWithinDistInMap(Unit const* u,float range) const
    { return mapPtr==u->mapPtr && local_pull::DistanceSq({x,y,z},{u->x,u->y,u->z}) <= range*range; }
};
struct Creature: Unit
{
    unsigned extra=0, m_invisibilityMask=0;
    bool critter=false, evading=false, passive=false;
    struct Info { float call_for_help_range=5; } info;
    bool IsCritter() const { return critter; } bool IsInEvadeMode() const { return evading; }
    bool HasExtraFlag(unsigned mask) const { return extra & mask; }
    bool CanInitiateAttack() const { return alive && !passive && !HasExtraFlag(CREATURE_FLAG_EXTRA_NO_AGGRO); }
    Info const* GetCreatureInfo() const { return &info; }
    bool CanAssistTo(Unit const*,Unit const*,bool checkfaction=true) const;
};
#include "NativeLocalAssist.inc"
struct Group { struct Slot { ObjectGuid guid; }; std::vector<Slot> slots;
    auto const& GetMemberSlots() const { return slots; } };
struct Player: Unit
{
    struct Roster { ObjectGuid leader; std::vector<ObjectGuid> members; };
    std::shared_ptr<Roster> roster;
    Group* group=nullptr;
    bool excluded=false, organic=true, real=false, hardcore=false, bg=false, session=true;
    unsigned mana=100,maxMana=100;
    int GetTypeId() const override { return TYPEID_PLAYER; }
    Group* GetGroup() const { return group; }
    int GetPowerType() const { return POWER_MANA; }
    unsigned GetPower(int) const { return mana; } unsigned GetMaxPower(int) const { return maxMana; }
    bool InBattleGround() const { return bg; } bool IsHardcore() const { return hardcore; }
    void* GetSession() const { return session ? (void*)this : nullptr; }
    ObjectGuid GetObjectGuid() const { return guid; }
    auto GetRouteRoster() const { return roster; }
};
struct { std::map<unsigned,Player*> players;
    Player* GetPlayer(unsigned id) { return players.count(id) ? players[id] : nullptr; } } sObjectMgr;
struct { float range=5; float getConfig(int) const { return range; } } sWorld;
struct { testbot_leveling::Config testbotLeveling; DeathLoopConfig deathLoop;
    float reactDistance=60; } sPlayerbotAIConfig;

struct WorldPosition
{
    unsigned mapId=0; float x=0,y=0,z=0;
    WorldPosition() = default;
    WorldPosition(unsigned m,float x,float y,float z): mapId(m),x(x),y(y),z(z) {}
    WorldPosition(Unit const* u): x(u->x),y(u->y),z(u->z) {}
    float getX() const { return x; } float getY() const { return y; } float getZ() const { return z; }
    unsigned getMapId() const { return mapId; }
    float sqDistance(WorldPosition const& p) const { return local_pull::DistanceSq({x,y,z},{p.x,p.y,p.z}); }
    float sqDistance2d(WorldPosition const& p) const { return (x-p.x)*(x-p.x)+(y-p.y)*(y-p.y); }
    float distance(Unit const* u) const { return std::sqrt(sqDistance(WorldPosition(u))); }
};
using HazardPosition=std::pair<WorldPosition,float>;
struct UntypedValue { virtual ~UntypedValue() = default; };
struct PossibleTargetsValue: UntypedValue
{
    bool known=true; std::list<ObjectGuid> value;
    std::list<ObjectGuid> const* CachedTargets() const { return known ? &value : nullptr; }
};
template<class T> struct Value { T value{}; T Get() const { return value; } };
struct AiObjectContext
{
    bool stateKnown=true;
    DeathLoopState death; testbot_leveling::State state;
    Value<DeathLoopState*> dv{&death}; Value<testbot_leveling::State*> sv{&state}; Value<bool> equal{true};
    Value<std::list<ObjectGuid>> attackers;
    Value<std::list<HazardPosition>> hazards;
    PossibleTargetsValue nearby;
    template<class T> Value<T>* GetValue(char const*)
    {
        if constexpr(std::is_same_v<T,DeathLoopState*>) return &dv;
        else if constexpr(std::is_same_v<T,testbot_leveling::State*>) return &sv;
        else if constexpr(std::is_same_v<T,bool>) return &equal;
        else if constexpr(std::is_same_v<T,std::list<ObjectGuid>>) return &attackers;
        else return &hazards;
    }
    UntypedValue* GetUntypedValue(char const*) { return &nearby; }
    bool HasValue(std::string const& name) const { return name != "testbot leveling" || stateKnown; }
};
struct PlayerbotAI
{
    Player bot; AiObjectContext context; std::map<unsigned,Creature*> units; bool combatState=false, activeMaster=false;
    Player* GetBot() { return &bot; } AiObjectContext* GetAiObjectContext() { return &context; }
    Creature* GetCreature(unsigned id) { return units.count(id) ? units[id] : nullptr; }
    Unit* GetUnit(unsigned id) { return GetCreature(id); }
    bool IsStateActive(int) const { return combatState; }
    bool IsRealPlayer(Player const* p=nullptr) const { return p ? p->real : bot.real; }
    bool HasRealPlayerMaster() const { return bot.excluded; }
    bool HasActivePlayerMaster() const { return activeMaster; }
};
template<class T> struct HashMapHolder
{
    struct ReadGuard { explicit ReadGuard(int) {} };
    static int GetLock() { return 0; }
    static auto const& GetContainer() { return sObjectMgr.players; }
};
namespace ai { bool UsesConsistentDeathRecovery(PlayerbotAI*); }
#include "NativeLocalScope.inc"
#define AI_VALUE(T,N) context->GetValue<T>(N)->Get()
#define AI_VALUE_LAZY(T,N) AI_VALUE(T,N)
#include "NativeLocalPull.inc"
struct PathNodePoint { WorldPosition point; bool walk=true;
    bool isWalkable() const { return walk; } };
template<class Iterator> bool IsVerticalElevatorStop(Iterator,Iterator) { return false; }
struct TravelPath
{
    std::vector<PathNodePoint> fullPath; bool snap=false;
    bool HasStartSnap() const { return snap; }
    auto getNextPoint(Unit*,float,bool,Unit*) { return fullPath.begin(); }
    void cutTo(PathNodePoint const&,bool) {}
    void ClipPath(PlayerbotAI*,Unit*,bool,bool=true);
};
#include "NativeLocalClip.inc"

unsigned checks=0;
#define CHECK(X) do { ++checks; if (!(X)) { std::cerr << "line " << __LINE__ << ": " #X << '\n'; std::exit(1); } } while(0)
struct Fixture
{
    PlayerbotAI ai; std::array<Creature,80> mobs;
    Fixture()
    {
        sPlayerbotAIConfig={}; sWorld.range=5; sObjectMgr.players.clear(); map.instance=false;
        for (unsigned i=0;i<mobs.size();++i) { mobs[i].guid=i+1; mobs[i].x=1000+i*100; }
    }
    Creature* Add(unsigned i,float x,float y=0)
    {
        mobs[i].x=x; mobs[i].y=y; ai.units[i+1]=&mobs[i];
        ai.context.nearby.value.push_back(i+1); return &mobs[i];
    }
    local_pull::Assessment View() { return {&ai,ai.context.nearby.value}; }
    TravelPath Path(std::initializer_list<float> xs)
    {
        TravelPath p; for(float x:xs) p.fullPath.push_back({{0,x,0,0},true});
        p.ClipPath(&ai,&ai.bot,false); return p;
    }
};
int main()
{
    using namespace local_pull;
    CHECK(Entry({0,0,0},{100,0,0},{50,0,0},20)==0.3f);
    CHECK(Entry({45,0,0},{0,0,0},{50,0,0},20)==1);
    CHECK(Entry({45,0,0},{70,0,0},{50,0,0},20)==0);
    CHECK(Entry({0,0,40},{100,0,40},{50,0,0},20)==1);
    CHECK(!Risk{}.Allowed(1));
    {
        Fixture f;
        f.ai.bot.alive=false; CHECK(!Applies(&f.ai)); f.ai.bot.alive=true;
        f.ai.bot.hardcore=true; CHECK(!Applies(&f.ai)); f.ai.bot.hardcore=false;
        f.ai.bot.bg=true; CHECK(!Applies(&f.ai)); f.ai.bot.bg=false;
        map.instance=true; CHECK(!Applies(&f.ai)); map.instance=false;
        f.ai.bot.real=true; CHECK(!Applies(&f.ai)); f.ai.bot.real=false;
        f.ai.activeMaster=true; CHECK(!Applies(&f.ai)); f.ai.activeMaster=false;
        f.ai.bot.session=false; CHECK(!Applies(&f.ai)); f.ai.bot.session=true;
        Player leader; leader.real=true; leader.guid=100; sObjectMgr.players[100]=&leader;
        f.ai.bot.roster=std::make_shared<Player::Roster>(); f.ai.bot.roster->leader=100;
        CHECK(!Applies(&f.ai)); leader.real=false; CHECK(Applies(&f.ai));
        sPlayerbotAIConfig.testbotLeveling.pullGuard=false; CHECK(!Applies(&f.ai));
    }
    for (bool organic: {false,true})
    {
        Fixture f; f.ai.bot.organic=organic; CHECK(Applies(&f.ai));
        f.ai.context.stateKnown=organic; // RNDBOT never needs a TESTBOT state allocation
        auto* target=f.Add(0,40); auto* add=f.Add(1,45);
        CHECK(f.View().Evaluate(target).adds==1);
        CHECK(f.View().Evaluate(target).Allowed(f.View().Limit()));
        target->level=22; CHECK(!f.View().LevelAllowed(target,false));
        CHECK(f.View().LevelAllowed(target,true)); target->level=19;
        f.Add(2,44); CHECK(!f.View().Evaluate(target).Allowed(f.View().Limit()));
        f.ai.context.equal.value=false; CHECK(f.View().Limit()==0);
        f.ai.context.equal.value=true; f.ai.bot.health=40; CHECK(f.View().Limit()==0);
        f.ai.bot.health=100; f.ai.bot.mana=10; CHECK(f.View().Limit()==0);
        f.ai.bot.mana=100;
        f.ai.bot.combat=true; CHECK(!Applies(&f.ai)); f.ai.bot.combat=false;
        f.ai.bot.excluded=true; CHECK(!Applies(&f.ai)); f.ai.bot.excluded=false;
        add->x=100; f.mobs[2].x=200; CHECK(f.View().Evaluate(target).adds==0);
        // A new decision reads live positions of the same cached GUIDs.
        add->x=45; CHECK(f.View().Evaluate(target).adds==1);
        add->extra=CREATURE_FLAG_EXTRA_NO_ASSIST|CREATURE_FLAG_EXTRA_NO_AGGRO;
        CHECK(f.View().Evaluate(target).adds==0);
    }
    {
        Fixture f; auto* target=f.Add(0,40); auto* assistant=f.Add(1,44);
        assistant->passive=true; CHECK(f.View().Evaluate(target).adds==1); // assist, no proximity aggro
        assistant->extra=CREATURE_FLAG_EXTRA_NO_ASSIST; CHECK(f.View().Evaluate(target).adds==0);
        assistant->extra=0; assistant->faction=2;
        sWorld.range=10; target->info.call_for_help_range=0;
        CHECK(f.View().Evaluate(target).adds==0); // family requires same faction
        target->info.call_for_help_range=5; CHECK(f.View().Evaluate(target).adds==1);
        assistant->visible=false; CHECK(f.View().Evaluate(target).adds==0);
        assistant->visible=true; assistant->owner=1; CHECK(f.View().Evaluate(target).adds==0);
        assistant->owner=0; assistant->combat=true; CHECK(f.View().Evaluate(target).adds==0);
        assistant->combat=false; assistant->z=50; CHECK(f.View().Evaluate(target).adds==0);
    }
    {
        Fixture f; f.Add(0,40); f.Add(1,44); f.Add(2,45);
        Player helper; helper.guid=100; Group group; group.slots={{100}};
        f.ai.bot.group=&group; sObjectMgr.players[100]=&helper;
        f.ai.bot.roster=std::make_shared<Player::Roster>(); f.ai.bot.roster->members={100};
        CHECK(f.View().Limit()==2); CHECK(f.View().Evaluate(&f.mobs[0]).Allowed(f.View().Limit()));
        helper.x=100; CHECK(f.View().Limit()==1);
        helper.x=0; helper.alive=false; CHECK(f.View().Limit()==1);
        helper.alive=true; helper.mapPtr=&otherMap; CHECK(f.View().Limit()==1);
        helper.mapPtr=&map; helper.health=10; CHECK(f.View().Limit()==1);
    }
    {
        Fixture f; auto* near=f.Add(0,40); f.Add(1,45); auto* edge=f.Add(2,-40);
        Candidates<Creature*> choices; choices.Add(near,2,40); choices.Add(edge,2,45);
        auto view=f.View(); CHECK(choices.Select([&](Creature* c){ return view.Evaluate(c); },
            [&](Creature*,Risk r){ return r.Allowed(view.Limit()); })==edge);
        Candidates<Creature*> priority; priority.Add(near,2,40); priority.Add(edge,1,35);
        view=f.View(); CHECK(priority.Select([&](Creature* c){ return view.Evaluate(c); },
            [&](Creature*,Risk r){ return r.Allowed(view.Limit()); })==near);
        Candidates<int*> bounded; std::array<int,20> items{};
        for(unsigned i=0;i<items.size();++i) bounded.Add(&items[i],1,float(i));
        unsigned evaluated=0;
        CHECK(!bounded.Select([&](int*){ ++evaluated; return Risk{}; },[](int*,Risk r){return r.Allowed(1);}));
        CHECK(evaluated==MaxCandidates);
    }
    {
        Fixture f; auto* c=f.Add(0,40);
        for(unsigned i=1;i<64;++i) f.Add(i,1000+i*100);
        CHECK(f.View().Evaluate(c).complete);
        f.Add(64,8000); CHECK(!f.View().Evaluate(c).complete);
        CHECK(f.View().WalkFraction({0,0,0},{10,0,0})==0);
        CHECK(f.Path({10,20}).fullPath.empty());
    }
    {
        Fixture f; auto* c=f.Add(0,40);
        for(unsigned i=1;i<64;++i) f.Add(i,41);
        auto risk=f.View().Evaluate(c);
        CHECK(risk.complete && risk.adds==2 && !risk.Allowed(1)); // stop at a proven rejection
    }
    {
        Fixture f;
        CHECK(f.Path({0,100}).fullPath.back().point.x==100); // no nearby danger: ordinary road
        f.Add(0,50); CHECK(f.Path({0,100}).fullPath.back().point.x==100); // a solo pull is allowed
        f.Add(1,54); f.Add(2,55);
        auto blocked=f.Path({0,100}); CHECK(!blocked.fullPath.empty());
        CHECK(blocked.fullPath.back().point.x < 30); // stops outside the expanded aggro sphere
        auto bypass=f.Path({0,-100}); CHECK(bypass.fullPath.back().point.x==-100);
        f.ai.bot.x=49; auto egress=f.Path({49,0}); CHECK(egress.fullPath.back().point.x==0);
        auto deeper=f.Path({49,51}); CHECK(deeper.fullPath.size()==1);
        f.ai.bot.x=0;
        auto prefix=f.Path({0,-5,-10,-15,-20,-25,-30});
        CHECK(prefix.fullPath.back().point.x==-20); // four segments, suffix deferred
        f.ai.bot.excluded=true; CHECK(f.Path({0,100}).fullPath.back().point.x==100);
        f.ai.bot.excluded=false;
        TravelPath directed; directed.fullPath={{{0,0,0,0},true},{{0,100,0,0},true}};
        directed.ClipPath(&f.ai,&f.ai.bot,false,false); CHECK(directed.fullPath.back().point.x==100);
        f.ai.context.nearby.known=false; CHECK(f.Path({0,100}).fullPath.back().point.x==100);
        f.ai.context.nearby.known=true;
        TravelPath ignored; ignored.fullPath={{{0,0,0,0},true},{{0,100,0,0},true}};
        ignored.ClipPath(&f.ai,&f.ai.bot,true); CHECK(ignored.fullPath.back().point.x==100);
    }
    {
        Fixture f; sPlayerbotAIConfig.deathLoop.deaths=1;
        f.ai.context.death.OnDeath(0,100,0,time(nullptr),nullptr,sPlayerbotAIConfig.deathLoop);
        auto* c=f.Add(0,100); CHECK(f.View().Evaluate(c).avoided);
        f.ai.bot.x=100; auto leaving=f.Path({100,-100}); CHECK(leaving.fullPath.back().point.x==-100);
        f.ai.bot.x=-100; CHECK(f.Path({-100,100}).fullPath.size()==1);
        // The first zone may be left, but entering/crossing a second one is
        // still forbidden. A short outward prefix can end inside its start.
        f.ai.context.death.OnDeath(0,-300,0,time(nullptr),nullptr,sPlayerbotAIConfig.deathLoop);
        CHECK(f.ai.context.death.WalkEntersZone(0,100,0,-600,0,time(nullptr),150));
        CHECK(!f.ai.context.death.WalkEntersZone(0,110,0,120,0,time(nullptr),150));
        CHECK(!f.ai.context.death.WalkEntersZone(0,250,0,260,0,time(nullptr),150));
        CHECK(!f.ai.context.death.WalkEntersZone(1,-600,0,100,0,time(nullptr),150));
        CHECK(!f.ai.context.death.WalkEntersZone(0,-600,0,100,0,time(nullptr)+1900,150));
    }
    {
        Fixture f; for(unsigned i=0;i<10;++i) f.Add(i,1000+i*100);
        auto view=f.View(); for(unsigned i=0;i<8;++i) CHECK(view.Evaluate(&f.mobs[i]).complete);
        CHECK(!view.Evaluate(&f.mobs[8]).complete); CHECK(view.Evaluate(&f.mobs[0]).complete);
    }
    std::cout << "Local pull safety: " << checks << " checks passed (production adapter, native assist, ClipPath; UBSan)\n";
}
