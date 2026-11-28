// AI_VALUE_COST2_20261107: old-vs-new equivalence of AiValueCost2.h.
//   g++ -std=c++17 -O2 -Wall -Wextra -I<mod-playerbots>/src tests/AiValueCost2Test.cpp
#include "playerbot/AiValueCost2.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ai::value_cost2;

static int g_checks = 0;
static void Check(bool ok, std::string const& what)
{
    ++g_checks;
    if (!ok)
        throw std::runtime_error(what);
}

// ---------------------------------------------------------------------------
// (1) trainable spells. Model of Player::GetTrainerSpellState (Player.cpp
// r. 5452-5517 in the current tree), branch by branch.
enum State { GRAY, RED, GREEN, GREEN_DISABLED, CRASH };

struct ModelSpell
{
    uint32_t id = 0;               // TrainerSpell::spell (0 = none)
    bool spellFound = true;        // GetSpellEntry(spell)
    bool triggerFound = true;      // GetSpellEntry(EffectTriggerSpell[0])
    uint32_t triggerId = 0;
    uint32_t reqLevel = 0;         // TrainerSpell::reqLevel
    uint32_t triggerLevel = 0;     // trigger->spellLevel
    bool fitClassRace = true;
    uint32_t chainPrev = 0, chainReq = 0;
    bool skillOk = true;
    bool profession = false;       // isProfessionLearnSpell && primary skill
    bool profFirstRank = false;
};

struct ModelBot
{
    uint32_t level = 1;
    std::unordered_map<uint32_t, bool> known;
    uint32_t freeProfPoints = 2;
    mutable uint64_t stateCalls = 0;
    bool Has(uint32_t id) const { return id && known.count(id); }
};

static State CoreState(ModelBot const& bot, ModelSpell const& s)
{
    ++bot.stateCalls;
    if (!s.id) return RED;
    if (!s.spellFound || !s.triggerFound) return CRASH; // core dereferences null
    if (bot.Has(s.triggerId)) return GRAY;
    if (!s.fitClassRace) return RED;
    uint32_t const spellLevel = s.reqLevel ? s.reqLevel : s.triggerLevel;
    if (bot.level < spellLevel) return RED;
    if (s.chainPrev && !bot.Has(s.chainPrev)) return RED;
    if (s.chainReq && !bot.Has(s.chainReq)) return RED;
    if (!s.skillOk) return RED;
    if (!s.profession) return GREEN;
    if (s.profFirstRank && bot.freeProfPoints == 0) return GREEN_DISABLED;
    return GREEN;
}

static TrainerLevelInput Input(ModelBot const& bot, ModelSpell const& s)
{
    TrainerLevelInput in;
    in.hasSpellId = s.id != 0;
    in.spellFound = in.hasSpellId && s.spellFound;
    in.triggerFound = in.spellFound && s.triggerFound;
    in.reqLevel = s.reqLevel;
    in.triggerSpellLevel = in.triggerFound ? s.triggerLevel : 0;
    in.botLevel = bot.level;
    return in;
}

// Old: TrainableSpellsValue::Calculate inner loop (state == GREEN is kept;
// a CRASH stops the loop like the real dereference would).
static std::vector<int> OldList(ModelBot const& bot, std::vector<ModelSpell> const& list, bool& crashed)
{
    std::vector<int> out;
    crashed = false;
    for (size_t i = 0; i < list.size(); ++i)
    {
        State const st = CoreState(bot, list[i]);
        if (st == CRASH) { crashed = true; break; }
        if (st == GREEN) out.push_back(int(i));
    }
    return out;
}

static std::vector<int> NewList(ModelBot const& bot, std::vector<ModelSpell> const& list, bool& crashed)
{
    std::vector<int> out;
    crashed = false;
    for (size_t i = 0; i < list.size(); ++i)
    {
        if (TrainerSpellBelowLevel(Input(bot, list[i])))
            continue;
        State const st = CoreState(bot, list[i]);
        if (st == CRASH) { crashed = true; break; }
        if (st == GREEN) out.push_back(int(i));
    }
    return out;
}

static void TestTrainerRuleUnits()
{
    TrainerLevelInput in;
    in.hasSpellId = false;
    Check(TrainerSpellBelowLevel(in), "no spell id: core RED -> skip");
    in = TrainerLevelInput(); in.spellFound = false; in.botLevel = 1; in.reqLevel = 60;
    Check(!TrainerSpellBelowLevel(in), "missing spell entry: never skipped (core call unchanged)");
    in = TrainerLevelInput(); in.triggerFound = false; in.botLevel = 1; in.reqLevel = 60;
    Check(!TrainerSpellBelowLevel(in), "missing trigger entry: never skipped");
    in = TrainerLevelInput(); in.reqLevel = 10; in.triggerSpellLevel = 2; in.botLevel = 9;
    Check(TrainerSpellBelowLevel(in), "reqLevel wins over the trigger level (9 < 10)");
    in.botLevel = 10;
    Check(!TrainerSpellBelowLevel(in), "equal level is not below");
    in = TrainerLevelInput(); in.reqLevel = 0; in.triggerSpellLevel = 20; in.botLevel = 19;
    Check(TrainerSpellBelowLevel(in), "reqLevel 0: trigger spellLevel counts");
    in.botLevel = 20;
    Check(!TrainerSpellBelowLevel(in), "reqLevel 0, equal trigger level: not below");
    in = TrainerLevelInput(); in.reqLevel = 0; in.triggerSpellLevel = 0; in.botLevel = 0;
    Check(!TrainerSpellBelowLevel(in), "level 0 spell never skipped");
}

static void TestTrainerEquivalence()
{
    std::mt19937 rng(20261107);
    auto pick = [&](uint32_t lo, uint32_t hi) { return std::uniform_int_distribution<uint32_t>(lo, hi)(rng); };
    uint64_t oldCalls = 0, newCalls = 0, cases = 0, crashes = 0;
    for (int listNo = 0; listNo < 300; ++listNo)
    {
        std::vector<ModelSpell> list(pick(1, 250));
        for (size_t i = 0; i < list.size(); ++i)
        {
            ModelSpell& s = list[i];
            s.id = pick(0, 40) ? uint32_t(1000 + listNo * 1000 + i) : 0;
            s.spellFound = pick(0, 4000) != 0;
            s.triggerFound = pick(0, 4000) != 0;
            s.triggerId = s.id ? s.id + 500000 : 0;
            s.reqLevel = pick(0, 3) ? pick(1, 60) : 0;
            s.triggerLevel = pick(0, 60);
            s.fitClassRace = pick(0, 5) != 0;
            s.chainPrev = pick(0, 2) == 0 && i ? list[pick(0, uint32_t(i - 1))].triggerId : 0;
            s.chainReq = pick(0, 20) == 0 ? uint32_t(777) : 0;
            s.skillOk = pick(0, 6) != 0;
            s.profession = pick(0, 8) == 0;
            s.profFirstRank = pick(0, 1) == 0;
        }
        for (int b = 0; b < 30; ++b)
        {
            ModelBot bot;
            bot.level = pick(0, 61);
            bot.freeProfPoints = pick(0, 2);
            for (auto const& s : list)
                if (s.triggerId && pick(0, 3) == 0) bot.known[s.triggerId] = true;
            if (pick(0, 1)) bot.known[777] = true;
            bool c1 = false, c2 = false;
            bot.stateCalls = 0;
            std::vector<int> const a = OldList(bot, list, c1);
            oldCalls += bot.stateCalls; bot.stateCalls = 0;
            std::vector<int> const n = NewList(bot, list, c2);
            newCalls += bot.stateCalls;
            Check(a == n, "trainable list identical incl. order (list " + std::to_string(listNo) + ")");
            Check(c1 == c2, "missing spell data reached the core call in both");
            crashes += c1;
            ++cases;
        }
    }
    std::printf("  trainable: %llu cases (%llu with missing spell data), state calls old %llu -> new %llu (-%.1f %%)\n",
        (unsigned long long)cases, (unsigned long long)crashes, (unsigned long long)oldCalls,
        (unsigned long long)newCalls, 100.0 * double(oldCalls - newCalls) / double(oldCalls));
}

// Live map 0 (testbots-live.json 2026-11-07 17:10): 4 748 TESTBOTs, 2 653 at
// level 1-9 and 2 095 at 10-19 (median 9). Class trainer lists: one spell per
// rank, levels spread over 1..60 (vanilla ranks every 2-6 levels); a bot knows
// what it trained below its level, as an organic TESTBOT does.
static void TestLiveLevelMix()
{
    std::mt19937 rng(7);
    auto pick = [&](uint32_t lo, uint32_t hi) { return std::uniform_int_distribution<uint32_t>(lo, hi)(rng); };
    std::vector<ModelSpell> list;
    for (uint32_t i = 0; i < 180; ++i)
    {
        ModelSpell s;
        s.id = 10 + i; s.triggerId = 100000 + i;
        s.reqLevel = 1 + (i * 59) / 179;     // 1..60
        s.triggerLevel = s.reqLevel;
        s.chainPrev = i >= 6 ? 100000 + i - 6 : 0;
        list.push_back(s);
    }
    uint64_t oldCalls = 0, newCalls = 0, bots = 0;
    for (int b = 0; b < 4748; ++b)
    {
        ModelBot bot;
        bot.level = b < 2653 ? pick(1, 9) : pick(10, 19);
        for (auto const& s : list)
            if (s.reqLevel <= bot.level && pick(0, 9)) bot.known[s.triggerId] = true; // ~90 % trained
        bool c = false;
        bot.stateCalls = 0; auto const a = OldList(bot, list, c); oldCalls += bot.stateCalls;
        bot.stateCalls = 0; auto const n = NewList(bot, list, c); newCalls += bot.stateCalls;
        Check(a == n, "live mix identical");
        ++bots;
    }
    double const saved = double(oldCalls - newCalls) / double(oldCalls);
    std::printf("  live map-0 level mix (%llu bots, 180-spell class list): GetTrainerSpellState calls -%.1f %%\n",
        (unsigned long long)bots, 100.0 * saved);
    Check(saved > 0.70, "at median level 9 most class spells are above the bot level");
}

// ---------------------------------------------------------------------------
// (2) HasAura/GetAura by name: copy vs in-place id list. Model of the loop in
// PlayerbotAI::HasAura (default arguments) over aura lists by type.
struct ModelAura { uint32_t id; std::string name; bool real; };

static std::unordered_map<std::string, std::vector<uint32_t>> g_spellIds;

static std::vector<uint32_t> SpellIdsCopy(std::string const& n)
{
    auto it = g_spellIds.find(n);
    return it == g_spellIds.end() ? std::vector<uint32_t>{} : it->second;
}
static std::vector<uint32_t> const* SpellIdsPtr(std::string const& n)
{
    auto it = g_spellIds.find(n);
    return it == g_spellIds.end() ? nullptr : &it->second;
}

template<bool InPlace>
static bool HasAuraModel(std::string const& name, std::vector<std::vector<ModelAura>> const& byType)
{
    static std::vector<uint32_t> const none;
    std::vector<uint32_t> copy;
    std::vector<uint32_t> const* ref;
    if (InPlace) { auto p = SpellIdsPtr(name); ref = p ? p : &none; }
    else { copy = SpellIdsCopy(name); ref = &copy; }
    std::vector<uint32_t> const& ids = *ref;
    for (auto const& list : byType)
        for (auto const& a : list)
        {
            if (ids.empty()) { if (a.name != name) continue; }
            else if (std::find(ids.begin(), ids.end(), a.id) == ids.end()) continue;
            if (a.real) return true;
        }
    return false;
}

static void TestHasAuraInPlace()
{
    std::mt19937 rng(11);
    auto pick = [&](uint32_t lo, uint32_t hi) { return std::uniform_int_distribution<uint32_t>(lo, hi)(rng); };
    std::vector<std::string> names;
    for (int i = 0; i < 60; ++i) names.push_back("spell " + std::to_string(i));
    for (int i = 0; i < 50; ++i) // 10 names unknown -> name compare path
        for (int r = 0; r < int(pick(1, 8)); ++r)
        {
            uint32_t const id = uint32_t(i * 100 + r);
            g_spellIds[names[i]].push_back(id);
            g_spellIds[names[i]].push_back(id); // PopulateSpellNameList can add an id twice
        }
    Check(SpellIdsPtr("nope") == nullptr && SpellIdsCopy("nope").empty(), "unknown name: nullptr / empty");
    Check(*SpellIdsPtr(names[3]) == SpellIdsCopy(names[3]), "known name: identical list");
    uint64_t cases = 0;
    for (int u = 0; u < 3000; ++u)
    {
        std::vector<std::vector<ModelAura>> byType(pick(1, 40));
        for (auto& list : byType)
            for (int k = 0; k < int(pick(0, 3)); ++k)
            {
                uint32_t const n = pick(0, 59);
                list.push_back({ uint32_t(n * 100 + pick(0, 9)), names[n], pick(0, 4) != 0 });
            }
        for (int q = 0; q < 10; ++q)
        {
            std::string const& name = names[pick(0, 59)];
            Check(HasAuraModel<false>(name, byType) == HasAuraModel<true>(name, byType), "HasAura copy == in place");
            ++cases;
        }
    }
    // Cost of the removed copy (allocation + copy + free) per call.
    std::vector<uint32_t> const& big = g_spellIds[names[7]];
    auto t0 = std::chrono::steady_clock::now();
    uint64_t sink = 0;
    for (int i = 0; i < 2000000; ++i) { auto v = SpellIdsCopy(names[i % 50]); sink += v.size(); }
    auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000000; ++i) { auto p = SpellIdsPtr(names[i % 50]); sink += p ? p->size() : 0; }
    auto t2 = std::chrono::steady_clock::now();
    double const copyNs = std::chrono::duration<double, std::nano>(t1 - t0).count() / 2e6;
    double const refNs = std::chrono::duration<double, std::nano>(t2 - t1).count() / 2e6;
    std::printf("  HasAura: %llu cases equal; id lookup %.0f ns (copy) -> %.0f ns (in place) [sink %llu, %zu]\n",
        (unsigned long long)cases, copyNs, refNs, (unsigned long long)sink, big.size());
}

int main()
{
    try
    {
        TestTrainerRuleUnits();
        TestTrainerEquivalence();
        TestLiveLevelMix();
        TestHasAuraInPlace();
    }
    catch (std::exception const& e)
    {
        std::printf("FAIL after %d checks: %s\n", g_checks, e.what());
        return 1;
    }
    std::printf("AiValueCost2Test: ALL PASS (%d checks)\n", g_checks);
    return 0;
}
