#include "PlayerbotInteractionWake.h"
#include "playerbot/PlayerbotAI.h"
#include "Objects/Player.h"

#include <queue>

bool PlayerbotInteractionWake::IsActive(PlayerbotAI const* ai)
{
    if (!ai)
        return false;

    return ai->playerDirectedReplyWake.load(std::memory_order_acquire) ||
        ai->playerDirectedChatReplyInFlight.load(std::memory_order_acquire);
}

bool PlayerbotInteractionWake::ShouldForceUpdate(Player* player, PlayerbotAI* ai)
{
    if (!player || !ai)
        return false;

    return player->GetGroupInvite() || IsActive(ai);
}

void PlayerbotInteractionWake::OnUpdateAI(PlayerbotAI* ai)
{
    if (!ai)
        return;

    if (ShouldForceUpdate(ai->GetBot(), ai))
        ai->ResetAIInternalUpdateDelay();
}

void PlayerbotInteractionWake::Refresh(PlayerbotAI* ai)
{
    if (!ai)
        return;

    ai->playerDirectedReplyWake.store(false, std::memory_order_release);
    std::scoped_lock lock(ai->chatRepliesMutex);
    std::queue<ChatQueuedReply> snapshot = ai->chatReplies;
    while (!snapshot.empty())
    {
        ChatQueuedReply const& item = snapshot.front();
        if (item.m_allowReply && item.m_playerDirected)
        {
            ai->playerDirectedReplyWake.store(true, std::memory_order_release);
            break;
        }
        snapshot.pop();
    }
}

void PlayerbotInteractionWake::OnQueuedPlayerDirected(PlayerbotAI* ai)
{
    if (!ai)
        return;

    ai->playerDirectedReplyWake.store(true, std::memory_order_release);
}

void PlayerbotInteractionWake::SetFlight(PlayerbotAI* ai, bool playerDirected)
{
    if (!ai)
        return;

    ai->playerDirectedChatReplyInFlight.store(playerDirected, std::memory_order_release);
}

void PlayerbotInteractionWake::Arm(PlayerbotAI* ai)
{
    if (!ai)
        return;

    ai->playerDirectedReplyWake.store(true, std::memory_order_release);
}
