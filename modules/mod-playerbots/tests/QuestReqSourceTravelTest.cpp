// QUEST_REQSOURCE_TRAVEL_FIX_20261107: standalone test for QuestSourceItem.h and
// a model of the hooks: the quest relation map (drop sources of a needed
// ReqSource item become objective entries, as ReqItemId drops do), the shared
// per-bot rule (ai::QuestSourceDropEntries / QuestSourceDropSatisfied) and its
// two users: QuestObjectiveTravelDestination::IsActive and the focus quest
// path of ChooseTravelTargetAction (objectiveEntries, deduplicated). Numbers are TEST DATA from the world database:
// quest 6395 Marla's Last Wish (ReqSourceId1 16333 count 1, ReqCreatureOrGOId1
// -178090, ReqSpellCast1 20364), item 16333 (spell 20364) dropped by creature
// 1919 Samuel Fipps; quest 877 (SrcItem only) as a control. The code has no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestReqSourceTravelTest.cpp
#include "playerbot/QuestSourceItem.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <list>
#include <map>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

struct QuestRow
{
    std::uint32_t id;
    std::uint32_t srcItem;
    std::uint32_t reqSource[4]; std::uint32_t reqSourceCount[4];
    std::int32_t reqGo[4]; std::uint32_t reqGoCount[4]; std::uint32_t reqSpell[4];
    std::uint32_t reqItem[4]; std::uint32_t reqItemCount[4];
};
struct Db
{
    std::map<std::uint32_t, std::vector<std::uint32_t>> itemSpells;   // item -> spells
    std::map<std::uint32_t, std::list<std::int32_t>> drops;           // item -> drop entries ("item drop list")
    std::vector<QuestRow> quests;
};

// ai::QuestSourceItemFor
static std::uint32_t SourceItemFor(Db const& db, QuestRow const& q, std::uint32_t o, std::uint32_t* count)
{
    if (!q.reqSpell[o] || !q.reqGo[o])
        return 0;
    for (int i = 0; i < 4; ++i)
    {
        auto it = db.itemSpells.find(q.reqSource[i]);
        if (!q.reqSource[i] || it == db.itemSpells.end())
            continue;
        std::uint32_t spells[5] = {};
        for (size_t k = 0; k < it->second.size() && k < 5; ++k) spells[k] = it->second[k];
        if (!quest_source::SourceItemServesObjective(q.reqGo[o], q.reqSpell[o], q.reqSource[i], q.reqSourceCount[i], spells, 5))
            continue;
        if (count) *count = q.reqSourceCount[i];
        return q.reqSource[i];
    }
    return 0;
}

// Relation map: entry -> quest -> objective bits (objective o = bit o).
static std::map<std::int32_t, std::map<std::uint32_t, std::uint32_t>> RelationMap(Db const& db, bool withFix)
{
    std::map<std::int32_t, std::map<std::uint32_t, std::uint32_t>> m;
    for (auto const& q : db.quests)
        for (std::uint32_t o = 0; o < 4; ++o)
        {
            std::uint32_t const bit = 1u << o;
            if (q.reqGo[o]) m[q.reqGo[o]][q.id] |= bit;                          // kill / GO objective
            if (q.reqItem[o])                                                    // ReqItemId drops (unchanged)
                for (std::int32_t e : db.drops.count(q.reqItem[o]) ? db.drops.at(q.reqItem[o]) : std::list<std::int32_t>())
                    m[e][q.id] |= bit;
            if (withFix)
                if (std::uint32_t src = SourceItemFor(db, q, o, nullptr))       // QUEST_REQSOURCE_TRAVEL_FIX
                    for (std::int32_t e : db.drops.count(src) ? db.drops.at(src) : std::list<std::int32_t>())
                        m[e][q.id] |= bit;
        }
    return m;
}

struct BotState { bool incomplete = true; std::uint32_t have = 0; std::map<std::uint32_t, std::uint32_t> bag; };

// Shared rule (QuestValues.cpp ReadSourceDrop + the two public functions).
struct SourceDropState { std::uint32_t item = 0; std::int32_t target = 0; bool needed = false; std::list<std::int32_t> drops; };
static bool ReadSourceDrop(Db const& db, QuestRow const& q, std::uint32_t o, BotState const& bot, SourceDropState& s)
{
    std::uint32_t count = 0;
    s.item = SourceItemFor(db, q, o, &count);
    if (!s.item)
        return false;
    s.target = q.reqGo[o];
    auto c = bot.bag.find(s.item);
    s.needed = quest_source::SourceDropActive(true, c == bot.bag.end() ? 0 : c->second, count);
    s.drops = db.drops.count(s.item) ? db.drops.at(s.item) : std::list<std::int32_t>();
    return true;
}
static std::vector<std::int32_t> SourceDropEntries(Db const& db, QuestRow const& q, std::uint32_t o, BotState const& bot)
{
    std::vector<std::int32_t> out;
    SourceDropState s;
    if (!ReadSourceDrop(db, q, o, bot, s) || !s.needed)
        return out;
    for (std::int32_t e : s.drops)
        if (quest_source::IsSourceDropEntry(e, s.target, true))
            out.push_back(e);
    return out;
}
static bool SourceDropSatisfied(Db const& db, QuestRow const& q, std::uint32_t o, std::int32_t entry, BotState const& bot)
{
    if (entry == q.reqGo[o])
        return false;
    SourceDropState s;
    if (!ReadSourceDrop(db, q, o, bot, s))
        return false;
    bool const dropsSource = std::find(s.drops.begin(), s.drops.end(), entry) != s.drops.end();
    return quest_source::IsSourceDropEntry(entry, s.target, dropsSource) && !s.needed;
}

// QuestObjectiveTravelDestination::IsActive: NeedQuestObjective, the new
// source-drop gate, and the existing G2 rule (GO needs the key/spell item).
static bool IsActive(Db const& db, QuestRow const& q, std::uint32_t o, std::int32_t entry, BotState const& bot, bool withFix)
{
    bool const needCreatures = q.reqGoCount[o] && bot.have < q.reqGoCount[o];
    if (!bot.incomplete || !needCreatures)
        return false;
    if (withFix && SourceDropSatisfied(db, q, o, entry, bot))
        return false;
    if (entry < 0 && entry == q.reqGo[o])                                       // G2: GO use needs the item
        for (int i = 0; i < 4; ++i)
            if (q.reqSource[i] && (!bot.bag.count(q.reqSource[i]) || !bot.bag.at(q.reqSource[i])))
                return false;
    return true;
}

// Focus quest path (ChooseTravelTargetAction objectiveEntries): open
// objectives only; target, ReqItemId drops (unchanged, may repeat), then the
// shared source-drop entries, each once.
static std::vector<std::int32_t> FocusEntries(Db const& db, QuestRow const& q, BotState const& bot, bool withFix)
{
    std::vector<std::int32_t> entries;
    if (!bot.incomplete)
        return entries;
    for (std::uint32_t o = 0; o < 4; ++o)
    {
        bool const open = (q.reqGoCount[o] && bot.have < q.reqGoCount[o]) || q.reqItem[o];
        if (!open)
            continue;
        if (q.reqGo[o]) entries.push_back(q.reqGo[o]);
        if (q.reqItem[o] && db.drops.count(q.reqItem[o]))
            for (std::int32_t e : db.drops.at(q.reqItem[o])) entries.push_back(e);
        if (withFix)
            for (std::int32_t e : SourceDropEntries(db, q, o, bot))
                if (std::find(entries.begin(), entries.end(), e) == entries.end())
                    entries.push_back(e);
    }
    return entries;
}
static bool Has(std::vector<std::int32_t> const& v, std::int32_t e) { return std::find(v.begin(), v.end(), e) != v.end(); }
static size_t CountOf(std::vector<std::int32_t> const& v, std::int32_t e) { return size_t(std::count(v.begin(), v.end(), e)); }

static Db RealRows()
{
    Db db;
    db.itemSpells[16333] = { 20364 };
    db.drops[16333] = { 1919 };
    db.itemSpells[5068] = { 5206 };
    db.quests.push_back({ 6395, 0, {16333,0,0,0}, {1,0,0,0}, {-178090,0,0,0}, {1,0,0,0}, {20364,0,0,0}, {0,0,0,0}, {0,0,0,0} });
    db.quests.push_back({ 877, 5068, {0,0,0,0}, {0,0,0,0}, {-3737,0,0,0}, {1,0,0,0}, {5206,0,0,0}, {0,0,0,0}, {0,0,0,0} });
    // a plain loot quest: ReqItemId 9200 dropped by creature 9300 (control)
    db.drops[9200] = { 9300 };
    db.quests.push_back({ 9100, 0, {0,0,0,0}, {0,0,0,0}, {0,0,0,0}, {0,0,0,0}, {0,0,0,0}, {9200,0,0,0}, {5,0,0,0} });
    return db;
}

int main()
{
    // ---- pure rules
    std::uint32_t const spells[5] = { 20364, 0, 0, 0, 0 };
    CHECK(quest_source::SourceItemServesObjective(-178090, 20364, 16333, 1, spells, 5));
    CHECK(!quest_source::SourceItemServesObjective(-178090, 20365, 16333, 1, spells, 5));  // other spell
    CHECK(!quest_source::SourceItemServesObjective(-178090, 0, 16333, 1, spells, 5));      // no ReqSpellCast
    CHECK(!quest_source::SourceItemServesObjective(0, 20364, 16333, 1, spells, 5));        // no objective target
    CHECK(!quest_source::SourceItemServesObjective(-178090, 20364, 16333, 0, spells, 5));  // ReqSourceCount 0
    CHECK(!quest_source::SourceItemServesObjective(-178090, 20364, 0, 1, spells, 5));
    CHECK(quest_source::IsSourceDropEntry(1919, -178090, true));
    CHECK(!quest_source::IsSourceDropEntry(-178090, -178090, true));   // the objective target itself
    CHECK(!quest_source::IsSourceDropEntry(1920, -178090, false));     // does not drop the item
    CHECK(quest_source::SourceDropActive(true, 0, 1));
    CHECK(!quest_source::SourceDropActive(true, 1, 1));
    CHECK(!quest_source::SourceDropActive(false, 0, 1));
    CHECK(quest_source::SourceDropActive(true, 1, 2));                 // partial
    CHECK(!quest_source::SourceDropActive(true, 0, 0));

    Db db = RealRows();
    QuestRow const& marla = db.quests[0];
    QuestRow const& oasis = db.quests[1];
    QuestRow const& loot = db.quests[2];

    // ---- relation map: before the fix Samuel Fipps was no 6395 entry
    auto before = RelationMap(db, false);
    auto after = RelationMap(db, true);
    CHECK(!before.count(1919));
    CHECK(after.count(1919) && after[1919].count(6395) && after[1919][6395] == 1u);
    CHECK(after[-178090][6395] == 1u);                                  // GO objective unchanged
    CHECK(after[9300][9100] == 1u && before[9300][9100] == 1u);         // ReqItemId drops unchanged
    CHECK(after[-3737][877] == 1u && after.size() == before.size() + 1); // SrcItem quest untouched, one new entry

    // ---- 6395 without the item: Samuel Fipps active, grave not (G2)
    BotState noItem;
    CHECK(IsActive(db, marla, 0, 1919, noItem, true));
    CHECK(!IsActive(db, marla, 0, -178090, noItem, true));

    // ---- with the item: no more farming, the grave is the destination
    BotState withItem; withItem.bag[16333] = 1;
    CHECK(!IsActive(db, marla, 0, 1919, withItem, true));
    CHECK(IsActive(db, marla, 0, -178090, withItem, true));

    // ---- objective done / quest not incomplete: nothing active
    BotState done = withItem; done.have = 1;
    CHECK(!IsActive(db, marla, 0, 1919, done, true));
    CHECK(!IsActive(db, marla, 0, -178090, done, true));
    BotState doneNoItem; doneNoItem.have = 1;
    CHECK(!IsActive(db, marla, 0, 1919, doneNoItem, true));
    BotState complete; complete.incomplete = false;
    CHECK(!IsActive(db, marla, 0, 1919, complete, true));

    // ---- controls: SrcItem quest and ReqItemId quest behave as before
    BotState oasisBot; oasisBot.bag[5068] = 1;
    std::uint32_t c = 0;
    CHECK(SourceItemFor(db, oasis, 0, &c) == 0);                         // no ReqSource -> no new gate
    CHECK(SourceItemFor(db, loot, 0, &c) == 0);
    BotState lootBot;
    CHECK(IsActive(db, loot, 0, 9300, lootBot, true) == IsActive(db, loot, 0, 9300, lootBot, false));

    // ---- focus quest path: same rule, no duplicates
    {
        BotState noItem2;
        auto e = FocusEntries(db, marla, noItem2, true);
        CHECK(Has(e, 1919) && Has(e, -178090) && CountOf(e, 1919) == 1);    // without item: drop source offered
        CHECK(!Has(FocusEntries(db, marla, noItem2, false), 1919));          // before the fix: missing
        BotState have; have.bag[16333] = 1;
        auto e2 = FocusEntries(db, marla, have, true);
        CHECK(!Has(e2, 1919) && Has(e2, -178090));                            // with item: only the grave
        CHECK(IsActive(db, marla, 0, -178090, have, true));                  // ...and it is active
        BotState fin; fin.bag[16333] = 1; fin.have = 1;
        CHECK(FocusEntries(db, marla, fin, true).empty());                    // objective done: nothing
        // focus entries and IsActive agree on the drop source
        CHECK(Has(e, 1919) == IsActive(db, marla, 0, 1919, noItem2, true));
        CHECK(Has(e2, 1919) == IsActive(db, marla, 0, 1919, have, true));
        // ReqItemId / SrcItem quests: identical with and without the fix
        BotState any;
        CHECK(FocusEntries(db, loot, any, true) == FocusEntries(db, loot, any, false));
        CHECK(FocusEntries(db, oasis, any, true) == FocusEntries(db, oasis, any, false));
        // dedupe: the source drop is already an entry (here: also the ReqItemId drop)
        Db d = RealRows(); d.quests[0].reqItem[0] = 9200; d.drops[9200] = { 1919 };
        auto e3 = FocusEntries(d, d.quests[0], noItem2, true);
        CHECK(CountOf(e3, 1919) == 1);
        // the objective target never comes back as a source entry
        Db d2 = RealRows(); d2.drops[16333] = { 1919, -178090 };
        auto e4 = FocusEntries(d2, d2.quests[0], noItem2, true);
        CHECK(CountOf(e4, -178090) == 1);
        CHECK(!SourceDropSatisfied(d2, d2.quests[0], 0, -178090, have));
    }

    // ---- negatives on the data
    {
        Db d = RealRows(); d.quests[0].reqSpell[0] = 20365;              // item spell is not the ReqSpellCast
        CHECK(!RelationMap(d, true).count(1919));
        Db d2 = RealRows(); d2.quests[0].reqSourceCount[0] = 0;
        CHECK(!RelationMap(d2, true).count(1919));
        Db d3 = RealRows(); d3.drops.erase(16333);                        // no drop source at all
        CHECK(!RelationMap(d3, true).count(1919));
        Db d4 = RealRows(); d4.itemSpells[16333] = { 0 };                // item without a spell
        CHECK(!RelationMap(d4, true).count(1919));
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
