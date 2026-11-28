// QUESTTAKER_WORK_FOCUS_20261122 (tmp/IMPL_QUESTTAKER_WORK_FINAL_20261122.md).
// Standalone contract for QuestTakerWorkFocus.h (direct turn-in T, range
// guard B, check mail C) plus a small model of Engine::DoNextAction (one
// successful action per update, highest relevance first, a failed action lets
// the next one run) for hibernated (one update per ~14.5 s) and normal
// (one per ~1 s) bots.
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestTakerWorkFocusTest.cpp -o QuestTakerWorkFocusTest
// The live case (a bot at 2 yd of its taker npc with a COMPLETE quest, stale
// "next rpg action" == "rpg", only unprocessable mail) uses generic inputs only.
#include "playerbot/QuestTakerWorkFocus.h"
#include "playerbot/QuestTakerCondition.h"
#include "playerbot/TravelMovePolicy.h"

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using namespace ai::questtaker_work;
using ai::QuestTakerTurnInRelevance;
// QUESTITEM_TAKER_20261122: part A (taker activation) at the end of main.

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- the live case as trigger input ----------------------------------------
static TurnInInput AtTaker()
{
    TurnInInput in;
    in.ownTakerWork = true; in.canTurnIn = true; in.npcFound = true; in.inRange = true; in.lineOfSight = true;
    return in;
}

// ---- engine model ------------------------------------------------------------
struct World
{
    bool newRules = true;        // false: behaviour before this change
    TurnInInput turnIn = AtTaker();
    unsigned processableMail = 0;
    bool lootAvailable = false;  // "loot" 6.995
    bool tradeRequest = false;   // packet / player interaction, 100
    bool hungry = false;         // food 6.0
    bool rpgWithOther = false;   // rpg target is another npc (normal rpg)
};

static std::string Update(World const& w, bool oftenFires, bool veryOftenDue, bool turnInTriggerDue)
{
    // Combat and death are separate engines: the non-combat engine (all of
    // the actions below) does not run at all.
    if (w.turnIn.inCombat || !w.turnIn.alive)
        return "combat/death engine";

    struct Cand { std::string name; float relevance; bool ok; };
    std::vector<Cand> q;
    if (w.tradeRequest)
        q.push_back({ "accept trade", 100.0f, true });
    if (oftenFires)
        q.push_back({ "check mail", 100.0f, w.newRules ? CheckMailSucceeded(w.processableMail) : true });
    if (w.lootAvailable)
        q.push_back({ "loot", ai::LootSelectRelevance, true });
    if (w.newRules && turnInTriggerDue && TurnInDue(w.turnIn))
        q.push_back({ "turn in at travel taker", QuestTakerTurnInRelevance, true });
    if (w.hungry)
        q.push_back({ "food", 6.0f, true });
    if (w.rpgWithOther)
        q.push_back({ "rpg emote", 1.001f, true });   // fresh rpg target: native x~1
    // Old path: "rpg end quest" 1.09 x 0.1 (stale "rpg").
    if (w.turnIn.canTurnIn && w.turnIn.inRange)
        q.push_back({ "rpg end quest", 0.109f, true });
    if (veryOftenDue)
        q.push_back({ "check values", 1.0f, true });

    for (size_t i = 0; i < q.size(); ++i)
        for (size_t j = i + 1; j < q.size(); ++j)
            if (q[j].relevance > q[i].relevance)
                std::swap(q[i], q[j]);
    for (auto const& c : q)
        if (c.ok)
            return c.name;
    return "";
}

// Updates at a fixed cadence; trigger intervals are seconds (Trigger::needCheck):
// "very often" 5 s, "often" 5 s with 1/5 chance (deterministic: every 5th),
// "travel taker in range" TURNIN_CHECK_INTERVAL_S.
static int UpdatesUntil(World const& w, std::string const& action, double cadence, double seconds)
{
    double lastVeryOften = -10, lastOften = -10, lastTurnIn = -10;
    int oftenChecks = 0, updates = 0;
    for (double t = 0; t <= seconds; t += cadence)
    {
        ++updates;
        bool const veryOften = t - lastVeryOften >= 5.0; if (veryOften) lastVeryOften = t;
        bool often = false;
        if (t - lastOften >= 5.0) { lastOften = t; often = (oftenChecks++ % 5) == 0; }
        bool const turnInDue = t - lastTurnIn >= TURNIN_CHECK_INTERVAL_S; if (turnInDue) lastTurnIn = t;
        if (Update(w, often, veryOften, turnInDue) == action)
            return updates;
    }
    return -1;
}

int main()
{
    // ---- relevance band: above routine, below urgent
    CHECK(QuestTakerTurnInRelevance > 1.0f);                    // check values
    CHECK(QuestTakerTurnInRelevance > 5.0f);                    // rpg choose/move
    CHECK(QuestTakerTurnInRelevance > ai::TravelMoveRelevance); // travel move
    CHECK(QuestTakerTurnInRelevance > 6.0f);                    // food
    CHECK(QuestTakerTurnInRelevance < ai::LootSelectRelevance); // loot
    CHECK(QuestTakerTurnInRelevance < 100.0f);                  // packet / player interactions, mail

    // ---- 1. successful turn-in (the live case)
    World live;
    World old = live; old.newRules = false;
    CHECK(TurnInDue(live.turnIn));
    CHECK(UpdatesUntil(old, "rpg end quest", 14.5, 150.0) == -1);           // before: never in 150 s
    CHECK(UpdatesUntil(live, "turn in at travel taker", 14.5, 150.0) == 1);  // now: first update
    CHECK(Update(live, true, true, true) == "turn in at travel taker");      // "often" (unprocessable mail) too
    CHECK(AfterTurnInAttempt(true, 0) == TurnInStep::Done);
    CHECK(AfterTurnInAttempt(true, MAX_TURNIN_FAILURES) == TurnInStep::Done);

    // ---- 2. not turn-in-able: no attempt, normal recovery
    { auto in = AtTaker(); in.canTurnIn = false; CHECK(!TurnInDue(in)); }
    // The taker condition ("can turn in quest npc::E") is false while the
    // destination is active: CheckStatus notes ConditionFalse and COOLDOWN (F5b).
    CHECK(ai::quest_taker_condition::IsTakerConditionFailure(true, false, true));
    // The core refuses the hand-in (e.g. no space for the reward): retry, then recovery.
    CHECK(AfterTurnInAttempt(false, 1) == TurnInStep::Retry);
    CHECK(AfterTurnInAttempt(false, 2) == TurnInStep::Retry);
    CHECK(AfterTurnInAttempt(false, MAX_TURNIN_FAILURES) == TurnInStep::Recover);
    { auto in = AtTaker(); in.failuresSpent = true; CHECK(!TurnInDue(in)); }  // no further attempts in that WORK
    // Bounded: at most MAX_TURNIN_FAILURES attempts per WORK.
    {
        unsigned attempts = 0; std::uint8_t fails = 0; bool recovered = false;
        for (int i = 0; i < 50 && !recovered; ++i)
        {
            auto in = AtTaker(); in.failuresSpent = fails >= MAX_TURNIN_FAILURES;
            if (!TurnInDue(in)) break;
            ++attempts; ++fails;
            recovered = AfterTurnInAttempt(false, fails) == TurnInStep::Recover;
        }
        CHECK(attempts == MAX_TURNIN_FAILURES && recovered);
    }
    // Out of range / no sight / npc gone: no attempt (range guard B walks back).
    { auto in = AtTaker(); in.inRange = false; CHECK(!TurnInDue(in)); }
    { auto in = AtTaker(); in.lineOfSight = false; CHECK(!TurnInDue(in)); }
    { auto in = AtTaker(); in.npcFound = false; CHECK(!TurnInDue(in)); }

    // ---- 3. combat / death: no attempt, their engines run
    { auto in = AtTaker(); in.inCombat = true; CHECK(!TurnInDue(in)); }
    { auto in = AtTaker(); in.alive = false; CHECK(!TurnInDue(in)); }
    { auto in = AtTaker(); in.onTransportOrTaxi = true; CHECK(!TurnInDue(in)); }
    { World w = live; w.turnIn.inCombat = true; CHECK(Update(w, true, true, true) == "combat/death engine"); }
    // Urgent non-combat actions keep priority; the turn-in follows.
    { World w = live; w.lootAvailable = true; CHECK(Update(w, false, true, true) == "loot"); }
    { World w = live; w.tradeRequest = true; CHECK(Update(w, false, true, true) == "accept trade"); }
    { World w = live; w.processableMail = 1; CHECK(Update(w, true, true, true) == "check mail"); }
    { World w = live; w.processableMail = 1; CHECK(UpdatesUntil(w, "turn in at travel taker", 14.5, 150.0) == 2); }

    // ---- 4. hibernated and normal cadence
    CHECK(UpdatesUntil(live, "turn in at travel taker", 1.0, 150.0) == 1);
    CHECK(UpdatesUntil(live, "turn in at travel taker", 30.0, 150.0) == 1);
    CHECK(TURNIN_CHECK_INTERVAL_S <= 5); // a hibernated bot (>= 5 s per update) checks every update
    // Throttle: a normal bot does not look the npc up every update.
    {
        int due = 0; double last = -10;
        for (double t = 0; t < 60.0; t += 1.0) if (t - last >= TURNIN_CHECK_INTERVAL_S) { last = t; ++due; }
        CHECK(due == 30);
    }

    // ---- 5. normal rpg unaffected: no own taker WORK -> no trigger, rpg as before
    { auto in = AtTaker(); in.ownTakerWork = false; CHECK(!TurnInDue(in)); }
    {
        World w = live; w.turnIn.ownTakerWork = false; w.turnIn.canTurnIn = false; w.rpgWithOther = true;
        CHECK(Update(w, false, false, true) == "rpg emote");
        CHECK(Update(w, false, true, true) == "rpg emote");    // native order (1.001 > 1.0) unchanged
    }

    // ---- B: range guard
    float const limit = WorkRangeLimit(5.0f, 5.0f);
    CHECK(limit == 20.0f);
    CHECK(WorkRangeLimit(12.0f, 5.0f) == 27.0f);
    WorkRangeInput rg; rg.ownTakerWork = true; rg.workElapsedMs = 70000; rg.distance = 44.0f; rg.limit = limit;
    CHECK(WorkOutOfRange(rg));
    { auto x = rg; x.distance = 2.0f;  CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.distance = 19.9f; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.workElapsedMs = WORK_RANGE_GRACE_MS - 1; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.alive = false;   CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.inCombat = true; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.onTransportOrTaxi = true; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.moving = true;   CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.sameMap = false; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.withTakerNpc = true; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.retryMaxed = true; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.travelAllowed = false; CHECK(!WorkOutOfRange(x)); }
    { auto x = rg; x.ownTakerWork = false; CHECK(!WorkOutOfRange(x)); }
    {
        unsigned retries = 0, returns = 0;
        for (int cycle = 0; cycle < 50; ++cycle) { auto x = rg; x.retryMaxed = retries >= 5; if (WorkOutOfRange(x)) { ++retries; ++returns; } }
        CHECK(returns == 5);
    }

    // ---- C: check mail
    CHECK(!CheckMailSucceeded(0));
    CHECK(CheckMailSucceeded(1));

    // ---- A: taker activation (QUESTITEM_TAKER_20261122) ----------------
    // The pattern: the taker spawns dead, a carried quest item's spell (a
    // spell_script_target of type DEAD) wakes it, then it takes the quest.
    {
        using ai::quest_taker_condition::AutoStepTargetNeedsStep;
        using ai::quest_taker_condition::TakerActivationMissing;

        auto corpseTaker = []()
        {
            ActivationInput a;
            a.ownTakerWork = true; a.canTurnIn = true; a.linked = true; a.takerBlocked = true;
            a.stateMatches = true; a.haveItem = true; a.inRange = true; a.lineOfSight = true;
            return a;
        };
        // The turn-in path sees no living taker next to the bot.
        auto turnInAtCorpse = AtTaker(); turnInAtCorpse.npcFound = false;

        // 1. item use precedes the turn-in
        CHECK(!TurnInDue(turnInAtCorpse));
        CHECK(NextActivation(corpseTaker()) == ActivationStep::Activate);
        { auto a = corpseTaker(); a.casting = true; CHECK(NextActivation(a) == ActivationStep::Wait); }
        { auto a = corpseTaker(); a.inRange = false; CHECK(NextActivation(a) == ActivationStep::None); }
        { auto a = corpseTaker(); a.lineOfSight = false; CHECK(NextActivation(a) == ActivationStep::None); }
        // The taker lives again: activation is off, the normal turn-in runs.
        { auto a = corpseTaker(); a.takerBlocked = false; CHECK(NextActivation(a) == ActivationStep::None); }
        CHECK(TurnInDue(AtTaker()));

        // 2. normal turn-in unaffected: no item link for the taker
        { auto a = corpseTaker(); a.linked = false; CHECK(NextActivation(a) == ActivationStep::None); }
        { auto a = corpseTaker(); a.linked = false; a.takerBlocked = false; CHECK(NextActivation(a) == ActivationStep::None); }
        { auto a = corpseTaker(); a.ownTakerWork = false; CHECK(NextActivation(a) == ActivationStep::None); }
        { auto a = corpseTaker(); a.canTurnIn = false; CHECK(NextActivation(a) == ActivationStep::None); }
        // A link whose spell wants a living target does not apply to a corpse.
        { auto a = corpseTaker(); a.stateMatches = false; CHECK(NextActivation(a) == ActivationStep::None); }

        // 3. combat / death / transport: no use
        { auto a = corpseTaker(); a.inCombat = true; CHECK(NextActivation(a) == ActivationStep::None); }
        { auto a = corpseTaker(); a.alive = false; CHECK(NextActivation(a) == ActivationStep::None); }
        { auto a = corpseTaker(); a.onTransportOrTaxi = true; CHECK(NextActivation(a) == ActivationStep::None); }

        // 4. no item: normal recovery, and the chain step that gives the item is needed again
        { auto a = corpseTaker(); a.haveItem = false; CHECK(NextActivation(a) == ActivationStep::Recover); }
        { auto a = corpseTaker(); a.haveItem = false; a.inRange = false; CHECK(NextActivation(a) == ActivationStep::Recover); }
        CHECK(TakerActivationMissing(true, false));
        CHECK(!TakerActivationMissing(true, true));
        CHECK(!TakerActivationMissing(false, false));
        // F4a: A COMPLETE, not rewarded. Before: the replacement step was dropped.
        CHECK(!AutoStepTargetNeedsStep(false, true, false));
        CHECK(AutoStepTargetNeedsStep(false, true, false || TakerActivationMissing(true, false)));
        CHECK(!AutoStepTargetNeedsStep(false, true, false || TakerActivationMissing(true, true)));  // item in bags: no step
        CHECK(!AutoStepTargetNeedsStep(true, true, TakerActivationMissing(true, false)));           // rewarded: never
        CHECK(AutoStepTargetNeedsStep(false, false, false));                                        // F4a unchanged otherwise

        // 5. no loop: model of the WORK at a corpse taker. Checks every
        // TURNIN_CHECK_INTERVAL_S; a use casts castS seconds; wakes = the
        // script answers the spell.
        auto run = [&](bool wakes, bool haveItem, double cadence, int& uses, int& turnIns, bool& recovered)
        {
            uses = 0; turnIns = 0; recovered = false;
            bool takerAlive = false, done = false;
            double castUntil = -1, lastCheck = -100;
            std::uint8_t attempts = 0;
            double const castS = 5.0;
            for (double t = 0; t < 300.0 && !done && !recovered; t += cadence)
            {
                if (castUntil >= 0 && t >= castUntil) { castUntil = -1; if (wakes) takerAlive = true; }
                if (t - lastCheck < TURNIN_CHECK_INTERVAL_S) continue;
                lastCheck = t;
                auto ti = AtTaker(); ti.npcFound = takerAlive;
                if (TurnInDue(ti)) { ++turnIns; done = true; break; }
                auto a = corpseTaker();
                a.takerBlocked = !takerAlive; a.haveItem = haveItem; a.casting = castUntil >= 0;
                a.attemptsSpent = attempts >= MAX_ACTIVATION_ATTEMPTS;
                switch (NextActivation(a))
                {
                    case ActivationStep::Activate: ++uses; ++attempts; castUntil = t + castS; break;
                    case ActivationStep::Recover: recovered = true; break;
                    default: break;
                }
            }
        };
        int uses = 0, turnIns = 0; bool recovered = false;
        run(true, true, 1.0, uses, turnIns, recovered);
        CHECK(uses == 1 && turnIns == 1 && !recovered);       // one use, then the hand-in
        run(true, true, 14.5, uses, turnIns, recovered);
        CHECK(uses == 1 && turnIns == 1 && !recovered);       // hibernated cadence too
        run(false, true, 1.0, uses, turnIns, recovered);
        CHECK(uses == MAX_ACTIVATION_ATTEMPTS && turnIns == 0 && recovered); // never wakes: bounded, then recovery
        run(true, false, 1.0, uses, turnIns, recovered);
        CHECK(uses == 0 && turnIns == 0 && recovered);        // no item: recovery at once
        CHECK(ActivationExhausted(MAX_ACTIVATION_ATTEMPTS) && !ActivationExhausted(MAX_ACTIVATION_ATTEMPTS - 1));
    }

    std::printf("%s %d/%d\n", failures ? "FAILED" : "OK", checks - failures, checks);
    return failures ? 1 : 0;
}
