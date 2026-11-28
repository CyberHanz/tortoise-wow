#pragma once
#include "playerbot/strategy/Value.h"
#include "NearestUnitsValue.h"
#include "playerbot/PlayerbotAIConfig.h"

namespace ai
{
    class NearestFriendlyPlayersValue : public NearestUnitsValue
	{
	public:
        NearestFriendlyPlayersValue(PlayerbotAI* ai, float range = sPlayerbotAIConfig.sightDistance) :
            NearestUnitsValue(ai, "nearest friendly players", range) {}

    protected:
        void FindUnits(std::list<Unit*> &targets) override;
        virtual bool AcceptUnit(Unit* unit) override;
        // AI_VALUE_COST_20261106: the whole AcceptUnit test (a guid compare) runs
        // before line of sight, so friendly creatures get no raycast.
        virtual bool PreAcceptUnit(Unit* unit) override { return AcceptUnit(unit); }
	};
}
