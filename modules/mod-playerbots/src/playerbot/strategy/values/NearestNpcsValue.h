#pragma once
#include "playerbot/strategy/Value.h"
#include "NearestUnitsValue.h"
#include "playerbot/PlayerbotAIConfig.h"

namespace ai
{
    class NearestNpcsValue : public NearestUnitsValue
	{
	public:
        NearestNpcsValue(PlayerbotAI* ai, float range = sPlayerbotAIConfig.sightDistance, bool ignoreLos = false) :
          NearestUnitsValue(ai, "nearest npcs", range, ignoreLos) {}

    protected:
        void FindUnits(std::list<Unit*> &targets) override;
        bool AcceptUnit(Unit* unit) override;
        // NEAREST_NPCS_PREACCEPT_20261127: AcceptUnit (not hostile, not a
        // player) is pure and cheap, so it runs before the line-of-sight
        // raycast. The search also returns players; they were raycast and
        // then rejected. Same result, same order, no raycast for them.
        bool PreAcceptUnit(Unit* unit) override { return AcceptUnit(unit); }
	};

    class NearestVehiclesValue : public NearestUnitsValue
    {
    public:
        NearestVehiclesValue(PlayerbotAI* ai, float range = sPlayerbotAIConfig.sightDistance) :
            NearestUnitsValue(ai, "nearest vehicles", range) {}

    protected:
        void FindUnits(std::list<Unit*>& targets) override;
        bool AcceptUnit(Unit* unit) override;
    };
}
