#pragma once

// QUEST_VENDOR_BUY_C2_20261025: an organic TESTBOT that travels to a vendor
// for a quest objective item must also be allowed to buy it there.
//
// The trip (QuestObjectiveTravelDestination::IsPossible) only asks whether the
// bot's total money covers ReqItemCount * BuyPrice. The purchase used
// "free money for anything", which subtracts every saved category (repair,
// ammo, ah, guild, class spells and a fixed 15s travel reserve) first. A
// low-level bot with less than ~15s therefore always had 0 free money and
// never bought the item it had travelled for.
//
// For organic TESTBOTs only, a still-needed objective item of an incomplete
// quest uses the trip's check: total money covers the price of the lots still
// needed. Purchases stop once the needed count is reached. Other usages and
// other bots keep their reserves.
//
// Pure helpers (no core headers) so standalone tests can include this file.

#include <cstdint>

namespace ai
{
namespace quest_vendor_buy
{
    // Mirror of TravelMgr.cpp QuestObjectiveTravelDestination::IsPossible:
    // "ReqItemCount * BuyPrice > money" rejects the trip.
    inline bool TripAffordable(std::uint32_t reqCount, std::uint32_t buyPrice, std::uint32_t money)
    {
        return std::uint64_t(reqCount) * buyPrice <= money;
    }

    inline std::uint32_t StillNeeded(std::uint32_t reqCount, std::uint32_t have)
    {
        return have >= reqCount ? 0 : reqCount - have;
    }

    // Vendor lots to buy for the still-needed count (a lot holds buyCount items).
    inline std::uint32_t LotsNeeded(std::uint32_t stillNeeded, std::uint32_t buyCount)
    {
        if (!stillNeeded)
            return 0;
        if (buyCount < 1)
            buyCount = 1;
        return (stillNeeded + buyCount - 1) / buyCount;
    }

    // Purchase check for one more lot: same rule as the trip (total money
    // covers everything still needed), capped to the needed count.
    inline bool PurchaseAllowed(bool organicTestbot, std::uint32_t stillNeeded, std::uint32_t buyCount,
        std::uint32_t lotPrice, std::uint32_t money)
    {
        if (!organicTestbot)
            return false;
        std::uint32_t const lots = LotsNeeded(stillNeeded, buyCount);
        if (!lots)
            return false;
        return std::uint64_t(lots) * lotPrice <= money;
    }
}
}
