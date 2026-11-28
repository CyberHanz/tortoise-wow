#pragma once
// AI_VALUE_COST2_20261107: round 2 of AI_VALUE_COST_20261106. Pure rules, no
// game types, unit-tested in tests/AiValueCost2Test.cpp. Every rule only skips
// work whose result the original code would have discarded; the value a bot
// gets is identical.
//
// (1) trainable spells: Player::GetTrainerSpellState (Player.cpp) returns
//     GRAY (known), RED (wrong class/race), and then RED when
//     GetLevel() < (reqLevel ? reqLevel : triggerSpell->spellLevel). Only GREEN
//     is used. A spell above the bot's level can therefore never be GREEN, so
//     the full state check (spell-chain, skill, class/race lookups) is skipped.
//     The 2-argument overload used by the bot ignores its reqLevel argument
//     (Player.h), so the level that counts is the one above.
//     Missing spell data: the original dereferences it ("exist, already
//     checked at loading"); the rule then does not skip, so the original call
//     runs unchanged.
//
// (2) HasAura/GetAura by name: ChatHelper::SpellIds returned the id list by
//     value (one allocation + copy per call); the same list is now read in
//     place. The aura-name string is no longer copied per aura.
//
// (3) HasAuraToDispel: per aura the original evaluates IsPositiveSpell, then
//     returns false for a short aura (dispelAuraDuration), then tests
//     canDispel, which is false first of all when entry->Dispel != dispelType.
//     An aura of another dispel type whose duration cannot trigger that early
//     return can only 'continue', whatever IsPositiveSpell says: skip it before
//     IsPositiveSpell.

#include <cstdint>

namespace ai
{
namespace value_cost2
{
    struct TrainerLevelInput
    {
        bool hasSpellId = true;          // TrainerSpell::spell != 0
        bool spellFound = true;          // GetSpellEntry(spell)
        bool triggerFound = true;        // GetSpellEntry(spell->EffectTriggerSpell[0])
        uint32_t reqLevel = 0;           // TrainerSpell::reqLevel
        uint32_t triggerSpellLevel = 0;  // trigger->spellLevel
        uint32_t botLevel = 0;
    };

    // true = GetTrainerSpellState cannot return GREEN; skipping it is exact.
    inline bool TrainerSpellBelowLevel(TrainerLevelInput const& in)
    {
        if (!in.hasSpellId)
            return true;            // core: RED before any lookup
        if (!in.spellFound || !in.triggerFound)
            return false;           // leave it to the core call, unchanged
        uint32_t const spellLevel = in.reqLevel ? in.reqLevel : in.triggerSpellLevel;
        return in.botLevel < spellLevel; // core: GRAY or RED, never GREEN
    }

    // true = this aura can only 'continue' in HasAuraToDispel.
    inline bool DispelAuraIrrelevant(uint32_t auraDispel, uint32_t dispelType,
        uint32_t dispelAuraDurationCfg, int32_t auraDuration)
    {
        if (auraDispel == dispelType)
            return false;
        bool const shortAuraReturn = dispelAuraDurationCfg && auraDuration &&
            auraDuration < int32_t(dispelAuraDurationCfg);
        return !shortAuraReturn;
    }
}
}
