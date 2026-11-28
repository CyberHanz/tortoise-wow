// QUEST_LOCK_KEY_USE_20261107: standalone tests for the pure rules in
// QuestLockKeyUse.h and a miniature of the registry build in QuestValues.cpp.
// Quest/item/spell/gameobject/lock numbers below are TEST DATA from the world
// database dumps (sql/base) and data-7272-new/dbc/Lock.dbc; the code itself has
// no quest ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestLockKeyUseTest.cpp
#include "playerbot/QuestLockKeyUse.h"
#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

// ---- rows, as the server sees them ----------------------------------------
struct ItemRow { std::uint32_t entry; std::uint32_t spell[5]; std::uint32_t trigger[5]; };
struct SpellRow { std::uint32_t id; std::uint32_t effect[3]; std::uint32_t targetA[3]; float maxRange; };
struct LockRow { std::uint32_t id; std::uint32_t type[8]; std::uint32_t index[8]; };
struct GoRow { std::uint32_t entry; std::uint32_t lockId; };
struct QuestRow { std::uint32_t id; std::uint32_t srcItem; std::uint32_t reqSource[4]; std::int32_t reqGo[4]; std::uint32_t reqGoCount[4]; std::uint32_t reqSpell[4]; };

struct Db
{
    std::map<std::uint32_t, ItemRow> items;
    std::map<std::uint32_t, SpellRow> spells;
    std::map<std::uint32_t, LockRow> locks;
    std::map<std::uint32_t, GoRow> gos;
    std::vector<QuestRow> quests;
};

constexpr float kInteraction = 5.0f;

// Same steps and order as BuildQuestItemChains() (QUEST_LOCK_KEY_USE part).
static std::map<std::uint32_t, quest_lock_key::Link> Build(Db const& db)
{
    std::map<std::uint32_t, quest_lock_key::Link> out;
    for (auto const& q : db.quests)
    {
        std::uint32_t cands[5] = { q.srcItem, q.reqSource[0], q.reqSource[1], q.reqSource[2], q.reqSource[3] };
        for (std::uint32_t o = 0; o < 4; ++o)
        {
            std::int32_t const reqGo = q.reqGo[o];
            std::uint32_t const reqSpell = q.reqSpell[o];
            if (reqGo >= 0 || !reqSpell || !q.reqGoCount[o])
                continue;
            std::uint32_t const goEntry = std::uint32_t(-static_cast<std::int64_t>(reqGo));
            auto go = db.gos.find(goEntry);
            std::uint32_t const lockId = go == db.gos.end() ? 0 : go->second.lockId;
            auto lock = db.locks.find(lockId);
            auto spell = db.spells.find(reqSpell);
            if (!lockId || lock == db.locks.end() || spell == db.spells.end())
                continue;
            bool const opens = quest_lock_key::SpellOpensGameObjectLock(spell->second.effect, spell->second.targetA, 3);
            float const range = quest_lock_key::KeyUseRange(spell->second.maxRange, kInteraction);
            bool found = false;
            for (std::uint32_t c : cands)
            {
                if (found) break;
                auto it = db.items.find(c);
                if (!c || it == db.items.end()) continue;
                bool const accepts = quest_lock_key::LockAcceptsKeyItem(lock->second.type, lock->second.index, 8, c);
                for (int k = 0; k < 5 && !found; ++k)
                {
                    if (it->second.spell[k] != reqSpell) continue;
                    bool const onUse = it->second.trigger[k] == 0;
                    if (!quest_lock_key::IsLockKeyObjective(reqGo, reqSpell, c, it->second.spell[k], onUse, opens, lockId, accepts))
                        continue;
                    quest_lock_key::Link l;
                    l.questId = q.id; l.objective = o; l.sourceItem = c; l.spellId = reqSpell; l.goEntry = goEntry; l.range = range;
                    if (!l.Valid()) continue;
                    out[q.id * 4 + o] = l;
                    found = true;
                }
            }
        }
    }
    return out;
}

static LockRow KeyLock(std::uint32_t id, std::uint32_t item) { LockRow l{ id, {1}, {item} }; return l; }

static Db RealRows()
{
    Db db;
    // 877 The Stagnant Oasis: SrcItem 5068 Dried Seeds, spell_1 5206 (on use),
    // ReqCreatureOrGOId1 -3737 Bubbling Fissure, ReqSpellCast1 5206.
    db.items[5068] = { 5068, {5206}, {0} };
    db.spells[5206] = { 5206, {59, 0, 0}, {23, 0, 0}, 5.0f };            // OPEN_LOCK_ITEM, TARGET_GAMEOBJECT, range 12
    db.locks[73] = KeyLock(73, 5068);                                     // Lock.dbc 73: key item 5068
    db.gos[3737] = { 3737, 73 };                                          // goober, data0 lock 73
    db.quests.push_back({ 877, 5068, {0,0,0,0}, {-3737,0,0,0}, {1,0,0,0}, {5206,0,0,0} });
    // 498 The Rescue: two items share spell 3366, each gameobject lock takes one.
    db.items[3467] = { 3467, {3366}, {0} };
    db.items[3499] = { 3499, {3366}, {0} };
    db.spells[3366] = { 3366, {59, 0, 0}, {23, 0, 0}, 5.0f };
    db.locks[36] = KeyLock(36, 3467);
    db.locks[37] = KeyLock(37, 3499);
    db.gos[1721] = { 1721, 36 };
    db.gos[1722] = { 1722, 37 };
    db.quests.push_back({ 498, 3467, {3499,0,0,0}, {-1721,-1722,0,0}, {1,1,0,0}, {3366,3366,0,0} });
    return db;
}

int main()
{
    // ---------------- pure rules ----------------
    std::uint32_t const eff[3] = { 59, 0, 0 }, tgtGo[3] = { 23, 0, 0 }, tgtSelf[3] = { 1, 0, 0 };
    std::uint32_t const effLock[3] = { 33, 0, 0 }, effCreate[3] = { 24, 0, 0 };
    CHECK(quest_lock_key::SpellOpensGameObjectLock(eff, tgtGo, 3));
    CHECK(quest_lock_key::SpellOpensGameObjectLock(effLock, tgtGo, 3));
    CHECK(!quest_lock_key::SpellOpensGameObjectLock(eff, tgtSelf, 3));     // self cast: not on the object
    CHECK(!quest_lock_key::SpellOpensGameObjectLock(effCreate, tgtGo, 3)); // create item: other rule (M2)

    std::uint32_t const keyType[8] = { 1 }, keyIndex[8] = { 5068 };
    std::uint32_t const skillType[8] = { 2 }, skillIndex[8] = { 5068 };
    std::uint32_t const mixType[8] = { 2, 1 }, mixIndex[8] = { 1, 5068 };
    CHECK(quest_lock_key::LockAcceptsKeyItem(keyType, keyIndex, 8, 5068));
    CHECK(!quest_lock_key::LockAcceptsKeyItem(keyType, keyIndex, 8, 5069));  // other item
    CHECK(!quest_lock_key::LockAcceptsKeyItem(keyType, keyIndex, 8, 0));
    CHECK(!quest_lock_key::LockAcceptsKeyItem(skillType, skillIndex, 8, 5068)); // skill case, same number
    CHECK(quest_lock_key::LockAcceptsKeyItem(mixType, mixIndex, 8, 5068));   // any key case counts

    CHECK(quest_lock_key::IsLockKeyObjective(-3737, 5206, 5068, 5206, true, true, 73, true));
    CHECK(!quest_lock_key::IsLockKeyObjective(3737, 5206, 5068, 5206, true, true, 73, true));   // creature objective
    CHECK(!quest_lock_key::IsLockKeyObjective(0, 5206, 5068, 5206, true, true, 73, true));
    CHECK(!quest_lock_key::IsLockKeyObjective(-3737, 0, 5068, 0, true, true, 73, true));        // no ReqSpellCast
    CHECK(!quest_lock_key::IsLockKeyObjective(-3737, 5206, 5068, 5207, true, true, 73, true));  // other item spell
    CHECK(!quest_lock_key::IsLockKeyObjective(-3737, 5206, 5068, 5206, false, true, 73, true)); // not an on-use spell
    CHECK(!quest_lock_key::IsLockKeyObjective(-3737, 5206, 5068, 5206, true, false, 73, true)); // spell opens no object lock
    CHECK(!quest_lock_key::IsLockKeyObjective(-3737, 5206, 5068, 5206, true, true, 0, true));   // object has no lock
    CHECK(!quest_lock_key::IsLockKeyObjective(-3737, 5206, 5068, 5206, true, true, 73, false)); // lock takes another key
    CHECK(!quest_lock_key::IsLockKeyObjective(-3737, 5206, 0, 5206, true, true, 73, true));

    CHECK(quest_lock_key::KeyUseRange(5.0f, kInteraction) == 5.0f);
    CHECK(quest_lock_key::KeyUseRange(0.0f, kInteraction) == kInteraction);
    CHECK(quest_lock_key::KeyUseRange(30.0f, kInteraction) == 30.0f);

    CHECK(quest_lock_key::ShouldUseKey(true, true, 1, 0, 1));
    CHECK(!quest_lock_key::ShouldUseKey(false, true, 1, 0, 1));  // no link
    CHECK(!quest_lock_key::ShouldUseKey(true, false, 1, 0, 1));  // quest not incomplete / not in log
    CHECK(!quest_lock_key::ShouldUseKey(true, true, 0, 0, 1));   // item not carried
    CHECK(!quest_lock_key::ShouldUseKey(true, true, 1, 1, 1));   // objective done
    CHECK(quest_lock_key::ShouldUseKey(true, true, 1, 2, 3));

    quest_lock_key::Link empty;
    CHECK(!empty.Valid());

    // ---------------- registry over real rows ----------------
    Db db = RealRows();
    auto links = Build(db);
    CHECK(links.size() == 3);
    {
        auto it = links.find(877 * 4 + 0);
        CHECK(it != links.end());
        if (it != links.end())
        {
            CHECK(it->second.sourceItem == 5068);
            CHECK(it->second.spellId == 5206);
            CHECK(it->second.goEntry == 3737);
            CHECK(it->second.range == 5.0f);
        }
        auto a = links.find(498 * 4 + 0), b = links.find(498 * 4 + 1);
        CHECK(a != links.end() && a->second.sourceItem == 3467 && a->second.goEntry == 1721);
        CHECK(b != links.end() && b->second.sourceItem == 3499 && b->second.goEntry == 1722);
    }

    // ---------------- invalid combinations stay out ----------------
    {
        Db d = RealRows(); d.locks[73] = KeyLock(73, 9999);                 // lock takes another item
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); LockRow l{ 73, {2}, {5068} }; d.locks[73] = l;   // skill lock, not key item
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.gos[3737].lockId = 0;                          // object without lock
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.quests[0].reqSpell[0] = 0;                     // no ReqSpellCast
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.quests[0].reqSpell[0] = 5207; d.spells[5207] = d.spells[5206]; d.spells[5207].id = 5207;
        CHECK(!Build(d).count(877 * 4));                                    // ReqSpellCast is not the item's spell
    }
    {
        Db d = RealRows(); d.items[5068].trigger[0] = 1;                    // on-equip, not on-use
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.spells[5206].effect[0] = 24;                   // creates an item instead
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.spells[5206].targetA[0] = 1;                   // cast on self
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.quests[0].reqGo[0] = 3737;                     // creature objective
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.quests[0].reqGoCount[0] = 0;                   // no count
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.quests[0].srcItem = 0;                         // no carried source
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.gos.erase(3737);                               // unknown object
        CHECK(!Build(d).count(877 * 4));
    }
    {
        Db d = RealRows(); d.spells[5206].maxRange = 0.f;                   // no range row: interaction distance
        auto l = Build(d);
        CHECK(l.count(877 * 4) && l[877 * 4].range == kInteraction);
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
