#pragma once
// AI_ENGINE_VALUE_MEMO_20261108: reuse of an always-recalculated value inside
// one AI decision (claude/ai-generic-engine-cost-analysis-20261108.md, #2).
//
// A CalculatedValue with checkInterval < 2 recalculates on every Get(): its
// time test is always true (checkInterval / 2 == 0). Inside one DoNextAction,
// before the first action executes, only triggers, multipliers, isUseful and
// isPossible run; they read game state, they do not change it. A value that is
// a pure function of that state therefore returns the same result on every
// recalculation in that window, and the first result can be returned again.
//
// Only values that opt in (MemoizeWithinExecution(), audited as pure) are
// reused. The window ends - for every value on the thread - as soon as any
// action executes (Engine::ListenAndExecute) and at the end of DoNextAction;
// Set()/Reset() of a value drop it at once. Off: AiPlayerbot.EngineValueMemo = 0.
//
// State is per thread (bots of one map run on one thread at a time); nothing is
// stored in the value objects. A full table only means "not reused".

#include <atomic>
#include <cstdint>
#include <string>

namespace ai
{
namespace value_memo
{
    constexpr unsigned kCap = 1024;   // power of two
    constexpr unsigned kProbe = 16;

    inline std::atomic<bool>& EnabledFlag() { static std::atomic<bool> on{true}; return on; }
    inline bool IsEnabled() { return EnabledFlag().load(std::memory_order_relaxed); }
    inline void SetEnabled(bool on) { EnabledFlag().store(on, std::memory_order_relaxed); }

    struct State
    {
        bool active = false;
        uint64_t epoch = 0;           // stamp of the current window
        uint64_t decision = 0;        // survives OnExecute, closes when DoNextAction returns
        uint64_t counter = 0;         // every window/epoch value is used once
        uint64_t executions = 0;      // actions executed on this thread
        void const* key[kCap] = {};
        uint64_t stamp[kCap] = {};
        uint64_t hits = 0, marks = 0; // for tests
    };
    inline State& Tls() { static thread_local State s; return s; }
    inline bool Active() { return Tls().active; }
    // Zero denotes a closed window. Observers use the same epochs as memo hits.
    inline uint64_t ActiveEpoch() { return Tls().active ? Tls().epoch : 0; }
    inline uint64_t DecisionEpoch() { return Tls().decision; }
    inline uint64_t ExecutionSerial() { return Tls().executions; }

    inline unsigned Hash(void const* key)
    {
        uintptr_t h = reinterpret_cast<uintptr_t>(key);
        h ^= h >> 17; h *= 0x9E3779B97F4A7C15ull; h ^= h >> 29;
        return unsigned(h);
    }

    // true = recalculated earlier in this window: its stored result is current.
    inline bool Hit(void const* key)
    {
        State& s = Tls();
        if (!s.active)
            return false;
        unsigned const h = Hash(key);
        for (unsigned p = 0; p < kProbe; ++p)
        {
            unsigned const i = (h + p) & (kCap - 1);
            if (s.stamp[i] != s.epoch)
                return false;            // chain ends: not marked
            if (s.key[i] == key)
            {
                ++s.hits;
                return true;
            }
        }
        return false;
    }

    inline void Mark(void const* key)
    {
        State& s = Tls();
        if (!s.active)
            return;
        unsigned const h = Hash(key);
        for (unsigned p = 0; p < kProbe; ++p)
        {
            unsigned const i = (h + p) & (kCap - 1);
            if (s.stamp[i] != s.epoch || s.key[i] == key)
            {
                s.stamp[i] = s.epoch;
                s.key[i] = key;
                ++s.marks;
                return;
            }
        }
        // table crowded: simply not reused
    }

    // Set()/Reset() of a value: its stored result is no longer the calculated one.
    inline void Forget(void const* key)
    {
        State& s = Tls();
        if (!s.active)
            return;
        unsigned const h = Hash(key);
        for (unsigned p = 0; p < kProbe; ++p)
        {
            unsigned const i = (h + p) & (kCap - 1);
            if (s.stamp[i] != s.epoch)
                return;
            if (s.key[i] == key)
            {
                s.key[i] = nullptr;      // keeps the probe chain intact
                return;
            }
        }
    }

    // Any action execution on this thread ends the window for everything.
    inline void OnExecute()
    {
        State& s = Tls();
        ++s.executions;
        if (s.active)
        {
            s.active = false;
            s.epoch = ++s.counter;   // never reused: older marks can never match
        }
    }

    // RAII: the window of one DoNextAction. A nested DoNextAction gets its own
    // window. Afterwards the outer one continues only if nothing executed
    // meanwhile, and then with a fresh epoch: a Set() inside the nested window
    // could not drop the outer marks, so they are never reused.
    class Window
    {
    public:
        Window()
        {
            State& s = Tls();
            prevActive = s.active;
            hadDecision = s.decision != 0;
            startExecutions = s.executions;
            s.decision = ++s.counter;
            if (!IsEnabled())
            {
                s.active = false;
                return;
            }
            s.epoch = s.decision;
            s.active = true;
        }
        ~Window()
        {
            State& s = Tls();
            s.epoch = ++s.counter;       // never reused: no older mark can match
            s.decision = hadDecision ? s.epoch : 0;
            s.active = prevActive && s.executions == startExecutions && IsEnabled();
        }
        Window(Window const&) = delete;
        Window& operator=(Window const&) = delete;
    private:
        bool prevActive = false;
        bool hadDecision = false;
        uint64_t startExecutions = 0;
    };

    // InventoryParseItems (PlayerbotAI.cpp) is a pure inventory read except for
    // these qualifiers: they go through "item usage" (urand, SET_AI_VALUE2,
    // value Reset) or roll urand themselves ("vendor").
    inline bool PureInventoryQualifier(std::string const& q)
    {
        if (q.compare(0, 6, "usage ") == 0)
            return false;
        return q != "tradeskill" && q != "use" && q != "ah" && q != "vendor";
    }
}
}
