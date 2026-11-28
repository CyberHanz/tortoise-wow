// TRAVEL_GRAPH_FALLBACK_M1_20261025 / QUEST_ITEM_CHAIN_M2_20261025 /
// QUEST_ACCEPT_LEVEL_M3_20261025 / CLEANQUEST_PROGRESS_M4_20261025 /
// MINE_ROUTE_M5_20261025 / ORGANIC_DIAG_M6_20261025: standalone tests for the
// pure policy headers. Quest/item/spell numbers below are TEST DATA taken from
// the world database (quest 746 Dwarven Digging); the code has no quest ids.
// g++ -std=c++17 -pthread -I modules/mod-playerbots/src modules/mod-playerbots/tests/MudpawM1M6Test.cpp
#include "playerbot/TravelGraphFallback.h"
#include "playerbot/QuestItemChain.h"
#include "playerbot/QuestAcceptLevel.h"
#include "playerbot/CleanQuestProgress.h"
#include "playerbot/QuestReturnPolicy.h"
#include "playerbot/OrganicQuestDiag.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

// ---- M2: a miniature of the registry build, fed with the 746 rows ---------
struct ItemRow { std::uint32_t entry; std::uint32_t spells[5]; };
struct SpellRow { std::uint32_t id; std::uint32_t focus; std::uint32_t effect[3]; std::uint32_t itemType[3]; };
struct QuestRow { std::uint32_t id; std::uint32_t srcItem; std::uint32_t reqSource[4]; std::uint32_t reqItem[4]; std::uint32_t reqCount[4]; };
struct GoRow { std::uint32_t entry; std::uint32_t type; std::uint32_t focusId; std::uint32_t dist; };

static std::map<std::uint32_t, quest_item_chain::Link> BuildChains(std::vector<QuestRow> const& quests,
    std::map<std::uint32_t, ItemRow> const& items, std::map<std::uint32_t, SpellRow> const& spells)
{
    std::map<std::uint32_t, quest_item_chain::Link> out;
    for (auto const& q : quests)
    {
        std::uint32_t cands[5] = { q.srcItem, q.reqSource[0], q.reqSource[1], q.reqSource[2], q.reqSource[3] };
        for (std::uint32_t o = 0; o < 4; ++o)
        {
            if (!q.reqItem[o] || !q.reqCount[o]) continue;
            for (std::uint32_t c : cands)
            {
                if (!quest_item_chain::IsSourceCandidate(c, q.reqItem[o])) continue;
                auto it = items.find(c); if (it == items.end()) continue;
                bool found = false;
                for (std::uint32_t s : it->second.spells)
                {
                    auto sp = spells.find(s); if (sp == spells.end()) continue;
                    if (!quest_item_chain::SpellCreates(sp->second.effect, sp->second.itemType, 3, q.reqItem[o])) continue;
                    quest_item_chain::Link l; l.sourceItem = c; l.spellId = s; l.focusId = sp->second.focus; l.createdItem = q.reqItem[o];
                    if (l.Valid()) { out[q.id * 4 + o] = l; found = true; break; }
                }
                if (found) break;
            }
        }
    }
    return out;
}

int main()
{
    // ---------------- M1 ----------------
    using namespace ai::travel_fallback;
    CHECK(IsOrganicOnlyNodeName("Rustgate (organic walk)"));
    CHECK(!IsOrganicOnlyNodeName("Rustgate"));
    CHECK(!IsOrganicOnlyNodeName("(organic walk) Rustgate"));
    CHECK(!IsOrganicOnlyNodeName(""));
    CHECK(ShouldUsePartialPath(true, true, 600.f, 50.f, 12));
    CHECK(!ShouldUsePartialPath(false, true, 600.f, 50.f, 12));    // ineligible caller: never
    CHECK(!ShouldUsePartialPath(true, false, 600.f, 50.f, 12));    // other map: never
    CHECK(!ShouldUsePartialPath(true, true, 1200.f, 50.f, 12));    // too far
    CHECK(!ShouldUsePartialPath(true, true, 600.f, 10.f, 12));     // no real progress
    CHECK(!ShouldUsePartialPath(true, true, 600.f, 50.f, 1));      // no path
    CHECK(TargetKey(1, 5.f, 5.f) == TargetKey(1, 9.f, 1.f));
    CHECK(TargetKey(1, 5.f, 5.f) != TargetKey(0, 5.f, 5.f));
    CHECK(TargetKey(1, -5.f, 5.f) != TargetKey(1, 5.f, 5.f));
    CHECK(TargetKey(1, 5.f, 5.f, -2.f) != TargetKey(1, 5.f, 5.f, 5.f));
    {
        ProgressState first, second;
        std::uint64_t const t = TargetKey(1, 100.f, 100.f);
        CHECK(first.Allow(t, 500.f, 1000));
        CHECK(first.Allow(t, 480.f, 2000));
        CHECK(first.Allow(t, 479.f, 20000));
        CHECK(!first.Allow(t, 479.f, 40000));
        CHECK(!first.Allow(t, 300.f, 45000));
        CHECK(second.Allow(t, 500.f, 45000));
        CHECK(first.Allow(t, 300.f, 51000));
        CHECK(first.Allow(TargetKey(1, 900.f, 900.f), 800.f, 51001));
    }

    // ---------------- M2 (quest 746 data) ----------------
    using namespace ai::quest_item_chain;
    {
        std::map<std::uint32_t, ItemRow> items = {
            { 4702, { 4702, { 4954, 0, 0, 0, 0 } } },   // Prospector's Pick
            { 4703, { 4703, { 0, 0, 0, 0, 0 } } },      // Broken Tools
            { 9000, { 9000, { 9001, 0, 0, 0, 0 } } },   // unrelated: creates something else
        };
        std::map<std::uint32_t, SpellRow> spells = {
            { 4954, { 4954, 3, { 24, 0, 0 }, { 4703, 0, 0 } } },
            { 9001, { 9001, 0, { 24, 0, 0 }, { 9999, 0, 0 } } },
        };
        std::vector<QuestRow> quests = {
            { 746, 0, { 4702, 0, 0, 0 }, { 4703, 0, 0, 0 }, { 5, 0, 0, 0 } },
            { 9100, 0, { 9000, 0, 0, 0 }, { 4703, 0, 0, 0 }, { 1, 0, 0, 0 } },  // no chain: spell makes 9999
        };
        auto chains = BuildChains(quests, items, spells);
        CHECK(chains.size() == 1);
        auto it = chains.find(746 * 4 + 0);
        CHECK(it != chains.end());
        if (it != chains.end())
        {
            CHECK(it->second.sourceItem == 4702);
            CHECK(it->second.spellId == 4954);
            CHECK(it->second.focusId == 3);
            CHECK(it->second.createdItem == 4703);
        }
        GoRow forge = { 17190, 8, 3, 8 };
        GoRow chest = { 1234, 3, 3, 8 };
        CHECK(FocusObjectMatches(forge.type, forge.focusId, 3));
        CHECK(!FocusObjectMatches(chest.type, chest.focusId, 3));      // not a focus object
        CHECK(!FocusObjectMatches(forge.type, forge.focusId, 0));
        CHECK(!FocusObjectMatches(forge.type, 4, 3));
        CHECK(FocusUseRange(float(forge.dist), 5.f) == 6.5f);
        CHECK(FocusUseRange(0.f, 5.f) == 5.f);
        CHECK(FocusUseRange(3.f, 5.f) == 2.f);
        CHECK(FocusUseRange(1.f, 5.f) == 1.f);
        // the chain steps for 5 Broken Tools
        CHECK(!SourceCoversRemaining(0, 0, 5));     // go loot picks
        CHECK(!SourceCoversRemaining(1, 3, 5));
        CHECK(SourceCoversRemaining(1, 4, 5));      // enough picks: go to the forge
        CHECK(SourceCoversRemaining(5, 0, 5));
        CHECK(ShouldUseAtFocus(true, true, 1, 0, 5));
        CHECK(!ShouldUseAtFocus(false, true, 1, 0, 5));  // non organic: never
        CHECK(!ShouldUseAtFocus(true, false, 1, 0, 5));
        CHECK(!ShouldUseAtFocus(true, true, 0, 0, 5));
        CHECK(!ShouldUseAtFocus(true, true, 3, 5, 5));
        CHECK(!IsSourceCandidate(0, 4703));
        CHECK(!IsSourceCandidate(4703, 4703));
        std::uint32_t eff[3] = { 24, 24, 0 }, typ[3] = { 1, 4703, 0 };
        CHECK(SpellCreates(eff, typ, 3, 4703));
        CHECK(!SpellCreates(eff, typ, 3, 0));
        std::uint32_t eff2[3] = { 36, 0, 0 }, typ2[3] = { 4703, 0, 0 };
        CHECK(!SpellCreates(eff2, typ2, 3, 4703));  // not CREATE_ITEM
    }

    // ---------------- M3 ----------------
    using namespace ai::quest_accept_level;
    CHECK(ObjectiveQuestLevelAllowed(8, 7));
    CHECK(!ObjectiveQuestLevelAllowed(9, 7));
    CHECK(ObjectiveCreatureLevelAllowed(11, 7));
    CHECK(!ObjectiveCreatureLevelAllowed(12, 7));
    CHECK(ObjectiveCreatureLevelAllowed(1, 60));  // signed difference
    CHECK(OrganicPickupAllowed(8, 9, 7));        // 746 at level 7: digger lvl 8/9
    CHECK(!OrganicPickupAllowed(8, 12, 7));
    CHECK(!OrganicPickupAllowed(10, 0, 7));
    CHECK(OrganicPickupAllowed(8, 0, 7));        // unknown creature level: quest level only
    CHECK(FoldObjectiveMin(0, false, 9) == 9);
    CHECK(FoldObjectiveMin(9, true, 8) == 8);
    CHECK(FoldObjectiveMin(8, true, 0) == 0);    // a gameobject/vendor alternative
    CHECK(FoldQuestMax(8, 12) == 12);
    CHECK(FoldQuestMax(12, 8) == 12);

    // ---------------- M4 ----------------
    using namespace ai::clean_quest_progress;
    {
        Counts none; none.itemNeed[0] = 5;
        CHECK(!HasRealProgress(none));            // ObjectiveText alone is no progress
        CHECK(ProgressPermille(none) == 0);
        Counts picks = none; picks.sourceHave = 2;
        CHECK(HasRealProgress(picks));            // looted source items count
        Counts some; some.itemNeed[0] = 5; some.itemHave[0] = 2; some.killNeed[1] = 10; some.killHave[1] = 10;
        CHECK(HasRealProgress(some));
        CHECK(ProgressPermille(some) == 800);
        Counts over; over.itemNeed[0] = 2; over.itemHave[0] = 9;
        CHECK(ProgressPermille(over) == 1000);
        CHECK(MayDrop(false, true, false, true));   // legacy unchanged
        CHECK(MayDrop(true, false, false, false));
        CHECK(!MayDrop(true, true, false, true));
        CHECK(!MayDrop(true, true, true, false));
        CHECK(MayDrop(true, true, true, true));
        CHECK(ProgressPassTarget(false, 19, 25) == 19);
        CHECK(ProgressPassTarget(true, 19, 25) == 24);
        CHECK(ProgressPassTarget(true, 25, 25) == 25);
        CHECK(ProgressPassTarget(true, 0, 0) == 0);
    }

    // ---------------- M5 ----------------
    using namespace ai::quest_return;
    CHECK(StaleTurnIn(12, 8));
    CHECK(!StaleTurnIn(11, 8));
    CHECK(ObjectiveCountsAsOpen(false, true, false));  // legacy unchanged
    CHECK(!ObjectiveCountsAsOpen(true, true, true));   // done objective does not hold the turn-in
    CHECK(!ObjectiveCountsAsOpen(true, false, false)); // unreachable / impossible
    CHECK(ObjectiveCountsAsOpen(true, false, true));
    CHECK(ObjectiveDone(5, 5, 0, 0));
    CHECK(!ObjectiveDone(4, 5, 0, 0));
    CHECK(!ObjectiveDone(0, 0, 3, 8));
    CHECK(!KeepOwnTurnIn(true, false, false, true, true));
    CHECK(KeepOwnTurnIn(false, true, false, false, false));
    CHECK(KeepOwnTurnIn(false, true, true, true, false));
    CHECK(!KeepOwnTurnIn(false, true, true, false, true));  // legacy: stale rule off
    CHECK(KeepOwnTurnIn(true, true, true, false, true));
    CHECK(!KeepOwnTurnIn(true, true, true, false, false));

    // ---------------- M6 ----------------
    using namespace ai::organic_diag;
    CHECK(std::strcmp(KindName(Kind::NoRoute), "NO_ROUTE") == 0);
    CHECK(std::strcmp(KindName(Kind::Drop), "QUEST_DROP") == 0);
    CHECK(std::strcmp(KindName(Kind::Objective), "OBJECTIVE") == 0);
    CHECK(!Enabled(false, true));       // default off
    CHECK(!Enabled(true, false));       // RNDBOT / others never
    CHECK(Enabled(true, true));
    CHECK(Key(1, Kind::Drop, 746) != Key(1, Kind::NoRoute, 746));
    CHECK(Key(1, Kind::Drop, 746) != Key(2, Kind::Drop, 746));
    {
        Throttle th;
        std::uint64_t k = Key(1, Kind::Drop, 746);
        CHECK(th.Allow(k, 1000));
        CHECK(!th.Allow(k, 5000));
        CHECK(th.Allow(k, 11001));
        CHECK(th.Allow(Key(1, Kind::Drop, 747), 11002));
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
