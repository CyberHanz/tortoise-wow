// Standalone C++17 test. Add modules/mod-playerbots/src/playerbot to the include path.
#include "DeathLoopGuard.h"
#include "ResurrectionSickness.h"
#include "AiValueMemo.h"
#include "CorpseReclaimSafety.h"

#include <cassert>

static void TestSameDecisionReclaimSafety()
{
    using namespace ai;
    int bot, map, otherBot, otherMap;
    ReclaimSafetyKey const key{&bot, &map, 2, 3, 42, 100, 1, 10, 2, true, true, 1.0f, 3.0f, 4.0f, 5.0f};
    ReclaimSafetyObservation observation;
    auto record = [&](bool safe)
    {
        value_memo::OnExecute();
        observation.Record(key, safe, value_memo::DecisionEpoch(), value_memo::ExecutionSerial());
        value_memo::OnExecute();
    };
    auto take = [&](ReclaimSafetyKey const& current)
    {
        return observation.Take(current, value_memo::DecisionEpoch(), value_memo::ExecutionSerial());
    };

    {
        value_memo::Window decision;
        record(true);
        auto changed = key;
        changed.z += 1.0f;
        assert(!take(changed).has_value());
        changed = key;
        changed.phase += 1;
        assert(!take(changed).has_value());
        changed = key;
        changed.bot = &otherBot;
        assert(!take(changed).has_value());
        changed = key;
        changed.map = &otherMap;
        assert(!take(changed).has_value());
        changed = key;
        changed.corpse += 1;
        assert(!take(changed).has_value());
        changed = key;
        changed.ghost = false;
        assert(!take(changed).has_value());
        assert(take(key) == true);
        assert(!take(key).has_value());

        record(false);
        assert(take(key) == false);
        record(true);
        value_memo::OnExecute();
        assert(!take(key).has_value());

        record(true);
        { value_memo::Window nested; }
        assert(!take(key).has_value());
        record(true);
    }
    assert(!take(key).has_value());
    {
        value_memo::Window nextDecision;
        assert(!take(key).has_value());
    }
}

static void TestCorpseRunStaysLatched()
{
    ai::DeathLoopState recovery;
    recovery.BeginRecovery(42, 100);
    assert(recovery.ContinueCorpseFallback(90.0f, 100));
    assert(recovery.ContinueCorpseFallback(90.0f, 129));
    assert(!recovery.ContinueCorpseFallback(90.0f, 130));
    assert(recovery.IsCorpseFallbackExhausted());
    assert(recovery.NeedsHealerAfterCorpseFailure());

    recovery.NoteHealerFailure(130, true);
    recovery.ObserveCorpseRetry(true);
    recovery.ObserveCorpseRetry(false);
    recovery.ObserveCorpseRetry(true);
    assert(!recovery.IsCorpseFallbackActive());
    assert(recovery.IsCorpseFallbackExhausted());
    assert(!recovery.CanRetryHealer(139));
    assert(recovery.CanRetryHealer(140));
    assert(recovery.CanReclaimAfterUnsafeHealer(139));
    assert(!recovery.CanReclaimAfterUnsafeHealer(140));

    recovery.BeginRecovery(43, 200);
    assert(recovery.ContinueCorpseFallback(4.0f, 200, true));
    assert(recovery.ContinueCorpseFallback(4.0f, 400, true));
    assert(!recovery.NeedsHealerAfterCorpseFailure());

    recovery.NoteHealerWalk();
    assert(recovery.HealerWalkActive());
    recovery.NoteCorpseWalk();
    assert(!recovery.HealerWalkActive());

    recovery.BeginRecovery(45, 300);
    assert(recovery.ContinueCorpseFallback(100.0f, 300));
    recovery.NoteCorpseMove(true, 340);
    assert(recovery.ContinueCorpseFallback(120.0f, 360));
    assert(!recovery.NeedsHealerAfterCorpseFailure());
    recovery.NoteHealerFailure(210);
    assert(!recovery.IsCorpseFallbackActive());
}

int main()
{
    TestSameDecisionReclaimSafety();
    TestCorpseRunStaysLatched();
    ai::DeathLoopState recovery;
    recovery.BeginRecovery(42, 100);
    recovery.NoteCorpseMove(false);
    assert(!recovery.NeedsHealerAfterCorpseFailure());
    assert(!recovery.IsSpiritHealerCommitted());
    recovery.NoteCorpseMove(true);
    recovery.NoteCorpseMove(false);
    assert(!recovery.NeedsHealerAfterCorpseFailure());
    recovery.NoteCorpseMove(false);
    assert(recovery.NeedsHealerAfterCorpseFailure());
    recovery.NoteHealerFailure(110);
    assert(!recovery.IsCorpseFallbackActive());

    recovery.CommitSpiritHealer();
    assert(!recovery.ContinueCorpseFallback(90.0f, 111));
    assert(recovery.IsSpiritHealerCommitted());
    recovery.NoteHealerFailure(111, true);
    assert(!recovery.IsCorpseFallbackActive());
    assert(recovery.CanReclaimAfterUnsafeHealer(120));
    assert(!recovery.CanReclaimAfterUnsafeHealer(121));

    recovery.BeginRecovery(42, 200);
    assert(recovery.ContinueCorpseFallback(90.0f, 200));
    assert(recovery.ContinueCorpseFallback(80.0f, 220));
    assert(recovery.ContinueCorpseFallback(80.0f, 249));
    assert(!recovery.ContinueCorpseFallback(80.0f, 250));
    assert(recovery.NeedsHealerAfterCorpseFailure());

    ai::DeathLoopConfig config;
    recovery.NoteHealerWalk();
    recovery.OnDeath(0, 0.0f, 0.0f, 260, nullptr, config);
    assert(!recovery.IsSpiritHealerCommitted());
    assert(!recovery.NeedsHealerAfterCorpseFailure());
    assert(!recovery.HealerWalkActive());
    assert(!recovery.MatchesRecovery(42, 200));

    using namespace ai::resurrection_sickness;
    assert(!ActivityBlocked(true, true, true));
    assert(!ActivityBlocked(false, false, true));
    assert(!ActivityBlocked(true, false, false));
    assert(ActivityBlocked(true, false, true));
    assert(TravelPurposeBlocked((1u << 0) | (1u << 12) | (1u << 18)));
    assert(!TravelPurposeBlocked((1u << 6) | (1u << 7) | (1u << 8) | (1u << 9) | (1u << 10) | (1u << 11)));

    assert(CombatStartAllowed(false, false, true));
    assert(!CombatStartAllowed(true, false, true));
    assert(CombatStartAllowed(true, true, true));
    assert(!CombatStartAllowed(true, false, false));
    assert(DefensiveTargetAllowed(false, false));
    assert(!DefensiveTargetAllowed(true, false));
    assert(DefensiveTargetAllowed(true, true));
    assert(!RetreatHasPriority(false, true));
    assert(!RetreatHasPriority(true, false));
    assert(RetreatHasPriority(true, true));
    assert(VoluntaryMoveSuppressed(true, false, false));
    assert(!VoluntaryMoveSuppressed(true, true, false));
    assert(!VoluntaryMoveSuppressed(true, false, true));
    assert(!VoluntaryMoveSuppressed(false, false, false));
}
