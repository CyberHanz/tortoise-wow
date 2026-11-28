#pragma once
#include "playerbot/strategy/Value.h"
#include "playerbot/strategy/ItemVisitors.h"
#include "playerbot/AiValueMemo.h" // AI_ENGINE_VALUE_MEMO_20261108

namespace ai
{
    class ItemCountValue : public Uint32CalculatedValue, public Qualified
	{
	public:
        ItemCountValue(PlayerbotAI* ai, std::string name = "item count") : Uint32CalculatedValue(ai, name), Qualified() {}
        virtual uint32 Calculate() override;
        // AI_ENGINE_VALUE_MEMO_20261108: InventoryParseItems is a pure inventory read for these qualifiers.
        virtual bool MemoizeWithinExecution() override { return value_memo::PureInventoryQualifier(qualifier); }
	};

    class InventoryItemValue : public CalculatedValue<std::list<Item*> >, public Qualified
    {
    public:
        InventoryItemValue(PlayerbotAI* ai, std::string name = "inventory items") : CalculatedValue<std::list<Item*> >(ai, name), Qualified() {}
        virtual std::list<Item*> Calculate() override;
        virtual bool MemoizeWithinExecution() override { return value_memo::PureInventoryQualifier(qualifier); } // AI_ENGINE_VALUE_MEMO_20261108
    };

    class InventoryItemIdValue : public CalculatedValue<std::list<uint32> >, public Qualified
    {
    public:
        InventoryItemIdValue(PlayerbotAI* ai, std::string name = "inventory item ids") : CalculatedValue<std::list<uint32> >(ai, name), Qualified() {}
        virtual bool MemoizeWithinExecution() override { return value_memo::PureInventoryQualifier(qualifier); } // AI_ENGINE_VALUE_MEMO_20261108
        virtual std::list<uint32> Calculate() override { std::list<uint32> retVal;  for (auto& item : AI_VALUE2(std::list<Item*>, "inventory items", getQualifier())) { ItemPrototype const* proto = item->GetProto();  retVal.push_back(proto->ItemId);} return retVal;};
    };

    class EquipedUsableTrinketValue : public CalculatedValue<std::list<Item*> >, public Qualified
    {
    public:
        EquipedUsableTrinketValue(PlayerbotAI* ai) : CalculatedValue<std::list<Item*> >(ai), Qualified() {}
        virtual std::list<Item*> Calculate() override;
    };

    void InvalidateItemCountCache(Player* bot);
    void InvalidateItemCountCache(Player* bot, const std::string& qualifier);
}
