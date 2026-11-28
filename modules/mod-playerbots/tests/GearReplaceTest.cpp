// GEAR_REPLACE_20261022. Standalone contract for GearReplace.h.
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/GearReplaceTest.cpp -o GearReplaceTest
#include "playerbot/GearReplace.h"

#include <cstdio>

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

struct FakeHost
{
    uint32_t entry = 0;
    uint32_t parkedEntry = 0;
    bool parkFails = false;
    bool equipFails = false;
    int parkCalls = 0;
    int equipCalls = 0;
    int restoreCalls = 0;
    int releaseCalls = 0;

    uint32_t EquippedEntry(uint8_t) const { return entry; }

    bool ParkEquipped(uint8_t)
    {
        ++parkCalls;
        if (parkFails || entry == 0)
            return false;
        parkedEntry = entry;
        entry = 0;
        return true;
    }

    bool EquipNew(uint8_t, uint32_t itemId)
    {
        ++equipCalls;
        if (equipFails)
            return false;
        entry = itemId;
        return true;
    }

    void RestoreParked(uint8_t)
    {
        ++restoreCalls;
        entry = parkedEntry;
        parkedEntry = 0;
    }

    void ReleaseParked()
    {
        ++releaseCalls;
        parkedEntry = 0;
    }
};

int main()
{
    CHECK(!ai::RandomizeClearsEquipment(true));
    CHECK(!ai::RandomizeClearsEquipment(false));
    CHECK(ai::KeepExistingGear(false, true));
    CHECK(!ai::KeepExistingGear(true, true));
    CHECK(!ai::KeepExistingGear(false, false));

    // Level 5-10, shoes already equipped, equip cache has no candidate.
    // Nothing is granted and the shoes stay.
    {
        FakeHost host;
        host.entry = 40;
        ai::GearReplaceTrace trace;
        ai::GearReplaceResult result = ai::ReplaceEquippedSlot(host, 7, 0, &trace);
        CHECK(result == ai::GearReplaceResult::Kept);
        CHECK(host.entry == 40);
        CHECK(host.parkCalls == 0 && host.equipCalls == 0);
        CHECK(!trace.parked && !trace.equipCalled && !trace.released);
    }

    // Equip fails after the old item was set aside: the old item comes back.
    {
        FakeHost host;
        host.entry = 40;
        host.equipFails = true;
        ai::GearReplaceTrace trace;
        ai::GearReplaceResult result = ai::ReplaceEquippedSlot(host, 7, 2, &trace);
        CHECK(result == ai::GearReplaceResult::Kept);
        CHECK(host.entry == 40);
        CHECK(host.parkedEntry == 0);
        CHECK(trace.parked && trace.equipCalled && trace.restored && !trace.released);
        CHECK(host.releaseCalls == 0);
    }

    // Old item cannot leave the slot: it stays, and no new item is created.
    {
        FakeHost host;
        host.entry = 40;
        host.parkFails = true;
        ai::GearReplaceTrace trace;
        ai::GearReplaceResult result = ai::ReplaceEquippedSlot(host, 7, 2, &trace);
        CHECK(result == ai::GearReplaceResult::Kept);
        CHECK(host.entry == 40);
        CHECK(host.equipCalls == 0);
        CHECK(!trace.equipCalled && !trace.released);
    }

    // Successful replace leaves one item. The previous one is released, not kept as a spare.
    {
        FakeHost host;
        host.entry = 40;
        ai::GearReplaceTrace trace;
        ai::GearReplaceResult result = ai::ReplaceEquippedSlot(host, 7, 2, &trace);
        CHECK(result == ai::GearReplaceResult::Replaced);
        CHECK(host.entry == 2);
        CHECK(host.parkedEntry == 0);
        CHECK(trace.released && !trace.restored);
        CHECK(host.releaseCalls == 1);
    }

    // Empty slot, successful equip. Nothing old to release.
    {
        FakeHost host;
        ai::GearReplaceResult result = ai::ReplaceEquippedSlot(host, 7, 2, nullptr);
        CHECK(result == ai::GearReplaceResult::Equipped);
        CHECK(host.entry == 2);
        CHECK(host.parkCalls == 0 && host.releaseCalls == 0);
    }

    // Empty slot, failed equip. Still empty. No item was invented.
    {
        FakeHost host;
        host.equipFails = true;
        ai::GearReplaceResult result = ai::ReplaceEquippedSlot(host, 7, 2, nullptr);
        CHECK(result == ai::GearReplaceResult::Kept);
        CHECK(host.entry == 0);
        CHECK(host.releaseCalls == 0 && host.restoreCalls == 0);
    }

    if (failures)
    {
        std::printf("%d/%d checks failed\n", failures, checks);
        return 1;
    }
    std::printf("%d checks passed\n", checks);
    return 0;
}
