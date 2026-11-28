#pragma once
#include "playerbot/strategy/Value.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/ServerFacade.h"

namespace ai
{

    class AvailableLootValue : public ManualSetValue<LootObjectStack*>
	{
	public:
        AvailableLootValue(PlayerbotAI* ai, std::string name = "available loot") : ManualSetValue<LootObjectStack*>(ai, NULL, name)
        {
            value = new LootObjectStack(bot);
        }

        virtual ~AvailableLootValue() override
        {
            if (value)
                delete value;
        }
    };

    class LootTargetValue : public ManualSetValue<LootObject>
    {
    public:
        LootTargetValue(PlayerbotAI* ai, std::string name = "loot target") : ManualSetValue<LootObject>(ai, LootObject(), name) {}

        // Self-heal: "loot target" is otherwise inert cache storage (Get()
        // just returns whatever was last Set()) with no per-tick
        // recalculation, so a target that becomes invalid between selection
        // and use (corpse despawned, tapped by someone else, no longer
        // lootable, etc.) stays cached forever -- every reader (LootAction,
        // OpenLootAction, MoveToLootAction, AvailableLootValue/CanLootValue)
        // keeps re-reading the same stale guid. IsLootPossible() already
        // re-validates against live state and does not factor in distance,
        // so calling it here can't wrongly clear a target the bot simply
        // hasn't reached yet.
        LootObject Get() override
        {
            if (!value.IsEmpty() && !value.IsLootPossible(bot))
                value = LootObject();
            return value;
        }
    };

    class CanLootValue : public BoolCalculatedValue
    {
    public:
        CanLootValue(PlayerbotAI* ai, std::string name = "can loot") : BoolCalculatedValue(ai, name) {}

        virtual bool Calculate() override
        {
            LootObject loot = AI_VALUE(LootObject, "loot target");
            if (loot.IsEmpty())
                return false;

            WorldObject* wo = loot.GetWorldObject(bot);
            if (!wo || !loot.IsLootPossible(bot))
                return false;

            // GameObject gather/open uses native 3D interact range. The 2D
            // INTERACTION_DISTANCE check below is the corpse/unit fallback.
            if (GameObject* go = wo->ToGameObject())
                return go->IsAtInteractDistance(bot);

            return sServerFacade.IsDistanceLessOrEqualThan(AI_VALUE2(float, "distance", "loot target"), INTERACTION_DISTANCE);
        }
    };
}
