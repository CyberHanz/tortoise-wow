#include "playerbot/playerbot.h"
#include "playerbot/DisableProfessions.h" // DISABLE_PROFESSIONS_20261104
#include "BudgetValues.h"
#include "ItemUsageValue.h"
#include "MountValues.h"
#include "SharedValueContext.h"
#include "playerbot/QuestVendorBuy.h" // QUEST_VENDOR_BUY_C2_20261025
#include "playerbot/QuestChainFix.h" // QUEST_CHAIN_FIX_20261102
#include "playerbot/TemplateRangeGate.h"
#include "playerbot/GearProgress.h" // GEAR_PROGRESS_W1_20261026
#include "playerbot/RandomItemMgr.h"
#include <algorithm>

using namespace ai;

uint32 RepairCostValue::RepairCost(const Item* item, bool fullCost)
{
    uint32 maxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
    if (!maxDurability)
        return 0;

    uint32 curDurability = item->GetUInt32Value(ITEM_FIELD_DURABILITY);

    uint32 LostDurability = maxDurability;
        
    if (!fullCost)
    {
        LostDurability = LostDurability - curDurability;

        if (LostDurability == 0)
            return 0;
    }

    ItemPrototype const* ditemProto = item->GetProto();

    DurabilityCostsEntry const* dcost = sDurabilityCostsStore.LookupEntry(ditemProto->ItemLevel);
    if (!dcost)
        return 0;

    uint32 dQualitymodEntryId = (ditemProto->Quality + 1) * 2;
    DurabilityQualityEntry const* dQualitymodEntry = sDurabilityQualityStore.LookupEntry(dQualitymodEntryId);
    if (!dQualitymodEntry)
        return 0;

    uint32 dmultiplier = dcost->multiplier[ItemSubClassToDurabilityMultiplierId(ditemProto->Class, ditemProto->SubClass)];

    return uint32(LostDurability * dmultiplier * double(dQualitymodEntry->quality_mod));
}

uint32 RepairCostValue::Calculate()
{
    uint32 TotalCost = 0;
    for (int i = EQUIPMENT_SLOT_START; i < INVENTORY_SLOT_ITEM_END; ++i)
    {
        uint16 pos = ((INVENTORY_SLOT_BAG_0 << 8) | i);
        
        Item* item = bot->GetItemByPos(pos);

        if (!item)
            continue;

        TotalCost += RepairCost(item);
    }

    return TotalCost;
}

uint32 MaxGearRepairCostValue::Calculate()
{
    uint32 TotalCost = 0;
    for (int i = EQUIPMENT_SLOT_START; i < INVENTORY_SLOT_ITEM_END; ++i)
    {
        uint16 pos = ((INVENTORY_SLOT_BAG_0 << 8) | i);
        Item* item = bot->GetItemByPos(pos);

        if (!item)
            continue;

        uint32 maxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
        if (!maxDurability)
            continue;

        uint32 curDurability = item->GetUInt32Value(ITEM_FIELD_DURABILITY);

        if (i >= EQUIPMENT_SLOT_END && curDurability >= maxDurability) //Only count items equiped or already damanged.
            continue;        

        TotalCost += RepairCost(item, true);
    }

    return TotalCost;
}

uint32 MinRepairCostValue::Calculate()
{
    std::vector<uint8> importantSlots = { EQUIPMENT_SLOT_MAINHAND , EQUIPMENT_SLOT_RANGED, EQUIPMENT_SLOT_OFFHAND };
    for (uint32 slot : importantSlots)
    {
        uint16 pos = ((INVENTORY_SLOT_BAG_0 << 8) | slot);
        Item* item = bot->GetItemByPos(pos);

        if (!item)
            continue;

        uint32 maxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
        if (!maxDurability)
            continue;

        uint32 curDurability = item->GetUInt32Value(ITEM_FIELD_DURABILITY);

        if (curDurability > 0)
            continue;

        return RepairCost(item); //The cost to repair the most important broken item.
    }

    return RepairCostValue::Calculate();
}



uint32 MoneyNeededForValue::Calculate()
{
    NeedMoneyFor needMoneyFor = NeedMoneyFor(stoi(getQualifier()));

    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    // DISABLE_PROFESSIONS_20261104: nothing is saved for reagents. Skill training keeps its
    // real cost: "train cost" no longer contains profession spells, so it is
    // the weapon training that is left (a zero here made the trainer trip
    // always look affordable).
    if (needMoneyFor == NeedMoneyFor::tradeskill && disable_professions::Active(ai))
        return 0;

    uint32 moneyWanted = 0;

    uint32 level = bot->GetLevel();

    switch (needMoneyFor)
    {
    case NeedMoneyFor::none:
        moneyWanted = 0;
        break;
    case NeedMoneyFor::repair:
        moneyWanted = AI_VALUE(uint32, "max repair cost");
        break;
    case NeedMoneyFor::ammo:
        moneyWanted = (bot->getClass() == CLASS_HUNTER) ? (level * level * level) / 10 : 0; //Or level^3 (1s @ lvl10, 30s @ lvl30, 2g @ lvl60, 5g @ lvl80): Todo replace (should be best ammo buyable x 8 stacks cost)
        break;
    case NeedMoneyFor::spells:
        moneyWanted = AI_VALUE2(uint32, "train cost", TRAINER_TYPE_CLASS);
        break;
    case NeedMoneyFor::travel:
        moneyWanted = bot->isTaxiCheater() ? 0 : 1500; //15s for traveling half a continent. Todo: Add better calculation (Should be ???)
        break;
    case NeedMoneyFor::gear:
        moneyWanted = level * level * level; //Or level^3 (10s @ lvl10, 3g @ lvl30, 20g @ lvl60, 50g @ lvl80): Todo replace (Should be ~total cost of all >green gear equiped)
        break;
    case NeedMoneyFor::consumables:
        moneyWanted = (level * level * level) / 10; //Or level^3 (1s @ lvl10, 30s @ lvl30, 2g @ lvl60, 5g @ lvl80): Todo replace (Should be best food/drink x 2 stacks cost)
        break;
    case NeedMoneyFor::guild:
        if (ai->HasStrategy("guild", BotState::BOT_STATE_NON_COMBAT))
        {
            if (bot->GetGuildId() && bot->GetLevel() > 20)
                moneyWanted = AI_VALUE2(uint32, "item count", chat->formatQItem(5976)) ? 0 : 10000; //1g (tabard)
            else if (bot->GetLevel() > 10)
                moneyWanted = AI_VALUE2(uint32, "item count", chat->formatQItem(5863)) ? 0 : 1000; //10s (guild charter)
        }
        break;
    case NeedMoneyFor::skilltraining:
        moneyWanted = AI_VALUE2(uint32, "train cost", TRAINER_TYPE_TRADESKILLS);
        break;
    case NeedMoneyFor::tradeskill:
        moneyWanted = (level * level * level); //Or level^3 (10s @ lvl10, 3g @ lvl30, 20g @ lvl60, 50g @ lvl80): Todo replace (Should be buyable reagents that combined allow crafting of usefull items)
        break;
    case NeedMoneyFor::ah:
    {
        //Save deposit needed for all items the bot wants to AH.
        uint32 time;
#ifdef MANGOSBOT_ZERO
        time = 8 * HOUR;
#else
        time = 12 * HOUR;
#endif
        float totalDeposit = 0;
        for (auto item : AI_VALUE2(std::list<Item*>, "inventory items", "usage " + std::to_string((uint8)ItemUsage::ITEM_USAGE_AH)))
        {
            float deposit = float(item->GetProto()->SellPrice * item->GetCount() * (time / MIN_AUCTION_TIME));

            deposit = deposit * 15 * 3.0f / 100.0f;

            float min_deposit = float(sWorld.getConfig(CONFIG_UINT32_AUCTION_DEPOSIT_MIN));

            if (deposit < min_deposit)
                deposit = min_deposit;

            deposit *= sWorld.getConfig(CONFIG_FLOAT_RATE_AUCTION_DEPOSIT);

            totalDeposit += deposit;
        }

        for (auto item : AI_VALUE2(std::list<Item*>, "inventory items", "usage " + std::to_string((uint8)ItemUsage::ITEM_USAGE_BROKEN_AH)))
        {
            float deposit = float(item->GetProto()->SellPrice * item->GetCount() * (time / MIN_AUCTION_TIME));

            deposit = deposit * 15 * 3.0f / 100.0f;

            float min_deposit = float(sWorld.getConfig(CONFIG_UINT32_AUCTION_DEPOSIT_MIN));

            if (deposit < min_deposit)
                deposit = min_deposit;

            deposit *= sWorld.getConfig(CONFIG_FLOAT_RATE_AUCTION_DEPOSIT);

            totalDeposit += deposit;

            uint32 maxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
            if (!maxDurability)
                continue;

            uint32 curDurability = item->GetUInt32Value(ITEM_FIELD_DURABILITY);

            uint32 LostDurability = maxDurability - curDurability;

            if (LostDurability == 0)
                continue;

            ItemPrototype const* ditemProto = item->GetProto();

            DurabilityCostsEntry const* dcost = sDurabilityCostsStore.LookupEntry(ditemProto->ItemLevel);
            if (!dcost)
                continue;

            uint32 dQualitymodEntryId = (ditemProto->Quality + 1) * 2;
            DurabilityQualityEntry const* dQualitymodEntry = sDurabilityQualityStore.LookupEntry(dQualitymodEntryId);
            if (!dQualitymodEntry)
                continue;

            uint32 dmultiplier = dcost->multiplier[ItemSubClassToDurabilityMultiplierId(ditemProto->Class, ditemProto->SubClass)];
            uint32 costs = uint32(LostDurability * dmultiplier * double(dQualitymodEntry->quality_mod));

            totalDeposit += costs;
        }

        return totalDeposit;
        break;
    }
    case NeedMoneyFor::mount:
    {
        uint32 maxMountSpeed = 0;
        uint32 maxFlyMountSpeed = 0;

        moneyWanted = AI_VALUE2(uint32, "train cost", TRAINER_TYPE_MOUNTS);

        for (auto& mount : AI_VALUE(std::vector<MountValue>, "mount list"))
        {
            if (mount.GetSpeed(false) > maxMountSpeed)
            {
                maxMountSpeed = mount.GetSpeed(false);
                maxFlyMountSpeed = mount.GetSpeed(true);
            }
        }

#ifdef MANGOSBOT_ZERO
        const uint8 basicRidingLevel = 40;
        const uint8 epicRidingLevel = 60;
        const uint8 basicFlyingRidingLevel = 0;
        const uint8 EpicFlyingRidingLevel = 0;
        const uint32 basicMountCost = 40 * GOLD;
        const uint32 epicMountCost = 1000 * GOLD;
        const uint32 flyingMountCost = 0;
        const uint32 epicFlyingMountCost = 0;
#endif
#ifdef MANGOSBOT_ONE
        const uint8 basicRidingLevel = 30;
        const uint8 epicRidingLevel = 60;
        const uint8 basicFlyingRidingLevel = 70;
        const uint8 EpicFlyingRidingLevel = 70;
        const uint32 basicMountCost = 950 * SILVER;
        const uint32 epicMountCost = 40 * GOLD;
        const uint32 flyingMountCost = 100 * GOLD;
        const uint32 epicFlyingMountCost = 200 * GOLD;
#endif
#ifdef MANGOSBOT_TWO
        const uint8 basicRidingLevel = 20;
        const uint8 epicRidingLevel = 40;
        const uint8 basicFlyingRidingLevel = 60;
        const uint8 EpicFlyingRidingLevel = 70;
        const uint32 basicMountCost = 90 * SILVER;
        const uint32 epicMountCost = 9 * GOLD;
        const uint32 flyingMountCost = 40 * GOLD;
        const uint32 epicFlyingMountCost = 80 * GOLD;
#endif

        if (level >= basicRidingLevel && maxMountSpeed < 59)
                moneyWanted += basicMountCost;
        if (level >= epicRidingLevel && maxMountSpeed < 99)
                moneyWanted += epicMountCost;
        if (level >= flyingMountCost && maxFlyMountSpeed < 99)
                moneyWanted += basicFlyingRidingLevel;
        if(level >= epicFlyingMountCost && maxFlyMountSpeed < 279)
                moneyWanted += EpicFlyingRidingLevel;
        //todo Wotlk frozen weather flying.
        break;
    }
    }

    return moneyWanted;
};

uint32 TotalMoneyNeededForValue::Calculate()
{
    NeedMoneyFor needMoneyFor = NeedMoneyFor(stoi(getQualifier()));

    uint32 moneyWanted = AI_VALUE2(uint32, "money needed for", (uint32)needMoneyFor);

    auto needPtr = std::find(saveMoneyFor.begin(), saveMoneyFor.end(), needMoneyFor);

    while (needPtr != saveMoneyFor.begin())
    {
        needPtr--;

        NeedMoneyFor alsoNeed = *needPtr;

        moneyWanted = moneyWanted + AI_VALUE2(uint32, "money needed for", (uint32)alsoNeed);
    }

    return moneyWanted;
}

bool HasAllMoneyForValue::Calculate()
{
    uint32 money = bot->GetMoney();

    if (ai->HasCheat(BotCheatMask::gold))
        return true;

    uint32 needMoney;

    if (ai->HasActivePlayerMaster())
        needMoney = AI_VALUE2(uint32, "money needed for", getQualifier());
    else
        needMoney = AI_VALUE2(uint32, "total money needed for", getQualifier());

    if (needMoney <= money)
        return true;

    return false;
}


uint32 FreeMoneyForValue::Calculate() 
{
    uint32 money = bot->GetMoney();

    // DISABLE_PROFESSIONS_20261104: no money may be spent on reagents (vendor, AH, guild
    // reagents). Checked before the gold cheat. Skill training (weapon
    // masters) is filtered per spell instead, see DisableProfessions.h.
    {
        NeedMoneyFor const purpose = NeedMoneyFor(stoi(getQualifier()));
        if (purpose == NeedMoneyFor::tradeskill && disable_professions::Active(ai))
            return 0;
    }

    if (ai->HasCheat(BotCheatMask::gold))
        return 10000000;

    if (ai->HasActivePlayerMaster())
        return money;

    uint32 savedMoney = AI_VALUE2(uint32, "total money needed for", getQualifier()) - AI_VALUE2(uint32, "money needed for", getQualifier());

    if (savedMoney > money)
        return 0;

    return money - savedMoney;
};

// QUEST_VENDOR_BUY_C2_20261025
namespace
{
    bool IsOrganicTestbot(Player* bot)
    {
        return bot && bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
    }
}

uint32 ai::OrganicQuestItemStillNeeded(Player* bot, uint32 itemId)
{
    if (!itemId || !IsOrganicTestbot(bot))
        return 0;

    uint32 stillNeeded = 0;
    uint32 const have = bot->GetItemCount(itemId, false);

    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 const questId = bot->GetQuestSlotQuestId(slot);
        Quest const* quest = questId ? sObjectMgr.GetQuestTemplate(questId) : nullptr;
        if (!quest)
            continue;

        auto const status = bot->getQuestStatusMap().find(questId);
        if (status == bot->getQuestStatusMap().end() || status->second.m_status != QUEST_STATUS_INCOMPLETE)
            continue;

        for (int i = 0; i < 4; ++i)
            if (quest->ReqItemId[i] == itemId && quest->ReqItemCount[i])
                stillNeeded = std::max(stillNeeded, quest_vendor_buy::StillNeeded(quest->ReqItemCount[i], have));
    }

    // QUEST_CHAIN_FIX_20261102: required items of auto-complete chain steps
    // (not in the log) are bought the same way.
    stillNeeded = std::max(stillNeeded, quest_chain_fix::AutoStepItemStillNeeded(bot, itemId));

    return stillNeeded;
}

bool ai::OrganicQuestVendorBuyAllowed(Player* bot, ItemPrototype const* proto, uint32 lotPrice)
{
    if (!proto || !IsOrganicTestbot(bot))
        return false;

    return quest_vendor_buy::PurchaseAllowed(true, OrganicQuestItemStillNeeded(bot, proto->ItemId), proto->BuyCount, lotPrice, bot->GetMoney());
}

bool ai::OrganicHasAffordableQuestVendorItem(Player* bot)
{
    if (!IsOrganicTestbot(bot))
        return false;

    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 const questId = bot->GetQuestSlotQuestId(slot);
        Quest const* quest = questId ? sObjectMgr.GetQuestTemplate(questId) : nullptr;
        if (!quest)
            continue;

        for (int i = 0; i < 4; ++i)
        {
            uint32 const itemId = quest->ReqItemId[i];
            if (!itemId)
                continue;

            ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
            if (!proto || !OrganicQuestVendorBuyAllowed(bot, proto, proto->BuyPrice))
                continue;

            if (!template_range::ItemVendorSources(bot, itemId).empty())
                return true;
        }
    }

    // QUEST_CHAIN_FIX_20261102: same test for auto-complete chain steps
    // (organic TESTBOT path; RNDBOTs buy through ITEM_USAGE_QUEST).
    return quest_chain_fix::ForEachOpenAutoStep(bot, [&](Quest const* quest)
        {
            for (int i = 0; i < 4; ++i)
            {
                uint32 const itemId = quest->ReqItemId[i];
                ItemPrototype const* proto = itemId ? sObjectMgr.GetItemPrototype(itemId) : nullptr;
                if (proto && OrganicQuestVendorBuyAllowed(bot, proto, proto->BuyPrice) &&
                    !template_range::ItemVendorSources(bot, itemId).empty())
                    return true;
            }
            return false;
        });
}

// GEAR_PROGRESS_W1_20261026 P: organic gear purchases below level 20.
namespace
{
    // Armor + block + weapon dps (tenths). Tie-breaker when both stat weights are 0.
    uint32 GearPhys(ItemPrototype const* proto)
    {
        if (!proto)
            return 0;

        uint32 phys = proto->Block;
        if (proto->Armor > 0)
            phys += uint32(proto->Armor);

        for (int i = 0; i < MAX_ITEM_PROTO_DAMAGES; ++i)
        {
            if (proto->Damage[i].DamageMax == 0)
                break;
            phys += gear_progress::DpsTenths(proto->Damage[i].DamageMin, proto->Damage[i].DamageMax, proto->Delay);
        }

        return phys;
    }
}

bool ai::IsOrganicGearBot(Player* bot)
{
    return IsOrganicTestbot(bot);
}

uint32 ai::OrganicQuestItemReserve(Player* bot)
{
    if (!IsOrganicTestbot(bot))
        return 0;

    uint64 reserve = 0;
    std::vector<uint32> counted;

    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 const questId = bot->GetQuestSlotQuestId(slot);
        Quest const* quest = questId ? sObjectMgr.GetQuestTemplate(questId) : nullptr;
        if (!quest)
            continue;

        for (int i = 0; i < 4; ++i)
        {
            uint32 const itemId = quest->ReqItemId[i];
            if (!itemId || !quest->ReqItemCount[i])
                continue;
            if (std::find(counted.begin(), counted.end(), itemId) != counted.end())
                continue;

            ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
            if (!proto || !proto->BuyPrice)
                continue;

            uint32 const stillNeeded = OrganicQuestItemStillNeeded(bot, itemId); // incomplete quests only
            if (!stillNeeded)
                continue;

            if (template_range::ItemVendorSources(bot, itemId).empty())
                continue;

            counted.push_back(itemId);
            reserve += uint64(quest_vendor_buy::LotsNeeded(stillNeeded, proto->BuyCount)) * proto->BuyPrice;
        }
    }

    return reserve > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32(reserve);
}

uint32 ai::OrganicGearSpendableMoney(Player* bot)
{
    if (!IsOrganicTestbot(bot))
        return 0;

    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai)
        return 0;
    AiObjectContext* context = ai->GetAiObjectContext();

    // The normal saved categories (TotalMoneyNeededForValue::saveMoneyFor) except
    // travel, which is level-scaled here: repair, ammo, ah, guild, class spells.
    uint64 reserves = 0;
    reserves += AI_VALUE2(uint32, "money needed for", (uint32)NeedMoneyFor::repair);
    reserves += AI_VALUE2(uint32, "money needed for", (uint32)NeedMoneyFor::ammo);
    reserves += AI_VALUE2(uint32, "money needed for", (uint32)NeedMoneyFor::ah);
    reserves += AI_VALUE2(uint32, "money needed for", (uint32)NeedMoneyFor::guild);
    reserves += AI_VALUE2(uint32, "money needed for", (uint32)NeedMoneyFor::spells);

    uint32 const money = bot->GetMoney();
    if (reserves >= money)
        return 0;

    return gear_progress::Spendable(money, uint32(reserves),
        gear_progress::TravelReserve(bot->GetLevel(), bot->isTaxiCheater()), OrganicQuestItemReserve(bot));
}

bool ai::OrganicGearBuyApplies(Player* bot, ItemPrototype const* proto, ItemUsage usage)
{
    if (!proto || !IsOrganicTestbot(bot))
        return false;

    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai || ai->HasCheat(BotCheatMask::gold) || ai->HasActivePlayerMaster())
        return false;

    // Cosmetic slots and fishing poles keep the normal rule.
    if (proto->InventoryType == INVTYPE_BODY || proto->InventoryType == INVTYPE_TABARD)
        return false;
    if (proto->Class == ITEM_CLASS_WEAPON && proto->SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE)
        return false;

    bool const armorOrWeapon = proto->Class == ITEM_CLASS_ARMOR || proto->Class == ITEM_CLASS_WEAPON;
    bool const equipUsage = usage == ItemUsage::ITEM_USAGE_EQUIP || usage == ItemUsage::ITEM_USAGE_BAD_EQUIP;

    return gear_progress::BuyRuleApplies(true, bot->GetLevel(), armorOrWeapon, equipUsage);
}

bool ai::OrganicGearBuyAllowed(Player* bot, ItemPrototype const* proto, uint32 price, ItemUsage usage)
{
    if (!OrganicGearBuyApplies(bot, proto, usage))
        return false;

    // Class, race, level, skill and proficiency (RequiredLevel, AllowableClass, RequiredSkill).
    if (bot->CanUseItem(proto) != EQUIP_ERR_OK)
        return false;

    // Never buy a second copy (equipped, bags or bank): no rebuy after a failed equip.
    if (bot->GetItemCount(proto->ItemId, true))
        return false;

    if (price > bot->GetMoney())
        return false;

    ItemQualifier qualifier(proto->ItemId);
    GearEquipPlan const plan = ItemUsageValue::GetEquipPlan(qualifier, bot);
    if (plan.slot == NULL_SLOT)
        return false;
    Item* const oldItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, plan.slot);
    uint64 newWeight = plan.after.weight;
    uint64 oldWeight = plan.before.weight;
    uint32 newPhys = GearPhys(proto) + (plan.partner ? GearPhys(plan.partner->GetProto()) : 0);
    uint32 oldPhys = oldItem ? GearPhys(oldItem->GetProto()) : 0;
    bool slotEmpty = !oldItem;
    bool const hand = plan.slot == EQUIPMENT_SLOT_MAINHAND || plan.slot == EQUIPMENT_SLOT_OFFHAND;
    Item* const main = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
    Item* const off = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
    bool const twoHandWorn = main && main->GetProto()->InventoryType == INVTYPE_2HWEAPON;
    if (hand && (proto->InventoryType == INVTYPE_2HWEAPON || twoHandWorn || plan.partner))
    {
        oldPhys = GearPhys(main ? main->GetProto() : nullptr) + GearPhys(off ? off->GetProto() : nullptr);
        slotEmpty = !main && !off;
    }
    else if (hand)
    {
        // Keep the existing 20% purchase margin on the replaced slot; the
        // unchanged hand is included in both full-set scores, not in its cost.
        Item* const unchanged = plan.slot == EQUIPMENT_SLOT_MAINHAND ? off : main;
        uint64 const common = unchanged && !unchanged->IsBroken() ? sRandomItemMgr.ItemStatWeight(bot, unchanged) : 0;
        newWeight -= common;
        oldWeight -= common;
    }

    if (!newWeight && !newPhys)
        return false;

    if (!gear_progress::IsClearUpgrade(slotEmpty, usage == ItemUsage::ITEM_USAGE_BAD_EQUIP, newWeight, oldWeight, newPhys, oldPhys))
        return false;

    return gear_progress::PriceAllowed(price, bot->GetLevel(), OrganicGearSpendableMoney(bot));
}
