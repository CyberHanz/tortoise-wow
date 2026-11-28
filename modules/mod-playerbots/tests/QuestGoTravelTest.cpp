#include "playerbot/QuestGoTravel.h"

#include <cstdint>
#include <iostream>

// Standalone test for QuestGoTravel.h (QUEST_GO_TRAVEL_20261021).
// Build: g++ -std=c++17 -I src tests/QuestGoTravelTest.cpp -o quest-go-travel-test && ./quest-go-travel-test

namespace
{
    int failed = 0;

    void expect(bool condition, char const* name)
    {
        std::cout << (condition ? "PASS " : "FAIL ") << name << std::endl;
        if (!condition)
            ++failed;
    }
}

int main()
{
    using namespace ai::quest_go_travel;

    int32 const trashGo = -3000227;
    uint32 const correct = GameObjectEntryFromSigned(trashGo);
    uint32 const broken = GuidEntryBits(uint32(trashGo));

    expect(GameObjectEntryFromSigned(0) == 0u, "a creature entry is not a gameobject entry");
    expect(GameObjectEntryFromSigned(1234) == 0u, "a positive entry is not rewritten");
    expect(correct == 3000227u, "a negative drop-map entry becomes the gameobject id");
    expect(GuidEntryBits(correct) == correct, "that id fits in the guid entry field");
    expect(broken != correct, "casting the signed entry to uint32 addresses a different object");

    expect(QuestItemDropQualifies(trashGo, false, 100.0f), "a non-quest-class chest item with a real chance qualifies");
    expect(!QuestItemDropQualifies(trashGo, false, 0.0f), "a gameobject source with no readable chance stays out");
    expect(QuestItemDropQualifies(trashGo, true, 0.0f), "a quest-class gameobject item stays in when the chance cannot be read");
    expect(QuestItemDropQualifies(123, false, 6.0f), "a common creature drop of a normal item still qualifies");
    expect(!QuestItemDropQualifies(123, false, 5.0f), "a creature drop at the 5% floor stays out");
    expect(QuestItemDropQualifies(123, true, 0.1f), "a quest-class creature item keeps its low chance");

    expect(GooberGrantsQuestItem(0, 80120, true, false), "a goober spell that creates the item is a source");
    expect(GooberGrantsQuestItem(80120, 80120, true, true), "a goober locked to this quest still counts when loot also exists");
    expect(!GooberGrantsQuestItem(80121, 80120, true, false), "a goober locked to another quest is not this item's source");
    expect(GooberGrantsQuestItem(-1, 80120, true, false), "a goober open to any quest still counts when its spell creates the item");
    expect(!GooberGrantsQuestItem(-1, 80120, false, false), "a goober open to any quest without that spell is not a source");
    expect(GooberGrantsQuestItem(80120, 80120, false, false), "a quest goober with no loot template is a source");
    expect(!GooberGrantsQuestItem(80120, 80120, false, true), "a quest goober is not a second source once loot already lists the item");
    expect(!GooberGrantsQuestItem(0, 80120, false, false), "a goober without a spell and without a quest id is not a source");
    expect(!GooberGrantsQuestItem(80120, 0, true, false), "no quest id means there is nothing to grant");

    uint32 const now = 1'000'000u;
    expect(!QuestGoPointReady(false, false, false, false, RespawnPending(now + 30, now)), "a future respawn is not a destination");
    expect(QuestGoPointReady(false, false, false, false, RespawnPending(now, now)), "an unloaded object with no future respawn can be travelled to");
    expect(!QuestGoPointReady(true, false, false, false, false), "a loaded grid with no object is empty");
    expect(!QuestGoPointReady(true, true, false, true, false), "a despawned object is not ready");
    expect(!QuestGoPointReady(true, true, true, false, false), "an object in use or already emptied is not ready");
    expect(QuestGoPointReady(true, true, true, true, false), "a spawned ready object can be travelled to");

    // TRAVEL_EXPIRED_ARRIVAL_20261121. 4.02 yards, spell range 8, travel radius 5
    // is the circle that used to refresh TRAVEL after the clock hit zero.
    expect(ExpiredTravelOnTimer(4.02f, 8.f, 5.f, false, false) == ExpiredTravelStep::Arrive,
        "an expired timer inside the arrival limit starts work");
    expect(ExpiredTravelOnTimer(4.02f, 8.f, 5.f, true, true) == ExpiredTravelStep::Arrive,
        "spent move and refresh retries still start work once the bot has arrived");
    expect(ExpiredTravelOnTimer(5.f, 8.f, 5.f, false, false) == ExpiredTravelStep::Arrive,
        "standing on the arrival limit starts work");
    expect(ExpiredTravelOnTimer(6.f, 8.f, 5.f, false, false) == ExpiredTravelStep::Extend,
        "inside the spell range but outside the tighter arrival limit still extends");
    expect(ExpiredTravelOnTimer(6.f, 4.f, 8.f, false, false) == ExpiredTravelStep::Extend,
        "near the point but outside the spell use range still extends");
    expect(ExpiredTravelOnTimer(6.f, 4.f, 8.f, false, true) == ExpiredTravelStep::Expire,
        "a maxed refresh retry outside the arrival limit expires");
    expect(ExpiredTravelOnTimer(6.f, 4.f, 8.f, true, false) == ExpiredTravelStep::Expire,
        "a maxed move retry outside the arrival limit expires");
    expect(ExpiredTravelOnTimer(20.f, 8.f, 5.f, false, false) == ExpiredTravelStep::Expire,
        "an expired timer far from the point expires");

    // A clock that is still running never reaches ExpiredTravelOnTimer.
    // Arrival stays WithinUseRange, so a bot at 12 yards keeps travelling.
    expect(WithinUseRange(4.02f, 8.f, 5.f), "normal travel inside 4 yards has arrived");
    expect(WithinUseRange(5.f, 8.f, 5.f), "normal travel on the 5 yard limit has arrived");
    expect(!WithinUseRange(6.f, 8.f, 5.f), "normal travel at 6 yards is still travelling");
    expect(!WithinUseRange(12.f, 8.f, 5.f), "normal travel at 12 yards is still travelling");
    expect(!WithinUseRange(6.f, 4.f, 8.f), "normal travel outside the spell use range has not arrived");

    if (failed)
    {
        std::cout << failed << " failed" << std::endl;
        return 1;
    }
    std::cout << "all passed" << std::endl;
    return 0;
}
