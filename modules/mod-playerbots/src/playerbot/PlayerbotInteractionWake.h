#pragma once

class Player;
class PlayerbotAI;

// Player-directed chat wake: a real-player reply is queued or a
// player-directed LLM reply is in flight. Atomics and ChatQueuedReply
// metadata stay on PlayerbotAI; this file owns the predicates and the
// delay-reset / refresh / arm helpers.
class PlayerbotInteractionWake
{
public:
    static bool IsActive(PlayerbotAI const* ai);
    static bool ShouldForceUpdate(Player* player, PlayerbotAI* ai);

    static void OnUpdateAI(PlayerbotAI* ai);
    static void Refresh(PlayerbotAI* ai);

    static void OnQueuedPlayerDirected(PlayerbotAI* ai);
    static void SetFlight(PlayerbotAI* ai, bool playerDirected);
    static void Arm(PlayerbotAI* ai);
};
