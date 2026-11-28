// Standalone C++17 test. Add modules/mod-playerbots/src to the include path.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/ClassQuestPriorityTest.cpp -o ClassQuestPriorityTest
#include "playerbot/ClassQuestPriority.h"

#include <cassert>

// Ravanne, level 16, quest 1598 incomplete (status 3) and spell 688 missing.
// An ordinary quest 319 point is not a hand-in and must not win when the
// extra walk is more than the missing-spell detour.

int main()
{
    using namespace ai::class_quest_priority;

    assert(RewardSpellMissing(688, false, 0, true));
    assert(!RewardSpellMissing(688, true, 0, true));
    assert(!RewardSpellMissing(0, false, 0, false));
    assert(RewardSpellMissing(0, true, 688, false));

    // Standing by snow leopards (40 yd) while the tome is 4000 yd the other
    // way: separation is about the sum, detour about 80. Missing spell, and
    // the ordinary trip is the one already selected: still go to the class quest.
    assert(DetourYards(40.f, 4000.f, 4040.f) > DetourBudget(true, false, true));
    assert(PreferClassPoint(false, false, false, true, 40.f, 4000.f, 4040.f, true, false, true));

    // The ordinary point is on the way to the tome. Do it, even with the spell missing.
    assert(DetourYards(30.f, 4000.f, 3970.f) == 0.f);
    assert(!PreferClassPoint(false, false, false, true, 30.f, 4000.f, 3970.f, true, false, false));

    // A finished class quest is handed in before a nearby ordinary objective.
    assert(PreferClassPoint(false, false, true, false, 20.f, 800.f, 820.f, false, false, true));

    // No other point: the class objective is the trip.
    assert(PreferClassPoint(false, false, false, true, -1.f, 2500.f, 2500.f, true, false, false));

    // A player order and a focus list that names something else win.
    assert(!PreferClassPoint(true, false, true, false, 20.f, 800.f, 820.f, true, false, false));
    assert(!PreferClassPoint(false, true, true, false, 20.f, 800.f, 820.f, true, false, false));

    // Spell already known: a moderate ordinary detour is allowed, and the
    // current ordinary trip sticks a little harder.
    assert(DetourBudget(false, false, true) == kDetourYards + kStickYards);
    assert(!PreferClassPoint(false, false, false, true, 100.f, 4000.f, 4050.f, false, false, true));
    // Same geometry once the class trip is the current one: stay on it.
    assert(PreferClassPoint(false, false, false, true, 100.f, 4000.f, 4050.f, false, true, false));

    // Nothing class-related: leave the ordinary choice.
    assert(!PreferClassPoint(false, false, false, false, 40.f, 0.f, 0.f, false, false, true));

    return 0;
}
