// TEMPLATE_RANGE_C1_20261025: standalone contract for the template-range helpers.
// g++ -std=c++17 -Wall -Wextra -I src tests/TemplateRangeC1Test.cpp -o TemplateRangeC1Test
// Wiring (shim, values, TravelMgr, consumers) is checked by tests/TemplateRangeC1WiringTest.js.
#include "playerbot/TemplateRange.h"

#include <algorithm>
#include <cstdio>
#include <list>
#include <set>
#include <vector>

using namespace ai::template_range;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } else std::printf("PASS %s\n", #c); } while (0)

// Tortoise-like sorted template ids (real maxima from the world DB).
static std::vector<std::uint32_t> const kGo = { 1, 31, 1617, 179832, 199999, 200000, 200001, 2000000, 7000035 };
static std::vector<std::uint32_t> const kCreature = { 1, 3, 99999, 100000, 100001, 2509000 };

// Old fixed-range loop: entry < bound, only ids that exist.
static std::vector<std::uint32_t> LegacyLoop(std::vector<std::uint32_t> const& ids, std::uint32_t bound)
{
    std::vector<std::uint32_t> out;
    for (std::uint32_t id : ids)
        if (id < bound)
            out.push_back(id);
    return out;
}

int main()
{
    // Thresholds keep the old values (legacy RNDBOT compatibility only).
    CHECK(kLegacyRndbotCreatureBound == 100000);
    CHECK(kLegacyRndbotGameObjectBound == 200000);
    CHECK(kLegacyRndbotItemBound == 100000);

    // Boundaries.
    CHECK(IsLegacyCreatureEntry(99999));
    CHECK(!IsLegacyCreatureEntry(100000));
    CHECK(IsLegacyGameObjectEntry(199999));
    CHECK(!IsLegacyGameObjectEntry(200000));
    CHECK(IsLegacyItemEntry(99999));
    CHECK(!IsLegacyItemEntry(100000));

    // Signed travel entries: creatures positive, gameobjects negative.
    CHECK(IsLegacySignedEntry(0));
    CHECK(IsLegacySignedEntry(99999));
    CHECK(!IsLegacySignedEntry(100000));
    CHECK(IsLegacySignedEntry(-199999));
    CHECK(!IsLegacySignedEntry(-200000));
    CHECK(!IsLegacySignedEntry(-7000035));
    CHECK(!IsLegacySignedEntry(INT32_MIN));

    // Legacy loop + extension = every existing template, no overlap, legacy part unchanged.
    {
        auto legacy = LegacyLoop(kGo, kLegacyRndbotGameObjectBound);
        auto ext = ExtensionEntries(kGo, kLegacyRndbotGameObjectBound);
        CHECK(legacy.size() == 5);
        CHECK(ext.size() == 4);
        CHECK(ext.front() == 200000 && ext.back() == 7000035);
        std::vector<std::uint32_t> all = legacy;
        all.insert(all.end(), ext.begin(), ext.end());
        CHECK(all == kGo);
        std::set<std::uint32_t> s(legacy.begin(), legacy.end());
        bool overlap = false;
        for (auto e : ext) overlap |= s.count(e) > 0;
        CHECK(!overlap);
    }
    {
        auto ext = ExtensionEntries(kCreature, kLegacyRndbotCreatureBound);
        CHECK((ext == std::vector<std::uint32_t>{ 100000, 100001, 2509000 }));
        CHECK(ExtensionEntries({}, kLegacyRndbotCreatureBound).empty());
        CHECK(ExtensionEntries({ 1, 2, 3 }, kLegacyRndbotCreatureBound).empty());
    }

    // Only organic TESTBOTs see the extension.
    CHECK(SeesExtension(true));
    CHECK(!SeesExtension(false));

    // Concat keeps the legacy order first.
    {
        std::list<int> legacy = { 5, 3, 9 };
        std::list<int> ext = { 200001, -200002 };
        std::list<int> full = Concat(legacy, ext);
        CHECK((full == std::list<int>{ 5, 3, 9, 200001, -200002 }));
        CHECK((Concat(legacy, std::list<int>{}) == legacy)); // no extension: identical to legacy
    }

    // Extra relation flags: only bits the legacy map does not have.
    CHECK(ExtraFlags(0, 0) == 0);
    CHECK(ExtraFlags(0b0110, 0b0110) == 0);
    CHECK(ExtraFlags(0b0010, 0b0110) == 0b0100);
    CHECK(ExtraFlags(0, 0b1000) == 0b1000);
    CHECK(ExtraFlags(0b1000, 0b1000) == 0);
    CHECK(ExtraFlags(0b0001, 0b0000) == 0); // full never removes legacy bits from the shared map

    // Destination visibility: organic-only destinations never reach other bots.
    CHECK(DestinationVisible(false, false));
    CHECK(DestinationVisible(false, true));
    CHECK(DestinationVisible(true, true));
    CHECK(!DestinationVisible(true, false));

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
