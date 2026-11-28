#pragma once

#include "MovementActions.h"
#include "playerbot/strategy/Trigger.h"

namespace ai
{
    // Native flight path discovery on the way (AiPlayerbot.RandomBotNativeTaxi).
    //
    // A player who walks past a flight master of their own faction that they
    // do not know yet steps over and talks to it. Random bots only did that
    // as idle roleplay: "choose rpg target" is not useful while a travel
    // target is being travelled to (ChooseRpgTargetAction::isUseful), so a bot
    // on its way to a quest or a trainer walked straight past every unknown
    // flight master. This trigger/action pair covers exactly that gap:
    //
    //   trigger  a taxi node of the bot's faction near the bot that it does not
    //            know (static DBC data, no grid search), and then a friendly,
    //            alive flight master within
    //            RandomBotTaxiDiscoverDistance yards (2d) and 15 yards height,
    //            taken from the "nearest npcs" list, whose taxi node this bot
    //            has not learned and which did not just fail (10 minutes,
    //            doubling per further failure on that node up to 160).
    //   action   walk to it; once the core says it can interact, learn the
    //            node through WorldSession::SendLearnNewTaxiNode - the same
    //            call the client's flight master gossip ends up in. Nothing is
    //            granted that the bot did not reach.
    //
    // RandomBotNativeTaxi = 1 enables it for every random bot;
    // TestbotNativeTaxi / TestbotOrganicProgression for the TESTBOT
    // population alone (AiPlayerbot.PopulationMode).
    //
    // Only random bots without a real player master, alive, out of combat,
    // not on a taxi, not on a transport, not in a battleground, not a taxi
    // cheater. Check interval 5 s. A bot with no unknown taxi node nearby
    // pays one loop over the taxi node table (the loop the core itself runs
    // in GetNearestTaxiNode) and nothing else.
    Creature* FindUndiscoveredFlightMaster(PlayerbotAI* ai, uint32* nodeOut = nullptr);

    class NearUndiscoveredFlightMasterTrigger : public Trigger
    {
    public:
        NearUndiscoveredFlightMasterTrigger(PlayerbotAI* ai) : Trigger(ai, "near undiscovered flight master", 5) {}

        virtual bool IsActive() override { return FindUndiscoveredFlightMaster(ai) != nullptr; }
    };

    class DiscoverFlightMasterAction : public MovementAction
    {
    public:
        DiscoverFlightMasterAction(PlayerbotAI* ai) : MovementAction(ai, "discover flight master") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override { return FindUndiscoveredFlightMaster(ai) != nullptr; }
    };
}
