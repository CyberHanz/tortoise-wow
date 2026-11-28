"""Native recovery fragments with deterministic map, packet and path services.

Run with python3. No realm/database/client is used. These tests exercise actual
production control flow, not the navmesh or a complete Engine::DoNextAction.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BOT = ROOT / "modules/mod-playerbots/src/playerbot"


def read(file):
    return (ROOT / file).read_text(encoding="utf-8")


def method(source, signature):
    first = source.index(signature)
    depth = 0
    for token in re.finditer(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*[\s\S]*?\*/|[{}]', source[first:]):
        if token.group() == "{":
            depth += 1
        elif token.group() == "}":
            depth -= 1
            if depth == 0:
                return source[first:first + token.end()]
    raise AssertionError(signature)


def section(source, start, end):
    first = source.index(start)
    return source[first:source.index(end, first + len(start))]


def run(name, source):
    with tempfile.TemporaryDirectory(prefix="dead-recovery-") as output:
        cpp, binary = Path(output) / "test.cpp", Path(output) / "test"
        cpp.write_text(source, encoding="utf-8")
        compiled = subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra",
                                   "-Wno-unused-parameter", str(cpp), "-o", str(binary)],
                                  capture_output=True, text=True)
        if compiled.returncode:
            raise AssertionError(compiled.stderr)
        subprocess.run([str(binary)], check=True)
    print(name + " passed", flush=True)


corpse = read("modules/mod-playerbots/src/playerbot/strategy/actions/ReviveFromCorpseAction.cpp")
release = read("modules/mod-playerbots/src/playerbot/strategy/actions/ReleaseSpiritAction.h")
ai = read("modules/mod-playerbots/src/playerbot/PlayerbotAI.cpp")
misc = read("src/game/Handlers/MiscHandler.cpp")
player = read("src/game/Objects/Player.cpp")
header = read("modules/mod-playerbots/src/playerbot/strategy/actions/ReviveFromCorpseAction.h")
auto_release = method(release[release.index("class AutoReleaseSpiritAction"):], "virtual bool isUseful() override")
auto_release = auto_release.replace("virtual bool isUseful() override", "bool AutoReleaseSpiritAction::isUseful()", 1)
resurrector = method(release, "bool CanResurrect(Player* member) const").replace(
    "bool CanResurrect(Player* member) const", "bool AutoReleaseSpiritAction::CanResurrect(Player* member) const", 1)
release_state = section(release, "        bool m_waitingForResurrection", "    };")
route_state = section(header, "        struct InstanceRecovery", "        env_hazard::EndpointCache")
reclaim_wait = section(corpse, "    if (master && !bot->HasFlag", "    ReclaimSafetyKey checkedPosition")
find_prefix = section(corpse, "bool FindCorpseAction::Execute(", "    bool const consistentRecovery =")
fallback = section(corpse, "            else if (!moved && !ai->HasActivePlayerMaster())", "            else if (!moved)\n")
fallback = fallback.replace("else if", "if", 1)
native_enter = section(misc, "    MapEntry const* pTargetMap =", "void WorldSession::HandleUpdateAccountData")
native_revive = section(player, "        // Revive player who died inside instance.", "        // check if we can enter before stopping combat")
native_repop = section(player, "    bool noHumanHelp =", "    if (BattleGround *bg = GetBattleGround())")

common = r'''
#include <cassert>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <list>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>
using uint32=uint32_t; using int32=int32_t; using uint8=uint8_t;
time_t fakeNow=100;
#define time(...) fakeNow
constexpr int PLAYER_FLAGS=1, PLAYER_FLAGS_GHOST=2, DEAD=1, ALIVE=0, JUST_DIED=2;
constexpr int CMSG_AREATRIGGER=1, IDLE_MOTION_TYPE=0, CONDITION_FROM_AREATRIGGER=0;
constexpr int IN_MILLISECONDS=1000, UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL=1;
constexpr int UNIT_FIELD_FLAGS=3,UNIT_FLAG_SILENCED=4,SPELL_PREVENTION_TYPE_SILENCE=1;
constexpr int SPELL_EFFECT_RESURRECT=1,SPELL_EFFECT_RESURRECT_NEW=2,SPELL_EFFECT_SELF_RESURRECT=3;
constexpr int CURRENT_GENERIC_SPELL=0,CURRENT_MAX_SPELL=2,MAX_SPELL_REAGENTS=2,POWER_HEALTH=-2,MAX_POWERS=5;
using Powers=int;using CurrentSpellTypes=int;
struct SpellEntry {uint32 effect=SPELL_EFFECT_RESURRECT,Category=0,PreventionType=0,cost=10;int powerType=0;bool nonCombat=true;
 int Reagent[MAX_SPELL_REAGENTS]={0,0};uint32 ReagentCount[MAX_SPELL_REAGENTS]={0,0},Totem[2]={0,0};
 bool HasEffect(int e)const{return effect==uint32(e);}bool IsNonCombatSpell()const{return nonCombat;}};
std::map<uint32,SpellEntry> spellRows{{1,{}}};struct Spell;
constexpr int LANG_INSTANCE_AVAILABLE_IN_PHASE=0, LANG_LEVEL_MINREQUIRED=0;
constexpr int CONFIG_BOOL_INSTANCE_IGNORE_LEVEL=1, CONFIG_BOOL_SOLO_DUNGEON_REPOP_ALIVE=2;
struct MapEntry {uint32 id=0, parent=0; bool dungeon=false, raid=false; const char* name="map";
 bool IsDungeon()const{return dungeon;} bool IsRaid()const{return raid;} bool IsContinent()const{return !dungeon;}};
struct MapStore {std::map<uint32,MapEntry> rows; template<class T> const T* LookupEntry(uint32 id){auto i=rows.find(id);return i==rows.end()?nullptr:&i->second;}} sMapStorage;
struct Location {uint32 mapId=0; float x=0,y=0,z=0,o=0;};using WorldLocation=Location;
struct AreaTriggerEntry {uint32 id=0,mapid=0;float x=0,y=0,z=0;};
using AreaTrigger=AreaTriggerEntry;
struct AreaTriggerTeleport {Location destination; uint32 requiredPhase=0,requiredLevel=0,requiredCondition=0;std::string message;};
struct ObjectMgr {std::map<uint32,AreaTriggerEntry> triggers;std::map<uint32,AreaTriggerTeleport> teleports;
 auto const& GetAreaTriggersMap(){return triggers;}
 const AreaTriggerEntry* GetAreaTrigger(uint32 id){auto i=triggers.find(id);return i==triggers.end()?nullptr:&i->second;}
 const AreaTriggerTeleport* GetAreaTriggerTeleport(uint32 id){auto i=teleports.find(id);return i==teleports.end()?nullptr:&i->second;}
 const AreaTriggerTeleport* GetMapEntranceTrigger(uint32 map){for(auto const& t:teleports)if(t.second.destination.mapId==map)return &t.second;return nullptr;}
} sObjectMgr;
struct {const AreaTriggerEntry* LookupEntry(uint32 id){return sObjectMgr.GetAreaTrigger(id);}} sAreaTriggerStore;
struct {uint32 phase=10;bool solo=false;uint32 GetContentPhase(){return phase;}bool getConfig(int flag){return flag==CONFIG_BOOL_SOLO_DUNGEON_REPOP_ALIVE&&solo;}} sWorld;
struct Corpse {uint32 id=1,map=36,instance=7; time_t released=50;float x=0,y=0,z=0;
 float GetPositionX()const{return x;}float GetPositionY()const{return y;}float GetPositionZ()const{return z;}
 uint32 GetGUIDLow()const{return id;} uint32 GetMapId()const{return map;}time_t GetGhostTime()const{return released;}};
struct WorldPacket {uint32 id=0; WorldPacket(int=0){} WorldPacket& operator<<(uint32 i){id=i;return *this;}void rpos(int){}};
struct Event{};
struct Session;
struct Player;
struct GroupReference {Player* player=nullptr;GroupReference* following=nullptr;Player* getSource(){return player;}GroupReference* next(){return following;}};
struct Group {GroupReference* first=nullptr;GroupReference* GetFirstMember(){return first;}};
struct Motion {int GetCurrentMovementGeneratorType(){return IDLE_MOTION_TYPE;}};
struct Player {bool alive=false,ghost=true,hardcore=false,bg=false,moving=false,aiControlled=true,machineDriven=true;
 bool inWorld=true,teleporting=false,controlled=false,combat=false,silenced=false,ready=true,categoryReady=true,known=true,prohibited=false;
 uint32 power=100,health=100,guid=1;std::map<uint32,int> spells;std::map<uint32,uint32> items;Spell* cast=nullptr;
 auto const& GetSpellMap(){return spells;}bool HasSpell(uint32){return known;}bool IsSpellReady(SpellEntry const*){return ready;}
 bool HasSpellCategoryCooldown(uint32){return !categoryReady;}bool IsSpellProhibited(SpellEntry const*){return prohibited;}bool HasUnitState(int){return controlled;}
 uint32 GetPower(Powers){return power;}uint32 GetHealth(){return health;}bool HasItemCount(uint32 id,uint32 n){return items[id]>=n;}
 uint32 GetObjectGuid(){return guid;}Spell* GetCurrentSpell(CurrentSpellTypes type){return type==CURRENT_GENERIC_SPELL?cast:nullptr;}
 uint32 map=0,instance=0,level=60;float x=0;int bones=0,resurrections=0,graveyards=0;Group* group=nullptr;Corpse* body=nullptr;Session* session=nullptr;Motion motion;
 bool IsAlive(){return alive;} bool IsHardcore(){return hardcore;}bool InBattleGround(){return bg;}bool InArena(){return false;}
 bool HasFlag(int field,int){return field==UNIT_FIELD_FLAGS?silenced:ghost;} bool IsMoving(){return moving;}bool IsStopped(){return !moving;}bool IsInWorld(){return inWorld;}bool IsBeingTeleported(){return teleporting;}
 bool IsGameMaster(){return false;}bool HasChallenge(int){return false;}bool IsInCombat(){return combat;}uint32 GetLevel(){return level;}
 uint32 GetMapId(){return map;}uint32 GetInstanceId(){return instance;}MapEntry const* GetMap(){return sMapStorage.LookupEntry<MapEntry>(map);}
 float GetPositionX(){return x;}float GetPositionY(){return 0;}float GetPositionZ(){return 0;}
 float GetDistance(float to,float,float){return std::fabs(to-x);}const char* GetName(){return "bot";}
 Corpse* GetCorpse(){return body;}Group* GetGroup(){return group;}Session* GetSession(){return session;}Motion* GetMotionMaster(){return &motion;}
 int GetDeathState(){return alive?ALIVE:DEAD;}void ResurrectPlayer(float){if(!hardcore){alive=true;ghost=false;++resurrections;}}void SpawnCorpseBones(){body=nullptr;++bones;}
 bool TeleportTo(Location const& loc,uint32=0);void Repop();void LegacyRepop();
};
struct Spell {SpellEntry const* m_spellInfo;struct Targets{uint32 target=0;uint32 getUnitTargetGuid(){return target;}}m_targets;
 static uint32 CalculatePowerCost(SpellEntry const* s,Player*){return s->cost;}};
constexpr int CHALLENGE_LUNATIC=1;
bool conditionAllowed=true,entryAllowed=true,pathAllowed=true,transitionSuppressed=false;
bool IsConditionSatisfied(uint32,Player*,MapEntry const*,Player*,int){return conditionAllowed;}
bool Script_IsAIControlled(Player* p){return p->aiControlled;}
bool Script_IsMachineDriven(Player* p){return p->machineDriven;}
std::set<std::pair<float,float>> disconnected;
struct dtNavMeshQuery{};
static float CorpseEntrancePathLength(Location const& landing,Corpse const& corpse,dtNavMeshQuery&){
 if(landing.mapId!=corpse.map||disconnected.count({landing.x,corpse.x}))return -1;
 return std::fabs(landing.x-corpse.x);}
bool IsPointInAreaTriggerZone(AreaTriggerEntry const* t,uint32 map,float x,float,float,float delta){return t->mapid==map&&std::fabs(t->x-x)<=delta;}
char const* g_drtAreaTriggerResult=nullptr;
struct Session {Player* player;int errors=0;template<class...T>void SendAreaTriggerMessage(T...){++errors;}const char* GetMangosString(int){return "restricted";}void HandleAreaTriggerOpcode(WorldPacket&);};
struct LastMovement {uint32 lastAreaTrigger=0;};
struct AutoReleaseSpiritAction;
struct Context {LastMovement movement;AutoReleaseSpiritAction* release=nullptr;AutoReleaseSpiritAction* GetAction(const char*){return release;}template<class T>struct Value{LastMovement* value;LastMovement& Get(){return *value;}};template<class T>Value<T>* GetValue(const char*){static Value<T> v;v.value=&movement;return &v;}};
using AiObjectContext=Context;
enum class BotState {BOT_STATE_DEAD,BOT_STATE_NON_COMBAT,BOT_STATE_COMBAT};
bool corpseRun=false;
#define AI_VALUE(type,name) corpseRun
#define SET_AI_VALUE(type,name,value) (corpseRun=value)
float masterDistance=0;
#define AI_VALUE2(type,name,qualifier) masterDistance
struct {float farDistance=20,sightDistance=50;uint32 reactDelay=100;} sPlayerbotAIConfig;
struct {SpellEntry const* LookupSpellInfo(uint32 id){auto i=spellRows.find(id);return i==spellRows.end()?nullptr:&i->second;}bool UnitIsDead(Player* p){return !p->alive;}bool IsDistanceLessThan(float a,float b){return a<b;}bool IsDistanceGreaterThan(float a,float b){return a>b;}bool IsAlive(Player* p){return p->alive;}} sServerFacade;
struct {template<class...T>void outDetail(T...){}} sLog;
bool GetBotAI(Player* p){return p->aiControlled;}
namespace WorldTimer {uint32 getMSTime(){return fakeNow*1000;}uint32 getMSTimeDiff(uint32 a,uint32 b){return b-a;}}
namespace drtdiag {struct ZoneState{};constexpr int EV_PENDING=0,STEADY_INTERVAL_MS=0;bool Active(Player*){return false;}template<class...T>bool Allow(T...){return false;}template<class...T>void Out(T...){}template<class...T>void LogHandlerResult(T...){}template<class...T>ZoneState Zone(T...){return {};}}
struct PlayerbotAI {Player* bot;Player* master=nullptr;bool activeMaster=true,pending=false,realPlayer=false;int requests=0,errors=0,stops=0,healerCalls=0;Context ctx;Context* aiObjectContext=&ctx;BotState current=BotState::BOT_STATE_DEAD;
 struct PendingTransitionState {uint32 triggerId=0,sourceMapId=0,sourceInstanceId=0,startedAtMs=0,lastAttemptAtMs=0,attempts=0;} pendingTransition;
 std::mutex pendingTransitionMutex;
 bool IsRealPlayer(){return realPlayer;}bool HasActivePlayerMaster(){return activeMaster;}Player* GetGroupMaster(){return master;}
 bool IsAreaTriggerRelaySuppressed(){return transitionSuppressed;}bool HasPendingTransition(){return pending;}
 void StopMoving(){bot->moving=false;++stops;}void TellError(Player*,const char*){++errors;}
 void RequestUrgentTransition(uint32 id){++requests;pending=true;pendingTransition={id,bot->map,bot->instance,uint32(fakeNow*1000),0,0};StopMoving();}
 void ClearPendingTransition(uint32=0,bool stop=false){pending=false;pendingTransition={};if(stop)StopMoving();}
 bool DoSpecificAction(const char* name,Event,bool){if(std::string(name)=="spirit healer"){++healerCalls;return true;}return false;}
 bool DoSpecificAction(const char*,WorldPacket packet){if(pathAllowed){bot->x=sObjectMgr.GetAreaTrigger(packet.id)->x;ctx.movement.lastAreaTrigger=packet.id;}return pathAllowed;}
 bool ProcessPendingTransition();
 bool IsStateActive(BotState state){return current==state;}bool HasStrategy(const char*,BotState){return false;}void ChangeEngine(BotState state){current=state;}void OnResurrected();
};
// The existing transition action receives Event, not a raw packet.
struct PacketEvent:Event{};
struct AutoReleaseSpiritAction {Player* bot;PlayerbotAI* ai;bool isUseful();bool CanResurrect(Player*)const;
 void ResetResurrectionWait(){m_waitingForResurrection=false;}
 RELEASE_STATE
};
struct FindCorpseAction {Player* bot;PlayerbotAI* ai;int sameMap=0,moves=0;bool moveResult=true;
 Player* GetMaster(){return ai->master;}bool RecoverInstanceCorpse(Corpse const&);bool Execute(Event&);
 bool MoveTo(uint32 map,float x,float,float,bool,bool){assert(map==bot->map);++moves;if(moveResult)bot->moving=true;return moveResult;}void SetDuration(uint32){}
 void ResetCorpseRecovery(){m_instanceRecovery={};}
 bool ReclaimWait(){Player* master=ai->master;
'''

# Adapt only mock packet plumbing; the production pending-transition body itself
# is left intact, including its volume checks, counters and timeout ordering.
common = common.replace("struct Event{};", "struct Event {WorldPacket packet;Event(){}Event(const char*,WorldPacket p):packet(p){}};")
common = common.replace("RELEASE_STATE", release_state)
common = common.replace('bool DoSpecificAction(const char* name,Event,bool){if(std::string(name)=="spirit healer"){++healerCalls;return true;}return false;}',
    'bool DoSpecificAction(const char* name,Event e,bool){if(std::string(name)=="spirit healer"){++healerCalls;return true;}if(pathAllowed){bot->x=sObjectMgr.GetAreaTrigger(e.packet.id)->x;ctx.movement.lastAreaTrigger=e.packet.id;}return pathAllowed;}')
definitions = reclaim_wait + 'return true;}\n' + route_state + '};\n'
definitions += auto_release + '\n' + resurrector + '\n' + method(corpse, "static std::pair<bool, float> CorpseEntranceRank(") + '\n'
definitions += method(corpse, "bool FindCorpseAction::RecoverInstanceCorpse(") + '\n'
definitions += find_prefix + '++sameMap;return true;}\n'
definitions += 'bool Player::TeleportTo(Location const& loc,uint32){uint32 mapid=loc.mapId;\n' + native_revive + 'if(!entryAllowed)return false;map=loc.mapId;instance=7;x=loc.x;return true;}\n'
definitions += 'void Player::Repop(){uint32 TeleOptions=0;\n' + native_repop + 'ghost=true;map=0;instance=0;x=1000;++graveyards;}\n'
definitions += 'void Session::HandleAreaTriggerOpcode(WorldPacket& packet){Player* pPlayer=player;auto pTeleTrigger=sObjectMgr.GetAreaTriggerTeleport(packet.id);if(!pTeleTrigger)return;\n' + native_enter
definitions += method(ai, "bool PlayerbotAI::ProcessPendingTransition()") + '\n'
definitions += method(ai, "void PlayerbotAI::OnResurrected()") + '\n'
definitions += 'bool Fallback(PlayerbotAI* ai,Player* bot,bool moved){\n' + fallback + 'return moved;}\n'

checks = r'''
int main(){
 sMapStorage.rows={{0,{0,0,false,false}},{36,{36,0,true,false}},{37,{37,36,true,false}},{99,{99,0,true,false}}};
 sObjectMgr.triggers={{10,{10,0,0,0,0}},{11,{11,36,10,0,0}},{12,{12,0,20,0,0}}};
 sObjectMgr.teleports={{10,{{36,0,0,0,0}}},{11,{{37,10,0,0,0}}},{12,{{99,0,0,0,0}}}};
 Corpse body;Player bot,master,healer;bot.body=&body;bot.x=1000;master.aiControlled=false;master.map=36;master.instance=7;
 Session session{&bot};bot.session=&session;PlayerbotAI ai{&bot};ai.master=&master;
 GroupReference a{&bot},b{&master},c{&healer};a.following=&b;b.following=&c;Group group{&a};bot.group=&group;
 healer.map=36;healer.instance=7;healer.spells[1]=1;AutoReleaseSpiritAction release{&bot,&ai};ai.ctx.release=&release;FindCorpseAction find{&bot,&ai};Event event;
 // Native unreleased-body waiting, full wipe, partial wipe and explicit release.
 bot.map=36;bot.instance=7;bot.ghost=false;bot.body=nullptr;master.alive=true;
 assert(!release.isUseful());master.alive=false;healer.alive=true;assert(!release.isUseful());
 healer.alive=false;assert(release.isUseful());corpseRun=true;healer.alive=true;assert(release.isUseful());corpseRun=false;
 bot.hardcore=true;ai.activeMaster=false;assert(release.isUseful());ai.activeMaster=true;assert(!release.isUseful());
 bot.hardcore=false;bot.bg=true;assert(release.isUseful());bot.bg=false;
 // Both autonomous followers and bot leaders protect a surviving party member.
 for(bool humanMaster:{false,true})for(bool leader:{false,true})for(bool active:{false,true}){
  master.aiControlled=!humanMaster;ai.master=leader?&bot:&master;ai.activeMaster=active;
  master.alive=false;healer.alive=true;assert(!release.isUseful());
  healer.alive=false;assert(release.isUseful());corpseRun=true;healer.alive=true;assert(release.isUseful());corpseRun=false;
 }
 ai.master=nullptr;healer.alive=true;assert(!release.isUseful());healer.alive=false;assert(release.isUseful());
 // Autonomous partial wipes need a usable resurrector, not merely a survivor.
 // Includes bot leaders, missing masters, and inactive real-player masters.
 for(int role:{0,1,2}){
  ai.activeMaster=false;ai.master=role==0?nullptr:role==1?&bot:&master;
  master.alive=false;healer.alive=true;healer.items.clear();release.ResetResurrectionWait();fakeNow=100;
  healer.spells.clear();assert(release.isUseful());healer.spells[1]=1;assert(!release.isUseful());
  for(int tick=1;tick<120;++tick){fakeNow=100+tick;assert(!release.isUseful());}
  fakeNow=220;assert(release.isUseful()); // repeated polls never restart the deadline
  fakeNow=221;assert(release.isUseful());
  // Master/healer changes and explicit commands cannot renew the same wait.
  ai.activeMaster=true;assert(!release.isUseful());ai.activeMaster=false;assert(release.isUseful());
  corpseRun=true;assert(release.isUseful());corpseRun=false;assert(release.isUseful());
  // A successful external resurrection rearms the next death's wait.
  bot.alive=true;ai.current=BotState::BOT_STATE_DEAD;ai.OnResurrected();bot.alive=false;
  assert(!release.isUseful());fakeNow+=119;assert(!release.isUseful());++fakeNow;assert(release.isUseful());
  release.ResetResurrectionWait();assert(!release.isUseful());
  healer.alive=false;assert(release.isUseful());healer.alive=true;assert(!release.isUseful());
  healer.map=99;assert(release.isUseful());healer.map=36;
  healer.instance=8;assert(release.isUseful());healer.instance=7;
  healer.known=false;assert(release.isUseful());healer.known=true;
  healer.ready=false;assert(release.isUseful());healer.ready=true;
  healer.categoryReady=false;assert(release.isUseful());healer.categoryReady=true;
  healer.prohibited=true;assert(release.isUseful());healer.prohibited=false;
  healer.controlled=true;assert(release.isUseful());healer.controlled=false;
  healer.inWorld=false;assert(release.isUseful());healer.inWorld=true;
  healer.teleporting=true;assert(release.isUseful());healer.teleporting=false;
  healer.combat=true;assert(release.isUseful());spellRows[1].nonCombat=false;assert(!release.isUseful());
  spellRows[1].nonCombat=true;healer.combat=false;
  healer.power=0;assert(release.isUseful());healer.power=100;
  spellRows[1].PreventionType=SPELL_PREVENTION_TYPE_SILENCE;healer.silenced=true;assert(release.isUseful());
  healer.silenced=false;spellRows[1].PreventionType=0;
  spellRows[1].Reagent[0]=10;spellRows[1].ReagentCount[0]=1;assert(release.isUseful());
  healer.items[10]=1;assert(!release.isUseful());spellRows[1].Reagent[0]=0;
  spellRows[1].Totem[0]=11;assert(release.isUseful());healer.items[11]=1;assert(!release.isUseful());spellRows[1].Totem[0]=0;
  spellRows[1].effect=SPELL_EFFECT_SELF_RESURRECT;assert(release.isUseful());spellRows[1].effect=SPELL_EFFECT_RESURRECT;
  Spell casting{&spellRows[1],{bot.guid}};healer.cast=&casting;healer.ready=false;healer.power=0;
  assert(!release.isUseful());casting.m_targets.target=99;assert(release.isUseful());
  healer.cast=nullptr;healer.ready=true;healer.power=100;
  // Player-led waiting retains its existing unlimited window and survivor rule.
  ai.activeMaster=true;healer.spells.clear();fakeNow+=121;assert(!release.isUseful());
  ai.activeMaster=false;assert(release.isUseful());
  ai.realPlayer=true;assert(!release.isUseful());ai.realPlayer=false;healer.spells[1]=1;
 }
 ai.activeMaster=false;release.ResetResurrectionWait();fakeNow=4294967;
 assert(!release.isUseful());fakeNow+=119;assert(!release.isUseful());++fakeNow;assert(release.isUseful()); // native millisecond-clock wrap
 fakeNow=100;release.ResetResurrectionWait();ai.current=BotState::BOT_STATE_DEAD;
 ai.master=&master;ai.activeMaster=true;master.aiControlled=false;
 // Full wipe repop uses the native graveyard, not the previous bot exemption.
 bot.body=&body;bot.ghost=true;bot.Repop();assert(!bot.alive&&bot.map==0&&bot.graveyards==1&&bot.resurrections==0);
 // Cross-map corpse selection approaches its entrance on the current map.
 assert(find.Execute(event));assert(find.moves==1&&find.sameMap==0&&ai.healerCalls==0);
 bot.x=25;bot.moving=false;assert(find.Execute(event));assert(ai.requests==1);
 assert(find.Execute(event));assert(ai.requests==1); // never reset pending deadline
 assert(ai.ProcessPendingTransition());assert(bot.x==0&&!bot.alive); // native path service
 ++fakeNow;assert(ai.ProcessPendingTransition());assert(bot.alive&&bot.map==36&&bot.bones==1);
 corpseRun=true;ai.OnResurrected();assert(!corpseRun&&ai.current==BotState::BOT_STATE_NON_COMBAT);
 // Dead master next to our corpse cannot block reclaim; unreleased waiting remains.
 bot.alive=false;bot.body=&body;master.body=&body;master.alive=false;bot.ghost=true;assert(find.ReclaimWait());
 bot.ghost=false;assert(!find.ReclaimWait());bot.ghost=true;
 // Nested instance: approach the outer portal; native handler chooses the inner landing.
 body.map=37;bot.map=0;bot.x=0;find.ResetCorpseRecovery();ai.ClearPendingTransition();
 body.x=10;
 assert(find.Execute(event));assert(ai.ProcessPendingTransition());assert(bot.alive&&bot.map==37);
 body.x=0;
 // Same instance map, disconnected wings: ignore the nearer exterior door.
 body.map=36;body.x=100;bot.map=0;bot.x=0;bot.body=&body;bot.alive=false;bot.ghost=true;
 sObjectMgr.triggers[13]={13,0,40,0,0};sObjectMgr.teleports[13]={{36,100,0,0,0}};
 disconnected.insert({0,100});find.ResetCorpseRecovery();ai.ClearPendingTransition();
 assert(find.Execute(event));assert(ai.pendingTransition.triggerId==13);
 disconnected.clear();find.ResetCorpseRecovery();ai.ClearPendingTransition();assert(find.Execute(event));
 assert(ai.pendingTransition.triggerId==13); // connected alternatives still rank by landing-to-corpse path
 // Complete routes outrank a closer destination with incomplete geometry.
 disconnected.insert({100,100});find.ResetCorpseRecovery();ai.ClearPendingTransition();assert(find.Execute(event));
 assert(ai.pendingTransition.triggerId==10);
 // Missing mmaps/off-mesh corpse: neither route complete, still enter the
 // corpse's wing using destination proximity, even near the other exterior door.
 disconnected.insert({0,100});find.ResetCorpseRecovery();ai.ClearPendingTransition();assert(find.Execute(event));
 assert(ai.pendingTransition.triggerId==13);
 // Rank fallback with all world coordinates (also used by transport corpses).
 sObjectMgr.teleports[13].destination.y=1000;
 find.ResetCorpseRecovery();ai.ClearPendingTransition();assert(find.Execute(event));assert(ai.pendingTransition.triggerId==10);
 sObjectMgr.teleports[13].destination.y=0;disconnected.clear();
 body.x=0;ai.ClearPendingTransition();assert(find.Execute(event));assert(ai.pendingTransition.triggerId==10); // relocation invalidates cached wing
 sObjectMgr.triggers.erase(13);sObjectMgr.teleports.erase(13);body.x=0;
 // Claude's Molten Core lava sample must not require a complete walk path.
 sMapStorage.rows[409]={409,0,true,true};sObjectMgr.triggers[3528]={3528,0,0,0,0};
 sObjectMgr.teleports[3528]={{409,1091.89f,-466.985f,-105.084f,0}};
 body.map=409;body.x=533.2f;body.y=-810.0f;body.z=-216.3f;disconnected.insert({1091.89f,533.2f});
 find.ResetCorpseRecovery();ai.ClearPendingTransition();assert(find.Execute(event));assert(ai.pendingTransition.triggerId==3528);
 assert(ai.ProcessPendingTransition());assert(bot.alive&&bot.map==409&&ai.healerCalls==0);
 body.map=36;body.x=body.y=body.z=0;bot.map=0;bot.x=0;bot.alive=false;bot.ghost=true;bot.body=&body;
 sObjectMgr.triggers.erase(3528);sObjectMgr.teleports.erase(3528);disconnected.clear();
 // Relay suppression is respected, without exhausting/reopening the controller.
 find.ResetCorpseRecovery();ai.ClearPendingTransition();transitionSuppressed=true;
 int beforeRequests=ai.requests;assert(!find.Execute(event));assert(ai.requests==beforeRequests);
 transitionSuppressed=false;assert(find.Execute(event));
 transitionSuppressed=true;assert(!ai.ProcessPendingTransition());assert(!ai.HasPendingTransition());
 assert(!find.Execute(event));transitionSuppressed=false;assert(find.Execute(event));
 // Even without a complete walk route, native portal phase/level/condition
 // checks remain authoritative; no premature healer or retry restart.
 disconnected.insert({0,0});
 for(int restriction=0;restriction<3;++restriction){
  bot.alive=false;bot.ghost=true;bot.map=0;bot.body=&body;body.map=36;bot.x=0;
  find.ResetCorpseRecovery();ai.ClearPendingTransition();fakeNow+=100;
  auto& portal=sObjectMgr.teleports[10];portal.requiredPhase=restriction==0?99:0;
  portal.requiredLevel=restriction==1?99:0;portal.requiredCondition=restriction==2?1:0;conditionAllowed=restriction!=2;
  assert(find.Execute(event));for(int i=0;i<7;++i){ai.ProcessPendingTransition();++fakeNow;}
  assert(!bot.alive&&bot.map==0);assert(!find.Execute(event));int requests=ai.requests;
  for(int i=0;i<20;++i)assert(!find.Execute(event));assert(ai.requests==requests&&ai.healerCalls==0);
  portal.requiredPhase=portal.requiredLevel=portal.requiredCondition=0;conditionAllowed=true;
 }
 disconnected.clear();
 // Explicit retry and corpse change rearm recovery; denial cannot silently restart.
 find.ResetCorpseRecovery();ai.ClearPendingTransition();assert(find.Execute(event));assert(ai.ProcessPendingTransition());assert(bot.alive);
 bot.alive=false;bot.ghost=true;bot.map=0;bot.body=&body;bot.x=0;find.ResetCorpseRecovery();ai.ClearPendingTransition();pathAllowed=false;
 bot.x=20;assert(find.Execute(event));for(int i=0;i<7;++i){ai.ProcessPendingTransition();++fakeNow;}
 assert(!find.Execute(event));pathAllowed=true;
 // Walking failures and lack of progress pause, rather than teleport or repeat forever.
 find.ResetCorpseRecovery();bot.x=1000;bot.moving=false;find.moveResult=false;
 assert(!find.Execute(event));assert(!find.Execute(event));int moves=find.moves;assert(!find.Execute(event)&&find.moves==moves);
 find.ResetCorpseRecovery();find.moveResult=true;assert(find.Execute(event));fakeNow+=31;assert(!find.Execute(event));
 // Missing entrance, mismatched corpse dungeon, Hardcore and BG never get an artificial entry.
 body.map=99;bot.map=36;find.ResetCorpseRecovery();assert(!find.Execute(event));
 bot.bg=true;assert(!find.Execute(event));bot.bg=false;bot.hardcore=true;assert(find.Execute(event));bot.hardcore=false;
 // Existing same-map autonomous healer fallback remains available, and player-led policy remains.
 ai.activeMaster=false;assert(Fallback(&ai,&bot,false));assert(ai.healerCalls==1);
 ai.activeMaster=true;assert(!Fallback(&ai,&bot,false));assert(ai.healerCalls==1);
}
'''
run("Instance/full-wipe/reclaim/native-entry/fallback", common + definitions + checks)

# Complete timeout and command eligibility bodies, with speaker lookup/movement
# services counted so dead bots cannot consume route failures or clear arrival.
come = read("modules/mod-playerbots/src/playerbot/strategy/actions/ComeToPlayerAction.cpp")
state = read("modules/mod-playerbots/src/playerbot/ComeToSpeakerState.cpp")
timeout = r'''
#include <cassert>
#include <ctime>
#include <string>
using uint64=unsigned long long;using uint32=unsigned;
time_t fakeNow=100;
#define time(...) fakeNow
enum class BotState{BOT_STATE_NON_COMBAT};
struct Player{};
struct PlayerbotAI{bool alive=false,movable=true,present=true,command=true;int clears=0,detaches=0,lookups=0,gets=0;
 bool HasStrategy(const char*,BotState){return command;}bool CanMove(){return movable;}
 void ChangeStrategy(const char*,BotState){command=false;++detaches;}void PollExpiry();};
namespace ComeToSpeakerState{struct Pending{uint64 speakerGuid=1;time_t expiresAt=150;uint32 failedAttempts=0;};Pending value;
 bool Get(PlayerbotAI* ai,Pending& out){++ai->gets;out=value;return ai->present;}void Clear(PlayerbotAI* ai){ai->present=false;++ai->clears;}bool Expire(PlayerbotAI*,time_t);}
namespace ComeToSpeakerChecks{enum class Verdict{Allowed};Player speaker;PlayerbotAI* current;
 Player* ResolveSpeaker(uint64){++current->lookups;return &speaker;}Verdict Evaluate(Player*,Player*){return Verdict::Allowed;}std::string ReasonText(Verdict){return {};}}
struct {float contactDistance=5;}sPlayerbotAIConfig;
struct {float GetDistance2d(Player*,Player*){return 100;}}sServerFacade;
constexpr uint32 MAX_FAILED_ATTEMPTS=5;
struct ComeToPlayerAction{Player* bot;PlayerbotAI* ai;bool isUseful();bool CanFollow(){return ai->alive;}void Stop(){ComeToSpeakerState::Clear(ai);}void Tell(Player*,std::string){}};
'''
timeout += method(state, "bool ComeToSpeakerState::Expire(") + method(come, "bool ComeToPlayerAction::isUseful()")
timeout += 'void PlayerbotAI::PollExpiry(){\n' + section(ai, '    if (HasStrategy("come to once", BotState::BOT_STATE_NON_COMBAT))', '\n\n    // Existing opt-in, bounded trace:') + '\n}\n'
timeout += r'''
int main(){Player bot;PlayerbotAI ai;ComeToSpeakerChecks::current=&ai;ComeToPlayerAction action{&bot,&ai};
 assert(!action.isUseful());assert(ai.present&&ai.lookups==0&&ComeToSpeakerState::value.failedAttempts==0);
 fakeNow=151;assert(ComeToSpeakerState::Expire(&ai,fakeNow));assert(ai.clears==1&&ai.detaches==1);
 assert(!ComeToSpeakerState::Expire(&ai,fakeNow));assert(ai.clears==1);
 ai.present=true;assert(!action.isUseful());assert(!ai.present&&ai.lookups==0);
 ai.present=true;ComeToSpeakerState::value.expiresAt=200;ai.alive=true;assert(action.isUseful());assert(ai.lookups==1);
 ai.movable=false;fakeNow=201;assert(!action.isUseful());assert(!ai.present);}
'''
timeout = timeout.replace('assert(!ai.present);}', '''assert(!ai.present);
 ai.command=false;int gets=ai.gets;for(int i=0;i<1000;++i)ai.PollExpiry();assert(ai.gets==gets);
 ai.alive=false;ai.command=true;ai.present=true;fakeNow=300;ai.PollExpiry();assert(!ai.present&&!ai.command&&ai.gets==gets+1);
 gets=ai.gets;ai.PollExpiry();assert(ai.gets==gets);}
''')
run("ComeToPlayer expiry during death and living eligibility", timeout)

# Check owner-loop wiring: expiry is serviced before transition/engine returns;
# dead master packets cannot request a follow transition; corpse run rearms the
# actual recovery action and accepts an unreleased body.
assert ai.index("ComeToSpeakerState::Expire(this, time(nullptr))") < ai.index("if (ProcessPendingTransition())")
relay = section(ai, "if (uint32 const trigger = requestedTransition.exchange", "    if (urgentTransitionPending.exchange")
assert relay.count("bot->IsAlive() && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST)") == 2
command = method(release[release.index("class CorpseRunAction"):], "virtual bool Execute(Event& event) override")
assert "(bot->IsHardcore() && !bot->GetCorpse())" in command and "ResetCorpseRecovery()" in command
assert 'SET_AI_VALUE(bool, "corpse run", true)' in command
assert "Script_IsAIControlled(this);" not in native_repop
print("Recovery command/owner-loop wiring passed")

# Production strategy registration and native Queue ordering, coupled to the
# real follow/corpse eligibility boundaries. Trigger services are deterministic;
# the full engine's prerequisites/multipliers and packet pump are not simulated.
queue = read("modules/mod-playerbots/src/playerbot/strategy/Queue.cpp")
dead_strategy = read("modules/mod-playerbots/src/playerbot/strategy/generic/DeadStrategy.cpp")
follow_strategy = read("modules/mod-playerbots/src/playerbot/strategy/generic/FollowMasterStrategy.cpp")
follow_action = read("modules/mod-playerbots/src/playerbot/strategy/actions/FollowActions.cpp")
movement = read("modules/mod-playerbots/src/playerbot/strategy/actions/MovementActions.cpp")
priorities = section(read("modules/mod-playerbots/src/playerbot/strategy/Strategy.h"), "\tenum ActionPriority", "    class Strategy")
selection = r'''
#include <cstdarg>
namespace ai { namespace engine_cost_diag {void OnQueueMerged(){}} }
struct NextAction {std::string name;float relevance;NextAction(const char* n,float r):name(n),relevance(r){}
 static NextAction** array(int,NextAction* first,...){std::vector<NextAction*> values;va_list ap;va_start(ap,first);for(auto* p=first;p;p=va_arg(ap,NextAction*))values.push_back(p);va_end(ap);auto** out=new NextAction*[values.size()+1];size_t i=0;for(auto* p:values)out[i++]=p;out[i]=nullptr;return out;}};
struct TriggerNode {std::string name;NextAction** handlers;TriggerNode(std::string n,NextAction** h):name(n),handlers(h){}};
namespace DeadValueConstants {constexpr int DEATH_COUNT_BEFORE_EVAC=15;}
struct PassTroughStrategy{void InitDeadTriggers(std::list<TriggerNode*>&){}};
struct DeadStrategy:PassTroughStrategy{float relevance=100;void InitDeadTriggers(std::list<TriggerNode*>&);};
struct FollowMasterStrategy{void InitDeadTriggers(std::list<TriggerNode*>&);void InitNonCombatTriggers(std::list<TriggerNode*>&);};
struct ActionNode{std::string name;std::string getName(){return name;}};
struct ActionBasket{ActionNode* action;float relevance;Event event;ActionNode* getAction(){return action;}float getRelevance(){return relevance;}Event getEvent(){return event;}void setRelevance(float r){relevance=r;}void setEvent(Event e){event=e;}};
struct Queue{std::list<ActionBasket*> actions;bool Merge(const std::string&,float,const Event&);void Push(ActionBasket*);ActionNode* Pop(ActionBasket* action=nullptr);};
struct MovementAction{Player* bot;PlayerbotAI* ai;bool CanFollow();};
struct FollowAction:MovementAction{bool isUseful();};
'''
selection += priorities
for source, signature in [(queue, "bool Queue::Merge("), (queue, "void Queue::Push("), (queue, "ActionNode* Queue::Pop("),
                           (dead_strategy, "void DeadStrategy::InitDeadTriggers("),
                           (follow_strategy, "void FollowMasterStrategy::InitDeadTriggers("),
                           (follow_strategy, "void FollowMasterStrategy::InitNonCombatTriggers("),
                           (movement, "bool MovementAction::CanFollow()")]:
    selection += method(source, signature) + "\n"
selection += section(follow_action, "bool FollowAction::isUseful()", "    float distance =") + "return true;}\n"
selection += method(corpse, "bool FindCorpseAction::isUseful()")
selection += r'''
std::string choose(FindCorpseAction& find,FollowAction& follow,bool corpseSucceeds){
 std::list<TriggerNode*> triggers;DeadStrategy dead;FollowMasterStrategy party;dead.InitDeadTriggers(triggers);party.InitDeadTriggers(triggers);
 Queue queue;
 for(auto* trigger:triggers){
  if(trigger->name!="dead"&&trigger->name!="update follow"&&trigger->name!="out of free move range")continue;
  for(auto** a=trigger->handlers;*a;++a)queue.Push(new ActionBasket{new ActionNode{(*a)->name},(*a)->relevance,{}});
 }
 std::string winner;
 while(auto* node=queue.Pop()){
  auto name=node->name;delete node;
  bool useful=name=="find corpse"?(find.isUseful()&&corpseSucceeds):name=="follow"&&follow.isUseful();
  if(winner.empty()&&useful)winner=name;
 }
 return winner;
}
int main(){Corpse body;Player bot;bot.body=&body;PlayerbotAI ai{&bot};FindCorpseAction find{&bot,&ai};FollowAction follow{{&bot,&ai}};
 assert(choose(find,follow,true)=="find corpse");
 assert(choose(find,follow,false).empty()); // no fallback to party follow when corpse action declines
 bot.alive=true;bot.ghost=false;bot.body=nullptr;assert(choose(find,follow,false)=="follow");
 bot.alive=false;bot.ghost=true;bot.body=&body;bot.bg=true;assert(choose(find,follow,true).empty());
 bot.bg=false;bot.hardcore=true;assert(choose(find,follow,true)=="find corpse");}
'''
selection_common = common.replace("bool Execute(Event&);", "bool Execute(Event&);bool isUseful();")
selection_common = selection_common.replace("bool IsRealPlayer(){return realPlayer;}", "bool CanMove(){return bot->alive||bot->ghost;}bool IsRealPlayer(){return realPlayer;}")
run("Dead engine strategy/queue selection and living follow", selection_common + definitions + selection)

# Native healer eligibility retains the existing autonomous fallback/retry
# policy; native Hardcore resurrection refusal is independent of bot type.
healer = r'''
struct DeathLoopState{bool matching=true,active=false,retry=true;
 bool MatchesRecovery(uint32,time_t){return matching;}bool IsCorpseFallbackActive(){return active;}bool CanRetryHealer(time_t){return retry;}} deathLoop;
bool consistent=false;
bool UsesConsistentDeathRecovery(PlayerbotAI*){return consistent;}
#undef AI_VALUE
#define AI_VALUE(type,name) (&deathLoop)
struct SpiritHealerAction{Player* bot;PlayerbotAI* ai;bool isUseful();};
'''
healer += method(corpse, "bool SpiritHealerAction::isUseful()")
healer += r'''
int main(){Player bot;PlayerbotAI ai{&bot};Corpse body;bot.body=&body;SpiritHealerAction healer{&bot,&ai};
 assert(healer.isUseful());consistent=true;deathLoop.active=true;assert(!healer.isUseful());
 deathLoop.active=false;deathLoop.retry=false;assert(!healer.isUseful());deathLoop.retry=true;assert(healer.isUseful());
 bot.bg=true;assert(!healer.isUseful());bot.bg=false;bot.ghost=false;assert(!healer.isUseful());
 bot.hardcore=true;bot.ResurrectPlayer(0.5f);assert(!bot.alive);}
'''
run("Spirit-healer fallback eligibility and retry/BG boundaries", common + definitions + healer)

external = r'''
#include <cassert>
#include <cstdint>
#include <ctime>
using ObjectGuid=uint64_t;using uint8=uint8_t;
constexpr int CMSG_RESURRECT_RESPONSE=0,PLAYER_FLAGS=0,PLAYER_FLAGS_GHOST=0,CHEAT_ACTION_PROMPT_LOG=0;
#define DETAIL_LOG(...) ((void)0)
struct WorldPacket{ObjectGuid guid=0;uint8 status=1;WorldPacket(int=0,int=0){}void rpos(int){}
 WorldPacket& operator>>(ObjectGuid& g){g=guid;return *this;}WorldPacket& operator>>(uint8& s){s=status;return *this;}
 WorldPacket& operator<<(ObjectGuid g){guid=g;return *this;}WorldPacket& operator<<(uint8 s){status=s;return *this;}};
struct Event{WorldPacket packet;WorldPacket& getPacket(){return packet;}};
struct WorldSession;
struct Player{bool alive=false,ghost=true,hardcore=false;ObjectGuid request=42;WorldSession* session;int revives=0;
 bool IsAlive(){return alive;}bool IsHardcore(){return hardcore;}bool HasFlag(int,int){return ghost;}
 bool IsRessurectRequestedBy(ObjectGuid guid){return guid==request;}void ClearResurrectRequestData(){request=0;}
 void ResurrectPlayer(float restore_percent,bool applySickness=false,bool forceHc=false);
 void ResurectUsingRequestData(){ResurrectPlayer(0.5f);if(alive)request=0;}WorldSession* GetSession(){return session;}};
struct WorldSession{Player* player;Player* GetPlayer(){return player;}void HandleResurrectResponseOpcode(WorldPacket&);void ProcessAnticheatAction(const char*,const char*,int){}};
struct {bool IsAlive(Player* p){return p->alive;}}sServerFacade;
struct AcceptResurrectAction{Player* bot;bool Execute(Event&);};
enum class BotState{BOT_STATE_DEAD,BOT_STATE_NON_COMBAT,BOT_STATE_COMBAT};
struct AutoReleaseSpiritAction {int resets=0;void ResetResurrectionWait(){++resets;}};
struct AiObjectContext{AutoReleaseSpiritAction release;AutoReleaseSpiritAction* GetAction(const char*){return &release;}};bool corpseRun=true;
#define SET_AI_VALUE(type,name,value) (corpseRun=value)
struct PlayerbotAI{Player* bot;AiObjectContext context;AiObjectContext* aiObjectContext=&context;BotState state=BotState::BOT_STATE_DEAD;
 bool IsStateActive(BotState s){return state==s;}bool HasStrategy(const char*,BotState){return false;}void StopMoving(){}void ChangeEngine(BotState s){state=s;}void OnResurrected();};
struct MovementAction{Player* bot;bool CanFollow();};
'''
external += 'void Player::ResurrectPlayer(float restore_percent,bool applySickness,bool forceHc)\n{\n'
external += section(player, "    // Don't ressurent permamently dead chracters.", "    // Interrupt resurrect spells\n")
external += 'alive=true;ghost=false;++revives;}\n'
accept = read("modules/mod-playerbots/src/playerbot/strategy/actions/AcceptResurrectAction.h")
external += method(accept, "virtual bool Execute(Event& event) override").replace("virtual bool Execute(Event& event) override", "bool AcceptResurrectAction::Execute(Event& event)", 1)
external += method(misc, "void WorldSession::HandleResurrectResponseOpcode(")
external += method(ai, "void PlayerbotAI::OnResurrected()")
external += method(movement, "bool MovementAction::CanFollow()")
external += r'''
int main(){Player bot;WorldSession session{&bot};bot.session=&session;PlayerbotAI ai{&bot};MovementAction move{&bot};AcceptResurrectAction accept{&bot};Event event;
 assert(!move.CanFollow());event.packet.guid=41;assert(accept.Execute(event));assert(!bot.alive);
 event.packet.guid=42;assert(accept.Execute(event));assert(bot.alive&&bot.revives==1&&move.CanFollow());
 ai.OnResurrected();assert(!corpseRun&&ai.state==BotState::BOT_STATE_NON_COMBAT&&ai.context.release.resets==1);assert(!accept.Execute(event));
 bot.alive=false;bot.ghost=true;bot.hardcore=true;bot.request=42;corpseRun=true;ai.state=BotState::BOT_STATE_DEAD;
 assert(accept.Execute(event));ai.OnResurrected();assert(!bot.alive&&!move.CanFollow()&&corpseRun);}
'''
run("External resurrection authorization, follow resume and native Hardcore refusal", external)

# Saved pre-task native equivalence; no dependency on task snapshots at test time.
legacy_release = 'bool LegacyAutoReleaseSpiritAction::isUseful()\n        {\n            if (!sServerFacade.UnitIsDead(bot))\n                return false;\n\n            if (bot->GetCorpse())\n                return false;\n\n#ifndef MANGOSBOT_ZERO\n            if (bot->InArena())\n                return false;\n#endif\n\n            if (bot->InBattleGround())\n                return !bot->GetCorpse() || !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST);\n\n            if (bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))\n                return false;\n\n            if (!bot->GetGroup())\n                return true;\n\n            if (!ai->GetGroupMaster())\n                return true;\n\n            if (ai->GetGroupMaster() == bot)\n                return true;\n\n            if (!ai->HasActivePlayerMaster())\n                return true;\n\n            if (ai->HasActivePlayerMaster() && ai->GetGroupMaster()->GetMapId() == bot->GetMapId() && (bot->GetMap()->IsRaid() || bot->GetMap()->IsDungeon()))\n                return false;\n\n            if(sServerFacade.UnitIsDead(ai->GetGroupMaster()))\n                return true;\n\n            if (sServerFacade.IsDistanceGreaterThan(AI_VALUE2(float, "distance", "master target"), sPlayerbotAIConfig.sightDistance))\n                return true;\n\n            return false;\n        }'
legacy_repop = '    bool noHumanHelp = !GetGroup();\n    if (!noHumanHelp)\n    {\n        noHumanHelp = true;\n        for (GroupReference* itr = GetGroup()->GetFirstMember(); itr; itr = itr->next())\n        {\n            Player* member = itr->getSource();\n            if (member && member != this && !Script_IsAIControlled(member))\n            {\n                noHumanHelp = false;\n                break;\n            }\n        }\n    }\n\n    bool const repopAtEntrance =\n        (sWorld.getConfig(CONFIG_BOOL_SOLO_DUNGEON_REPOP_ALIVE) && noHumanHelp) ||\n        Script_IsAIControlled(this);\n\n    if (!IsAlive() && repopAtEntrance && GetMap() && GetMap()->IsDungeon())\n    {\n        if (AreaTriggerTeleport const* entrance = sObjectMgr.GetMapEntranceTrigger(GetMapId()))\n        {\n            ResurrectPlayer(1.0f);\n            SpawnCorpseBones();\n            TeleportTo(entrance->destination, TeleOptions);\n            return;\n        }\n    }\n'
equivalence = 'struct LegacyAutoReleaseSpiritAction {Player* bot;PlayerbotAI* ai;bool isUseful();};\n' + legacy_release
equivalence += 'void Player::LegacyRepop(){uint32 TeleOptions=0;\n' + legacy_repop + 'ghost=true;map=0;instance=0;x=1000;++graveyards;}\n'
equivalence += r"""
int main(){
 sMapStorage.rows={{0,{0,0,false,false}},{36,{36,0,true,false}}};
 sObjectMgr.triggers={{10,{10,0,0,0,0}}};sObjectMgr.teleports={{10,{{36,0,0,0,0}}}};
 Player bot,master;Corpse body;GroupReference first{&bot},second{&master};first.following=&second;Group group{&first};
 PlayerbotAI ai{&bot};AutoReleaseSpiritAction actual{&bot,&ai};LegacyAutoReleaseSpiritAction legacy{&bot,&ai};bot.hardcore=true;
 for(bool alive:{false,true})for(bool ghost:{false,true})for(bool hasBody:{false,true})for(bool bg:{false,true})
 for(bool grouped:{false,true})for(bool active:{false,true})for(bool dungeon:{false,true})for(bool local:{false,true})
 for(bool masterAlive:{false,true})for(bool manual:{false,true})for(int role:{0,1,2}){
  bot.alive=alive;bot.ghost=ghost;bot.body=hasBody?&body:nullptr;bot.bg=bg;bot.group=grouped?&group:nullptr;bot.map=dungeon?36:0;
  ai.activeMaster=active;ai.master=role==0?nullptr:role==1?&bot:&master;master.map=local?bot.map:99;master.alive=masterAlive;corpseRun=manual;
  assert(actual.isUseful()==legacy.isUseful());
 }
 // Native repop effects must be identical for every Hardcore case and every
 // human case, including opt-in human AI and the configured solo option.
 for(bool hc:{false,true})for(bool machine:{false,true})for(bool controlled:{false,true})for(bool solo:{false,true})
 for(bool grouped:{false,true})for(bool otherAI:{false,true})for(bool dungeon:{false,true})for(bool alive:{false,true}){
  if(machine&&!hc)continue;
  Player seed;seed.hardcore=hc;seed.machineDriven=machine;seed.aiControlled=controlled;seed.alive=alive;seed.map=dungeon?36:0;seed.body=&body;
  Player before=seed,after=seed,other;other.aiControlled=otherAI;
  GroupReference ba{&before},bb{&other},aa{&after},ab{&other};ba.following=&bb;aa.following=&ab;Group bg{&ba},ag{&aa};
  before.group=grouped?&bg:nullptr;after.group=grouped?&ag:nullptr;sWorld.solo=solo;
  before.LegacyRepop();after.Repop();
  assert(before.alive==after.alive&&before.ghost==after.ghost&&before.map==after.map&&before.x==after.x);
  assert(before.bones==after.bones&&before.resurrections==after.resurrections&&before.graveyards==after.graveyards);
 }
}
"""
run("Pre-task native Hardcore release and human/Hardcore repop equivalence", common + definitions + equivalence)
