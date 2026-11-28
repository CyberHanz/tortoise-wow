#ifndef MANGOS_CLASS_QUEST_SPELL_CHAIN_H
#define MANGOS_CLASS_QUEST_SPELL_CHAIN_H

// CLASS_SPELL_GREY_PICKUP_20261121
// A grey class quest may be picked up when that quest, or a quest reached by
// walking forward (NextQuestInChain, positive NextQuestId, positive PrevQuestId
// of a later quest), teaches a class spell the bot does not know yet.
// No quest ids. The chain is built once; a pickup check is one map lookup.
// An explicit player order and a full quest log stay the caller's existing
// exceptions: this rule does not grant them, and it does not override them.

#include <cstdint>
#include <vector>

namespace ai
{
namespace class_quest_spell
{
    using uint32 = std::uint32_t;
    using uint8 = std::uint8_t;

    constexpr uint32 kLearnSpellEffect = 36;
    constexpr uint8 kEffectCount = 3;
    constexpr uint8 kMaxTaught = 8;
    constexpr uint8 kMaxFollowers = 8;
    constexpr uint8 kMaxChain = 32;

    inline uint32 LearnTrigger(uint32 effect, uint32 trigger)
    {
        return effect == kLearnSpellEffect && trigger ? trigger : 0;
    }

    // Spells this one quest grants. A learn-spell effect on the cast spell
    // wins (the trigger is the spell the player learns). Otherwise a
    // learn-spell effect on RewSpell. If neither learns and only RewSpell is
    // set, RewSpell itself is the granted spell.
    inline void QuestTaughtSpells(uint32 rewSpell, uint32 rewSpellCast,
        uint32 const* castEffects, uint32 const* castTriggers,
        uint32 const* rewEffects, uint32 const* rewTriggers,
        uint32* taught, uint8* count)
    {
        *count = 0;
        if (!taught)
            return;
        auto push = [&](uint32 id)
        {
            if (!id || *count >= kMaxTaught)
                return;
            for (uint8 i = 0; i < *count; ++i)
                if (taught[i] == id)
                    return;
            taught[(*count)++] = id;
        };
        bool learned = false;
        if (rewSpellCast && castEffects && castTriggers)
            for (uint8 i = 0; i < kEffectCount; ++i)
                if (uint32 trigger = LearnTrigger(castEffects[i], castTriggers[i]))
                {
                    push(trigger);
                    learned = true;
                }
        if (!learned && rewSpell && rewEffects && rewTriggers)
            for (uint8 i = 0; i < kEffectCount; ++i)
                if (uint32 trigger = LearnTrigger(rewEffects[i], rewTriggers[i]))
                {
                    push(trigger);
                    learned = true;
                }
        if (!learned && rewSpell && !rewSpellCast)
            push(rewSpell);
    }

    struct ChainNode
    {
        uint32 id = 0;
        uint32 taught[kMaxTaught] = {};
        uint8 taughtCount = 0;
        uint32 next[kMaxFollowers] = {};
        uint8 nextCount = 0;
    };

    inline void AddFollower(ChainNode* node, uint32 id)
    {
        if (!node || !id || node->nextCount >= kMaxFollowers)
            return;
        for (uint8 i = 0; i < node->nextCount; ++i)
            if (node->next[i] == id)
                return;
        node->next[node->nextCount++] = id;
    }

    // Spells reachable by taking `start`, including its own reward. `find`
    // returns the node or nullptr. Cycles stop at the first repeated quest.
    template <typename Find>
    inline void ForwardSpellsIndexed(uint32 start, Find const& find, uint32* spells, uint8* count)
    {
        *count = 0;
        if (!start || !spells)
            return;
        uint32 queue[kMaxChain];
        uint8 queued = 0;
        uint32 seen[kMaxChain];
        uint8 seenCount = 0;
        auto mark = [&](uint32 id) -> bool
        {
            for (uint8 i = 0; i < seenCount; ++i)
                if (seen[i] == id)
                    return true;
            if (seenCount >= kMaxChain)
                return true;
            seen[seenCount++] = id;
            return false;
        };
        if (mark(start))
            return;
        queue[queued++] = start;
        for (uint8 qi = 0; qi < queued; ++qi)
        {
            ChainNode const* node = find(queue[qi]);
            if (!node)
                continue;
            for (uint8 t = 0; t < node->taughtCount; ++t)
            {
                uint32 const id = node->taught[t];
                if (!id || *count >= kMaxTaught)
                    continue;
                bool duplicate = false;
                for (uint8 s = 0; s < *count; ++s)
                    if (spells[s] == id)
                        duplicate = true;
                if (!duplicate)
                    spells[(*count)++] = id;
            }
            for (uint8 k = 0; k < node->nextCount && queued < kMaxChain; ++k)
                if (!mark(node->next[k]))
                    queue[queued++] = node->next[k];
        }
    }

    // True only for the grey class-spell exception. False for an ordinary
    // grey, a quest that is not this bot's class quest, a chain that teaches
    // nothing or only spells the bot already knows, a full quest log, a
    // player order (the caller allows that separately), and a quest that is
    // not grey (the caller allows that separately).
    inline bool GreyClassSpellPickupAllowed(bool isGrey, bool thisBotsClassQuest, bool playerOrdered, bool logFull, bool teachesSpell, bool spellMissing)
    {
        if (!isGrey || playerOrdered || logFull)
            return false;
        if (!thisBotsClassQuest || !teachesSpell)
            return false;
        return spellMissing;
    }

    // Built once in QuestValues.cpp. nullptr when the forward chain teaches nothing.
    std::vector<uint32> const* ForwardTaughtSpells(uint32 questId);
}
}

#endif
