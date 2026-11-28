#pragma once

#include <cstddef>
#include <cstdint>

// GO_ITEM_TARGET_FIX_20261107
// Item use on a gameobject: the spell's Targets mask is not enough to decide
// the target. In this core 0x4000 is TARGET_FLAG_UNK1 ("opening object/lock")
// and the compat shim's TARGET_FLAG_LOCKED is 0x100, so item spells such as
// lock-key quest items (Targets 0x4000, effect target TARGET_GAMEOBJECT) fell
// through to a self target and failed with SPELL_FAILED_BAD_TARGETS. The
// spell's own effect targets decide instead. Pure rules only; the caller
// passes the core's TARGET_GAMEOBJECT value.

namespace ai
{
namespace go_item_target
{
    // An existing effect of the spell has the gameobject target as implicit
    // target A or B.
    inline bool HasGameObjectTargetEffect(std::uint32_t const* effect, std::uint32_t const* targetA,
        std::uint32_t const* targetB, std::size_t count, std::uint32_t gameObjectTarget)
    {
        if (!gameObjectTarget)
            return false;
        for (std::size_t i = 0; i < count; ++i)
            if (effect[i] && (targetA[i] == gameObjectTarget || targetB[i] == gameObjectTarget))
                return true;
        return false;
    }

}
}
