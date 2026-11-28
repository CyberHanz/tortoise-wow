
#include "playerbot/playerbot.h"
#include "Action.h"
#include "Queue.h"

#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/AiEngineCostDiag.h" // AI_ENGINE_COST_DIAG_20261108
using namespace ai;


bool Queue::Merge(const std::string& name, float relevance, const Event& event)
{
    // AI_ACTIONNODE_CACHE_20261108: preserve the original duplicate policy,
    // including basket age, position and skipPrerequisites on higher relevance.
    for (ActionBasket* basket : actions)
    {
        if (name == basket->getAction()->getName())
        {
            if (basket->getRelevance() < relevance)
            {
                basket->setRelevance(relevance);
                basket->setEvent(event);
            }
            ai::engine_cost_diag::OnQueueMerged();
            return true;
        }
    }
    return false;
}

void Queue::Push(ActionBasket *action)
{
    if (action)
    {
        if (Merge(action->getAction()->getName(), action->getRelevance(), action->getEvent()))
        {
            delete action->getAction();
            delete action;
            return;
        }
        actions.push_back(action);
    }
}

ActionNode* Queue::Pop(ActionBasket* action)
{
    ActionBasket* selection = action;
    if (selection == nullptr)
    {
        float max = -400;
        for (std::list<ActionBasket*>::iterator iter = actions.begin(); iter != actions.end(); iter++)
        {
            ActionBasket* basket = *iter;
            if (basket->getRelevance() > max)
            {
                max = basket->getRelevance();
                selection = basket;
            }
        }
    }

    if (selection != nullptr)
    {
        ActionNode* action = selection->getAction();
        actions.remove(selection);
        delete selection;
        return action;
    }

    return nullptr;
}

ActionBasket* Queue::Peek()
{
    float max = -400;
    ActionBasket* selection = NULL;
    for (std::list<ActionBasket*>::iterator iter = actions.begin(); iter != actions.end(); iter++)
    {
        ActionBasket* basket = *iter;
        if (basket->getRelevance() > max)
        {
            max = basket->getRelevance();
            selection = basket;
        }
    }
    return selection;
}

bool Queue::Find(const std::string& name, float& relevance) const
{
    for (ActionBasket* basket : actions)
    {
        if (basket && basket->getAction() && basket->getAction()->getName() == name)
        {
            relevance = basket->getRelevance();
            return true;
        }
    }
    return false;
}

int Queue::Size()
{
	return actions.size();
}

void Queue::RemoveExpired()
{
    std::list<ActionBasket*> expired;
    for (std::list<ActionBasket*>::iterator iter = actions.begin(); iter != actions.end(); iter++)
    {
        ActionBasket* basket = *iter;
        if (sPlayerbotAIConfig.expireActionTime && basket->isExpired(sPlayerbotAIConfig.expireActionTime / 1000))
            expired.push_back(basket);
    }

    for (std::list<ActionBasket*>::iterator iter = expired.begin(); iter != expired.end(); iter++)
    {
        ActionBasket* basket = *iter;
        actions.remove(basket);
        ActionNode* action = basket->getAction();
        if (action)
        {
            sLog.outDebug("Action %s is expired", action->getName().c_str());
            delete action;
        }
        delete basket;
    }
}
