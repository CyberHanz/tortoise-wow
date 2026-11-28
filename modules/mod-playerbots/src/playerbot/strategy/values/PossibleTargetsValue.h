#pragma once
#include "playerbot/strategy/Value.h"
#include "NearestUnitsValue.h"
#include "playerbot/PlayerbotAIConfig.h"

namespace ai
{
    // List of hostile and neutral targets in a range around the bot
    class PossibleTargetsValue : public NearestUnitsValue, public Qualified
	{
	public:
        PossibleTargetsValue(PlayerbotAI* ai, std::string name = "possible targets", float range = sPlayerbotAIConfig.sightDistance, bool ignoreLos = false) :
          NearestUnitsValue(ai, name, range, ignoreLos), Qualified() {}

        std::list<ObjectGuid> Calculate() override;
        // LOCAL_PULL_SAFETY_20261123: route clipping borrows observations;
        // it must never initiate a new world scan or refresh a cache itself.
        std::list<ObjectGuid> const* CachedTargets() const { return lastCheckTime ? &value : nullptr; }
        static bool IsValid(Unit* target, Player* player, bool ignoreLos = false, bool respectLeash = true);
        static bool HasReclaimAggro(Player* player);
        static bool HasResurrectionAggroAt(Player* player, WorldPosition const& landing);

    protected:
        virtual void FindUnits(std::list<Unit*> &targets) override;
        virtual bool AcceptUnit(Unit* unit) override;

        static void FindPossibleTargets(Player* player, std::list<Unit*>& targets, float range);
        static bool IsFriendly(Unit* target, Player* player);
        static bool IsAttackable(Unit* target, Player* player);
	};

    class AllTargetsValue : public PossibleTargetsValue
	{
	public:
        AllTargetsValue(PlayerbotAI* ai, float range = sPlayerbotAIConfig.sightDistance) :
        PossibleTargetsValue(ai, "all targets", range, true) {}
	};
}
