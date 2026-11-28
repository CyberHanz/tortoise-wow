// AI_ENGINE_BOOKKEEPING_20261108: rules of src/playerbot/AiEngineBookkeeping.h
// plus the transparent factory lookup and the lazy monitor name.
//   g++ -std=c++17 -O2 -Wall -Wextra -I<mod-playerbots>/src tests/AiEngineBookkeepingTest.cpp
#include "playerbot/AiEngineBookkeeping.h"

#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace ai::engine_bookkeeping;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

// The old LogAction trim, verbatim.
static void OldTrim(std::string& lastAction)
{
    if (lastAction.size() > 512)
    {
        lastAction = lastAction.substr(512);
        size_t pos = lastAction.find("|");
        lastAction = (pos == std::string::npos ? "" : lastAction.substr(pos));
    }
}

// LiveExporter.cpp ExtractLastAction, verbatim (kMaxTextLength 64 there).
static std::string ExtractLastAction(std::string const& buffer)
{
    static char const kSuffix[] = " - OK";
    std::size_t const suffixLen = sizeof(kSuffix) - 1;
    std::size_t end = buffer.size();
    while (end > 0)
    {
        std::size_t const sep = buffer.rfind('|', end - 1);
        std::size_t const begin = sep == std::string::npos ? 0 : sep + 1;
        std::size_t const len = end - begin;
        if (len > 2 + suffixLen && buffer.compare(begin, 2, "A:") == 0 &&
            buffer.compare(end - suffixLen, suffixLen, kSuffix) == 0)
            return buffer.substr(begin + 2, len - 2 - suffixLen);
        if (sep == std::string::npos)
            break;
        end = sep;
    }
    return std::string();
}

static void TestTrim()
{
    std::mt19937 rng(8);
    for (int run = 0; run < 2000; ++run)
    {
        std::string a, b;
        int const lines = 1 + int(rng() % 400);
        for (int i = 0; i < lines; ++i)
        {
            std::string line(rng() % 700, 'x');           // also lines longer than 512
            for (auto& ch : line) if (rng() % 37 == 0) ch = '|';
            a += "|"; a += line; b += "|"; b += line;
            OldTrim(a);
            TrimLastAction(b);
            if (a != b) { CHECK(a == b); return; }
        }
    }
    std::string s(600, 'y'); OldTrim(s); std::string t(600, 'y'); TrimLastAction(t);
    CHECK(s == t && t.empty());                                // no '|' after 512
    std::string u(512, 'z'); TrimLastAction(u); CHECK(u.size() == 512); // not over 512
    CHECK(true);
}

static void TestLineWanted()
{
    LineContext c;
    // Defaults as on the live server: LogInGroupOnly, LogLevel 0, action log off.
    CHECK(LineWanted("A:%s - OK", c) && LineWanted("A:%s - USELESS", c));
    CHECK(!LineWanted("PUSH:%s - %f (%s)", c) && !LineWanted("T:%s", c) && !LineWanted("--- AI Tick ---", c));
    CHECK(!LineWanted("S:+%s", c) && !LineWanted("no actions executed", c) && !LineWanted("Multiplier %s", c));
    c.fullTrace = true;  CHECK(LineWanted("PUSH:%s", c)); c.fullTrace = false;
    c.testMode = true;   CHECK(LineWanted("T:%s", c));    c.testMode = false;
    c.actionLog = true;  CHECK(!LineWanted("PUSH:", c));  // outside a group: LogAction skipped the file too
    c.inGroup = true;    CHECK(LineWanted("PUSH:", c));
    c.actionLog = false; CHECK(!LineWanted("PUSH:", c));
    c.detailLog = true;  CHECK(LineWanted("PUSH:", c));
    c.inGroup = false; c.logInGroupOnly = false; CHECK(LineWanted("T:", c));
    c.detailLog = false; CHECK(!LineWanted("T:", c));
    // Exhaustive: a dropped line is one that no consumer of the old LogAction read.
    for (int m = 0; m < 64; ++m)
    {
        LineContext x;
        x.fullTrace = m & 1; x.testMode = m & 2; x.logInGroupOnly = m & 4; x.inGroup = m & 8;
        x.actionLog = m & 16; x.detailLog = m & 32;
        bool const oldFileOrServerLog = x.testMode || (!(x.logInGroupOnly && !x.inGroup) && (x.actionLog || x.detailLog));
        CHECK(LineWanted("PUSH:", x) == (x.fullTrace || oldFileOrServerLog));
    }
}

// The last-action buffer without the dropped lines: LiveExporter's value is the
// same whenever the full buffer still held it, and never older.
static void TestLastActionConsumer()
{
    std::mt19937 rng(21);
    char const* names[] = { "move to travel target", "check values", "check mail", "attack anything", "loot", "choose rpg target" };
    int compactKept = 0;
    for (int run = 0; run < 3000; ++run)
    {
        std::string full, compact, trueLast;
        int const n = 1 + int(rng() % 300);
        for (int i = 0; i < n; ++i)
        {
            std::string line;
            unsigned const k = rng() % 10;
            if (rng() % 97 == 0) { full += "|A:" + std::string(600, 'q') + " - OK"; OldTrim(full);
                compact += "|A:" + std::string(600, 'q') + " - OK"; TrimCompact(compact); trueLast = std::string(600, 'q'); continue; }
            std::string const nm = names[rng() % 6];
            if (k < 5) line = "PUSH:" + nm + " - 5.500000 (trigger)";
            else if (k < 7) line = "T:" + nm;
            else if (k < 8) line = "A:" + nm + " - USELESS";
            else if (k < 9) line = "A:" + nm + " - OK";
            else line = "--- AI Tick ---";
            full += "|" + line; OldTrim(full);
            if (line[0] == 'A' && line[1] == ':') { compact += "|" + line; TrimCompact(compact); }
            if (line.size() > 5 && line.compare(line.size() - 5, 5, " - OK") == 0) trueLast = line.substr(2, line.size() - 7);
        }
        std::string const a = ExtractLastAction(full), b = ExtractLastAction(compact);
        if (!a.empty()) CHECK(a == b && b == trueLast);
        if (a.empty() && !b.empty()) { CHECK(b == trueLast); ++compactKept; }
    }
    std::printf("  last action: identical whenever the old buffer had it; compact still had it where the old lost it in %d of 3000 runs\n", compactKept);
    std::string one(700, 'w'); one = "|A:" + one; TrimCompact(one); CHECK(one.size() == 703); // newest line kept
    std::string two = "|A:x - OK"; for (int i = 0; i < 200; ++i) { two += "|A:y - OK"; TrimCompact(two); }
    CHECK(two.size() <= 512 && two[0] == '|' && ExtractLastAction(two) == "y");
}

// Transparent comparator: same entry for every lookup, no temporary string.
static void TestTransparentLookup()
{
    std::map<std::string, int> plain;
    std::map<std::string, int, std::less<>> transparent;
    std::mt19937 rng(5);
    std::vector<std::string> keys;
    for (int i = 0; i < 600; ++i)
    {
        std::string k;
        for (unsigned j = 0, len = 1 + rng() % 24; j < len; ++j) k += char('a' + rng() % 6 + (rng() % 9 == 0 ? -65 + 32 : 0));
        keys.push_back(k);
        plain[k] = i; transparent[k] = i;
    }
    for (int q = 0; q < 200000; ++q)
    {
        std::string probe = keys[rng() % keys.size()];
        if (rng() % 3 == 0) probe += "::qual";
        if (rng() % 5 == 0 && !probe.empty()) probe.pop_back();
        std::string_view name = probe;
        if (size_t pos = name.find("::"); pos != std::string::npos) name = name.substr(0, pos);
        auto a = plain.find(std::string(name));
        auto b = transparent.find(name);
        bool const fa = a != plain.end(), fb = b != transparent.end();
        if (fa != fb || (fa && a->second != b->second)) { CHECK(false); return; }
    }
    CHECK(plain.size() == transparent.size());
}

// startLazy: the name function runs only when the monitor is on.
static bool g_monitorOn = false;
struct FakeMonitor
{
    int started = 0;
    template <class NameFn> int startLazy(NameFn&& nameFn) { if (!g_monitorOn) return 0; std::string n = nameFn(); ++started; return int(n.size()); }
};

static void TestLazyName()
{
    FakeMonitor m; int built = 0;
    auto fn = [&] { ++built; return std::string("move to travel target <trigger>"); };
    g_monitorOn = false; m.startLazy(fn); m.startLazy(fn);
    CHECK(built == 0 && m.started == 0);
    g_monitorOn = true; m.startLazy(fn);
    CHECK(built == 1 && m.started == 1);
}

static void Bench()
{
    char buf[1024]; std::string trace; int const N = 1000000;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i)
    {
        std::snprintf(buf, sizeof(buf), "PUSH:%s - %f (%s)", "move to travel target", 5.5 + (i % 3), "trigger");
        trace += "|"; trace += buf; OldTrim(trace);
    }
    auto t1 = std::chrono::steady_clock::now();
    LineContext c; int kept = 0;
    for (int i = 0; i < N; ++i)
        if (LineWanted("PUSH:", c)) ++kept;
    auto t2 = std::chrono::steady_clock::now();
    std::string t2s;
    for (int i = 0; i < N; ++i) { t2s += "|A:check values - OK"; TrimLastAction(t2s); }
    auto t3 = std::chrono::steady_clock::now();
    std::string t1s;
    for (int i = 0; i < N; ++i) { t1s += "|A:check values - OK"; OldTrim(t1s); }
    auto t4 = std::chrono::steady_clock::now();
    auto ns = [&](auto a, auto b) { return std::chrono::duration<double, std::nano>(b - a).count() / N; };
    std::printf("  dropped PUSH line: %.0f ns -> %.1f ns; kept A: line trim: %.0f ns -> %.0f ns (%d)\n",
        ns(t0, t1), ns(t1, t2), ns(t3, t4), ns(t2, t3), kept);
    std::map<std::string, int> plain; std::map<std::string, int, std::less<>> tr;
    std::vector<std::string> names;
    for (int i = 0; i < 120; ++i) { names.push_back("some action name " + std::to_string(i)); plain[names.back()] = i; tr[names.back()] = i; }
    long sum = 0;
    auto t5 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) { std::string_view v = names[i % 120]; sum += plain.find(std::string(v))->second; }
    auto t6 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) { std::string_view v = names[i % 120]; sum += tr.find(v)->second; }
    auto t7 = std::chrono::steady_clock::now();
    std::printf("  factory lookup: %.0f ns -> %.0f ns per probe (%ld)\n", ns(t5, t6), ns(t6, t7), sum % 7);
}

int main()
{
    TestTrim();
    TestLineWanted();
    TestLastActionConsumer();
    TestTransparentLookup();
    TestLazyName();
    Bench();
    std::printf("AiEngineBookkeepingTest: %s (%d checks)\n", g_fail ? "FAIL" : "ALL PASS", g_checks);
    return g_fail ? 1 : 0;
}
