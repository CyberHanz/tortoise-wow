// QUEST_SCRIPT_ITEM_SOURCE_20261108: standalone test for QuestScriptItemSource.h
// plus a model of the hooks: relation map (script npc = item objective source),
// pick-up skip (TravelMgr::QuestItemSourceMissing) and the gossip choice.
// Numbers are TEST DATA from the world database: quest 80315 Apple a Day
// (ReqItemId1 80865 x1, script npc_iluria 80900 adds one gossip option while
// the quest is incomplete and AddItem(80865)); quest 60140 (10x Linen Bandage
// 1251: no loot, no quest source, only First Aid; professions are off); quest
// 806 (Fizzle's Claw 4869 dropped by 3203) as a control. The code has no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestScriptItemSourceTest.cpp
#include "playerbot/QuestScriptItemSource.h"
#include <cstdio>
#include <map>
#include <set>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai::quest_script_item;

struct QuestRow { std::uint32_t id; std::uint32_t srcItem; std::uint32_t reqItem[4]; std::uint32_t reqCount[4]; };
struct World
{
    std::vector<Source> sources;
    std::map<std::uint32_t, std::set<std::int32_t>> drops;    // item -> creature/go
    std::map<std::uint32_t, std::set<std::int32_t>> vendors;  // item -> vendor
    std::set<std::int32_t> spawned;                           // entries with a spawn
};

// Relation map objective part (loot + vendor + script source): quest -> objective -> entries.
static std::map<std::uint32_t, std::map<int, std::set<std::int32_t>>> Destinations(World const& w, std::vector<QuestRow> const& qs, bool withFix)
{
    std::map<std::uint32_t, std::map<int, std::set<std::int32_t>>> out;
    for (auto const& q : qs)
        for (int o = 0; o < 4; ++o)
        {
            std::uint32_t const item = q.reqItem[o];
            if (!item)
                continue;
            std::set<std::int32_t> entries;
            if (w.drops.count(item)) entries.insert(w.drops.at(item).begin(), w.drops.at(item).end());
            if (w.vendors.count(item)) entries.insert(w.vendors.at(item).begin(), w.vendors.at(item).end());
            if (withFix)
                for (auto const& s : w.sources)
                    if (s.itemId == item)
                        entries.insert(std::int32_t(s.npcEntry));
            for (std::int32_t e : entries)
                if (w.spawned.count(e))              // AddDestination needs a spawn
                    out[q.id][o].insert(e);
        }
    return out;
}

static bool SourceMissing(World const& w, std::vector<QuestRow> const& qs, QuestRow const& q, std::map<std::uint32_t, std::uint32_t> const& bag, bool enabled = true)
{
    if (!enabled)
        return false;
    auto const dest = Destinations(w, qs, true);
    for (int o = 0; o < 4; ++o)
    {
        if (!q.reqItem[o] || !q.reqCount[o])
            continue;
        bool const has = dest.count(q.id) && dest.at(q.id).count(o) && !dest.at(q.id).at(o).empty();
        auto c = bag.find(q.reqItem[o]);
        if (!ObjectiveHasSource(q.reqCount[o], c == bag.end() ? 0 : c->second, q.reqItem[o] == q.srcItem, has))
            return true;
    }
    return false;
}

int main()
{
    // ---- parse
    auto s = Parse("80900:80865");
    CHECK(s.size() == 1 && s[0].npcEntry == 80900 && s[0].itemId == 80865 && s[0].option == -1);
    s = Parse(" 1:2:0 , 3:4 ;5:6:2");
    CHECK(s.size() == 3 && s[0].option == 0 && s[1].option == -1 && s[2].option == 2);
    CHECK(Parse("").empty());
    CHECK(Parse("abc,1,0:5,5:0,1:2:x,1:2:3:4,-1:2").empty());   // all malformed
    CHECK(Parse("7:8,bad,9:10").size() == 2);

    // ---- option choice: never random
    CHECK(OptionToSelect(-1, 1) == 0);
    CHECK(OptionToSelect(-1, 2) == -1);          // several options, none configured
    CHECK(OptionToSelect(-1, 0) == -1);
    CHECK(OptionToSelect(1, 2) == 1);
    CHECK(OptionToSelect(2, 2) == -1);           // configured option missing
    // ---- gossip permission
    CHECK(ScriptGossipAllowed(true, false, false));   // database menu: as before
    CHECK(ScriptGossipAllowed(false, true, true));    // script source, item needed
    CHECK(!ScriptGossipAllowed(false, true, false));  // item no longer needed
    CHECK(!ScriptGossipAllowed(false, false, false)); // other script-only npc: never
    // ---- objective rule
    CHECK(ObjectiveHasSource(0, 0, false, false));
    CHECK(!ObjectiveHasSource(10, 0, false, false));
    CHECK(ObjectiveHasSource(10, 10, false, false));
    CHECK(!ObjectiveHasSource(10, 9, false, false));
    CHECK(ObjectiveHasSource(1, 0, true, false));
    CHECK(ObjectiveHasSource(1, 0, false, true));

    // ---- world data
    World w;
    w.sources = Parse("80900:80865");
    w.drops[4869] = { 3203 };
    w.spawned = { 80900, 3203, 80460, 2131 };
    std::vector<QuestRow> qs = {
        { 80315, 0, {80865,0,0,0}, {1,0,0,0} },
        { 60140, 0, {1251,0,0,0}, {10,0,0,0} },
        { 806,   0, {4869,0,0,0}, {1,0,0,0} },
        { 9000,  9001, {9001,0,0,0}, {1,0,0,0} },   // delivery: the quest gives the item
    };
    std::map<std::uint32_t, std::uint32_t> empty;

    auto before = Destinations(w, qs, false), after = Destinations(w, qs, true);
    CHECK(!before.count(80315));
    CHECK(after.count(80315) && after[80315][0] == std::set<std::int32_t>{ 80900 });
    CHECK(after[806][0] == before[806][0]);          // loot objectives unchanged
    CHECK(!after.count(60140));                      // bandages: still no source

    CHECK(!SourceMissing(w, qs, qs[0], empty));      // 80315 kept: Iluria is the source
    CHECK(SourceMissing(w, qs, qs[1], empty));       // 60140 skipped (professions off)
    CHECK(!SourceMissing(w, qs, qs[2], empty));      // normal loot quest kept
    CHECK(!SourceMissing(w, qs, qs[3], empty));      // quest source item kept
    std::map<std::uint32_t, std::uint32_t> tenBandages{ { 1251, 10 } };
    CHECK(!SourceMissing(w, qs, qs[1], tenBandages)); // already carried: kept
    CHECK(!SourceMissing(w, qs, qs[1], empty, false)); // switch off: old behaviour

    // a vendor selling bandages would be a proven source
    World wv = w; wv.vendors[1251] = { 5000 }; wv.spawned.insert(5000);
    CHECK(!SourceMissing(wv, qs, qs[1], empty));
    // a source npc without a spawn proves nothing
    World wn = w; wn.spawned.erase(80900);
    CHECK(SourceMissing(wn, qs, qs[0], empty));
    // sources switched off by config ("") -> 80315 skipped too
    World wo = w; wo.sources = Parse("");
    CHECK(SourceMissing(wo, qs, qs[0], empty));

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
