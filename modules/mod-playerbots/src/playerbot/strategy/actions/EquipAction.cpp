
#include "playerbot/playerbot.h"
#include "EquipAction.h"

#include "playerbot/RandomItemMgr.h"
#include "playerbot/strategy/values/ItemCountValue.h"
#include "playerbot/strategy/values/ItemUsageValue.h"
#include "UnequipAction.h"
#include "playerbot/strategy/values/BudgetValues.h" // GEAR_PROGRESS_W1_20261026
#include <unordered_map>
#include "playerbot/GearProgress.h"

using namespace ai;

bool EquipAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    if (text == "?")
    {
        ListItems(requester);
        return true;
    }

    uint8 targetSlot = NULL_SLOT;
    if (text.find("mh ") == 0)
    {
        targetSlot = EQUIPMENT_SLOT_MAINHAND;
        text = text.substr(3);
    }
    else if (text.find("oh ") == 0)
    {
        targetSlot = EQUIPMENT_SLOT_OFFHAND;
        text = text.substr(3);
    }

    ItemIds ids = chat->parseItems(text);
    if (ids.empty())
    {
        //Get items based on text.
        std::list<Item*> found = ai->InventoryParseItems(text, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);

        //Sort items on itemLevel descending.
        found.sort([](Item* i, Item* j) {return i->GetProto()->ItemLevel > j->GetProto()->ItemLevel; });

        std::vector< uint16> dests;
        for (auto& item : found)
        {
            uint32 itemId = item->GetProto()->ItemId;
            if (std::find(ids.begin(), ids.end(), itemId) != ids.end())
            {
                continue;
            }

            uint16 dest;
            InventoryResult msg = bot->CanEquipItem(targetSlot, dest, item, true);

            if (msg != EQUIP_ERR_OK)
            {
                continue;
            }

            if (std::find(dests.begin(), dests.end(), dest) != dests.end())
            {
                continue;
            }

            dests.push_back(dest);
            ids.insert(itemId);
        }
    }

    if (targetSlot != NULL_SLOT)
    {
        EquipItemsToSlot(requester, ids, targetSlot);
    }
    else
    {
        EquipItems(requester, ids);
    }
    return true;
}

void EquipAction::ListItems(Player* requester)
{
    ai->TellPlayer(requester, "=== Equip ===");

    std::map<uint32, int> items;
    std::map<uint32, bool> soulbound;
    for (int i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
    {
        if (Item* pItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
        {
            if (pItem)
            {
                items[pItem->GetProto()->ItemId] += pItem->GetCount();
            }
        }
    }

    ai->InventoryTellItems(requester, items, soulbound);
}

void EquipAction::EquipItems(Player* requester, ItemIds ids)
{
    for (ItemIds::iterator i = ids.begin(); i != ids.end(); i++)
    {
        FindItemByIdVisitor visitor(*i);
        EquipItem(requester, &visitor);        
    }
}

void EquipAction::EquipItemsToSlot(Player* requester, ItemIds ids, uint8 targetSlot)
{
    for (ItemIds::iterator i = ids.begin(); i != ids.end(); i++)
    {
        FindItemByIdVisitor visitor(*i);
        ai->InventoryIterateItems(&visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
        std::list<Item*> items = visitor.GetResult();
        if (!items.empty())
        {
            EquipItemToSlot(requester, *items.begin(), targetSlot);
        }
    }
}

void EquipAction::EquipItem(Player* requester, FindItemVisitor* visitor)
{
    ai->InventoryIterateItems(visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
    std::list<Item*> items = visitor->GetResult();
	if (!items.empty()) 
    {
        EquipItem(ai, requester, *items.begin());
    }
}

//Return the bag slot with smallest bag
uint8 EquipAction::GetSmallestBagSlot(Player* bot)
{
    int8 curBag = 0;
    uint32 curSlots = 0;
    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        const Bag* const pBag = (Bag*)bot->GetItemByPos(INVENTORY_SLOT_BAG_0, bag);
        if (pBag)
        {
            if (curBag > 0 && curSlots < pBag->GetBagSize())
            {
                continue;
            }
            
            curBag = bag;
            curSlots = pBag->GetBagSize();
        }
        else
        {
            return bag;
        }
    }

    return curBag;
}

void EquipAction::EquipItemToSlot(Player* requester, Item* item, uint8 targetSlot)
{
    uint8 bagIndex = item->GetBagSlot();
    uint8 slot = item->GetSlot();
    uint32 itemId = item->GetProto()->ItemId;

    uint16 dest;
    InventoryResult msg = bot->CanEquipItem(targetSlot, dest, item, true);
    if (msg != EQUIP_ERR_OK)
    {
        bot->SendEquipError(msg, item, nullptr);
        return;
    }

    uint8 destSlot = dest & 0xFF;
    if (destSlot != targetSlot)
    {
        ai->TellPlayer(requester, "Cannot equip this item to the specified slot.");
        return;
    }

    Item* oldItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, targetSlot);
    Item* oldOffhand = nullptr;
    if (destSlot == EQUIPMENT_SLOT_MAINHAND && item->GetProto()->InventoryType == INVTYPE_2HWEAPON)
        oldOffhand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);

    uint16 src = ((bagIndex << 8) | slot);
    uint16 dstPos = ((INVENTORY_SLOT_BAG_0 << 8) | targetSlot);

    bot->SwapItem(src, dstPos);

    RESET_AI_VALUE2(ItemUsage, "item usage", ItemQualifier(item).GetQualifier());

    if (oldItem)
        RESET_AI_VALUE2(ItemUsage, "item usage", ItemQualifier(oldItem).GetQualifier());
    if (oldOffhand)
        RESET_AI_VALUE2(ItemUsage, "item usage", ItemQualifier(oldOffhand).GetQualifier());

    ItemUsageValue::InvalidateFutureGearCache(bot->GetGUIDLow());

    sPlayerbotAIConfig.logEvent(ai, "EquipAction", item->GetProto()->Name1, std::to_string(item->GetProto()->ItemId));

    std::map<std::string, std::string> args;
    args["%item"] = chat->formatItem(item);
    ai->TellPlayer(requester, BOT_TEXT2("equip_command", args), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
}

bool EquipAction::EquipItem(PlayerbotAI* ai, Player* requester, Item* item, bool silent, bool restore, uint8 targetSlot)
{
    Player* bot = ai->GetBot();
    AiObjectContext* context = ai->GetAiObjectContext();

    uint8 bagIndex = item->GetBagSlot();
    uint8 slot = item->GetSlot();
    uint32 itemId = item->GetProto()->ItemId;

    uint16 dest;
    InventoryResult result = bot->CanEquipItem(targetSlot, dest, item, !item->IsBag());

    Item* oldItem = nullptr;
    Item* oldOffhand = nullptr;
    if (result == EQUIP_ERR_OK)
    {
        oldItem = bot->GetItemByPos(dest);

        if (oldItem && oldItem->GetSlot() == EQUIPMENT_SLOT_MAINHAND && item->GetProto()->InventoryType == INVTYPE_2HWEAPON)
            oldOffhand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
    }

    if (targetSlot != NULL_SLOT)
    {
        // The selected destination must survive execution unchanged. SwapItem
        // performs both directions of storage/equip validation before moving.
        if (result == EQUIP_ERR_OK && (dest & 255) == targetSlot)
            bot->SwapItem(item->GetPos(), dest);
    }
    else if (item->GetProto()->InventoryType == INVTYPE_AMMO)
    {
        bot->SetAmmo(itemId);
    }
    else
    {
        bool equipedBag = false;
        if (item->GetProto()->Class == ITEM_CLASS_CONTAINER || item->GetProto()->Class == ITEM_CLASS_QUIVER)
        {
            uint8 newBagSlot = GetSmallestBagSlot(bot);

            // GetSmallestBagSlot hands back a free bag slot when there is one, and
            // otherwise the slot holding the smallest equipped bag. Displacing that
            // second kind only works while it is empty: _CanStoreItem_InSpecificSlot
            // refuses to move a non-empty bag (it is guarded as a dupe exploit) and
            // SwapItem reports nothing back, so the code below used to set
            // equipedBag = true for a swap that never happened - and the same
            // decision then fired again on the very next tick. One bot was seen
            // retrying about six times a second for hours, and every attempt logged
            // an anticheat entry. Leave the smaller bag alone until it empties.
            Item* const oldBag = newBagSlot > 0 ? bot->GetItemByPos(INVENTORY_SLOT_BAG_0, newBagSlot) : nullptr;
            const bool oldBagIsFull = oldBag && oldBag->IsBag() && !((Bag*)oldBag)->IsEmpty();

            if (newBagSlot > 0 && !oldBagIsFull)
            {
                uint16 src = ((bagIndex << 8) | slot);

                if (newBagSlot == item->GetBagSlot()) //The new bag is in the slots of the old bag. Move it to the pack first.
                {
                    uint16 dst = ((INVENTORY_SLOT_BAG_0 << 8) | INVENTORY_SLOT_ITEM_START);
                    bot->SwapItem(src, dst);
                    src = dst;
                }

                uint16 dst = ((INVENTORY_SLOT_BAG_0 << 8) | newBagSlot);
                bot->SwapItem(src, dst);
                equipedBag = true;
            }
        }

        if (!equipedBag) 
        {
            WorldPacket packet(CMSG_AUTOEQUIP_ITEM, 2);
            packet << bagIndex << slot;
            bot->GetSession()->HandleAutoEquipItemOpcode(packet);
        }
    }

    RESET_AI_VALUE2(ItemUsage, "item usage", ItemQualifier(item).GetQualifier());

    if (oldItem)
        RESET_AI_VALUE2(ItemUsage, "item usage", ItemQualifier(oldItem).GetQualifier());
    if (oldOffhand)
        RESET_AI_VALUE2(ItemUsage, "item usage", ItemQualifier(oldOffhand).GetQualifier());

    ItemUsageValue::InvalidateFutureGearCache(bot->GetGUIDLow());

    // GEAR_PROGRESS_W1_20261026 B2, generalized by GEAR_PIPELINE_W1_20261124:
    // every bot confirms the physical slot (ammo: PLAYER_AMMO_ID). Failed
    // native moves are never logged or returned as successful equips.
    bool confirmed = true;
    {
        bool const isAmmo = item->GetProto()->InventoryType == INVTYPE_AMMO;
        confirmed = gear_progress::EquipConfirmed(isAmmo, bot->GetUInt32Value(PLAYER_AMMO_ID), itemId,
            item->GetBagSlot(), item->GetSlot(), INVENTORY_SLOT_BAG_0, INVENTORY_SLOT_BAG_END);
        if (targetSlot != NULL_SLOT)
            confirmed = confirmed && item->GetSlot() == targetSlot;

        if (confirmed)
        {
            if (!restore)
                sPlayerbotAIConfig.logEvent(ai, "EquipAction", item->GetProto()->Name1, std::to_string(itemId));
        }
        else
        {
            std::string reason;
            if (result != EQUIP_ERR_OK)
                reason = "can_equip_result=" + std::to_string(uint32(result));
            else if (isAmmo)
                reason = "ammo_not_set";
            else
                reason = "not_in_slot";
            sPlayerbotAIConfig.logEvent(ai, "EquipFailed", item->GetProto()->Name1, std::to_string(itemId) + " " + reason);
        }
    }
    if (!silent && confirmed)
    {
        std::map<std::string, std::string> args;
        args["%item"] = ChatHelper::formatItem(item);
        ai->TellPlayer(requester, BOT_TEXT2("equip_command", args), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }

    return confirmed;
}

bool RefreshGearOnLevelAction::Execute(Event& event)
{
    // The required level changed. Drop the old future selection, then let equip upgrades wear what now fits.
    ItemUsageValue::InvalidateFutureGearCache(bot->GetGUIDLow());
    context->ClearValues("item usage");
    ai->DoSpecificAction("equip upgrades", event, true);
    return true;
}

bool EquipUpgradesAction::Execute(Event& event)
{
    if (!sPlayerbotAIConfig.autoEquipUpgradeLoot && !sRandomPlayerbotMgr.IsRandomBot(bot))
        return false;

    if (event.getSource() == "trade status")
    {
        WorldPacket p(event.getPacket());
        p.rpos(0);
        uint32 status;
        p >> status;

        if (status != TRADE_STATUS_TRADE_ACCEPT)
        {
            return false;
        }
    }
    else if (event.getSource() == "item push result")
    {
        bool valid = false;
        WorldPacket& data = event.getPacket();
        if (!data.empty())
        {
            data.rpos(0);

            ObjectGuid guid;
            data >> guid;
            if (guid != bot->GetObjectGuid())
            {
                return false;
            }

            uint32 received, created, isShowChatMessage, slotId, itemId, suffixFactor, count;
            uint32 itemRandomPropertyId;
            //uint32 invCount;
            uint8 bagSlot;

            data >> received;                               // 0=looted, 1=from npc
            data >> created;                                // 0=received, 1=created
            data >> isShowChatMessage;                                      // IsShowChatMessage
            data >> bagSlot;
            // item slot, but when added to stack: 0xFFFFFFFF
            data >> slotId;
            data >> itemId;
            data >> suffixFactor;
            data >> itemRandomPropertyId;
            data >> count;
            // data >> invCount; // [-ZERO] count of items in inventory

            ItemQualifier itemQualifier(itemId, (int32)itemRandomPropertyId);
            const ItemPrototype* itemProto = itemQualifier.GetProto();
            if (itemProto && (itemProto->Class == ItemClass::ITEM_CLASS_WEAPON || 
                              itemProto->Class == ItemClass::ITEM_CLASS_ARMOR ||
                              itemProto->Class == ItemClass::ITEM_CLASS_CONTAINER))
            {
                valid = true;
            }
        }

        if (!valid)
        {
            return false;
        }
    }

    // Bags or the worn set changed (loot, trade, or a level-up). Rebuild on the next lookup, not on a timer.
    ItemUsageValue::InvalidateFutureGearCache(bot->GetGUIDLow());

    // GEAR_PROGRESS_W1_20261026 B3: fresh comparisons and failure preservation
    // now apply to every bot through GEAR_PIPELINE_W1_20261124.
    // GEAR_PIPELINE_W1_20261124: never strip hands to discover an upgrade.
    // One event-driven snapshot, also reused for 2H -> paired-hand candidates.
    context->ClearValues("item usage");
    SET_AI_VALUE2(bool, "manual bool", "gear equip pending", false);
    SET_AI_VALUE2(bool, "manual bool", "gear equip retry", false);
    FindAllItemVisitor visitor;
    ai->InventoryIterateItems(&visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
    std::list<Item*> items = visitor.GetResult();
    uint32 const spec = sRandomItemMgr.GetPlayerSpecId(bot);
    std::unordered_map<Item*, uint32> weights;
    for (Item* item : items)
        weights[item] = item->GetProto()->InventoryType == INVTYPE_NON_EQUIP ? 0 : sRandomItemMgr.ItemStatWeight(bot, item, spec);
    items.sort([&](Item* a, Item* b) { return weights[a] > weights[b]; });

    // Pick the best complete hand configuration before any inventory mutation.
    // This avoids equipping an intermediate 2H and immediately replacing it
    // with a better pair later in the same pass.
    Item* handCandidate = nullptr;
    GearEquipPlan bestHands;
    for (Item* candidate : items)
    {
        uint8 const slot = bot->FindEquipSlot(candidate->GetProto(), NULL_SLOT, true);
        if (slot != EQUIPMENT_SLOT_MAINHAND && slot != EQUIPMENT_SLOT_OFFHAND) continue;
        ItemQualifier qualifier(candidate);
        RESET_AI_VALUE2(ItemUsage, "item usage", qualifier.GetQualifier());
        ItemUsage const usage = AI_VALUE2(ItemUsage, "item usage", qualifier.GetQualifier());
        if (usage != ItemUsage::ITEM_USAGE_EQUIP && usage != ItemUsage::ITEM_USAGE_BAD_EQUIP) continue;
        GearEquipPlan const plan = ItemUsageValue::GetEquipPlan(qualifier, bot, candidate, &items);
        if (plan.slot != NULL_SLOT && (!handCandidate || plan.priority > bestHands.priority ||
            (plan.priority == bestHands.priority && gear_pipeline::Compare(plan.after, bestHands.after) > 0)))
        {
            handCandidate = candidate;
            bestHands = plan;
        }
    }

    bool didEquip = false;
    for (Item* item : items)
    {
        if (item->IsEquipped()) continue; // partner of an earlier successful plan
        uint8 const slot = bot->FindEquipSlot(item->GetProto(), NULL_SLOT, true);
        if ((slot == EQUIPMENT_SLOT_MAINHAND || slot == EQUIPMENT_SLOT_OFFHAND) && item != handCandidate) continue;
#ifdef MANGOSBOT_TWO
        if (item->GetProto()->Class == ITEM_CLASS_GLYPH) continue;
#endif
        ItemQualifier qualifier(item);
        RESET_AI_VALUE2(ItemUsage, "item usage", qualifier.GetQualifier());
        ItemUsage const usage = AI_VALUE2(ItemUsage, "item usage", qualifier.GetQualifier());
        if (usage != ItemUsage::ITEM_USAGE_EQUIP && usage != ItemUsage::ITEM_USAGE_BAD_EQUIP) continue;
        ItemPrototype const* proto = item->GetProto();
        bool const gear = proto->Class == ITEM_CLASS_ARMOR || proto->Class == ITEM_CLASS_WEAPON;
        if (!gear)
        {
            didEquip |= EquipItem(ai, GetMaster(), item);
            continue;
        }
        GearEquipPlan const plan = ItemUsageValue::GetEquipPlan(qualifier, bot, item, &items);
        if (plan.slot == NULL_SLOT) continue;
        Item* oldMain = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
        ObjectGuid const oldMainGuid = oldMain ? oldMain->GetObjectGuid() : ObjectGuid();
        bool success = false;
        // A paired transition is synchronous and out of combat: a failed
        // second swap can restore the original 2H through the same native API.
        if (plan.partner && !bot->IsInCombat() && bot->IsAlive() &&
            !bot->HasUnitState(UNIT_STAT_STUNNED | UNIT_STAT_PENDING_STUNNED) && !bot->GetSession()->isLogingOut())
        {
            Item* main = plan.slot == EQUIPMENT_SLOT_MAINHAND ? item : plan.partner;
            Item* off = plan.slot == EQUIPMENT_SLOT_OFFHAND ? item : plan.partner;
            if (EquipItem(ai, GetMaster(), main, true, true, EQUIPMENT_SLOT_MAINHAND))
            {
                success = EquipItem(ai, GetMaster(), off, true, true, EQUIPMENT_SLOT_OFFHAND);
                if (!success)
                {
                    Item* original = bot->GetItemByGuid(oldMainGuid);
                    bool restored = false;
                    if (original)
                        restored = EquipItem(ai, GetMaster(), original, true, true, EQUIPMENT_SLOT_MAINHAND);
                    else if (oldMainGuid.IsEmpty())
                    {
                        // The first move filled an empty slot and freed its
                        // original bag position; native autostore can undo it.
                        UnequipAction::UnequipItem(ai, GetMaster(), main, true);
                        restored = !bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
                    }
                    if (!restored)
                        sLog.outError("GEAR_PIPELINE_W1_20261124: failed to restore bot %u mainhand", bot->GetGUIDLow());
                }
                else
                {
                    sPlayerbotAIConfig.logEvent(ai, "EquipAction", main->GetProto()->Name1, std::to_string(main->GetEntry()));
                    sPlayerbotAIConfig.logEvent(ai, "EquipAction", off->GetProto()->Name1, std::to_string(off->GetEntry()));
                }
            }
        }
        else if (!plan.partner)
            success = EquipItem(ai, GetMaster(), item, false, false, plan.slot);
        if (success)
        {
            didEquip = true;
            context->ClearValues("item usage");
        }
        else
        {
            SET_AI_VALUE2(bool, "manual bool", "gear equip pending", true);
            // Retry once after transient state clears, using the existing
            // check-values action. Full bags wait for an inventory event.
            uint16 retryDest = 0;
            InventoryResult const block = bot->CanEquipItem(plan.slot, retryDest, item, true);
            if (bot->IsInCombat() || !bot->IsAlive() || bot->GetSession()->isLogingOut() ||
                bot->HasUnitState(UNIT_STAT_STUNNED | UNIT_STAT_PENDING_STUNNED) ||
                block == EQUIP_ERR_CANT_DO_RIGHT_NOW || block == EQUIP_ERR_ALREADY_LOOTED)
                SET_AI_VALUE2(bool, "manual bool", "gear equip retry", true);
        }
    }
    return didEquip;
}
