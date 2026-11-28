#pragma once

#include "playerbot/strategy/Action.h"
#include "MovementActions.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#include "EnvHazardGeometry.h" // ENV_HAZARD_ENDPOINT_20261020
#include "playerbot/NpcLosCache.h" // NPC_LOS_FIX_20261101

namespace ai
{
    class MoveToTravelTargetAction : public MovementAction {
    public:
        MoveToTravelTargetAction(PlayerbotAI* ai) : MovementAction(ai, "move to travel target") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    private:
        env_hazard::EndpointCache m_envHazardCache; // ENV_HAZARD_ENDPOINT_20261020: per bot
        npc_los_fix::ApproachCache m_npcLosCache; // NPC_LOS_FIX_20261101: per bot
    };

    // Uses a carried quest item on the chosen travel point during WORK.
    class UseQuestItemAction : public MovementAction
    {
    public:
        UseQuestItemAction(PlayerbotAI* ai) : MovementAction(ai, "use quest item") {}

        virtual bool Execute(Event& event) override;
    };

}
