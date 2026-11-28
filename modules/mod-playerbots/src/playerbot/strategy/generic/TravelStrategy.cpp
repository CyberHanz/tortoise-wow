
#include "playerbot/playerbot.h"
#include "TravelStrategy.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/LlmBehaviorDirector.h"
#include "playerbot/QuestTakerPriority.h"
#include "playerbot/TravelMovePolicy.h"
#include "playerbot/ClassQuestTrainerPlan.h" // CLASS_QUEST_TRAINER_PLAN_20261121

using namespace ai;

namespace
{
    // The request actions below all sit between "reset travel target" (6.0)
    // and 7.0. A request the LLM behavior director does not prefer is moved
    // to the bottom tenth of that band: below every request that is not
    // demoted, still above the reset, and in the same order among the
    // demoted ones. So the preferred activity is asked first, and when it
    // has nothing to offer the others still run before anything is reset.
    const float LLM_REQUEST_BAND_FLOOR = 6.0f;
    const float LLM_REQUEST_BAND_TOP = 7.0f;
    const float LLM_REQUEST_DEMOTION = 0.1f;

    // False for requests that serve a need (vendor, repair, auction house,
    // mail, trainers, guild, city, pvp): those are never demoted. `activity`
    // is the goal a discretionary request serves; NONE when no goal maps to
    // it (boss, explore).
    bool LlmIsDiscretionaryRequest(Action* action, const std::string& name, LlmBehaviorGoal& activity)
    {
        activity = LlmBehaviorGoal::NONE;

        if (name == "request quest travel target")
        {
            activity = LlmBehaviorGoal::QUEST;
            return true;
        }

        if (name != "request travel target")
            return false;

        Qualified* qualified = dynamic_cast<Qualified*>(action);
        if (!qualified || !Qualified::isValidNumberString(qualified->getQualifier()))
            return false;

        switch (TravelDestinationPurpose(stoi(qualified->getQualifier())))
        {
            case TravelDestinationPurpose::Grind:
                activity = LlmBehaviorGoal::GRIND;
                return true;
            case TravelDestinationPurpose::GatherSkinning:
            case TravelDestinationPurpose::GatherMining:
            case TravelDestinationPurpose::GatherHerbalism:
            case TravelDestinationPurpose::GatherFishing:
                activity = LlmBehaviorGoal::GATHER;
                return true;
            case TravelDestinationPurpose::GenericRpg:
                activity = LlmBehaviorGoal::RPG;
                return true;
            case TravelDestinationPurpose::Boss:
            case TravelDestinationPurpose::Explore:
                return true;
            default:
                return false;
        }
    }
}

float TravelActionMultiplier::GetValue(Action* action)
{
    if (action == NULL) return 1.0f;

    bool hasTarget = AI_VALUE(bool, "travel target active");
    std::string name = action->getName();

    // CLASS_QUEST_TRAINER_PLAN_20261121: the action name does not contain the
    // qualifier, so the guild/reagent exceptions and the new interrupts are
    // judged on name + qualifier. An active grind, explore or RPG trip can
    // yield to a nearby class-quest giver or class trainer. Every other
    // request stays blocked while a trip is active.
    if (name.find("request") == 0)
    {
        std::string key = name;
        if (auto* qualified = dynamic_cast<Qualified*>(action))
        {
            std::string const qualifier = qualified->getQualifier();
            if (!qualifier.empty())
                key += "::" + qualifier;
        }

        bool mayClass = false;
        bool mayTrainer = false;
        if (hasTarget && (class_quest_trainer::IsQuestTravelRequest(key) || class_quest_trainer::IsClassTrainerRequest(key)))
        {
            class_quest_trainer::TravelInterruptSnapshot const snap = class_quest_trainer::ReadTravelInterrupt(ai);
            mayClass = snap.mayClass;
            mayTrainer = snap.mayTrainer;
        }

        class_quest_trainer::RequestGate const gate = class_quest_trainer::GateTravelRequest(hasTarget, key, mayClass, mayTrainer);
        if (gate == class_quest_trainer::RequestGate::Block)
            return 0.0f;
        if (gate != class_quest_trainer::RequestGate::Unchanged)
            return 1.0f;
    }

    // LLM behavior director (default off): a temporary preference, never an
    // order. Without a live decision this returns 1.0 for everything.
    if (sPlayerbotAIConfig.llmBehaviorEnabled && name.find("request") == 0)
    {
        LlmBehaviorGoal const goal = sLlmBehaviorDirector.GetActiveGoal(ai);

        if (goal != LlmBehaviorGoal::NONE)
        {
            LlmBehaviorGoal activity = LlmBehaviorGoal::NONE;
            float const relevance = action->getRelevance();

            if (relevance > LLM_REQUEST_BAND_FLOOR && relevance < LLM_REQUEST_BAND_TOP
                && LlmIsDiscretionaryRequest(action, name, activity) && activity != goal)
            {
                return (LLM_REQUEST_BAND_FLOOR + (relevance - LLM_REQUEST_BAND_FLOOR) * LLM_REQUEST_DEMOTION) / relevance;
            }
        }
    }

    return 1.0f;
}

void TravelStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new TravelActionMultiplier(ai));
}

NextAction** TravelStrategy::GetDefaultNonCombatActions()
{
    return NextAction::array(0, new NextAction("travel", 1.0f), NULL);
}

void TravelStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // LOOT_SELECT_PRIORITY_20261108: every action in this strategy, the
    // request/choose/reset band up to 6.99 included, stays below choosing a
    // loot target (LootSelectRelevance, TravelMovePolicy.h).
    //The way these actions work:
    //One of these request target actions will trigger and start fetching destinations. 
    //While fetching no other travel action will be usefull except choose travel target.
    //Choose travel target will wait for the fetching to complete and then set a new target.
    //If no target was found the request action is marked as no targets found and can no longer trigger until reset.
    //The next request action will then trigger until a good target is found.
    //If no targets are found reset will clear all actions and start from the top.

    //All the standard choose travel target actions using either a specific val trigger or a generic purpose trigger.
    const std::vector<std::tuple<std::string, TravelDestinationPurpose, float>> PurposeActions =
    {        
        {"",TravelDestinationPurpose::AH, 6.95f},                                                //See isAllowed  90%
        {"",TravelDestinationPurpose::Vendor, 6.94f},                                                          // 90%
        {"",TravelDestinationPurpose::Repair, 6.93f},                                                          // 90%
        {"val::and::{should get money,can get mail,should get mail}", TravelDestinationPurpose::Mail, 6.79f},  //100%
        {"val::should get money", TravelDestinationPurpose::Grind, 6.77f},                                     // 90%
        {"",TravelDestinationPurpose::Mail, 6.6f},                                                             // 30%
        {"",TravelDestinationPurpose::GatherMining, 6.5f},                                                     // 90%/40% in group
        {"",TravelDestinationPurpose::GatherSkinning, 6.5f},                                                   // 90%/40% in group
        {"",TravelDestinationPurpose::GatherHerbalism, 6.5f},                                                  // 90%/40% in group
        {"",TravelDestinationPurpose::GatherFishing, 6.5f},                                                    // 90%/40% in group
        {"",TravelDestinationPurpose::Boss, 6.4f},                                                             // 50%
        // Grind was 6.27 here - dead last, one step below GenericRpg (6.28). Live data
        // (bot_intention.csv over a 7hr/20-bot run) confirmed this: GenericRpg got picked
        // over 2x as often as Grind (5.4% vs 2.5% of samples) whenever a bot had any
        // active travel purpose at all. Moved above Explore/GenericRpg so unconditional
        // grinding wins that priority race instead of losing to aimless wandering.
        {"",TravelDestinationPurpose::Grind, 6.35f},                                                          // 100%
        {"",TravelDestinationPurpose::Explore, 6.29f},                                                         // 10%
        {"",TravelDestinationPurpose::GenericRpg, 6.28f},                                                      // 50%
    };

    for (auto& [condition, purpose, relevance] : PurposeActions)
    {
        std::string trigger = condition.empty() ? "val::need travel purpose::" + std::to_string((uint32)purpose) : condition;
        triggers.push_back(new TriggerNode(
            trigger,
            NextAction::array(0, new NextAction("request travel target::" + std::to_string((uint32)purpose), relevance), NULL)));
    }

    //Specific named exceptions
    const std::vector<std::tuple<std::string, std::string, float>> StringActions =
    {
        {"val::should travel named::trainer class","request named travel target::trainer class", 6.89f},      // See isAllowed   25%
        //{"val::should travel named::trainer pet","request named travel target::trainer pet", 6.88f},        // 25%
        {"val::should travel named::trainer mount","request named travel target::trainer mount", 6.87f},      // 25%
        {"val::should travel named::mount","request named travel target::mount", 6.86f},                      // 25%
        {"val::should travel named::city","request named travel target::city", 6.85f},                        // 10%
        {"val::and::{has strategy::rpg quest,has focus travel target}","request quest travel target", 6.84f}, //100%
        {"val::should travel named::pvp","request named travel target::pvp", 6.83f},                          // 25%
        {"val::should travel named::guild meeting","request named travel target::guild meeting", 6.96f},      //100%
        // Fix C: a hunter below 200 matching arrows/bullets (no item cheat)
        // picks an ammo vendor as its next travel target. It does not cut
        // short an active target (RequestTravelTargetAction::isUseful).
        {"val::should travel named::ammo vendor","request named travel target::ammo vendor", 6.957f},         //100%
        {"val::should travel named::reagent vendor","request named travel target::reagent vendor", 6.955f},   //100%
        {"val::should travel named::guild order","request named travel target::guild order", 6.95f},          //100%
        {"val::and::{has strategy::rpg quest,should get money}", "request quest travel target", 6.78f},       // 90%
        {"val::not::travel target active","refresh travel target", 6.7f},                                     // 90%
        {"val::not::travel target active","choose group travel target", 6.65f},                               // 50%
        {"val::should travel named::trainer trade","request named travel target::trainer trade", 6.51f},      // 25%
        // Quest travel was 6.3 here, below the local Grind 6.35. Grind is 100% allowed
        // and "need travel purpose::Grind" holds 45 of every 60 minutes, so quest travel
        // (turn-ins included) only ran in each bot's 15-minute window or when grind found
        // nothing - bots sat on finished quests for days (Ravanne/Malurith, see
        // tmp/cross-repo-findings.md). Upstream has quest above grind. 6.36 puts it just
        // above Grind and keeps Grind above Explore/GenericRpg. A quest search that finds
        // nothing sets "no active travel destinations::quest", so grind still runs next.
        //
        // Gather (6.50) and unconditional mail (6.60) still beat 6.36, which is why a
        // finished quest never started its journey. The two triggers above that line
        // fire only when this bot can reward a quest. They use the same action, and
        // Execute keeps that invocation on QuestTaker destinations. A full log is
        // 6.82 so it also beats money-mail (6.79). Repair, vendor and the auction
        // house stay above it. The 6.36 request, including group objectives and
        // quest givers, is unchanged.
        {"val::and::{has strategy::rpg quest,has quest to turn in,quest log full}", "request quest travel target", QUEST_TAKER_FULL_LOG_RELEVANCE}, // 100%
        {"val::and::{has strategy::rpg quest,has quest to turn in}", "request quest travel target", QUEST_TAKER_RELEVANCE},                         // 95%
        {"val::has strategy::rpg quest", "request quest travel target", QUEST_TRAVEL_RELEVANCE}                                                     // 95%
    };

    for (auto& [trigger, action, relevance] : StringActions)
    {
        triggers.push_back(new TriggerNode(
            trigger,
            NextAction::array(0, new NextAction(action, relevance), NULL)));
    }

    triggers.push_back(new TriggerNode(
        "val::not::travel target active",
        NextAction::array(0, new NextAction("choose travel target", 6.98f), NULL)));

    // TRAVEL_WORK_RECOVERY_20261018 (F3): a WORK or COOLDOWN whose time is up
    // is finished right away (TravelAction -> CheckStatus). At 1.0 alone the
    // check could be crowded out for minutes. The same trigger also releases
    // a non-forced READY whose destination or conditions are already false,
    // and a READY MoveTo will not start (free-move or a follower leash). A
    // TRAVEL is included only when its move retries are already spent and
    // that block is still there. Those asks are not O(1).
    triggers.push_back(new TriggerNode(
        "val::travel target timed out",
        NextAction::array(0, new NextAction("travel", 6.97f), NULL)));

    triggers.push_back(new TriggerNode(
        "val::not::travel target active",
        NextAction::array(0, new NextAction("reset travel target", 6.0f), NULL)));

    // QUESTTAKER_WORK_FOCUS_20261122: own quest taker WORK in interaction range
    // of the destination npc with a quest to turn in: hand in directly.
    triggers.push_back(new TriggerNode(
        "travel taker in range",
        NextAction::array(0, new NextAction("turn in at travel taker", QuestTakerTurnInRelevance), NULL)));

    triggers.push_back(new TriggerNode(
        "has nearby quest taker",
        NextAction::array(0, new NextAction("reset travel target", 6.99f), NULL)));

    // Same band as class-trainer travel. Relevance 1 lost every tick to
    // grind and RPG, so a READY quest target could sit for its full hour.
    triggers.push_back(new TriggerNode(
        "val::travel target ready",
        NextAction::array(0, new NextAction("check mount state", TravelMountCheckRelevance), new NextAction("move to travel target", TravelMoveRelevance), NULL)));

    triggers.push_back(new TriggerNode(
        "val::travel target traveling",
        NextAction::array(0, new NextAction("check mount state", TravelMountCheckRelevance), new NextAction("move to travel target", TravelMoveRelevance), NULL)));

    // Above proactive grind/rpg (5) and below food (6) and loot (LootSelectRelevance+).
    // Follow-back is suppressed separately while this value is true.
    triggers.push_back(new TriggerNode(
        "val::class trainer travel",
        NextAction::array(0, new NextAction("check mount state", TravelMountCheckRelevance), new NextAction("move to travel target", TravelMoveRelevance), NULL)));

    // RandomBotNativeTaxi: an unknown flight master of the bot's own faction
    // within a few dozen yards is learned on the way, also while travelling to
    // a quest or a trainer (TaxiDiscoveryAction.h). Above moving on (5.5)
    // and mounting (5.6), below food (6), target choice (6.98) and loot
    // (LootSelectRelevance 6.995 and up, LOOT_SELECT_PRIORITY_20261108).
    triggers.push_back(new TriggerNode(
        "near undiscovered flight master",
        NextAction::array(0, new NextAction("discover flight master", 5.65f), NULL)));

    // WORK only. The trigger stays off while the bot is still travelling,
    // so the 5.5 move is not displaced. Combat is a separate engine.
    triggers.push_back(new TriggerNode(
        "quest item use",
        NextAction::array(0, new NextAction("use quest item", QuestItemUseRelevance), NULL)));

    // QUEST_ITEM_USE_20261122: a carried start item starts its quest at once
    // (UseQuestGiverItem through "use random quest item", which now checks
    // every carried start item instead of five random draws).
    triggers.push_back(new TriggerNode(
        "quest start item",
        NextAction::array(0, new NextAction("use random quest item", QuestStartItemRelevance), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("travel", 1), NULL)));
}

void TravelOnceStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{   
    triggers.push_back(new TriggerNode(
        "val::travel target traveling",
        NextAction::array(0, new NextAction("check mount state", TravelMountCheckRelevance), new NextAction("move to travel target", TravelMoveRelevance), NULL)));
}