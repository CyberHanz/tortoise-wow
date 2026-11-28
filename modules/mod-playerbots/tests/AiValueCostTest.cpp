// AI_VALUE_COST_20261106
// g++ -std=c++17 -O2 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/AiValueCostTest.cpp -o /tmp/AiValueCostTest && /tmp/AiValueCostTest
// Equivalence tests (old algorithm vs new, same inputs) plus a micro-benchmark
// of both on production-sized synthetic data. The live comparison is
// AI_BG_VALUE_TOP / AI_SCHED_DIAG in perf.log (see the handoff).
#include "playerbot/AiValueCost.h"
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdio>
#include <limits>
#include <map>
#include <random>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai::value_cost;

// ---------------------------------------------------------------- model 1
// Same container types as TravelValues.h.
enum Purpose : std::uint32_t { Giver = 1u << 0, Obj1 = 1u << 1, Obj2 = 1u << 2, Obj3 = 1u << 3, Obj4 = 1u << 4, AllObj = Obj1 | Obj2 | Obj3 | Obj4, Taker = 1u << 5, Rpg = 1u << 6 };
struct Dest { std::int32_t entry; float sqDist; };
using DestinationList = std::vector<Dest*>;
using EntryDestinationMap = std::unordered_map<std::int32_t, DestinationList>;
using PurposeDestinationMap = std::unordered_map<std::uint32_t, EntryDestinationMap>;

struct World
{
    PurposeDestinationMap shared, organicOnly;
    std::vector<Dest> storage;
};

static bool EntryFilterAccepts(std::vector<std::int32_t> const& entries, std::int32_t key)
{
    return entries.empty() || std::find(entries.begin(), entries.end(), key) != entries.end();
}

// TravelMgr::GetDestinations with onlyPossible=false, maxDistance=0 (verbatim
// structure, distance from the destination's own square distance).
static DestinationList OldGetDestinations(World const& w, bool organic, std::uint32_t purposeFlag, std::vector<std::int32_t> const& entries)
{
    DestinationList ret;
    auto scan = [&](PurposeDestinationMap const& m)
    {
        for (auto& [purpose, entryDests] : m)
        {
            if (purposeFlag != 0 && !(purpose & purposeFlag))
                continue;
            for (auto& [destEntry, dests] : entryDests)
            {
                if (!EntryFilterAccepts(entries, destEntry))
                    continue;
                for (auto& dest : dests)
                {
                    float const destDistance = std::sqrt(dest->sqDist);
                    if (destDistance == FLT_MAX)
                        continue;
                    ret.push_back(dest);
                }
            }
        }
    };
    scan(w.shared);
    if (organic)
        scan(w.organicOnly);
    return ret;
}

static DestinationList const* Lookup(PurposeDestinationMap const& m, std::uint32_t purpose, std::uint32_t questId)
{
    auto const p = m.find(purpose);
    if (p == m.end())
        return nullptr;
    auto const q = p->second.find(std::int32_t(questId));
    if (q == p->second.end() || q->second.empty())
        return nullptr;
    return &q->second;
}

static bool NewHasEntry(World const& w, bool organic, std::uint32_t questId, std::int32_t entry)
{
    static std::uint32_t const purposes[4] = { Obj1, Obj2, Obj3, Obj4 };
    return QuestObjectiveHasEntry(
        [&](std::uint32_t p, bool organicMap) { return Lookup(organicMap ? w.organicOnly : w.shared, purposes[p], questId); },
        [](Dest const* d) { return d->entry; }, organic, entry);
}

struct LogQuest { std::uint32_t id; bool needed[4]; };

// NeedForQuestValue::Calculate before: per needed objective a full scan.
static bool OldNeedForQuest(World const& w, bool organic, std::vector<LogQuest> const& log, std::int32_t entry, std::uint32_t* needCalls)
{
    for (auto const& q : log)
        for (int o = 0; o < 4; ++o)
        {
            ++*needCalls;
            if (!q.needed[o])
                continue;
            for (auto* d : OldGetDestinations(w, organic, AllObj, { std::int32_t(q.id) }))
                if (d->entry == entry)
                    return true;
        }
    return false;
}

// After: first needed objective, one direct lookup.
static bool NewNeedForQuest(World const& w, bool organic, std::vector<LogQuest> const& log, std::int32_t entry, std::uint32_t* needCalls)
{
    for (auto const& q : log)
    {
        bool needed = false;
        for (int o = 0; o < 4 && !needed; ++o)
        {
            ++*needCalls;
            needed = q.needed[o];
        }
        if (needed && NewHasEntry(w, organic, q.id, entry))
            return true;
    }
    return false;
}

static World BuildWorld(std::mt19937& rng, std::uint32_t quests)
{
    World w;
    w.storage.reserve(quests * 12 + 4000);
    std::uniform_int_distribution<int> entryDist(1, 20000);
    std::uniform_int_distribution<int> nDest(1, 3);
    std::uniform_real_distribution<float> sq(0.f, 4.0e7f);
    // Objective 1 on most quests, 2-4 on fewer (vanilla shape).
    std::uint32_t const share[4] = { 80, 35, 15, 6 };
    auto add = [&](PurposeDestinationMap& m, std::uint32_t purpose, std::uint32_t q)
    {
        int const n = nDest(rng);
        for (int i = 0; i < n; ++i)
        {
            float d = sq(rng);
            int const r = int(rng() % 50);
            if (r == 0) d = FLT_MAX;                                 // unreachable map in the old meaning
            if (r == 1) d = std::numeric_limits<float>::infinity();  // overflowed route
            w.storage.push_back(Dest{ entryDist(rng), d });
            m[purpose][std::int32_t(q)].push_back(&w.storage.back());
        }
    };
    std::uint32_t const purposes[4] = { Obj1, Obj2, Obj3, Obj4 };
    for (std::uint32_t q = 1; q <= quests; ++q)
    {
        for (int o = 0; o < 4; ++o)
            if (rng() % 100 < share[o])
                add(w.shared, purposes[o], q);
        if (rng() % 100 < 6)
            add(w.organicOnly, purposes[rng() % 4], q);
        // Non-objective purposes with the same quest key (must be ignored).
        if (rng() % 2)
            add(w.shared, Giver, q);
        if (rng() % 2)
            add(w.shared, Taker, q);
    }
    for (int e = 1; e <= 3000; ++e)
        add(w.shared, Rpg, std::uint32_t(100000 + e)); // rpg keys are entries
    return w;
}

// ---------------------------------------------------------------- model 2
struct Spell { std::uint32_t id; bool profession; std::uint32_t reqLevel; std::uint32_t chainPrev; };
using SpellList = std::unordered_map<Spell const*, std::vector<std::int32_t>>;
using ReqLists = std::unordered_map<std::uint32_t, SpellList>;

struct Bot
{
    std::unordered_set<std::uint32_t> known;
    std::uint32_t level = 20;
    bool disableProfessions = true;
};

// GetTrainerSpellState stand-in: a few lookups like the core (known spell,
// level, chain prev rank). The counter shows how often it runs.
static bool Green(Bot const& b, Spell const* s, std::uint64_t* stateCalls)
{
    ++*stateCalls;
    if (b.known.count(s->id))
        return false;
    if (b.level < s->reqLevel)
        return false;
    if (s->chainPrev && !b.known.count(s->chainPrev))
        return false;
    return true;
}

static std::vector<Spell const*> OldTrainable(ReqLists const& lists, Bot const& b, std::uint64_t* stateCalls, std::uint64_t* profCalls)
{
    std::vector<Spell const*> out;
    for (auto const& [req, list] : lists)
        for (auto const& [s, trainers] : list)
        {
            if (!Green(b, s, stateCalls))
                continue;
            if (b.disableProfessions && (++*profCalls, s->profession))
                continue;
            out.push_back(s);
        }
    return out;
}

static std::vector<Spell const*> NewTrainable(ReqLists const& lists, ProfessionFilter<Spell const*> const* f, Bot const& b, std::uint64_t* stateCalls)
{
    std::vector<Spell const*> out;
    ProfessionFilter<Spell const*> const* pf = b.disableProfessions ? f : nullptr;
    for (auto const& [req, list] : lists)
    {
        if (pf && pf->SkipList(req))
            continue;
        for (auto const& [s, trainers] : list)
        {
            if (pf && pf->SkipSpell(s))
                continue;
            if (!Green(b, s, stateCalls))
                continue;
            out.push_back(s);
        }
    }
    return out;
}

template <class F>
static double TimeUs(int reps, F&& f)
{
    auto const t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < reps; ++i)
        f();
    auto const t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::micro>(t1 - t0).count() / reps;
}

static volatile std::uint64_t sink = 0;

int main()
{
    std::mt19937 rng(20261106);

    // ---- 1. the removed distance filter can never fire ----
    CHECK(!OldUnreachableFilter(FLT_MAX, FLT_MAX));
    CHECK(!OldUnreachableFilter(std::numeric_limits<float>::infinity(), FLT_MAX));
    CHECK(!OldUnreachableFilter(0.f, FLT_MAX));
    CHECK(!OldUnreachableFilter(std::numeric_limits<float>::quiet_NaN(), FLT_MAX));
    {
        // Every finite float bit pattern step: sqrt never reaches FLT_MAX.
        bool any = false;
        for (float x = 1.f; x < FLT_MAX / 4; x *= 3.7f)
            any = any || OldUnreachableFilter(x, FLT_MAX);
        CHECK(!any);
    }

    // ---- 1. need for quest: old == new on random worlds and logs ----
    World const w = BuildWorld(rng, 6000);
    {
        std::uint32_t mismatches = 0, positives = 0, cases = 0;
        for (int t = 0; t < 3000; ++t)
        {
            bool const organic = t % 3 == 0;
            std::uint32_t const q = 1 + rng() % 6200; // includes quests without objective destinations
            std::int32_t entry;
            // Half the probes use an entry that really is a destination of q.
            DestinationList const all = OldGetDestinations(w, organic, AllObj, { std::int32_t(q) });
            entry = (!all.empty() && (t & 1)) ? all[rng() % all.size()]->entry : std::int32_t(1 + rng() % 20000);
            bool const oldHas = std::any_of(all.begin(), all.end(), [&](Dest* d) { return d->entry == entry; });
            bool const newHas = NewHasEntry(w, organic, q, entry);
            mismatches += oldHas != newHas;
            positives += newHas;
            ++cases;
        }
        std::printf("quest lookup: %u cases, %u positive, %u mismatches\n", cases, positives, mismatches);
        CHECK(mismatches == 0);
        CHECK(positives > 1000);
    }
    // Organic-only destinations are invisible to non-organic bots.
    {
        bool checked = false;
        for (auto const& [purpose, entries] : w.organicOnly)
            for (auto const& [q, dests] : entries)
            {
                if (checked || dests.empty())
                    continue;
                std::int32_t const e = dests.front()->entry;
                bool const sharedHas = NewHasEntry(w, false, std::uint32_t(q), e);
                CHECK(NewHasEntry(w, true, std::uint32_t(q), e));
                DestinationList const old = OldGetDestinations(w, false, AllObj, { q });
                CHECK(sharedHas == std::any_of(old.begin(), old.end(), [&](Dest* d) { return d->entry == e; }));
                CHECK(NewHasEntry(w, false, std::uint32_t(q), e) == sharedHas);
                checked = true;
            }
    }
    // Giver/taker/rpg destinations never count.
    {
        World g;
        g.storage.reserve(4);
        g.storage.push_back(Dest{ 777, 1.f });
        g.shared[Giver][42].push_back(&g.storage.back());
        g.storage.push_back(Dest{ 778, 1.f });
        g.shared[Taker][42].push_back(&g.storage.back());
        g.storage.push_back(Dest{ 779, 1.f });
        g.shared[Obj3][42].push_back(&g.storage.back());
        CHECK(!NewHasEntry(g, true, 42, 777));
        CHECK(!NewHasEntry(g, true, 42, 778));
        CHECK(NewHasEntry(g, false, 42, 779));
        CHECK(!NewHasEntry(g, false, 43, 779));
    }

    // Whole NeedForQuest: random quest logs (up to 20 quests).
    std::vector<std::vector<LogQuest>> logs;
    for (int b = 0; b < 400; ++b)
    {
        std::vector<LogQuest> log;
        int const n = 5 + int(rng() % 16);
        for (int i = 0; i < n; ++i)
        {
            LogQuest q{ 1 + std::uint32_t(rng() % 6000), { false, false, false, false } };
            for (int o = 0; o < 4; ++o)
                q.needed[o] = rng() % 100 < (o == 0 ? 70u : 25u);
            log.push_back(q);
        }
        logs.push_back(log);
    }
    {
        std::uint32_t mismatches = 0, yes = 0;
        std::uint32_t oldNeed = 0, newNeed = 0;
        for (std::size_t b = 0; b < logs.size(); ++b)
            for (int k = 0; k < 8; ++k)
            {
                // Probe entries from the log's quests and random ones.
                std::int32_t entry = std::int32_t(1 + rng() % 20000);
                if (k < 4)
                {
                    auto const& q = logs[b][rng() % logs[b].size()];
                    DestinationList const d = OldGetDestinations(w, false, AllObj, { std::int32_t(q.id) });
                    if (!d.empty())
                        entry = d[rng() % d.size()]->entry;
                }
                bool const organic = b % 4 == 0;
                bool const o = OldNeedForQuest(w, organic, logs[b], entry, &oldNeed);
                bool const n = NewNeedForQuest(w, organic, logs[b], entry, &newNeed);
                mismatches += o != n;
                yes += n;
            }
        std::printf("need for quest: %zu probes, %u true, %u mismatches, 'need quest objective' reads old=%u new=%u\n",
            logs.size() * 8, yes, mismatches, oldNeed, newNeed);
        CHECK(mismatches == 0);
        CHECK(yes > 300);
        CHECK(newNeed <= oldNeed);
    }

    // ---- 2. trainable spells ----
    std::vector<Spell> spells;
    spells.reserve(3000);
    ReqLists trade;
    std::uint32_t nextId = 1000;
    // 14 profession skill lists (~110 recipes each), 12 weapon lists (1-2
    // spells), riding (secondary category but not a profession) and one mixed
    // list (a profession id that also holds a non-profession spell).
    for (std::uint32_t skill = 0; skill < 14; ++skill)
        for (int i = 0; i < 110; ++i)
        {
            spells.push_back(Spell{ nextId++, true, std::uint32_t(rng() % 60), i % 5 ? nextId - 2 : 0 });
            trade[164 + skill][&spells.back()] = { 1 };
        }
    for (std::uint32_t skill = 0; skill < 12; ++skill)
        for (int i = 0; i < 1 + int(skill % 2); ++i)
        {
            spells.push_back(Spell{ nextId++, false, 1 + std::uint32_t(rng() % 20), 0 });
            trade[43 + skill][&spells.back()] = { 2 };
        }
    spells.push_back(Spell{ nextId++, false, 40, 0 });
    trade[762][&spells.back()] = { 3 };                 // riding
    spells.push_back(Spell{ nextId++, true, 5, 0 });
    trade[999][&spells.back()] = { 4 };
    spells.push_back(Spell{ nextId++, false, 5, 0 });
    trade[999][&spells.back()] = { 4 };                 // mixed list
    std::uint32_t profTests = 0;
    ProfessionFilter<Spell const*> const filter = BuildProfessionFilter<Spell const*>(&trade, trade,
        [&](Spell const* s) { ++profTests; return s->profession; });
    std::printf("filter: %u lists, %zu profession-only, %u spells, %zu profession, %u tests at build\n",
        filter.lists, filter.allProfessionLists.size(), filter.spells, filter.professionSpells.size(), profTests);
    CHECK(filter.source == &trade);
    CHECK(filter.allProfessionLists.size() == 14);
    CHECK(!filter.SkipList(762) && !filter.SkipList(999) && !filter.SkipList(43));
    CHECK(filter.SkipList(164));
    CHECK(filter.professionSpells.size() == 14 * 110 + 1);

    std::vector<Bot> bots;
    for (int b = 0; b < 200; ++b)
    {
        Bot bot;
        bot.level = 1 + rng() % 60;
        bot.disableProfessions = b % 5 != 0; // some with a real master: filter off
        for (auto const& s : spells)
            if (rng() % 100 < 20)
                bot.known.insert(s.id);
        bots.push_back(bot);
    }
    {
        std::uint32_t mismatches = 0;
        std::uint64_t oldState = 0, newState = 0, oldProf = 0;
        for (auto const& b : bots)
        {
            auto o = OldTrainable(trade, b, &oldState, &oldProf);
            auto n = NewTrainable(trade, &filter, b, &newState);
            mismatches += o != n; // same order too
        }
        std::printf("trainable: %zu bots, %u mismatches, state calls old=%llu new=%llu, profession tests old=%llu new=0\n",
            bots.size(), mismatches, (unsigned long long)oldState, (unsigned long long)newState, (unsigned long long)oldProf);
        CHECK(mismatches == 0);
        CHECK(newState < oldState / 4); // 1 in 5 bots has a real master: filter off
    }

    // ---- 3. attackers share path ----
    CHECK(OldShareValueName("") == "::");
    CHECK(OldShareValueName("1") == "::1");
    CHECK(OldShareValueName("1").rfind("attackers", 0) != 0);
    CHECK(!kShareAttackersReachable);

    // ---- 4. nearest friendly players ----
    {
        std::uint32_t mismatches = 0, losOld = 0, losNew = 0;
        for (int m = 0; m < 16; ++m)
        {
            bool const safe = m & 1, isPlayer = m & 2, los = m & 4, ignoreLos = m & 8;
            auto accept = [&] { return isPlayer; };
            bool const oldKeep = safe && (ignoreLos || (++losOld, los)) && accept();
            bool const newKeep = KeepUnit([&] { return safe; }, accept, ignoreLos, [&] { ++losNew; return los; }, accept);
            mismatches += oldKeep != newKeep;
        }
        CHECK(mismatches == 0);
        CHECK(losNew < losOld);
        std::printf("nfp: los calls old=%u new=%u over 16 combinations\n", losOld, losNew);
    }

    // ---- micro-benchmark (same inputs, before vs after) ----
    {
        std::vector<std::int32_t> probes;
        for (int i = 0; i < 64; ++i)
            probes.push_back(std::int32_t(1 + rng() % 20000));
        std::size_t li = 0, pi = 0;
        std::uint32_t dummy = 0;
        double const oldUs = TimeUs(400, [&] { sink += OldNeedForQuest(w, false, logs[li++ % logs.size()], probes[pi++ % probes.size()], &dummy); });
        li = pi = 0;
        double const newUs = TimeUs(20000, [&] { sink += NewNeedForQuest(w, false, logs[li++ % logs.size()], probes[pi++ % probes.size()], &dummy); });
        std::printf("BENCH need for quest (6000 quests, 5-20 log quests): old %.1f us/call, new %.2f us/call, x%.0f\n", oldUs, newUs, oldUs / newUs);

        std::size_t bi = 0;
        std::uint64_t sc = 0, pc = 0;
        double const oldT = TimeUs(2000, [&] { Bot const& b = bots[1 + (bi++ % 4)]; sink += OldTrainable(trade, b, &sc, &pc).size(); });
        bi = 0;
        double const newT = TimeUs(20000, [&] { Bot const& b = bots[1 + (bi++ % 4)]; sink += NewTrainable(trade, &filter, b, &sc).size(); });
        std::printf("BENCH trainable spells tradeskill (1567 spells, professions off): old %.1f us/call, new %.2f us/call, x%.0f\n", oldT, newT, oldT / newT);
        std::printf("(model: the old profession test and the real GetTrainerSpellState are dearer than here)\n");
    }

    if (failures)
    {
        std::printf("FAILED %d\n", failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
