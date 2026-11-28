#pragma once

#include <cstddef>
#include <cstdint>

// QUEST_ITEM_CHAIN_M2_20261025
// Generic quest item chains: loot a source item, find the spell focus the
// item's spell requires, use the item there, receive the quest item. Example:
// Dwarven Digging (746): Prospector's Pick (ReqSource) -> spell with
// RequiresSpellFocus (forge) -> Broken Tools (ReqItem). Nothing here knows a
// quest id; the links are built once from item/spell/quest template data.
// Pure rules only; the data map lives in QuestValues.cpp.

namespace ai
{
namespace quest_item_chain
{
    constexpr std::uint32_t kSpellEffectCreateItem = 24;     // SPELL_EFFECT_CREATE_ITEM
    constexpr std::uint32_t kGameObjectTypeSpellFocus = 8;   // GAMEOBJECT_TYPE_SPELL_FOCUS

    struct Link
    {
        std::uint32_t sourceItem = 0;   // carried item with the use spell
        std::uint32_t spellId = 0;      // its spell, which creates the quest item
        std::uint32_t focusId = 0;      // RequiresSpellFocus, 0 = none
        std::uint32_t createdItem = 0;  // the quest objective item
        bool Valid() const { return sourceItem && spellId && createdItem && sourceItem != createdItem; }
    };

    // Does one spell (effects/item types of its three effects) create `wanted`?
    inline bool SpellCreates(std::uint32_t const* effect, std::uint32_t const* itemType, std::size_t count, std::uint32_t wanted)
    {
        if (!wanted)
            return false;
        for (std::size_t i = 0; i < count; ++i)
            if (effect[i] == kSpellEffectCreateItem && itemType[i] == wanted)
                return true;
        return false;
    }

    // A candidate source item for one objective: the quest's SrcItem or one of
    // its ReqSource items, never the objective item itself.
    inline bool IsSourceCandidate(std::uint32_t candidate, std::uint32_t created)
    {
        return candidate != 0 && candidate != created;
    }

    // A gameobject is a place to use the item when it is a spell focus of the
    // focus id the spell requires.
    inline bool FocusObjectMatches(std::uint32_t goType, std::uint32_t goFocusId, std::uint32_t focusId)
    {
        return focusId != 0 && goType == kGameObjectTypeSpellFocus && goFocusId == focusId;
    }

    // Distance to stand from the focus: inside its radius with a small margin.
    inline float FocusUseRange(float focusRadius, float fallback)
    {
        if (focusRadius <= 0.0f)
            return fallback;
        float const inside = focusRadius - 1.5f;
        if (inside < 2.0f)
            return focusRadius < 2.0f ? focusRadius : 2.0f;
        return inside;
    }

    // Killing/looting for the source item is pointless once the bag already
    // covers the rest of the objective.
    inline bool SourceCoversRemaining(std::uint32_t haveCreated, std::uint32_t haveSource, std::uint32_t required)
    {
        if (haveCreated >= required)
            return true;
        return haveSource >= required - haveCreated;
    }

    // Use the source item at the focus: organic bot, item carried, objective open.
    inline bool ShouldUseAtFocus(bool organic, bool focusMatches, std::uint32_t haveSource, std::uint32_t haveCreated, std::uint32_t required)
    {
        return organic && focusMatches && haveSource > 0 && haveCreated < required;
    }
}
}
