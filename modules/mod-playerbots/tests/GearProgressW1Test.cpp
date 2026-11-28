// GEAR_PROGRESS_W1_20261026: standalone contract for src/playerbot/GearProgress.h.
// g++ -std=c++17 -Wall -Wextra -I src tests/GearProgressW1Test.cpp -o GearProgressW1Test
// Wiring (ItemUsageValue, EquipAction, RandomItemMgr, BuyAction, VendorValues,
// BudgetValues) is checked by tests/GearProgressW1WiringTest.js.
#include "playerbot/GearProgress.h"

#include <cstdio>
#include <initializer_list>

using namespace ai::gear_progress;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } else std::printf("PASS %s\n", #c); } while (0)

// Core values (ItemPrototype.h / Player.h), mirrored for the test only.
static const std::uint32_t kClassWeapon = 2, kClassProjectile = 6, kSubThrown = 16, kSubBow = 2, kSubArrow = 2;
static const std::uint32_t kBag0 = 255, kBagEnd = 23;

int main()
{
    // ---- P: phase-out ----
    CHECK(PhaseTenths(1) == 10);
    CHECK(PhaseTenths(10) == 10);
    CHECK(PhaseTenths(11) == 9);
    CHECK(PhaseTenths(15) == 5);
    CHECK(PhaseTenths(19) == 1);
    CHECK(PhaseTenths(20) == 0);
    CHECK(PhaseTenths(60) == 0);

    // ---- P: leveling bonus (armor x0.5, stamina x3, caster dps x3) ----
    CHECK(LevelingBonus(5, 30, 0, 0, false) == 15);   // white chest, 30 armor
    CHECK(LevelingBonus(5, 0, 2, 0, false) == 6);     // +2 stamina
    CHECK(LevelingBonus(5, 30, 2, 0, false) == 21);
    CHECK(LevelingBonus(15, 30, 2, 0, false) == 10);  // half at 15 (21 * 5 / 10, floored)
    CHECK(LevelingBonus(20, 30, 2, 0, false) == 0);   // gone at 20: weights unchanged
    CHECK(LevelingBonus(40, 500, 20, 400, true) == 0);
    CHECK(LevelingBonus(5, -10, -3, 0, false) == 0);  // negative stats never add
    CHECK(LevelingBonus(5, 0, 0, 40, true) == 12);    // 4.0 dps for a caster
    CHECK(LevelingBonus(5, 0, 0, 40, false) == 0);    // melee specs already weigh dps
    CHECK(LevelingBonus(1, 0, 0, 0, false) == 0);     // nothing to add

    // Every spec: a white item with armor now scores > 0 (it scored 0 for most scales).
    {
        bool allPositive = true;
        for (std::uint32_t lvl = 1; lvl < kMaxLevel; ++lvl)
            allPositive = allPositive && LevelingBonus(lvl, 20, 0, 0, false) > 0;
        CHECK(allPositive);
    }
    // Monotonic: more armor never scores less.
    CHECK(LevelingBonus(8, 41, 0, 0, false) > LevelingBonus(8, 40, 0, 0, false) ||
          LevelingBonus(8, 41, 0, 0, false) == LevelingBonus(8, 40, 0, 0, false));
    CHECK(LevelingBonus(8, 60, 0, 0, false) > LevelingBonus(8, 40, 0, 0, false));

    // dps in tenths, same formula as CalculateStatWeight.
    CHECK(DpsTenths(2.0f, 4.0f, 2000) == 15);   // 3 / 2 s = 1.5 dps
    CHECK(DpsTenths(5.0f, 9.0f, 1800) == 39);   // 7 / 1.8 = 3.89
    CHECK(DpsTenths(1.0f, 2.0f, 0) == 0);
    CHECK(DpsTenths(0.0f, 0.0f, 2000) == 0);

    // ---- B1: thrown is a weapon, never ammo (organic only) ----
    CHECK(ThrownIsWeaponNotAmmo(true, kClassWeapon, kSubThrown, kClassWeapon, kSubThrown));
    CHECK(!ThrownIsWeaponNotAmmo(false, kClassWeapon, kSubThrown, kClassWeapon, kSubThrown)); // RNDBOT: old branch
    CHECK(!ThrownIsWeaponNotAmmo(true, kClassProjectile, kSubArrow, kClassWeapon, kSubThrown)); // arrows keep ammo logic
    CHECK(!ThrownIsWeaponNotAmmo(true, kClassWeapon, kSubBow, kClassWeapon, kSubThrown));       // bows untouched

    // Old churn mirror: the ammo branch with PLAYER_AMMO_ID == 0 (always for thrown)
    // returned EQUIP for every thrown weapon in the bags.
    {
        std::uint32_t const ammoId = 0; bool const inBags = true;
        bool const oldEquip = (!ammoId && inBags);
        CHECK(oldEquip);
        bool const organicSkipsBranch = ThrownIsWeaponNotAmmo(true, kClassWeapon, kSubThrown, kClassWeapon, kSubThrown);
        CHECK(organicSkipsBranch); // judged by QueryItemUsageForEquip only -> no churn
    }

    // ---- B2: confirmation ----
    CHECK(EquipConfirmed(false, 0, 100, kBag0, 15, kBag0, kBagEnd));     // main hand
    CHECK(EquipConfirmed(false, 0, 100, kBag0, 19, kBag0, kBagEnd));     // bag slot
    CHECK(!EquipConfirmed(false, 0, 100, kBag0, 23, kBag0, kBagEnd));    // still in backpack
    CHECK(!EquipConfirmed(false, 0, 100, 19, 3, kBag0, kBagEnd));        // still in a bag
    CHECK(EquipConfirmed(true, 2512, 2512, 19, 3, kBag0, kBagEnd));      // ammo set
    CHECK(!EquipConfirmed(true, 0, 2512, 19, 3, kBag0, kBagEnd));        // ammo not set

    // ---- P: buy rule scope ----
    CHECK(BuyRuleApplies(true, 5, true, true));
    CHECK(BuyRuleApplies(true, 19, true, true));
    CHECK(!BuyRuleApplies(true, 20, true, true));   // >= 20: normal rule
    CHECK(!BuyRuleApplies(false, 5, true, true));   // RNDBOT: normal rule
    CHECK(!BuyRuleApplies(true, 5, false, true));   // not armor/weapon
    CHECK(!BuyRuleApplies(true, 5, true, false));   // usage not EQUIP/BAD_EQUIP

    // ---- P: clear upgrade ----
    CHECK(IsClearUpgrade(true, false, 0, 0, 10, 0));        // empty slot
    CHECK(IsClearUpgrade(true, true, 0, 0, 10, 0));         // BAD_EQUIP only for an empty slot
    CHECK(!IsClearUpgrade(false, true, 100, 10, 10, 1));
    CHECK(IsClearUpgrade(false, false, 120, 100, 0, 0));    // +20%
    CHECK(!IsClearUpgrade(false, false, 119, 100, 0, 0));   // +19%: keep the worn one
    CHECK(!IsClearUpgrade(false, false, 100, 100, 0, 0));
    CHECK(!IsClearUpgrade(false, false, 80, 100, 0, 0));    // worse: never
    CHECK(IsClearUpgrade(false, false, 5, 0, 0, 0));        // worn piece weighs nothing
    CHECK(!IsClearUpgrade(false, false, 0, 5, 50, 1));      // new weighs nothing, worn does
    CHECK(IsClearUpgrade(false, false, 0, 0, 36, 30));      // both 0: armor/dps +20%
    CHECK(!IsClearUpgrade(false, false, 0, 0, 35, 30));
    CHECK(!IsClearUpgrade(false, false, 0, 0, 0, 0));

    // ---- P: budget ----
    CHECK(TravelReserve(1, false) == 10);
    CHECK(TravelReserve(5, false) == 250);
    CHECK(TravelReserve(10, false) == 1000);
    CHECK(TravelReserve(12, false) == 1440);
    CHECK(TravelReserve(13, false) == 1500);   // normal 15s reserve from level 13
    CHECK(TravelReserve(60, false) == 1500);
    CHECK(TravelReserve(5, true) == 0);        // taxi cheater: as MoneyNeededFor::travel

    CHECK(Spendable(1000, 300, 250, 0) == 450);
    CHECK(Spendable(1000, 300, 250, 450) == 0);   // quest items reserved first
    CHECK(Spendable(1000, 300, 250, 500) == 0);   // never negative
    CHECK(Spendable(0, 0, 0, 0) == 0);

    CHECK(PieceCap(5, 10000) == 2500);  // 100 * 25
    CHECK(PieceCap(5, 1000) == 500);    // half of what is spendable
    CHECK(PieceCap(1, 50) == 25);
    CHECK(PieceCap(10, 0) == 0);
    CHECK(PriceAllowed(500, 5, 1000));
    CHECK(!PriceAllowed(501, 5, 1000));
    CHECK(PriceAllowed(0, 5, 0));       // free items

    // Never below the old level^3 number where money allows (100 L^2 >= L^3 for L <= 100).
    {
        bool aboveOld = true;
        for (std::uint32_t lvl = 1; lvl < kMaxLevel; ++lvl)
            aboveOld = aboveOld && PieceCap(lvl, 0xFFFFFFFFu) >= lvl * lvl * lvl;
        CHECK(aboveOld);
    }

    // Reserves are never spent: after a purchase at the cap the rest still covers them.
    {
        bool reservesKept = true;
        for (std::uint32_t lvl = 1; lvl < kMaxLevel; ++lvl)
            for (std::uint32_t money = 0; money <= 20000; money += 137)
            {
                std::uint32_t const reserves = 3 * lvl * lvl, quest = (lvl % 3) * 40;
                std::uint32_t const spend = Spendable(money, reserves, TravelReserve(lvl, false), quest);
                std::uint32_t const price = PieceCap(lvl, spend);
                if (spend && money - price < reserves + TravelReserve(lvl, false) + quest)
                    reservesKept = false;
            }
        CHECK(reservesKept);
    }

    // Budget examples (report table).
    std::printf("INFO level travelReserve pieceCapLevel\n");
    for (std::uint32_t lvl : {1u, 3u, 5u, 8u, 10u, 12u, 15u, 19u})
        std::printf("INFO %u %u %u\n", lvl, TravelReserve(lvl, false), lvl * lvl * kPieceCapPerLevelSq);

    std::printf("%s: %d/%d checks passed\n", failures ? "FAILED" : "OK", checks - failures, checks);
    return failures ? 1 : 0;
}
