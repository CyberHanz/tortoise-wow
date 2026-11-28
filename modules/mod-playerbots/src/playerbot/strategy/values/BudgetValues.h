#pragma once

#include "playerbot/strategy/Value.h"
#include "playerbot/strategy/NamedObjectContext.h"
#include "playerbot/playerbot.h"

namespace ai
{
    enum class ItemUsage : uint8; // GEAR_PROGRESS_W1_20261026 P: opaque, defined in ItemUsageValue.h

    enum class NeedMoneyFor : uint32
    {
        none = 0,
        repair = 1,
        ammo = 2,
        spells = 3,
        travel = 4,
        consumables = 5,
        gear = 6,
        guild = 7,
        skilltraining = 8,
        tradeskill = 9,
        ah = 10,
        mount = 11,
        anything = 12
    };

    class RepairCostValue : public Uint32CalculatedValue
    {
    public:
        RepairCostValue(PlayerbotAI* ai, std::string name = "repair cost", int checkInterval = 60) : Uint32CalculatedValue(ai, name, checkInterval) {}

        static uint32 RepairCost(const Item* item, bool fullCost = false);

        virtual uint32 Calculate() override;
    };

    class MaxGearRepairCostValue : public RepairCostValue
    {
    public:
        MaxGearRepairCostValue(PlayerbotAI* ai) : RepairCostValue(ai,"max repair cost",checkInterval) {}

        virtual uint32 Calculate() override;
    };

    class MinRepairCostValue : public RepairCostValue
    {
    public:
        MinRepairCostValue(PlayerbotAI* ai) : RepairCostValue(ai, "min repair cost", checkInterval) {}

        virtual uint32 Calculate() override;
    };

    class MoneyNeededForValue : public Uint32CalculatedValue, public Qualified
    {
    public:
        MoneyNeededForValue(PlayerbotAI* ai) : Uint32CalculatedValue(ai, "money needed for", 60), Qualified() {}
        virtual uint32 Calculate() override;
    };

    class TotalMoneyNeededForValue : public Uint32CalculatedValue, public Qualified
    {
    public:
        TotalMoneyNeededForValue(PlayerbotAI* ai) : Uint32CalculatedValue(ai, "total money needed for", 60), Qualified() {}
        virtual uint32 Calculate() override;
    private:
        std::vector<NeedMoneyFor> saveMoneyFor = { NeedMoneyFor::repair,NeedMoneyFor::ammo, NeedMoneyFor::ah, NeedMoneyFor::guild, NeedMoneyFor::spells, NeedMoneyFor::travel };
    };

    class FreeMoneyForValue : public Uint32CalculatedValue, public Qualified
    {
    public:
        FreeMoneyForValue(PlayerbotAI* ai) : Uint32CalculatedValue(ai, "free money for"), Qualified() {}
        virtual uint32 Calculate() override;
    };

    class HasAllMoneyForValue : public BoolCalculatedValue, public Qualified
    {
    public:
        HasAllMoneyForValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "has all money for"), Qualified() {}
        virtual bool Calculate() override;
    };
    
    // QUEST_VENDOR_BUY_C2_20261025: organic TESTBOTs buy a still-needed quest
    // objective item with the same money rule as the trip to the vendor (total
    // money covers the price), capped to the count still needed. Returns
    // 0/false for every other bot, so their reserves are unchanged.
    uint32 OrganicQuestItemStillNeeded(Player* bot, uint32 itemId);
    bool OrganicQuestVendorBuyAllowed(Player* bot, ItemPrototype const* proto, uint32 lotPrice);
    // True when an organic TESTBOT can afford a still-needed objective item that
    // some vendor sells (feeds "can buy"). At most 20 quests x 4 objectives.
    bool OrganicHasAffordableQuestVendorItem(Player* bot);

    // GEAR_PROGRESS_W1_20261026 P: organic TESTBOTs below level 20 buy a vendor
    // armor piece or weapon only when it clearly beats the target slot and the
    // price fits the gear budget (gear_progress::Spendable / PieceCap). Shared by
    // BuyAction and VendorHasUsefulItemValue so the rpg buy trigger and the
    // purchase agree. false/0 for every other bot.
    bool IsOrganicGearBot(Player* bot);
    uint32 OrganicQuestItemReserve(Player* bot);
    uint32 OrganicGearSpendableMoney(Player* bot);
    bool OrganicGearBuyApplies(Player* bot, ItemPrototype const* proto, ItemUsage usage);
    bool OrganicGearBuyAllowed(Player* bot, ItemPrototype const* proto, uint32 price, ItemUsage usage);

    class ShouldGetMoneyValue : public BoolCalculatedValue
    {
    public:
        ShouldGetMoneyValue(PlayerbotAI* ai) : BoolCalculatedValue(ai, "should get money",2) {}
        virtual bool Calculate() override { return bot->GetLevel() > 6 && !AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::ammo); };
    };
}

