#pragma once

// DISABLE_PROFESSIONS_20261104
// AiPlayerbot.DisableProfessions = 1 temporarily switches off all profession
// activity for autonomous bots (RNDBOT and TESTBOT without a human master):
// buying reagents/recipes/tools (vendor, AH, guild-order reagents), crafting,
// enchanting/disenchanting, learning recipes, profession training, gathering
// (mining, herbalism, skinning) and fishing.
//
// Training is filtered per trainer spell (IsProfessionTrainerSpell): a spell of
// a primary or secondary profession is never counted, selected or learned, so
// "train cost", "available trainers", trainer travel and the rpg train
// trigger all agree and no trainer loop can start. Weapon masters share the
// tradeskill trainer type but teach weapon skills: they stay, as do class,
// pet and mount trainers.
//
// Not touched: food, drink, ammo, gear, quest items, class/pet/mount training,
// repairs, normal and quest loot. Existing professions, skills and inventory
// stay as they are (item usage values are unchanged, so nothing new is sold,
// destroyed or rolled differently). No database changes.
//
// Bots with a real player master keep the old behaviour. Default 0: every
// path below is unchanged when the option is off.

#include "playerbot/PlayerbotAI.h"
#include "playerbot/PlayerbotAIConfig.h"

struct TrainerSpell;

namespace ai
{
    namespace disable_professions
    {
        // True when profession activity is switched off for this bot.
        inline bool Active(PlayerbotAI* ai)
        {
            return sPlayerbotAIConfig.disableProfessions && ai && !ai->HasRealPlayerMaster();
        }

        // True for a trainer spell of a primary or secondary profession (recipe,
        // rank or the profession itself). False for weapon skills, class, pet
        // and riding spells. Both the trainer's teach spell and the spell(s) it
        // teaches (SPELL_EFFECT_LEARN_SPELL) are checked: TrainerSpell::learnedSpell
        // is the teach spell in this core (DISABLE_PROFESSIONS_20261105).
        // Defined in TrainerValues.cpp.
        bool IsProfessionTrainerSpell(TrainerSpell const* tSpell);

        // Gathering skills; class skills like lockpicking are not included.
        inline bool IsGatheringSkill(uint32 skillId)
        {
            return skillId == SKILL_MINING || skillId == SKILL_HERBALISM || skillId == SKILL_SKINNING || skillId == SKILL_FISHING;
        }
    }
}
