
#include "playerbot/playerbot.h"
#include "Trigger.h"
#include "Action.h"
#include "Objects/Unit.h"
#include "Value.h"

#include <utility>

using namespace ai;

Event Trigger::Check()
{
	if (triggered)
	{
		if (owner)
			return Event(getName(), param, owner);
		else
			return Event(getName());
	}

	if (IsActive())
	{
		triggered = true;
		Event event(getName());
		return event;
	}
	Event event;
	return event;
}

Value<Unit*>* Trigger::GetTargetValue()
{
    return context->GetValue<Unit*>(GetTargetName());
}

Unit* Trigger::GetTarget()
{
    return GetTargetValue()->Get();
}

TriggerNode::TriggerNode(std::string name, NextAction** handlers)
    : name(std::move(name)), trigger(nullptr), handlers(handlers)
{
    CacheOwnHandlerRelevance();
}

TriggerNode::TriggerNode(std::string name, std::initializer_list<NextAction> handlerList)
    : name(std::move(name)), trigger(nullptr), handlers(new NextAction*[handlerList.size() + 1])
{
    std::size_t i = 0;
    for (NextAction const& action : handlerList)
        handlers[i++] = new NextAction(action);
    handlers[i] = nullptr;

    CacheOwnHandlerRelevance();
}

TriggerNode::~TriggerNode()
{
	NextAction::destroy(handlers);
}

NextAction** TriggerNode::getHandlers()
{
	return NextAction::merge(NextAction::clone(handlers), trigger->getHandlers());
}

void TriggerNode::CacheOwnHandlerRelevance()
{
    if (!handlers)
        return;

    // Seed from the first handler and keep strict comparison for NaN and ties.
    for (std::size_t i = 0; handlers[i]; ++i)
    {
        float const r = handlers[i]->getRelevance();
        if (!hasOwnHandlers || r > maxOwnHandlerRelevance)
            maxOwnHandlerRelevance = r;
        hasOwnHandlers = true;
    }
}

// AI_ENGINE_COST_DIAG_20261108: see Trigger.h.
float TriggerNode::getMaxOwnHandlerRelevance(bool& known) const
{
    known = hasOwnHandlers;
    return maxOwnHandlerRelevance;
}

float TriggerNode::getFirstRelevance()
{
	return handlers[0] ? handlers[0]->getRelevance() : -1;
}
