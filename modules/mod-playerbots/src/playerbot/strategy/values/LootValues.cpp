#include "playerbot/playerbot.h"
#include <limits>
#include "SharedValueContext.h"
#include "LootValues.h"
#include "playerbot/QuestGoTravel.h"
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025
#include "playerbot/strategy/actions/LootAction.h"

using namespace ai;

// Penqle's Singleton<> requires an explicit instantiation in a .cpp file.
INSTANTIATE_SINGLETON_1(ai::SharedObjectContext);

// LootAccess methods read from the wrapped Loot* (proper accessor-based
// access; the original layout-cheat reinterpret_cast pattern was removed).

// Empty static fallbacks used when LootAccess wraps a null Loot* (defensive).
static const std::set<ObjectGuid> s_emptyGuidSet;
static const LootItemList s_emptyLootItems;

std::set<ObjectGuid> const& LootAccess::playersLooting() const
{
	if (!loot)
		return s_emptyGuidSet;
	return loot->GetLootingPlayers();
}

LootType LootAccess::lootType() const
{
	return loot ? loot->loot_type : LOOT_CORPSE;
}

uint32 LootAccess::gold() const
{
	return loot ? loot->gold : 0;
}

std::set<ObjectGuid> const& LootAccess::playersOpened() const
{
	// Penqle has no per-player "released the corpse" tracking; return empty set.
	return s_emptyGuidSet;
}

LootItemList const& LootAccess::lootItems() const
{
	if (!loot)
		return s_emptyLootItems;
	return loot->items;
}

std::vector<LootItem*> LootAccess::GetLootContentFor(Player* player) const
{
	std::vector<LootItem*> retvec;
	if (!loot)
		return retvec;

	// Penqle's items vector holds LootItem values; bot consumers want pointers.
	// Cast away const to publish as ptr — bot consumers treat as read-only via const accessors.
	for (auto const& item : loot->items)
		retvec.push_back(const_cast<LootItem*>(&item));

	// QUEST_LOOT_VISIBLE_20261024: the player's own quest drops are part of what they can loot.
	if (player)
		for (LootItem const* questItem : QuestLootFor(player))
			retvec.push_back(const_cast<LootItem*>(questItem));

	return retvec;
}

// QUEST_LOOT_VISIBLE_20261024: Loot::FillLoot -> FillNotNormalLootFor fills the per-player quest
// list at kill time (LootMgr.cpp). Read-only; at most MAX_NR_QUEST_ITEMS entries.
std::vector<LootItem const*> LootAccess::QuestLootFor(Player const* player) const
{
	std::vector<LootItem const*> result;
	if (!loot || !player)
		return result;

	QuestItemMap const& perPlayer = loot->GetPlayerQuestItems();
	QuestItemMap::const_iterator itr = perPlayer.find(player->GetGUIDLow());
	if (itr == perPlayer.end() || !itr->second)
		return result;

	for (QuestItem const& questItem : *itr->second)
	{
		if (questItem.is_looted || questItem.index >= loot->m_questItems.size())
			continue;

		LootItem const& item = loot->m_questItems[questItem.index];
		// AllowedForPlayer re-checks the quest (needs_quest -> HasQuestForItem), so a drop the
		// bot no longer needs does not keep the corpse "lootable".
		if (!item.is_looted && item.AllowedForPlayer(player, loot->GetLootTarget()))
			result.push_back(&item);
	}

	return result;
}

bool LootAccess::HasQuestLootFor(Player const* player) const
{
	return !QuestLootFor(player).empty();
}

// Get loot status for a specified player.
// cmangos returned bitflags reflecting "has gold / not fully looted / contains FFA / etc."
// We map to Penqle's coarser model: any items remaining = NOT_FULLY_LOOTED, gold > 0 = CONTAIN_GOLD.
// FFA / released-items flags use LootItem::freeForAll() / isReleased() (which we aliased; isReleased
// always returns false in Penqle).
uint32 LootAccess::GetLootStatusFor(Player const* player) const
{
	if (!loot)
		return 0;

	uint32 status = 0;

	if (loot->gold != 0)
		status |= LOOT_STATUS_CONTAIN_GOLD;

	for (auto const& lootItem : loot->items)
	{
		// Penqle's GetSlotTypeForSharedLoot takes (PermissionTypes, Player*).
		// Pass NONE_PERMISSION — bot uses this status only for "is anything left to loot?" checks.
		LootSlotType slotType = lootItem.GetSlotTypeForSharedLoot(NONE_PERMISSION, const_cast<Player*>(player));
		if (slotType == MAX_LOOT_SLOT_TYPE)
			continue;

		status |= LOOT_STATUS_NOT_FULLY_LOOTED;

		if (lootItem.freeForAll())
			status |= LOOT_STATUS_CONTAIN_FFA;

		if (lootItem.isReleased())
			status |= LOOT_STATUS_CONTAIN_RELEASED_ITEMS;
	}
	return status;
}

// Is there is any loot available for provided player
bool LootAccess::IsLootedFor(Player const* player) const
{
	return (GetLootStatusFor(player) == 0);
}

bool LootAccess::IsLootedForAll() const
{
	if (!loot)
		return true;

	// Penqle's allowed-looters set is private; use the public IsAllowedLooter instead.
	// For our purposes (despawn timer), "looted for all" = no items left + no gold left.
	if (loot->gold > 0)
		return false;

	for (auto const& item : loot->items)
	{
		if (!item.is_looted)
			return false;
	}
	return true;
}

LootTemplateAccess const* DropMapValue::GetLootTemplate(ObjectGuid guid, LootType type)
{
	LootTemplate const* lTemplate = nullptr;

	if (guid.IsCreature())
	{
		CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(guid.GetEntry());

		if (info)
		{
			if (type == LOOT_CORPSE)
				lTemplate = LootTemplates_Creature.GetLootFor(info->LootId);
			else if (type == LOOT_PICKPOCKETING && info->PickpocketLootId)
				lTemplate = LootTemplates_Pickpocketing.GetLootFor(info->PickpocketLootId);
			else if (type == LOOT_SKINNING && info->SkinningLootId)
				lTemplate = LootTemplates_Skinning.GetLootFor(info->SkinningLootId);
		}
	}
	else if (guid.IsGameObject())
	{
		GameObjectInfo const* info = sObjectMgr.GetGameObjectInfo(guid.GetEntry());

		if (info && info->GetLootId() != 0)
		{
			if (type == LOOT_CORPSE)
				lTemplate = LootTemplates_Gameobject.GetLootFor(info->GetLootId());
			else if (type == LOOT_FISHINGHOLE)
				lTemplate = LootTemplates_Fishing.GetLootFor(info->GetLootId());
		}
	}
	else if (guid.IsItem())
	{
		ItemPrototype const* proto = sObjectMgr.GetItemPrototype(guid.GetEntry());
		
		if (proto)
		{
			if (type == LOOT_CORPSE)
				lTemplate = LootTemplates_Item.GetLootFor(proto->ItemId);
			else if (type == LOOT_DISENCHANTING && proto->DisenchantID)
				lTemplate = LootTemplates_Disenchant.GetLootFor(proto->DisenchantID);
#ifdef MANGOSBOT_TWO
			if (type == LOOT_MILLING)
				lTemplate = LootTemplates_Milling.GetLootFor(proto->ItemId);
			if (type == LOOT_PROSPECTING)
				lTemplate = LootTemplates_Prospecting.GetLootFor(proto->ItemId);
#endif
		}
	}

	LootTemplateAccess const* lTemplateA = reinterpret_cast<LootTemplateAccess const*>(lTemplate);

	return lTemplateA;
}

DropMap* ItemDropMapValue::Calculate()
{
	DropMap* dropMap = new DropMap;

	// TEMPLATE_RANGE_C1_20261025: legacy RNDBOT range; items above it are in "drop map extension".
	for (uint32 itemId = 0; itemId < sItemStorage.GetLegacyMaxEntry(); itemId++)
	{
		ItemPrototype const* proto = sItemStorage.LookupEntry<ItemPrototype>(itemId);

		if (!proto)
			continue;

		if (!(proto->Flags & ITEM_FLAG_HAS_LOOT))
			continue;

		LootTemplateAccess const* lTemplateA = DropMapValue::GetLootTemplate(ObjectGuid(HIGHGUID_ITEM, itemId, uint32(1)), LOOT_CORPSE);

		if (lTemplateA)
		{
			for (LootStoreItem const& lItem : lTemplateA->Entries)
				dropMap->insert(std::make_pair(lItem.itemid, itemId));

			for (LootLootGroupAccess const& group : lTemplateA->Groups)
			{
				for (LootStoreItem const& lItem : group.ExplicitlyChanced)
					dropMap->insert(std::make_pair(lItem.itemid, itemId));

				for (LootStoreItem const& lItem : group.EqualChanced)
					dropMap->insert(std::make_pair(lItem.itemid, itemId));
			}
		}
	}

	return dropMap;
}

DropMap* DropMapValue::Calculate()
{
	DropMap* dropMap = new DropMap;

	int32 sEntry;

	// TEMPLATE_RANGE_C1_20261025: legacy RNDBOT range; templates above it are in "drop map extension".
	for (uint32 entry = 0; entry < sCreatureStorage.GetLegacyMaxEntry(); entry++)
	{
		sEntry = entry;

		LootTemplateAccess const* lTemplateA = GetLootTemplate(ObjectGuid(HIGHGUID_UNIT, entry, uint32(1)), LOOT_CORPSE);

		if (lTemplateA)
		{
			for (LootStoreItem const& lItem : lTemplateA->Entries)
				dropMap->insert(std::make_pair(lItem.itemid, sEntry));

			for (LootLootGroupAccess const& group : lTemplateA->Groups)
			{
				for (LootStoreItem const& lItem : group.ExplicitlyChanced)
					dropMap->insert(std::make_pair(lItem.itemid, sEntry));

				for (LootStoreItem const& lItem : group.EqualChanced)
					dropMap->insert(std::make_pair(lItem.itemid, sEntry));
			}
		}
	}

	for (uint32 entry = 0; entry < sGOStorage.GetLegacyMaxEntry(); entry++)
	{
		sEntry = entry;

		LootTemplateAccess const* lTemplateA = GetLootTemplate(ObjectGuid(HIGHGUID_GAMEOBJECT, entry, uint32(1)), LOOT_CORPSE);

		if (lTemplateA)
		{
			for (LootStoreItem const& lItem : lTemplateA->Entries)
				dropMap->insert(std::make_pair(lItem.itemid, -sEntry));

			for (LootLootGroupAccess const& group : lTemplateA->Groups)
			{
				for (LootStoreItem const& lItem : group.ExplicitlyChanced)
					dropMap->insert(std::make_pair(lItem.itemid, -sEntry));

				for (LootStoreItem const& lItem : group.EqualChanced)
					dropMap->insert(std::make_pair(lItem.itemid, -sEntry));
			}
		}
	}

	DropMap* itemDropMap = GAI_VALUE(DropMap*, "item drop map");
	if (!itemDropMap)
		return dropMap;

	//Add items that drop from items.
	// Stage the new pairs first: inserting into dropMap while iterating a range from the same
	// unordered_multimap can trigger a rehash, which invalidates the range iterators (itr /
	// range.second) and crashes on the next ++itr. Build the additions, then apply them once.
	std::vector<std::pair<uint32, int32>> itemSourcedDrops;
	for (auto& [lootItemId, sourceItemId] : *itemDropMap)
	{
		auto range = dropMap->equal_range(sourceItemId);
		for (auto itr = range.first; itr != range.second; ++itr)
			itemSourcedDrops.emplace_back(lootItemId, itr->second);
	}

	for (auto& drop : itemSourcedDrops)
		dropMap->insert(drop);

	return dropMap;
}

//What items does this entry have in its loot list?
std::list<int32> ItemDropListValue::Calculate()
{
	uint32 itemId = stoi(getQualifier());

	DropMap* dropMap = GAI_VALUE(DropMap*, "drop map");
	if (!dropMap)
		return {};

	std::list<int32> entries;

	auto range = dropMap->equal_range(itemId);

	for (auto itr = range.first; itr != range.second; ++itr)
		entries.push_back(itr->second);

	return entries;
}

//What items does this entry have in its loot list?
std::list<uint32> EntryLootListValue::Calculate()
{
	int32 entry = stoi(getQualifier());

	std::list<uint32> items;

	DropMap* dropMap = GAI_VALUE(DropMap*, "drop map");
	if (!dropMap)
		return {};
	for (auto it = dropMap->begin(); it != dropMap->end(); ++it)
	{
		if (it->second == entry)
		{
			items.push_back(it->first);
		}
	}

	return items;
}

// TEMPLATE_RANGE_C1_20261025 ------------------------------------------------
namespace
{
	void AddLootPairs(DropMap* map, LootTemplateAccess const* lTemplateA, int32 source)
	{
		if (!lTemplateA)
			return;

		for (LootStoreItem const& lItem : lTemplateA->Entries)
			map->insert(std::make_pair(lItem.itemid, source));

		for (LootLootGroupAccess const& group : lTemplateA->Groups)
		{
			for (LootStoreItem const& lItem : group.ExplicitlyChanced)
				map->insert(std::make_pair(lItem.itemid, source));

			for (LootStoreItem const& lItem : group.EqualChanced)
				map->insert(std::make_pair(lItem.itemid, source));
		}
	}
}

// Same pairs DropMapValue/ItemDropMapValue build, for the existing templates at
// or above the legacy thresholds only. One pass at startup (shared value);
// creatures 80, gameobjects ~12k, items ~140 templates on Tortoise.
DropMap* DropMapExtensionValue::Calculate()
{
	DropMap* ext = new DropMap;

	for (uint32 entry : template_range::ExtensionEntries(sCreatureStorage.GetEntries(), sCreatureStorage.GetLegacyMaxEntry()))
	{
		if (entry > uint32(std::numeric_limits<int32>::max()))
			continue;
		AddLootPairs(ext, DropMapValue::GetLootTemplate(ObjectGuid(HIGHGUID_UNIT, entry, uint32(1)), LOOT_CORPSE), int32(entry));
	}

	for (uint32 entry : template_range::ExtensionEntries(sGOStorage.GetEntries(), sGOStorage.GetLegacyMaxEntry()))
	{
		if (entry > uint32(std::numeric_limits<int32>::max()))
			continue;
		AddLootPairs(ext, DropMapValue::GetLootTemplate(ObjectGuid(HIGHGUID_GAMEOBJECT, entry, uint32(1)), LOOT_CORPSE), -int32(entry));
	}

	// Item containers above the legacy item threshold.
	DropMap extItemDrops;
	for (uint32 itemId : template_range::ExtensionEntries(sItemStorage.GetEntries(), sItemStorage.GetLegacyMaxEntry()))
	{
		ItemPrototype const* proto = sItemStorage.LookupEntry<ItemPrototype>(itemId);
		if (!proto || !(proto->Flags & ITEM_FLAG_HAS_LOOT))
			continue;
		AddLootPairs(&extItemDrops, DropMapValue::GetLootTemplate(ObjectGuid(HIGHGUID_ITEM, itemId, uint32(1)), LOOT_CORPSE), int32(itemId));
	}

	// Items that drop from items, as DropMapValue does, but only the pairs the
	// legacy map does not already have: legacy containers dropped by an
	// extension source, and extension containers dropped by any source.
	DropMap* legacy = GAI_VALUE(DropMap*, "drop map");
	DropMap* legacyItemDrops = GAI_VALUE(DropMap*, "item drop map");

	std::vector<std::pair<uint32, int32>> staged;
	if (legacyItemDrops)
	{
		for (auto& [lootItemId, sourceItemId] : *legacyItemDrops)
		{
			auto range = ext->equal_range(sourceItemId);
			for (auto itr = range.first; itr != range.second; ++itr)
				staged.emplace_back(lootItemId, itr->second);
		}
	}

	for (auto& [lootItemId, sourceItemId] : extItemDrops)
	{
		if (legacy)
		{
			auto range = legacy->equal_range(sourceItemId);
			for (auto itr = range.first; itr != range.second; ++itr)
				staged.emplace_back(lootItemId, itr->second);
		}
		auto range = ext->equal_range(sourceItemId);
		for (auto itr = range.first; itr != range.second; ++itr)
			staged.emplace_back(lootItemId, itr->second);
	}

	for (auto& drop : staged)
		ext->insert(drop);

	return ext;
}

std::list<int32> ItemDropListFullValue::Calculate()
{
	uint32 itemId = stoi(getQualifier());

	std::list<int32> extension;
	if (DropMap* ext = GAI_VALUE(DropMap*, "drop map extension"))
	{
		auto range = ext->equal_range(itemId);
		for (auto itr = range.first; itr != range.second; ++itr)
			extension.push_back(itr->second);
	}

	return template_range::Concat(GAI_VALUE2(std::list<int32>, "item drop list", int32(itemId)), extension);
}

std::list<uint32> EntryLootListFullValue::Calculate()
{
	int32 entry = stoi(getQualifier());

	std::list<uint32> extension;
	if (DropMap* ext = GAI_VALUE(DropMap*, "drop map extension"))
	{
		for (auto it = ext->begin(); it != ext->end(); ++it)
			if (it->second == entry)
				extension.push_back(it->first);
	}

	return template_range::Concat(GAI_VALUE2(std::list<uint32>, "entry loot list", entry), extension);
}

bool template_range::SeesTemplateExtension(Player* bot)
{
	return bot && bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
}

std::list<int32> template_range::ItemDropSources(Player* bot, uint32 itemId)
{
	if (SeesTemplateExtension(bot))
		return GAI_VALUE2(std::list<int32>, "item drop list full", int32(itemId));
	return GAI_VALUE2(std::list<int32>, "item drop list", int32(itemId));
}

std::list<uint32> template_range::EntryLootItems(Player* bot, int32 entry)
{
	if (SeesTemplateExtension(bot))
		return GAI_VALUE2(std::list<uint32>, "entry loot list full", entry);
	return GAI_VALUE2(std::list<uint32>, "entry loot list", entry);
}
// ---------------------------------------------------------------------------

//What is the item's loot chance?
float LootChanceValue::Calculate()
{
	int32 entry = getMultiQualifierInt(getQualifier(), 0, " ");
	uint32 itemId = getMultiQualifierInt(getQualifier(), 1, " ");

	LootTemplateAccess const* lTemplateA = nullptr;

	// QUEST_GO_TRAVEL_20261021: drop-map gameobject entries are negative.
	// The guid constructor takes the entry as uint32 and keeps 24 bits, so
	// the signed value has to be made positive first.
	if (entry > 0)
		lTemplateA = DropMapValue::GetLootTemplate(ObjectGuid(HIGHGUID_UNIT, uint32(entry), uint32(1)), LOOT_CORPSE);
	else if (uint32 goEntry = quest_go_travel::GameObjectEntryFromSigned(entry))
		lTemplateA = DropMapValue::GetLootTemplate(ObjectGuid(HIGHGUID_GAMEOBJECT, goEntry, uint32(1)), LOOT_CORPSE);

	if (lTemplateA)
	{
		for (auto& item : lTemplateA->Entries)
			if (item.itemid == itemId)
				return item.chance;

		for (LootLootGroupAccess const& group : lTemplateA->Groups)
		{
			for (LootStoreItem const& item : group.ExplicitlyChanced)
				if (item.itemid == itemId)
					return item.chance;

			float equalChance = 100.0f / (float)group.EqualChanced.size();

			for (LootStoreItem const& item : group.EqualChanced)
				if (item.itemid == itemId)
					return item.chance ? item.chance : equalChance;
		}
	}

	return 0.0f;
}

itemUsageMap EntryLootUsageValue::Calculate()
{
	itemUsageMap items;

	// TEMPLATE_RANGE_C1_20261025: organic TESTBOTs also see templates above the legacy range.
	char const* const lootListName = template_range::SeesTemplateExtension(bot) ? "entry loot list full" : "entry loot list";
	for (auto itemId : GAI_VALUE2(std::list<uint32>, lootListName, getQualifier()))
	{
		items[AI_VALUE2(ItemUsage, "item usage", itemId)].push_back(itemId);
	}

	return items;
}

bool HasUpgradeValue::Calculate()
{
	// TEMPLATE_RANGE_C1_20261025: organic TESTBOTs also see templates above the legacy range.
	char const* const lootListName = template_range::SeesTemplateExtension(bot) ? "entry loot list full" : "entry loot list";
	for (auto itemId : GAI_VALUE2(std::list<uint32>, lootListName, getQualifier()))
	{
		ForceItemUsage forceUsage = AI_VALUE2_EXISTS(ForceItemUsage, "force item usage", itemId, ForceItemUsage::FORCE_USAGE_NONE);

		if (forceUsage == ForceItemUsage::FORCE_USAGE_NEED)
			return true;

		ItemQualifier qualifier(itemId);

		ItemUsage equip = ItemUsageValue::QueryItemUsageForEquip(qualifier, bot);
		if (equip == ItemUsage::ITEM_USAGE_EQUIP)
			return true;
	}
	return false;
}

//How many (stack) items can be looted while still having free space.
uint32 StackSpaceForItem::Calculate()
{
	uint32 maxValue = 999;

	uint32 itemId = stoi(getQualifier());

	ItemPrototype const* proto = sItemStorage.LookupEntry<ItemPrototype>(itemId);

	if (!proto) 
		return maxValue;

	if (proto->MaxCount > 0)
		return proto->MaxCount - AI_VALUE2(uint32, "item count", proto->Name1);

	if (ai->HasActivePlayerMaster())
		return maxValue;
	
	if (AI_VALUE(uint8, "bag space") <= 80)
		return maxValue;

	// QUEST_LOOT_BAGPOLICY_20261024: the anti-hoarding brake below is policy, not capacity. It
	// must not hold back an item an incomplete quest still needs (required or source item).
	// Use the real inventory instead. When even one does not fit, fall through: the brake then
	// reports 0 and StoreLootAction's full-bag recovery (LootAction.cpp) may free a trash slot.
	// Only reached above 80% bag use without a real master, so RNDBOT looting is unchanged below.
	if (bot->HasQuestForItem(itemId) || ItemUsageValue::IsNeededForQuest(bot, itemId))
	{
		ItemPosCountVec dest;
		if (bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemId, 1) == EQUIP_ERR_OK)
			return maxValue;
	}

	uint32 maxStack = proto->GetMaxStackSize();
	if (maxStack == 1)
		return 0;

	std::list<Item*> found = AI_VALUE2(std::list < Item*>, "inventory items", chat->formatItem(proto));

	maxValue = 0;

	for (auto stack : found)
		if (maxStack - stack->GetCount() > maxValue)
			maxValue = maxStack - stack->GetCount();

	return maxValue;
}

bool ShouldLootObject::Calculate()
{
	GuidPosition guid(stoull(getQualifier()), WorldPosition(bot));

	if (!guid)
		return false;

	WorldObject* object = guid.GetWorldObject(bot->GetInstanceId());

	if (!object)
		return false;

	// Penqle has m_loot only on Creature/GameObject; check via cast.
	Loot* objLoot = nullptr;
	if (object->IsCreature()) objLoot = ((Creature*)object)->m_loot;
	else if (object->IsGameObject()) objLoot = ((GameObject*)object)->m_loot;
	if (!objLoot)
    {
		if (!object->IsGameObject())
			return true;

		GameObject* go = static_cast<GameObject*>(object);

		if (go->GetGoType() != GAMEOBJECT_TYPE_GOOBER)
			return true;

		uint32 spellId = go->GetSpellId();

		if (!spellId)
            return true;

		SpellEntry const* lootSpell = GetSpellStore()->LookupEntry<SpellEntry>(spellId);

		if (!lootSpell || lootSpell->Effect[0] != SPELL_EFFECT_CREATE_ITEM)
            return true;

		uint32 itemId = lootSpell->EffectItemType[0];

		if (!AI_VALUE2(uint32, "stack space for item", itemId))
            return false;

        ItemQualifier ltemQualifier(itemId);

        if (!StoreLootAction::IsLootAllowed(ltemQualifier, ai))
            return false;

		return true;				
    }

	// Dispatch via cast to access m_loot (lives on Creature/GameObject only).
	Loot* objLoot2 = nullptr;
	if (object->IsCreature()) objLoot2 = ((Creature*)object)->m_loot;
	else if (object->IsGameObject()) objLoot2 = ((GameObject*)object)->m_loot;
	if (objLoot2 && objLoot2->GetGoldAmount() > 0)
		return true;

	// LootAccess wraps a Loot* now.
	if (!objLoot2)
		return false;

	LootAccess lootAccess(objLoot2);

	if (lootAccess.lootMethod() != NOT_GROUP_TYPE_LOOT && !lootAccess.isChecked()) //Open loot once to start rolls.
		return true;

	for (auto& lItem : lootAccess.GetLootContentFor(bot))
	{
		if (!lItem->itemId)
			continue;

		uint32 canLootAmount = AI_VALUE2(uint32, "stack space for item", lItem->itemId);

		if (canLootAmount < lItem->count)
			continue;

		ItemQualifier ltemQualifier(lItem);

		if (lootAccess.lootType() != LOOT_SKINNING && !StoreLootAction::IsLootAllowed(ltemQualifier, ai))
			continue;

		return true;
	}

	return false;
}

void ActiveRolls::CleanUp(Player* bot, LootRollMap& rollMap, ObjectGuid guid, uint32 slot)
{
	for (auto roll = rollMap.begin(); roll != rollMap.end();)
	{
		if (guid && roll->first != guid)
		{
			++roll;
			continue;
		}

		if (slot && roll->second != slot)
		{
			++roll;
			continue;
		}

		// Ask the group, not the loot object: this core keeps rolls in
		// Group::RollId and Loot::GetRollForSlot is a stub returning nullptr,
		// which used to wipe every entry the moment it was added.
		Group* group = bot->GetGroup();
		if (!group || !group->GetActiveRoll(roll->first, roll->second))
		{
			roll = rollMap.erase(roll);
			continue;
		}

		if(guid)
		{
			roll = rollMap.erase(roll);
			continue;
		}

		++roll;
	}
}

std::string ActiveRolls::Format()
{
	std::ostringstream out;

	for (auto& roll : value)
	{
		WorldObject* wo = ai->GetWorldObject(roll.first);

		if (wo)
			out << wo->GetName();
		else
			out << roll.first;

		std::string itemLink;

		Loot* loot = sLootMgr.GetLoot(bot, roll.first);
		if (loot)
		{
			LootItem* item = loot->GetLootItemInSlot(roll.second);

			if (item)
			{
				const ItemPrototype* proto = sItemStorage.LookupEntry<ItemPrototype>(item->itemId);

				if (proto)
				{
					itemLink = ChatHelper::formatItem(proto);
				}
			}
		}

		if (itemLink.empty())
			out << roll.second;
		else
			out << itemLink;

		out << ",";
	}

	return out.str();
}
