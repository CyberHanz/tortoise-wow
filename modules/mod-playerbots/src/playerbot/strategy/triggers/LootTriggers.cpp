
#include "playerbot/playerbot.h"
#include "LootTriggers.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/PlayerbotAIConfig.h"

#include "playerbot/ServerFacade.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/QuestGatherDiag.h"
#include "playerbot/strategy/actions/AddLootAction.h"
using namespace ai;

bool LootAvailableTrigger::IsActive()
{
    return AI_VALUE(bool, "has available loot") &&
            (
                    sServerFacade.IsDistanceLessOrEqualThan(AI_VALUE2(float, "distance", "loot target"), INTERACTION_DISTANCE) ||
                    AI_VALUE(std::list<ObjectGuid>, "all targets").empty()
            ) &&
            !AI_VALUE2(bool, "combat", "self target") &&
            !AI_VALUE2(bool, "mounted", "self target");
}

bool FarFromCurrentLootTrigger::IsActive()
{
    LootObject loot = AI_VALUE(LootObject, "loot target");

    if (!loot.IsLootPossible(bot))
        return false;

    // Abandon loot the bot cannot safely reach without breaking its follow leash.
    // "move to loot" runs at priority 7 but "out of free move range" fires "follow" at
    // ACTION_HIGH (20). A corpse is only reachable without oscillation if the master is
    // within followDistance + GetMaxLootDistance of it — otherwise the bot must leave the
    // leash to reach the corpse and follow immediately wins, causing a yo-yo.
    Player* master = ai->GetMaster();
    if (master && master != bot)
    {
        Creature* creature = ai->GetCreature(loot.guid);
        if (creature && sServerFacade.GetDeathState(creature) == CORPSE)
        {
            float safeRange = sPlayerbotAIConfig.followDistance + bot->GetMaxLootDistance(creature);
            if (sServerFacade.GetDistance2d(master, creature) > safeRange)
                return false;
        }
    }

    // Must agree with OpenLootAction::DoLoot's loot-range rule, or the bot deadlocks: for a
    // creature corpse the server validates loot with a 3D distance check (Player::SendLoot),
    // but the plain "distance" value here is 2D and ignores Z. On sloped ground the bot read
    // "close enough" (2D <= 5) and so never fired "move to loot", yet "open loot" failed the
    // 3D gate -> it sat a few yards off a corpse it could not loot. Use the same 3D rule so
    // the bot keeps approaching until it is genuinely on the corpse, then loots.
    if (Creature* creature = GetBotAI(bot)->GetCreature(loot.guid))
    {
        if (sServerFacade.GetDeathState(creature) == CORPSE)
            return !creature->IsWithinDistInMap(bot, bot->GetMaxLootDistance(creature), true, SizeFactor::None);
    }

    // Same native GO interact gate as CanLootValue / OpenLootAction::DoLoot.
    // 2D INTERACTION_DISTANCE made "open loot" win while Spell::CheckRange still
    // failed, so the bot retried in place instead of approaching. return false
    // from open loot keeps the target; this trigger must stay active until the
    // bot is actually in native range.
    if (GameObject* go = ai->GetGameObject(loot.guid))
        return !go->IsAtInteractDistance(bot);

    return AI_VALUE2(float, "distance", "loot target") > INTERACTION_DISTANCE;
}

bool CanLootTrigger::IsActive()
{
    return AI_VALUE(bool, "can loot");
}

bool NearbyQuestObjectTrigger::IsActive()
{
    QuestGatherDiag::CountChecked();

    if (bot->IsTaxiFlying() || bot->IsBeingTeleported())
        return false;

    bool traveling = false;
    if (TravelTarget* target = AI_VALUE(TravelTarget*, "travel target"))
        traveling = target->IsActive();

    // Standing still with no trip does not visit. A bot working a travel
    // target often stops on the node, so the trip itself keeps the check.
    if (!traveling && !sServerFacade.isMoving(bot))
        return false;

    if (!AddQuestObjectLootAction::HasPendingGatherObjective(ai))
        return false;

    QuestGatherDiag::CountActive();
    return true;
}
