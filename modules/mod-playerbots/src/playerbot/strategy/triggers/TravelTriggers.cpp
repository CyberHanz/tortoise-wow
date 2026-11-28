
#include "playerbot/playerbot.h"
#include "TravelTriggers.h"

#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/QuestValues.h"
using namespace ai;

static bool QuestObjectiveStillNeedsItem(Player* bot, QuestObjectiveTravelDestination* dest)
{
    // QUEST_ITEM_KILL_HANDOFF_20261122: same live check in the action itself.
    return dest && QuestItemUseObjectiveOpen(bot, dest->GetQuestId(), dest->GetObjective());
}

bool QuestItemUseTrigger::IsActive()
{
    if (!bot || bot->IsInCombat())
        return false;

    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (!target)
        return false;

    // QUEST_ITEM_USE_20261122: WORK as before; a group follower may also use
    // its item while READY/TRAVEL when it already stands inside the use range
    // (it never walks away from its leader for it).
    TravelStatus const status = target->GetStatus();
    bool const work = status == TravelStatus::TRAVEL_STATUS_WORK;
    if (!work && status != TravelStatus::TRAVEL_STATUS_READY && status != TravelStatus::TRAVEL_STATUS_TRAVEL)
        return false;
    // Cheap gate first: outside WORK only a follower of a bot leader goes on,
    // so ordinary travelling bots pay nothing extra per tick.
    bool const follower = !work && !ai->HasRealPlayerMaster() && QuestItemUseGroupFollower(ai);
    if (!work && !follower)
        return false;

    auto* dest = dynamic_cast<QuestObjectiveTravelDestination*>(target->GetDestination());
    if (!dest || !(QuestUseRange(bot, dest->GetEntry()) > 0.f))
        return false;

    if (!work)
    {
        float const useRange = QuestUseRange(bot, dest->GetEntry());
        float const pointDistance = target->GetPosition() ? target->Distance(bot) : -1.f;
        if (!quest_item_use::ItemUseStatusAllowed(false, follower, ai->HasRealPlayerMaster(),
                pointDistance, useRange))
            return false;
    }

    if (!QuestObjectiveStillNeedsItem(bot, dest))
        return false;

    // QUEST_ITEM_CAST_STOP_20261122: the kill objective of this slot is alive
    // and free at the use point (the item summoned it): no new cast, grind
    // takes the creature (GrindTargetValue active objective).
    float const killRange = QuestUseRange(bot, dest->GetEntry()) + INTERACTION_DISTANCE + quest_item_use::kKillFirstExtraYards;
    return !QuestItemUseKillFirst(bot, dest->GetQuestId(), dest->GetObjective(), dest->GetEntry(), killRange);
}

bool QuestStartItemTrigger::IsActive()
{
    if (!bot || bot->IsInCombat() || bot->IsTaxiFlying() || bot->InBattleGround())
        return false;
    return HasUsableQuestStartItem(bot);
}

// QUESTTAKER_WORK_FOCUS_20261122
bool TravelTakerInRangeTrigger::IsActive()
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (!target)
        return false;
    if (target->OwnTakerTurnInObject() != nullptr)
        return true;
    // QUESTITEM_TAKER_20261122: a corpse taker a carried item wakes (or the
    // recovery when it cannot be woken). One hash lookup for other takers.
    questtaker_work::ActivationStep const step = target->OwnTakerActivation(nullptr, nullptr);
    return step == questtaker_work::ActivationStep::Activate || step == questtaker_work::ActivationStep::Recover;
}

bool HasNearbyQuestTakerTrigger::IsActive()
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (!target)
        return false;

    // CLASS_QUEST_TRAINER_PLAN_20261121: only a trip that is actually walking
    // or waiting to walk. WORK is the hand-in itself. GetExpiredTime is
    // milliseconds and MINUTE is 60, so the old 2 * MINUTE test was 120 ms.
    TravelStatus const status = target->GetStatus();
    if (status != TravelStatus::TRAVEL_STATUS_TRAVEL && status != TravelStatus::TRAVEL_STATUS_READY)
        return false;
    if (target->IsForced() || target->IsGroupCopy())
        return false;

    if (target->GetExpiredTime() < int32(2 * MINUTE * IN_MILLISECONDS))
        return false;

    return AI_VALUE(bool, "has nearby quest taker");
}

bool NearDarkPortalTrigger::IsActive()
{
    return sServerFacade.GetAreaId(bot) == 72;
}

bool AtDarkPortalAzerothTrigger::IsActive()
{
    if (sServerFacade.GetAreaId(bot) == 72)
    {
        if (sServerFacade.GetDistance2d(bot, -11906.9f, -3208.53f) < 20.0f)
        {
            return true;
        }
    }
    return false;
}

bool AtDarkPortalOutlandTrigger::IsActive()
{
    if (sServerFacade.GetAreaId(bot) == 3539)
    {
        if (sServerFacade.GetDistance2d(bot, -248.1939f, 921.919f) < 10.0f)
        {
            return true;
        }
    }
    return false;
}
