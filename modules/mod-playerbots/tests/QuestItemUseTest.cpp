// QUEST_ITEM_USE_20261122: pure rules of playerbot/QuestItemUse.h.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestItemUseTest.cpp && ./a.out
#include <string>
#include "playerbot/QuestItemUse.h"

#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai::quest_item_use;

static void ScriptTargets()
{
    // gameobject rows match negative entries, creature/dead rows positive ones
    CHECK(ScriptTargetMatches(kTargetGameObject, 500, -500));
    CHECK(!ScriptTargetMatches(kTargetGameObject, 500, 500));
    CHECK(ScriptTargetMatches(kTargetCreature, 77, 77));
    CHECK(ScriptTargetMatches(kTargetDead, 77, 77));
    CHECK(!ScriptTargetMatches(kTargetDead, 77, -77));
    CHECK(!ScriptTargetMatches(9, 77, 77));
    CHECK(!ScriptTargetMatches(kTargetCreature, 0, 0));
    CHECK(SignedTarget(kTargetGameObject, 12) == -12);
    CHECK(SignedTarget(kTargetCreature, 12) == 12);
    CHECK(SignedTarget(kTargetCreature, 0) == 0);

    // corpse vs living state (core CheckScriptTargeting)
    CHECK(TargetStateOk(kTargetDead, false, true));
    CHECK(!TargetStateOk(kTargetDead, true, false));
    CHECK(TargetStateOk(kTargetCreature, true, false));
    CHECK(!TargetStateOk(kTargetCreature, false, true));
    CHECK(TargetStateOk(kTargetGameObject, false, false));
    CHECK(SearchCorpse(kTargetDead) && !SearchCorpse(kTargetCreature));

    // stand range: never beyond the spell, never beyond 8 yards
    CHECK(ScriptUseRange(30.f, 5.f) == kScriptStandYards);
    CHECK(ScriptUseRange(5.f, 5.f) == 5.f);
    CHECK(ScriptUseRange(0.f, 5.f) == 5.f);
    CHECK(ScriptUseRange(0.f, 0.f) == 0.f);
}

static void LinkSelection()
{
    // direct link to a spawned target is kept
    CHECK(KeepLink(true, true, true, false));
    // indirect: only while the objective entry has no spawn of its own
    CHECK(KeepLink(false, false, true, false));
    CHECK(!KeepLink(false, true, true, false));
    // a target without spawns is never a destination
    CHECK(!KeepLink(true, true, false, false));
    CHECK(!KeepLink(false, false, false, false));
    // ritual / lock key objectives stay with their own registry
    CHECK(!KeepLink(true, true, true, true));
    CHECK(!KeepLink(false, false, true, true));

    ScriptLink link;
    CHECK(!link.Valid());
    link.questId = 1; link.objective = 0; link.itemId = 2; link.spellId = 3; link.target = -4; link.range = 8.f;
    CHECK(link.Valid());
    link.objective = 4;
    CHECK(!link.Valid());
}

static void StartItems()
{
    CHECK(StartItemUsable(10, true, true, false, false, false));
    CHECK(!StartItemUsable(0, true, true, false, false, false));
    CHECK(!StartItemUsable(10, false, true, false, false, false));   // level / prev quest
    CHECK(!StartItemUsable(10, true, false, false, false, false));   // log full
    CHECK(!StartItemUsable(10, true, true, true, false, false));     // real player master decides
    CHECK(!StartItemUsable(10, true, true, false, true, false));     // combat
    CHECK(!StartItemUsable(10, true, true, false, false, true));     // cooling down

    CHECK(StartItemReserved(10, false, false, true));
    CHECK(!StartItemReserved(10, true, false, true));    // already taken: the item follows the quest's own rules
    CHECK(!StartItemReserved(10, false, true, true));    // rewarded
    CHECK(!StartItemReserved(10, false, false, false));  // wrong class / race
    CHECK(!StartItemReserved(0, false, false, true));
    CHECK(ForgetAfterStart(true) && !ForgetAfterStart(false));
}

static void Followers()
{
    // WORK always
    CHECK(ItemUseStatusAllowed(true, false, false, 100.f, 8.f));
    // follower of a bot leader, already in range
    CHECK(ItemUseStatusAllowed(false, true, false, 5.f, 8.f));
    // follower out of range: no use, and no move for it
    CHECK(!ItemUseStatusAllowed(false, true, false, 9.f, 8.f));
    CHECK(!MayMoveForUse(false));
    CHECK(MayMoveForUse(true));
    // not a follower, not WORK
    CHECK(!ItemUseStatusAllowed(false, false, false, 1.f, 8.f));
    // a real player's bot obeys the player
    CHECK(!ItemUseStatusAllowed(false, true, true, 1.f, 8.f));
    // unknown distance
    CHECK(!ItemUseStatusAllowed(false, true, false, -1.f, 8.f));
}

static void Memory()
{
    std::time_t t = 1000;

    // first cast waits for credit, credit resets everything
    {
        Attempt a;
        CHECK(Record(a, true, 0, t, false) == Outcome::Attempted);
        CHECK(Record(a, true, 1, t + 10, false) == Outcome::Progress);
        CHECK(a.strikes == 0 && a.cycle == 0 && !CoolingDown(a, t + 10));
    }

    // three spaced failures -> cooldown 5 min
    {
        Attempt a;
        CHECK(Record(a, false, 0, t, false) == Outcome::Strike);
        CHECK(Record(a, false, 0, t + 10, false) == Outcome::Strike);
        CHECK(Record(a, false, 0, t + 20, false) == Outcome::Cooldown);
        CHECK(CoolingDown(a, t + 20 + kBackoff1 - 1));
        CHECK(!CoolingDown(a, t + 20 + kBackoff1));
    }

    // failures inside the spacing window count once
    {
        Attempt a;
        Record(a, false, 0, t, false);
        Record(a, false, 0, t + 1, false);
        Record(a, false, 0, t + 2, false);
        CHECK(a.strikes == 1 && a.cycle == 0);
    }

    // a cast that went through twice without credit is a strike
    {
        Attempt a;
        CHECK(Record(a, true, 0, t, false) == Outcome::Attempted);
        CHECK(Record(a, true, 0, t + 10, false) == Outcome::Strike);
    }

    // backoff grows; a class quest is capped, never rested for hours
    CHECK(BackoffSeconds(1, false) == kBackoff1);
    CHECK(BackoffSeconds(2, false) == kBackoff2);
    CHECK(BackoffSeconds(3, false) == kBackoff3);
    CHECK(BackoffSeconds(4, false) == kRestSeconds);
    CHECK(BackoffSeconds(9, true) == kClassQuestCap);
    CHECK(kClassQuestCap == kRestSeconds);

    {
        Attempt cls, other;
        std::time_t now = t;
        for (int cycle = 0; cycle < 5; ++cycle)
            for (uint32 s = 0; s < kStrikesPerCycle; ++s)
            {
                now += 10;
                Record(cls, false, 0, now, true);
                Record(other, false, 0, now, false);
            }
        CHECK(cls.cycle == 5 && other.cycle == 5);
        CHECK(cls.until - now == std::time_t(kClassQuestCap));
        CHECK(other.until - now == std::time_t(kRestSeconds));
    }

    // keys keep quest, objective and item apart
    CHECK(Key(1, 0, 5) != Key(1, 1, 5));
    CHECK(Key(1, 0, 5) != Key(2, 0, 5));
    CHECK(Key(1, kStartObjective, 5) != Key(1, 0, 5));
    CHECK((Key(123, 3, 77) >> 36) == 123);
    CHECK(((Key(123, 3, 77) >> 32) & 0xF) == 3);
}

static void Remember()
{
    CHECK(RememberFailures(-5, false));   // gameobject use point
    CHECK(RememberFailures(5, true));     // corpse use point
    CHECK(!RememberFailures(5, false));   // living creature: stays a kill
}

// QUEST_ITEM_CAST_STOP_20261122
static void CastStop()
{
    std::time_t t = 5000;

    // waiting reasons never strike and never start a cooldown
    for (UseReason r : { UseReason::ItemCooldown, UseReason::Moving, UseReason::InProgress,
             UseReason::NotReady, UseReason::SummonAlive })
    {
        Attempt a;
        for (int i = 0; i < 20; ++i)
            CHECK(Record(a, r, 0, t + i * 10, true, 180) == Outcome::Waiting);
        CHECK(a.strikes == 0 && a.cycle == 0 && !CoolingDown(a, t + 500));
        CHECK(IsWaitReason(r));
    }
    CHECK(!IsWaitReason(UseReason::SpellFailed) && !IsWaitReason(UseReason::NoTarget) &&
          !IsWaitReason(UseReason::NoItem) && !IsWaitReason(UseReason::Interrupted) && !IsWaitReason(UseReason::Cast));

    // the Binding pattern: cast, item cooldown while the summon lives, kill = progress
    {
        Attempt a;
        CHECK(Record(a, UseReason::Cast, 1, t, true, 180) == Outcome::Attempted);
        CHECK(Record(a, UseReason::ItemCooldown, 1, t + 6, true, 180) == Outcome::Waiting);
        CHECK(Record(a, UseReason::SummonAlive, 1, t + 7, true, 180) == Outcome::Waiting);
        CHECK(Record(a, UseReason::ItemCooldown, 2, t + 30, true, 180) == Outcome::Progress);
        CHECK(a.strikes == 0 && a.interrupts == 0);
    }

    // a new cast inside the item cooldown = the previous cast never finished:
    // one strike per kInterruptsPerStrike, not one per cast
    {
        Attempt a;
        CHECK(Record(a, UseReason::Cast, 0, t, false, 180) == Outcome::Attempted);
        for (uint32 i = 1; i < kInterruptsPerStrike; ++i)
            CHECK(Record(a, UseReason::Cast, 0, t + i * 15, false, 180) == Outcome::Waiting);
        CHECK(Record(a, UseReason::Cast, 0, t + kInterruptsPerStrike * 15, false, 180) == Outcome::Strike);
        CHECK(a.strikes == 1 && a.interrupts == 0 && a.castPending);
    }

    // explicit interruptions count the same way
    {
        Attempt a;
        for (uint32 i = 1; i < kInterruptsPerStrike; ++i)
            CHECK(Record(a, UseReason::Interrupted, 0, t + i * 10, false, 180) == Outcome::Waiting);
        CHECK(Record(a, UseReason::Interrupted, 0, t + 100, false, 180) == Outcome::Strike);
    }

    // a finished cast (outside the cooldown) without credit is a real strike
    {
        Attempt a;
        CHECK(Record(a, UseReason::Cast, 0, t, false, 180) == Outcome::Attempted);
        CHECK(Record(a, UseReason::Cast, 0, t + 200, false, 180) == Outcome::Strike);
    }

    // real refusals still strike and cool down
    {
        Attempt a;
        CHECK(Record(a, UseReason::SpellFailed, 0, t, false, 180) == Outcome::Strike);
        CHECK(Record(a, UseReason::NoTarget, 0, t + 10, false, 180) == Outcome::Strike);
        CHECK(Record(a, UseReason::SpellFailed, 0, t + 20, false, 180) == Outcome::Cooldown);
    }

    // a waiting line does not move the strike spacing clock
    {
        Attempt a;
        Record(a, UseReason::SpellFailed, 0, t, false, 0);
        Record(a, UseReason::Moving, 0, t + 1, false, 0);
        CHECK(a.last == t);
    }

    // old bool form unchanged
    {
        Attempt a;
        CHECK(Record(a, true, 0, t, false) == Outcome::Attempted);
        CHECK(Record(a, true, 0, t + 10, false) == Outcome::Strike);
    }

    // diagnostics throttle
    {
        Attempt a;
        CHECK(LogWaiting(a, UseReason::ItemCooldown, t));
        CHECK(!LogWaiting(a, UseReason::ItemCooldown, t + 1));
        CHECK(LogWaiting(a, UseReason::Moving, t + 2));
        CHECK(LogWaiting(a, UseReason::Moving, t + 2 + kWaitLogSeconds));
    }

    // stop first, keep the cast time, protect the cast
    CHECK(MustStopBeforeCast(true, false) && MustStopBeforeCast(false, true) && !MustStopBeforeCast(false, false));
    CHECK(KeepCastDuration(5000, 1500) == 5000 && KeepCastDuration(0, 1500) == 1500);
    CHECK(ProtectQuestItemCast(true, false, false, false, false, false));
    CHECK(!ProtectQuestItemCast(false, false, false, false, false, false));
    CHECK(!ProtectQuestItemCast(true, true, false, false, false, false));   // player order
    CHECK(!ProtectQuestItemCast(true, false, true, false, false, false));   // reaction
    CHECK(!ProtectQuestItemCast(true, false, false, true, false, false));   // combat
    CHECK(!ProtectQuestItemCast(true, false, false, false, true, false));   // real player
    CHECK(!ProtectQuestItemCast(true, false, false, false, false, true));   // real player's bot

    // kill first: gameobject (or other creature) use point, open kill objective, creature here
    CHECK(KillSummonedFirst(-30, 77, true, true));
    CHECK(KillSummonedFirst(55, 77, true, true));
    CHECK(!KillSummonedFirst(77, 77, true, true));   // the item is used on that creature itself
    CHECK(!KillSummonedFirst(-30, 0, true, true));   // gameobject objective
    CHECK(!KillSummonedFirst(-30, 77, false, true)); // objective done
    CHECK(!KillSummonedFirst(-30, 77, true, false)); // nothing alive
    CHECK(ActiveKillEntry(-30, 77) == 77 && ActiveKillEntry(55, 77) == 77 && ActiveKillEntry(-30, 0) == 0);

    CHECK(std::string(ReasonName(UseReason::ItemCooldown)) == "cooldown");
    CHECK(std::string(OutcomeName(Outcome::Waiting)) == "wait");
}

// QUEST_ITEM_KILL_HANDOFF_20261122: native kill versus cast/corpse objectives,
// and the live post-credit gate (including stale triggers / direct requests).
static void KillHandoff()
{
    CHECK(NeedsKill(true, false, 77, 0, 0, 1));
    CHECK(NeedsKill(true, false, 77, 0, 2, 3));
    CHECK(!NeedsKill(true, false, 77, 0, 3, 3));
    CHECK(!NeedsKill(true, false, 77, 0, 4, 3));
    CHECK(!NeedsKill(true, false, 77, 0, 0, 0));
    CHECK(!NeedsKill(false, false, 77, 0, 0, 1));
    CHECK(!NeedsKill(true, true, 77, 0, 0, 1));
    CHECK(!NeedsKill(true, false, -77, 0, 0, 1));
    CHECK(!NeedsKill(true, false, 0, 0, 0, 1));
    CHECK(!NeedsKill(true, false, 77, 100, 0, 1)); // ReqSpell: item use, not a native kill
    CHECK(ObjectiveOpen(true, false, 1, 1, 0, 1));
    CHECK(!ObjectiveOpen(true, false, 1, 1, 1, 1));
    CHECK(ObjectiveOpen(true, false, 0, 1, 1, 1)); // other item mechanisms keep their requirements
    CHECK(!ObjectiveOpen(false, false, 0, 1, 0, 1));
    CHECK(!ObjectiveOpen(true, true, 0, 1, 0, 1));
    CHECK(ActiveKillEntry(77, 77) == 77);
    CHECK(ActiveKillEntry(55, 0) == 55); // creature loot trip remains its own entry
    CHECK(PreferKillTarget(true, false, 30.f, 2.f)); // summon before nearer unrelated quest mob
    CHECK(!PreferKillTarget(false, true, 2.f, 30.f));
    CHECK(PreferKillTarget(true, true, 10.f, 20.f));
    CHECK(!PreferKillTarget(true, true, 20.f, 10.f));
    CHECK(PreferKillTarget(false, false, 10.f, 20.f));
}

int main()
{
    ScriptTargets();
    LinkSelection();
    StartItems();
    Followers();
    Memory();
    Remember();
    CastStop();
    KillHandoff();
    std::printf(failures ? "QuestItemUseTest: %d FAILED\n" : "QuestItemUseTest: all passed\n", failures);
    return failures ? 1 : 0;
}
