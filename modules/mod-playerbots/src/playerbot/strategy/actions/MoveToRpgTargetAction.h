#pragma once

#include "playerbot/strategy/Action.h"
#include "MovementActions.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#include "EnvHazardGeometry.h" // ENV_HAZARD_ENDPOINT_20261020
#include "playerbot/NpcLosCache.h" // NPC_LOS_FIX_20261101

namespace ai
{
    class MoveToRpgTargetAction : public MovementAction {
    public:
        MoveToRpgTargetAction(PlayerbotAI* ai) : MovementAction(ai, "move to rpg target") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;

#ifdef GenerateBotHelp
        virtual std::string GetHelpName() { return "move to rpg target"; } //Must equal iternal name
        virtual std::string GetHelpDescription()
        {
            return "This will make the bot move towards the current rpg target.\n"
                "When near the target the bot will move to a spot around the target\n"
                "45 degrees closest to the bot or 45 infront if the target is moving.\n"
                "This action will only execute if the bot is not moving or traveling.";
        }
        virtual std::vector<std::string> GetUsedActions() { return {}; }
        virtual std::vector<std::string> GetUsedValues() { return { "rpg target" , "ignore rpg target" ,  "travel target" , "can move around" }; }
#endif 
    private:
        env_hazard::EndpointCache m_envHazardCache; // ENV_HAZARD_ENDPOINT_20261020: per bot
        npc_los_fix::ApproachCache m_npcLosCache; // NPC_LOS_FIX_20261101: per bot
    };

}
