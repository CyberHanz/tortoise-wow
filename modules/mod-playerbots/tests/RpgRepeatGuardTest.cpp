// RPG_REPEAT_GUARD_20261122 (tmp/IMPL_RPG_REPEAT_20261122.md).
// Standalone contract for RpgRepeatGuard.h plus a small model of the rpg
// visit loop (choose target -> idle actions every RpgDelay -> cancel ->
// choose again) for responsive (~1 s) and hibernated (~14.5 s) bots.
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/RpgRepeatGuardTest.cpp -o RpgRepeatGuardTest
// Generic inputs only: "trainer" is any trainer npc whose only gossip option
// is its training option, "vendor" any vendor with only its buy option.
#include "playerbot/RpgRepeatGuard.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace ai::rpg_repeat;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

// GossipDef.h option ids
enum { OPT_NONE = 0, OPT_GOSSIP = 1, OPT_QUESTGIVER = 2, OPT_VENDOR = 3, OPT_TAXI = 4, OPT_TRAINER = 5, OPT_INNKEEPER = 8, OPT_BANKER = 9, OPT_GUILD_BANKER = 18 };

// RpgGossipTalkTrigger rule on a database menu (after PrepareGossipMenu).
static bool GossipTriggerActive(std::vector<uint32_t> const& options, bool newRules)
{
    if (options.empty())
        return false;
    if (!newRules)
        return true;
    for (uint32_t o : options)
        if (IsConversationGossipOption(o))
            return true;
    return false;
}

// ---- candidate model (ChooseRpgTargetAction::GetTargets) --------------------
struct Npc
{
    uint64_t guid;
    float distance;
    std::vector<uint32_t> gossip; // menu option ids the core shows the bot
    bool usefulTrain = false;     // RpgTrainTrigger (green spell + budget)
    bool usefulBuy = false;       // RpgBuyTrigger (useful item + money)
    bool questStart = false;      // RpgStartQuestTrigger
    bool travelTarget = false;
};

struct Pick { std::string reason; int relevance; };

static Pick Evaluate(Npc const& n, bool newRules)
{
    // highest rpg trigger relevance <= 2.0, normalised like getMaxRelevance
    if (n.questStart) return { "starting a quest at", 80 };
    if (n.usefulTrain) return { "training a new skill at", 80 };
    if (n.usefulBuy) return { "buying items from", 30 };
    if (GossipTriggerActive(n.gossip, newRules)) return { "gossiping with", 3 };
    return { "idling near", 1 };
}

// Returns index of the chosen npc or -1 (no candidate: the engine moves on to
// travel / grind / quest actions). Highest distance-scaled score wins,
// trivial targets dropped when a better one exists (as in the engine).
static int Choose(std::vector<Npc> const& npcs, RecentTargets const& recent, uint32_t now, bool newRules)
{
    int best = -1; float bestScore = 0.0f, bestRel = 0.0f; bool good = false;
    for (std::size_t i = 0; i < npcs.size(); ++i)
    {
        Pick const p = Evaluate(npcs[i], newRules);
        if (newRules && BlocksRevisit(recent.IsRecent(npcs[i].guid, now), npcs[i].travelTarget, p.reason))
            continue;
        float rel = float(p.relevance) * (npcs[i].travelTarget ? 1.5f : 1.0f);
        float score = rel / (1.0f + npcs[i].distance / 30.0f);
        if (rel > 1.0f && score <= 1.0f) score = 1.01f;
        if (rel > 1.0f) good = true;
        if (best < 0 || score > bestScore) { best = int(i); bestScore = score; bestRel = rel; }
    }
    if (best >= 0 && good && bestRel <= 1.0f) // trivial dropped
        return -1;
    return best;
}

// One bot over `seconds`: an AI update every `cadence` seconds, each rpg sub
// action takes `rpgDelay` seconds, the native 10% cancel roll is replaced by
// a deterministic roll every 9th action (~60-90 s at RpgDelay 10 s like the
// live case). Returns how often each npc was chosen; idleMax = longest idle
// stretch at one target (s).
struct Run { std::vector<int> picks; int none = 0; uint32_t idleMax = 0; };

static Run Simulate(std::vector<Npc> const& npcs, bool newRules, double cadence, uint32_t rpgDelay, uint32_t seconds,
    uint32_t revisitDelay, uint32_t maxIdle)
{
    Run r; r.picks.assign(npcs.size(), 0);
    RecentTargets recent;
    int target = -1; uint32_t storedTarget = 0, storedSince = 0, busyUntil = 0, actions = 0, visitStart = 0;
    for (double t = 1000.0; t < 1000.0 + seconds; t += cadence)
    {
        uint32_t const now = uint32_t(t);
        if (now < busyUntil)
            continue;
        if (target < 0)
        {
            target = Choose(npcs, recent, now, newRules);
            if (target < 0) { r.none++; busyUntil = now + 5; continue; } // travel / grind tick
            r.picks[target]++; actions = 0; visitStart = now;
            continue;
        }
        // at target: one idle action (stay / work / emote)
        ++actions;
        bool cancel = actions % 9 == 0; // native roll
        if (newRules)
        {
            IdleStep const s = NoteIdleAction(storedTarget, storedSince, uint32_t(npcs[target].guid), now, maxIdle);
            storedTarget = s.target; storedSince = s.since;
            cancel = cancel || s.cancel;
        }
        busyUntil = now + rpgDelay;
        if (cancel)
        {
            if (now - visitStart > r.idleMax) r.idleMax = now - visitStart;
            if (newRules) { recent.Note(npcs[target].guid, now, revisitDelay); storedTarget = storedSince = 0; }
            target = -1;
        }
    }
    return r;
}

int main()
{
    // ---- gossip trigger ------------------------------------------------------
    CHECK(IsConversationGossipOption(OPT_NONE));
    CHECK(IsConversationGossipOption(OPT_GOSSIP));
    for (uint32_t o = 2; o <= 18; ++o)
        CHECK(!IsConversationGossipOption(o));
    CHECK(!GossipTriggerActive({ OPT_TRAINER }, true));      // riding trainer's training option only
    CHECK(GossipTriggerActive({ OPT_TRAINER }, false));      // before: gossip made it non-trivial
    CHECK(!GossipTriggerActive({ OPT_VENDOR }, true));       // horse breeder's buy option only
    CHECK(!GossipTriggerActive({ OPT_VENDOR, OPT_TRAINER, OPT_TAXI, OPT_BANKER, OPT_INNKEEPER, OPT_QUESTGIVER, OPT_GUILD_BANKER }, true));
    CHECK(GossipTriggerActive({ OPT_TRAINER, OPT_GOSSIP }, true)); // real conversation kept
    CHECK(GossipTriggerActive({ OPT_NONE }, true));
    CHECK(!GossipTriggerActive({}, true));

    // ---- reasons -------------------------------------------------------------
    for (char const* r : { "", "rpg", "idling near", "working next to", "chatting with", "gossiping with", "ai talking with", "leaving", "generic rpg action" })
        CHECK(IsIdleRpgReason(r));
    for (char const* r : { "starting a quest at", "handing in a quest at", "training a new skill at", "buying items from", "selling items to",
        "repairing at", "using an item on", "getting mail from", "healing", "making this inn my home at", "grabbing a taxi from",
        "discovering taxi paths from", "spellclicking", "casting a spell on", "trading an item to" })
        CHECK(!IsIdleRpgReason(r));
    CHECK(BlocksRevisit(true, false, "idling near"));
    CHECK(!BlocksRevisit(false, false, "idling near"));
    CHECK(!BlocksRevisit(true, true, "idling near"));           // own travel target
    CHECK(!BlocksRevisit(true, false, "training a new skill at"));
    CHECK(!BlocksRevisit(true, false, "buying items from"));
    CHECK(!BlocksRevisit(true, false, "starting a quest at"));
    CHECK(!BlocksRevisit(true, false, "handing in a quest at"));

    // ---- recent memory: expiry, refresh, cap, off ------------------------------
    {
        RecentTargets m;
        m.Note(7, 1000, 300);
        CHECK(m.IsRecent(7, 1000));
        CHECK(m.IsRecent(7, 1299));
        CHECK(!m.IsRecent(7, 1300));
        CHECK(!m.IsRecent(8, 1000));
        m.Note(7, 1200, 300);                                   // refresh, no duplicate
        CHECK(m.entries.size() == 1 && m.IsRecent(7, 1499));
        for (uint64_t g = 100; g < 140; ++g)
            m.Note(g, 1300 + uint32_t(g), 300);
        CHECK(m.entries.size() == RecentTargetsCap);
        CHECK(m.IsRecent(139, 1450));
        m.Note(500, 5000, 300);                                  // all old ones expired -> pruned
        CHECK(m.entries.size() == 1);
        RecentTargets off;
        off.Note(7, 1000, 0);
        CHECK(off.entries.empty() && !off.IsRecent(7, 1000));
        off.Note(0, 1000, 300);
        CHECK(off.entries.empty());
    }

    // ---- idle budget ------------------------------------------------------------
    {
        IdleStep s = NoteIdleAction(0, 0, 5, 1000, 30);
        CHECK(!s.cancel && s.target == 5 && s.since == 1000);
        s = NoteIdleAction(s.target, s.since, 5, 1010, 30); CHECK(!s.cancel);
        s = NoteIdleAction(s.target, s.since, 5, 1020, 30); CHECK(!s.cancel);
        s = NoteIdleAction(s.target, s.since, 5, 1030, 30); CHECK(s.cancel);
        IdleStep o = NoteIdleAction(5, 1000, 6, 1030, 30);      // other target restarts
        CHECK(!o.cancel && o.since == 1030);
        IdleStep st = NoteIdleAction(5, 1000, 5, 1500, 30);     // stale value restarts
        CHECK(!st.cancel && st.since == 1500);
        IdleStep b = NoteIdleAction(5, 2000, 5, 1500, 30);      // clock step back
        CHECK(!b.cancel && b.since == 1500);
        IdleStep off = NoteIdleAction(5, 1000, 5, 1100, 0);
        CHECK(!off.cancel && off.since == 0);
        // hibernated cadence: an action every ~14.5 s -> cancel at the 4th (43.5 s)
        IdleStep h = NoteIdleAction(0, 0, 9, 2000, 30);
        int n = 1;
        while (!h.cancel && n < 10) { h = NoteIdleAction(h.target, h.since, 9, 2000 + uint32_t(14.5 * n), 30); ++n; }
        CHECK(h.cancel && n == 4);
    }

    // ---- the live case: trainer + horse vendor at a camp ---------------------------
    Npc trainer{ 1001, 3.0f, { OPT_TRAINER } };
    Npc breeder{ 1002, 18.0f, { OPT_VENDOR } };
    Npc farNpc{ 1003, 49.0f, {} };
    std::vector<Npc> camp{ trainer, breeder, farNpc };

    CHECK(Evaluate(trainer, false).reason == "gossiping with");     // before
    CHECK(Evaluate(trainer, true).reason == "idling near");         // after: trivial
    CHECK(Evaluate(breeder, true).relevance == 1);

    for (double cadence : { 1.0, 14.5 })
    {
        Run before = Simulate(camp, false, cadence, 10, 1800, 300, 30);
        Run after = Simulate(camp, true, cadence, 10, 1800, 300, 30);
        std::printf("cadence %.1f s, 30 min: before trainer=%d breeder=%d far=%d none=%d idleMax=%u | after trainer=%d breeder=%d far=%d none=%d idleMax=%u\n",
            cadence, before.picks[0], before.picks[1], before.picks[2], before.none, before.idleMax,
            after.picks[0], after.picks[1], after.picks[2], after.none, after.idleMax);
        CHECK(before.picks[0] + before.picks[1] >= 10);              // the loop
        CHECK(after.picks[0] <= 1800 / 300 + 1);                    // at most once per expiry
        CHECK(after.picks[1] <= 1800 / 300 + 1);
        CHECK(after.idleMax <= 30 + uint32_t(2 * cadence) + 1);     // bounded stay
        CHECK(after.idleMax < before.idleMax);
        CHECK(before.idleMax >= 60);
        CHECK(after.none > 0);                                      // travel / quest / grind get turns
    }

    // ---- useful trainer / vendor / quest giver still chosen, also when recent ------
    {
        RecentTargets m;
        Npc t = trainer; t.usefulTrain = true;
        m.Note(t.guid, 1000, 300);
        CHECK(Choose({ t, farNpc }, m, 1001, true) == 0);
        Npc v = breeder; v.usefulBuy = true;
        m.Note(v.guid, 1000, 300);
        CHECK(Choose({ v }, m, 1001, true) == 0);
        Npc q = farNpc; q.questStart = true;
        m.Note(q.guid, 1000, 300);
        CHECK(Choose({ trainer, q }, m, 1001, true) == 1);
        Npc tt = trainer; tt.travelTarget = true;                  // own travel target
        m.Note(tt.guid, 1000, 300);
        CHECK(Choose({ tt }, m, 1001, true) == 0);
        // useless trainer not re-chosen within the expiry, chosen again after it
        RecentTargets m2;
        m2.Note(trainer.guid, 1000, 300);
        CHECK(Choose({ trainer }, m2, 1100, true) == -1);
        CHECK(Choose({ trainer }, m2, 1300, true) == 0);
        // guard off: unchanged pick
        CHECK(Choose({ trainer }, RecentTargets{}, 1100, true) == 0);
    }

    // ---- travel after an interaction / reset travel target cooldown --------------------
    // The 60 s cooldown of "reset travel target" (no destination found) is the
    // native back-off; the rpg guard never sets a travel status. Model: each
    // idle visit ends at <= ~31 s, no npc is visited twice, and within a few
    // cooldown windows the bot has no rpg candidate left, so travel, quest and
    // grind actions get the updates (before: never).
    {
        Run r = Simulate(camp, true, 1.0, 10, 150, 300, 30);
        CHECK(r.picks[0] == 1 && r.picks[1] == 1 && r.picks[2] == 1 && r.idleMax <= 33);
        CHECK(r.none > 0);
        Run b = Simulate(camp, false, 1.0, 10, 150, 300, 30);
        CHECK(b.none == 0);
    }

    std::printf("%d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
