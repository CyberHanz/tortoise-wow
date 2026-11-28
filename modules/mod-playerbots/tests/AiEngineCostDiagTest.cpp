// AI_ENGINE_COST_DIAG_20261108: counters of src/playerbot/AiEngineCostDiag.h.
//   g++ -std=c++17 -O2 -Wall -Wextra -I<mod-playerbots>/src -I<repo>/src/shared tests/AiEngineCostDiagTest.cpp -pthread
#include "playerbot/AiEngineCostDiag.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using namespace ai::engine_cost_diag;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

struct FakeValue
{
    std::string name;
    std::string getName() { return name; }
};

static std::vector<std::string> g_lines;
static void Capture(char const* line) { g_lines.emplace_back(line); }

static void Calc(FakeValue& v) { ValueCalc<FakeValue> d(&v); }

static Counters const& C(unsigned pop, unsigned mode = ModeFg) { return Tls().block.c[pop][mode]; }

static void TestDisabled()
{
    SetEnabled(false);
    FakeValue v{ "x" };
    {
        ExecScope e(PopTestbot, &Capture, true);
        CHECK(Current() == nullptr);
        Calc(v); Calc(v);
        OnLog(false, 0, false); OnPush(); OnNodeCreate(3, false, 0, false); OnQueueMerged();
        TriggerCheck t(1.f, true);
        e.Executed(5.f);
        e.MinimalSpin(1, 5);
    }
    CHECK(C(PopTestbot).Empty() && C(PopTestbot).pushes == 0 && C(PopTestbot).trigChecks == 0 &&
          C(PopTestbot).execsMinimal == 0 && C(PopTestbot).minimalSpinIters == 0);
}

static void TestValuesAndTriggers()
{
    SetEnabled(true);
    Tls().block.Reset();
    Tls().nextFlushNs = ~0ull; // no flush during this test
    FakeValue a{ "inventory items" }, b{ "item usage" };
    {
        ExecScope e(PopTestbot, &Capture);
        CHECK(Current() != nullptr);
        Calc(a); Calc(b); Calc(a); Calc(a);   // a twice again -> 2 duplicates
        { TriggerCheck t(3.f, true); }        // lost if winner > 3
        { TriggerCheck t(5.5f, true); t.Fired(); } // equal to winner: not lost
        { TriggerCheck t(10.f, true); }       // above winner
        { TriggerCheck t(0.f, false); }       // no own handlers: unknown
        OnPush(); OnPush(); OnNodeCreate(4, false, 100, true); OnNodeCreate(9, true, 0, false); OnQueueMerged();
        OnLog(true, 50, true); OnLog(false, 0, false); OnLog(false, 0, false);
        BeforeExecute();
        Calc(a);                              // after the first Execute: not counted
        e.Executed(5.5f);
        e.Executed(100.f);                    // only the first winner counts
    }
    Counters const& c = C(PopTestbot);
    CHECK(c.execs == 1 && c.executed == 1);
    CHECK(c.valueCalcsPre == 4 && c.valueDupsPre == 2);
    CHECK(c.trigChecks == 4 && c.trigFired == 1 && c.trigLost == 1 && c.trigUnknown == 1 && c.trigNoWinner == 0);
    CHECK(c.pushes == 2 && c.nodeCreates == 2 && c.nodeScans == 13 && c.nodeFallbackNew == 1 && c.queueMerged == 1);
    CHECK(c.nodeSampledN == 1 && c.nodeSampledNs == 100);
    CHECK(c.logCalls == 3 && c.logUnneeded == 2 && c.logSampledN == 1 && c.logSampledNs == 50);
    bool found = false;
    for (auto const& s : Tls().block.dup)
        if (s.used && std::string(s.name) == "inventory items") { found = s.n == 2; }
    CHECK(found);

    // A new execution starts with an empty value set; no winner -> no "lost".
    {
        ExecScope e(PopRndbot, &Capture);
        Calc(a);
        { TriggerCheck t(1.f, true); }
    }
    CHECK(C(PopRndbot).valueDupsPre == 0 && C(PopRndbot).trigNoWinner == 1 && C(PopRndbot).trigLost == 0);
    CHECK(Current() == nullptr);
}

static void TestNested()
{
    Tls().block.Reset();
    Tls().nextFlushNs = ~0ull;
    {
        ExecScope outer(PopTestbot, &Capture);
        { TriggerCheck t(1.f, true); }
        { TriggerCheck t(2.f, true); }
        {
            ExecScope inner(PopRndbot, &Capture); // e.g. an action drives another engine
            { TriggerCheck t(50.f, true); }
            inner.Executed(60.f);
        }
        CHECK(Current() != nullptr);
        outer.Executed(1.5f);
    }
    CHECK(C(PopRndbot).trigLost == 1);            // 50 < 60
    CHECK(C(PopTestbot).trigLost == 1);           // 1 < 1.5, 2 not: outer records kept
    CHECK(C(PopTestbot).trigChecks == 2);
}

static void TestManyValues()
{
    Tls().block.Reset();
    Tls().nextFlushNs = ~0ull;
    std::vector<FakeValue> vals(3000);
    for (size_t i = 0; i < vals.size(); ++i) vals[i].name = "v" + std::to_string(i % 50);
    {
        ExecScope e(PopOther, &Capture);
        for (auto& v : vals) Calc(v);
        for (size_t i = 0; i < 100; ++i) Calc(vals[i]);
    }
    Counters const& c = C(PopOther);
    CHECK(c.valueCalcsPre == 3100);
    CHECK(c.valueDupsPre <= 100);                  // a crowded table can only under-count
    CHECK(c.valueDupsPre + c.valueSeenFull >= 1);
    std::printf("  3000 distinct values in one execution: %llu table-full, %llu of 100 repeats seen\n",
        (unsigned long long)c.valueSeenFull, (unsigned long long)c.valueDupsPre);
}

static void TestFlushAndPrint()
{
    Global& g = Shared();
    { std::lock_guard<std::mutex> l(g.mutex); g.block.Reset(); g.windowStartNs = 0; }
    Tls().block.Reset();
    g_lines.clear();
    FakeValue a{ "friendly unit without aura" };
    {
        ExecScope e(PopTestbot, &Capture, true);
        e.MinimalSpin(2, 5);
        e.MinimalSpin(5, 5);
        Calc(a); Calc(a);
        { TriggerCheck t(1.f, true); }
        e.Executed(5.f);
    }
    FlushThread(1000, &Capture);                       // opens the window
    Tls().nextFlushNs = ~0ull;                         // keep the clock fake from here
    CHECK(g_lines.empty());
    { ExecScope e(PopRndbot, &Capture); OnPush(); }
    FlushThread(1000 + kWindowNs, &Capture);           // window over: printed and reset
    bool tb = false, rb = false, dup = false;
    for (auto const& l : g_lines)
    {
        if (l.find("AI_ENGINE_COST_DIAG pop=testbot mode=fg") == 0 && l.find("val_dup_pre=1") != std::string::npos &&
            l.find("trig_lost=1") != std::string::npos &&
            l.find("execs_minimal=1 minimal_spin_iters=3") != std::string::npos) tb = true;
        if (l.find("AI_ENGINE_COST_DIAG pop=rndbot mode=fg") == 0 && l.find("pushes=1") != std::string::npos) rb = true;
        if (l.find("AI_ENGINE_COST_DIAG_DUP") == 0 && l.find("friendly unit without aura") != std::string::npos) dup = true;
    }
    CHECK(tb && rb && dup);
    CHECK(g_lines.size() == 3 && g_lines[0].find("window_ms=60000 ") != std::string::npos);
    CHECK(Shared().block.c[PopTestbot][ModeFg].Empty());
    for (auto const& l : g_lines) std::printf("  %s\n", l.c_str());
}

static void TestThreads()
{
    Global& g = Shared();
    { std::lock_guard<std::mutex> l(g.mutex); g.block.Reset(); g.windowStartNs = 0; }
    std::vector<std::thread> th;
    for (int t = 0; t < 4; ++t)
        th.emplace_back([] {
            FakeValue v{ "attackers" };
            for (int i = 0; i < 20000; ++i)
            {
                ExecScope e(PopRndbot, nullptr);
                Calc(v); Calc(v);
                { TriggerCheck x(1.f, true); }
                e.Executed(2.f);
            }
            FlushThread(BgAi::SteadyNs(), nullptr);
        });
    for (auto& t : th) t.join();
    std::lock_guard<std::mutex> l(g.mutex);
    Counters const& c = g.block.c[PopRndbot][ModeFg];
    CHECK(c.execs == 80000 && c.valueDupsPre == 80000 && c.trigLost == 80000);
}

static void Bench()
{
    FakeValue v{ "x" };
    int const N = 2000000;
    SetEnabled(false);
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) { ExecScope e(PopRndbot, nullptr); Calc(v); TriggerCheck t(1.f, true); }
    auto t1 = std::chrono::steady_clock::now();
    SetEnabled(true);
    Tls().nextFlushNs = ~0ull;
    for (int i = 0; i < N; ++i) { ExecScope e(PopRndbot, nullptr); Calc(v); Calc(v); TriggerCheck t(1.f, true); }
    auto t2 = std::chrono::steady_clock::now();
    std::printf("  overhead per (execution + 1 value + 1 trigger): off %.1f ns, on %.1f ns (incl. 1 duplicate timed)\n",
        std::chrono::duration<double, std::nano>(t1 - t0).count() / N, std::chrono::duration<double, std::nano>(t2 - t1).count() / N);
    // Per-hook cost while measuring, inside one execution.
    ExecScope e(PopRndbot, nullptr);
    std::vector<FakeValue> vals(200);
    auto t3 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) { if ((i % 200) == 0) Tls().cur->epoch++; Calc(vals[i % 200]); }
    auto t4 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) { if (Tls().cur->nTrig >= 900) Tls().cur->nTrig = 0; TriggerCheck t(1.f, true); }
    auto t5 = std::chrono::steady_clock::now();
    std::printf("  per value calc (no duplicate) %.1f ns, per trigger check %.1f ns\n",
        std::chrono::duration<double, std::nano>(t4 - t3).count() / N, std::chrono::duration<double, std::nano>(t5 - t4).count() / N);
    SetEnabled(false);
}

int main()
{
    TestDisabled();
    TestValuesAndTriggers();
    TestNested();
    TestManyValues();
    TestFlushAndPrint();
    TestThreads();
    Bench();
    std::printf("AiEngineCostDiagTest: %s (%d checks)\n", g_fail ? "FAIL" : "ALL PASS", g_checks);
    return g_fail ? 1 : 0;
}
