#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <typeinfo>
#include <type_traits>
#include <utility>
#include <vector>

#include "FacilityVisit.h"

#define CHECK(condition) do { if (!(condition)) { std::cerr << __LINE__ << ": " #condition << '\n'; std::exit(1); } } while (0)

namespace
{
using GuidPosition = int;
using std::floor;
enum class BotState { BOT_STATE_NON_COMBAT };
using uint32 = std::uint32_t;
using int32 = std::int32_t;
using std::va_list;

#include "NativeNextAction.inc"
#include "NativeNextActionMethods.inc"
struct Fixture
{
    GuidPosition target = 99;
    bool craftEnabled = true;
    unsigned randomStep = 0;
    unsigned strategyEnumerations = 0;
    bool vendorEnabled = false;
    unsigned fixedBuilds = 0;
    unsigned vendorBuilds = 0;
    unsigned dynamicBuilds = 0;
    unsigned derivedBuilds = 0;
    std::vector<std::string> calls;
};

struct Trigger
{
    Fixture& fixture;
    std::string name;

    bool IsActive()
    {
        fixture.calls.push_back("check:" + name + ":" + std::to_string(fixture.target));
        if (name == "activate vendor" && fixture.target == 2)
            fixture.vendorEnabled = true;
        if (name == "duplicate")
            return ++fixture.randomStep % 3 != 0;
        return true;
    }
    NextAction** getHandlers()
    {
        fixture.calls.push_back("handlers:" + name);
        if (name == "empty own handlers")
            return new NextAction*[2]{new NextAction("train", 1.1f), nullptr};
        if (name != "duplicate")
            return nullptr;
        return new NextAction*[2]{new NextAction{"dynamic action", 1.1f}, nullptr};
    }
};

#include "NativeTriggerNode.inc"
#include "NativeTriggerNodeMethods.inc"
struct Strategy
{
    explicit Strategy(Fixture& fixture) : fixture(fixture) {}
    virtual ~Strategy() = default;
    virtual void InitTriggers(std::list<TriggerNode*>&, BotState) = 0;
    Fixture& fixture;
};

struct RpgStrategy : Strategy
{
    using Strategy::Strategy;
    void InitTriggers(std::list<TriggerNode*>& nodes, BotState) override
    {
        ++fixture.fixedBuilds;
        nodes.push_back(new TriggerNode("empty own handlers", std::initializer_list<NextAction>{}));
        nodes.push_back(new TriggerNode("activate vendor", {{"missing action", 1.0f}}));
        nodes.push_back(new TriggerNode("empty merged handlers", std::initializer_list<NextAction>{}));
        nodes.push_back(new TriggerNode("too relevant", {{"train", 5.0f}}));
        nodes.push_back(new TriggerNode("duplicate", {{"missing action", 1.05f}, {"quest", 1.05f}}));
        nodes.push_back(new TriggerNode("duplicate", {{"train", 1.05f}}));
        nodes.push_back(new TriggerNode("missing trigger", {{"train", 1.9f}}));
        nodes.push_back(new TriggerNode("low relevance", {{"train", 1.01f}}));
    }
};
struct RpgQuestStrategy : RpgStrategy { using RpgStrategy::RpgStrategy; };
struct RpgVendorStrategy : Strategy
{
    using Strategy::Strategy;
    void InitTriggers(std::list<TriggerNode*>& nodes, BotState) override
    {
        ++fixture.vendorBuilds;
        nodes.push_back(new TriggerNode("vendor", {{"train", 1.07f}}));
    }
};
struct RpgExploreStrategy : RpgStrategy { using RpgStrategy::RpgStrategy; };
struct RpgMaintenanceStrategy : RpgStrategy { using RpgStrategy::RpgStrategy; };
struct RpgGuildStrategy : RpgStrategy { using RpgStrategy::RpgStrategy; };
struct RpgBgStrategy : RpgStrategy { using RpgStrategy::RpgStrategy; };
struct RpgPlayerStrategy : RpgStrategy { using RpgStrategy::RpgStrategy; };

struct DynamicStrategy : Strategy
{
    using Strategy::Strategy;
    void InitTriggers(std::list<TriggerNode*>& nodes, BotState) override
    {
        ++fixture.dynamicBuilds;
        float relevance = fixture.target == 2 ? 1.08f : 1.03f;
        nodes.push_back(new TriggerNode("dynamic", {{"quest", relevance}}));
    }
};

struct ModuleOverride : RpgStrategy
{
    using RpgStrategy::RpgStrategy;
    void InitTriggers(std::list<TriggerNode*>& nodes, BotState) override
    {
        ++fixture.derivedBuilds;
        if (fixture.target == 3)
            nodes.push_back(new TriggerNode("module override", {{"train", 1.09f}}));
    }
};

struct Action { virtual ~Action() = default; };
struct RpgEnabled { virtual ~RpgEnabled() = default; };
struct RpgSubAction : Action, RpgEnabled
{
    explicit RpgSubAction(std::string reason) : reason(std::move(reason)) {}
    std::string GetRpgActionName() const { return reason; }
    std::string reason;
};

struct Context
{
    explicit Context(Fixture& fixture) : fixture(fixture), fixed(fixture), vendor(fixture), dynamic(fixture), overridden(fixture) {}
    Fixture& fixture;
    RpgStrategy fixed;
    RpgVendorStrategy vendor;
    DynamicStrategy dynamic;
    ModuleOverride overridden;
    std::map<std::string, Trigger> triggers;
    RpgSubAction quest{"handing in a quest at"};
    RpgSubAction train{"training at"};
    RpgSubAction social{"chatting with"};

    void GetSupportedStrategies(std::set<std::string>& names)
    {
        ++fixture.strategyEnumerations;
        names = {"rpg", "rpg craft", "rpg override", "rpg vendor", "not selected"};
    }
    bool HasStrategy(const std::string& name, BotState)
    {
        if (name == "rpg vendor")
            return fixture.vendorEnabled;
        return name != "rpg craft" || fixture.craftEnabled;
    }
    Strategy* GetStrategy(const std::string& name)
    {
        fixture.calls.push_back("strategy:" + name);
        if (name == "rpg")
            return &fixed;
        if (name == "rpg craft")
            return &dynamic;
        if (name == "rpg vendor")
            return &vendor;
        return &overridden;
    }
    Trigger* GetTrigger(const std::string& name)
    {
        fixture.calls.push_back("trigger:" + name);
        if (name == "missing trigger")
            return nullptr;
        return &triggers.try_emplace(name, Trigger{fixture, name}).first->second;
    }
    Action* GetAction(const std::string& name)
    {
        fixture.calls.push_back("action:" + name);
        if (name == "quest")
            return &quest;
        if (name == "train")
            return &train;
        if (name == "dynamic action")
            return &social;
        return nullptr;
    }
    Context* GetAiObjectContext() { return this; }
};

struct ChooseRpgTargetAction
{
    struct CandidateDefinitions;
    float getMaxRelevance(GuidPosition, CandidateDefinitions&);
    float getMaxRelevanceBeforeReuse(GuidPosition);
    Context* ai;
    Context* context;
    std::map<GuidPosition, std::string> rgpActionReason;
    std::map<GuidPosition, std::string> rpgActionName;
};

#define AI_VALUE(type, name) (context->fixture.target)
#define SET_AI_VALUE(type, name, value) (context->fixture.target = (value))
#include "BotRpgCandidateDefinitions.inc"
#include "BotRpgCandidateScore.inc"

// Frozen scorer from before RPG_TARGET_REUSE_20261114. Only its name changed.
float ChooseRpgTargetAction::getMaxRelevanceBeforeReuse(GuidPosition guidP)
{
    GuidPosition currentRpgTarget = AI_VALUE(GuidPosition, "rpg target");
    SET_AI_VALUE(GuidPosition, "rpg target", guidP);
    rpgActionName.erase(guidP); // FACILITY_VISIT_20261030

    Strategy* rpgStrategy;

    std::list<TriggerNode*> triggerNodes;

    float maxRelevance = 0.0f;

    //Loop over all strategies containing rpg that are enabled.
    std::set<std::string> strategies;
    ai->GetAiObjectContext()->GetSupportedStrategies(strategies);
    for (auto& strategy : strategies)
    {
        if (strategy.find("rpg") == std::string::npos)
            continue;

        if (!ai->HasStrategy(strategy, BotState::BOT_STATE_NON_COMBAT))
            continue;

        rpgStrategy = ai->GetAiObjectContext()->GetStrategy(strategy);

        rpgStrategy->InitTriggers(triggerNodes, BotState::BOT_STATE_NON_COMBAT);

        //Loop over all triggers of this strategy.
        for (auto& triggerNode : triggerNodes)
        {
            Trigger* trigger = context->GetTrigger(triggerNode->getName());

            if (trigger)
            {
                triggerNode->setTrigger(trigger);

                if (triggerNode->getFirstRelevance() < maxRelevance || triggerNode->getFirstRelevance() > 2.0f)
                    continue;

                Trigger* trigger = triggerNode->getTrigger();

                if (!trigger->IsActive())
                    continue;

                NextAction** nextActions = triggerNode->getHandlers();

                bool isRpg = false;
                std::string nodeAction; // FACILITY_VISIT_20261030

                //Loop over all actions triggered by this trigger and check if any is an 'rpg action'.
                for (int32 i = 0; i < NextAction::size(nextActions); i++)
                {
                    NextAction* nextAction = nextActions[i];

                    Action* action = ai->GetAiObjectContext()->GetAction(nextAction->getName());

                    if (dynamic_cast<RpgEnabled*>(action))
                    {
                        isRpg = true;
                        if (nodeAction.empty())
                            nodeAction = nextAction->getName();
                    }

                    RpgSubAction* subAction = dynamic_cast<RpgSubAction*>(action);

                    if (subAction)
                        rgpActionReason[guidP] = subAction->GetRpgActionName();
                }
                NextAction::destroy(nextActions);

                //Note the highest relevance of this node and the reason it triggers.
                if (isRpg)
                {
                    maxRelevance = triggerNode->getFirstRelevance();
                    rpgActionName[guidP] = nodeAction; // FACILITY_VISIT_20261030
                    if (rgpActionReason[guidP].empty())
                        rgpActionReason[guidP] = triggerNode->getName();
                }
            }
        }

        for (std::list<TriggerNode*>::iterator i = triggerNodes.begin(); i != triggerNodes.end(); i++)
        {
            TriggerNode* trigger = *i;
            delete trigger;
        }

        triggerNodes.clear();
    }

    SET_AI_VALUE(GuidPosition,"rpg target", currentRpgTarget);

    if (!maxRelevance)
        return 0.0;

    //Normalize the relevances from normal engine level to rpg level for better comparison with distance.
    //Ie. trivial actions have 1.001f => 1, normal actions have 1.050f => 50.
    return floor((maxRelevance - 1.0) * 1000.0f);
}

#undef SET_AI_VALUE
#undef AI_VALUE

static_assert(!std::is_copy_constructible_v<ChooseRpgTargetAction::CandidateDefinitions::TriggerNodes>);
static_assert(!std::is_copy_assignable_v<ChooseRpgTargetAction::CandidateDefinitions::TriggerNodes>);
}

int main()
{
    Fixture baseline;
    Fixture reused;
    Context oldContext(baseline);
    Context newContext(reused);
    ChooseRpgTargetAction oldAction{&oldContext, &oldContext};
    ChooseRpgTargetAction newAction{&newContext, &newContext};

    for (int selection = 0; selection < 2; ++selection)
    {
        baseline.vendorEnabled = reused.vendorEnabled = false;
        ChooseRpgTargetAction::CandidateDefinitions definitions;
        for (int target : {1, 2, 3, 1})
        {
            baseline.craftEnabled = reused.craftEnabled = target != 1;
            auto const oldScore = oldAction.getMaxRelevanceBeforeReuse(target);
            auto const newScore = newAction.getMaxRelevance(target, definitions);
            CHECK(oldScore == newScore);
            CHECK(oldAction.rpgActionName == newAction.rpgActionName);
            CHECK(oldAction.rgpActionReason == newAction.rgpActionReason);
            CHECK(baseline.calls == reused.calls);
            CHECK(baseline.randomStep == reused.randomStep);
            CHECK(baseline.target == 99 && reused.target == 99);
            CHECK(baseline.vendorEnabled == reused.vendorEnabled);
            if (target == 1 && !reused.vendorEnabled)
            {
                CHECK(newAction.rpgActionName.at(target) == "train");
                CHECK(newAction.rgpActionReason.at(target) == "chatting with");
            }
            if (target == 2)
            {
                CHECK(reused.vendorEnabled);
                CHECK(reused.vendorBuilds == static_cast<unsigned>(selection + 1));
                CHECK(newAction.rpgActionName.at(target) == "quest");
                CHECK(newAction.rgpActionReason.at(target) == "handing in a quest at");
                CHECK(!ai::facility_visit::DropForFocus(false, newScore, newAction.rgpActionReason.at(target)));
            }
            if (target == 3)
            {
                CHECK(newAction.rpgActionName.at(target) == "train");
                CHECK(newAction.rgpActionReason.at(target) == "training at");
                CHECK(ai::facility_visit::HasUsableAction(newScore));
                CHECK(!ai::facility_visit::DropForFocus(true, newScore, newAction.rgpActionReason.at(target)));
            }
        }
    }
    // Empty own definitions have relevance -1 and never call a live trigger.
    for (auto const& call : reused.calls)
    {
        CHECK(call.find("check:empty") != 0);
        CHECK(call.find("handlers:empty") != 0);
    }
    CHECK(std::find(reused.calls.begin(), reused.calls.end(), "handlers:dynamic") != reused.calls.end());
    CHECK(baseline.strategyEnumerations == 8 && reused.strategyEnumerations == 2);
    CHECK(baseline.fixedBuilds == 8 && reused.fixedBuilds == 2);
    CHECK(baseline.vendorBuilds == 6 && reused.vendorBuilds == 2);
    CHECK(baseline.dynamicBuilds == 4 && reused.dynamicBuilds == 4);
    CHECK(baseline.derivedBuilds == 8 && reused.derivedBuilds == 8);
}
