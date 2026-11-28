
#include "playerbot/playerbot.h"
#include <stdarg.h>
#include <iomanip>

#include "Engine.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "GoLootLockDiag.h"
#include "playerbot/PerformanceMonitor.h"
#include "BgAiMeasure.h" // AI_BATCH_PROFILE_20261105
#include "playerbot/BotActionLog.h"
#include "playerbot/BotDiagnostics.h"
#include "playerbot/QuestLevelingDiag.h"
#include "playerbot/DeeprunRequestDiag.h" // DRT_REQ_DIAG_20261127 (TEMP)
#include "playerbot/AiEngineCostDiag.h" // AI_ENGINE_COST_DIAG_20261108
#include "playerbot/PartySearchDiag.h"
#include "PlayerbotPhase0.h" // PLAYERBOT_RUNTIME_V2_PHASE0_20261111
#include "playerbot/AiValueMemo.h" // AI_ENGINE_VALUE_MEMO_20261108
#include "playerbot/AiEngineBookkeeping.h" // AI_ENGINE_BOOKKEEPING_20261108
#include "playerbot/RandomPlayerbotMgr.h" // AI_ENGINE_COST_DIAG_20261108: population
#include "playerbot/LootObjectStack.h"
#include "playerbot/GuidPosition.h"

#ifdef BUILD_ELUNA
#include "LuaEngine/LuaEngine.h"
#endif

using namespace ai;

std::atomic<uint64> Engine::suppressedImpossibleActions{0};
std::atomic<uint64> Engine::suppressedFailedActions{0};
std::atomic<uint64> Engine::actionFailureCacheEntries{0};
std::atomic<uint64> Engine::actionFailureCachePeakEntries{0};
std::atomic<uint64> Engine::expiredActionFailureEntries{0};
std::atomic<uint64> Engine::evictedActionFailureEntries{0};

uint64 Engine::GetSuppressedImpossibleActions()
{
    return suppressedImpossibleActions.load(std::memory_order_relaxed);
}

uint64 Engine::GetSuppressedFailedActions()
{
    return suppressedFailedActions.load(std::memory_order_relaxed);
}

uint64 Engine::GetActionFailureCacheEntries()
{
    return actionFailureCacheEntries.load(std::memory_order_relaxed);
}

uint64 Engine::GetActionFailureCachePeakEntries()
{
    return actionFailureCachePeakEntries.load(std::memory_order_relaxed);
}

uint64 Engine::GetExpiredActionFailureEntries()
{
    return expiredActionFailureEntries.load(std::memory_order_relaxed);
}

uint64 Engine::GetEvictedActionFailureEntries()
{
    return evictedActionFailureEntries.load(std::memory_order_relaxed);
}

void Engine::UpdateActionFailureCachePeak(uint64 value)
{
    uint64 current = actionFailureCachePeakEntries.load(std::memory_order_relaxed);
    while (current < value &&
        !actionFailureCachePeakEntries.compare_exchange_weak(current, value, std::memory_order_relaxed))
    {
    }
}

std::string Engine::GetFailureKey(Action* action, const Event& event, ActionResult reason) const
{
    std::ostringstream out;
    out << action->getName() << '|' << event.getSource() << '|';
    if (Unit* target = action->GetTarget())
        out << target->GetObjectGuid().GetRawValue();
    else
        out << 0;
    // RPG actions commonly expose self as GetTarget; distinguish their actual
    // destination as well, without keeping an NPC/player pointer in the cache.
    out << '|' << static_cast<ObjectGuid>(aiObjectContext->GetValue<GuidPosition>("rpg target")->Get()).GetRawValue();
    out << '|' << static_cast<uint32>(reason);
    return out.str();
}

bool Engine::IsFailureBackedOff(Action* action, const Event& event, ActionResult reason) const
{
    if (actionFailures.empty())
        return false;
    auto existing = actionFailures.find(GetFailureKey(action, event, reason));
    if (existing == actionFailures.end())
        return false;

    const uint32 now = WorldTimer::getMSTime();
    return static_cast<int32>(existing->second.retryAfter - now) > 0;
}

void Engine::RecordFailure(Action* action, const Event& event, ActionResult reason)
{
    if (!sPlayerbotAIConfig.failedActionRetryBase || !sPlayerbotAIConfig.failedActionRetryMax)
    {
        ClearActionFailures();
        return;
    }

    const uint32 now = WorldTimer::getMSTime();
    PruneActionFailures(now, actionFailures.size() >= sPlayerbotAIConfig.failedActionCacheMaxEntries);

    const std::string key = GetFailureKey(action, event, reason);
    auto existing = actionFailures.find(key);
    if (existing == actionFailures.end())
    {
        if (actionFailures.size() >= sPlayerbotAIConfig.failedActionCacheMaxEntries)
        {
            auto oldest = actionFailures.end();
            uint32 oldestAge = 0;
            for (auto candidate = actionFailures.begin(); candidate != actionFailures.end(); ++candidate)
            {
                const uint32 age = WorldTimer::getMSTimeDiff(candidate->second.lastFailure, now);
                if (oldest == actionFailures.end() || age > oldestAge)
                {
                    oldest = candidate;
                    oldestAge = age;
                }
            }

            if (oldest != actionFailures.end())
            {
                actionFailures.erase(oldest);
                actionFailureCacheEntries.fetch_sub(1, std::memory_order_relaxed);
                evictedActionFailureEntries.fetch_add(1, std::memory_order_relaxed);
            }
        }

        existing = actionFailures.emplace(key, FailureState()).first;
        const uint64 totalEntries = actionFailureCacheEntries.fetch_add(1, std::memory_order_relaxed) + 1;
        UpdateActionFailureCachePeak(totalEntries);
    }

    FailureState& failure = existing->second;
    failure.failures = std::min<uint32>(failure.failures + 1, 16);
    const uint32 shift = std::min<uint32>(failure.failures - 1, 4);
    const uint64 delay = static_cast<uint64>(sPlayerbotAIConfig.failedActionRetryBase) << shift;
    failure.retryAfter = now + static_cast<uint32>(std::min<uint64>(delay, sPlayerbotAIConfig.failedActionRetryMax));
    failure.lastFailure = now;
}

void Engine::ClearFailures(Action* action, const Event& event)
{
    if (actionFailures.empty())
        return;
    const size_t removed = actionFailures.erase(GetFailureKey(action, event, ACTION_RESULT_IMPOSSIBLE)) +
        actionFailures.erase(GetFailureKey(action, event, ACTION_RESULT_FAILED));
    if (removed)
        actionFailureCacheEntries.fetch_sub(removed, std::memory_order_relaxed);
}

void Engine::PruneActionFailures(uint32 now, bool enforceLimit)
{
    if (actionFailures.empty())
        return;

    const uint32 pruneInterval = std::min<uint32>(5000, sPlayerbotAIConfig.failedActionCacheTtl);
    if (!enforceLimit && lastActionFailurePrune &&
        WorldTimer::getMSTimeDiff(lastActionFailurePrune, now) < pruneInterval)
        return;

    lastActionFailurePrune = now;
    uint64 removed = 0;
    for (auto existing = actionFailures.begin(); existing != actionFailures.end();)
    {
        if (WorldTimer::getMSTimeDiff(existing->second.lastFailure, now) < sPlayerbotAIConfig.failedActionCacheTtl)
        {
            ++existing;
            continue;
        }

        existing = actionFailures.erase(existing);
        ++removed;
    }

    if (removed)
    {
        actionFailureCacheEntries.fetch_sub(removed, std::memory_order_relaxed);
        expiredActionFailureEntries.fetch_add(removed, std::memory_order_relaxed);
    }
}

void Engine::ClearActionFailures()
{
    const uint64 removed = actionFailures.size();
    if (removed)
    {
        actionFailures.clear();
        actionFailureCacheEntries.fetch_sub(removed, std::memory_order_relaxed);
    }
    lastActionFailurePrune = 0;
}

bool Engine::AllowBackgroundRetry(Action* action, Event& event) const
{
    Player* const bot = ai->GetBot();
    return sPlayerbotAIConfig.failedActionRetryBase && sPlayerbotAIConfig.failedActionRetryMax &&
        state == BotState::BOT_STATE_NON_COMBAT && bot->IsAlive() && !bot->IsInCombat() &&
        !ai->HasRealPlayerMaster() && !ai->IsRealPlayer() && !action->IsReaction() &&
        !event.getOwner() && event.getPacket().empty() &&
        action->getRelevance() < ACTION_HIGH;
}

void Engine::RefreshFailureContext()
{
    Player* const bot = ai->GetBot();
    uint32 const power = bot->GetPower(bot->GetPowerType());
    // Do not carry a failed execution across physical/resource recovery. Map
    // and strategy transitions also clear this cache through native Reset().
    if (!sPlayerbotAIConfig.failedActionRetryBase || !sPlayerbotAIConfig.failedActionRetryMax ||
        bot->IsInCombat() || ai->HasRealPlayerMaster() ||
        failureX != bot->GetPositionX() || failureY != bot->GetPositionY() || failureZ != bot->GetPositionZ() ||
        failureMoney != bot->GetMoney() || failureHealth != bot->GetHealth() || failurePower != power)
        ClearActionFailures();
    failureX = bot->GetPositionX(); failureY = bot->GetPositionY(); failureZ = bot->GetPositionZ();
    failureMoney = bot->GetMoney(); failureHealth = bot->GetHealth(); failurePower = power;
    PruneActionFailures(WorldTimer::getMSTime());
}

Engine::Engine(PlayerbotAI* ai, AiObjectContext *factory, BotState state) : PlayerbotAIAware(ai), aiObjectContext(factory), state(state)
{
    lastRelevance = 0.0f;
    testMode = false;
    lastExecutedAction = nullptr;
}

bool ActionExecutionListeners::Before(Action* action, const Event& event)
{
    bool result = true;
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        result &= (*i)->Before(action, event);
    }
    return result;
}

void ActionExecutionListeners::After(Action* action, bool executed, const Event& event)
{
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        (*i)->After(action, executed, event);
    }
}

bool ActionExecutionListeners::OverrideResult(Action* action, bool executed, const Event& event)
{
    bool result = executed;
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        result = (*i)->OverrideResult(action, result, event);
    }
    return result;
}

bool ActionExecutionListeners::AllowExecution(Action* action, const Event& event)
{
    bool result = true;
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        result &= (*i)->AllowExecution(action, event);
    }
    return result;
}

ActionExecutionListeners::~ActionExecutionListeners()
{
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        delete *i;
    }
    listeners.clear();
}


Engine::~Engine(void)
{
    Reset();

    strategies.clear();
    strategyTypeMask.store(STRATEGY_TYPE_GENERIC, std::memory_order_relaxed);
    InvalidateActionNodeLookups();
}

bool Engine::Reset()
{
    // Re-entrancy guard. This drains and deletes every ActionBasket in `queue`.
    // An action's Execute() is allowed to change the strategy set - BGTactics
    // does it with ChangeStrategy("-buff") / ("-collision") / ("-arena"), and
    // PlayerbotAI::ResetStrategies does it too - and every one of those paths
    // lands in Init() -> Reset() while DoNextAction's do/while walk over the
    // same queue is still running. Draining there ended the tick on the spot
    // ("no actions executed") and freed baskets the walk still owned.
    //
    // So while a walk is in progress we do not touch the queue: we record that
    // a re-init is owed and DoNextAction performs it once the walk has ended.
    // Callers must treat a false return as "deferred, nothing was cleared".
    if (inDoNextAction)
    {
        reinitPending = true;
        // Deliberately greppable: this is the only in-world evidence that the
        // deferral fired. A tick that logs it must go on to log another
        // "A:<action> - OK" rather than "no actions executed".
        LogAction("S:reinit deferred");
        return false;
    }

    ClearActionFailures();
    ActionNode* action = NULL;
    do
    {
        action = queue.Pop();
        if (!action) break;
        delete action;
    } while (true);

    for (std::list<TriggerNode*>::iterator i = triggers.begin(); i != triggers.end(); i++)
    {
        TriggerNode* trigger = *i;
        delete trigger;
    }
    triggers.clear();

    for (std::list<Multiplier*>::iterator i = multipliers.begin(); i != multipliers.end(); i++)
    {
        Multiplier* multiplier = *i;
        delete multiplier;
    }
    multipliers.clear();

    return true;
}

void Engine::Init()
{
    // Deferred: the queue belongs to an in-progress DoNextAction walk, which
    // will call Init() again as soon as it finishes.
    if (!Reset())
        return;

    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        Strategy* strategy = i->second;
        strategy->InitMultipliers(multipliers, state);
        strategy->InitTriggers(triggers, state);
        MultiplyAndPush(strategy->getDefaultActions(state), 0.0f, false, Event(), "default");
    }

	if (testMode)
	{
        FILE* file = fopen("test.log", "w");
        fprintf(file, "\n");
        fclose(file);
	}
}

// AI_ENGINE_COST_DIAG_20261108 -------------------------------------------
namespace
{
    void EngineCostDiagOut(char const* line)
    {
        Log::Instance().out(LOG_PERFORMANCE, "%s", line);
    }

    // Best relevance among the node's own handlers (no allocation; dynamic
    // handlers from Trigger::getHandlers() are not inspected).
    float NodeMaxHandlerRelevance(TriggerNode* node, bool& known)
    {
        return node->getMaxOwnHandlerRelevance(known);
    }
}

uint8 Engine::DiagPopulation()
{
    if (diagPopulation < 0)
    {
        namespace ecd = ai::engine_cost_diag;
        Player* const bot = ai->GetBot();
        WorldSession* const session = bot ? bot->GetSession() : nullptr;
        if (session && sPlayerbotAIConfig.IsOrganicCreateBotAccount(session->GetAccountId()))
            diagPopulation = ecd::PopTestbot;
        else if (bot && sRandomPlayerbotMgr.IsRandomBot(bot))
            diagPopulation = ecd::PopRndbot;
        else
            diagPopulation = ecd::PopOther;
    }
    return uint8(diagPopulation);
}

bool Engine::DoNextAction(Unit* unit, int depth, bool minimal, bool isStunned)
{
    Player* const bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported())
        return false;
    PlayerbotPhase0::EngineScope phase0;
    uint64 const mapGeneration = bot->GetMapWorkGeneration();
    uint32 const transitionGeneration = ai->GetTransitionGeneration();
    LogAction("--- AI Tick ---");
    if (sPlayerbotAIConfig.logValuesPerTick)
        LogValues();

    bool actionExecuted = false;
    travelPickCandidates.clear();
    bool const drtWatched = drt_req_diag::Watched(bot); // DRT_REQ_DIAG_20261127 (TEMP)
    // AI_ENGINE_COST_DIAG_20261108: measures this execution (no-op when off).
    // AI_ENGINE_VALUE_MEMO_20261108: decision window of this execution; it
    // closes at the first action execution (ListenAndExecute) or on return.
    ai::value_memo::Window valueMemoWindow;
    ai::engine_cost_diag::ExecScope engineCostDiag(
        ai::engine_cost_diag::IsEnabled() ? DiagPopulation() : uint8(ai::engine_cost_diag::PopOther),
        &EngineCostDiagOut, minimal);

    // TRAVEL_STEP_DIAG_20261015: logging only, non-combat ticks of the focus
    // bots only. Records the winner and what happened to "move to travel target".
    static const std::string kMoveToTravelTarget = "move to travel target";
    bool const travelDiag = state == BotState::BOT_STATE_NON_COMBAT && QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow());
    QuestLevelingDiag::TravelTickNote travelNote;

    // A strategy change issued from inside an action's Execute() must not drop
    // the queue while we are walking it; Reset() parks the re-init instead and
    // we run it below, after the walk.
    bool const wasInDoNextAction = inDoNextAction;
    inDoNextAction = true;

    time_t currentTime = time(0);
    aiObjectContext->Update();
    RefreshFailureContext();
    phase0.Mark(PlayerbotPhase0::Triggers);
    ProcessTriggers(minimal);
    phase0.Mark(PlayerbotPhase0::CandidateBefore);
    PushDefaultActions();

    std::vector<Action*> modifiedActions;

    int iterations = 0;
    int iterationsPerTick = queue.Size() * (minimal ? (uint32)(sPlayerbotAIConfig.iterationsPerTick / 2) : sPlayerbotAIConfig.iterationsPerTick);
    bool hasBasket = false;
    do
    {
        // An action can teleport the bot. Do not execute its old-map
        // continuers/prerequisites after that ownership boundary changed.
        if (!bot->IsInWorld() || bot->IsBeingTeleported() ||
            bot->GetMapWorkGeneration() != mapGeneration || ai->GetTransitionGeneration() != transitionGeneration || ai->HasPendingTransition())
        {
            PlayerbotAI::RecordDiscardedTransitionWork();
            reinitPending = true;
            break;
        }
        float relevance = 0.0f, oldRelevance = 0.0f; // just for reference
        bool skipPrerequisites = false;
        Event event;
        ActionNode* actionNode = NULL;
        bool popped = false;

        {
            // `basket` lives only inside this block, and the block ends at the
            // Pop that frees it. Everything the rest of the iteration needs is
            // copied out first, so no code past the Pop can name the freed
            // basket at all - it is a compile error, not a use-after-free.
            // `hasBasket` carries the only thing the loop condition needs.
            ActionBasket* basket = queue.Peek();
            hasBasket = (basket != NULL);
            if (basket)
            {
                relevance = basket->getRelevance();
                oldRelevance = relevance;
                skipPrerequisites = basket->isSkipPrerequisites();
                event = basket->getEvent();
                if (minimal && (relevance < 100))
                {
                    engineCostDiag.MinimalSpin(iterations, iterationsPerTick);
                    break;
                }

                // NOTE: queue.Pop() deletes basket
                actionNode = queue.Pop();
                popped = true;
            }
        }

        if (popped)
        {
            Action* action = InitializeAction(actionNode);
            bool const isMtt = travelDiag && actionNode->getName() == kMoveToTravelTarget; // TRAVEL_STEP_DIAG_20261015

            // AI_ENGINE_BOOKKEEPING_20261108: the monitor name is built only when the monitor is on.
            auto pmo1 = sPerformanceMonitor.startLazy(PERF_MON_ACTION, [&]
            {
                std::string actionName = (action ? action->getName() : "unknown");
                if (!event.getSource().empty())
                    actionName += " <" + event.getSource() + ">";
                return actionName;
            }, ai);

            if(action)
                action->setRelevance(relevance);

            if (!action)
            {
                if (sPlayerbotAIConfig.CanLogAction(ai, actionNode->getName(), false, ""))
                {
                    std::ostringstream out;
                    out << "try: ";
                    out << actionNode->getName();
                    out << " unknown (";

                    out << std::fixed << std::setprecision(3);
                    out << relevance << ")";

                    if (!event.getSource().empty())
                        out << " [" << event.getSource() << "]";

                    if (ai->GetMaster())
                    {
                        ai->TellPlayerNoFacing(ai->GetMaster(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);
                    }
                    else
                    {
                        ai->GetBot()->Say(out.str(), (ai->GetBot()->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
                    }
                }
                LogAction("A:%s - UNKNOWN", actionNode->getName().c_str());
            }
            else
            {
                bool isUseful = false;
                if (!isStunned || action->isUsefulWhenStunned())
                {
                    auto pmo2 = sPerformanceMonitor.start(PERF_MON_ACTION, "isUseful", ai);
                    BgAi::Scope bgActionUseful(BgAi::Cat::Action); // AI_BATCH_PROFILE_20261105
                    isUseful = action->isUseful();
                    pmo2.reset();
                }

                if (isUseful)
                {
                    if (std::find(modifiedActions.begin(), modifiedActions.end(), action) == modifiedActions.end())
                    {
                        for (std::list<Multiplier*>::iterator i = multipliers.begin(); i != multipliers.end(); i++)
                        {
                            Multiplier* multiplier = *i;
                            relevance *= multiplier->GetValue(action);

                            action->setRelevance(relevance);
                            if (!relevance)
                            {
                                LogAction("Multiplier %s made action %s useless", multiplier->getName().c_str(), action->getName().c_str());
                                break;
                            }
                        }
                    }

                    ActionBasket* peekAction = queue.Peek();
                    if (relevance < oldRelevance && peekAction && peekAction->getRelevance() > relevance) //Relevance changed. Try again.
                    {
                        if (isMtt)
                            travelNote.Mtt(relevance ? QuestLevelingDiag::MttOutcome::Requeued : QuestLevelingDiag::MttOutcome::MultiplierZero, relevance);
                        modifiedActions.push_back(action);
                        PushAgain(actionNode, relevance, event);
                        continue;
                    }

                    if (!skipPrerequisites)
                    {
                        LogAction("A:%s - PREREQ", action->getName().c_str());
                        if (MultiplyAndPush(actionNode->getPrerequisites(), relevance + 0.02, false, event, "prereq"))
                        {
                            if (isMtt)
                                travelNote.Mtt(QuestLevelingDiag::MttOutcome::Prereq, relevance);
                            PushAgain(actionNode, relevance + 0.01, event);
                            continue;
                        }
                    }

                    auto pmo3 = sPerformanceMonitor.start(PERF_MON_ACTION, "isPossible", ai);
                    BgAi::Scope bgActionPossible(BgAi::Cat::Action); // AI_BATCH_PROFILE_20261105
                    bool isPossible = action->isPossible();
                    pmo3.reset();

                    if (isPossible && relevance)
                    {
                        // Unlike the old broad cache, never skip usefulness,
                        // prerequisites or isPossible. Explicit commands and
                        // combat/reaction/player-following actions stay native.
                        bool const allowRetry = AllowBackgroundRetry(action, event);
                        if (!allowRetry)
                            ClearFailures(action, event);
                        if (allowRetry && IsFailureBackedOff(action, event, ACTION_RESULT_FAILED))
                        {
                            if (isMtt)
                                travelNote.Mtt(QuestLevelingDiag::MttOutcome::Backoff, relevance);
                            if (drtWatched && drt_req_diag::IsRequestKey(actionNode->getName())) // DRT_REQ_DIAG_20261127 (TEMP)
                                drt_req_diag::NoteExec(bot, actionNode->getName(), "backoff");
                            suppressedFailedActions.fetch_add(1, std::memory_order_relaxed);
                            MultiplyAndPush(actionNode->getAlternatives(), relevance + 0.03, false, event, "alt");
                            delete actionNode;
                            continue;
                        }

                        auto pmo4 = sPerformanceMonitor.start(PERF_MON_ACTION, "Execute", ai);
                        BgAi::Scope bgActionExec(BgAi::Cat::Action); // AI_BATCH_PROFILE_20261105
                        phase0.Mark(PlayerbotPhase0::Commit);
                        ai::engine_cost_diag::BeforeExecute(); // AI_ENGINE_COST_DIAG_20261108
                        {
                            // DRT_REQ_DIAG_20261127 (TEMP): names the action for a status change it causes.
                            drt_req_diag::ByScope drtBy(drtWatched, actionNode->getName());
                            actionExecuted = ListenAndExecute(action, event);
                        }
                        if (drtWatched) // DRT_REQ_DIAG_20261127 (TEMP)
                            drt_req_diag::NoteExec(bot, actionNode->getName(), actionExecuted ? "ok" : "fail");
                        pmo4.reset();

#ifdef PLAYERBOT_ELUNA
                        // used by eluna    
                        if (Eluna* e = ai->GetBot()->GetEluna())
                            e->OnActionExecute(ai, action->getName(), actionExecuted);
#endif
                        phase0.Mark(PlayerbotPhase0::CandidateAfter);

                        if (actionExecuted)
                        {
                            engineCostDiag.Executed(relevance); // AI_ENGINE_COST_DIAG_20261108
                            if (travelDiag)
                            {
                                travelNote.executed = true;
                                travelNote.winner = action->getName();
                                travelNote.winnerRelevance = relevance;
                                if (isMtt)
                                    travelNote.Mtt(QuestLevelingDiag::MttOutcome::ExecutedOk, relevance);
                            }
                            ClearFailures(action, event);
                            LogAction("A:%s - OK", action->getName().c_str());
                            if (!travelPickCandidates.empty() &&
                                actionNode->getName().find("request") == 0 &&
                                actionNode->getName().find("travel target") != std::string::npos)
                                QuestLevelingDiag::LogTravelPick(bot, actionNode->getName(), relevance, travelPickCandidates);
                            MultiplyAndPush(actionNode->getContinuers(), 0, false, event, "cont");
                            lastRelevance = relevance;
                            delete actionNode;
                            break;
                        }
                        else
                        {
                            LogAction("A:%s - FAILED", action->getName().c_str());
                            if (isMtt)
                                travelNote.Mtt(QuestLevelingDiag::MttOutcome::ExecutedFailed, relevance);
                            if (allowRetry && bot->IsInWorld() && !bot->IsBeingTeleported() &&
                                bot->GetMapWorkGeneration() == mapGeneration &&
                                ai->GetTransitionGeneration() == transitionGeneration && !ai->HasPendingTransition())
                                RecordFailure(action, event, ACTION_RESULT_FAILED);
                            MultiplyAndPush(actionNode->getAlternatives(), relevance + 0.03, false, event, "alt");
                        }
                    }
                    else
                    {
                        ClearFailures(action, event); // Observe newly possible actions immediately.
                        if (sPlayerbotAIConfig.CanLogAction(ai,actionNode->getName(), false, ""))
                        {
                            std::ostringstream out;
                            out << "try: ";
                            out << action->getName();
                            out << " impossible (";

                            out << std::fixed << std::setprecision(3);
                            out << action->getRelevance() << ")";

                            if (!event.getSource().empty())
                                out << " [" << event.getSource() << "]";

        if (ai->GetMaster())
                            {
                                ai->TellPlayerNoFacing(ai->GetMaster(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);
                            }
                            else
                            {
                                ai->GetBot()->Say(out.str(), (ai->GetBot()->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
                            }
                        }
                        LogAction("A:%s - IMPOSSIBLE", action->getName().c_str());
                        if (drtWatched && drt_req_diag::IsRequestKey(actionNode->getName())) // DRT_REQ_DIAG_20261127 (TEMP)
                            drt_req_diag::NoteExec(bot, actionNode->getName(), "impossible");
                        if (isMtt)
                            travelNote.Mtt(relevance ? QuestLevelingDiag::MttOutcome::Impossible : QuestLevelingDiag::MttOutcome::MultiplierZero, relevance);
                        MultiplyAndPush(actionNode->getAlternatives(), relevance + 0.03, false, event, "alt");
                    }
                }
                else
                {
                    if (sPlayerbotAIConfig.CanLogAction(ai,actionNode->getName(), false, ""))
                    {
                        std::ostringstream out;
                        out << "try: ";
                        out << action->getName();
                        out << " useless (";

                        out << std::fixed << std::setprecision(3);
                        out << action->getRelevance() << ")";

                        if (!event.getSource().empty())
                            out << " [" << event.getSource() << "]";

        if (ai->GetMaster())
                        {
                            ai->TellPlayerNoFacing(ai->GetMaster(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);
                        }
                        else
                        {
                            ai->GetBot()->Say(out.str(), (ai->GetBot()->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
                        }
                    }
                    lastRelevance = relevance;
                    ClearFailures(action, event);
                    LogAction("A:%s - USELESS", action->getName().c_str());
                    if (isMtt)
                        travelNote.Mtt(QuestLevelingDiag::MttOutcome::Useless, relevance);
                }
            }
            delete actionNode;
        }
    }
    while (hasBasket && ++iterations <= iterationsPerTick);
    phase0.Mark(PlayerbotPhase0::Tail);

    /*
    if (!basket)
    {
        lastRelevance = 0.0f;
        PushDefaultActions();
        if (queue.Peek() && depth < 2)
            return DoNextAction(unit, depth + 1, minimal, isStunned);
    }
    */

    // MEMORY FIX TEST
 /*   do {
        basket = queue.Peek();
        if (basket) {
            // NOTE: queue.Pop() deletes basket
            delete queue.Pop();
        }
    } while (basket);*/

    // TRAVEL_STEP_DIAG_20261015: a basket left in the queue lost to the winner.
    if (travelDiag)
    {
        if (!travelNote.mttSeen)
        {
            float queuedRelevance = 0.f;
            if (queue.Find(kMoveToTravelTarget, queuedRelevance))
            {
                travelNote.mtt = QuestLevelingDiag::MttOutcome::NotReached;
                travelNote.mttRelevance = queuedRelevance;
            }
        }
        QuestLevelingDiag::EndTravelTick(bot, travelNote);
    }

    if (time(0) - currentTime > 1) {
        LogAction("too long execution");
    }

    if (!actionExecuted)
        LogAction("no actions executed");

    queue.RemoveExpired();
    if (bot->GetMapWorkGeneration() != mapGeneration || ai->GetTransitionGeneration() != transitionGeneration || ai->HasPendingTransition())
        reinitPending = true;

    if (drtWatched && state == BotState::BOT_STATE_NON_COMBAT) // DRT_REQ_DIAG_20261127 (TEMP)
        drt_req_diag::NoteTick(bot, minimal, isStunned, reinitPending, actionExecuted, travelPickCandidates);

    inDoNextAction = wasInDoNextAction;
    if (!inDoNextAction && reinitPending)
    {
        reinitPending = false;
        Init();
    }

    return actionExecuted;
}

void Engine::InvalidateActionNodeLookups()
{
    // AI_ACTIONNODE_CACHE_20261108: invalidate before lifecycle callbacks,
    // including remove/re-add transitions whose final strategy token is equal.
    ++strategyGeneration;
    actionNodeLookups.clear();
}

ActionNode* Engine::CreateActionNode(const std::string& name)
{
    ai::engine_cost_diag::SampleTimer diagTimer; // AI_ENGINE_COST_DIAG_20261108
    uint32 diagScanned = 0;
    ActionNode* actionNode = nullptr;
    auto cached = actionNodeLookups.find(name);
    if (cached != actionNodeLookups.end() && cached->second.generation == strategyGeneration)
    {
        if (cached->second.strategy)
            actionNode = cached->second.strategy->GetAction(name);
        bool const fallback = !actionNode;
        if (!actionNode)
            actionNode = new ActionNode(name);
        ai::engine_cost_diag::OnNodeCreate(cached->second.strategy ? 1 : 0, fallback, diagTimer.Ns(), diagTimer.on);
        return actionNode;
    }
    Strategy* selectedStrategy = nullptr;
    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        Strategy* strategy = i->second;
        ++diagScanned;
        actionNode = strategy->GetAction(name);
        if (actionNode)
        {
            selectedStrategy = strategy;
            break;
        }
    }

    bool const diagFallback = !actionNode;
    if (!actionNode)
    {
        actionNode = new ActionNode(name);
    }

    actionNodeLookups[name] = {selectedStrategy, actionNode->getName(), strategyGeneration};
    ai::engine_cost_diag::OnNodeCreate(diagScanned, diagFallback, diagTimer.Ns(), diagTimer.on);
    return actionNode;
}

bool Engine::MultiplyAndPush(NextAction** actions, float forceRelevance, bool skipPrerequisites, const Event& event, const char* pushType)
{
    bool pushed = false;
    if (actions)
    {
        for (int j=0; actions[j]; j++)
        {
            NextAction* nextAction = actions[j];
            if (nextAction)
            {
                ai::engine_cost_diag::OnPush(); // AI_ENGINE_COST_DIAG_20261108
                // AI_ACTIONNODE_CACHE_20261108: a merged request never uses
                // the new node's dependencies. Preserve virtual InitializeAction
                // (including reaction state) using an independent stack node.
                auto lookup = actionNodeLookups.find(nextAction->getName());
                float queuedRelevance = 0.0f;
                bool const duplicate = lookup != actionNodeLookups.end() &&
                    lookup->second.generation == strategyGeneration &&
                    queue.Find(lookup->second.nodeName, queuedRelevance);
                std::optional<ActionNode> duplicateNode;
                if (duplicate)
                    duplicateNode.emplace(lookup->second.nodeName);
                ActionNode* actionNode = duplicate ? &*duplicateNode : CreateActionNode(nextAction->getName());
                InitializeAction(actionNode);

                bool shouldPush = false;
                float k = nextAction->getRelevance();
                if (forceRelevance > 0.0f)
                {
                    k = forceRelevance;
                }
                else if (strcmp(pushType, "default") == 0)
                {
                    k -= 200.0f;
                    shouldPush = true;
                }
                else if (strcmp(pushType, "prereq") == 0 || strcmp(pushType, "alt") == 0 || strcmp(pushType, "again") == 0)
                {
                    k = forceRelevance;
                    shouldPush = true;
                }

                if (!shouldPush)
                {
                    shouldPush = k > 0.0f;
                }

                if (shouldPush)
                {
                    if (LogLineWanted("PUSH:")) // AI_ENGINE_BOOKKEEPING_20261108: no name copy for an unused line
                        LogAction("PUSH:%s - %f (%s)", actionNode->getName().c_str(), k, pushType);
                    if (ai->GetBot() && (QuestLevelingDiag::IsFocusBot(ai->GetBot()->GetGUIDLow()) ||
                            drt_req_diag::Watched(ai->GetBot())) && // DRT_REQ_DIAG_20261127 (TEMP): collection only
                        strcmp(pushType, "trigger") == 0 &&
                        actionNode->getName().find("request") == 0 &&
                        actionNode->getName().find("travel target") != std::string::npos)
                        travelPickCandidates.emplace_back(actionNode->getName(), k);
                    if (duplicate)
                        queue.Merge(actionNode->getName(), k, event);
                    else
                        queue.Push(new ActionBasket(actionNode, k, skipPrerequisites, event));
                    pushed = true;
                }
                else
                {
                    if (!duplicate)
                        delete actionNode;
                }

                delete nextAction;
            }
            else
                break;
        }
        delete[] actions;
    }
    return pushed;
}

ActionResult Engine::ExecuteAction(const std::string& name, Event& event)
{
    ActionResult actionResult = ACTION_RESULT_UNKNOWN;
    ActionNode* actionNode = CreateActionNode(name);
    if (actionNode)
    {
        auto pmo1 = sPerformanceMonitor.start(PERF_MON_ACTION, name, ai);
        Action* action = InitializeAction(actionNode);
        if (action)
        {
            auto pmo2 = sPerformanceMonitor.start(PERF_MON_ACTION, "isUseful", ai);
            BgAi::Scope bgActionUseful(BgAi::Cat::Action); // AI_BATCH_PROFILE_20261105
            bool isUseful = action->isUseful();
            pmo2.reset();
            
            if (isUseful)
            {
                auto pmo3 = sPerformanceMonitor.start(PERF_MON_ACTION, "isPossible", ai);
                BgAi::Scope bgActionPossible(BgAi::Cat::Action); // AI_BATCH_PROFILE_20261105
                bool isPossible = action->isPossible();
                pmo3.reset();

                if (isPossible)
                {
                    action->MakeVerbose(event.getOwner() != nullptr);
                    auto pmo4 = sPerformanceMonitor.start(PERF_MON_ACTION, "Execute", ai);
                    BgAi::Scope bgActionExec(BgAi::Cat::Action); // AI_BATCH_PROFILE_20261105
                    bool executionResult = ListenAndExecute(action, event);
                    pmo4.reset();

                    MultiplyAndPush(action->getContinuers(), 0.0f, false, event, "default");
                    actionResult = executionResult ? ACTION_RESULT_OK : ACTION_RESULT_FAILED;
                }
                else
                {
                    actionResult = ACTION_RESULT_IMPOSSIBLE;
                }
            }
            else
            {
                actionResult = ACTION_RESULT_USELESS;
            }
        }
        delete actionNode;
    }

    return actionResult;
}

bool Engine::CanExecuteAction(const std::string& name, bool isUseful, bool isPossible)
{
    bool result = true;
    ActionNode* actionNode = CreateActionNode(name);
    if (actionNode)
    {
        Action* action = InitializeAction(actionNode);
        if (action)
        {
            if (isUseful)
            {
                result &= action->isUseful();
            }

            if (isPossible)
            {
                result &= action->isPossible();
            }
        }

        delete actionNode;
    }

    return result;
}

void Engine::addStrategy(const std::string& name)
{
    uint64 const tokenBefore = StrategySetToken();

    // The second argument means "rebuild now", and initMode means the opposite
    // - hold rebuilds back until the bulk change is done - so passing one as
    // the other had it exactly backwards. Neither removal needs its own
    // rebuild: they belong to this add, which rebuilds once at the end.
    removeStrategy(name, false);

    Strategy* strategy = aiObjectContext->GetStrategy(name);
    if (strategy)
    {
        std::set<std::string> siblings = aiObjectContext->GetSiblingStrategy(name);
        for (std::set<std::string>::iterator i = siblings.begin(); i != siblings.end(); i++)
        {
            removeStrategy(*i, false);
        }

        LogAction("S:+%s", strategy->getName().c_str());
        if (strategies.insert(std::make_pair(strategy->getName(), strategy)).second)
        {
            strategiesHash ^= StrategyNameHash(strategy->getName());
            strategyTypeMask.fetch_or(strategy->GetType(), std::memory_order_relaxed);
            InvalidateActionNodeLookups();
        }
        strategy->OnStrategyAdded(state);
    }

    // Init() empties the action queue, so only pay it when the strategy set
    // actually moved. Re-adding a strategy the engine already carries used to
    // wipe the queue for nothing.
    if (!initMode && StrategySetToken() != tokenBefore)
    {
        Init();
    }
}

void Engine::addStrategies(std::string first, ...)
{
	addStrategy(first);

	va_list vl;
	va_start(vl, first);

	const char* cur;
	do
	{
		cur = va_arg(vl, const char*);
		if (cur)
			addStrategy(cur);
	}
	while (cur);

	va_end(vl);
}

bool Engine::removeStrategy(const std::string& name, bool init)
{
    std::map<std::string, Strategy*>::iterator i = strategies.find(name);
    if (i == strategies.end())
        return false;

    LogAction("S:-%s", name.c_str());

    // DETACH FIRST, notify second. OnStrategyRemoved is allowed to change the
    // strategy set - RpgStrategy's removes "rpg bg" - and that invalidates the
    // iterator we are holding. The old order then read i->first and erased a
    // node that no longer existed, which tears the tree apart on rebalance
    // (SIGABRT in std::_Rb_tree_rebalance_for_erase, reached through
    // ChangeStrategy from inside OnStrategyRemoved).
    //
    // Notifying afterwards also matches what the name promises: by the time a
    // strategy hears it was removed, it is removed. The map holds raw pointers
    // and does not own the strategies (removeAllStrategies only clear()s), so
    // the pointer stays good across the erase.
    Strategy* const removed = i->second;
    strategiesHash ^= StrategyNameHash(i->first);
    strategies.erase(i);
    // Multiple strategies can contribute the same type bits.
    int remainingTypes = STRATEGY_TYPE_GENERIC;
    for (auto const& entry : strategies)
        remainingTypes |= entry.second->GetType();
    strategyTypeMask.store(remainingTypes, std::memory_order_relaxed);
    InvalidateActionNodeLookups();

    if (removed)
        removed->OnStrategyRemoved(state);

    if (init)
    {
        Init();
    }
    
    return true;
}

void Engine::removeAllStrategies()
{
    strategies.clear();
    strategiesHash = 0;
    strategyTypeMask.store(STRATEGY_TYPE_GENERIC, std::memory_order_relaxed);
    InvalidateActionNodeLookups();
    Init();
}

void Engine::toggleStrategy(const std::string& name)
{
    if (!removeStrategy(name, !initMode))
        addStrategy(name);
}

bool Engine::HasStrategy(const std::string& name)
{
    return strategies.find(name) != strategies.end();
}

Strategy* Engine::GetStrategy(const std::string& name) const
{
    auto i = strategies.find(name);
    if (i != strategies.end())
    {
        return i->second;
    }

    return nullptr;
}

void Engine::ProcessTriggers(bool minimal)
{
    for (std::list<TriggerNode*>::iterator i = triggers.begin(); i != triggers.end(); i++)
    {
        TriggerNode* node = *i;
        if (!node)
            continue;

        Trigger* trigger = node->getTrigger();
        if (!trigger)
        {
            trigger = aiObjectContext->GetTrigger(node->getName());
            node->setTrigger(trigger);
        }
        if (!trigger)
            continue;

        if (testMode || trigger->IsAlreadyTriggered() || trigger->needCheck())
        {
            if (minimal && node->getFirstRelevance() < 100)
                continue;
            auto pmo = sPerformanceMonitor.startLazy(PERF_MON_TRIGGER, [trigger] { return trigger->getName(); }, ai); // AI_ENGINE_BOOKKEEPING_20261108
            BgAi::Scope bgTrigger(BgAi::Cat::Trigger); // AI_BATCH_PROFILE_20261105
            // AI_ENGINE_COST_DIAG_20261108: check + handler push, classified
            // after the execution against the relevance that ran.
            bool diagKnown = false;
            float const diagMaxRelevance = ai::engine_cost_diag::Current() ? NodeMaxHandlerRelevance(node, diagKnown) : 0.f;
            ai::engine_cost_diag::TriggerCheck diagTrigger(diagMaxRelevance, diagKnown);
            Event event = trigger->Check();

#ifdef PLAYERBOT_ELUNA
            // used by eluna    
            if (Eluna* e = ai->GetBot()->GetEluna())
                e->OnTriggerCheck(ai, trigger->getName(), !event ? false : true);
#endif

            if (!event)
                continue;

            diagTrigger.Fired(); // AI_ENGINE_COST_DIAG_20261108
            if (event.getPacket().GetOpcode() == SMSG_LOOT_RESPONSE)
                GoLootLockDiag::Packet("trigger_fired", ai->GetBot()->GetObjectGuid(), event.getPacket());
            MultiplyAndPush(node->getHandlers(), 0.0f, false, event, "trigger");
            if (LogLineWanted("T:")) // AI_ENGINE_BOOKKEEPING_20261108: no name copy for an unused line
                LogAction("T:%s", trigger->getName().c_str());
        }
    }

    for (std::list<TriggerNode*>::iterator i = triggers.begin(); i != triggers.end(); i++)
    {
        Trigger* trigger = (*i)->getTrigger();
        if (trigger) trigger->Reset();
    }
}

void Engine::PushDefaultActions()
{
    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        Strategy* strategy = i->second;
        MultiplyAndPush(strategy->getDefaultActions(state), 0.0f, false, Event(), "default");
    }
}

std::string Engine::ListStrategies()
{   
    std::string s;
    if (strategies.empty())
        return s;

    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        s.append(i->first);
        s.append(", ");
    }
    return s.substr(0, s.length() - 2);
}

std::list<std::string_view> Engine::GetStrategies()
{
    std::list<std::string_view> result;
    for (const auto& strategy : strategies)
    {
        result.push_back(strategy.first);
    }
    return result;
}

void Engine::PushAgain(ActionNode* actionNode, float relevance, const Event& event)
{
    NextAction** nextAction = new NextAction*[2];
    nextAction[0] = new NextAction(actionNode->getName(), relevance);
    nextAction[1] = NULL;
    MultiplyAndPush(nextAction, relevance, true, event, "again");
    delete actionNode;
}

bool Engine::ContainsStrategy(StrategyType type)
{
    return FindPreferredStrategyType(type, STRATEGY_TYPE_GENERIC) != STRATEGY_TYPE_GENERIC;
}

StrategyType Engine::FindPreferredStrategyType(StrategyType preferred, StrategyType fallback)
{
    ai::party_search_diag::Timer timing(ai::party_search_diag::EngineContains);
    int const types = strategyTypeMask.load(std::memory_order_relaxed);
    if (types & preferred)
        return preferred;
    if (types & fallback)
        return fallback;
    return STRATEGY_TYPE_GENERIC;
}

Action* Engine::InitializeAction(ActionNode* actionNode)
{
    Action* action = actionNode->getAction();
    if (!action)
    {
        action = aiObjectContext->GetAction(actionNode->getName());
        actionNode->setAction(action);
    }

    if (action)
    {
        action->SetReaction(false);
    }

    return action;
}

bool Engine::ListenAndExecute(Action* action, Event& event)
{
    auto* const phase0 = PlayerbotPhase0::current;
    if (phase0)
        phase0->Attempt();
    ai::value_memo::OnExecute(); // AI_ENGINE_VALUE_MEMO_20261108: game state may change from here
    bool actionExecuted = false;
    Action* prevExecutedAction = lastExecutedAction;
    if (actionExecutionListeners.Before(action, event))
    {
        ai->SetLastEvent(event);
        actionExecuted = actionExecutionListeners.AllowExecution(action, event) ? action->Execute(event) : true;
        if (actionExecuted)
        {
            ai->SetActionDuration(action);
            lastExecutedAction = action;
        }
    }

    if (sPlayerbotAIConfig.partyStallTrace)
        ai::botdiag::PartyStallNoteAction(ai, action, actionExecuted);

    std::string lastActionName = prevExecutedAction ? prevExecutedAction->getName() : "";
    if (sPlayerbotAIConfig.CanLogAction(ai, action->getName(), true, lastActionName))
    {
        std::ostringstream out;
        out << "do: ";
        out << action->getName();
        if (actionExecuted)
            out << " 1 (";
        else
            out << " 0 (";

        out << std::fixed << std::setprecision(2);
        out << action->getRelevance() << ")";

        if(!event.getSource().empty())
            out << " [" << event.getSource() << "]";

        if (actionExecuted)
        {
            const uint32 actionDuration = action->GetDuration();
            if (actionDuration > 0)
            {
                out << " (duration: " << ((float)actionDuration / static_cast<float>(IN_MILLISECONDS)) << "s)";
            }
        }

        if (ai->GetMaster())
        {
            ai->TellPlayerNoFacing(ai->GetMaster(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);
        }
        else
        {
            ai->GetBot()->Say(out.str(), (ai->GetBot()->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
        }
    }

    if (ai->HasStrategy("debug threat", BotState::BOT_STATE_NON_COMBAT))
    {
        std::ostringstream out;
        AiObjectContext* context = ai->GetAiObjectContext();

        float deltaThreat = LOG_AI_VALUE(float, "my threat::current target")->GetDelta(5.0f);

        float currentThreat = AI_VALUE2(float, "my threat", "current target");
        float tankThreat = AI_VALUE2(float, "tank threat", "current target");
        float relThreat = AI_VALUE2(uint8, "threat", "current target");

        out << "threat: " << int32(currentThreat)<< "+" << int32(deltaThreat) << " / " << int32(tankThreat) << " ||| " << relThreat;

        ai->TellPlayerNoFacing(ai->GetMaster(), out);
    }

    actionExecuted = actionExecutionListeners.OverrideResult(action, actionExecuted, event);
    actionExecutionListeners.After(action, actionExecuted, event);
    if (phase0 && actionExecuted)
        phase0->Success();
    return actionExecuted;
}

// AI_ENGINE_BOOKKEEPING_20261108: decided from the format prefix, before any
// formatting. "A:" lines always (GetLastAction -> LiveExporter's last "A:.. - OK",
// the "action" command, the behavior trace). Every other line (PUSH, T, tick,
// S, multiplier, ...) only when something reads it: EngineFullActionTrace
// (restores the old full lastAction trace), test mode, or the detail server
// log / per-bot action log for a bot that passes LogInGroupOnly.
bool Engine::LogLineWanted(const char* format)
{
    if (format[0] == 'A' && format[1] == ':')
        return true; // fast path, same answer as LineWanted
    ai::engine_bookkeeping::LineContext c;
    c.fullTrace = sPlayerbotAIConfig.engineFullActionTrace;
    c.testMode = testMode;
    c.logInGroupOnly = sPlayerbotAIConfig.logInGroupOnly;
    Player* const bot = ai->GetBot();
    c.inGroup = bot && bot->GetGroup();
    c.actionLog = sPlayerbotAIConfig.enableActionLog;
    c.detailLog = sLog.HasLogLevelOrHigher(LOG_LVL_DETAIL);
    return ai::engine_bookkeeping::LineWanted(format, c);
}

void Engine::LogAction(const char* format, ...)
{
    ai::engine_cost_diag::SampleTimer diagTimer; // AI_ENGINE_COST_DIAG_20261108
    if (!LogLineWanted(format)) // AI_ENGINE_BOOKKEEPING_20261108: nothing would read it
    {
        if (ai::engine_cost_diag::Current())
            ai::engine_cost_diag::OnLog(false, diagTimer.Ns(), diagTimer.on);
        return;
    }
    struct DiagLogEnd // records on every return path below
    {
        Engine* engine; ai::engine_cost_diag::SampleTimer const& timer; char const* buf;
        ~DiagLogEnd() { if (ai::engine_cost_diag::Current()) ai::engine_cost_diag::OnLog(engine->LogLineNeeded(buf), timer.Ns(), timer.on); }
    };
    char buf[1024];

    va_list ap;
    va_start(ap, format);
    vsprintf(buf, format, ap);
    va_end(ap);
    DiagLogEnd diagLogEnd{ this, diagTimer, buf };
    if (sPlayerbotAIConfig.behaviorTrace && buf[0] == 'A' && buf[1] == ':' && !strstr(buf, "USELESS"))
        ai::botdiag::TraceBehavior(ai, "action", buf);
    // AI_ENGINE_BOOKKEEPING_20261108: the full trace keeps every line with the
    // old trim (now in place, identical result, no copies); the compact trace
    // keeps the "A:" lines - the only ones GetLastAction's readers use.
    if (sPlayerbotAIConfig.engineFullActionTrace)
    {
        lastAction += "|";
        lastAction += buf;
        ai::engine_bookkeeping::TrimLastAction(lastAction);
    }
    else if (buf[0] == 'A' && buf[1] == ':')
    {
        lastAction += "|";
        lastAction += buf;
        ai::engine_bookkeeping::TrimCompact(lastAction);
    }

    if (testMode)
    {
        FILE* file = fopen("test.log", "a");
        fprintf(file, "%s",buf);
        fprintf(file, "\n");
        fclose(file);
    }
    else
    {
        Player* bot = ai->GetBot();
        if (sPlayerbotAIConfig.logInGroupOnly && !bot->GetGroup())
            return;

        sLog.outDetail( "%s %s", bot->GetName(), buf);

        // BotActionLog tee: every PUSH/A/Tick line also lands in the bot's
        // per-bot file under logs/bots/ when AiPlayerbot.EnableActionLog=1.
        // Tag heuristic extracts the first colon-prefix from `buf` so the
        // per-bot log gets useful tags (PUSH / A / T / etc.) instead of
        // a single "ACTION".
        const char* tag = "ENGINE";
        if (strncmp(buf, "PUSH:", 5) == 0)             tag = "PUSH";
        else if (strncmp(buf, "A:", 2) == 0)           tag = "ACTION";
        else if (strncmp(buf, "T:", 2) == 0)           tag = "TRIGGER_REASON";
        else if (strncmp(buf, "--- AI Tick", 11) == 0) tag = "TICK";
        else if (strncmp(buf, "no actions", 10) == 0)  tag = "NO_ACTION";
        ai::botdiag::BotActionLog::Write(ai, tag, "%s", buf);
    }
}

// AI_ENGINE_COST_DIAG_20261108: would any consumer have used this line?
// "A:" lines feed GetLastAction (LiveExporter, "action" command) and the
// behavior trace; every other line only matters for test mode, the per-bot
// action log or the detail server log (bots outside a group excluded when
// LogInGroupOnly). Diagnostics only: LogAction itself is unchanged.
bool Engine::LogLineNeeded(char const* buf)
{
    if (buf[0] == 'A' && buf[1] == ':')
        return true;
    if (testMode)
        return true;
    Player* const bot = ai->GetBot();
    if (sPlayerbotAIConfig.logInGroupOnly && (!bot || !bot->GetGroup()))
        return false;
    return sPlayerbotAIConfig.enableActionLog || sLog.HasLogLevelOrHigher(LOG_LVL_DETAIL);
}

void Engine::ChangeStrategy(const std::string& names)
{
    std::vector<std::string> splitted = split(names, ',');

    // Each entry would otherwise rebuild every strategy's triggers, although
    // only the set left at the end matters. Hold the rebuilds back for the
    // whole list and do one afterwards - the same thing
    // PlayerbotAI::ResetStrategies does around its bulk change.
    uint64 const tokenBefore = StrategySetToken();

    bool const wasInitMode = initMode;
    initMode = true;

    for (std::vector<std::string>::iterator i = splitted.begin(); i != splitted.end(); i++)
    {
        const char* name = i->c_str();
        switch (name[0])
        {
            case '+':
            {
                addStrategy(name+1);
                break;
            }
            case '-':
            {
                removeStrategy(name+1, false);
                break;
            }
            case '~':
            {
                toggleStrategy(name+1);
                break;
            }
        }
    }

    initMode = wasInitMode;

    // Caller is in a bulk change of its own - it will rebuild when it is done.
    //
    // The set-token guard is what keeps a no-op change cheap; it is no longer
    // what keeps a real one safe - Reset() now defers while DoNextAction owns
    // the queue. Before both, Init() -> Reset() drained `queue` outright, so a
    // ChangeStrategy issued from inside an action's Execute() destroyed every
    // basket DoNextAction had not popped yet and the walk exited on a null
    // Peek(). BGTactics
    // fires exactly that: `ai->ChangeStrategy("-buff", BOT_STATE_NON_COMBAT)`
    // (BattleGroundTactics.cpp:2716-2718) on every tick of a battleground in
    // progress, whether or not "buff" is still attached. In WSG that ran on the
    // relevance-70 `bg check flag` action and killed the rest of the tick, so
    // `bg move to objective` at relevance 1.0 was queued 23,908 times and
    // popped none.
    if (!initMode && StrategySetToken() != tokenBefore)
        Init();
}

void Engine::PrintStrategies(Player* requester, const std::string& engineType)
{
    std::string engineStrategies = engineType;
    engineStrategies.append(" Strategies: ");
    engineStrategies.append(ListStrategies());
    ai->TellPlayer(requester, engineStrategies, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, true);
}

void Engine::LogValues()
{
    if (testMode)
        return;

    Player* bot = ai->GetBot();
    if (sPlayerbotAIConfig.logInGroupOnly && !bot->GetGroup())
        return;

    std::string text = ai->GetAiObjectContext()->FormatValues();
    sLog.outDebug( "Values for %s: %s", bot->GetName(), text.c_str());
}
