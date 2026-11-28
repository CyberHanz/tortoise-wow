// LOOT_SOURCE_DIAG_20261108: standalone test for the throttle in
// LootSourceDiag.h (diagnostics only). Numbers are test data; the code has
// no quest, item or creature ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/LootSourceDiagTest.cpp
#include "playerbot/LootSourceDiag.h"
#include <cstdio>
#include <string_view>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai::loot_source_diag;

int main()
{
    Throttle t;
    std::uint32_t const now = 1000;
    std::uint64_t const k = Key(7, 42);
    CHECK(k == ((std::uint64_t(7) << 32) | 42u));
    CHECK(Key(7, 42) != Key(42, 7));                       // bot and corpse not swapped

    // ---- gate cache
    Entry& e = t.Get(k, now);
    CHECK(!Throttle::GateFresh(e, now));
    Throttle::SetGate(e, true, 6395, 16333, now);
    CHECK(Throttle::GateFresh(e, now + GATE_TTL_MS - 1));
    CHECK(!Throttle::GateFresh(e, now + GATE_TTL_MS));
    CHECK(e.questId == 6395 && e.itemId == 16333);
    Entry& other = t.Get(Key(7, 43), now);
    Throttle::SetGate(other, false, 6395, 16333, now);
    CHECK(!other.source && other.questId == 0 && other.itemId == 0);

    // ---- per stage, per outcome
    std::uint32_t const notTapped = OutcomeHash("rejected_not_tapped");
    std::uint32_t const accepted = OutcomeHash("accepted");
    CHECK(notTapped != accepted);
    CHECK(Throttle::ShouldLog(e, StageRefresh, notTapped, now));           // first line
    CHECK(!Throttle::ShouldLog(e, StageRefresh, notTapped, now + 100));    // same outcome: quiet
    CHECK(!Throttle::ShouldLog(e, StageRefresh, notTapped, now + LOG_INTERVAL_MS - 1));
    CHECK(Throttle::ShouldLog(e, StageRefresh, notTapped, now + LOG_INTERVAL_MS)); // interval over
    CHECK(Throttle::ShouldLog(e, StageRefresh, accepted, now + LOG_INTERVAL_MS + 1)); // changed outcome
    CHECK(Throttle::ShouldLog(e, StageAddLoot, accepted, now + LOG_INTERVAL_MS + 1)); // other stage independent
    CHECK(Throttle::ShouldLog(e, StageOpen, OutcomeHash("not_started"), now));
    CHECK(!Throttle::ShouldLog(e, StageOpen, OutcomeHash("not_started"), now + 5000));
    CHECK(Throttle::ShouldLog(e, StageOpen, OutcomeHash("pending_loot_sent"), now + 5000));
    CHECK(!Throttle::ShouldLog(e, StageCount, accepted, now));

    // ---- other bot on the same corpse logs on its own
    Entry& bot2 = t.Get(Key(8, 42), now);
    CHECK(Throttle::ShouldLog(bot2, StageRefresh, notTapped, now));

    // ---- getMSTime wrap
    Entry& w = t.Get(Key(9, 1), 0xFFFFFF00u);
    CHECK(Throttle::ShouldLog(w, StageSelect, accepted, 0xFFFFFF00u));
    CHECK(!Throttle::ShouldLog(w, StageSelect, accepted, 0x00000010u));    // 272 ms later
    CHECK(Since(0x00000010u, 0xFFFFFF00u) == 0x110u);

    // ---- bounded size
    Throttle big;
    for (std::uint32_t i = 0; i < MAX_ENTRIES; ++i)
        big.Get(Key(1, i), 0);
    CHECK(big.Size() == MAX_ENTRIES);
    big.Get(Key(2, 1), ENTRY_TTL_MS);                       // all old: pruned
    CHECK(big.Size() == 1);
    Throttle fresh;
    for (std::uint32_t i = 0; i < MAX_ENTRIES; ++i)
        fresh.Get(Key(1, i), 10);
    fresh.Get(Key(2, 1), 20);                                // nothing old: cleared, never unbounded
    CHECK(fresh.Size() <= MAX_ENTRIES);
    fresh.Get(Key(1, 5), 30);                                // existing key: no prune
    CHECK(fresh.Size() <= MAX_ENTRIES);

    CHECK(std::string_view(StageName(StageResponse)) == "response");

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
