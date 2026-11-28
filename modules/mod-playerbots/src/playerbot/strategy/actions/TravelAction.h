#pragma once

#include "playerbot/strategy/Action.h"
#include "MovementActions.h"
#include "playerbot/strategy/values/LastMovementValue.h"

namespace ai
{
    class TravelTarget; // QUESTITEM_TAKER_20261122
    class TravelAction : public MovementAction {
    public:
        TravelAction(PlayerbotAI* ai) : MovementAction(ai, "travel") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    // QUESTTAKER_WORK_FOCUS_20261122 (QuestTakerWorkFocus.h): the hand-in at
    // the own quest taker during WORK, without the rpg target choice. Runs the
    // existing "talk to quest giver" (QuestAction::ProcessQuests ->
    // TurnInQuest, core CanRewardQuest included) on the destination npc.
    class TurnInAtTravelTakerAction : public Action {
    public:
        TurnInAtTravelTakerAction(PlayerbotAI* ai) : Action(ai, "turn in at travel taker") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    private:
        // QUESTITEM_TAKER_20261122: wake a corpse taker with the carried item first.
        bool ActivateTaker(TravelTarget* target);
    };

    class MoveToDarkPortalAction : public MovementAction {
    public:
        MoveToDarkPortalAction(PlayerbotAI* ai) : MovementAction(ai, "move to dark portal") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    class DarkPortalAzerothAction : public MovementAction {
    public:
        DarkPortalAzerothAction(PlayerbotAI* ai) : MovementAction(ai, "dark portal azeroth") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    class MoveFromDarkPortalAction : public MovementAction {
    public:
        MoveFromDarkPortalAction(PlayerbotAI* ai) : MovementAction(ai, "move from dark portal") {}

        virtual bool Execute(Event& event) override;
    };

}
