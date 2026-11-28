#include "ActionBasket.h"

#pragma once
namespace ai
{
class Queue
{
public:
    Queue(void) {}
public:
    ~Queue(void) {}
public:
	void Push(ActionBasket *action);
    // AI_ACTIONNODE_CACHE_20261108: identical duplicate policy without allocation.
    bool Merge(const std::string& name, float relevance, const Event& event);
	ActionNode* Pop(ActionBasket* action = nullptr);
    ActionBasket* Peek();
	int Size();
	// TRAVEL_STEP_DIAG_20261015: read-only lookup by action name (diagnostics).
	bool Find(const std::string& name, float& relevance) const;
	void RemoveExpired();
private:
	std::list<ActionBasket*> actions;
};
}
