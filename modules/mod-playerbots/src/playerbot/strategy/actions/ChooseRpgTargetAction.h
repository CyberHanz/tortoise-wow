#pragma once

#include "playerbot/strategy/Action.h"
#include "RpgAction.h"
#include "playerbot/strategy/values/LastMovementValue.h"

namespace ai
{
    class ChooseRpgTargetAction : public Action {
    public:
        ChooseRpgTargetAction(PlayerbotAI* ai, std::string name = "choose rpg target") : Action(ai, name) {}

        virtual bool Execute(Event& event);
        virtual bool isUseful();

        std::unordered_map<ObjectGuid, float> GetTargets(Player* requester, bool debug = false);

        std::string GetRpgActionReason(ObjectGuid target) { auto reason = rgpActionReason.find(target); if (reason != rgpActionReason.end())  return reason->second; return ""; }
    private:        
        struct CandidateDefinitions;
        float getMaxRelevance(GuidPosition guidP, CandidateDefinitions& definitions);
        std::unordered_map<ObjectGuid, uint32> GetTargetCounts(std::list<ObjectGuid> const& nearGuids);

        std::unordered_map <ObjectGuid, std::string> rgpActionReason;
        // FACILITY_VISIT_20261030: the rpg action behind the highest relevance
        // per candidate, and the facility npc picked over the rest this round.
        std::unordered_map <ObjectGuid, std::string> rpgActionName;
        ObjectGuid facilityFocusGuid;
    };

    class ClearRpgTargetAction : public ChooseRpgTargetAction {
    public:
        ClearRpgTargetAction(PlayerbotAI* ai) : ChooseRpgTargetAction(ai, "clear rpg target") {}
    };

}
