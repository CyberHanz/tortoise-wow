#include "VendorValues.h"
#include <limits>
#include "ItemUsageValue.h"
#include "BudgetValues.h"
#include "playerbot/PlayerbotAI.h"
#include "playerbot/DisableProfessions.h" // DISABLE_PROFESSIONS_20261104
#include "SharedValueContext.h"
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025

using namespace ai;

VendorMap* VendorMapValue::Calculate()
{
    VendorMap* vendorpMap = new VendorMap;


    // TEMPLATE_RANGE_C1_20261025: legacy RNDBOT range; creatures above it are in "vendor map extension".
    for (uint32 entry = 0; entry < sCreatureStorage.GetLegacyMaxEntry(); entry++)
    {
        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(entry);

        if (!cInfo)
            continue;

        VendorItemList vendorItems;
        VendorItemData const* vItems = sObjectMgr.GetNpcVendorItemList(entry);

        if (vItems)
            for (auto vItem : vItems->m_items)
                if (!vItem->maxcount) //Ignore limited amount items.
                    vendorpMap->insert(std::make_pair(vItem->item, entry));

        uint32 vendorId = cInfo->VendorTemplateId;
        if (vendorId)
        {
            vItems = sObjectMgr.GetNpcVendorTemplateItemList(vendorId);
            if (vItems)
                for (auto vItem : vItems->m_items)
                    if (!vItem->maxcount) //Ignore limited amount items.
                        vendorpMap->insert(std::make_pair(vItem->item, entry));
        }
    }

    return vendorpMap;
}

// TEMPLATE_RANGE_C1_20261025: same offers for the existing creatures at or
// above the legacy threshold (one pass at startup over ~80 templates).
VendorMap* VendorMapExtensionValue::Calculate()
{
    VendorMap* vendorpMap = new VendorMap;

    for (uint32 entry : template_range::ExtensionEntries(sCreatureStorage.GetEntries(), sCreatureStorage.GetLegacyMaxEntry()))
    {
        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(entry);
        if (!cInfo || entry > uint32(std::numeric_limits<int32>::max()))
            continue;

        VendorItemData const* vItems = sObjectMgr.GetNpcVendorItemList(entry);
        if (vItems)
            for (auto vItem : vItems->m_items)
                if (!vItem->maxcount)
                    vendorpMap->insert(std::make_pair(vItem->item, int32(entry)));

        if (uint32 vendorId = cInfo->VendorTemplateId)
        {
            vItems = sObjectMgr.GetNpcVendorTemplateItemList(vendorId);
            if (vItems)
                for (auto vItem : vItems->m_items)
                    if (!vItem->maxcount)
                        vendorpMap->insert(std::make_pair(vItem->item, int32(entry)));
        }
    }

    return vendorpMap;
}

std::list<int32> ItemVendorListFullValue::Calculate()
{
    uint32 itemId = stoi(getQualifier());

    std::list<int32> extension;
    if (VendorMap* ext = GAI_VALUE(VendorMap*, "vendor map extension"))
    {
        auto range = ext->equal_range(itemId);
        for (auto itr = range.first; itr != range.second; ++itr)
            extension.push_back(itr->second);
    }

    return template_range::Concat(GAI_VALUE2(std::list<int32>, "item vendor list", int32(itemId)), extension);
}

std::list<int32> template_range::ItemVendorSources(Player* bot, uint32 itemId)
{
    if (SeesTemplateExtension(bot))
        return GAI_VALUE2(std::list<int32>, "item vendor list full", int32(itemId));
    return GAI_VALUE2(std::list<int32>, "item vendor list", int32(itemId));
}

//What items does this entry have in its loot list?
std::list<int32> ItemVendorListValue::Calculate()
{
    uint32 itemId = stoi(getQualifier());

    VendorMap* vendorMap = GAI_VALUE(VendorMap*, "vendor map");

    std::list<int32> entries;

    auto range = vendorMap->equal_range(itemId);

    for (auto itr = range.first; itr != range.second; ++itr)
        entries.push_back(itr->second);

    return entries;
}

bool VendorHasUsefulItemValue::Calculate()
{
    uint32 entry = stoi(this->getQualifier());
    CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(entry);

    if (!cInfo)
        return false;

    VendorItemList vendorItems;
    VendorItemData const* vItems = sObjectMgr.GetNpcVendorItemList(entry);

    if (vItems)
        for (auto vItem : vItems->m_items)
                vendorItems.push_back(vItem);

    uint32 vendorId = cInfo->VendorTemplateId;

    if (vendorId)
    {
        vItems = sObjectMgr.GetNpcVendorTemplateItemList(vendorId);

        if (vItems)
            for (auto vItem : vItems->m_items)
                vendorItems.push_back(vItem);
    }

    std::unordered_map <ItemUsage, uint32> freeMoney;

    freeMoney[ItemUsage::ITEM_USAGE_EQUIP] = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::gear);
    freeMoney[ItemUsage::ITEM_USAGE_USE] = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::consumables);
    freeMoney[ItemUsage::ITEM_USAGE_SKILL] = freeMoney[ItemUsage::ITEM_USAGE_DISENCHANT] = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::tradeskill);
    freeMoney[ItemUsage::ITEM_USAGE_AMMO] = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::ammo);
    freeMoney[ItemUsage::ITEM_USAGE_QUEST] = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::anything);

    // DISABLE_PROFESSIONS_20261104: reagents, recipes, tools and disenchant items never make a vendor useful.
    if (disable_professions::Active(ai))
    {
        freeMoney.erase(ItemUsage::ITEM_USAGE_SKILL);
        freeMoney.erase(ItemUsage::ITEM_USAGE_DISENCHANT);
    }

    for (auto vendorItem : vendorItems)
    {
        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(vendorItem->item);
#ifndef MANGOSBOT_ZERO
        if (vendorItem->ExtendedCost) //Needs to be replaced with check if bot has (free) currency for this item.
            continue;
#endif

        // QUEST_VENDOR_BUY_C2_20261025: organic TESTBOTs, still-needed quest objective
        // item, total money covers the lots still needed (same rule as the trip).
        if (OrganicQuestVendorBuyAllowed(bot, proto, proto ? proto->BuyPrice : 0))
            return true;

        ItemUsage usage = AI_VALUE2_LAZY(ItemUsage, "item usage", vendorItem->item);

        // GEAR_PROGRESS_W1_20261026 P: organic TESTBOTs below level 20 use the same gear
        // rule as BuyAction, so the rpg buy trigger never fires for a piece that would
        // not be bought. Full BuyPrice (>= the discounted price BuyAction pays).
        if (OrganicGearBuyApplies(bot, proto, usage))
        {
            if (OrganicGearBuyAllowed(bot, proto, proto->BuyPrice, usage))
                return true;
            continue;
        }

        if (freeMoney.find(usage) == freeMoney.end() || proto->BuyPrice > freeMoney[usage])
            continue;

        return true;
    }

    return false;
}