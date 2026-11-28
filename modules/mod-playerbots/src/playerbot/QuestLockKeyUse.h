#pragma once

#include <cstddef>
#include <cstdint>

// QUEST_LOCK_KEY_USE_20261107
// Quest objectives completed by using a carried quest item ON a gameobject
// whose lock opens with that very item. The item's use spell opens the lock
// (SPELL_EFFECT_OPEN_LOCK / _OPEN_LOCK_ITEM on TARGET_GAMEOBJECT); the core
// credits the objective through ReqSpellCast when that spell hits the object.
// Test case from the world database: The Stagnant Oasis - SrcItem Dried Seeds,
// spell Plant Seeds, ReqCreatureOrGOId = -Bubbling Fissure, the fissure's lock
// is a LOCK_KEY_ITEM lock for Dried Seeds. Nothing here knows a quest id; the
// links are built once from quest/item/spell/gameobject/lock data in
// QuestValues.cpp. Pure rules only.

namespace ai
{
namespace quest_lock_key
{
    constexpr std::uint32_t kSpellEffectOpenLock = 33;      // SPELL_EFFECT_OPEN_LOCK
    constexpr std::uint32_t kSpellEffectOpenLockItem = 59;  // SPELL_EFFECT_OPEN_LOCK_ITEM
    constexpr std::uint32_t kTargetGameObject = 23;         // TARGET_GAMEOBJECT
    constexpr std::uint32_t kLockKeyItem = 1;               // LOCK_KEY_ITEM

    struct Link
    {
        std::uint32_t questId = 0;
        std::uint32_t objective = 0;     // 0..3
        std::uint32_t sourceItem = 0;    // carried key item (SrcItem / ReqSource)
        std::uint32_t spellId = 0;       // the item's use spell == ReqSpellCast
        std::uint32_t goEntry = 0;       // the objective gameobject
        float range = 0.f;               // spell reach for the use
        bool Valid() const { return questId && objective < 4 && sourceItem && spellId && goEntry && range > 0.f; }
    };

    // The spell opens the lock of the gameobject it is cast on.
    inline bool SpellOpensGameObjectLock(std::uint32_t const* effect, std::uint32_t const* targetA, std::size_t count)
    {
        for (std::size_t i = 0; i < count; ++i)
            if ((effect[i] == kSpellEffectOpenLock || effect[i] == kSpellEffectOpenLockItem) && targetA[i] == kTargetGameObject)
                return true;
        return false;
    }

    // One of the lock's cases is a key item case for exactly this item.
    inline bool LockAcceptsKeyItem(std::uint32_t const* type, std::uint32_t const* index, std::size_t count, std::uint32_t itemId)
    {
        if (!itemId)
            return false;
        for (std::size_t i = 0; i < count; ++i)
            if (type[i] == kLockKeyItem && index[i] == itemId)
                return true;
        return false;
    }

    // Every link of the chain must hold: the objective names a gameobject and a
    // spell, the carried item's use spell is that spell, the spell opens a
    // gameobject lock, and the objective gameobject's lock takes this item.
    inline bool IsLockKeyObjective(std::int32_t reqCreatureOrGO, std::uint32_t reqSpell, std::uint32_t sourceItem,
        std::uint32_t itemSpell, bool itemSpellOnUse, bool spellOpensObjectLock, std::uint32_t goLockId, bool lockAcceptsSource)
    {
        return reqCreatureOrGO < 0 && reqSpell != 0 && sourceItem != 0 && itemSpell == reqSpell &&
            itemSpellOnUse && spellOpensObjectLock && goLockId != 0 && lockAcceptsSource;
    }

    // Reach of the use: the spell range, else the interaction distance.
    inline float KeyUseRange(float spellMaxRange, float fallback)
    {
        return spellMaxRange > 0.f ? spellMaxRange : fallback;
    }

    // Use the key now: a link for this item and object, the quest is still in
    // the log and incomplete, the item is carried, the objective is open.
    inline bool ShouldUseKey(bool linkMatches, bool questIncomplete, std::uint32_t carried, std::uint32_t have, std::uint32_t need)
    {
        return linkMatches && questIncomplete && carried > 0 && have < need;
    }

    // QUEST_GO_LOOT_CONFLICT_FIX_20261107: an objective that still needs the key
    // item's spell on this object. A direct use (CMSG_GAMEOBJ_USE, spell 0)
    // can never credit it, whether the key is carried or not, so the plain
    // loot path leaves the object to the quest item use.
    inline bool ObjectiveNeedsKeyCast(bool linkMatches, bool questIncomplete, std::uint32_t have, std::uint32_t need)
    {
        return linkMatches && questIncomplete && have < need;
    }
}
}
