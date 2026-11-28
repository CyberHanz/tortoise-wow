#include "../../modules/mod-playerbots/src/playerbot/QuestTravelSelection.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

using namespace ai::quest_travel_selection;

namespace
{
    bool Near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps * std::max(1.f, std::fabs(b)); }

    // Race and class masks as the core builds them (1 << (id - 1)).
    constexpr std::uint32_t HUMAN = 1u << 0, DWARF = 1u << 2, NIGHT_ELF = 1u << 3, GNOME = 1u << 6, HIGH_ELF = 1u << 9;
    constexpr std::uint32_t ALLIANCE = HUMAN | DWARF | NIGHT_ELF | GNOME | HIGH_ELF; // 589
    constexpr std::uint32_t WARRIOR = 1u << 0, PRIEST = 1u << 4;
}

int main()
{
    CHECK(ALLIANCE == 589u);

    // 1. MaxLevel 0 = no maximum (Player::CanTakeQuest).
    CHECK(PickupLevelAllowed(1, 1, 0));          // Coldridge/Northshire quests: MaxLevel 0. Was rejected.
    CHECK(PickupLevelAllowed(60, 1, 0));
    CHECK(!PickupLevelAllowed(1, 2, 0));         // MinLevel still applies
    CHECK(PickupLevelAllowed(20, 10, 20));
    CHECK(!PickupLevelAllowed(21, 10, 20));      // a real maximum still applies

    // 2. Race/class of the quest itself. Patos: level 1 High Elf priest.
    // 3116 "Simple Sigil": races 589, warrior only -> not for a priest.
    CHECK(!PickupRaceClassAllowed(ALLIANCE, HIGH_ELF, WARRIOR, PRIEST, false));
    // 3119 "Hallowed Sigil": races 589, priest -> race/class fine; the
    // prerequisite (456) is the core's per-quest check in IsActive.
    CHECK(PickupRaceClassAllowed(ALLIANCE, HIGH_ELF, PRIEST, PRIEST, false));
    // 3106 "Simple Rune": dwarves only.
    CHECK(!PickupRaceClassAllowed(DWARF, HIGH_ELF, WARRIOR, WARRIOR, false));
    // 179 "Dwarven Outfitters": races 589, no class.
    CHECK(PickupRaceClassAllowed(ALLIANCE, HIGH_ELF, 0, PRIEST, false));
    CHECK(PickupRaceClassAllowed(0, HIGH_ELF, 0, PRIEST, false));
    // In a group the per-quest "group or" check decides (a member may take it).
    CHECK(PickupRaceClassAllowed(DWARF, HIGH_ELF, WARRIOR, PRIEST, true));

    // 3. The pick-up fetch with quest id 0 must not filter.
    CHECK(QuestFetchEntries(0).empty());
    CHECK(QuestFetchEntries(3116).size() == 1 && QuestFetchEntries(3116)[0] == 3116);
    // Destinations are keyed by quest id. Before: entries = {0} matched nothing.
    std::vector<std::int32_t> const oldFilter = { 0 };
    CHECK(!EntryFilterAccepts(oldFilter, 179));
    CHECK(EntryFilterAccepts(QuestFetchEntries(0), 179));
    CHECK(EntryFilterAccepts(QuestFetchEntries(179), 179));
    CHECK(!EntryFilterAccepts(QuestFetchEntries(179), 3116));

    // Ranges: unchanged values, and the bounded fallback.
    CHECK(Near(PickupSearchRange(1), 2000.f));
    CHECK(Near(ActiveQuestRange(1), 5000.f));
    CHECK(Near(ActiveQuestRange(20), 31000.f));
    CHECK(Near(PickupFallbackRange(1), 5000.f));     // was 10,000 at every level
    CHECK(Near(PickupFallbackRange(8), 5800.f));
    CHECK(Near(PickupFallbackRange(11), PICKUP_FALLBACK_CAP));
    CHECK(Near(PickupFallbackRange(60), PICKUP_FALLBACK_CAP));

    // 4. Route length across maps: (a + p + b)^2, not a^2 + p^2 + b^2.
    CHECK(Near(RouteSqDistance(9.f, 0.f, 16.f), 49.f));          // 3 + 4 = 7, not 5
    CHECK(Near(RouteSqDistance(0.f, 0.f, 0.f), 0.f));
    CHECK(Near(RouteSqDistance(0.f, 10.f, 0.f), 100.f));
    CHECK(Near(RouteSqDistance(-1.f, 0.f, 4.f), 4.f));             // negative input treated as 0
    {
        // Dun Morogh -> Menethil (2,500 yd), boat (1,000), Auberdine -> Shadowglen (2,500).
        float const a = 2500.f, p = 1000.f, b = 2500.f;
        float const before = std::sqrt(a * a + p * p + b * b);    // ~3,674 yd: inside the 5,000 fallback
        float const after = std::sqrt(RouteSqDistance(a * a, p, b * b));
        CHECK(Near(after, 6000.f));
        CHECK(before < PickupFallbackRange(1) && after > PickupFallbackRange(1));
    }
    // Composition stays a route sum: leg + leg == RouteSqDistance(route1, 0, leg3).
    {
        float const route12 = RouteSqDistance(100.f * 100.f, 0.f, 200.f * 200.f);   // 300^2
        CHECK(Near(RouteSqDistance(route12, 0.f, 50.f * 50.f), 350.f * 350.f));
    }

    std::cout << "QuestTravelSelectionTest passed\n";
    return 0;
}
