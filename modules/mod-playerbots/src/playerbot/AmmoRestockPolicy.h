#ifndef MANGOS_AMMO_RESTOCK_POLICY_H
#define MANGOS_AMMO_RESTOCK_POLICY_H

#include <algorithm>
#include <cstdint>
#include <vector>

// Fix C (2026-10-18): a hunter low on ammunition looks for a vendor that sells
// ammunition it can use. Pure decisions only - no MaNGOS types - so the
// architecture test includes this header directly. The values below are the
// client enums; TravelValues.cpp static_asserts that they match the core.
namespace ai
{
namespace AmmoRestock
{
    // Fewer than one stack of matching ammunition: go and buy.
    constexpr uint32_t Threshold = 200;

    constexpr uint32_t ItemClassWeapon = 2;
    constexpr uint32_t ItemClassProjectile = 6;
    constexpr uint32_t WeaponBow = 2;
    constexpr uint32_t WeaponGun = 3;
    constexpr uint32_t WeaponCrossbow = 18;
    constexpr uint32_t ProjectileArrow = 2;
    constexpr uint32_t ProjectileBullet = 3;

    // Projectile subclass a ranged weapon fires; 0 when it needs none
    // (thrown, wand, no ranged weapon).
    inline uint32_t AmmoSubclassForWeapon(uint32_t weaponClass, uint32_t weaponSubclass)
    {
        if (weaponClass != ItemClassWeapon)
            return 0;
        switch (weaponSubclass)
        {
            case WeaponBow:
            case WeaponCrossbow:
                return ProjectileArrow;
            case WeaponGun:
                return ProjectileBullet;
            default:
                return 0;
        }
    }

    // Only hunters, only without the item cheat (a cheat bot is refilled and
    // keeps its old behaviour), only with a weapon that fires ammunition.
    inline bool NeedsRestock(bool isHunter, bool hasItemCheat, uint32_t ammoSubclass, uint32_t matchingAmmoCount)
    {
        return isHunter && !hasItemCheat && ammoSubclass != 0 && matchingAmmoCount < Threshold;
    }

    // HUNTER_AMMO_FIX_C2_20261018 (level): RpgTravelDestination::IsPossible
    // (TravelMgr.cpp) refuses every vendor destination below level 5, so an
    // ammo vendor search below that level can never pick a target. The
    // trigger stays off there instead of failing over and over.
    constexpr uint32_t MinTravelLevel = 5;

    inline bool MayTravelForAmmo(uint32_t botLevel)
    {
        return botLevel >= MinTravelLevel;
    }

    // HUNTER_AMMO_FIX_C2_20261018 (back-off): after an ammo vendor search
    // that found no usable target the bot does not ask again for this long.
    // Kept apart from "no active travel destinations", which every refresh,
    // expiry and new target clears.
    constexpr uint32_t SearchBackoffSeconds = 10 * 60;

    // The purpose string the named request stores ("future travel purpose")
    // and the per-bot "manual int" holding the time of the last failed search.
    constexpr char const* SearchPurpose = "ammo vendor";
    constexpr char const* SearchFailedAtValue = "ammo vendor search failed at";

    // failedAt: seconds (time()) of the last failed search, 0 = none. A clock
    // that went backwards ends the back-off rather than prolonging it.
    inline bool SearchBackoffActive(uint32_t failedAt, uint32_t now)
    {
        return failedAt != 0 && now >= failedAt && now - failedAt < SearchBackoffSeconds;
    }

    // One vendor offer of one ammunition item.
    struct Offer
    {
        uint32_t itemId = 0;
        uint32_t itemClass = 0;
        uint32_t itemSubclass = 0;
        uint32_t requiredLevel = 0;
        uint32_t stackPrice = 0;   // buy price for one purchase (BuyCount items)
        int32_t vendorEntry = 0;
    };

    inline bool IsUsableAmmo(const Offer& offer, uint32_t ammoSubclass, uint32_t botLevel)
    {
        return ammoSubclass != 0 &&
            offer.itemClass == ItemClassProjectile &&
            offer.itemSubclass == ammoSubclass &&
            offer.requiredLevel <= botLevel;
    }

    // Vendor entries that sell matching, usable ammunition the bot can pay
    // for once. Sorted and unique.
    inline std::vector<int32_t> SelectVendors(const std::vector<Offer>& offers, uint32_t ammoSubclass,
        uint32_t botLevel, uint32_t freeMoney)
    {
        std::vector<int32_t> vendors;
        for (const Offer& offer : offers)
        {
            if (!offer.vendorEntry || !IsUsableAmmo(offer, ammoSubclass, botLevel) || offer.stackPrice > freeMoney)
                continue;
            vendors.push_back(offer.vendorEntry);
        }
        std::sort(vendors.begin(), vendors.end());
        vendors.erase(std::unique(vendors.begin(), vendors.end()), vendors.end());
        return vendors;
    }
}
}

#endif
