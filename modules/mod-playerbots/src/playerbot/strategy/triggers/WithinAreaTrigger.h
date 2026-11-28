#pragma once
#include "Database/DBCStores.h"
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#include "playerbot/DeeprunTransitionDiag.h" // TEMP DRT-DIAG

namespace ai
{
    class WithinAreaTrigger : public Trigger {
    public:
        WithinAreaTrigger(PlayerbotAI* ai) : Trigger(ai, "within area trigger") {}

        virtual bool IsActive() override
		{


            LastMovement& movement = context->GetValue<LastMovement&>("last area trigger")->Get();
            if (!movement.lastAreaTrigger)
                return false;

            AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(movement.lastAreaTrigger);
            if(!atEntry)
                return false;

            AreaTrigger const* at = sObjectMgr.GetAreaTrigger(movement.lastAreaTrigger);
            if (!at)
                return false;

            // Match the travel path's pending area-trigger handoff.
            bool const inZone = ::IsPointInAreaTriggerZone(atEntry, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 0.5f);

            // TEMP DRT-DIAG: observation only.
            // Inactive while "last area trigger" is set: the bot is outside the
            // 0.5 zone, so the trigger action is not started.
            if (drtdiag::Active(bot) &&
                drtdiag::Allow(bot, drtdiag::EV_TRIGGER_CHECK, drtdiag::STEADY_INTERVAL_MS, inZone ? 1 : 2))
            {
                drtdiag::ZoneState const z = drtdiag::Zone(movement.lastAreaTrigger, bot);
                drtdiag::Out(bot, "trigger_check", inZone ? "TRIGGER_ACTIVE" : "TRIGGER_NOT_REACHED",
                    "trigger=%u active=%u in05=%u in50=%u dist=%.2f",
                    movement.lastAreaTrigger, unsigned(inZone), unsigned(z.in05), unsigned(z.in50), z.dist);
            }

            return inZone;
        }
    };
}
