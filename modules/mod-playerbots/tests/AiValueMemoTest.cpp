// AI_ENGINE_VALUE_MEMO_20261108: src/playerbot/AiValueMemo.h with the exact
// Get()/Set()/Reset() hooks of strategy/Value.h (CalculatedValue), compared
// with the old always-recalculate behaviour.
//   g++ -std=c++17 -O2 -Wall -Wextra -I<mod-playerbots>/src tests/AiValueMemoTest.cpp
#include "playerbot/AiValueMemo.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <random>
#include <string>
#include <vector>

using namespace ai;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

// "Game state": an inventory count per item id; only "Execute" changes it.
static std::vector<int> g_inventory(16, 0);
static long g_calcs = 0;

// Copy of CalculatedValue<T>::Get/Set/Reset with the memo hooks (Value.h).
struct Value
{
    int checkInterval = 1;
    time_t lastCheckTime = 0;
    int value = 0;
    int item = 0;          // qualifier
    bool optIn = true;     // MemoizeWithinExecution()
    bool useMemo = true;   // false = the old code path

    int Calculate() { ++g_calcs; return g_inventory[item] * 10 + item; }
    bool MemoizeWithinExecution() { return optIn; }

    int Get(time_t now)
    {
        if (!lastCheckTime || (checkInterval < 2 && (now - lastCheckTime > 0.1)) || now - lastCheckTime >= checkInterval / 2)
        {
            if (useMemo && lastCheckTime && checkInterval < 2 && value_memo::Hit(this))
            {
                lastCheckTime = now;
                return value;
            }
            lastCheckTime = now;
            value = Calculate();
            if (useMemo && checkInterval < 2 && value_memo::Active() && MemoizeWithinExecution())
                value_memo::Mark(this);
        }
        return value;
    }
    void Set(int v) { value = v; if (useMemo) value_memo::Forget(this); }
    void Reset() { lastCheckTime = 0; if (useMemo) value_memo::Forget(this); }
};

static void TestQualifiers()
{
    using value_memo::PureInventoryQualifier;
    CHECK(PureInventoryQualifier("food") && PureInventoryQualifier("drink") && PureInventoryQualifier("conjured water"));
    CHECK(PureInventoryQualifier("mana potion") && PureInventoryQualifier("6948") && PureInventoryQualifier("ammo"));
    CHECK(PureInventoryQualifier("") && PureInventoryQualifier("usage") && PureInventoryQualifier("user"));
    CHECK(!PureInventoryQualifier("usage 5") && !PureInventoryQualifier("usage 12"));
    CHECK(!PureInventoryQualifier("use") && !PureInventoryQualifier("tradeskill") && !PureInventoryQualifier("ah") && !PureInventoryQualifier("vendor"));
}

static void TestBasics()
{
    value_memo::SetEnabled(true);
    Value v; v.item = 3; g_inventory[3] = 2;
    time_t const now = 1000;
    { value_memo::Window w; v.Get(now); v.Get(now); v.Get(now); }
    long const first = g_calcs;
    CHECK(first == 1);                                          // once per window
    g_calcs = 0;
    { value_memo::Window w; v.Get(now); value_memo::OnExecute(); g_inventory[3] = 5; CHECK(v.Get(now) == 53); }
    CHECK(g_calcs == 2);                                        // execute ends the window
    g_calcs = 0;
    { value_memo::Window w; v.Get(now); v.Set(99); CHECK(v.Get(now) == 53); } // old: recalculation overwrote Set
    CHECK(g_calcs == 2);
    g_calcs = 0;
    { value_memo::Window w; v.Get(now); v.Reset(); v.Get(now); }
    CHECK(g_calcs == 2);
    g_calcs = 0;
    Value off = v; off.optIn = false;
    { value_memo::Window w; off.Get(now); off.Get(now); }
    CHECK(g_calcs == 2);                                        // not opted in
    g_calcs = 0;
    Value slow = v; slow.checkInterval = 5; slow.lastCheckTime = 0;
    { value_memo::Window w; slow.Get(now); slow.Get(now); }
    CHECK(g_calcs == 1);                                        // interval >= 2: own cache, memo unused
    g_calcs = 0;
    v.Get(now); v.Get(now);                                     // outside any window
    CHECK(g_calcs == 2);
    g_calcs = 0;
    value_memo::SetEnabled(false);
    { value_memo::Window w; v.Get(now); v.Get(now); }
    CHECK(g_calcs == 2);                                        // switched off
    value_memo::SetEnabled(true);
}

static void TestNested()
{
    Value a; a.item = 1; time_t const now = 2000;
    g_calcs = 0;
    {
        value_memo::Window outer;
        a.Get(now);
        { value_memo::Window inner; a.Get(now); }               // inner window: own epoch
        a.Get(now);                                             // outer continues, fresh epoch
        a.Get(now);                                             // ... and reuses again
    }
    CHECK(g_calcs == 3);
    g_calcs = 0;
    {
        value_memo::Window outer;
        a.Get(now);
        { value_memo::Window inner; a.Set(42); }                // Set inside the nested window
        int const r = a.Get(now);
        CHECK(r != 42 && g_calcs == 2);                         // recalculated, not the Set value
    }
    g_calcs = 0;
    {
        value_memo::Window outer;
        a.Get(now);
        { value_memo::Window inner; value_memo::OnExecute(); g_inventory[1] = 7; }
        CHECK(a.Get(now) == 71);                                // inner executed: outer marks dropped
    }
    CHECK(g_calcs == 2);
}

// Random operation sequences: memo and old path must return the same values.
static void TestEquivalence()
{
    std::mt19937 rng(1108);
    long memoCalcs = 0, oldCalcs = 0, gets = 0;
    for (int run = 0; run < 4000; ++run)
    {
        std::vector<Value> memo(12), old(12);
        for (int i = 0; i < 12; ++i)
        {
            memo[i].item = old[i].item = int(rng() % 16);
            memo[i].optIn = old[i].optIn = (rng() % 4) != 0;
            memo[i].checkInterval = old[i].checkInterval = (rng() % 6 == 0) ? 3 : 1;
            old[i].useMemo = false;
        }
        for (auto& c : g_inventory) c = int(rng() % 5);
        time_t now = 5000;
        int depth = 0;
        std::vector<value_memo::Window*> windows;
        for (int op = 0; op < 300; ++op)
        {
            unsigned const k = rng() % 100;
            int const i = int(rng() % 12);
            if (k < 55)
            {
                long c0 = g_calcs; int const a = memo[i].Get(now); memoCalcs += g_calcs - c0;
                c0 = g_calcs; int const b = old[i].Get(now); oldCalcs += g_calcs - c0;
                ++gets;
                if (a != b) { CHECK(a == b); return; }
            }
            else if (k < 62) { value_memo::OnExecute(); g_inventory[rng() % 16] += 1; }        // an action ran
            else if (k < 66) { int const v = int(rng() % 1000); memo[i].Set(v); old[i].Set(v); }
            else if (k < 70) { memo[i].Reset(); old[i].Reset(); }
            else if (k < 80 && depth < 3) { windows.push_back(new value_memo::Window()); ++depth; } // DoNextAction (nested)
            else if (k < 90 && depth > 0) { delete windows.back(); windows.pop_back(); --depth; }
            else if (k < 92) ++now;                                                          // next second
        }
        while (!windows.empty()) { delete windows.back(); windows.pop_back(); }
    }
    std::printf("  %ld gets identical; calculations %ld (old) -> %ld (memo)\n", gets, oldCalcs, memoCalcs);
    CHECK(memoCalcs < oldCalcs);
}

// A key never marked in the current window is never a hit (fresh epochs).
static void TestNoFalseHit()
{
    std::mt19937 rng(3);
    std::vector<char> pool(4096);
    long hits = 0;
    for (int w = 0; w < 200000; ++w)
    {
        value_memo::Window win;
        std::vector<void const*> marked;
        for (int j = 0; j < 8; ++j) { void const* k = &pool[rng() % pool.size()]; value_memo::Mark(k); marked.push_back(k); }
        for (int j = 0; j < 8; ++j)
        {
            void const* k = &pool[rng() % pool.size()];
            bool const isMarked = std::find(marked.begin(), marked.end(), k) != marked.end();
            bool const hit = value_memo::Hit(k);
            if (hit && !isMarked) { CHECK(false); return; }
            hits += hit;
        }
    }
    CHECK(true);
    std::printf("  200000 windows: no false hit (%ld true hits)\n", hits);
}

int main()
{
    TestQualifiers();
    TestBasics();
    TestNested();
    TestEquivalence();
    TestNoFalseHit();
    std::printf("AiValueMemoTest: %s (%d checks)\n", g_fail ? "FAIL" : "ALL PASS", g_checks);
    return g_fail ? 1 : 0;
}
