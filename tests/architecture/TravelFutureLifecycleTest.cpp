#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>
using uint32 = uint32_t;

using namespace std::chrono_literals;
using PartitionedTravelList = std::vector<int>;
using FutureDestinations = std::future<PartitionedTravelList>;
#include "TravelPending.inc"

void ResetFuture(FutureDestinations* stored)
{
#define AI_VALUE(type, name) stored
#include "TravelReset.inc"
#undef AI_VALUE
}

struct TravelMgr
{
    std::mutex getDestinationMutex;
    std::condition_variable getDestinationVar;
    unsigned availableDestinationWorkers = 5;
    void GetPartitionsLock(bool getLock = true);
} sTravelMgr;
#include "TravelPermit.inc"

void Search(bool fail, std::shared_future<void> release = {})
{
#include "TravelPermitScope.inc"
    if (release.valid()) release.wait();
    if (fail) throw std::runtime_error("search failure");
}

enum class TravelStatus { TRAVEL_STATUS_NONE, TRAVEL_STATUS_PREPARE, TRAVEL_STATUS_EXPIRED };
// Production names a status change only while this guard is alive, and only
// for a focus bot. SetStatus samples that thread-local reason.
namespace QuestLevelingDiag
{
    inline bool active = false;
    inline char const* source = "";
    inline char const* reason = "";
    struct Sample { bool active = false; char const* source = ""; char const* reason = ""; };
    inline Sample atStatus;
    inline bool IsFocusBot(uint32 guid) { return guid == 970 || guid == 2190; }
    class TravelStatusReason
    {
    public:
        TravelStatusReason(bool on, char const* src, char const* why, char const* = nullptr)
            : m_active(on), m_prevActive(active), m_prevSource(source), m_prevReason(reason)
        {
            if (!m_active)
                return;
            active = true;
            source = src;
            reason = why;
        }
        ~TravelStatusReason()
        {
            if (!m_active)
                return;
            active = m_prevActive;
            source = m_prevSource;
            reason = m_prevReason;
        }
        TravelStatusReason(TravelStatusReason const&) = delete;
        TravelStatusReason& operator=(TravelStatusReason const&) = delete;
    private:
        bool m_active;
        bool m_prevActive;
        char const* m_prevSource;
        char const* m_prevReason;
    };
}
struct Target
{
    TravelStatus status = TravelStatus::TRAVEL_STATUS_PREPARE;
    TravelStatus GetStatus() const { return status; }
    void SetStatus(TravelStatus value)
    {
        status = value;
        QuestLevelingDiag::atStatus = {QuestLevelingDiag::active, QuestLevelingDiag::source, QuestLevelingDiag::reason};
    }
};
struct Context { int cleared = 0; void ClearValues(const char*) { ++cleared; } };
struct Bot { unsigned guid = 123; unsigned GetGUIDLow() { return guid; } };
struct BotAi { int id = 7; };
BotAi botAi;
BotAi* ai = &botAi;
struct { bool llmBehaviorEnabled = false; } sPlayerbotAIConfig;
struct LlmBehaviorDirector
{
    int takes = 0;
    BotAi* last = nullptr;
    uint32 quest = 0;
    uint32 TakePlannedQuest(BotAi* botAI) { ++takes; last = botAI; return quest; }
} sLlmBehaviorDirector;
uint32 consumedPlan = 0xffffffffu;
struct Log
{
    int errors = 0;
    void outError(const char*, unsigned, const char*) { ++errors; }
} sLog;
bool Consume(FutureDestinations* futureDestinations, Target* travelTarget, Context* context, Bot* bot)
{
#include "TravelResult.inc"
    consumedPlan = plannedQuest;
    return true;
}
enum class DangerEscapeResult { Deferred, NotApplicable };
DangerEscapeResult MovementUnstuck(Target* target, FutureDestinations* futureDestinations)
{
#define AI_VALUE(type, name) futureDestinations
#include "TravelUnstuckSearch.inc"
#undef AI_VALUE
    return DangerEscapeResult::NotApplicable;
}
void Require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

int main()
{
    FutureDestinations empty;
    Require(!IsTravelSearchPending(empty), "invalid future is not pending");
    ResetFuture(&empty);

    // Actual std::async ownership: the old reset blocks here. Keep the producer
    // releasable even on failure so the regression reports instead of hanging.
    std::promise<void> producerRelease;
    auto release = producerRelease.get_future().share();
    auto future = std::async(std::launch::async, [release] {
        release.wait();
        return PartitionedTravelList{7};
    });
    Require(IsTravelSearchPending(future), "pending producer must reject replacement");
    auto reset = std::async(std::launch::async, [&future] { ResetFuture(&future); });
    const bool resetNonBlocking = reset.wait_for(200ms) == std::future_status::ready;
    producerRelease.set_value();
    reset.get();
    Require(resetNonBlocking, "reset joined unfinished search");
    future.wait();
    Require(!IsTravelSearchPending(future), "completed producer must allow replacement");
    ResetFuture(&future);
    Require(!future.valid(), "completed stale result must be discarded");

    // An exceptional worker must not permanently consume one of the five slots.
    for (unsigned i = 0; i != 12; ++i)
    {
        try { Search(true); } catch (const std::runtime_error&) {}
        Require(sTravelMgr.availableDestinationWorkers == 5, "exception leaked permit");
    }
    Search(false);
    Require(sTravelMgr.availableDestinationWorkers == 5, "success leaked permit");
    for (unsigned i = 0; i != 5; ++i) sTravelMgr.GetPartitionsLock();
    std::promise<void> attempted;
    auto sixth = std::async(std::launch::async, [&attempted] {
        attempted.set_value();
        Search(false);
    });
    attempted.get_future().wait();
    const bool limited = sixth.wait_for(100ms) == std::future_status::timeout;
    sTravelMgr.GetPartitionsLock(false);
    const bool resumed = sixth.wait_for(2s) == std::future_status::ready;
    for (unsigned i = 0; i != 4; ++i) sTravelMgr.GetPartitionsLock(false);
    sixth.get();
    Require(limited && resumed, "native concurrency limit/wakeup changed");
    Require(sTravelMgr.availableDestinationWorkers == 5, "wake cycle leaked permit");

    Target target;
    Context context;
    Bot bot;
    auto failed = std::async(std::launch::async, []() -> PartitionedTravelList {
        Search(true);
        return {};
    });
    failed.wait();
    Require(!Consume(&failed, &target, &context, &bot), "failed result accepted");
    Require(!failed.valid() && target.status == TravelStatus::TRAVEL_STATUS_NONE &&
        context.cleared == 1 && sLog.errors == 1, "failed result not consumed/logged/reset");
    Require(consumedPlan == 0xffffffffu && sLlmBehaviorDirector.takes == 0, "failed search consulted the planner");
    Require(!QuestLevelingDiag::atStatus.active && !QuestLevelingDiag::active,
        "non-focus failure armed or leaked a status reason");
    auto good = std::async(std::launch::async, [] { return PartitionedTravelList{9}; });
    good.wait();
    Require(Consume(&good, &target, &context, &bot), "successful retry rejected");
    Require(sLog.errors == 1, "successful retry logged failure");
    Require(target.status == TravelStatus::TRAVEL_STATUS_NONE, "consumed search left PREPARE");
    Require(consumedPlan == 0 && sLlmBehaviorDirector.takes == 0, "disabled LLM planner was consulted");
    Require(!QuestLevelingDiag::atStatus.active && !QuestLevelingDiag::active,
        "non-focus consume armed or leaked a status reason");
    Require(!QuestLevelingDiag::IsFocusBot(123) && QuestLevelingDiag::IsFocusBot(970) &&
        QuestLevelingDiag::IsFocusBot(2190), "focus-bot predicate drifted");

    bot.guid = 970;
    consumedPlan = 0xffffffffu;
    auto focusFailed = std::async(std::launch::async, []() -> PartitionedTravelList {
        Search(true);
        return {};
    });
    focusFailed.wait();
    Require(!Consume(&focusFailed, &target, &context, &bot), "focus-bot failure accepted");
    Require(QuestLevelingDiag::atStatus.active &&
        std::strcmp(QuestLevelingDiag::atStatus.reason, "search_failed") == 0 &&
        std::strcmp(QuestLevelingDiag::atStatus.source, "choose_travel_target") == 0,
        "focus-bot failure did not name search_failed while clearing status");
    Require(!QuestLevelingDiag::active, "focus-bot failure leaked the status reason");
    Require(sLog.errors == 2 && context.cleared == 2 && target.status == TravelStatus::TRAVEL_STATUS_NONE,
        "focus-bot failure skipped log or reset");
    Require(consumedPlan == 0xffffffffu && sLlmBehaviorDirector.takes == 0,
        "focus-bot failure reached the planner");

    bot.guid = 2190;
    sPlayerbotAIConfig.llmBehaviorEnabled = true;
    sLlmBehaviorDirector.quest = 4242;
    target.status = TravelStatus::TRAVEL_STATUS_PREPARE;
    auto planned = std::async(std::launch::async, [] { return PartitionedTravelList{}; });
    planned.wait();
    Require(Consume(&planned, &target, &context, &bot), "planned consume rejected");
    Require(sLlmBehaviorDirector.takes == 1 && sLlmBehaviorDirector.last == ai && consumedPlan == 4242,
        "enabled planner did not yield the bot's planned quest");
    Require(QuestLevelingDiag::atStatus.active &&
        std::strcmp(QuestLevelingDiag::atStatus.reason, "search_consumed") == 0 &&
        std::strcmp(QuestLevelingDiag::atStatus.source, "choose_travel_target") == 0,
        "focus-bot consume did not name search_consumed while clearing status");
    Require(!QuestLevelingDiag::active, "focus-bot consume leaked the status reason");
    Require(sLog.errors == 2 && target.status == TravelStatus::TRAVEL_STATUS_NONE,
        "planned consume logged a failure or left PREPARE");

    sPlayerbotAIConfig.llmBehaviorEnabled = false;
    auto plain = std::async(std::launch::async, [] { return PartitionedTravelList{1}; });
    plain.wait();
    Require(Consume(&plain, &target, &context, &bot), "consume after disabling the planner rejected");
    Require(sLlmBehaviorDirector.takes == 1 && consumedPlan == 0, "disabled planner still ran");

    // Automatic movement recovery must not invalidate the native search,
    // including a result that became ready before the chooser gets its turn.
    std::promise<void> unstuckRelease;
    auto unstuckWait = unstuckRelease.get_future().share();
    auto searching = std::async(std::launch::async, [unstuckWait] {
        unstuckWait.wait();
        return PartitionedTravelList{42};
    });
    target.status = TravelStatus::TRAVEL_STATUS_PREPARE;
    bool preserved = true;
    for (unsigned tick = 0; tick != 120; ++tick)
        preserved = preserved && MovementUnstuck(&target, &searching) == DangerEscapeResult::Deferred;
    // Always release before asserting, so a failed test cannot hang on async destruction.
    unstuckRelease.set_value();
    searching.wait();
    Require(preserved && searching.valid(), "movement recovery reset a pending search");
    Require(MovementUnstuck(&target, &searching) == DangerEscapeResult::Deferred,
        "movement recovery discarded a ready PREPARE result");
    Require(Consume(&searching, &target, &context, &bot) && !searching.valid(),
        "preserved result could not be consumed by the native chooser");
    Require(MovementUnstuck(&target, &searching) == DangerEscapeResult::NotApplicable,
        "ordinary recovery blocked after search consumption");

    std::promise<void> staleRelease;
    auto staleWait = staleRelease.get_future().share();
    auto stale = std::async(std::launch::async, [staleWait] {
        staleWait.wait();
        return PartitionedTravelList{};
    });
    target.status = TravelStatus::TRAVEL_STATUS_EXPIRED;
    bool const staleDeferred = MovementUnstuck(&target, &stale) == DangerEscapeResult::Deferred;
    staleRelease.set_value();
    stale.wait();
    Require(staleDeferred, "recovery loop reset an already invalidated pending worker");
    Require(MovementUnstuck(&target, &stale) == DangerEscapeResult::NotApplicable,
        "ready invalidated worker blocked native retry");
    ResetFuture(&stale);
    Require(!stale.valid(), "native reset failed to release ready stale work");
    std::cout << "Native travel reset, permit failure/wakeup and result retry checks passed\n";
    std::cout << "Travel consume diag, focus-bot reason and LLM planned-quest gate passed\n";
    std::cout << "Movement unstuck preserves pending/ready searches and permits stale-result retry\n";
}
