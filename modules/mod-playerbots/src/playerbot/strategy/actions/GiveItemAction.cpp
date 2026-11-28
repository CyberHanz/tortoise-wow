
#include "playerbot/playerbot.h"
#include "GiveItemAction.h"

#include "playerbot/strategy/values/ItemCountValue.h"

using namespace ai;

std::vector<std::string> split(const std::string &s, char delim);

bool GiveItemAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    Unit* target = GetTarget();
    if (!target) return false;

    Player* receiver = dynamic_cast<Player*>(target);
    if (!receiver) return false;

    PlayerbotAI *receiverAi = GetBotAI(receiver);
    if (!receiverAi)
        return false;

    if (receiverAi->GetAiObjectContext()->GetValue<uint32>("item count", item)->Get())
        return true;

    bool moved = false;
    std::list<Item*> items = ai->InventoryParseItems(item, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
    for (std::list<Item*>::iterator j = items.begin(); j != items.end(); j++)
    {
        Item* item = *j;

        if (receiver->CanUseItem(item->GetProto()) != EQUIP_ERR_OK)
            continue;

        ItemPosCountVec dest;
        InventoryResult msg = receiver->CanStoreItem(NULL_BAG, NULL_SLOT, dest, item, false);
        if (msg == EQUIP_ERR_OK)
        {
            ItemPrototype const* givenProto = item->GetProto(); // UAF_MOVEITEM_RETURN_20261026: read before the move, a stack merge may delete item
            uint32 givenCount = item->GetCount();               // UAF_MOVEITEM_RETURN_20261026
            bot->MoveItemFromInventory(item->GetBagSlot(), item->GetSlot(), true);
            item->SetOwnerGuid(target->GetObjectGuid());
            Item* stored = // UAF_MOVEITEM_RETURN_20261026: returned stack (item itself or merge target); item may be deleted
            receiver->MoveItemToInventory(dest, item, true, true); // INV_SAVE_DUPKEY_20261026: item already in character_inventory -> CHANGED (UPDATE), not NEW (INSERT); same as core Trade
            moved = true;

            std::ostringstream out;
            out << "Got " << (stored ? chat->formatItem(stored, givenCount) : chat->formatItem(givenProto, givenCount)) << " from " << bot->GetName(); // UAF_MOVEITEM_RETURN_20261026
            receiverAi->TellPlayerNoFacing(requester, out.str(), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        }
        else
        {
            std::ostringstream out;
            out << "Cannot get " << chat->formatItem(item, item->GetCount()) << " from " << bot->GetName() << "- my bags are full";
            receiverAi->TellPlayerNoFacing(requester, out.str());
        }
    }

    return true;
}

Unit* GiveItemAction::GetTarget()
{
    return AI_VALUE2(Unit*, "party member without item", item);
}

Unit* GiveFoodAction::GetTarget()
{
    return AI_VALUE(Unit*, "party member without food");
}

Unit* GiveWaterAction::GetTarget()
{
    return AI_VALUE(Unit*, "party member without water");
}
