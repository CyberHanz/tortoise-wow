#include "../../modules/mod-playerbots/src/playerbot/AmmoRestockPolicy.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace AR = ai::AmmoRestock;

static void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static AR::Offer Ammo(uint32_t itemId, uint32_t subclass, uint32_t requiredLevel, uint32_t price, int32_t vendor)
{
    AR::Offer offer;
    offer.itemId = itemId;
    offer.itemClass = AR::ItemClassProjectile;
    offer.itemSubclass = subclass;
    offer.requiredLevel = requiredLevel;
    offer.stackPrice = price;
    offer.vendorEntry = vendor;
    return offer;
}

static void TestWeaponToAmmo()
{
    Require(AR::AmmoSubclassForWeapon(AR::ItemClassWeapon, AR::WeaponBow) == AR::ProjectileArrow, "bow fires arrows");
    Require(AR::AmmoSubclassForWeapon(AR::ItemClassWeapon, AR::WeaponCrossbow) == AR::ProjectileArrow, "crossbow fires arrows");
    Require(AR::AmmoSubclassForWeapon(AR::ItemClassWeapon, AR::WeaponGun) == AR::ProjectileBullet, "gun fires bullets");
    Require(AR::AmmoSubclassForWeapon(AR::ItemClassWeapon, 16) == 0, "thrown needs no ammunition");
    Require(AR::AmmoSubclassForWeapon(AR::ItemClassWeapon, 19) == 0, "wand needs no ammunition");
    Require(AR::AmmoSubclassForWeapon(4, AR::WeaponBow) == 0, "an armor item is not a ranged weapon");
}

static void TestThreshold()
{
    Require(AR::Threshold == 200, "the threshold is one stack of 200");
    Require(AR::NeedsRestock(true, false, AR::ProjectileArrow, 0), "a hunter without arrows restocks");
    Require(AR::NeedsRestock(true, false, AR::ProjectileArrow, 199), "199 arrows is below the threshold");
    Require(!AR::NeedsRestock(true, false, AR::ProjectileArrow, 200), "200 arrows is enough");
    Require(!AR::NeedsRestock(true, false, AR::ProjectileBullet, 1600), "plenty of bullets is enough");
    Require(!AR::NeedsRestock(false, false, AR::ProjectileArrow, 0), "a warrior or rogue never travels for ammo");
    Require(!AR::NeedsRestock(true, true, AR::ProjectileArrow, 0), "a hunter with the item cheat (RNDBOT) keeps its old behaviour");
    Require(!AR::NeedsRestock(true, false, 0, 0), "a hunter without a ranged weapon needs no ammo vendor");
}

static void TestVendorSelection()
{
    const std::vector<AR::Offer> offers = {
        Ammo(2512, AR::ProjectileArrow, 1, 10, 100),     // Rough Arrow
        Ammo(2516, AR::ProjectileBullet, 1, 10, 101),    // Light Shot
        Ammo(2515, AR::ProjectileArrow, 10, 50, 102),    // Sharp Arrow
        Ammo(3030, AR::ProjectileArrow, 25, 300, 103),   // Razor Arrow
        Ammo(2512, AR::ProjectileArrow, 1, 10, 104),     // Rough Arrow, second vendor
        Ammo(2512, AR::ProjectileArrow, 1, 10, 100),     // duplicate row
        Ammo(2512, AR::ProjectileArrow, 1, 10, 0),       // no vendor entry
    };

    std::vector<int32_t> v = AR::SelectVendors(offers, AR::ProjectileArrow, 5, 1000);
    Require(v == std::vector<int32_t>({ 100, 104 }), "level 5 bow: only Rough Arrow vendors, unique, sorted");

    v = AR::SelectVendors(offers, AR::ProjectileBullet, 5, 1000);
    Require(v == std::vector<int32_t>({ 101 }), "a gun only goes to a bullet vendor");

    v = AR::SelectVendors(offers, AR::ProjectileArrow, 30, 1000);
    Require(v == std::vector<int32_t>({ 100, 102, 103, 104 }), "level 30 may use every arrow tier");

    v = AR::SelectVendors(offers, AR::ProjectileArrow, 30, 49);
    Require(v == std::vector<int32_t>({ 100, 104 }), "only vendors with ammunition the bot can pay for");

    v = AR::SelectVendors(offers, AR::ProjectileArrow, 30, 9);
    Require(v.empty(), "no money, no trip");

    v = AR::SelectVendors(offers, 0, 30, 1000);
    Require(v.empty(), "no ranged weapon, no trip");

    AR::Offer notAmmo = Ammo(1234, AR::ProjectileArrow, 1, 1, 200);
    notAmmo.itemClass = AR::ItemClassWeapon;
    Require(AR::SelectVendors({ notAmmo }, AR::ProjectileArrow, 60, 1000).empty(), "only projectile items count");
}

// HUNTER_AMMO_FIX_C2_20261018 (level): RpgTravelDestination::IsPossible
// refuses vendors below level 5; the ammo trigger must agree.
static void TestMinTravelLevel()
{
    Require(AR::MinTravelLevel == 5, "the travel level matches RpgTravelDestination::IsPossible");
    Require(!AR::MayTravelForAmmo(1), "a level 1 hunter does not travel for ammo");
    Require(!AR::MayTravelForAmmo(4), "a level 4 hunter does not travel for ammo");
    Require(AR::MayTravelForAmmo(5), "a level 5 hunter may travel for ammo");
    Require(AR::MayTravelForAmmo(60), "a level 60 hunter may travel for ammo");
}

// HUNTER_AMMO_FIX_C2_20261018 (back-off): ten minutes after a failed search.
static void TestSearchBackoff()
{
    uint32_t const t = 1792350000u;
    Require(AR::SearchBackoffSeconds == 600, "the back-off lasts ten minutes");
    Require(!AR::SearchBackoffActive(0, t), "no failed search, no back-off");
    Require(AR::SearchBackoffActive(t, t), "right after a failed search the bot waits");
    Require(AR::SearchBackoffActive(t, t + 599), "599 seconds later it still waits");
    Require(!AR::SearchBackoffActive(t, t + 600), "after ten minutes it may search again");
    Require(!AR::SearchBackoffActive(t, t + 86400), "an old failure does not block");
    Require(!AR::SearchBackoffActive(t, t - 5), "a clock that went backwards ends the back-off");
    Require(std::string(AR::SearchPurpose) == "ammo vendor", "the purpose matches the named request qualifier");
    Require(std::string(AR::SearchFailedAtValue) != std::string(AR::SearchPurpose), "the back-off has its own value name");
}

int main()
{
    try
    {
        TestWeaponToAmmo();
        TestThreshold();
        TestVendorSelection();
        TestMinTravelLevel();
        TestSearchBackoff();
        std::cout << "Ammo restock policy passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Ammo restock policy failed: " << error.what() << '\n';
        return 1;
    }
}
