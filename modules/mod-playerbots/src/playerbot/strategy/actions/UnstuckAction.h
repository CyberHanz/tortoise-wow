#ifndef _PLAYERBOT_UNSTUCKACTION_H
#define _PLAYERBOT_UNSTUCKACTION_H

#include "MovementActions.h"
#include <optional>

class PlayerbotAI;

class UnstuckAction : public ai::MovementAction
{
public:
    UnstuckAction(PlayerbotAI* ai) : MovementAction(ai, "unstuck") {}
    bool Execute(Event& event) override;

    // The legacy reset branches also run when voluntary movement is blocked.
    bool isPossible() override { return Action::isPossible(); }
    bool isUseful() override { return Action::isUseful(); }
    bool ShouldReactionInterruptCast() const override { return false; }
    bool ShouldReactionInterruptMovement() const override { return false; }

#ifdef GenerateBotHelp
    virtual std::string GetHelpName() { return "unstuck"; }
    virtual std::string GetHelpDescription()
    {
        return "Recover from movement or combat stalls. In danger, autonomous bots without a travel target try to escape before resetting.";
    }
    virtual std::vector<std::string> GetUsedActions() { return {"reset", "hearthstone", "repop"}; }
    virtual std::vector<std::string> GetUsedValues()
    {
        return {"travel target", "can move around", "available loot", "has available loot", "last movement"};
    }
#endif

private:
    enum class DangerEscapeResult { NotApplicable, Deferred, InProgress, Failed };
    DangerEscapeResult TryStuckDangerEscape();
    std::optional<uint32> dangerEscapeSplineId;
};

#endif
