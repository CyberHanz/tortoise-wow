#pragma once
// AI_ENGINE_COST_DIAG_20261108: phase-1 diagnostics of the generic engine cost
// (claude/ai-generic-engine-cost-analysis-20261108.md). Measures only; it never
// changes which action runs, when the AI runs, or any value.
//
//  (1) bookkeeping : LogAction calls and how many no consumer needs; pushes,
//                    CreateActionNode calls (strategies scanned, fallback new),
//                    queue duplicates dropped; sampled time of both.
//  (2) values      : value recalculations before the first Execute of one
//                    DoNextAction, and how many recalculated the same value
//                    instance again (duplicates), with their time and names.
//  (3) triggers    : trigger checks whose best handler relevance was below the
//                    relevance of the action that finally ran ("lost").
//
// Off unless AiPlayerbot.EngineCostDiag = 1. Off-path cost: one thread-local
// pointer test per hook. On: counters in a thread-local block, one steady
// clock read per execution, timing sampled 1 in kSample. Each thread merges
// into a global block every kThreadFlushMs; the first thread past the window
// prints it to perf.log and resets it. No per-bot lines.
//
// Population per Engine (TESTBOT = organic create-bot account, RNDBOT =
// random bot, OTHER = the rest), mode bg/fg = inside a profiled idle batch
// (BgAi::Current(), needs AiPlayerbot.AiBatchProfileEnabled = 1) or not.

#include "BgAiMeasure.h"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace ai
{
namespace engine_cost_diag
{
    enum Pop : uint8_t { PopTestbot = 0, PopRndbot, PopOther, PopCount };
    enum Mode : uint8_t { ModeFg = 0, ModeBg, ModeCount };

    constexpr unsigned kSample = 8;           // time 1 in 8 of each hot event
    constexpr unsigned kSeenCap = 1024;       // per-execution value set (power of 2)
    constexpr unsigned kTrigCap = 1024;       // trigger checks recorded per execution
    constexpr unsigned kDupSlots = 48;        // names of duplicated values
    constexpr uint64_t kThreadFlushNs = 10ull * 1000000000ull;
    constexpr uint64_t kWindowNs = 60ull * 1000000000ull;

    inline char const* PopName(unsigned p) { return p == PopTestbot ? "testbot" : p == PopRndbot ? "rndbot" : "other"; }
    inline char const* ModeName(unsigned m) { return m == ModeBg ? "bg" : "fg"; }

    struct Counters
    {
        uint64_t execs = 0, executed = 0;
        uint64_t execsMinimal = 0, minimalSpinIters = 0;
        uint64_t logCalls = 0, logUnneeded = 0, logSampledN = 0, logSampledNs = 0;
        uint64_t pushes = 0, nodeCreates = 0, nodeScans = 0, nodeFallbackNew = 0, nodeSampledN = 0, nodeSampledNs = 0;
        uint64_t queueMerged = 0;
        uint64_t valueCalcsPre = 0, valueDupsPre = 0, valueDupNs = 0, valueSeenFull = 0;
        uint64_t trigChecks = 0, trigFired = 0, trigLost = 0, trigNoWinner = 0, trigUnknown = 0, trigOverflow = 0;
        uint64_t trigSampledN = 0, trigSampledNs = 0, trigLostSampledN = 0, trigLostSampledNs = 0;

        void Add(Counters const& o)
        {
            uint64_t* d = &execs;
            uint64_t const* s = &o.execs;
            for (unsigned i = 0; i < sizeof(Counters) / sizeof(uint64_t); ++i)
                d[i] += s[i];
        }
        bool Empty() const { return !execs && !logCalls && !valueCalcsPre; }
    };
    static_assert(sizeof(Counters) % sizeof(uint64_t) == 0, "Counters must be uint64_t fields only");

    struct Block
    {
        Counters c[PopCount][ModeCount];
        BgAi::NameSlot dup[kDupSlots];
        void Add(Block const& o)
        {
            for (unsigned p = 0; p < PopCount; ++p)
                for (unsigned m = 0; m < ModeCount; ++m)
                    c[p][m].Add(o.c[p][m]);
            for (unsigned i = 0; i < kDupSlots; ++i)
                if (o.dup[i].used)
                    BgAi::AddNameNs(dup, kDupSlots, o.dup[i].name, o.dup[i].wall_ns, o.dup[i].n);
        }
        void Reset() { *this = Block(); }
    };

    inline std::atomic<bool>& EnabledFlag() { static std::atomic<bool> on{false}; return on; }
    inline bool IsEnabled() { return EnabledFlag().load(std::memory_order_relaxed); }
    inline void SetEnabled(bool on) { EnabledFlag().store(on, std::memory_order_relaxed); }

    // One execution being measured on this thread (nullptr = not measuring).
    struct Exec
    {
        Counters* c = nullptr;
        bool preExec = true;           // before the first Execute of this DoNextAction
        bool executed = false;
        float winnerRelevance = 0.f;
        uint32_t epoch = 0;
        uint32_t trigBase = 0;         // first slot in the thread buffer (nesting)
        uint32_t nTrig = 0;
        struct TrigRec { float maxRel; uint32_t ns; uint8_t known; uint8_t sampled; };
        Exec* prev = nullptr;
    };

    struct ThreadState
    {
        Block block;
        Exec* cur = nullptr;
        uint32_t epoch = 0;
        uint32_t sampleTick = 0;
        uint64_t nextFlushNs = 0;
        void const* seenKey[kSeenCap] = {};
        uint32_t seenEpoch[kSeenCap] = {};
        Exec::TrigRec trig[kTrigCap] = {};
    };

    inline ThreadState& Tls() { static thread_local ThreadState s; return s; }
    inline Exec* Current() { return Tls().cur; }
    inline bool Sample() { return (++Tls().sampleTick % kSample) == 0; }

    struct Global
    {
        std::mutex mutex;
        Block block;
        uint64_t windowStartNs = 0;
    };
    inline Global& Shared() { static Global g; return g; }

    // Prints one line per population x mode with data and one duplicate-name
    // line. 'out' is the perf.log writer (kept out of this header so the unit
    // test needs no server code).
    using OutFn = void (*)(char const* line);
    void PrintWindow(Block const& b, uint64_t windowNs, OutFn out);

    inline void FlushThread(uint64_t now, OutFn out)
    {
        ThreadState& t = Tls();
        t.nextFlushNs = now + kThreadFlushNs;
        Global& g = Shared();
        Block ready;
        uint64_t windowNs = 0;
        {
            std::lock_guard<std::mutex> lock(g.mutex);
            if (!g.windowStartNs)
                g.windowStartNs = now;
            g.block.Add(t.block);
            if (now - g.windowStartNs >= kWindowNs)
            {
                ready = g.block;
                windowNs = now - g.windowStartNs;
                g.block.Reset();
                g.windowStartNs = now;
            }
        }
        t.block.Reset();
        if (windowNs && out)
            PrintWindow(ready, windowNs, out);
    }

    // RAII around one DoNextAction. Records the winner; on exit classifies the
    // recorded trigger checks and, at most every kThreadFlushNs, merges.
    class ExecScope
    {
    public:
        ExecScope(uint8_t pop, OutFn out, bool minimal = false) : out(out)
        {
            if (!IsEnabled())
                return;
            ThreadState& t = Tls();
            unsigned const mode = BgAi::Current() ? ModeBg : ModeFg;
            unsigned const p = pop < PopCount ? unsigned(pop) : unsigned(PopOther);
            exec.c = &t.block.c[p][mode];
            exec.epoch = ++t.epoch ? t.epoch : ++t.epoch; // 0 = empty slot
            exec.prev = t.cur;
            exec.trigBase = t.cur ? t.cur->trigBase + t.cur->nTrig : 0; // nested: after the outer records
            t.cur = &exec;
            ++exec.c->execs;
            exec.c->execsMinimal += minimal;
            active = true;
        }
        ~ExecScope()
        {
            if (!active)
                return;
            ThreadState& t = Tls();
            Counters& c = *exec.c;
            if (exec.executed)
                ++c.executed;
            for (uint32_t i = 0; i < exec.nTrig; ++i)
            {
                Exec::TrigRec const& r = t.trig[exec.trigBase + i];
                if (!exec.executed) { ++c.trigNoWinner; continue; }
                if (!r.known) { ++c.trigUnknown; continue; }
                if (r.maxRel < exec.winnerRelevance)
                {
                    ++c.trigLost;
                    if (r.sampled) { ++c.trigLostSampledN; c.trigLostSampledNs += r.ns; }
                }
            }
            t.cur = exec.prev;
            uint64_t const now = BgAi::SteadyNs();
            if (!t.cur && now >= t.nextFlushNs)
                FlushThread(now, out);
        }
        void Executed(float relevance)
        {
            if (!active || exec.executed)
                return;
            exec.executed = true;
            exec.winnerRelevance = relevance;
        }
        void MinimalSpin(int iterations, int limit)
        {
            // The current iteration already ran. The old continue admitted
            // iterations up to and including limit via ++iterations <= limit.
            if (active && iterations < limit)
                exec.c->minimalSpinIters += uint64_t(int64_t(limit) - iterations);
        }
        ExecScope(ExecScope const&) = delete;
        ExecScope& operator=(ExecScope const&) = delete;
    private:
        Exec exec;
        OutFn out;
        bool active = false;
    };

    // Called right before ListenAndExecute: later value calculations are no
    // longer "before the first Execute".
    inline void BeforeExecute() { if (Exec* e = Current()) e->preExec = false; }

    // (1) bookkeeping ------------------------------------------------------
    // Only called while measuring: LogAction is the consumer-needed check.
    inline void OnLog(bool needed, uint64_t ns, bool sampled)
    {
        Exec* e = Current();
        if (!e) return;
        ++e->c->logCalls;
        if (!needed) ++e->c->logUnneeded;
        if (sampled) { ++e->c->logSampledN; e->c->logSampledNs += ns; }
    }
    inline void OnPush() { if (Exec* e = Current()) ++e->c->pushes; }
    inline void OnNodeCreate(uint32_t strategiesScanned, bool fallbackNew, uint64_t ns, bool sampled)
    {
        Exec* e = Current();
        if (!e) return;
        ++e->c->nodeCreates;
        e->c->nodeScans += strategiesScanned;
        if (fallbackNew) ++e->c->nodeFallbackNew;
        if (sampled) { ++e->c->nodeSampledN; e->c->nodeSampledNs += ns; }
    }
    inline void OnQueueMerged() { if (Exec* e = Current()) ++e->c->queueMerged; }

    // Sampled timer used by LogAction / CreateActionNode / trigger checks.
    struct SampleTimer
    {
        SampleTimer() : on(Current() != nullptr && Sample()), start(on ? BgAi::SteadyNs() : 0) {}
        uint64_t Ns() const { return on ? BgAi::SteadyNs() - start : 0; }
        bool on;
        uint64_t start;
    };

    // (2) values -----------------------------------------------------------
    // true = this value instance was already calculated in this execution
    // before the first Execute. The set is per thread, stamped per execution.
    inline bool SeenBefore(void const* key)
    {
        ThreadState& t = Tls();
        uint32_t const ep = t.cur->epoch;
        uintptr_t h = reinterpret_cast<uintptr_t>(key);
        h ^= h >> 17; h *= 0x9E3779B97F4A7C15ull; h ^= h >> 29;
        for (unsigned probe = 0; probe < 16; ++probe)
        {
            unsigned const i = unsigned(h + probe) & (kSeenCap - 1);
            if (t.seenEpoch[i] != ep)
            {
                t.seenEpoch[i] = ep;
                t.seenKey[i] = key;
                return false;
            }
            if (t.seenKey[i] == key)
                return true;
        }
        ++t.cur->c->valueSeenFull; // table crowded: counted as not-duplicate
        return false;
    }

    // RAII around Calculate() in the value Get() paths. Obj needs getName().
    template<class Obj>
    class ValueCalc
    {
    public:
        explicit ValueCalc(Obj* obj) : obj(obj)
        {
            Exec* e = Current();
            if (!e || !e->preExec)
                return;
            ++e->c->valueCalcsPre;
            if (!SeenBefore(obj))
                return;
            dup = true;
            start = BgAi::SteadyNs();
        }
        ~ValueCalc()
        {
            if (!dup)
                return;
            Exec* e = Current();
            if (!e)
                return;
            uint64_t const ns = BgAi::SteadyNs() - start;
            ++e->c->valueDupsPre;
            e->c->valueDupNs += ns;
            BgAi::AddNameNs(Tls().block.dup, kDupSlots, obj->getName().c_str(), ns, 1);
        }
        ValueCalc(ValueCalc const&) = delete;
        ValueCalc& operator=(ValueCalc const&) = delete;
    private:
        Obj* obj;
        uint64_t start = 0;
        bool dup = false;
    };

    // (3) triggers ---------------------------------------------------------
    // maxRelevance: best relevance among the node's own handlers; known=false
    // when it has none (dynamic handlers are not inspected: never "lost").
    class TriggerCheck
    {
    public:
        TriggerCheck(float maxRelevance, bool known) : timer()
        {
            Exec* e = Current();
            if (!e) return;
            ThreadState& t = Tls();
            ++e->c->trigChecks;
            if (e->trigBase + e->nTrig >= kTrigCap) { ++e->c->trigOverflow; return; }
            rec = &t.trig[e->trigBase + e->nTrig++];
            rec->maxRel = maxRelevance;
            rec->known = known ? 1 : 0;
            rec->sampled = timer.on ? 1 : 0;
            rec->ns = 0;
        }
        void Fired() { if (Exec* e = Current()) ++e->c->trigFired; }
        ~TriggerCheck()
        {
            if (!rec || !timer.on)
                return;
            uint64_t const ns = timer.Ns();
            rec->ns = uint32_t(ns > 0xffffffffull ? 0xffffffffull : ns);
            if (Exec* e = Current()) { ++e->c->trigSampledN; e->c->trigSampledNs += ns; }
        }
        TriggerCheck(TriggerCheck const&) = delete;
        TriggerCheck& operator=(TriggerCheck const&) = delete;
    private:
        SampleTimer timer;
        Exec::TrigRec* rec = nullptr;
    };
}
}

// Inline so the unit test links without the module.
#include <cstdio>
inline void ai::engine_cost_diag::PrintWindow(Block const& b, uint64_t windowNs, OutFn out)
{
    auto est = [](uint64_t sampledNs, uint64_t sampledN, uint64_t total) -> unsigned long long
        { return sampledN ? (unsigned long long)(double(sampledNs) / double(sampledN) * double(total) / 1000.0) : 0ull; };
    char line[1024];
    for (unsigned p = 0; p < PopCount; ++p)
        for (unsigned m = 0; m < ModeCount; ++m)
        {
            Counters const& c = b.c[p][m];
            if (c.Empty())
                continue;
            std::snprintf(line, sizeof(line),
                "AI_ENGINE_COST_DIAG pop=%s mode=%s window_ms=%llu execs=%llu executed=%llu "
                "log_calls=%llu log_unneeded=%llu log_est_us=%llu "
                "pushes=%llu node_creates=%llu node_scans=%llu node_fallback_new=%llu node_est_us=%llu queue_merged=%llu "
                "val_calc_pre=%llu val_dup_pre=%llu val_dup_us=%llu val_seen_full=%llu "
                "trig_checks=%llu trig_fired=%llu trig_lost=%llu trig_no_winner=%llu trig_unknown=%llu trig_overflow=%llu "
                "trig_est_us=%llu trig_lost_est_us=%llu execs_minimal=%llu minimal_spin_iters=%llu",
                PopName(p), ModeName(m), (unsigned long long)(windowNs / 1000000ull),
                (unsigned long long)c.execs, (unsigned long long)c.executed,
                (unsigned long long)c.logCalls, (unsigned long long)c.logUnneeded, est(c.logSampledNs, c.logSampledN, c.logCalls),
                (unsigned long long)c.pushes, (unsigned long long)c.nodeCreates, (unsigned long long)c.nodeScans,
                (unsigned long long)c.nodeFallbackNew, est(c.nodeSampledNs, c.nodeSampledN, c.nodeCreates),
                (unsigned long long)c.queueMerged,
                (unsigned long long)c.valueCalcsPre, (unsigned long long)c.valueDupsPre,
                (unsigned long long)(c.valueDupNs / 1000ull), (unsigned long long)c.valueSeenFull,
                (unsigned long long)c.trigChecks, (unsigned long long)c.trigFired, (unsigned long long)c.trigLost,
                (unsigned long long)c.trigNoWinner, (unsigned long long)c.trigUnknown, (unsigned long long)c.trigOverflow,
                est(c.trigSampledNs, c.trigSampledN, c.trigChecks),
                est(c.trigLostSampledNs, c.trigLostSampledN, c.trigLost),
                (unsigned long long)c.execsMinimal, (unsigned long long)c.minimalSpinIters);
            out(line);
        }
    // Duplicate-value names (all populations), highest wasted time first.
    BgAi::NameSlot top[BgAi::kTopN] = {};
    unsigned filled = 0;
    {
        BgAi::NameSlot tmp[kDupSlots];
        unsigned m = 0;
        for (unsigned i = 0; i < kDupSlots; ++i)
            if (b.dup[i].used) tmp[m++] = b.dup[i];
        for (unsigned t = 0; t < BgAi::kTopN && t < m; ++t)
        {
            unsigned best = t;
            for (unsigned i = t + 1; i < m; ++i)
                if (tmp[i].wall_ns > tmp[best].wall_ns) best = i;
            BgAi::NameSlot sw = tmp[t]; tmp[t] = tmp[best]; tmp[best] = sw;
            top[filled++] = tmp[t];
        }
    }
    if (!filled)
        return;
    int pos = std::snprintf(line, sizeof(line), "AI_ENGINE_COST_DIAG_DUP window_ms=%llu top=%u",
        (unsigned long long)(windowNs / 1000000ull), filled);
    for (unsigned i = 0; i < filled && pos > 0 && pos < int(sizeof(line)); ++i)
        pos += std::snprintf(line + pos, sizeof(line) - size_t(pos), " |%u:%s us=%llu n=%llu", i + 1, top[i].name,
            (unsigned long long)(top[i].wall_ns / 1000ull), (unsigned long long)top[i].n);
    out(line);
}
