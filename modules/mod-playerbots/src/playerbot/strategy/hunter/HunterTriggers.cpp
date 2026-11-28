
#include "playerbot/playerbot.h"
#include "HunterTriggers.h"
#include "HunterActions.h"
#include "CharacterDatabaseCache.h"

using namespace ai;

bool HunterNoStingsActiveTrigger::IsActive()
{
	Unit* target = AI_VALUE(Unit*, "current target");
    return target && AI_VALUE2(uint8, "health", "current target") > 40 &&
        !ai->HasAura("serpent sting", target) &&
        !ai->HasAura("scorpid sting", target) &&
        !ai->HasAura("viper sting", target);
}

bool HuntersPetDeadTrigger::IsActive()
{
    return AI_VALUE(bool, "pet dead") && !AI_VALUE2(bool, "mounted", "self target");
}

bool HuntersPetLowHealthTrigger::IsActive()
{
    Unit* pet = AI_VALUE(Unit*, "pet target");
    return pet && AI_VALUE2(uint8, "health", "pet target") < 40 &&
        !AI_VALUE2(bool, "dead", "pet target") && !AI_VALUE2(bool, "mounted", "self target");
}

bool HunterPetNotHappy::IsActive()
{
    return !AI_VALUE(bool, "pet happy") && !AI_VALUE2(bool, "mounted", "self target");
}

static bool HasCallableStoredPet(Player* player)
{
    return player && sCharacterDatabaseCache.GetCharacterPetByOwner(player->GetGUIDLow());
}

bool HunterNoPet::IsActive()
{
    if (AI_VALUE2(bool, "mounted", "self target"))
        return false;

    if (bot->GetPetGuid() || bot->GetPet())
        return false;

    // CanCastSpell("call pet") is true with no stored pet. Tame only when Call
    // Pet's own lookup finds nothing, so an existing pet is never replaced.
    if (HasCallableStoredPet(bot))
        return false;

    return ai->CanCastSpell("tame beast", bot, 0);
}

bool HunterCallPetTrigger::IsActive()
{
    if (AI_VALUE2(bool, "mounted", "self target"))
        return false;

    if (bot->GetPetGuid() || bot->GetPet())
        return false;

    if (!HasCallableStoredPet(bot))
        return false;

    return ai->CanCastSpell("call pet", bot, 0);
}

bool ViperStingOnAttackerTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (target)
    {
        const bool noStings = !ai->HasAura("serpent sting", target) &&
                              !ai->HasAura("scorpid sting", target) &&
                              !ai->HasAura("viper sting", target);
        if (noStings)
        {
            if (target->GetPower(POWER_MANA) >= 10)
            {
                return DebuffOnAttackerTrigger::IsActive();
            }
        }
    }

    return false;
}

bool SerpentStingOnAttackerTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (target)
    {
        const bool noStings = !ai->HasAura("serpent sting", target) &&
                              !ai->HasAura("scorpid sting", target) &&
                              !ai->HasAura("viper sting", target);
        if (noStings)
        {
            if (target->GetPower(POWER_MANA) < 10)
            {
                return DebuffOnAttackerTrigger::IsActive();
            }
        }
    }

    return false;
}
