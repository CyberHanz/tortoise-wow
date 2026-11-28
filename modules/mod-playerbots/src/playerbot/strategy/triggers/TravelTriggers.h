#pragma once
#include "playerbot/strategy/Trigger.h"
#include "playerbot/QuestTakerWorkFocus.h" // QUESTTAKER_WORK_FOCUS_20261122

namespace ai
{
    class QuestItemUseTrigger : public Trigger
    {
    public:
        QuestItemUseTrigger(PlayerbotAI* ai) : Trigger(ai, "quest item use", 1) {}

        virtual bool IsActive() override;
    };

    // QUEST_ITEM_USE_20261122: a carried quest start item that may start its
    // quest now. Deterministic, checked every 5 s, for every autonomous bot
    // (not for a bot obeying a real player). Was only reachable through a
    // 1/20 random maintenance roll at relevance 0.9.
    class QuestStartItemTrigger : public Trigger
    {
    public:
        QuestStartItemTrigger(PlayerbotAI* ai) : Trigger(ai, "quest start item", 5) {}

        virtual bool IsActive() override;
    };

    // QUESTTAKER_WORK_FOCUS_20261122: own quest taker WORK, a quest can be
    // turned in at the destination npc now and the bot stands in its
    // interaction range (TravelTarget::OwnTakerTurnInObject).
    class TravelTakerInRangeTrigger : public Trigger
    {
    public:
        TravelTakerInRangeTrigger(PlayerbotAI* ai) : Trigger(ai, "travel taker in range", questtaker_work::TURNIN_CHECK_INTERVAL_S) {}

        virtual bool IsActive() override;
    };

    class HasNearbyQuestTakerTrigger : public Trigger
    {
    public:
        HasNearbyQuestTakerTrigger(PlayerbotAI* ai) : Trigger(ai, "has nearby quest taker", 30) {}

        virtual bool IsActive() override;
    };

    class NearDarkPortalTrigger : public Trigger
    {
    public:
        NearDarkPortalTrigger(PlayerbotAI* ai) : Trigger(ai, "near dark portal", 10) {}

        virtual bool IsActive() override;
    };

    class AtDarkPortalAzerothTrigger : public Trigger
    {
    public:
        AtDarkPortalAzerothTrigger(PlayerbotAI* ai) : Trigger(ai, "at dark portal azeroth", 10) {}

        virtual bool IsActive() override;
    };

    class AtDarkPortalOutlandTrigger : public Trigger
    {
    public:
        AtDarkPortalOutlandTrigger(PlayerbotAI* ai) : Trigger(ai, "at dark portal outland", 10) {}

        virtual bool IsActive() override;
    };
}
