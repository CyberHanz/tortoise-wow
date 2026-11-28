#pragma once

#include <cstdint>

namespace ai
{
    // Randomize used to destroy every equipped item before InitEquipment ran.
    // At level 5-10 the equip cache is often empty for a slot, so the old item
    // was already gone and nothing could replace it. Equipment is never cleared
    // up front, incremental or not. A slot changes only through ReplaceEquippedSlot.
    inline bool RandomizeClearsEquipment(bool /*incremental*/)
    {
        return false;
    }

    // The item already in the slot stays when the replacement did not land.
    // An empty candidate list is not a successful replacement and grants nothing.
    inline bool KeepExistingGear(bool replacementLanded, bool hasEquipped)
    {
        return hasEquipped && !replacementLanded;
    }

    enum class GearReplaceResult : uint8_t
    {
        Kept = 0,     // no candidate, old item could not be moved, or the new item never landed
        Replaced,     // new item is in the slot and the previous item was released
        Equipped      // the slot was empty and the new item landed
    };

    struct GearReplaceTrace
    {
        bool parked = false;
        bool equipCalled = false;
        bool restored = false;
        bool released = false;
    };

    // Host:
    //   uint32 EquippedEntry(uint8 slot) const
    //   bool ParkEquipped(uint8 slot)          false leaves the equipped item in place
    //   bool EquipNew(uint8 slot, uint32 id)   true only when that entry is now in the slot
    //   void RestoreParked(uint8 slot)
    //   void ReleaseParked()                   delete the parked item; do not keep a second copy
    template <typename Host>
    GearReplaceResult ReplaceEquippedSlot(Host& host, uint8_t slot, uint32_t newItemId, GearReplaceTrace* trace = nullptr)
    {
        if (!newItemId)
            return GearReplaceResult::Kept;

        const uint32_t previous = host.EquippedEntry(slot);
        if (previous)
        {
            if (!host.ParkEquipped(slot))
                return GearReplaceResult::Kept;
            if (trace)
                trace->parked = true;
        }

        if (trace)
            trace->equipCalled = true;

        if (!host.EquipNew(slot, newItemId) || host.EquippedEntry(slot) != newItemId)
        {
            if (KeepExistingGear(false, previous != 0))
            {
                host.RestoreParked(slot);
                if (trace)
                    trace->restored = true;
            }
            return GearReplaceResult::Kept;
        }

        if (previous)
        {
            host.ReleaseParked();
            if (trace)
                trace->released = true;
            return GearReplaceResult::Replaced;
        }
        return GearReplaceResult::Equipped;
    }
}
