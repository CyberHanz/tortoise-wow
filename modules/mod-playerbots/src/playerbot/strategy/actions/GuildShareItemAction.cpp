#include "playerbot/playerbot.h"
#include "GuildShareItemAction.h"
#include "playerbot/ServerFacade.h"

using namespace ai;

bool GuildShareItemAction::isUseful()
{
    if (!bot->GetGuildId())
        return false;

    if (bot->IsInCombat())
        return false;

    return AI_VALUE(GuildShareTarget, "guild share target").IsValid();
}

bool GuildShareItemAction::Execute(Event& event)
{
    GuildShareTarget shareTarget = AI_VALUE(GuildShareTarget, "guild share target");
    if (!shareTarget.IsValid())
        return false;

    Player* receiver = shareTarget.receiver;
    uint32 itemId = shareTarget.itemId;
    uint32 shareAmount = shareTarget.amount; // 0 = give all (existing behavior)

    PlayerbotAI* receiverAi = GetBotAI(receiver);
    if (!receiverAi)
        return false;

    std::vector<Item*> items = ai->GetInventoryItems();
    for (Item* item : items)
    {
        if (item->GetProto()->ItemId != itemId)
            continue;

        uint32 stackCount = item->GetCount();
        uint32 giveCount = (shareAmount > 0 && shareAmount < stackCount) ? shareAmount : stackCount;

        if (giveCount == stackCount)
        {
            ItemPosCountVec dest;
            InventoryResult msg = receiver->CanStoreItem(NULL_BAG, NULL_SLOT, dest, item, false);
            if (msg != EQUIP_ERR_OK)
            {
                sLog.outDetail("Bot #%d <%s> cannot give %s to %s - bags full",
                    bot->GetGUIDLow(), bot->GetName(), item->GetProto()->Name1, receiver->GetName());
                return false;
            }

            ItemPrototype const* givenProto = item->GetProto(); // UAF_MOVEITEM_RETURN_20261026: read before the move, a stack merge may delete item
            bot->MoveItemFromInventory(item->GetBagSlot(), item->GetSlot(), true);
            item->SetOwnerGuid(receiver->GetObjectGuid());
            Item* stored = // UAF_MOVEITEM_RETURN_20261026: returned stack (item itself or merge target); item may be deleted
            receiver->MoveItemToInventory(dest, item, true, true); // INV_SAVE_DUPKEY_20261026: item already in character_inventory -> CHANGED (UPDATE), not NEW (INSERT); same as core Trade

            std::ostringstream receiverOut;
            receiverOut << "Got " << (stored ? chat->formatItem(stored, giveCount) : chat->formatItem(givenProto, giveCount)) << " from guild member " << bot->GetName(); // UAF_MOVEITEM_RETURN_20261026
            receiverAi->TellPlayerNoFacing(receiverAi->GetMaster(), receiverOut.str(), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        }
        else
        {
            ItemPosCountVec dest;
            InventoryResult msg = receiver->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemId, giveCount);
            if (msg != EQUIP_ERR_OK)
            {
                sLog.outDetail("Bot #%d <%s> cannot give %s to %s - bags full",
                    bot->GetGUIDLow(), bot->GetName(), item->GetProto()->Name1, receiver->GetName());
                return false;
            }

            item->SetCount(stackCount - giveCount);
            item->SetState(ITEM_CHANGED, bot);
            bot->SaveInventoryAndGoldToDB();

            Item* newItem = Item::CreateItem(itemId, giveCount, receiver);
            if (!newItem)
                return false;

            receiver->StoreItem(dest, newItem, true);

            std::ostringstream receiverOut;
            receiverOut << "Got " << chat->formatItem(newItem, giveCount) << " from guild member " << bot->GetName();
            receiverAi->TellPlayerNoFacing(receiverAi->GetMaster(), receiverOut.str(), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        }

        return true;
    }

    return false;
}