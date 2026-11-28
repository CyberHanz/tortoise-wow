#pragma once
#include "MovementActions.h"
#include "playerbot/SpiritHealerApproach.h"
#include "EnvHazardGeometry.h" // ENV_HAZARD_ENDPOINT_20261020

namespace ai
{
	class ReviveFromCorpseAction : public MovementAction 
    {
	public:
		ReviveFromCorpseAction(PlayerbotAI* ai) : MovementAction(ai, "revive from corpse") {}
        virtual bool Execute(Event& event) override;
        bool isUseful() override;
    };

    class FindCorpseAction : public MovementAction 
    {
    public:
        FindCorpseAction(PlayerbotAI* ai) : MovementAction(ai, "find corpse") {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
        void ResetCorpseRecovery() { m_instanceRecovery = {}; }
    private:
        bool RecoverInstanceCorpse(Corpse const& corpse);
        struct InstanceRecovery
        {
            uint32 corpseId = 0;
            time_t released = 0;
            uint32 corpseMapId = 0;
            float corpseX = 0.0f, corpseY = 0.0f, corpseZ = 0.0f;
            uint32 mapId = 0;
            uint32 instanceId = 0;
            uint32 triggerId = 0;
            float bestDistance = -1.0f;
            time_t lastProgress = 0;
            uint8 moveFailures = 0;
            bool transitionRequested = false;
            bool blocked = false;
        } m_instanceRecovery;
        env_hazard::EndpointCache m_envHazardCache; // ENV_HAZARD_ENDPOINT_20261020: per bot
    };

	class SpiritHealerAction : public MovementAction
    {
	public:
	    SpiritHealerAction(PlayerbotAI* ai, std::string name = "spirit healer") : MovementAction(ai,name) {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    private:
        SpiritHealerApproach m_healerApproach;
        WorldPosition m_healerContact;
    };
}
