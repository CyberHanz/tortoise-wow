#include <vector>
#include "../src/playerbot/CreatureWorkRespawn.h"

#include <cassert>
#include <type_traits>

using namespace ai::creature_work;

int main()
{
    assert(Applies(true, true, true, true));
    assert(!Applies(false, true, true, true));  // Forced or copied.
    assert(!Applies(true, false, true, true));  // Player-directed.
    assert(!Applies(true, true, false, true));  // Instance or battleground.
    assert(!Applies(true, true, true, false));  // GO or grind.

    Observation visit;
    assert(visit.NeedsPresenceQuery(false));
    visit.Observe(Availability::Empty, 50'000);
    assert(visit.Waiting(79'999));
    assert(!visit.Waiting(80'000));
    assert(!visit.Failed(80'000));
    assert(!visit.NeedsPresenceQuery(false));

    Point const current{0, 1};
    Point const next{0, 2};
    Memory memory;
    memory.Remember(next, 48'000);
    memory.Remember(current, 50'000);
    assert(Prefer({0, 20, 1}, {memory.Age(current, 80'000), 3, 2}));
    assert(Prefer({memory.Age(next, 80'000), 20, 1}, {memory.Age(current, 80'000), 3, 2}));
    assert(!memory.Age({1, 1}, 80'000));
    assert(!memory.Age({0, 1, 2}, 80'000));
    assert(!memory.Age(current, 140'000));
    static_assert(std::is_trivially_copyable_v<Memory>);
    auto const snapshot = memory;
    memory.Forget(current);
    assert(!memory.Age(current, 80'000));
    assert(snapshot.Age(current, 80'000));

    visit.Observe(Availability::Free, 80'000);
    assert(visit.NeedsPresenceQuery(false));
    assert(!visit.NeedsPresenceQuery(true));
    assert(!visit.Failed(89'999));
    assert(visit.Failed(90'000));
    visit.Observe(Availability::Tapped, 80'500);
    assert(!visit.Failed(81'000));
    assert(visit.Failed(110'500));
    visit.Observe(Availability::Empty, 81'100);
    assert(!visit.Waiting(110'500));
    assert(!visit.Failed(110'500));

    visit.Observe(Availability::Free, 112'000);
    visit.Observe(Availability::Unusable, 113'000);
    assert(!visit.Failed(142'999));
    assert(visit.Failed(143'000));
    visit.Observe(Availability::Free, 143'001);
    assert(!visit.Failed(143'001));

    for (std::uint32_t spawn = 10; spawn <= 14; ++spawn)
        memory.Remember({0, spawn}, spawn);
    assert(!memory.Age({0, 10}, 15));
    assert(memory.Age({0, 11}, 15));
    assert(memory.Age({0, 14}, 15));

    assert(Prefer({0, 20, Tie(1, 1)}, {0, 20, Tie(2, 1)}));
    assert(Prefer({0, 20, Tie(2, 2)}, {0, 20, Tie(1, 2)}));
    int unsafe = 1, firstSafe = 2, later = 3;
    std::vector<std::pair<int*, PointRank>> const ranked{{&unsafe, {}}, {&firstSafe, {}}, {&later, {}}};
    unsigned tried = 0;
    assert(FirstUsablePoint(ranked, [&](int* point) { ++tried; return *point != 1; }) == &firstSafe);
    assert(tried == 2);
    assert(FirstUsablePoint(ranked, [](int*) { return false; }) == nullptr);
}
