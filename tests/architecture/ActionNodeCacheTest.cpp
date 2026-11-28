// AI_ACTIONNODE_CACHE_20261108: native Engine/Queue bodies, deterministic services.
// No world/session, live multipliers or gameplay simulation is supplied here.
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
using uint64 = uint64_t;
using uint32 = uint32_t;
namespace ai {
namespace engine_cost_diag {
struct SampleTimer { bool on=false; uint64 Ns() const { return 0; } };
void OnNodeCreate(uint32, bool, uint64, bool) {}
void OnPush() {}
void OnQueueMerged() {}
}
struct Event { int id=0; };
struct Action { bool reaction=true; };
struct ActionNode {
    static int allocations;
    std::string name;
    Action* action=nullptr;
    explicit ActionNode(std::string name):name(std::move(name)) {}
    static void* operator new(size_t size) { ++allocations; return ::operator new(size); }
    static void operator delete(void* ptr) { ::operator delete(ptr); }
    std::string getName() { return name; }
};
int ActionNode::allocations=0;
struct ActionBasket {
    ActionNode* node;
    float relevance;
    bool skip;
    Event event;
    bool expired = false;
    ActionBasket(ActionNode* n,float r,bool s,Event e):node(n),relevance(r),skip(s),event(e) {}
    ActionNode* getAction() { return node; }
    float getRelevance() { return relevance; }
    Event getEvent() { return event; }
    bool isSkipPrerequisites() { return skip; }
    bool isExpired(uint32) { return expired; }
    void setRelevance(float r) { relevance=r; }
    void setEvent(Event e) { event=e; }
};
}
#include "Queue.h"
using namespace ai;
static struct { uint32 expireActionTime = 1000; } sPlayerbotAIConfig;
static struct { void outDebug(const char*, ...) {} } sLog;
#include "ActionNodeCacheQueue.inc"
#include "ActionNodeCacheFind.inc"
#include "ActionNodeCacheQueueTail.inc"
namespace ai {
#include "StrategyTypeEnum.inc"
namespace party_search_diag {
enum Phase { EngineContains };
struct Timer { explicit Timer(Phase) {} };
}
struct NextAction {
    std::string name; float relevance;
    const std::string& getName() { return name; }
    float getRelevance() { return relevance; }
};
struct Strategy {
    std::string name, result;
    int scans=0;
    std::function<void()> added, removed;
    int type = STRATEGY_TYPE_GENERIC;
    int GetType() const { return type; }
    std::string getName() { return name; }
    ActionNode* GetAction(const std::string& key) {
        ++scans;
        return key == "request" && !result.empty() ? new ActionNode(result) : nullptr;
    }
    void OnStrategyAdded(int) { if(added) added(); }
    void OnStrategyRemoved(int) { if(removed) removed(); }
};
struct Context {
    std::map<std::string,Strategy*> all;
    std::set<std::string> siblings;
    Strategy* GetStrategy(const std::string& n) { return all.count(n) ? all.at(n) : nullptr; }
    std::set<std::string> GetSiblingStrategy(const std::string&) { return siblings; }
};
struct Bot { uint32 GetGUIDLow() { return 1; } };
struct AI { Bot* GetBot() { return nullptr; } };
struct QuestLevelingDiag { static bool IsFocusBot(uint32) { return false; } };
struct Engine {
    #include "ActionNodeCacheMembers.inc"
    Queue queue;
    std::map<std::string,Strategy*> strategies;
    uint64 strategiesHash=0;
    Context* aiObjectContext;
    AI aiStorage;
    AI* ai=&aiStorage;
    bool initMode=true;
    int state=0, initializations=0;
    bool reaction=false;
    std::vector<std::pair<std::string,float>> travelPickCandidates;
    std::map<std::string,Action> actions;
    explicit Engine(Context* c):aiObjectContext(c) {}
    ~Engine() { while (auto* n=queue.Pop()) delete n; }
    static uint64 StrategyNameHash(const std::string& n) { return std::hash<std::string>{}(n); }
    uint64 StrategySetToken() const { return strategiesHash ^ (uint64(strategies.size())*0x9E3779B97F4A7C15ULL); }
    void Init() { ++initializations; }
    void LogAction(const char*,...) {}
    bool LogLineWanted(const char*) { return false; }
    Action* InitializeAction(ActionNode* n) {
        auto& a=actions[n->name]; a.reaction=reaction; n->action=&a; return &a;
    }
    ActionNode* CreateActionNode(const std::string&);
    bool MultiplyAndPush(NextAction**,float,bool,const Event&,const char*);
    void addStrategy(const std::string&);
    bool removeStrategy(const std::string&,bool=true);
    void removeAllStrategies();
    StrategyType FindPreferredStrategyType(StrategyType preferred, StrategyType fallback);
    bool Push(std::string n,float r,Event e={},const char* type="trigger",float force=0,bool skip=false) {
        return MultiplyAndPush(new NextAction*[2]{new NextAction{n,r},nullptr},force,skip,e,type);
    }
};
}
#include "ActionNodeCachePush.inc"
#include "ActionNodeCacheAdd.inc"
#include "ActionNodeCacheRemove.inc"
#include "StrategyTypeLookup.inc"
static void Check(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }

using Candidate = std::tuple<std::string, float, int, bool>;
struct CandidateRun
{
    std::vector<Candidate> attempted, remaining;
    int lowBasketVisits = 0, reinitializations = 0;
    uint64 spinIters = 0;
    bool actionExecuted = false;
};

template<bool Legacy>
static CandidateRun RunCandidates(bool minimal, std::vector<Candidate> const& candidates, bool pendingAtEntry)
{
    CandidateRun result;
    Queue queue;
    for (auto const& [name, relevance, event, skip] : candidates)
    {
        auto* basket = new ActionBasket(new ActionNode(name), relevance, skip, {event});
        basket->expired = name == "expired";
        queue.Push(basket);
    }

    struct TestBot
    {
        bool IsInWorld() const { return true; }
        bool IsBeingTeleported() const { return false; }
        int GetMapWorkGeneration() const { return 0; }
    } testBot, *bot = &testBot;
    struct TestAI
    {
        bool pending;
        int GetTransitionGeneration() const { return 0; }
        bool HasPendingTransition() const { return pending; }
    } testAI{pendingAtEntry}, *ai = &testAI;
    struct PlayerbotAI { static void RecordDiscardedTransitionWork() {} };
    struct TestCounters { uint64& minimalSpinIters; } counters{result.spinIters};
    struct EngineCost
    {
        struct Execution { TestCounters* c; } exec;
        bool active = true;
#include "MinimalSpinCounter.inc"
    } engineCostDiag{{&counters}};

    int const mapGeneration = 0, transitionGeneration = 0;
    bool reinitPending = false, inDoNextAction = true, wasInDoNextAction = false;
    auto Init = [&] {
        ++result.reinitializations;
        while (auto* node = queue.Pop())
            delete node;
    };
    bool actionExecuted = false;
    int iterations = 0;
    int const iterationsPerTick = queue.Size() * (minimal ? 2 : 4);
    bool hasBasket = false;
    [[maybe_unused]] int& lowBasketVisits = result.lowBasketVisits;
    do
    {
#include "MinimalTransitionGuard.inc"
        ActionBasket* basket = queue.Peek();
        hasBasket = basket != nullptr;
        if (basket)
        {
            float const relevance = basket->getRelevance();
            bool const skipPrerequisites = basket->isSkipPrerequisites();
            Event const event = basket->getEvent();
            if constexpr (Legacy)
            {
#include "LegacyMinimalBasketGate.inc"
            }
            else
            {
#include "MinimalBasketGate.inc"
            }
            std::unique_ptr<ActionNode> node(queue.Pop());
            std::string const name = node->getName();
            result.attempted.emplace_back(name, relevance, event.id, skipPrerequisites);
            // Model the action result. Selection and expiry use the native Queue.
            if (name == "fail-alt" || name == "fail-pending")
                queue.Push(new ActionBasket(new ActionNode("alternative"), relevance + 0.03f, false, event));
            if (name == "fail-pending")
                testAI.pending = true;
            if (name.find("fail-") != 0)
            {
                actionExecuted = true;
                break;
            }
        }
    }
    while (hasBasket && ++iterations <= iterationsPerTick);
#include "MinimalCandidateTail.inc"
    result.actionExecuted = actionExecuted;
    while (auto* basket = queue.Peek())
    {
        result.remaining.emplace_back(basket->getAction()->getName(), basket->getRelevance(),
                                      basket->getEvent().id, basket->isSkipPrerequisites());
        delete queue.Pop();
    }
    return result;
}

static void TestMinimalCandidateGate()
{
    auto check = [](bool minimal, std::vector<Candidate> candidates,
                    std::vector<Candidate> const& attempted, bool executed, bool spins,
                    bool pendingAtEntry = false, int reinitializations = 0) {
        std::vector<Candidate> const low = {{"low-a", 80, 2, false}, {"low-b", 80, 3, true}};
        candidates.insert(candidates.end(), low.begin(), low.end());
        candidates.emplace_back("expired", 70, 4, false);
        auto const old = RunCandidates<true>(minimal, candidates, pendingAtEntry);
        auto const now = RunCandidates<false>(minimal, candidates, pendingAtEntry);
        Check(now.attempted == old.attempted && now.attempted == attempted, "candidate selection");
        Check(now.actionExecuted == old.actionExecuted && now.actionExecuted == executed, "candidate result");
        Check(now.remaining == old.remaining, "queue order, relevance, events and expiry");
        if (!reinitializations)
            Check(now.remaining == low, "retained baskets and expired basket removal");
        Check(now.reinitializations == old.reinitializations &&
                  now.reinitializations == reinitializations, "pending transition reinitialization");
        Check(now.spinIters == uint64(old.lowBasketVisits ? old.lowBasketVisits - 1 : 0) &&
                  (now.spinIters > 0) == spins, "theoretical additional iterations");
    };

    check(true, {}, {}, false, true);
    check(true, {{"threshold", 100, 1, true}}, {{"threshold", 100, 1, true}}, true, false);
    check(true, {{"success", 120, 1, false}}, {{"success", 120, 1, false}}, true, false);
    check(true, {{"fail-alt", 110, 1, true}},
          {{"fail-alt", 110, 1, true}, {"alternative", 110.f + 0.03f, 1, false}}, true, false);
    check(true, {{"fail-low", 110, 1, true}}, {{"fail-low", 110, 1, true}}, false, true);
    check(false, {{"non-minimal", 90, 1, true}}, {{"non-minimal", 90, 1, true}}, true, false);
    check(true, {}, {}, false, false, true, 1);
    check(true, {{"fail-pending", 110, 1, false}}, {{"fail-pending", 110, 1, false}},
          false, false, false, 1);
}

static void CheckStrategyTypes(Engine& engine)
{
    constexpr int allTypes = STRATEGY_TYPE_COMBAT | STRATEGY_TYPE_NONCOMBAT |
        STRATEGY_TYPE_TANK | STRATEGY_TYPE_DPS | STRATEGY_TYPE_HEAL |
        STRATEGY_TYPE_RANGED | STRATEGY_TYPE_MELEE | STRATEGY_TYPE_REACTION;
    for (int preferred = 0; preferred <= allTypes; ++preferred)
    {
        for (int fallback = 0; fallback <= allTypes; ++fallback)
        {
            int expected = STRATEGY_TYPE_GENERIC;
            for (auto const& entry : engine.strategies)
            {
                int const type = entry.second->GetType();
                if (type & preferred)
                {
                    expected = preferred;
                    break;
                }
                if (type & fallback)
                    expected = fallback;
            }
            Check(engine.FindPreferredStrategyType(static_cast<StrategyType>(preferred),
                      static_cast<StrategyType>(fallback)) == expected, "strategy type differs from native walk");
        }
    }
}

static void TestStrategyTypeCallbacks()
{
    Strategy first{"first", ""}, second{"second", ""}, generic{"generic", ""};
    first.type = STRATEGY_TYPE_TANK | STRATEGY_TYPE_HEAL;
    second.type = STRATEGY_TYPE_TANK | STRATEGY_TYPE_REACTION;
    Context context;
    context.all = {{"first", &first}, {"second", &second}, {"generic", &generic}};
    Engine engine(&context);
    CheckStrategyTypes(engine);
    first.added = [&] {
        CheckStrategyTypes(engine);
        engine.addStrategy("second");
        CheckStrategyTypes(engine);
    };
    second.added = [&] { CheckStrategyTypes(engine); };
    first.removed = [&] {
        CheckStrategyTypes(engine);
        engine.removeStrategy("second", false);
        CheckStrategyTypes(engine);
    };
    second.removed = [&] { CheckStrategyTypes(engine); };
    engine.addStrategy("generic");
    engine.addStrategy("first");
    engine.removeStrategy("first", false);
    engine.addStrategy("second");
    engine.removeAllStrategies();
    CheckStrategyTypes(engine);

    first.removed = {};
    first.added = [&] {
        CheckStrategyTypes(engine);
        Check(engine.removeStrategy("first", false), "addition callback removes its own strategy");
        CheckStrategyTypes(engine);
    };
    engine.addStrategy("first");
    Check(engine.strategies.count("first") == 0, "strategy stays removed after addition callback");
    CheckStrategyTypes(engine);

    first.added = {};
    engine.addStrategy("first");
    first.removed = [&] {
        CheckStrategyTypes(engine);
        engine.addStrategy("first");
        CheckStrategyTypes(engine);
    };
    Check(engine.removeStrategy("first", false), "remove strategy with re-add callback");
    Check(engine.strategies.count("first") == 1, "strategy stays attached after removal callback");
    CheckStrategyTypes(engine);
    Check(!engine.removeStrategy("missing", false), "missing strategy removal returns false");
    CheckStrategyTypes(engine);
}
static std::string Resolve(Engine& e,const std::string& n) {
    std::unique_ptr<ActionNode> node(e.CreateActionNode(n)); return node->getName();
}
int main() {
    try {
        TestMinimalCandidateGate();
        TestStrategyTypeCallbacks();
        Strategy z{"z","z action"}, a{"a","a action"};
        z.type = STRATEGY_TYPE_TANK | STRATEGY_TYPE_REACTION;
        a.type = STRATEGY_TYPE_TANK | STRATEGY_TYPE_HEAL;
        Context c; c.all={{"z",&z},{"a",&a}};
        Engine e(&c);
        e.addStrategy("z");
        Check(Resolve(e,"request")=="z action","initial lookup");
        auto generation=e.strategyGeneration;
        a.added=[&] { Check(e.actionNodeLookups.empty(),"invalidate before addition callback"); };
        e.addStrategy("a");
        Check(e.strategyGeneration>generation && e.actionNodeLookups.empty(),"add invalidation");
        Check(Resolve(e,"request")=="a action","map order, not insertion order");
        int zScans=z.scans;
        Resolve(e,"request");
        Check(z.scans==zScans,"cached lookup must skip later strategies");
        a.result.clear(); e.addStrategy("a");
        Check(Resolve(e,"request")=="z action","skip nonmatching earlier strategy");
        int aScans=a.scans;
        Resolve(e,"request");
        Check(a.scans==aScans,"cache skips earlier nonmatching strategy");
        a.result="a action"; e.addStrategy("a");
        auto* first=e.CreateActionNode("request");
        auto* second=e.CreateActionNode("request");
        Check(first!=second,"nodes must never be shared"); delete first; delete second;
        Resolve(e,"missing"); int scans=a.scans+z.scans;
        Resolve(e,"missing");
        Check(scans==a.scans+z.scans,"fallback lookup cached");
        a.removed=[&] { Check(e.actionNodeLookups.empty(),"invalidate before removal callback"); };
        e.removeStrategy("a",false);
        Check(Resolve(e,"request")=="z action","removal changes winner");
        generation=e.strategyGeneration;
        e.addStrategy("z");
        Check(e.strategyGeneration>generation && e.actionNodeLookups.empty(),"same-token re-add invalidates");
        e.removeAllStrategies();
        Check(e.actionNodeLookups.empty() && Resolve(e,"request")=="request","clear invalidates");
        e.addStrategy("z"); c.siblings={"z"}; e.addStrategy("a"); c.siblings.clear();
        Check(!e.strategies.count("z") && Resolve(e,"request")=="a action","sibling removal");
        CheckStrategyTypes(e);
        Engine other(&c); other.addStrategy("z");
        Check(Resolve(other,"request")=="z action","cache is per-engine");

        Check(e.Push("request",10,{1}),"first push");
        auto* basket=e.queue.Peek(); auto* node=basket->getAction();
        int allocations=ActionNode::allocations;
        e.actions["a action"].reaction=true;
        Check(e.Push("request",10,{2},"trigger",0,true),"equal duplicate returns pushed");
        Check(ActionNode::allocations==allocations && e.queue.Peek()==basket,"duplicate allocates no node/basket");
        Check(basket->event.id==1 && !basket->skip,"equal relevance keeps event and prerequisites");
        Check(!e.actions["a action"].reaction,"duplicate still initializes action");
        e.Push("request",5,{3}); Check(basket->event.id==1,"lower relevance unchanged");
        e.Push("request",20,{4},"trigger",0,true);
        Check(basket->getAction()==node && basket->relevance==20 && basket->event.id==4 && !basket->skip,"higher duplicate only changes relevance/event");
        e.reaction=true; e.Push("request",21,{5});
        Check(e.actions["a action"].reaction,"reaction initialization preserved");
        // Relevance already modified by a multiplier must be compared as stored.
        basket->setRelevance(2); e.Push("request",3,{6});
        Check(basket->relevance==3 && basket->event.id==6,"merge uses current relevance");
        Check(!e.Push("request",0,{7}) && basket->event.id==6,"rejected relevance does not merge");
        Check(e.Push("request",50,{8},"default") && basket->relevance==3,"default negative offset");
        Check(e.Push("request",0,{9},"again",4) && basket->relevance==4,"forced relevance");
        Check(e.Push("request",0,{9},"alt",-1),"negative alternative remains admitted");
        Check(e.Push("request",0,{9},"prereq",0),"zero prerequisite remains admitted");
        e.Push("other",4,{10}); Check(e.queue.Peek()==basket,"equal priority retains insertion order");
        delete e.queue.Pop();
        auto* remaining=e.queue.Peek(); Check(remaining->event.id==10,"next queued action");
        e.Push("request",4,{11});
        Check(e.queue.Peek()==remaining,"new node follows equal priority existing action");
        Queue q; q.Push(new ActionBasket(new ActionNode("x"),1,false,{1}));
        auto* original=q.Peek(); q.Push(new ActionBasket(new ActionNode("x"),2,true,{2}));
        Check(q.Peek()==original && original->event.id==2 && !original->skip,"ordinary Push uses same merge policy");
        Check(!q.Merge("absent",3,{3}),"merge miss"); delete q.Pop();
        std::cout << "ActionNode cache and queue checks passed\n";
    } catch(const std::exception& ex) { std::cerr << ex.what() << '\n'; return 1; }
}
