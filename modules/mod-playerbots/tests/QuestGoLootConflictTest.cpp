// QUEST_GO_LOOT_CONFLICT_FIX_20261107: standalone test for the loot/quest-item
// conflict. Pure rule from QuestLockKeyUse.h plus models of the three loot
// gates it feeds (LootObject::Refresh, LootObject::IsQuestGatherTarget,
// AddQuestObjectLootAction::HasPendingGatherObjective) and of the action
// choice while the bot works the objective. Numbers are TEST DATA from the
// world database: quest 877 (ReqCreatureOrGOId1 -3737, ReqSpellCast1 5206),
// Dried Seeds 5068, Bubbling Fissure 3737 (goober, lock 73 = key 5068).
// Quest 9001 / goober 9101 model a normal quest goober without ReqSpellCast.
// The code itself has no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestGoLootConflictTest.cpp
#include "playerbot/QuestLockKeyUse.h"
#include "playerbot/TravelMovePolicy.h" // LOOT_SELECT_PRIORITY_20261108
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

struct QuestState { bool inLog = false; bool rewarded = false; bool incomplete = false; std::uint32_t have = 0; };
struct Bot { std::map<std::uint32_t, QuestState> quests; std::map<std::uint32_t, std::uint32_t> items; };
struct QuestRow { std::uint32_t id; std::int32_t reqGo; std::uint32_t reqCount; std::uint32_t reqSpell; };

static std::vector<QuestRow> const kQuests = { { 877, -3737, 1, 5206 }, { 9001, -9101, 3, 0 } };

// Lock-key links as QuestValues.cpp builds them: only 877 qualifies.
static std::map<std::uint32_t, std::vector<quest_lock_key::Link>> const& Links()
{
    static std::map<std::uint32_t, std::vector<quest_lock_key::Link>> m;
    if (m.empty())
    {
        quest_lock_key::Link l; l.questId = 877; l.objective = 0; l.sourceItem = 5068; l.spellId = 5206; l.goEntry = 3737; l.range = 5.f;
        m[3737].push_back(l);
    }
    return m;
}
static bool QuestLockKeyFor(std::uint32_t questId, std::uint32_t objective)
{
    for (auto const& entry : Links())
        for (auto const& l : entry.second)
            if (l.questId == questId && l.objective == objective)
                return true;
    return false;
}
static QuestRow const* Row(std::uint32_t id) { for (auto const& q : kQuests) if (q.id == id) return &q; return nullptr; }
static bool Incomplete(Bot const& b, std::uint32_t q)
{
    auto s = b.quests.find(q);
    return s != b.quests.end() && s->second.inLog && !s->second.rewarded && s->second.incomplete;
}

// ai::QuestLockKeyObjectiveOpen
static bool ObjectiveOpen(Bot const& bot, std::uint32_t goEntry)
{
    auto it = Links().find(goEntry);
    if (!goEntry || it == Links().end())
        return false;
    for (auto const& l : it->second)
    {
        bool const inc = Incomplete(bot, l.questId);
        if (quest_lock_key::ObjectiveNeedsKeyCast(true, inc, inc ? bot.quests.at(l.questId).have : 0, Row(l.questId)->reqCount))
            return true;
    }
    return false;
}

// ai::QuestLockKeyUsableAt (any item)
static bool UsableAt(Bot const& bot, std::uint32_t goEntry)
{
    auto it = Links().find(goEntry);
    if (!goEntry || it == Links().end())
        return false;
    for (auto const& l : it->second)
    {
        bool const inc = Incomplete(bot, l.questId);
        auto c = bot.items.find(l.sourceItem);
        if (quest_lock_key::ShouldUseKey(true, inc, c == bot.items.end() ? 0 : c->second,
                inc ? bot.quests.at(l.questId).have : 0, Row(l.questId)->reqCount))
            return true;
    }
    return false;
}

// LootObject::IsQuestGatherTarget: goober for an active quest (ActivateToQuest).
static bool IsQuestGatherTarget(Bot const& bot, std::uint32_t goEntry, std::uint32_t gooberQuest)
{
    if (ObjectiveOpen(bot, goEntry))
        return false;
    return gooberQuest && Incomplete(bot, gooberQuest);
}

// LootObject::Refresh (gameobject part). keyLock = a LOCK_KEY_ITEM lock.
static bool IsLootObject(Bot const& bot, std::uint32_t goEntry, bool keyLock, std::uint32_t gooberQuest)
{
    if (ObjectiveOpen(bot, goEntry))
        return false;
    if (keyLock)
        return true;
    return IsQuestGatherTarget(bot, goEntry, gooberQuest);
}

// AddQuestObjectLootAction::HasPendingGatherObjective (gameobject objectives).
static bool HasPendingGatherObjective(Bot const& bot)
{
    for (auto const& q : kQuests)
    {
        if (!Incomplete(bot, q.id))
            continue;
        if (q.reqGo < 0 && !QuestLockKeyFor(q.id, 0) && bot.quests.at(q.id).have < q.reqCount)
            return true;
    }
    return false;
}

// Action choice in WORK at the fissure (non-combat engine). Relevances:
// open loot 8.0, loot 6.995 (LOOT_SELECT_PRIORITY_20261108), add quest object loot 5.8 (LootNonCombatStrategy),
// use quest item 5.2 (TravelMovePolicy), attack anything / rpg 5.0.
static std::string Winner(Bot const& bot, bool inUseRange)
{
    std::vector<std::pair<float, std::string>> cand;
    if (IsLootObject(bot, 3737, true, 877)) { cand.push_back({ 8.0f, "open loot" }); cand.push_back({ ai::LootSelectRelevance, "loot" }); }
    if (HasPendingGatherObjective(bot)) cand.push_back({ 5.8f, "add quest object loot" });
    if (inUseRange && UsableAt(bot, 3737)) cand.push_back({ 5.2f, "use quest item" });
    cand.push_back({ 5.0f, "attack anything" });
    cand.push_back({ 5.0f, "choose rpg target" });
    std::pair<float, std::string> best{ -1.f, "" };
    for (auto const& c : cand) if (c.first > best.first) best = c;
    return best.second;
}

int main()
{
    // ---- pure rule
    CHECK(quest_lock_key::ObjectiveNeedsKeyCast(true, true, 0, 1));
    CHECK(!quest_lock_key::ObjectiveNeedsKeyCast(false, true, 0, 1));
    CHECK(!quest_lock_key::ObjectiveNeedsKeyCast(true, false, 0, 1));
    CHECK(!quest_lock_key::ObjectiveNeedsKeyCast(true, true, 1, 1));
    CHECK(!quest_lock_key::ObjectiveNeedsKeyCast(true, true, 0, 0));

    Bot itu;
    itu.quests[877] = { true, false, true, 0 };
    itu.items[5068] = 1;

    // ---- path 1: key item spell objective
    CHECK(ObjectiveOpen(itu, 3737));
    CHECK(!IsQuestGatherTarget(itu, 3737, 877));       // LootAction goober branch / scan skip it
    CHECK(!IsLootObject(itu, 3737, true, 877));        // never a loot object -> AddLoot rejects it
    CHECK(!HasPendingGatherObjective(itu));            // "nearby quest object" off, no per-tick scan
    CHECK(UsableAt(itu, 3737));                        // quest item use still sees it
    CHECK(Winner(itu, true) == "use quest item");      // wins once in use range
    CHECK(Winner(itu, false) != "open loot" && Winner(itu, false) != "loot" && Winner(itu, false) != "add quest object loot");

    // ---- key not carried: still no loot (a plain use never credits), no item use
    Bot noKey = itu; noKey.items.clear();
    CHECK(!IsLootObject(noKey, 3737, true, 877));
    CHECK(!UsableAt(noKey, 3737));

    // ---- objective done / quest complete / not in log: a normal object again
    Bot done = itu; done.quests[877].have = 1;
    CHECK(!ObjectiveOpen(done, 3737));
    CHECK(IsLootObject(done, 3737, true, 0));
    Bot complete = itu; complete.quests[877].incomplete = false;
    CHECK(!ObjectiveOpen(complete, 3737));
    Bot rewarded = itu; rewarded.quests[877].rewarded = true;
    CHECK(!ObjectiveOpen(rewarded, 3737));
    Bot none;
    CHECK(!ObjectiveOpen(none, 3737));

    // ---- path 2: normal quest goober without ReqSpellCast stays loot/gather
    Bot gatherer;
    gatherer.quests[9001] = { true, false, true, 1 };
    CHECK(!ObjectiveOpen(gatherer, 9101));
    CHECK(IsQuestGatherTarget(gatherer, 9101, 9001));
    CHECK(IsLootObject(gatherer, 9101, false, 9001));
    CHECK(HasPendingGatherObjective(gatherer));
    Bot gatherDone = gatherer; gatherDone.quests[9001].have = 3;
    CHECK(!HasPendingGatherObjective(gatherDone));
    // both quests at once: only the key objective is taken out
    Bot both = itu; both.quests[9001] = { true, false, true, 0 };
    CHECK(IsQuestGatherTarget(both, 9101, 9001));
    CHECK(!IsQuestGatherTarget(both, 3737, 877));
    CHECK(HasPendingGatherObjective(both));

    // ---- other objects unchanged
    CHECK(IsLootObject(itu, 1721, true, 0));             // key chest without an open key objective
    CHECK(!IsLootObject(itu, 9998, false, 0));           // lockless, not a quest object
    CHECK(!ObjectiveOpen(itu, 0));

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
