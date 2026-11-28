
#include "playerbot/playerbot.h"
#include "ItemUsageValue.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include "CraftValues.h"
#include "MountValues.h"
#include "BudgetValues.h"
#include "GuildValues.h"

#include "playerbot/RandomItemMgr.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/QuestChainGuards.h" // QUEST_ITEM_PROTECT_20261024
#include "playerbot/QuestChainFix.h" // QUEST_CHAIN_FIX_20261102
#include "playerbot/GearProgress.h" // GEAR_PROGRESS_W1_20261026
#include "playerbot/strategy/ItemVisitors.h"
#include "QuestValues.h" // QUEST_ITEM_USE_20261122

using namespace ai;

std::unordered_map<uint32, std::unordered_set<uint32>> ItemUsageValue::m_reagentItemIdsForCraftingSkills;
std::unordered_set<uint32> ItemUsageValue::m_allReagentItemIdsForCraftingSkills;
std::vector<uint32> ItemUsageValue::m_allReagentItemIdsForCraftingSkillsVector;

std::unordered_map<uint32, std::vector<std::pair<uint32, uint32>>> ItemUsageValue::m_craftingReagentItemIdsForCraftableItem;

std::unordered_set<uint32> ItemUsageValue::m_allItemIdsSoldByAnyVendors;
std::unordered_set<uint32> ItemUsageValue::m_itemIdsSoldByAnyVendorsWithLimitedMaxCount;

ItemQualifier::ItemQualifier(std::string qualifier, bool linkQualifier) : itemId(0), enchantId(0), randomPropertyId(0), gem1(0), gem2(0), gem3(0), gem4(0), proto(nullptr) {
    std::vector<std::string> numbers = Qualified::getMultiQualifiers(qualifier, ":");

    if (numbers.empty())
        return;

    if (!std::all_of(numbers[0].begin(), numbers[0].end(), ::isdigit))
        return;

    itemId = stoi(numbers[0]);

#ifdef MANGOSBOT_ZERO
    uint32 propertyPosition = linkQualifier ? 2 : 6;
#else
    uint32 propertyPosition = linkQualifier ? 6 : 6;
#endif

    if (numbers.size() > 1 && !numbers[1].empty())
        enchantId = stoi(numbers[1]);

    if (numbers.size() > propertyPosition && !numbers[propertyPosition].empty())
        randomPropertyId = stoi(numbers[propertyPosition]);

#ifndef MANGOSBOT_ZERO
    uint8 gemPosition = linkQualifier ? 2 : 2;

    if (numbers.size() > gemPosition + 3)
    {
        if (!numbers[gemPosition].empty())
            gem1 = stoi(numbers[gemPosition]);
        if (!numbers[gemPosition + 1].empty())
            gem2 = stoi(numbers[gemPosition + 1]);
        if (!numbers[gemPosition + 2].empty())
            gem3 = stoi(numbers[gemPosition + 2]);
        if (!numbers[gemPosition + 3].empty())
            gem4 = stoi(numbers[gemPosition + 3]);
    }
#endif
}

uint32 ItemQualifier::GemId(Item* item, uint8 gemSlot)
{
#ifdef MANGOSBOT_ZERO
    return 0;
#else
    uint32 enchantId = item->GetEnchantmentId(EnchantmentSlot(SOCK_ENCHANTMENT_SLOT + gemSlot));

    if (!enchantId)
        return 0;

    return enchantId;
#endif
}

namespace
{
    // FUTURE_GEAR_20261022: one kept armor or weapon the bot can wear within
    // this many levels, when it is a real upgrade for its class and spec.
    uint32 const FUTURE_GEAR_LEVELS = 5;

    struct FutureScore
    {
        bool present = false;
        int64 stat = 0;
        int32 phys = 0;
        int32 quality = 0;
        int32 itemLevel = 0;
        uint32 guid = 0;
    };

    int32 FuturePhys(ItemPrototype const* proto)
    {
        if (!proto)
            return 0;
        if (proto->Class == ITEM_CLASS_WEAPON && proto->Delay)
            return int32(100.0f * (proto->Damage[0].DamageMin + proto->Damage[0].DamageMax) / 2.0f / (proto->Delay / 1000.0f) + 0.5f);
        return int32(proto->Armor) + int32(proto->Block);
    }

    FutureScore ScoreItem(Player* bot, ItemPrototype const* proto, uint32 guid)
    {
        FutureScore score;
        score.present = true;
        ItemQualifier qualifier(proto->ItemId);
        score.stat = int64(sRandomItemMgr.ItemStatWeight(bot, qualifier));
        score.phys = FuturePhys(proto);
        score.quality = int32(proto->Quality);
        score.itemLevel = int32(proto->ItemLevel);
        score.guid = guid;
        return score;
    }

    // Total order. A bag item beats an identical item that is only being
    // looted (guid 0), so the result does not depend on which one is judged first.
    bool ScoreBetter(FutureScore const& a, FutureScore const& b)
    {
        if (a.stat != b.stat)
            return a.stat > b.stat;
        if (a.phys != b.phys)
            return a.phys > b.phys;
        if (a.quality != b.quality)
            return a.quality > b.quality;
        if (a.itemLevel != b.itemLevel)
            return a.itemLevel > b.itemLevel;
        if (a.guid == 0)
            return false;
        if (b.guid == 0)
            return true;
        return a.guid < b.guid;
    }

    bool ImprovesOn(FutureScore const& candidate, FutureScore const& equipped)
    {
        if (!equipped.present)
            return candidate.stat > 0 || candidate.phys > 0;
        return ScoreBetter(candidate, equipped);
    }

    void FutureSlots(Player* bot, ItemPrototype const* proto, std::vector<uint8>& slots)
    {
        switch (proto->InventoryType)
        {
            case INVTYPE_HEAD: slots.push_back(EQUIPMENT_SLOT_HEAD); break;
            case INVTYPE_NECK: slots.push_back(EQUIPMENT_SLOT_NECK); break;
            case INVTYPE_SHOULDERS: slots.push_back(EQUIPMENT_SLOT_SHOULDERS); break;
            case INVTYPE_CHEST:
            case INVTYPE_ROBE: slots.push_back(EQUIPMENT_SLOT_CHEST); break;
            case INVTYPE_WAIST: slots.push_back(EQUIPMENT_SLOT_WAIST); break;
            case INVTYPE_LEGS: slots.push_back(EQUIPMENT_SLOT_LEGS); break;
            case INVTYPE_FEET: slots.push_back(EQUIPMENT_SLOT_FEET); break;
            case INVTYPE_WRISTS: slots.push_back(EQUIPMENT_SLOT_WRISTS); break;
            case INVTYPE_HANDS: slots.push_back(EQUIPMENT_SLOT_HANDS); break;
            case INVTYPE_FINGER:
                slots.push_back(EQUIPMENT_SLOT_FINGER1);
                slots.push_back(EQUIPMENT_SLOT_FINGER2);
                break;
            case INVTYPE_TRINKET:
                slots.push_back(EQUIPMENT_SLOT_TRINKET1);
                slots.push_back(EQUIPMENT_SLOT_TRINKET2);
                break;
            case INVTYPE_CLOAK: slots.push_back(EQUIPMENT_SLOT_BACK); break;
            case INVTYPE_WEAPON:
                slots.push_back(EQUIPMENT_SLOT_MAINHAND);
                if (bot->CanDualWield())
                    slots.push_back(EQUIPMENT_SLOT_OFFHAND);
                break;
            case INVTYPE_2HWEAPON:
            case INVTYPE_WEAPONMAINHAND:
                slots.push_back(EQUIPMENT_SLOT_MAINHAND);
                break;
            case INVTYPE_SHIELD:
            case INVTYPE_WEAPONOFFHAND:
            case INVTYPE_HOLDABLE:
                slots.push_back(EQUIPMENT_SLOT_OFFHAND);
                break;
            case INVTYPE_RANGED:
            case INVTYPE_THROWN:
            case INVTYPE_RANGEDRIGHT:
            case INVTYPE_RELIC:
                slots.push_back(EQUIPMENT_SLOT_RANGED);
                break;
            default:
                break;
        }
    }

    bool IsFutureCandidate(Player* bot, ItemPrototype const* proto, FutureScore& score)
    {
        if (!bot || !proto)
            return false;
        if (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON)
            return false;

        uint32 const level = bot->GetLevel();
        if (proto->RequiredLevel <= level || proto->RequiredLevel > level + FUTURE_GEAR_LEVELS)
            return false;

        // Class, race and skill still apply. Only the level failure is deferred.
        if (bot->CanUseItem(proto) != EQUIP_ERR_CANT_EQUIP_LEVEL_I)
            return false;

        std::vector<uint8> slots;
        FutureSlots(bot, proto, slots);
        if (slots.empty())
            return false;

        uint32 const specId = sRandomItemMgr.GetPlayerSpecId(bot);
        bool const shield = proto->InventoryType == INVTYPE_SHIELD || proto->SubClass == ITEM_SUBCLASS_ARMOR_SHIELD;
        if (proto->Class == ITEM_CLASS_ARMOR && !shield)
        {
            if (!sRandomItemMgr.CanEquipArmor(bot->getClass(), uint8(specId), proto->RequiredLevel, proto))
                return false;
            if (specId && !sRandomItemMgr.ShouldEquipArmorForSpec(bot->getClass(), uint8(specId), proto))
                return false;
        }
        else
        {
            bool const talentsSpent = bot->CalculateTalentsPoints() > bot->GetFreeTalentPoints();
            if (specId && proto->RequiredLevel >= 10 && talentsSpent &&
                !sRandomItemMgr.ShouldEquipWeaponForSpec(bot->getClass(), uint8(specId), proto))
                return false;
        }

        score = ScoreItem(bot, proto, 0);
        return score.stat > 0 || score.phys > 0;
    }

    struct ScoredFutureItem
    {
        uint32 guid = 0;
        uint32 itemId = 0;
        std::string qualifier;
        FutureScore score;
        std::vector<uint8> slots;
    };

    struct FutureKeeper
    {
        uint8 slot = 0;
        uint32 guid = 0;
        uint32 itemId = 0;
        std::string qualifier;
        FutureScore score;
    };

    struct FutureCache
    {
        uint32 level = 0;
        uint32 specId = 0;
        uint32 talentPoints = 0;
        uint32 freeTalents = 0;
        uint32 epoch = 0;
        bool ready = false;
        bool building = false;
        std::array<FutureScore, EQUIPMENT_SLOT_END> equipped{};
        std::array<uint32, EQUIPMENT_SLOT_END> equippedGuid{};
        std::vector<ScoredFutureItem> bagItems;
        std::vector<FutureKeeper> keepers;
    };

    struct FutureSnapshot
    {
        std::vector<FutureKeeper> keepers;
        std::array<FutureScore, EQUIPMENT_SLOT_END> equipped{};
        std::unordered_set<uint32> candidateIds;
    };

    std::mutex g_futureGearMutex;
    std::unordered_map<uint32, FutureCache> g_futureGear;
    // Bumped when the bags or the level change. A cache hit compares this and does not walk the bags.
    std::unordered_map<uint32, uint32> g_futureEpoch;

    int PickFutureSlot(std::vector<uint8> const& slots, FutureScore const& score, std::array<bool, EQUIPMENT_SLOT_END> const& taken, std::array<FutureScore, EQUIPMENT_SLOT_END> const& equipped)
    {
        int best = -1;
        for (uint8 slot : slots)
        {
            if (slot >= EQUIPMENT_SLOT_END || taken[slot])
                continue;
            if (!ImprovesOn(score, equipped[slot]))
                continue;
            if (best < 0 || (equipped[best].present && (!equipped[slot].present || ScoreBetter(equipped[best], equipped[slot]))))
                best = int(slot);
        }
        return best;
    }

    FutureSnapshot SnapshotOf(FutureCache const& cache)
    {
        FutureSnapshot snapshot;
        snapshot.keepers = cache.keepers;
        snapshot.equipped = cache.equipped;
        for (ScoredFutureItem const& item : cache.bagItems)
            snapshot.candidateIds.insert(item.itemId);
        return snapshot;
    }

    void AddKeeperKey(std::unordered_set<std::string>& keys, FutureKeeper const& keeper)
    {
        if (!keeper.qualifier.empty())
            keys.insert(keeper.qualifier);
        keys.insert(std::to_string(keeper.itemId));
    }

    bool KeepsItemId(FutureSnapshot const& snapshot, uint32 itemId)
    {
        for (FutureKeeper const& keeper : snapshot.keepers)
            if (keeper.itemId == itemId)
                return true;
        return false;
    }

    bool WouldTakeFutureSlot(FutureSnapshot const& snapshot, Player* bot, ItemPrototype const* proto, FutureScore const& score)
    {
        std::vector<uint8> slots;
        FutureSlots(bot, proto, slots);
        std::array<bool, EQUIPMENT_SLOT_END> taken{};
        for (FutureKeeper const& keeper : snapshot.keepers)
        {
            if (keeper.slot >= EQUIPMENT_SLOT_END)
                continue;
            if (!ScoreBetter(score, keeper.score))
                taken[keeper.slot] = true;
        }
        return PickFutureSlot(slots, score, taken, snapshot.equipped) >= 0;
    }

    FutureSnapshot EnsureFutureGear(Player* bot, AiObjectContext* context, std::string const& currentQualifier)
    {
        uint32 const botGuid = bot->GetGUIDLow();
        uint32 const level = bot->GetLevel();
        uint32 const specId = sRandomItemMgr.GetPlayerSpecId(bot);
        uint32 const talentPoints = bot->CalculateTalentsPoints();
        uint32 const freeTalents = bot->GetFreeTalentPoints();

        std::unique_lock<std::mutex> lock(g_futureGearMutex);
        auto epochIt = g_futureEpoch.find(botGuid);
        if (epochIt == g_futureEpoch.end())
            epochIt = g_futureEpoch.emplace(botGuid, 0).first;
        uint32 const epoch = epochIt->second;

        FutureCache& cache = g_futureGear[botGuid];
        if (cache.building)
            return SnapshotOf(cache);

        bool const sameState = cache.ready && cache.epoch == epoch && cache.level == level && cache.specId == specId &&
            cache.talentPoints == talentPoints && cache.freeTalents == freeTalents;
        if (sameState)
            return SnapshotOf(cache);

        // Level, spec and talents change the scores. An inventory bump keeps the scores of guids that are still there.
        bool const rescoreAll = cache.level != level || cache.specId != specId ||
            cache.talentPoints != talentPoints || cache.freeTalents != freeTalents;
        std::vector<ScoredFutureItem> previousItems = rescoreAll ? std::vector<ScoredFutureItem>() : cache.bagItems;
        std::array<FutureScore, EQUIPMENT_SLOT_END> previousEquipped = cache.equipped;
        std::array<uint32, EQUIPMENT_SLOT_END> previousEquippedGuid = cache.equippedGuid;
        std::vector<FutureKeeper> previousKeepers = cache.keepers;
        cache.building = true;
        lock.unlock();

        struct ClearBuilding
        {
            uint32 guid = 0;
            bool dismiss = false;
            ~ClearBuilding()
            {
                if (dismiss)
                    return;
                std::lock_guard<std::mutex> guard(g_futureGearMutex);
                auto found = g_futureGear.find(guid);
                if (found != g_futureGear.end())
                    found->second.building = false;
            }
        } clearBuilding{ botGuid };

        std::unordered_map<uint32, ScoredFutureItem> previousByGuid;
        for (ScoredFutureItem const& item : previousItems)
            previousByGuid[item.guid] = item;

        std::vector<ScoredFutureItem> bagItems;
        auto consider = [&](Item* item)
        {
            if (!item || !item->GetProto())
                return;
            uint32 const itemGuid = item->GetGUIDLow();
            uint32 const itemId = item->GetProto()->ItemId;
            auto previous = previousByGuid.find(itemGuid);
            if (previous != previousByGuid.end() && previous->second.itemId == itemId)
            {
                bagItems.push_back(previous->second);
                return;
            }

            FutureScore score;
            if (!IsFutureCandidate(bot, item->GetProto(), score))
                return;
            score.guid = itemGuid;

            ScoredFutureItem scored;
            scored.guid = itemGuid;
            scored.itemId = itemId;
            scored.qualifier = ItemQualifier(item).GetQualifier();
            scored.score = score;
            FutureSlots(bot, item->GetProto(), scored.slots);
            bagItems.push_back(std::move(scored));
        };

        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            consider(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));

        for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
            if (Bag* bag = (Bag*)bot->GetItemByPos(INVENTORY_SLOT_BAG_0, bagSlot))
                for (uint32 j = 0; j < bag->GetBagSize(); ++j)
                    consider(bag->GetItemByPos(j));

        std::array<FutureScore, EQUIPMENT_SLOT_END> equipped{};
        std::array<uint32, EQUIPMENT_SLOT_END> equippedGuid{};
        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        {
            Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
            if (!item || !item->GetProto())
                continue;
            uint32 const itemGuid = item->GetGUIDLow();
            equippedGuid[slot] = itemGuid;
            if (!rescoreAll && previousEquippedGuid[slot] == itemGuid && previousEquipped[slot].present)
                equipped[slot] = previousEquipped[slot];
            else
                equipped[slot] = ScoreItem(bot, item->GetProto(), itemGuid);
        }

        std::vector<uint32> order(bagItems.size());
        for (uint32 i = 0; i < order.size(); ++i)
            order[i] = i;
        std::sort(order.begin(), order.end(), [&](uint32 a, uint32 b) { return ScoreBetter(bagItems[a].score, bagItems[b].score); });

        std::array<bool, EQUIPMENT_SLOT_END> taken{};
        std::vector<FutureKeeper> keepers;
        for (uint32 index : order)
        {
            ScoredFutureItem const& candidate = bagItems[index];
            int const best = PickFutureSlot(candidate.slots, candidate.score, taken, equipped);
            if (best < 0)
                continue;
            taken[best] = true;
            FutureKeeper keeper;
            keeper.slot = uint8(best);
            keeper.guid = candidate.guid;
            keeper.itemId = candidate.itemId;
            keeper.qualifier = candidate.qualifier;
            keeper.score = candidate.score;
            keepers.push_back(std::move(keeper));
        }

        std::unordered_set<std::string> oldKeys;
        std::unordered_set<std::string> newKeys;
        for (FutureKeeper const& keeper : previousKeepers)
            AddKeeperKey(oldKeys, keeper);
        for (FutureKeeper const& keeper : keepers)
            AddKeeperKey(newKeys, keeper);

        std::vector<std::string> resetQualifiers;
        for (std::string const& key : oldKeys)
            if (!key.empty() && key != currentQualifier && newKeys.find(key) == newKeys.end())
                resetQualifiers.push_back(key);
        for (std::string const& key : newKeys)
            if (!key.empty() && key != currentQualifier && oldKeys.find(key) == oldKeys.end())
                resetQualifiers.push_back(key);

        lock.lock();
        auto epochNow = g_futureEpoch.find(botGuid);
        if (epochNow == g_futureEpoch.end() || epochNow->second != epoch)
        {
            // Logout removed the entry, or an inventory change landed while this build ran.
            auto live = g_futureGear.find(botGuid);
            if (epochNow == g_futureEpoch.end())
                g_futureGear.erase(botGuid);
            else if (live != g_futureGear.end())
            {
                live->second.building = false;
                live->second.ready = false;
            }
            clearBuilding.dismiss = true;
            lock.unlock();
            return FutureSnapshot();
        }

        FutureCache& stored = g_futureGear[botGuid];
        stored.level = level;
        stored.specId = specId;
        stored.talentPoints = talentPoints;
        stored.freeTalents = freeTalents;
        stored.epoch = epoch;
        stored.equipped = equipped;
        stored.equippedGuid = equippedGuid;
        stored.bagItems = std::move(bagItems);
        stored.keepers = std::move(keepers);
        stored.ready = true;
        stored.building = false;
        clearBuilding.dismiss = true;
        FutureSnapshot snapshot = SnapshotOf(stored);
        lock.unlock();

        // Reset dirties the cached usage. It does not calculate, so this cannot recurse.
        if (context)
            for (std::string const& qualifier : resetQualifiers)
                if (context->HasValue("item usage", qualifier))
                    if (Value<ItemUsage>* value = context->GetValue<ItemUsage>("item usage", qualifier))
                        value->Reset();

        return snapshot;
    }

    ItemUsage FutureGearUsage(Player* bot, AiObjectContext* context, ItemPrototype const* proto, std::string const& currentQualifier)
    {
        FutureScore subject;
        if (!IsFutureCandidate(bot, proto, subject))
            return ItemUsage::ITEM_USAGE_NONE;

        FutureSnapshot const snapshot = EnsureFutureGear(bot, context, currentQualifier);
        if (KeepsItemId(snapshot, proto->ItemId))
            return ItemUsage::ITEM_USAGE_FUTURE;

        // Already in the bags and not selected. Another copy of a kept id is handled above.
        if (snapshot.candidateIds.find(proto->ItemId) != snapshot.candidateIds.end())
            return ItemUsage::ITEM_USAGE_NONE;

        subject.guid = 0;
        if (WouldTakeFutureSlot(snapshot, bot, proto, subject))
            return ItemUsage::ITEM_USAGE_FUTURE;

        return ItemUsage::ITEM_USAGE_NONE;
    }
}

bool ItemUsageValue::IsFutureGearKeeper(PlayerbotAI* ai, Item* item)
{
    if (!ai || !item || !item->GetProto())
        return false;
    Player* bot = ai->GetBot();
    if (!bot)
        return false;

    FutureSnapshot const snapshot = EnsureFutureGear(bot, ai->GetAiObjectContext(), "");
    uint32 const guid = item->GetGUIDLow();
    for (FutureKeeper const& keeper : snapshot.keepers)
        if (keeper.guid == guid)
            return true;
    return false;
}

bool ItemUsageValue::FutureGearWantsAnother(PlayerbotAI* ai, uint32 itemId)
{
    if (!ai || !itemId)
        return false;
    Player* bot = ai->GetBot();
    if (!bot)
        return false;

    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
    FutureScore subject;
    if (!IsFutureCandidate(bot, proto, subject))
        return false;

    FutureSnapshot const snapshot = EnsureFutureGear(bot, ai->GetAiObjectContext(), std::to_string(itemId));
    subject.guid = 0;
    return WouldTakeFutureSlot(snapshot, bot, proto, subject);
}

void ItemUsageValue::ClearFutureGearCache(uint32 botGuid)
{
    std::lock_guard<std::mutex> lock(g_futureGearMutex);
    g_futureGear.erase(botGuid);
    g_futureEpoch.erase(botGuid);
}

void ItemUsageValue::InvalidateFutureGearCache(uint32 botGuid)
{
    if (!botGuid)
        return;

    std::lock_guard<std::mutex> lock(g_futureGearMutex);
    ++g_futureEpoch[botGuid];
    auto found = g_futureGear.find(botGuid);
    if (found != g_futureGear.end())
        found->second.ready = false;
}

ItemUsage ItemUsageValue::Calculate()
{
    ItemQualifier itemQualifier(qualifier, false);
    uint32 itemId = itemQualifier.GetId();
    if (!itemId)
        return ItemUsage::ITEM_USAGE_NONE;

    const ItemPrototype* proto = sObjectMgr.GetItemPrototype(itemId);
    if (!proto)
        return ItemUsage::ITEM_USAGE_NONE;

    //FORCE
    ForceItemUsage forceUsage = AI_VALUE2_EXISTS(ForceItemUsage, "force item usage", proto->ItemId, ForceItemUsage::FORCE_USAGE_NONE);

    if (forceUsage == ForceItemUsage::FORCE_USAGE_GREED)
        return ItemUsage::ITEM_USAGE_FORCE_GREED;

    if (forceUsage == ForceItemUsage::FORCE_USAGE_NEED)
        return ItemUsage::ITEM_USAGE_FORCE_NEED;

    if (forceUsage == ForceItemUsage::FORCE_USAGE_KEEP)
    {
        ItemUsage equip = QueryItemUsageForEquip(itemQualifier, bot);
        if (equip == ItemUsage::ITEM_USAGE_EQUIP || equip == ItemUsage::ITEM_USAGE_BAD_EQUIP || equip == ItemUsage::ITEM_USAGE_BROKEN_EQUIP)
            return equip;
        return ItemUsage::ITEM_USAGE_KEEP;
    }

    if (forceUsage == ForceItemUsage::FORCE_USAGE_EQUIP)
    {
        ItemUsage equip = QueryItemUsageForEquip(itemQualifier, bot);
        if (equip == ItemUsage::ITEM_USAGE_EQUIP || equip == ItemUsage::ITEM_USAGE_BAD_EQUIP || equip == ItemUsage::ITEM_USAGE_BROKEN_EQUIP)
            return equip;
        if (bot->CanUseItem(proto) == EQUIP_ERR_OK && proto->InventoryType != INVTYPE_NON_EQUIP)
            return ItemUsage::ITEM_USAGE_EQUIP;
        return ItemUsage::ITEM_USAGE_KEEP;
    }

    if (forceUsage == ForceItemUsage::FORCE_USAGE_BAG)
        return ItemUsage::ITEM_USAGE_KEEP;

    if (bot->GetGuildId())
    {
        std::vector<GuildShareItemEntry> shareList = AI_VALUE(std::vector<GuildShareItemEntry>, "guild share list");
        if (!shareList.empty())
        {
            for (const auto& entry : shareList)
            {
                if (entry.itemId == itemId)
                    return ItemUsage::ITEM_USAGE_KEEP;

                ItemPrototype const* craftProto = sObjectMgr.GetItemPrototype(entry.itemId);
                if (craftProto)
                {
                    std::vector<std::pair<uint32, uint32>> reagents = GetAllReagentItemIdsForCraftingItem(craftProto);
                    for (const auto& [reagentId, reagentCount] : reagents)
                    {
                        if (reagentId == itemId)
                            return ItemUsage::ITEM_USAGE_KEEP;
                    }
                }
            }
        }
    }

    //KEEP HEARTHSTONE/SCOURGESTONE
    if (proto->ItemId == 6948 || proto->ItemId == 40582)
        return ItemUsage::ITEM_USAGE_KEEP;

    //WARLOCKS GOT TO KEEP SOULSHARDS (keep at least 10)
    if (bot->getClass() == CLASS_WARLOCK && proto->ItemId == 6265 && CurrentStacks(ai, proto) <= 10)
        return ItemUsage::ITEM_USAGE_KEEP;

    //SKILL
    if (ai->HasActivePlayerMaster())
    {
        if (IsItemUsefulForSkill(proto))
            return ItemUsage::ITEM_USAGE_SKILL;

        if (IsItemNeededForSkill(proto))
        {
            float stacks = CurrentStacks(ai, proto);
            if (stacks < 1)
                return ItemUsage::ITEM_USAGE_SKILL; //Buy more.
            else if (stacks == 1)
                return ItemUsage::ITEM_USAGE_KEEP; //Keep in inventory.
        }
    }
    else
    {
        bool needItem = false;

        if (IsItemNeededForSkill(proto))
        {
            float stacks = CurrentStacks(ai, proto);
            if (stacks < 1)
                return ItemUsage::ITEM_USAGE_SKILL; //Buy more.
            else if (stacks == 1)
                return ItemUsage::ITEM_USAGE_KEEP; //Keep in inventory.
        }
        else
        {
            bool lowBagSpace = AI_VALUE(uint8, "bag space") > 50;

            if (proto->Class == ITEM_CLASS_TRADE_GOODS || proto->Class == ITEM_CLASS_MISC || proto->Class == ITEM_CLASS_REAGENT)
                needItem =!ai->HasCheat(BotCheatMask::item) && IsItemNeededForUsefullCraft(proto, lowBagSpace);
            else if (proto->Class == ITEM_CLASS_RECIPE)
            {
                if (bot->HasSpell(GetRecipeSpell(proto)))
                    needItem = false;
                else
                    needItem = bot->CanUseItem(proto) == EQUIP_ERR_OK;
            }
        }

        if (needItem)
        {
            float stacks = CurrentStacks(ai, proto);

            if (proto->Class == ITEM_CLASS_RECIPE && stacks > 0) //Only buy one recipe.
                return ItemUsage::ITEM_USAGE_KEEP;

            if (stacks < 1)
                return ItemUsage::ITEM_USAGE_SKILL; //Buy more.
            else if (stacks == 1)
                return ItemUsage::ITEM_USAGE_KEEP; //Do not buy more.
        }
    }

    //USE
    if (proto->Class == ITEM_CLASS_KEY)
        return ItemUsage::ITEM_USAGE_USE;

    if (proto->Class == ITEM_CLASS_CONSUMABLE && !ai->HasCheat(BotCheatMask::item))
    {
        std::string foodType = "";

        if (IsHpFoodOrDrink(proto))
        {
            foodType = "food";
        }
        else if (IsManaFoodOrDrink(proto))
        {
            foodType = "drink";
        }
        else if (IsHealingPotion(proto))
        {
            foodType = "healing potion";
        }
        else if (IsManaPotion(proto))
        {
            foodType = "mana potion";
        }
        else if (IsBandage(proto))
        {
            foodType = "bandage";
        }

        bool botHasHealingSpells = bot->getClass() == CLASS_PALADIN || bot->getClass() == CLASS_PRIEST || bot->getClass() == CLASS_DRUID || bot->getClass() == CLASS_SHAMAN;

        //itemlevel 1 consumables are mostly level-independent
        bool isAppropriateConsumableLevel = proto->RequiredLevel <= bot->GetLevel()
            && (proto->ItemLevel == 1 || proto->ItemLevel >= bot->GetLevel());

        bool isAppropriateConsumable = isAppropriateConsumableLevel
            && (IsHpFoodOrDrink(proto) || IsHealingPotion(proto) || (IsBandage(proto) && !botHasHealingSpells) || (bot->HasMana() && (IsManaFoodOrDrink(proto) || IsManaPotion(proto))));

        if (isAppropriateConsumable && bot->CanUseItem(proto) == EQUIP_ERR_OK)
        {
            float stacks = BetterStacks(proto, foodType);

            if (stacks < 1)
            {
                stacks += CurrentStacks(ai, proto);

                if (stacks < 1)
                    return ItemUsage::ITEM_USAGE_USE; //Buy some to get to 1 stack
                else if (stacks < 2)       
                    return ItemUsage::ITEM_USAGE_KEEP; //Keep the item if less than 2 stack
            }
        }
    }

    if (proto->Class == ITEM_CLASS_REAGENT && SpellsUsingItem(proto->ItemId, bot).size())
    {
        float stacks = CurrentStacks(ai, proto);

        if (stacks < 1)
            return ItemUsage::ITEM_USAGE_USE;
        else if (stacks < 2)
            return ItemUsage::ITEM_USAGE_KEEP;
    }

    //EQUIP
    if (MountValue::GetMountSpell(itemId) && bot->CanUseItem(proto) == EQUIP_ERR_OK && MountValue::GetSpeed(MountValue::GetMountSpell(itemId)))
    {
        std::vector<MountValue> mounts = AI_VALUE(std::vector<MountValue>, "mount list");

        if (mounts.empty())
            return ItemUsage::ITEM_USAGE_EQUIP;

        uint32 newSpeed[2] = { MountValue::GetSpeed(MountValue::GetMountSpell(itemId), false), MountValue::GetSpeed(MountValue::GetMountSpell(itemId), true) };

        bool hasBetterMount = false, hasSameMount = false;

        for (auto& mount : mounts)
        {
            for (bool canFly : {true, false})
            {
                if (!newSpeed[canFly])
                    continue;

                uint32 currentSpeed = mount.GetSpeed(canFly);

                if (currentSpeed > newSpeed[canFly])
                    hasBetterMount = true;
                else if (currentSpeed == newSpeed[canFly])
                    hasSameMount = true;
            }

            if (hasBetterMount)
                break;
        }

        if (!hasBetterMount)
            return hasSameMount ? ItemUsage::ITEM_USAGE_KEEP : ItemUsage::ITEM_USAGE_EQUIP;
    }

    ItemUsage equip = QueryItemUsageForEquip(itemQualifier, bot);
    if (equip != ItemUsage::ITEM_USAGE_NONE)
        return equip;

    // FUTURE_GEAR_20261022: too high to wear, but worth keeping for a few levels.
    // Quest items keep their own usage so turn-ins are unchanged.
    // QUEST_ITEM_PROTECT_20261024: also for a COMPLETE quest that still has to be turned in;
    // a FUTURE duplicate may be dropped by the loot trash pass.
    if (!IsQuestItemReserved(bot, itemId))
        if (ItemUsage future = FutureGearUsage(bot, context, proto, itemQualifier.GetQualifier()); future == ItemUsage::ITEM_USAGE_FUTURE)
            return future;

#ifdef MANGOSBOT_TWO
    if (proto->Class == ITEM_CLASS_GLYPH)
        if (!ai->HasCheat(BotCheatMask::glyph) && AI_VALUE2(bool, "glyph is upgrade", itemId))
            return ItemUsage::ITEM_USAGE_EQUIP;
#endif

    if (forceUsage == ForceItemUsage::FORCE_USAGE_EQUIP)
        return ItemUsage::ITEM_USAGE_KEEP;

    //DISENCHANT
    // QUEST_ITEM_PROTECT_20261024: never disenchant an item a quest in the log still needs.
    if ((proto->Class == ITEM_CLASS_ARMOR || proto->Class == ITEM_CLASS_WEAPON) && proto->Bonding != BIND_WHEN_PICKED_UP &&
        ai->HasSkill(SKILL_ENCHANTING) && proto->Quality >= ITEM_QUALITY_UNCOMMON && !IsQuestItemReserved(bot, itemId))
    {
        if (proto->DisenchantID)
        {

#ifndef MANGOSBOT_ZERO
            // 2.0.x addon: Check player enchanting level against the item disenchanting requirements
            int32 item_disenchantskilllevel = proto->RequiredDisenchantSkill;
            if (item_disenchantskilllevel <= int32(bot->GetSkillValue(SKILL_ENCHANTING)))
            {
#endif
                Item* item = CurrentItem(proto, bot);

                //Bot has budget to replace the item it wants to disenchant.
                if (!item || !sRandomPlayerbotMgr.IsRandomBot(bot) || AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::tradeskill) > proto->BuyPrice)
                    return ItemUsage::ITEM_USAGE_DISENCHANT;

#ifndef MANGOSBOT_ZERO
            }
#endif
        }
    }

    //QUEST
    if (!ai->GetMaster() || !sPlayerbotAIConfig.syncQuestWithPlayer || !IsNeededForQuest(ai->GetMaster(), itemId))
    {
        if (IsNeededForQuest(bot, itemId))
            return ItemUsage::ITEM_USAGE_QUEST;
        // QUEST_ITEM_PROTECT_20261024: enough collected, or the quest is already COMPLETE.
        // The old check (IsNeededForQuest(.., true) && CurrentStacks < 2) only covered
        // INCOMPLETE quests, so a finished quest's items fell through to VENDOR/NONE and were
        // sold or destroyed before turn-in. KEEP is never sold, AH'd or destroyed.
        else if (IsQuestItemReserved(bot, itemId))
            return ItemUsage::ITEM_USAGE_KEEP;
    }

    // AMMO
    // GEAR_PROGRESS_W1_20261026 B1: organic TESTBOTs judge a thrown weapon only as a
    // ranged-slot weapon (QueryItemUsageForEquip above compares it with the worn
    // one). The branch below compares thrown weapons with PLAYER_AMMO_ID, which is
    // always 0 for thrown, so each one came back EQUIP and was bought, equipped and
    // sold again. Arrows and bullets, and every other bot, keep the branch.
    bool const organicThrownIsWeapon = gear_progress::ThrownIsWeaponNotAmmo(IsOrganicGearBot(bot),
        proto->Class, proto->SubClass, ITEM_CLASS_WEAPON, ITEM_SUBCLASS_WEAPON_THROWN);
if (!organicThrownIsWeapon &&
    (proto->Class == ITEM_CLASS_PROJECTILE || 
     (proto->Class == ITEM_CLASS_WEAPON && proto->SubClass == ITEM_SUBCLASS_WEAPON_THROWN)) &&
    bot->CanUseItem(proto) == EQUIP_ERR_OK)
{
    if ((bot->getClass() == CLASS_HUNTER && proto->Class != ITEM_CLASS_WEAPON) ||
        bot->getClass() == CLASS_ROGUE ||
        bot->getClass() == CLASS_WARRIOR)
    {
        Item* const pItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
        if (pItem)
        {
            uint32 ammoClass = ITEM_CLASS_PROJECTILE;
            uint32 subClass = 0;

            switch (pItem->GetProto()->SubClass)
            {
                case ITEM_SUBCLASS_WEAPON_GUN:
                    subClass = ITEM_SUBCLASS_BULLET;
                    break;
                case ITEM_SUBCLASS_WEAPON_BOW:
                case ITEM_SUBCLASS_WEAPON_CROSSBOW:
                    subClass = ITEM_SUBCLASS_ARROW;
                    break;
                case ITEM_SUBCLASS_WEAPON_THROWN:
                    ammoClass = ITEM_CLASS_WEAPON;
                    subClass = ITEM_SUBCLASS_WEAPON_THROWN;
                    break;
            }

            if (proto->Class == ammoClass && proto->SubClass == subClass)
            {
                uint32 currentAmmoId = bot->GetUInt32Value(PLAYER_AMMO_ID);
                const ItemPrototype* currentAmmoProto = nullptr;
                if (currentAmmoId)
                    currentAmmoProto = sObjectMgr.GetItemPrototype(currentAmmoId);

                float betterAmmoStacks = BetterStacks(proto, "ammo"); // how much better ammo we have
                float needAmmo = (bot->getClass() == CLASS_HUNTER) ? 8 : 2;

                if (ai->HasCheat(BotCheatMask::item))
                    needAmmo = 1;

                                    // fallback: equip any ammo if no ammo equipped
                if (!currentAmmoId)
                {
                                    // check if this proto exists in bags
                if (ai->HasItemInInventory(proto->ItemId))
                return ItemUsage::ITEM_USAGE_EQUIP;
                }

                // If no better ammo exists
                if (betterAmmoStacks <= 0)
                {
                    // Equip this ammo if not already equipped
                    if (currentAmmoId != proto->ItemId)
                        return ItemUsage::ITEM_USAGE_EQUIP;
                }

                // If this ammo is already equipped or after equipping
                float totalStacks = betterAmmoStacks + CurrentStacks(ai, proto);

                if (totalStacks < needAmmo)            // Not enough ammo, buy more
                    return ItemUsage::ITEM_USAGE_AMMO;
                else if (totalStacks < needAmmo + 1)   // Enough ammo, but keep it
                    return ItemUsage::ITEM_USAGE_KEEP;
            }
        }
    }
}

    //KEEP
    if (proto->Quality >= ITEM_QUALITY_EPIC && sPlayerbotAIConfig.botsSaveEpics && !sRandomPlayerbotMgr.IsRandomBot(bot))
        return ItemUsage::ITEM_USAGE_KEEP;

    if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE)
    {
        uint8 maxExpansionCharacterLevel = 60;
#ifdef MANGOSBOT_ONE
        maxExpansionCharacterLevel = 70;
#endif
#ifdef MANGOSBOT_TWO
        maxExpansionCharacterLevel = 80;
#endif

        //keep relevant class consumables (e.g. rogue poisons)
        if (proto->AllowableClass == bot->getClass() && proto->RequiredLevel + 6 >= bot->GetLevel())
        {
            if (bot->GetLevel() == maxExpansionCharacterLevel && proto->RequiredLevel + 6 >= bot->GetLevel())
            {
                return ItemUsage::ITEM_USAGE_USE;
            }

            if (bot->GetLevel() == maxExpansionCharacterLevel && proto->RequiredLevel + 10 >= bot->GetLevel())
            {
                return ItemUsage::ITEM_USAGE_USE;
            }
        }
    }

    uint32 ahPrice = 0;

    //VENDOR/AH
    if (proto->SellPrice > 0 || AI_VALUE2_EXISTS(int, "manual int", "expected ah sell price for " + std::to_string(itemId),-1) != 0)
    {
        ItemUsage sellUsage = ItemUsage::ITEM_USAGE_VENDOR;

        if (!ai->HasActivePlayerMaster())
        {
            uint32 maxSellPrice = proto->SellPrice;

            if (proto->Stackable)
                maxSellPrice *= proto->Stackable;

            uint32 minimumSellPrice = bot->GetMoney() / 1000;

            if (maxSellPrice < minimumSellPrice) //Do not loot items less than 0.1% of bot's gold per stack. 
                sellUsage = ItemUsage::ITEM_USAGE_NONE;
        }

#ifdef MANGOSBOT_TWO
        if(bot->GetMapId() == 609)
            return sellUsage;
#endif

        //if item value is significantly higher than its vendor sell price and we actually have money to place the item on ah.
        uint32 ahMoney = AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::ah);

        if(!ahMoney && AI_VALUE(uint8, "bag space") > 80)
            return sellUsage;

        if (!IsMoreProfitableToSellToAHThanToVendor(proto, bot))
            return sellUsage;

        Item* item = CurrentItem(proto, bot);
        uint32 count = item ? item->GetCount() : 1;

        uint32 sellPrice = proto->SellPrice * count;

        uint32 depositCost = GetAhDepositCost(proto, count);
        
        uint32 ahPrice = ItemUsageValue::GetBotSellPrice(proto, bot) * count;

        if(proto->SellPrice == 0)
            SET_AI_VALUE2(int, "manual int", "expected ah sell price for " + std::to_string(itemId), ahPrice);

        if (ahPrice < depositCost)
            return sellUsage; //The AH desposit is higher than the money gained.

        if (ahPrice - depositCost < sellPrice)
            return sellUsage; //It costs more to AH then sell.

        if (ahPrice - depositCost - sellPrice < bot->GetMoney() / 500)
            return sellUsage; //Do not move to AH for items with less than 0.2% of bots gold markup.

        if(depositCost > ahMoney && AI_VALUE(uint8, "bag space") > 80) 
            return sellUsage; //We simply do not have the money to put this on AH.

        if(!item) 
            return ItemUsage::ITEM_USAGE_AH;   //We can't determine if this item is soulboud (yet) or broken so we assume we can AH this.      

        bool soulBound = (proto->Bonding == BIND_WHEN_EQUIPPED) && item->IsSoulBound();

        if (soulBound)
            return sellUsage; //Item is soulbound so can't AH.

        uint32 repairCost = RepairCostValue::RepairCost(item);

        if (ahPrice < proto->SellPrice + repairCost)
            return sellUsage;  //Repairing costs more than the AH profit.

        if (repairCost > 0)
            return ItemUsage::ITEM_USAGE_BROKEN_AH; //Keep until repaired so we can AH later.

        return ItemUsage::ITEM_USAGE_AH;
    }

    //NONE
    return ItemUsage::ITEM_USAGE_NONE;
}

// GEAR_PIPELINE_W1_20261124: one native-validated destination and hand-set
// comparison for loot, rewards, vendors, auctions and actual bag instances.
namespace
{
    bool IsHandSlot(uint8 slot)
    {
        return slot == EQUIPMENT_SLOT_MAINHAND || slot == EQUIPMENT_SLOT_OFFHAND;
    }

    bool BrokenGear(Item* item)
    {
        return item && item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY) &&
            !item->GetUInt32Value(ITEM_FIELD_DURABILITY);
    }

    gear_pipeline::Score GearScore(Player* bot, ItemQualifier qualifier, uint32 spec)
    {
        ItemPrototype const* proto = qualifier.GetProto();
        return { sRandomItemMgr.ItemStatWeight(bot, qualifier, spec), proto->Quality, proto->ItemLevel };
    }

    gear_pipeline::Score WornScore(Player* bot, Item* item, uint32 spec)
    {
        return !item || BrokenGear(item) ? gear_pipeline::Score{} : GearScore(bot, ItemQualifier(item), spec);
    }

    bool BetterGearGain(GearEquipPlan const& a, GearEquipPlan const& b)
    {
        int64 const aw = int64(a.after.weight) - int64(a.before.weight);
        int64 const bw = int64(b.after.weight) - int64(b.before.weight);
        if (aw != bw) return aw > bw;
        int64 const aq = int64(a.after.quality) - int64(a.before.quality);
        int64 const bq = int64(b.after.quality) - int64(b.before.quality);
        if (aq != bq) return aq > bq;
        return int64(a.after.level) - a.before.level > int64(b.after.level) - b.before.level;
    }
}

GearEquipPlan ItemUsageValue::GetEquipPlan(ItemQualifier& qualifier, Player* bot, Item* item,
    std::list<Item*> const* handItems)
{
    GearEquipPlan best;
    ItemPrototype const* proto = qualifier.GetProto();
    PlayerbotAI* ai = GetBotAI(bot);
    if (!proto || !ai || ai->IsRealPlayer() ||
        (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON) ||
        proto->InventoryType == INVTYPE_NON_EQUIP || proto->InventoryType == INVTYPE_AMMO)
        return best;
    AiObjectContext* context = ai->GetAiObjectContext();
    if (bot->CanUseItem(proto) != EQUIP_ERR_OK)
        return best;

    std::list<Item*> localHands;
    bool handsLoaded = false;
    bool const handType = proto->InventoryType == INVTYPE_WEAPON || proto->InventoryType == INVTYPE_2HWEAPON ||
        proto->InventoryType == INVTYPE_WEAPONMAINHAND || proto->InventoryType == INVTYPE_WEAPONOFFHAND ||
        proto->InventoryType == INVTYPE_SHIELD || proto->InventoryType == INVTYPE_HOLDABLE;
    // Match the physical qualifier, not the first item sharing its template.
    // A hand acquisition reuses this same lookup as its partner snapshot.
    if (!item)
    {
        std::string const lookup = handType ? "inventory" : ChatHelper::formatItem(qualifier);
        std::list<Item*> const ownedItems = AI_VALUE2(std::list<Item*>, "inventory items", lookup);
        if (handType && !handItems)
        {
            localHands = ownedItems;
            handItems = &localHands;
            handsLoaded = true;
        }
        for (Item* owned : ownedItems)
            if (ItemQualifier(owned) == qualifier && !owned->IsEquipped())
            {
                item = owned;
                break;
            }
    }
    if (item && item->IsEquipped())
        return best;

    uint32 const spec = sRandomItemMgr.GetPlayerSpecId(bot);
    bool const forcedNew = AI_VALUE2_EXISTS(ForceItemUsage, "force item usage", proto->ItemId,
        ForceItemUsage::FORCE_USAGE_NONE) == ForceItemUsage::FORCE_USAGE_EQUIP;
    bool const questNew = MustEquipForQuest(proto, bot);
    bool const realSpec = bot->GetLevel() >= 10 && bot->CalculateTalentsPoints() > bot->GetFreeTalentPoints();
    auto suitable = [&](ItemPrototype const* p)
    {
        if (realSpec && (p->Class == ITEM_CLASS_WEAPON || p->InventoryType == INVTYPE_SHIELD || p->InventoryType == INVTYPE_HOLDABLE))
            return sRandomItemMgr.ShouldEquipWeaponForSpec(bot->getClass(), spec, p);
        switch (p->InventoryType)
        {
            case INVTYPE_HEAD: case INVTYPE_SHOULDERS: case INVTYPE_CHEST: case INVTYPE_ROBE:
            case INVTYPE_WAIST: case INVTYPE_LEGS: case INVTYPE_FEET: case INVTYPE_WRISTS: case INVTYPE_HANDS:
                return sRandomItemMgr.ShouldEquipArmorForSpec(bot->getClass(), spec, p);
            default: return true; // jewelry, cloak, relic and shield are not body armor types
        }
    };
    auto locked = [&](Item* worn)
    {
        return worn && (MustEquipForQuest(worn->GetProto(), bot) ||
            AI_VALUE2_EXISTS(ForceItemUsage, "force item usage", worn->GetEntry(), ForceItemUsage::FORCE_USAGE_NONE) == ForceItemUsage::FORCE_USAGE_EQUIP);
    };
    auto valid = [&](ItemPrototype const* p, Item* physical, uint8 slot)
    {
        uint16 dest = 0;
        return bot->CanEquipItem(slot, dest, p, physical, true, true, true) == EQUIP_ERR_OK && (dest & 255) == slot;
    };
    gear_pipeline::Score const score = GearScore(bot, qualifier, spec);
    bool const contributes = score.weight || proto->Armor || proto->Block || proto->Damage[0].DamageMax > 0 || proto->Spells[0].SpellId;
    if (!contributes && !forcedNew && !questNew &&
        proto->InventoryType != INVTYPE_BODY && proto->InventoryType != INVTYPE_TABARD)
        return best;

    std::vector<uint8> slots;
    FutureSlots(bot, proto, slots); // native validation below remains authoritative
    if (proto->InventoryType == INVTYPE_BODY) slots.push_back(EQUIPMENT_SLOT_BODY);
    if (proto->InventoryType == INVTYPE_TABARD) slots.push_back(EQUIPMENT_SLOT_TABARD);
    Item* mh = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
    Item* oh = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
    bool const twoHandWorn = mh && mh->GetProto()->InventoryType == INVTYPE_2HWEAPON;

    for (uint8 slot : slots)
    {
        if (!valid(proto, item, slot)) continue;
        Item* old = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        bool const hand = IsHandSlot(slot);
        bool const replacesBoth = hand && (twoHandWorn || proto->InventoryType == INVTYPE_2HWEAPON);
        if (locked(old) || (replacesBoth && (locked(mh) || locked(oh)))) continue;
        bool const fitsSpec = suitable(proto);
        // GEAR_WARRIOR_W2_20261026 F2: retain the organic empty-slot promotion.
        bool const leveling = gear_progress::LevelingEquipRuleApplies(IsOrganicGearBot(bot), bot->GetLevel());
        // Preserve organic W2 low-level borrowing and the established empty
        // BAD_EQUIP fallback. Occupied slots otherwise retain spec suitability.
        bool const borrowArmor = leveling && score.weight && !(realSpec && proto->Class == ITEM_CLASS_WEAPON);
        if (!forcedNew && !questNew && !fitsSpec && (old || replacesBoth) && !borrowArmor) continue;
        if (!forcedNew && !questNew && realSpec && proto->Class == ITEM_CLASS_WEAPON && !fitsSpec && (old || replacesBoth)) continue;

        auto consider = [&](Item* partner)
        {
            GearEquipPlan plan;
            plan.slot = slot;
            plan.partner = partner;
            plan.before = hand ? gear_pipeline::Add(WornScore(bot, mh, spec), WornScore(bot, oh, spec)) : WornScore(bot, old, spec);
            plan.after = score;
            if (hand && proto->InventoryType != INVTYPE_2HWEAPON)
            {
                Item* other = partner ? partner : (slot == EQUIPMENT_SLOT_MAINHAND ? oh : mh);
                if (other == item || (other && other->GetProto()->InventoryType == INVTYPE_2HWEAPON))
                {
                    if (slot == EQUIPMENT_SLOT_OFFHAND) return; // needs a planned 1H mainhand
                    other = nullptr;
                }
                if (partner)
                {
                    if (locked(slot == EQUIPMENT_SLOT_MAINHAND ? oh : mh)) return;
                    ForceItemUsage const partnerForce = AI_VALUE2_EXISTS(ForceItemUsage, "force item usage", partner->GetEntry(), ForceItemUsage::FORCE_USAGE_NONE);
                    if (partnerForce == ForceItemUsage::FORCE_USAGE_BAG || partnerForce == ForceItemUsage::FORCE_USAGE_GREED ||
                        partnerForce == ForceItemUsage::FORCE_USAGE_NEED) return;
                    if (bot->GetGuildId())
                        for (GuildShareItemEntry const& entry : AI_VALUE(std::vector<GuildShareItemEntry>, "guild share list"))
                            if (entry.itemId == partner->GetEntry()) return;
                    uint8 const otherSlot = slot == EQUIPMENT_SLOT_MAINHAND ? EQUIPMENT_SLOT_OFFHAND : EQUIPMENT_SLOT_MAINHAND;
                    if (partner == item || BrokenGear(partner) || !suitable(partner->GetProto()) ||
                        partner->GetProto()->InventoryType == INVTYPE_2HWEAPON || !valid(partner->GetProto(), partner, otherSlot)) return;
                    // Native per-slot checks see the worn set; also enforce a
                    // unique-equipped restriction between the two planned items.
                    if (partner->GetEntry() == proto->ItemId && (proto->Flags & ITEM_FLAG_UNIQUE_EQUIPPED)) return;
                }
                if (other) plan.after = gear_pipeline::Add(plan.after, WornScore(bot, other, spec));
            }
            bool const questEquip = questNew;
            plan.priority = questEquip ? 2 : (forcedNew ? 1 : 0);
            bool const tabardChange = proto->InventoryType == INVTYPE_TABARD && old && old->GetEntry() != proto->ItemId;
            if (gear_pipeline::Compare(plan.after, plan.before) <= 0 && !questEquip && !forcedNew && !tabardChange) return;
            bool const shouldEquip = score.weight && fitsSpec;
            bool const promoted = gear_progress::EmptySlotShouldEquip(shouldEquip, leveling, score.weight > 0,
                realSpec && proto->Class == ITEM_CLASS_WEAPON);
            plan.usage = BrokenGear(item) ? ItemUsage::ITEM_USAGE_BROKEN_EQUIP :
                (shouldEquip || (!old && promoted) || (old && borrowArmor) || questEquip || forcedNew || tabardChange ? ItemUsage::ITEM_USAGE_EQUIP : ItemUsage::ITEM_USAGE_BAD_EQUIP);
            if (best.slot == NULL_SLOT || BetterGearGain(plan, best)) best = plan;
        };
        consider(nullptr);
        // Compare available pairs as well as single-slot changes. The normal
        // equip event passes its one existing snapshot; no periodic scan/cache.
        if (hand && proto->InventoryType != INVTYPE_2HWEAPON)
        {
            if (!handItems && !handsLoaded)
            {
                FindAllItemVisitor visitor;
                ai->InventoryIterateItems(&visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
                localHands = visitor.GetResult();
                handsLoaded = true;
            }
            for (Item* partner : handItems ? *handItems : localHands)
                consider(partner);
        }
    }
    return best;
}

bool ItemUsageValue::IsProtectedGear(Player* bot, Item* item)
{
    if (!item || item->IsEquipped()) return false;
    ItemQualifier qualifier(item);
    ItemUsage const usage = GetEquipPlan(qualifier, bot, item).usage;
    return usage == ItemUsage::ITEM_USAGE_EQUIP || usage == ItemUsage::ITEM_USAGE_BAD_EQUIP || usage == ItemUsage::ITEM_USAGE_BROKEN_EQUIP;
}

void ItemUsageValue::GearInventoryChanged(PlayerbotAI* ai)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    if (AI_VALUE2_EXISTS(bool, "manual bool", "gear equip pending", false))
        SET_AI_VALUE2(bool, "manual bool", "gear equip retry", true);
}

ItemUsage ItemUsageValue::QueryItemUsageForEquip(ItemQualifier& itemQualifier, Player* bot)
{
    ItemPrototype const* itemProto = itemQualifier.GetProto();
    if (!itemProto) return ItemUsage::ITEM_USAGE_NONE;
    // Preserve the existing cosmetic tabard preference; it is not a combat
    // upgrade and must not participate in hand/armor score ordering.
    if (itemProto->InventoryType == INVTYPE_TABARD)
        if (Item* old = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_TABARD))
        {
            if (itemProto->ItemId == old->GetEntry()) return ItemUsage::ITEM_USAGE_KEEP;
            if (CurrentStacks(GetBotAI(bot), itemProto))
                return urand(1, 100) <= 10 ? ItemUsage::ITEM_USAGE_EQUIP : ItemUsage::ITEM_USAGE_KEEP;
        }
    if (itemProto->Class == ITEM_CLASS_ARMOR || itemProto->Class == ITEM_CLASS_WEAPON)
        return GetEquipPlan(itemQualifier, bot).usage;
    if (bot->CanUseItem(itemProto) != EQUIP_ERR_OK) return ItemUsage::ITEM_USAGE_NONE;
    uint16 dest = 0;
    if (bot->CanEquipItem(NULL_SLOT, dest, itemProto, nullptr, true, true, true) != EQUIP_ERR_OK)
        return ItemUsage::ITEM_USAGE_NONE;

    if (itemProto->Class == ITEM_CLASS_QUIVER)
    {
        Item* equippedRangedWeapon = bot->GetWeaponForAttack(WeaponAttackType::RANGED_ATTACK, false, false);

        if (bot->getClass() == CLASS_HUNTER && equippedRangedWeapon)
        {
            ItemPrototype const* rangedWeaponItemProto = equippedRangedWeapon->GetProto();
            if (!rangedWeaponItemProto)
                return ItemUsage::ITEM_USAGE_NONE;

            bool isCorrectQuiverTypeForCurrentWeapon = false;

            if (itemProto->SubClass == ITEM_SUBCLASS_AMMO_POUCH)
            {
                if (rangedWeaponItemProto->SubClass == ItemSubclassWeapon::ITEM_SUBCLASS_WEAPON_GUN)
                {
                    isCorrectQuiverTypeForCurrentWeapon = true;
                }
            }
            else {
                if (rangedWeaponItemProto->SubClass == ItemSubclassWeapon::ITEM_SUBCLASS_WEAPON_BOW
                    || rangedWeaponItemProto->SubClass == ItemSubclassWeapon::ITEM_SUBCLASS_WEAPON_CROSSBOW)
                {
                    isCorrectQuiverTypeForCurrentWeapon = true;
                }
            }

            if (!isCorrectQuiverTypeForCurrentWeapon)
                return ItemUsage::ITEM_USAGE_NONE;

            std::vector<Bag*> equippedQuivers = GetBotAI(bot)->GetEquippedQuivers();

            for (auto quiver : equippedQuivers)
            {
                if (quiver->GetProto()->ItemLevel < itemProto->ItemLevel)
                {
                    return ItemUsage::ITEM_USAGE_EQUIP;
                }

                if (quiver->GetProto()->ItemLevel == itemProto->ItemLevel && quiver->GetProto()->Quality < itemProto->Quality)
                {
                    return ItemUsage::ITEM_USAGE_EQUIP;
                }

                //no need to check for quiver container slots size, higher ilvl/quality checks is enough
            }
        }

        return ItemUsage::ITEM_USAGE_NONE;
    }

    if (itemProto->Class == ITEM_CLASS_CONTAINER)
    {
        if (itemProto->SubClass != ITEM_SUBCLASS_CONTAINER)
            return ItemUsage::ITEM_USAGE_NONE; //Todo add logic for non-bag containers. We want to look at professions/class and only replace if non-bag is larger than bag.

        if (GetSmallestBagSize(bot) >= itemProto->ContainerSlots)
            return ItemUsage::ITEM_USAGE_NONE;

        return ItemUsage::ITEM_USAGE_EQUIP;
    }

    return ItemUsage::ITEM_USAGE_NONE;
}

//Return smaltest bag size equipped
uint32 ItemUsageValue::GetSmallestBagSize(Player* bot)
{
    int8 curSlot = 0;
    uint32 curSlots = 0;
    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        const Bag* const pBag = (Bag*)bot->GetItemByPos(INVENTORY_SLOT_BAG_0, bag);
        if (pBag)
        {
            if (curSlot > 0 && curSlots < pBag->GetBagSize())
                continue;

            curSlot = pBag->GetSlot();
            curSlots = pBag->GetBagSize();
        }
        else
            return 0;
    }

    return curSlots;
}

std::string ItemUsageValue::ReasonForNeed(ItemUsage usage, ItemQualifier qualifier, uint32 count, Player* bot)
{
    std::map<std::string, std::string> placeholders;
    placeholders["%item"] = ChatHelper::formatItem(qualifier);

    switch (usage)
    {
    case ItemUsage::ITEM_USAGE_EQUIP:
    {
        if (!qualifier || !bot)
            return BOT_TEXT2("for equiping as upgrade.", placeholders);

        Item* currentItem = ItemUsageValue::CurrentItemInSlot(qualifier.GetProto(), bot);
        if (!currentItem)
            return BOT_TEXT2("for equiping as upgrade because the slot is empty.", placeholders);

        placeholders["%current"] = ChatHelper::formatItem(currentItem);

        if (currentItem->GetUInt32Value(ITEM_FIELD_DURABILITY) == 0 && currentItem->GetUInt32Value(ITEM_FIELD_MAXDURABILITY) > 0)
            return BOT_TEXT2("for equiping as a replacement of %current because it is broken.", placeholders);

        uint32 currentStatWeight = sRandomItemMgr.ItemStatWeight(bot, currentItem);
        uint32 newStatWeight = sRandomItemMgr.ItemStatWeight(bot, qualifier);
        placeholders["%cPower"] = std::to_string(currentStatWeight);
        placeholders["%nPower"] = std::to_string(newStatWeight);
        if (newStatWeight && currentStatWeight)
            return BOT_TEXT2("for equiping as a replacement of %current (%cPower) because it is stronger (%nPower).", placeholders);

        return BOT_TEXT2("for equiping as a replacement of %current because it has a higher level or quality.", placeholders);     
    }
    case ItemUsage::ITEM_USAGE_BAD_EQUIP:
        return BOT_TEXT2("for equiping until I can find something better.", placeholders);
    case ItemUsage::ITEM_USAGE_USE:
        return BOT_TEXT2("to use it when I need it.", placeholders);
    case ItemUsage::ITEM_USAGE_SKILL:
    case ItemUsage::ITEM_USAGE_DISENCHANT:
        return BOT_TEXT2("to use it for my profession.", placeholders);
    case ItemUsage::ITEM_USAGE_AMMO:
        return BOT_TEXT2("to use as ammo.", placeholders);
    case ItemUsage::ITEM_USAGE_QUEST:
        return BOT_TEXT2("to complete an objective for a quest.", placeholders);
    case ItemUsage::ITEM_USAGE_AH:
        if (!qualifier)
            return BOT_TEXT2("to repost on AH.", placeholders);

        placeholders["%price_min"] = ChatHelper::formatMoney(ItemUsageValue::GetBotSellPrice(qualifier.GetProto(), bot) * 0.75 * count);
        placeholders["%price_max"] = ChatHelper::formatMoney(ItemUsageValue::GetBotSellPrice(qualifier.GetProto(), bot) * count);
        return BOT_TEXT2("to repost on AH for %price_min to %price_max.", placeholders);
    case ItemUsage::ITEM_USAGE_VENDOR:
        if (!qualifier)
            return BOT_TEXT2("to sell to a vendor.", placeholders);

        placeholders["%price"] = ChatHelper::formatMoney(qualifier.GetProto()->SellPrice * count);
        return BOT_TEXT2("to sell to a vendor for %price.", placeholders);
    case ItemUsage::ITEM_USAGE_FORCE_NEED:
    case ItemUsage::ITEM_USAGE_FORCE_GREED:
        return BOT_TEXT2("because I was told to get this item.", placeholders);
    case ItemUsage::ITEM_USAGE_FUTURE:
        return BOT_TEXT2("to equip when I reach its required level.", placeholders);
    }

    return "";
}

uint32 ItemUsageValue::GetAhDepositCost(ItemPrototype const* proto, uint32 count)
{
    uint32 time;
#ifdef MANGOSBOT_ZERO
    time = 8 * HOUR;
#else
    time = 12 * HOUR;
#endif

    float deposit = float(proto->SellPrice * count * (time / MIN_AUCTION_TIME));

    deposit = deposit * 15 * 3.0f / 100.0f;

    float min_deposit = float(sWorld.getConfig(CONFIG_UINT32_AUCTION_DEPOSIT_MIN));

    if (deposit < min_deposit)
        deposit = min_deposit;

    deposit *= sWorld.getConfig(CONFIG_FLOAT_RATE_AUCTION_DEPOSIT);

    return deposit;
}

uint32 ItemUsageValue::ItemCreatedFrom(uint32 wantItemId)
{
    switch (wantItemId) {
    case 38631: //Runebladed Sword 
        return 38607; //Battle-worn Sword
    default:
        return 0;
    }

    return 0;
}

bool ItemUsageValue::IsNeededForQuest(Player* player, uint32 itemId, bool ignoreInventory)
{
    if (!itemId)
        return false;

    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 entry = player->GetQuestSlotQuestId(slot);
        Quest const* quest = sObjectMgr.GetQuestTemplate(entry);
        if (!quest)
            continue;

        QuestStatusData& qData = player->getQuestStatusMap()[quest->GetQuestId()];
        if (qData.m_status != QUEST_STATUS_INCOMPLETE)
            continue;

        for (int i = 0; i < 4; i++)
        {
            if (!quest->ReqItemCount[i])
                continue;

            if (quest->ReqItemId[i] != itemId && ItemCreatedFrom(quest->ReqItemId[i]) != itemId)
                continue;

            if (!ignoreInventory && player->GetItemCount(itemId, false) >= quest->ReqItemCount[i])
                continue;

            return true;
        }
    }

    // QUEST_CHAIN_FIX_20261102: required item of an auto-complete chain step
    // (never in the log), bots without a real master. The general route to
    // ITEM_USAGE_QUEST, so BuyAction / "vendor has useful item" buy it.
    if (ignoreInventory ? quest_chain_fix::AutoStepUsesItem(player, itemId)
                        : quest_chain_fix::AutoStepItemStillNeeded(player, itemId) > 0)
        return true;

    return false;
}

// QUEST_ITEM_PROTECT_20261024
static_assert(size_t(QUEST_ITEM_OBJECTIVES_COUNT) == ai::questchain::kItemObjectives, "quest item objective count");
static_assert(size_t(QUEST_SOURCE_ITEM_IDS_COUNT) == ai::questchain::kSourceItems, "quest source item count");

bool ItemUsageValue::IsQuestItemReserved(Player* player, uint32 itemId)
{
    if (!player || !itemId)
        return false;

    // QUEST_CHAIN_FIX_20261102: kept for an auto-complete chain step (not in
    // the log) that still requires it; bots without a real master.
    if (quest_chain_fix::AutoStepUsesItem(player, itemId))
        return true;

    QuestStatusMap& statusMap = player->getQuestStatusMap();

    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 const questId = player->GetQuestSlotQuestId(slot);
        if (!questId)
            continue;

        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        if (!quest)
            continue;

        // find(), not operator[]: a read must not add status entries.
        QuestStatusMap::const_iterator status = statusMap.find(questId);
        if (status == statusMap.end())
            continue;

        questchain::LogQuestState state = questchain::LogQuestState::Other;
        if (status->second.m_status == QUEST_STATUS_INCOMPLETE)
            state = questchain::LogQuestState::Incomplete;
        else if (status->second.m_status == QUEST_STATUS_COMPLETE)
            state = questchain::LogQuestState::Complete;

        // GetQuestRewardStatus ignores m_rewarded for repeatable quests, which keep it set after
        // the first reward; a repeatable quest taken again must still hold its items.
        if (!questchain::QuestHoldsItems(state, player->GetQuestRewardStatus(questId)))
            continue;

        questchain::QuestItemRefs refs;
        refs.srcItemId = quest->GetSrcItemId();
        for (size_t i = 0; i < questchain::kItemObjectives; ++i)
        {
            refs.reqItemId[i] = quest->ReqItemId[i];
            refs.reqItemCount[i] = quest->ReqItemCount[i];
            refs.reqItemMadeFrom[i] = quest->ReqItemCount[i] ? ItemCreatedFrom(quest->ReqItemId[i]) : 0;
        }
        for (size_t i = 0; i < questchain::kSourceItems; ++i)
            refs.reqSourceId[i] = quest->ReqSourceId[i];

        if (questchain::QuestReferencesItem(refs, itemId))
            return true;
    }

    // QUEST_ITEM_USE_20261122: a quest start item whose quest is still ahead,
    // or an item whose spell a quest in the log needs (spell_script_target).
    if (ai::QuestUseItemReserved(player, itemId))
        return true;

    return false;
}

// QUEST_ITEM_PROTECT_20261102
bool ItemUsageValue::IsQuestItemProtectedFromUse(Player* player, uint32 itemId)
{
    if (!player || !itemId || !quest_chain_fix::IsAutonomous(player) || !IsQuestItemReserved(player, itemId))
        return false;

    uint32 required = 0;
    QuestStatusMap& statusMap = player->getQuestStatusMap();
    for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 const questId = player->GetQuestSlotQuestId(slot);
        Quest const* quest = questId ? sObjectMgr.GetQuestTemplate(questId) : nullptr;
        if (!quest)
            continue;

        QuestStatusMap::const_iterator status = statusMap.find(questId);
        if (status == statusMap.end())
            continue;

        questchain::LogQuestState state = questchain::LogQuestState::Other;
        if (status->second.m_status == QUEST_STATUS_INCOMPLETE)
            state = questchain::LogQuestState::Incomplete;
        else if (status->second.m_status == QUEST_STATUS_COMPLETE)
            state = questchain::LogQuestState::Complete;
        if (!questchain::QuestHoldsItems(state, player->GetQuestRewardStatus(questId)))
            continue;

        for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
            if (quest->ReqItemId[i] == itemId)
                required = std::max(required, quest->ReqItemCount[i]);
        for (int i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
            if (quest->ReqSourceId[i] == itemId)
                required = std::max(required, std::max(quest->ReqSourceCount[i], 1u));
        if (quest->GetSrcItemId() == itemId)
            required = std::max(required, std::max(quest->GetSrcItemCount(), 1u));
    }

    quest_chain_fix::ForEachOpenAutoStep(player, [&](Quest const* quest)
    {
        for (int i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
            if (quest->ReqItemId[i] == itemId)
                required = std::max(required, quest->ReqItemCount[i]);
        return false;
    });

    // Reserved only as a made-from item: keep it.
    if (!required)
        return true;

    return player->GetItemCount(itemId, false) <= required;
}

bool ItemUsageValue::IsItemNeededForSkill(ItemPrototype const* proto)
{
    switch (proto->ItemId)
    {
    case 2901: //Mining pick
        return ai->HasSkill(SKILL_MINING);
    case 5956: //Blacksmith Hammer
        return ai->HasSkill(SKILL_BLACKSMITHING) || ai->HasSkill(SKILL_ENGINEERING);
    case 6219: //Arclight Spanner
        return ai->HasSkill(SKILL_ENGINEERING);
    case 6218: //Runed copper rod
        return ai->HasSkill(SKILL_ENCHANTING);
    case 6339: //Runed silver rod
        return ai->HasSkill(SKILL_ENCHANTING);
    case 11130: //Runed golden rod
        return ai->HasSkill(SKILL_ENCHANTING);
    case 11145: //Runed truesilver rod
        return ai->HasSkill(SKILL_ENCHANTING);
    case 16207: //Runed Arcanite Rod
        return ai->HasSkill(SKILL_ENCHANTING);
    case 7005: //Skinning Knife
        return ai->HasSkill(SKILL_SKINNING);
    case 4471: //Flint and Tinder
        return ai->HasSkill(SKILL_COOKING);
    case 4470: //Simple Wood
        return ai->HasSkill(SKILL_COOKING);
    case 6256: //Fishing Rod
        return ai->HasSkill(SKILL_FISHING);
    }

    return false;
}


bool ItemUsageValue::IsItemUsefulForSkill(ItemPrototype const* proto)
{
    switch (proto->Class)
    {
    case ITEM_CLASS_TRADE_GOODS:
    case ITEM_CLASS_MISC:
    case ITEM_CLASS_REAGENT:
    {
        if (ai->HasSkill(SKILL_TAILORING) && IsItemUsedBySkill(proto, SKILL_TAILORING))
            return true;
        if (ai->HasSkill(SKILL_LEATHERWORKING) && IsItemUsedBySkill(proto, SKILL_LEATHERWORKING))
            return true;
        if (ai->HasSkill(SKILL_ENGINEERING) && IsItemUsedBySkill(proto, SKILL_ENGINEERING))
            return true;
        if (ai->HasSkill(SKILL_BLACKSMITHING) && IsItemUsedBySkill(proto, SKILL_BLACKSMITHING))
            return true;
        if (ai->HasSkill(SKILL_ALCHEMY) && IsItemUsedBySkill(proto, SKILL_ALCHEMY))
            return true;
        if (ai->HasSkill(SKILL_ENCHANTING) && IsItemUsedBySkill(proto, SKILL_ENCHANTING))
            return true;
        if (ai->HasSkill(SKILL_FISHING) && IsItemUsedBySkill(proto, SKILL_FISHING))
            return true;
        if (ai->HasSkill(SKILL_FIRST_AID) && IsItemUsedBySkill(proto, SKILL_FIRST_AID))
            return true;
        if (ai->HasSkill(SKILL_COOKING) && IsItemUsedBySkill(proto, SKILL_COOKING))
            return true;
#ifndef MANGOSBOT_ZERO
        if (ai->HasSkill(SKILL_JEWELCRAFTING) && IsItemUsedBySkill(proto, SKILL_JEWELCRAFTING))
            return true;
#endif
        if (ai->HasSkill(SKILL_MINING) &&
            (
                IsItemUsedBySkill(proto, SKILL_MINING)// ||
                //IsItemUsedBySkill(proto, SKILL_BLACKSMITHING) ||
#ifndef MANGOSBOT_ZERO
                //IsItemUsedBySkill(proto, SKILL_JEWELCRAFTING) ||
#endif
                //IsItemUsedBySkill(proto, SKILL_ENGINEERING)
                ))
            return true;
        if (ai->HasSkill(SKILL_SKINNING) &&
            (IsItemUsedBySkill(proto, SKILL_SKINNING)))// || IsItemUsedBySkill(proto, SKILL_LEATHERWORKING)))
            return true;
        if (ai->HasSkill(SKILL_HERBALISM) &&
            (IsItemUsedBySkill(proto, SKILL_HERBALISM)))// || IsItemUsedBySkill(proto, SKILL_ALCHEMY)))
            return true;
        break;
    }
    case ITEM_CLASS_RECIPE:
    {
        if (bot->HasSpell(GetRecipeSpell(proto)))
            break;

        switch (proto->SubClass)
        {
        case ITEM_SUBCLASS_LEATHERWORKING_PATTERN:
            return ai->HasSkill(SKILL_LEATHERWORKING);
        case ITEM_SUBCLASS_TAILORING_PATTERN:
            return ai->HasSkill(SKILL_TAILORING);
        case ITEM_SUBCLASS_ENGINEERING_SCHEMATIC:
            return ai->HasSkill(SKILL_ENGINEERING);
        case ITEM_SUBCLASS_BLACKSMITHING:
            return ai->HasSkill(SKILL_BLACKSMITHING);
        case ITEM_SUBCLASS_COOKING_RECIPE:
            return ai->HasSkill(SKILL_COOKING);
        case ITEM_SUBCLASS_ALCHEMY_RECIPE:
            return ai->HasSkill(SKILL_ALCHEMY);
        case ITEM_SUBCLASS_FIRST_AID_MANUAL:
            return ai->HasSkill(SKILL_FIRST_AID);
        case ITEM_SUBCLASS_ENCHANTING_FORMULA:
            return ai->HasSkill(SKILL_ENCHANTING);
        case ITEM_SUBCLASS_FISHING_MANUAL:
            return ai->HasSkill(SKILL_FISHING);
        }
    }
    }
    return false;
}

bool ItemUsageValue::IsItemNeededForUsefullCraft(ItemPrototype const* proto, bool checkAllReagents)
{
    std::vector<uint32> spellIds = AI_VALUE(std::vector<uint32>, "craft spells");

    for (uint32 spellId : spellIds)
    {
        const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);

        if (!pSpellInfo)
            continue;

        bool isReagentFor = false;
        bool hasOtherReagents = true;

        for (uint8 i = 0; i < MAX_SPELL_REAGENTS; i++)
        {
            if (!pSpellInfo->ReagentCount[i] || !pSpellInfo->Reagent[i])
                continue;

            if (pSpellInfo->Reagent[i] == proto->ItemId)
            {
                isReagentFor = true;
            }
            else if (checkAllReagents)
            {
                const ItemPrototype* reqProto = sObjectMgr.GetItemPrototype(pSpellInfo->Reagent[i]);

                uint32 count = AI_VALUE2(uint32, "item count", reqProto->Name1);

                if (count < pSpellInfo->ReagentCount[i])
                    hasOtherReagents = false;
            }
        }

        if (!isReagentFor || !hasOtherReagents)
            continue;

        if (!AI_VALUE2(bool, "should craft spell", spellId))
            continue;

        return true;
    }

    return false;
}

Item* ItemUsageValue::CurrentItem(ItemPrototype const* proto, Player* bot)
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();
    ChatHelper* chat = ai->GetChatHelper();
    Item* bestItem = nullptr;
    std::list<Item*> found = AI_VALUE2(std::list < Item*>, "inventory items", chat->formatItem(proto));

    for (auto item : found)
    {
        if (bestItem && item->GetUInt32Value(ITEM_FIELD_DURABILITY) < bestItem->GetUInt32Value(ITEM_FIELD_DURABILITY))
            continue;

        if (bestItem && item->GetCount() < bestItem->GetCount())
            continue;

        bestItem = item;
    }

    return bestItem;
}

Item* ItemUsageValue::CurrentItemInSlot(ItemPrototype const* proto, Player* bot)
{
    ItemQualifier qualifier(proto->ItemId);
    GearEquipPlan const plan = GetEquipPlan(qualifier, bot);
    uint8 const slot = plan.slot != NULL_SLOT ? plan.slot : bot->FindEquipSlot(proto, NULL_SLOT, true);
    return slot == NULL_SLOT ? nullptr : bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
}

float ItemUsageValue::CurrentStacks(PlayerbotAI* ai, ItemPrototype const* proto)
{
    uint32 maxStack = proto->GetMaxStackSize();

    AiObjectContext* context = ai->GetAiObjectContext();
    ChatHelper* chat = ai->GetChatHelper();

    std::list<Item*> found = AI_VALUE2(std::list<Item*>, "inventory items", chat->formatItem(proto));

    float itemCount = 0;

    for (auto stack : found)
    {
        itemCount += stack->GetCount();
    }

    return itemCount / maxStack;
}

float ItemUsageValue::BetterStacks(ItemPrototype const* proto, std::string itemType)
{
    std::list<Item*> items = AI_VALUE2(std::list<Item*>, "inventory items", itemType);

    float stacks = 0;

    for (auto& otherItem : items)
    {
        const ItemPrototype* otherProto = otherItem->GetProto();

        if (otherProto->Class != proto->Class || otherProto->SubClass != proto->SubClass)
            continue;

        if (otherProto->ItemLevel < proto->ItemLevel)
            continue;

        if (otherProto->ItemId == proto->ItemId)
            continue;

        stacks += CurrentStacks(ai, otherProto);
    }

    return stacks;
}


std::vector<uint32> ItemUsageValue::SpellsUsingItem(uint32 itemId, Player* bot)
{
    std::vector<uint32> retSpells;

    PlayerSpellMap const& spellMap = bot->GetSpellMap();

    for (auto& spell : spellMap)
    {
        uint32 spellId = spell.first;

        if (spell.second.state == PLAYERSPELL_REMOVED || spell.second.disabled || IsPassiveSpell(spellId))
            continue;

        const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);
        if (!pSpellInfo)
            continue;

        for (uint8 i = 0; i < MAX_SPELL_REAGENTS; i++)
            if (pSpellInfo->ReagentCount[i] > 0 && pSpellInfo->Reagent[i] == itemId)
                retSpells.push_back(spellId);
    }

    return retSpells;
}

bool ItemUsageValue::IsHpFoodOrDrink(ItemPrototype const* proto)
{
    if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE
        && (proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_FOOD
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE_OTHER))
    {
        for (auto spell : proto->Spells)
        {
            if (spell.SpellCategory == 11)
            {
                return true;
            }
        }
    }

    return false;
}

bool ItemUsageValue::IsManaFoodOrDrink(ItemPrototype const* proto)
{
    if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE
        && (proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_FOOD
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE_OTHER))
    {
        // QUEST_CHAIN_FIX2_20261102: the drink category (59) alone is not
        // enough; alcohol (e.g. Weak Alcohol, effect INEBRIATE) shares it.
        // Only a spell that restores mana counts: an aura MOD_POWER_REGEN /
        // OBS_MOD_MANA / PERIODIC_ENERGIZE on mana (as the real "Drink"
        // spells), directly or via one triggered spell.
        auto restoresMana = [](SpellEntry const* info) -> bool
        {
            if (!info)
                return false;
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            {
                if (info->Effect[i] != SPELL_EFFECT_APPLY_AURA)
                    continue;
                uint32 const aura = info->EffectApplyAuraName[i];
                if ((aura == SPELL_AURA_MOD_POWER_REGEN || aura == SPELL_AURA_OBS_MOD_MANA ||
                     aura == SPELL_AURA_PERIODIC_ENERGIZE) && info->EffectMiscValue[i] == int32(POWER_MANA))
                    return true;
            }
            return false;
        };

        for (auto spell : proto->Spells)
        {
            if (spell.SpellCategory != 59 || !spell.SpellId)
                continue;

            SpellEntry const* info = sServerFacade.LookupSpellInfo(spell.SpellId);
            if (!info)
                continue;
            if (restoresMana(info))
                return true;
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                if (info->Effect[i] == SPELL_EFFECT_TRIGGER_SPELL && info->EffectTriggerSpell[i] &&
                    restoresMana(sServerFacade.LookupSpellInfo(info->EffectTriggerSpell[i])))
                    return true;
        }
    }

    return false;
}

bool ItemUsageValue::IsHealingPotion(ItemPrototype const* proto)
{
    if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE &&
        (proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_POTION
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_FLASK
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE_OTHER))
    {
        for (int j = 0; j < MAX_ITEM_PROTO_SPELLS; j++)
        {
            const SpellEntry* const spellInfo = sServerFacade.LookupSpellInfo(proto->Spells[j].SpellId);
            if (spellInfo)
                for (int i = 0; i < 3; i++)
                {
                    if (spellInfo->Effect[i] == SPELL_EFFECT_HEAL)
                        return true;
                }
        }
    }

    return false;
}

bool ItemUsageValue::IsManaPotion(ItemPrototype const* proto)
{
    if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE &&
        (proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_POTION
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_FLASK
            || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE_OTHER))
    {
        for (int j = 0; j < MAX_ITEM_PROTO_SPELLS; j++)
        {
            const SpellEntry* const spellInfo = sServerFacade.LookupSpellInfo(proto->Spells[j].SpellId);
            if (spellInfo)
                for (int i = 0; i < 3; i++)
                {
                    if (spellInfo->Effect[i] == SPELL_EFFECT_ENERGIZE)
                        return true;
                }
        }
    }

    return false;
}

bool ItemUsageValue::IsBandage(ItemPrototype const* proto)
{
    if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE
        && proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_BANDAGE)
    {
        return true;
    }

    return false;
}

bool ItemUsageValue::IsAntiVenom(ItemPrototype const* proto)
{
    if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE)
    {
        for (int j = 0; j < MAX_ITEM_PROTO_SPELLS; j++)
        {
            const SpellEntry* const spellInfo = sServerFacade.LookupSpellInfo(proto->Spells[j].SpellId);
            if (spellInfo)
            {
                for (int i = 0; i < 3; i++)
                {
                    if (spellInfo->Effect[i] == SPELL_EFFECT_DISPEL && spellInfo->EffectMiscValue[i] == DISPEL_POISON)
                        return true;
                }
            }
        }
    }

    return false;
}

uint32 ItemUsageValue::GetRecipeSpell(ItemPrototype const* proto)
{
#ifndef MANGOSBOT_ZERO
    if (proto->Spells[0].SpellId == SPELL_ID_GENERIC_LEARN && proto->Spells[1].SpellTrigger == ITEM_SPELLTRIGGER_LEARN_SPELL_ID)
        return proto->Spells[1].SpellId;
#endif

    if (proto->Spells[2].SpellId)
        return proto->Spells[2].SpellId;

    for (uint8 i = 0; i < 4; i++)
    {
        if (proto->Spells[i].SpellId)
        {
            const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(proto->Spells[i].SpellId);

            if (!pSpellInfo)
                return 0;

            for (int j = 0; j < 3; ++j)
            {
                if (pSpellInfo->Effect[j] == SPELL_EFFECT_LEARN_SPELL)
                {
                    if (pSpellInfo->EffectTriggerSpell[j])
                        return pSpellInfo->EffectTriggerSpell[j];
                }
            }
        }
    }
    return 0;
}

void ItemUsageValue::PopulateProfessionReagentIds()
{
    m_allReagentItemIdsForCraftingSkillsVector.clear();

    for (uint32 i = 0; i < sSkillLineStore.GetNumRows(); ++i)
    {
        SkillLineEntry const* skillInfo = sSkillLineStore.LookupEntry(i);
        if (!skillInfo)
            continue;

        if (skillInfo->categoryId == SKILL_CATEGORY_PROFESSION || skillInfo->categoryId == SKILL_CATEGORY_SECONDARY)
        {
            for (uint32 j = 0; j < sSkillLineAbilityStore.GetNumRows(); ++j)
            {
                SkillLineAbilityEntry const* skillLine = sSkillLineAbilityStore.LookupEntry(j);
                if (!skillLine)
                    continue;

                // wrong skill
                if (skillLine->skillId != skillInfo->id)
                    continue;

                SpellEntry const* spellInfo = sSpellTemplate.LookupEntry<SpellEntry>(skillLine->spellId);
                if (spellInfo)
                {
                    bool isReagentFor = false;

                    for (uint8 i = 0; i < MAX_SPELL_REAGENTS; i++)
                    {
                        if (!spellInfo->ReagentCount[i] || !spellInfo->Reagent[i])
                            continue;

                        m_reagentItemIdsForCraftingSkills[skillLine->skillId].insert(spellInfo->Reagent[i]);
                        m_allReagentItemIdsForCraftingSkills.insert(spellInfo->Reagent[i]);
                        m_allReagentItemIdsForCraftingSkillsVector.push_back(spellInfo->Reagent[i]);
                    }
                }
            }
        }
    }
}

void ItemUsageValue::PopulateReagentItemIdsForCraftableItemIds()
{
    m_craftingReagentItemIdsForCraftableItem.clear();
    for (uint32 j = 0; j < sSkillLineAbilityStore.GetNumRows(); ++j)
    {
        SkillLineAbilityEntry const* skillLine = sSkillLineAbilityStore.LookupEntry(j);
        if (!skillLine)
            continue;

        SpellEntry const* spellInfo = sSpellTemplate.LookupEntry<SpellEntry>(skillLine->spellId);
        if (spellInfo)
        {
            for (int i = 0; i < 3; ++i)
            {
                if (spellInfo->Effect[i] == SPELL_EFFECT_CREATE_ITEM)
                {
                    uint32 craftedItemId = spellInfo->EffectItemType[i];

                    if (craftedItemId)
                    {
                        for (uint32 x = 0; x < MAX_SPELL_REAGENTS; ++x)
                        {
                            if (spellInfo->Reagent[x] <= 0)
                            {
                                continue;
                            }

                            uint32 reagentItemId = spellInfo->Reagent[x];
                            uint32 reagentsRequiredCount = spellInfo->ReagentCount[x];
                            if (reagentItemId && sObjectMgr.GetItemPrototype(reagentItemId))
                            {
                                m_craftingReagentItemIdsForCraftableItem[craftedItemId].push_back({ reagentItemId , reagentsRequiredCount });
                            }
                        }
                    }
                }
            }
        }
    }
}

void ItemUsageValue::PopulateSoldByVendorItemIds()
{
    if (auto result = WorldDatabase.PQuery("%s", "SELECT distinct item FROM npc_vendor"))
    {
        BarGoLink bar(result->GetRowCount());
        do
        {
            bar.step();
            Field* fields = result->Fetch();
            uint32 entry = fields[0].GetUInt32();
            if (!entry)
                continue;

            if (!sObjectMgr.GetItemPrototype(entry))
                continue;

            m_allItemIdsSoldByAnyVendors.insert(fields[0].GetUInt32());
        } while (result->NextRow());
    }

    if (auto result = WorldDatabase.PQuery("%s", "SELECT distinct item FROM npc_vendor WHERE maxcount > 0"))
    {
        BarGoLink bar(result->GetRowCount());
        do
        {
            bar.step();
            Field* fields = result->Fetch();
            uint32 entry = fields[0].GetUInt32();
            if (!entry)
                continue;

            if (!sObjectMgr.GetItemPrototype(entry))
                continue;

            m_itemIdsSoldByAnyVendorsWithLimitedMaxCount.insert(fields[0].GetUInt32());
        } while (result->NextRow());
    }
}

std::vector<uint32> ItemUsageValue::GetAllReagentItemIdsForCraftingSkillsVector()
{
    return m_allReagentItemIdsForCraftingSkillsVector;
}

std::vector<std::pair<uint32, uint32>> ItemUsageValue::GetAllReagentItemIdsForCraftingItem(ItemPrototype const* proto)
{
    auto items = m_craftingReagentItemIdsForCraftableItem.find(proto->ItemId);

    if (items == m_craftingReagentItemIdsForCraftableItem.end())
        return {};

    return items->second;
}

bool ItemUsageValue::IsItemSoldByAnyVendor(ItemPrototype const* proto)
{
    return m_allItemIdsSoldByAnyVendors.count(proto->ItemId) > 0;
}

bool ItemUsageValue::MustEquipForQuest(ItemPrototype const* proto, Player* bot)
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    switch (proto->ItemId)
    {
    case 39371:
        return AI_VALUE2(bool, "need quest objective", 12720);
    }

    return false;
}

bool ItemUsageValue::IsItemSoldByAnyVendorButHasLimitedMaxCount(ItemPrototype const* proto)
{
    return m_itemIdsSoldByAnyVendorsWithLimitedMaxCount.count(proto->ItemId) > 0;
}

bool ItemUsageValue::IsItemUsedBySkill(ItemPrototype const* proto, SkillType skillType)
{
    return m_reagentItemIdsForCraftingSkills[skillType].count(proto->ItemId) > 0;
}

bool ItemUsageValue::IsItemUsedToCraftAnything(ItemPrototype const* proto)
{
    return m_allReagentItemIdsForCraftingSkills.count(proto->ItemId) > 0;
}

uint32 ItemUsageValue::GetAHMedianBuyoutPricePerItem(ItemPrototype const* proto)
{
    if (sPlayerbotAIConfig.shouldQueryAHListingsOutsideOfAH)
    {
        std::vector<float> prices;

        for (auto& auction : sRandomPlayerbotMgr.GetAhPrices(proto->ItemId))
        {
            prices.push_back((float)auction.buyout / (float)auction.itemCount);
        }

        if (prices.empty())
            return 0;

        size_t n = prices.size() / 2;
        std::nth_element(prices.begin(), prices.begin() + n, prices.end());
        return prices[n];
    }

    return 0;
}

uint32 ItemUsageValue::GetAHListingLowestBuyoutPricePerItem(ItemPrototype const* proto)
{
    if (sPlayerbotAIConfig.shouldQueryAHListingsOutsideOfAH)
    {
        float minPrice = 0;
        uint32 minBuyout = 0;

        for (auto& auction : sRandomPlayerbotMgr.GetAhPrices(proto->ItemId))
        {            
            if (!minBuyout || minBuyout > auction.buyout)
            {
                minBuyout = auction.buyout;
                minPrice = (float)auction.buyout / (float)auction.itemCount;
            }
        }
       
        return minBuyout;
        /*
        auto query = CharacterDatabase.PQuery(
            "SELECT buyoutprice / item_count"
            " FROM auction"
            " WHERE item_template = '%u'"
            " ORDER BY buyoutprice ASC"
            " LIMIT 1",
            proto->ItemId
        );
        if (query)
        {
            do
            {
                Field* fields = query->Fetch();

                uint32 lowestBuyoutPrice = (fields[0].GetUInt32());

                return lowestBuyoutPrice;
            } while (query->NextRow());
        }
        */
    }

    return 0;
}

bool ItemUsageValue::AreCurrentAHListingsTooCheap(ItemPrototype const* proto)
{
    uint32 lowestAhItemListingBuyoutPrice = GetAHListingLowestBuyoutPricePerItem(proto);
    uint32 lowestAcceptapleAhBuyoutPrice = GetBotAHSellMinPrice(proto);

    //check if AH listings are already at the bottom price (with a 1% margin for possible calculation errors and is generally better)
    if (lowestAhItemListingBuyoutPrice > 0 && lowestAhItemListingBuyoutPrice <= lowestAcceptapleAhBuyoutPrice + (lowestAcceptapleAhBuyoutPrice * 0.01f))
    {
        return true;
    }

    return false;
}

bool ItemUsageValue::IsMoreProfitableToSellToAHThanToVendor(ItemPrototype const* proto, Player* bot)
{
    if (proto->Bonding == ItemBondingType::BIND_WHEN_PICKED_UP)
    {
        return false;
    }

    if (AreCurrentAHListingsTooCheap(proto))
    {
        return false;
    }

    for (auto itemId : sPlayerbotAIConfig.ahOverVendorItemIds)
    {
        if (itemId == proto->ItemId)
        {
            return true;
        }
    }

    for (auto itemId : sPlayerbotAIConfig.vendorOverAHItemIds)
    {
        if (itemId == proto->ItemId)
        {
            return false;
        }
    }

    //exceptions
    //cool consumeables?
    if (proto->ItemId == 2662) //noggerfogger
        return true;

    if (proto->Class == ItemClass::ITEM_CLASS_QUEST)
    {
        return true;
    }

    if (IsItemUsedToCraftAnything(proto) && !IsItemSoldByAnyVendor(proto))
    {
        return true;
    }

    if (IsItemSoldByAnyVendorButHasLimitedMaxCount(proto) && !(proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE && proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_SCROLL))
    {
        return true;
    }

    switch (proto->Quality)
    {
    case ItemQualities::ITEM_QUALITY_POOR:
    {
        //gray items usually are only worth as much as their vendor sell price
        return false;
    }
    case ItemQualities::ITEM_QUALITY_NORMAL:
    {
        if (proto->Class == ItemClass::ITEM_CLASS_WEAPON)
        {
            //white weapons is trash
            return false;
        }

        if (proto->Class == ItemClass::ITEM_CLASS_ARMOR)
        {
            //shirts are nice to AH (or other cosmetics something?), also avoid something super cheap like starter boots
            if (proto->SubClass == ItemSubclassArmor::ITEM_SUBCLASS_ARMOR_MISC && GetItemBaseValue(proto) > 10)
            {
                return true;
            }

            //white armor is trash
            return false;
        }

        if (proto->Class == ItemClass::ITEM_CLASS_PROJECTILE)
        {
            //white projectile class is trash
            return false;
        }

        if (proto->Class == ItemClass::ITEM_CLASS_REAGENT)
        {
            //most reagents are sold by vendors
            return !IsItemSoldByAnyVendor(proto);
        }

        if (proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE)
        {
            if (proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_SCROLL)
            {
                //scrolls are trash
                return false;
            }

            //food & drinks
            if ((proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_CONSUMABLE || proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_FOOD))
            {

                return !IsItemSoldByAnyVendor(proto);
            }
        }

        return true;
    }
    //UNCOMMON+ are usually all worth at least the "buy from vendor" price
    case ItemQualities::ITEM_QUALITY_UNCOMMON:
    case ItemQualities::ITEM_QUALITY_RARE:
    case ItemQualities::ITEM_QUALITY_EPIC:
    case ItemQualities::ITEM_QUALITY_LEGENDARY:
    case ItemQualities::ITEM_QUALITY_ARTIFACT:
    {
        return true;
    }
    default:
        break;
    }

    return false;
}

bool ItemUsageValue::IsWorthBuyingFromVendorToResellAtAH(ItemPrototype const* proto, bool isLimitedSupply)
{
    if (proto->Bonding == ItemBondingType::BIND_WHEN_PICKED_UP)
    {
        return false;
    }

    if (AreCurrentAHListingsTooCheap(proto))
    {
        return false;
    }

    for (auto itemId : sPlayerbotAIConfig.vendorOverAHItemIds)
    {
        if (itemId == proto->ItemId)
        {
            return false;
        }
    }

    //exceptions
    //cool consumeables?
    if (proto->ItemId == 2662) //noggerfogger
        return true;

    //copper rod
    if (proto->ItemId == 6217)
        return false;

    //do not buy items that require reputation to use
    if (proto->RequiredReputationFaction > 0 || proto->RequiredReputationRank > 0)
    {
        return false;
    }

    //do not buy items that require honor to use
    if (proto->RequiredHonorRank > 0)
    {
        return false;
    }

    if (GetAHMedianBuyoutPricePerItem(proto) > static_cast<uint32>(proto->BuyPrice * 1.1f))
    {
        return true;
    }

    if (isLimitedSupply && !(proto->Class == ItemClass::ITEM_CLASS_CONSUMABLE && proto->SubClass == ItemSubclassConsumable::ITEM_SUBCLASS_SCROLL))
    {
        return true;
    }

    //do not buy items that require skill to use, unless limited supply or recipe (just in case)
    if (proto->RequiredSkill > 0 && !(proto->Class == ItemClass::ITEM_CLASS_RECIPE))
    {
        return false;
    }

    switch (proto->Quality)
    {
    case ItemQualities::ITEM_QUALITY_POOR:
    {
        return false;
    }
    case ItemQualities::ITEM_QUALITY_NORMAL:
    {
        //some white items may be worth it

        if (proto->Class == ItemClass::ITEM_CLASS_RECIPE)
        {
            if (proto->SubClass == ItemSubclassRecipe::ITEM_SUBCLASS_BOOK)
            {
                return true;
            }
        }

        return false;
    }
    //UNCOMMON+ are usually all worth it
    case ItemQualities::ITEM_QUALITY_UNCOMMON:
    case ItemQualities::ITEM_QUALITY_RARE:
    case ItemQualities::ITEM_QUALITY_EPIC:
    case ItemQualities::ITEM_QUALITY_LEGENDARY:
    case ItemQualities::ITEM_QUALITY_ARTIFACT:
    {
        return true;
    }
    default:
        break;
    }

    return false;
}

bool ItemUsageValue::IsWorthBuyingFromAhToResellAtAH(ItemPrototype const* proto, uint32 totalCost, uint32 itemCount)
{
    uint32 pricePerItem = totalCost / itemCount;

    //bottom half is probably always worth buying? That should reduce oversupply
    return pricePerItem <= GetBotAHSellMinPrice(proto) + ((GetBotAHSellMaxPrice(proto) - GetBotAHSellMinPrice(proto)) / 2);
}

double ItemUsageValue::GetRarityPriceMultiplier(ItemPrototype const* proto)
{
    float x = sRandomItemMgr.GetItemRarity(proto->ItemId);
    if (x < 0.001) return 1.0f;
    return 0.75 + exp((140 - x) / 50) / 6;
}

double ItemUsageValue::GetLevelPriceMultiplier(ItemPrototype const* proto)
{
    float x = 0.1f + proto->ItemLevel;
    return 0.5 + exp(x / 60) / 2;
}

uint32 ItemUsageValue::GetItemBaseValue(ItemPrototype const* proto, uint8 maxReagentLevel)
{
    if (proto->Quality == ItemQualities::ITEM_QUALITY_POOR)
    {
        return proto->SellPrice;
    }

    if (IsItemSoldByAnyVendor(proto))
    {
        //if item is sold by a vendor - price can never be lower than BuyPrice, because bots may buy from vendor to resell
        return proto->BuyPrice;
    }

    //calculate total value of reagents if the item is craftable
    if (maxReagentLevel > 0 && GetAllReagentItemIdsForCraftingItem(proto).size() > 0)
    {
        maxReagentLevel--;
        uint32 totalReagentsValue = 0;

        for (auto idCountPair : GetAllReagentItemIdsForCraftingItem(proto))
        {
            ItemPrototype const* reagentProto = sObjectMgr.GetItemPrototype(idCountPair.first);
            totalReagentsValue += GetItemBaseValue(reagentProto, maxReagentLevel) * idCountPair.second;
        }

        if (totalReagentsValue > 0)
        {
            return totalReagentsValue;
        }
    }

    //some items, which are not sold by vendors, have very low or very high vendor buy price, can't rely on it, need to adjust SellPrice
    return static_cast<uint32>(proto->SellPrice * GetRarityPriceMultiplier(proto) * GetLevelPriceMultiplier(proto) * 1.5f);
}

uint32 ItemUsageValue::GetBotBuyPrice(ItemPrototype const* proto, Player* bot)
{
    return static_cast<uint32>(GetItemBaseValue(proto) * sRandomPlayerbotMgr.GetBuyMultiplier(bot));
}

uint32 ItemUsageValue::GetBotSellPrice(ItemPrototype const* proto, Player* bot)
{
    //should never sell for less than sell to vendor price
    return std::max(
        static_cast<uint32>((GetItemBaseValue(proto) + 1) * sRandomPlayerbotMgr.GetSellMultiplier(bot)),
        static_cast<uint32>(proto->SellPrice * 1.1f)
    );
}

uint32 ItemUsageValue::GetBotAHSellMinPrice(ItemPrototype const* proto)
{
    return static_cast<uint32>(GetItemBaseValue(proto) * 2.00f);
}

uint32 ItemUsageValue::GetBotAHSellMaxPrice(ItemPrototype const* proto)
{
    return static_cast<uint32>(GetItemBaseValue(proto) * 2.5f);
}

uint32 ItemUsageValue::GetCraftingFee(ItemPrototype const* proto)
{
    uint32 fixedMinCraftingFee = 100;
    uint32 level = std::max(proto->ItemLevel, proto->RequiredLevel);
    return fixedMinCraftingFee * level * level / 40;
}

uint32 ItemUsageValue::DesiredPricePerItem(Player* bot, const ItemPrototype* proto, uint32 count, uint32 priceModifier)
{
    AuctionEntry lowestPrice;

    lowestPrice.Id = 0;

    std::vector<AuctionEntry> auctions;

    for (auto& auction : sRandomPlayerbotMgr.GetAhPrices(proto->ItemId))
    {
        float pricePerItem = float(auction.buyout) / float(auction.itemCount);

        if (auction.itemCount != count)
            continue;

        if (lowestPrice.Id == 0 || pricePerItem < float(lowestPrice.buyout) / float(lowestPrice.itemCount))
            lowestPrice = auction;
    }

    uint32 lowestBuyoutItemPricePerItem = float(lowestPrice.buyout) / float(lowestPrice.itemCount);

    uint32 maxAhPrice = GetBotAHSellMaxPrice(proto);
    uint32 minAhPrice = GetBotAHSellMinPrice(proto);

    if (!maxAhPrice)
    {
        minAhPrice = lowestBuyoutItemPricePerItem;
        maxAhPrice = GetAHMedianBuyoutPricePerItem(proto) * 1.5f;
        if (!maxAhPrice)
            maxAhPrice = minAhPrice * 1.5f;
    }

    uint32 desiredPricePerItem = minAhPrice + static_cast<uint32>((maxAhPrice - minAhPrice) * priceModifier / 100);

    if (lowestBuyoutItemPricePerItem > 0 && lowestPrice.owner != bot->GetDbGuid())
    {
        uint32 undercutByMoney = std::max(static_cast<uint32>(1), static_cast<uint32>(lowestBuyoutItemPricePerItem * frand(0.0f, 0.1f)));

        if (undercutByMoney < lowestBuyoutItemPricePerItem)
        {
            desiredPricePerItem = lowestBuyoutItemPricePerItem - undercutByMoney;
        }
        else
        {
            desiredPricePerItem = lowestBuyoutItemPricePerItem - 1;
        }
    }

    desiredPricePerItem = std::max(minAhPrice, desiredPricePerItem);

    return desiredPricePerItem;
}
