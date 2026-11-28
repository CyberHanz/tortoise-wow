// QUEST_TAKER_CONDITION_20261122 / TRAVEL_PREPARE_DIAG_20261122.
// Standalone contract for QuestTakerCondition.h (F4/F5) and TravelPrepareDiag.h (F3).
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestTakerConditionTest.cpp -o QuestTakerConditionTest
// Scenario names are generic: A = quest in the log, Q = auto-complete,
// repeatable chain step toward A (PrevQuestId = -A, giver == taker).
#include "playerbot/QuestTakerCondition.h"
#include "playerbot/QuestTravelRecovery.h"
#include "playerbot/TravelPrepareDiag.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace ai::quest_taker_condition;
namespace rec = ai::quest_travel_recovery;
namespace pd = ai::travel_prepare_diag;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

struct Point { int id; bool handIn; bool inLog; float dist; };

static int FirstPoint(std::vector<Point> points)
{
    std::sort(points.begin(), points.end(), [](Point const& a, Point const& b)
    { return ClassPointBefore(a.handIn, a.inLog, a.dist, b.handIn, b.inLog, b.dist); });
    return points.empty() ? -1 : points.front().id;
}

int main()
{
    // ---- F4a: auto-complete chain step toward A
    CHECK(AutoStepTargetNeedsStep(false, false, false));   // A INCOMPLETE: step stays (route kept)
    CHECK(!AutoStepTargetNeedsStep(false, true, false));   // A COMPLETE: step no longer needed
    CHECK(AutoStepTargetNeedsStep(false, true, true));     // A ended by a script-spawned GO: step still spawns it
    CHECK(!AutoStepTargetNeedsStep(true, false, false));   // A rewarded
    CHECK(!AutoStepTargetNeedsStep(true, true, true));

    // ---- F4b: taker condition
    CHECK(TakerConditionAcceptsRepeat(true, true));        // repeatable auto-complete: REWARD_REP accepted
    CHECK(!TakerConditionAcceptsRepeat(true, false));      // one-time auto-complete: unchanged
    CHECK(!TakerConditionAcceptsRepeat(false, true));      // normal repeatable quest: unchanged
    CHECK(!TakerConditionAcceptsRepeat(false, false));     // normal quest: unchanged

    // ---- F4c: class point order. Verification 1: COMPLETE A (in log, far)
    // before the invalid auto-complete taker Q (not in log, near).
    CHECK(FirstPoint({ { 1, true, false, 270.f }, { 2, true, true, 1700.f } }) == 2);
    // Verification 2: A INCOMPLETE -> no hand-in for A; Q's taker is still first.
    CHECK(FirstPoint({ { 1, true, false, 270.f }, { 3, false, true, 100.f } }) == 1);
    // Verification 3: ordinary hand-ins keep distance order; objectives after hand-ins.
    CHECK(FirstPoint({ { 4, true, true, 500.f }, { 5, true, true, 200.f } }) == 5);
    CHECK(FirstPoint({ { 6, false, true, 10.f }, { 7, true, true, 900.f } }) == 7);
    CHECK(FirstPoint({ { 8, false, true, 300.f }, { 9, false, false, 50.f } }) == 9); // objectives: distance only
    CHECK(ClassPointRank(true, true) == 0 && ClassPointRank(true, false) == 1 && ClassPointRank(false, true) == 2);
    CHECK(!ClassPointBefore(true, true, 5.f, true, true, 5.f)); // strict ordering

    // ---- F5a: retrip classification of a taker step
    CHECK(ClassifyTakerStep(true, true, false, false, false) == TakerStep::Open);    // complete, not rewarded
    CHECK(ClassifyTakerStep(true, true, true, false, false) == TakerStep::Done);     // rewarded
    CHECK(ClassifyTakerStep(true, false, true, false, false) == TakerStep::Done);    // repeatable rewarded (NONE)
    CHECK(ClassifyTakerStep(true, false, false, false, false) == TakerStep::Done);   // old rule for known rows kept
    // Verification 4: a quest that is not in the log is never a success.
    CHECK(ClassifyTakerStep(false, false, false, false, false) == TakerStep::Unknown);
    CHECK(ClassifyTakerStep(false, false, false, true, false) == TakerStep::Unknown);
    CHECK(ClassifyTakerStep(false, false, false, true, true) == TakerStep::Open);    // auto-complete, rewardable now
    CHECK(ClassifyTakerStep(false, false, false, false, true) == TakerStep::Unknown);

    // ---- F5b: failed taker selection
    CHECK(IsTakerConditionFailure(true, false, true));
    CHECK(!IsTakerConditionFailure(true, true, false));    // destination inactive (e.g. handed in): no failure
    CHECK(!IsTakerConditionFailure(true, false, false));   // condition holds
    CHECK(!IsTakerConditionFailure(false, false, true));   // giver/objective: unchanged

    // ---- F5b + quest_travel_recovery: time-bounded suppression
    {
        rec::Memory memory;
        rec::Settings const settings;
        rec::Key const key{ 100, 200, rec::Kind::Taker };
        std::uint32_t now = 1000;
        CHECK(memory.Note(key, rec::Failure::ConditionFalse, now, settings) == 0); // hysteresis: 1st failure
        CHECK(!memory.IsSuppressed(key, now));
        std::uint32_t const first = memory.Note(key, rec::Failure::ConditionFalse, now + 1000, settings);
        CHECK(first == settings.baseSuppressMs);
        CHECK(memory.IsSuppressed(key, now + 2000));
        CHECK(memory.AnySuppressed(100, rec::Kind::Taker, now + 2000));
        CHECK(!memory.AnySuppressed(100, rec::Kind::Giver, now + 2000));
        CHECK(!memory.IsSuppressed(key, now + 1000 + first + 1));                  // bounded: valid again
        now += 1000 + first + 10;
        memory.Note(key, rec::Failure::ConditionFalse, now, settings);
        std::uint32_t const second = memory.Note(key, rec::Failure::ConditionFalse, now + 1, settings);
        CHECK(second == 2 * settings.baseSuppressMs && second <= settings.maxSuppressMs);
        memory.Arrived(key);                                                        // reached: forgotten
        CHECK(!memory.IsSuppressed(key, now + 2));
        rec::Key const other{ 101, 200, rec::Kind::Taker };
        CHECK(!memory.IsSuppressed(other, now + 2));                                // other quest of same npc unaffected
    }

    // ---- F3: PREPARE diagnostics
    CHECK(pd::ClassifySearch(false, false) == pd::SearchState::None);
    CHECK(pd::ClassifySearch(false, true) == pd::SearchState::None);
    CHECK(pd::ClassifySearch(true, false) == pd::SearchState::Running);
    CHECK(pd::ClassifySearch(true, true) == pd::SearchState::Ready);
    CHECK(std::strstr(pd::SearchStateText(pd::SearchState::Running), "running"));
    CHECK(std::strstr(pd::SearchStateText(pd::SearchState::Ready), "not yet consumed"));
    CHECK(std::strstr(pd::SearchStateText(pd::SearchState::None), "consumed"));
    CHECK(pd::PrepareElapsedSec(-2386000) == 2386);
    CHECK(pd::PrepareElapsedSec(0) == 0);
    CHECK(pd::PrepareElapsedSec(5000) == 0);
    CHECK(std::strstr(pd::DestinationLabel(true, false), "Previous destination"));
    CHECK(std::strcmp(pd::DestinationLabel(true, true), "Destination: ") == 0);
    CHECK(std::strcmp(pd::DestinationLabel(false, false), "Destination: ") == 0);

    std::printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
