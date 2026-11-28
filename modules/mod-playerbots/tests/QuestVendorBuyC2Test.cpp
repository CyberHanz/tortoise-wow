// QUEST_VENDOR_BUY_C2_20261025: standalone contract for the organic quest vendor purchase rule.
// g++ -std=c++17 -Wall -Wextra -I src tests/QuestVendorBuyC2Test.cpp -o QuestVendorBuyC2Test
// Wiring (BudgetValues, VendorValues, BuyAction, CanBuyValue) is checked by tests/QuestVendorBuyC2WiringTest.js.
#include "playerbot/QuestVendorBuy.h"

#include <cstdio>

using namespace ai::quest_vendor_buy;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } else std::printf("PASS %s\n", #c); } while (0)

// The old purchase rule (VendorHasUsefulItemValue / BuyAction, ITEM_USAGE_QUEST):
// free money for "anything" = money minus every saved category; travel alone is 1500c.
static std::uint32_t OldFreeMoneyAnything(std::uint32_t money, std::uint32_t reserves)
{
    return money > reserves ? money - reserves : 0;
}

int main()
{
    // Proven case (quest 384, Rhapsody Malt: 1 x 50c; typical level 5-12 bot with 586c, reserves >= 1500c).
    std::uint32_t const money = 586, price = 50, req = 1, reserves = 1500;
    CHECK(TripAffordable(req, price, money));                 // the trip happens
    CHECK(price > OldFreeMoneyAnything(money, reserves));     // the old purchase is always rejected
    CHECK(PurchaseAllowed(true, StillNeeded(req, 0), 1, price, money));   // fixed: organic buys it
    CHECK(!PurchaseAllowed(false, StillNeeded(req, 0), 1, price, money)); // other bots: unchanged (no override)

    // Capped to the needed count.
    CHECK(StillNeeded(1, 0) == 1);
    CHECK(StillNeeded(1, 1) == 0);
    CHECK(StillNeeded(5, 7) == 0);
    CHECK(StillNeeded(10, 4) == 6);
    CHECK(!PurchaseAllowed(true, StillNeeded(req, 1), 1, price, money)); // already has it: no purchase
    CHECK(LotsNeeded(0, 5) == 0);
    CHECK(LotsNeeded(3, 5) == 1);
    CHECK(LotsNeeded(6, 5) == 2);
    CHECK(LotsNeeded(4, 0) == 4); // BuyCount 0 treated as 1

    // Total money must cover all lots still needed (not a fraction).
    CHECK(PurchaseAllowed(true, 4, 1, 10, 40));
    CHECK(!PurchaseAllowed(true, 4, 1, 10, 39));
    CHECK(PurchaseAllowed(true, 6, 5, 25, 50));
    CHECK(!PurchaseAllowed(true, 6, 5, 25, 49));
    CHECK(PurchaseAllowed(true, 1, 1, 0, 0)); // free item

    // No overflow on large values.
    CHECK(!PurchaseAllowed(true, 0xFFFFFFFFu, 1, 0xFFFFFFFFu, 0xFFFFFFFFu));
    CHECK(!TripAffordable(0xFFFFFFFFu, 2, 0xFFFFFFFFu));

    // Whenever the trip is affordable, the purchase is too (the trip uses ReqItemCount * BuyPrice,
    // the purchase the lots still needed, which is never more).
    bool implied = true;
    for (std::uint32_t r = 1; r <= 12; ++r)
        for (std::uint32_t have = 0; have < r; ++have)
            for (std::uint32_t bc = 1; bc <= 6; ++bc)
                for (std::uint32_t p = 0; p <= 120; p += 7)
                    for (std::uint32_t m = 0; m <= 900; m += 13)
                        if (TripAffordable(r, p, m) && !PurchaseAllowed(true, StillNeeded(r, have), bc, p, m))
                            implied = false;
    CHECK(implied);

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
