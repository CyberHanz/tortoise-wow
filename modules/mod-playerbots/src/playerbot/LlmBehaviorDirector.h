#pragma once

#include "LlmBehaviorProtocol.h"
#include "LlmBehaviorTransport.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class PlayerbotAI;
class Player;

namespace ai
{
    class PlayerTravelInfo;
}

// LLM behavior director (AiPlayerbot.LlmBehavior.*, default off).
//
// The native PlayerBot AI keeps executing everything. At meaningful moments
// (a travel target ended or keeps failing, a quest got completed, a level-up,
// nothing useful happened for a while, ...) a bot may ask an LLM what to focus
// on next. The answer is a small validated preference with a time to live.
// While it lives it only biases the existing travel target selection; when it
// expires, was never given, was invalid, or the endpoint is unavailable, the
// bias is simply absent and the bot behaves exactly as without this feature.
//
// Requests are limited three ways: one at a time and a minimum interval per
// bot, a minimum interval between any two requests of all bots together, and
// a bounded queue. A request that does not fit is skipped, not postponed: the
// bot stays native and its own interval starts anyway, so there is no retry
// pressure.
//
// Threading: a bot never waits. The request is built on the bot's own update,
// handed to a bounded queue and performed by a worker thread. The worker
// writes the outcome into a mailbox it shares with the bot and touches no
// game object. The bot picks the outcome up on a later update and applies it
// there, on its own thread, after checking again that it is still a
// machine-driven bot; if it is not, the outcome is dropped and nothing changes.

enum class LlmBehaviorResult : uint8_t
{
    OK,
    UNAVAILABLE,      // endpoint in backoff, nothing was sent
    TRANSPORT,        // connection failed, timeout, HTTP error
    INVALID_JSON,
    INVALID_CHOICE,
    STALE             // waited too long in the queue, not sent
};

const uint32_t LLM_MAX_OFFERED_QUESTS = 10;

struct LlmBehaviorOfferedQuest
{
    LlmPlanStep step;
    bool classQuest = false;
};

struct LlmBehaviorMailbox
{
    std::atomic<bool> done{ false };

    // Written by the worker before `done` is set, read by the bot after it
    // has seen `done`.
    LlmBehaviorResult result = LlmBehaviorResult::TRANSPORT;
    LlmBehaviorDecision decision;
    const char* detail = "";
};

// Per bot. A plain member of PlayerbotAI, only touched on that bot's update.
struct LlmBehaviorBotState
{
    // The preference currently applied to target selection.
    bool hasDecision = false;
    LlmBehaviorDecision decision;
    uint32_t decisionSinceMs = 0;
    uint32_t decisionTtlMs = 0;

    // Destination to skip for a while. Compared by address, never dereferenced.
    const void* avoidDestination = nullptr;
    uint32_t avoidSinceMs = 0;
    uint32_t avoidTtlMs = 0;

    // Request in flight (at most one).
    std::shared_ptr<LlmBehaviorMailbox> pending;
    uint32_t pendingSinceMs = 0;
    const void* pendingDestination = nullptr;
    bool pendingTargetFailing = false;

    // Pacing.
    bool requestedBefore = false;
    uint32_t lastRequestMs = 0;
    uint32_t cooldownMs = 0;
    uint32_t failureCount = 0;

    // Event detection: last observed values.
    bool evaluated = false;
    uint32_t lastEvalMs = 0;
    bool snapshotValid = false;
    uint32_t level = 0;
    uint32_t zone = 0;
    uint32_t groupSize = 0;
    uint32_t completeQuests = 0;
    uint32_t xp = 0;
    bool travelActive = false;
    const void* destination = nullptr;
    float x = 0.0f;
    float y = 0.0f;
    bool bagsFull = false;
    bool durabilityLow = false;
    bool alive = true;
    uint32_t lastProgressMs = 0;
    const void* failReportedDestination = nullptr;

    // Events seen but not yet turned into a request.
    uint32_t events = 0;
    uint32_t eventsSinceMs = 0;

    LlmBehaviorGoal recentGoals[2] = { LlmBehaviorGoal::NONE, LlmBehaviorGoal::NONE };

    // Quest ids (and, with the quest plan, their step kind) offered in the
    // request in flight or last sent. An answer may only use these.
    LlmBehaviorOfferedQuest offeredQuests[LLM_MAX_OFFERED_QUESTS];
    uint32_t offeredQuestCount = 0;
    bool offeredTurnInMode = false;

    // Quest plan (AiPlayerbot.LlmBehavior.QuestPlan.*). Lives as long as the
    // decision it came with. Each step is checked against the native rules
    // again whenever the quest travel asks for it.
    uint32_t plannedQuest = 0;        // quest of the plan step the last quest travel request searched first
    uint32_t questLogHash = 0;
    uint32_t mapId = 0;
    bool planExhausted = false;
};

class LlmBehaviorDirector
{
public:
    static LlmBehaviorDirector& Instance();

    ~LlmBehaviorDirector();

    // Once per bot update, only when AiPlayerbot.LlmBehavior.Enable is set.
    // Polls a request in flight (one atomic load); everything else runs at
    // most once per AiPlayerbot.LlmBehavior.EvalInterval. Never blocks.
    void Update(PlayerbotAI* botAI);

    // Bias queries for the native target selection. Each returns "no
    // preference" unless this bot holds a decision that has not expired and
    // the endpoint is currently available. A few member reads, no lock.
    LlmBehaviorGoal GetActiveGoal(PlayerbotAI* botAI);
    uint32_t GetPreferredQuest(PlayerbotAI* botAI);
    bool IsDestinationAvoided(PlayerbotAI* botAI, const void* destination);

    // Quest plan (AiPlayerbot.LlmBehavior.QuestPlan.Enable, default off).
    //
    // CheckQuestStep: is this step something the native quest travel would
    // do right now? Turn-in: in the log and CanRewardQuest. Objective:
    // incomplete and an objective destination that is possible and active.
    // Pickup: a class quest not yet taken, not red, CanTakeQuest and a free
    // log slot. All three also need a destination of that quest that the
    // native IsPossible/IsActive/level rules accept, on this map, inside the
    // native search radius. On success *distance is the straight-line
    // distance to the nearest such point. Bot thread only.
    static bool CheckQuestStep(PlayerbotAI* botAI, const ai::PlayerTravelInfo& info, const LlmPlanStep& step, float* distance = nullptr);

    // The first step of the live plan that CheckQuestStep accepts. Remembers
    // its quest for TakePlannedQuest. A live plan without any valid step is
    // dropped and reported as an event, so the bot asks for a new one.
    bool GetCurrentPlanStep(PlayerbotAI* botAI, const ai::PlayerTravelInfo& info, LlmPlanStep& step);

    // The quest of the plan step the last quest travel request searched
    // first, then forgotten. 0 when there was none.
    uint32_t TakePlannedQuest(PlayerbotAI* botAI);

private:
    LlmBehaviorDirector();
    LlmBehaviorDirector(const LlmBehaviorDirector&) = delete;
    LlmBehaviorDirector& operator=(const LlmBehaviorDirector&) = delete;

    // Value data only: no game-object pointers and no configuration reads
    // cross to the worker.
    struct Request
    {
        std::shared_ptr<LlmBehaviorMailbox> mailbox;
        LlmBehaviorTransport::Endpoint endpoint;
        LlmBehaviorTransport::Limits limits;
        std::string body;
        uint32_t maxQueueWaitMs = 0;
        uint32_t offeredGoals = 0;
        std::chrono::steady_clock::time_point queuedAt;
    };

    enum SkipReason : uint32_t
    {
        SKIP_QUEUE_FULL = 0,
        SKIP_RATE_LIMIT = 1,
        SKIP_REASON_COUNT
    };

    bool HasLiveDecision(LlmBehaviorBotState& state, uint32_t now) const;

    void ConsumeResult(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t now);
    uint32_t DetectEvents(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t now);
    void TryRequest(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t now);

    uint32_t OfferedGoals(PlayerbotAI* botAI);
    uint32_t ApplyPlan(PlayerbotAI* botAI, LlmBehaviorBotState& state, LlmBehaviorDecision& decision);   // returns the steps dropped
    std::string BuildStateJson(PlayerbotAI* botAI, LlmBehaviorBotState& state, uint32_t events, uint32_t offeredGoals);

    bool Enqueue(Request&& request);
    void WorkerLoop();
    void Process(Request& request);

    bool ClaimGlobalSlot();
    void CountSkip(SkipReason reason, uint32_t now);

private:
    static constexpr uint32_t MAX_WORKERS = 8;

    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::deque<Request> queue;
    std::vector<std::thread> workers;
    bool stopping = false;

    // Lock-free view of queue.size() so a bot can see "full" without locking.
    std::atomic<uint32_t> queuedCount{ 0 };

    // Global rate limit over all bots: steady-clock milliseconds of the last
    // request that was let through. Claimed with a compare-exchange.
    std::atomic<int64_t> lastGlobalRequestMs{ 0 };

    // Requests skipped (queue full, rate limit), reported in batches.
    std::atomic<uint32_t> skippedCount[SKIP_REASON_COUNT];
    std::atomic<uint32_t> lastSkipLogMs{ 0 };
};

#define sLlmBehaviorDirector LlmBehaviorDirector::Instance()
