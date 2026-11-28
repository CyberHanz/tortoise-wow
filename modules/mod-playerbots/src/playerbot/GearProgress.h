#pragma once

// GEAR_PROGRESS_W1_20261026: gear progression for organic TESTBOTs, levels 1-20.
//
// B1  Thrown weapons are ranged-slot weapons, not ammo. The AMMO branch of
//     ItemUsageValue compared a thrown weapon against PLAYER_AMMO_ID, which is
//     always 0 for thrown, so every thrown weapon in the bags was "EQUIP" and
//     bots bought/equipped/sold thrown weapons in a loop.
// B2  EquipAction is logged only after the item is confirmed in its slot.
// B3  EquipUpgrades re-evaluates every candidate against what is worn now, so
//     a worse weapon never replaces the better one equipped a moment earlier.
// P   Below level 20 armor and stamina count for every spec (phasing out
//     from level 10 to 20), and a bot may buy a vendor armor piece or weapon
//     that clearly beats an empty or worse slot, with a budget that keeps the
//     repair, ammo, AH, guild, class-spell and quest-item reserves intact.
//
// Organic TESTBOTs only; the callers gate on IsOrganicCreateBotAccount. No
// item, quest or zone ids. Pure helpers (no core headers) so the standalone
// tests can include this file.

#include <cstdint>

namespace ai
{
namespace gear_progress
{
    // Levels: full bonus up to kFullLevel, linear phase-out to 0 at kMaxLevel.
    constexpr std::uint32_t kMaxLevel = 20;
    constexpr std::uint32_t kFullLevel = 10;

    // Leveling bonus weights in the unit of RandomItemMgr::CalculateStatWeight
    // (stat value x weight-scale weight), expressed in halves.
    constexpr std::uint32_t kArmorHalves = 1;   // armor   x 0.5
    constexpr std::uint32_t kStaminaHalves = 6; // stamina x 3
    constexpr std::uint32_t kDpsHalves = 6;     // dps     x 3 (only when the spec has no dps weight)

    // A bought piece must beat the worn one by this margin (percent).
    constexpr std::uint32_t kUpgradeMarginPct = 20;

    // Budget. Travel reserve for the gear decision: min(1500, 10 * level^2).
    constexpr std::uint32_t kTravelReserveMax = 1500;   // the normal fixed reserve (15s)
    constexpr std::uint32_t kTravelReservePerLevelSq = 10;
    // Price cap for one piece: min(spendable / 2, 100 * level^2).
    constexpr std::uint32_t kPieceCapPerLevelSq = 100;

    // Phase factor in tenths: 10 at level <= 10, 20 - level between, 0 at >= 20.
    inline std::uint32_t PhaseTenths(std::uint32_t level)
    {
        if (level >= kMaxLevel)
            return 0;
        if (level <= kFullLevel)
            return 10;
        return kMaxLevel - level;
    }

    // Average dps of one weapon damage entry in tenths (same formula as
    // CalculateStatWeight: (min + max) / 2 / (delay / 1000)).
    inline std::uint32_t DpsTenths(float damageMin, float damageMax, std::uint32_t delayMs)
    {
        if (!delayMs || damageMax <= 0.0f)
            return 0;
        float const dps = (damageMin + damageMax) / 2.0f / (delayMs / 1000.0f);
        return dps > 0.0f ? std::uint32_t(dps * 10.0f + 0.5f) : 0;
    }

    // Extra stat weight for an item. Negative stats never add.
    inline std::uint32_t LevelingBonus(std::uint32_t level, std::int32_t armor, std::int32_t stamina,
        std::uint32_t dpsTenths, bool dpsUnweighted)
    {
        std::uint32_t const phase = PhaseTenths(level);
        if (!phase)
            return 0;

        std::uint64_t halves = 0;
        if (armor > 0)
            halves += std::uint64_t(armor) * kArmorHalves;
        if (stamina > 0)
            halves += std::uint64_t(stamina) * kStaminaHalves;
        if (dpsUnweighted)
            halves += std::uint64_t(dpsTenths) * kDpsHalves / 10;

        std::uint64_t const bonus = halves * phase / 20; // halves -> units, tenths -> factor
        return bonus > 0xFFFFFFFFull ? 0xFFFFFFFFu : std::uint32_t(bonus);
    }

    // B1: a thrown weapon (ITEM_CLASS_WEAPON / ITEM_SUBCLASS_WEAPON_THROWN) is
    // judged as a weapon, never by the ammo branch.
    inline bool ThrownIsWeaponNotAmmo(bool organic, std::uint32_t itemClass, std::uint32_t subClass,
        std::uint32_t classWeapon, std::uint32_t subclassThrown)
    {
        return organic && itemClass == classWeapon && subClass == subclassThrown;
    }

    // B2: confirmation that an equip really happened.
    //  ammo:   PLAYER_AMMO_ID now holds the item id
    //  others: the item sits in the backpack row below bagEnd
    //          (equipment slots and bag slots, INVENTORY_SLOT_BAG_END)
    inline bool EquipConfirmed(bool isAmmo, std::uint32_t ammoId, std::uint32_t itemId,
        std::uint32_t bagSlotNow, std::uint32_t slotNow, std::uint32_t bag0, std::uint32_t bagEnd)
    {
        if (isAmmo)
            return ammoId == itemId;
        return bagSlotNow == bag0 && slotNow < bagEnd;
    }

    // P: the organic buy rule applies to armor and weapons below kMaxLevel when
    // the item usage asks for it.
    inline bool BuyRuleApplies(bool organic, std::uint32_t level, bool armorOrWeapon, bool equipUsage)
    {
        return organic && level < kMaxLevel && armorOrWeapon && equipUsage;
    }

    // P: a clear upgrade for the target slot. BAD_EQUIP (wrong armor type or
    // off-spec) is only bought for an empty slot.
    inline bool IsClearUpgrade(bool slotEmpty, bool badEquip, std::uint64_t newWeight, std::uint64_t oldWeight,
        std::uint32_t newPhys, std::uint32_t oldPhys)
    {
        if (slotEmpty)
            return true;
        if (badEquip)
            return false;
        if (newWeight && oldWeight)
            return std::uint64_t(newWeight) * 100 >= std::uint64_t(oldWeight) * (100 + kUpgradeMarginPct);
        if (newWeight)
            return true;
        if (oldWeight)
            return false;
        return newPhys > 0 && std::uint64_t(newPhys) * 100 >= std::uint64_t(oldPhys) * (100 + kUpgradeMarginPct);
    }

    inline std::uint32_t TravelReserve(std::uint32_t level, bool taxiCheater)
    {
        if (taxiCheater)
            return 0;
        std::uint64_t const scaled = std::uint64_t(level) * level * kTravelReservePerLevelSq;
        return scaled < kTravelReserveMax ? std::uint32_t(scaled) : kTravelReserveMax;
    }

    // Money left for gear after every reserve. reserves = repair + ammo + ah +
    // guild + class spells (the normal saved categories without travel).
    inline std::uint32_t Spendable(std::uint32_t money, std::uint32_t reserves, std::uint32_t travelReserve,
        std::uint32_t questItemReserve)
    {
        std::uint64_t const keep = std::uint64_t(reserves) + travelReserve + questItemReserve;
        return money > keep ? std::uint32_t(money - keep) : 0;
    }

    inline std::uint32_t PieceCap(std::uint32_t level, std::uint32_t spendable)
    {
        std::uint64_t const levelCap = std::uint64_t(level) * level * kPieceCapPerLevelSq;
        std::uint32_t const half = spendable / 2;
        return levelCap < half ? std::uint32_t(levelCap) : half;
    }

    inline bool PriceAllowed(std::uint32_t price, std::uint32_t level, std::uint32_t spendable)
    {
        return price <= PieceCap(level, spendable);
    }

    // GEAR_WARRIOR_W2_20261026: gear weighing for organic TESTBOTs without a real spec.
    // F1  Below level 10, or with no talent point spent, the spec is only the AiFactory
    //     default tab (warrior: prot). For GEAR weighing an organic warrior then uses
    //     "arms"; the combat strategy (AiFactory) is not touched.
    // F2  Empty slot vs occupied slot: the occupied path ignores the spec armor-type
    //     whitelist (it compares weight / quality / item level), the empty path made
    //     every non-whitelisted armor BAD_EQUIP, so a cloth piece replacing junk beat
    //     leather for an empty slot. Below level 20 an organic bot treats an item that
    //     passed the class/level/proficiency/slot checks and has a positive weight as
    //     EQUIP for an empty slot,
    //     like the occupied path does vs a worthless item. A real spec's weapon rule
    //     (level >= 10 with talents) is kept.
    // F3  The prot weapon-speed limit (Delay > 2300 -> 0) then no longer hits these
    //     warriors (follows from F1); prot with talents is unchanged.
    // F4  Weapon dps keeps its decimals for organic bots (was truncated to uint32).
    constexpr std::uint32_t kSpecLevel = 10;

    // F1: no real spec yet (same rule as SPEC_WEAPON_LOWLVL_20261020).
    inline bool DefaultSpecOnly(std::uint32_t level, bool talentsSpent)
    {
        return level < kSpecLevel || !talentsSpent;
    }

    // F1: an organic warrior without a real spec weighs gear as arms, not prot.
    inline bool UseLevelingWarriorGearSpec(bool organic, std::uint32_t level, bool talentsSpent)
    {
        return organic && DefaultSpecOnly(level, talentsSpent);
    }

    // F2: the leveling equip rule (same phase as the P weight bonus).
    inline bool LevelingEquipRuleApplies(bool organic, std::uint32_t level)
    {
        return organic && level < kMaxLevel;
    }

    // F2: usage for an EMPTY slot. shouldEquip is the weight/spec verdict; an item
    // that reaches this point already passed CanUseItem and CanEquipItem. Only an
    // item with a positive weight is promoted (cosmetic / zero-weight items keep
    // their verdict), and a real spec's weapon rule keeps BAD_EQUIP.
    inline bool EmptySlotShouldEquip(bool shouldEquip, bool levelingRule, bool weighted, bool realSpecWeapon)
    {
        return shouldEquip || (levelingRule && weighted && !realSpecWeapon);
    }

    // F4: weight x dps with decimals, rounded; non-positive input adds nothing
    // (same rule as CalculateSingleStatWeight).
    inline std::uint32_t PreciseDpsWeight(std::int32_t scaleWeight, float dps)
    {
        if (scaleWeight <= 0 || !(dps > 0.0f))
            return 0;
        double const weighted = double(scaleWeight) * double(dps) + 0.5;
        if (weighted >= 4294967295.0)
            return 0xFFFFFFFFu;
        return std::uint32_t(weighted);
    }
}
}
