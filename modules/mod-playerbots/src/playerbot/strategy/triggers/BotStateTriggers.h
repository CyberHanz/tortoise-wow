#pragma once
#include "playerbot/strategy/Trigger.h"

namespace ai
{
    class CombatStartTrigger : public Trigger
    {
    public:
        CombatStartTrigger(PlayerbotAI* ai) : Trigger(ai, "combat start") {}
        virtual bool IsActive() override;
    };

    class CombatEndTrigger : public Trigger
    {
    public:
        CombatEndTrigger(PlayerbotAI* ai) : Trigger(ai, "combat end") {}
        virtual bool IsActive() override;
    };

    class DeathTrigger : public Trigger
    {
    public:
        DeathTrigger(PlayerbotAI* ai) : Trigger(ai, "death") {}
        virtual bool IsActive() override;
    };

    class ResurrectTrigger : public Trigger
    {
    public:
        ResurrectTrigger(PlayerbotAI* ai) : Trigger(ai, "resurrect") {}
        virtual bool IsActive() override;
    };

    // RESURRECTION_SICKNESS_WAIT_20261121: asks the existing flee action to run
    // first while this bot is actually being attacked.
    class SicknessDefenseTrigger : public Trigger
    {
    public:
        SicknessDefenseTrigger(PlayerbotAI* ai) : Trigger(ai, "sickness defense") {}
        virtual bool IsActive() override;
    };
}