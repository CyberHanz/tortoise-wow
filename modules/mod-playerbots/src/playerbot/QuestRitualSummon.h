#ifndef MANGOS_QUEST_RITUAL_SUMMON_H
#define MANGOS_QUEST_RITUAL_SUMMON_H

// QUEST_RITUAL_SUMMON_20261121
// A carried quest item whose on-use spell has RequiresSpellFocus and
// SPELL_EFFECT_SEND_EVENT, and whose event temp-summons the quest's kill
// objective. The summoning circle is the allowed focus spawn closest to that
// event's x/y/z, not merely any object with the focus id. The source item may
// be the same item the quest asks to bring back. No quest ids.

#include <cstdint>
#include <cstddef>

namespace ai
{
namespace quest_ritual
{
    using uint32 = std::uint32_t;
    using uint8 = std::uint8_t;
    using int32 = std::int32_t;

    constexpr uint32 kSendEvent = 61;
    constexpr uint32 kTempSummon = 10;
    constexpr uint32 kOnUse = 0;
    // Inside the core focus search (10 yards). Standing here makes CheckCast
    // see the circle; the cast itself stays the existing self-cast.
    constexpr float kUseRangeYards = 8.f;
    // A focus spawn farther than this from the event summon point is a
    // different circle, even when it shares the focus id.
    constexpr float kCircleMatchYards = 25.f;
    // The travel point must be the chosen spawn, not a neighbour of the same entry.
    constexpr float kPointMatchYards = 5.f;

    struct SummonAt
    {
        uint32 creature = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
    };

    struct Spawn
    {
        uint32 entry = 0;
        uint32 mapId = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
    };

    inline float Dist2(float x, float y, float z, float x2, float y2, float z2)
    {
        float const dx = x - x2;
        float const dy = y - y2;
        float const dz = z - z2;
        return dx * dx + dy * dy + dz * dz;
    }

    inline bool OnUseSpell(uint32 trigger, uint32 spellId)
    {
        return spellId && trigger == kOnUse;
    }

    // First send-event effect. Requires a spell focus; the event id is the misc value.
    inline bool SendEventId(uint32 focus, uint32 const* effects, int32 const* misc, uint8 count, uint32* eventId)
    {
        if (!focus || !effects || !misc || !eventId)
            return false;
        for (uint8 i = 0; i < count; ++i)
            if (effects[i] == kSendEvent && misc[i] > 0)
            {
                *eventId = uint32(misc[i]);
                return true;
            }
        return false;
    }

    inline bool TempSummon(uint32 command, uint32 creature, float x, float y, float z, SummonAt* out)
    {
        if (command != kTempSummon || !creature || !out)
            return false;
        out->creature = creature;
        out->x = x;
        out->y = y;
        out->z = z;
        return true;
    }

    // Positive creature objective, still with a required count, matching the summon.
    inline bool KillObjective(int32 reqId, uint32 reqCount, uint32 creature)
    {
        return reqId > 0 && reqCount > 0 && creature && uint32(reqId) == creature;
    }

    // Closest spawn to the event point within maxYards. `allowed` (when
    // non-empty) is the spell_script_target entry list; a nearer object of
    // another entry is not the circle. Ties keep the first spawn.
    inline bool ChooseCircle(Spawn const* spawns, size_t count, uint32 const* allowed, size_t allowedCount,
        float eventX, float eventY, float eventZ, float maxYards, Spawn* out)
    {
        if (!spawns || !out || maxYards < 0.f)
            return false;
        float const max2 = maxYards * maxYards;
        bool found = false;
        float best = 0.f;
        for (size_t i = 0; i < count; ++i)
        {
            if (allowedCount)
            {
                bool listed = false;
                for (size_t a = 0; a < allowedCount; ++a)
                    if (allowed && allowed[a] == spawns[i].entry)
                        listed = true;
                if (!listed)
                    continue;
            }
            float const d2 = Dist2(spawns[i].x, spawns[i].y, spawns[i].z, eventX, eventY, eventZ);
            if (d2 > max2)
                continue;
            if (found && d2 >= best)
                continue;
            best = d2;
            *out = spawns[i];
            found = true;
        }
        return found;
    }

    inline bool PointIsCircle(uint32 mapId, float x, float y, float z, uint32 circleMap, float circleX, float circleY, float circleZ)
    {
        if (mapId != circleMap)
            return false;
        float const max2 = kPointMatchYards * kPointMatchYards;
        return Dist2(x, y, z, circleX, circleY, circleZ) <= max2;
    }

    // Use the item only while the kill is still open, the item is in the bag,
    // and this object is the chosen circle. Combat and the quest reward run afterwards.
    inline bool ShouldUse(bool incomplete, uint32 carried, uint32 have, uint32 need, bool atCircle)
    {
        return incomplete && carried > 0 && need > 0 && have < need && atCircle;
    }
}
}

#endif
