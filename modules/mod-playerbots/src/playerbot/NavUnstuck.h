#pragma once

// NAV_UNSTUCK_20261015
// Rescues random bots that stand on a navmesh island: a piece of walkable
// navmesh that is not connected to anything around it (e.g. the Stormwind
// canal ledge below the gate). From such a spot every MoveTo fails forever.
//
// Flow (all O(1) per AI update until a bot looks stuck):
//   1. suspicion: a streak of failed MoveTo calls while the bot stays within
//      30 yd, or no 30 yd of progress for 5 minutes;
//   2. proof: a bounded walk over the navmesh from the bot's polygon. Only an
//      exhausted search that never got further than 150 yd is an island;
//   3. rescue: nearest validated TravelNode, NearTeleportTo, nothing else
//      (no homebind change, no Reset, travel target kept);
//   4. verification 90 s later.
// Global limits: AiPlayerbot.NavUnstuck.MaxPerMinute rescues per minute,
// a fixed probe budget per minute. With DryRun = 1 the rescue is only logged.

#include <cstdint>

class PlayerbotAI;

// Per bot, only touched from that bot's own AI update thread.
struct NavUnstuckState
{
    // MoveTo failure streak and where it started.
    uint32_t failStreak = 0;
    uint32_t failStartMs = 0;
    uint32_t failMap = 0;
    float failX = 0.f, failY = 0.f, failZ = 0.f;

    // Slow progress check for bots that no longer try to move.
    bool progressSet = false;
    uint32_t progressMs = 0;
    uint32_t progressMap = 0;
    float progressX = 0.f, progressY = 0.f, progressZ = 0.f;

    // Earliest time of the next island probe for this bot.
    uint32_t nextProbeMs = 0;

    // Last four rescue times (per-bot caps).
    uint32_t rescueMs[4] = { 0, 0, 0, 0 };
    uint8_t rescueCount = 0;

    // Pending verification of the last rescue.
    uint32_t verifyAtMs = 0;
    uint32_t landMap = 0;
    float landX = 0.f, landY = 0.f, landZ = 0.f;
    uint32_t movesOkSinceRescue = 0;

    // UNDERGROUND_MOVEMENT_FIX_20261101: vertical lift of a bot standing under
    // the terrain: first time seen there, and earliest time of the next lift.
    uint32_t undergroundSinceMs = 0;
    uint32_t undergroundNextMs = 0;
};

namespace NavUnstuck
{
    // Result of every MovementAction::MoveTo(map, x, y, z, ...) call.
    void NoteMove(PlayerbotAI* ai, bool moved);
    // Once per PlayerbotAI::UpdateAIInternal.
    void Update(PlayerbotAI* ai);

    // LOW_ACTIVITY_FIX_20261104: which own-position probe allows the existing
    // rescue. Island: as before (either signal). NoPoly (the bot stands off the
    // navmesh, every route from there fails with NO_ROUTE): only with the
    // MoveTo failure streak, never for a bot that is merely standing still.
    inline bool ProbeAllowsRescue(bool island, bool noPoly, bool failSuspect)
    {
        return island || (noPoly && failSuspect);
    }

    // NAV_ISLAND_STEP_20261123: a proven island whose edge touches connected
    // navmesh (e.g. a sliver polygon on a cart, or a flat cart top reached
    // only over steep polygons) is left for the nearest connected polygon
    // within a few yards, before the travel-node search. Same rescue, caps
    // and budget as the node rescue; never farther than these limits.
    float const NEAR_STEP_MAX_XY = 3.0f;
    float const NEAR_STEP_MAX_DZ = 3.0f;   // step up
    // NAV_ISLAND_DROP_20261123: step down from a raised island (object or
    // structure top 3-5 yd above the ground next to it, Barrens 2026-11-23).
    float const NEAR_STEP_MAX_DROP = 6.0f;
    // was 8; the bot's own island polygons come first in the sorted list
    unsigned const NEAR_STEP_MAX_CHECKED = 12;

    inline bool NearStepAccepted(float dist2d, float dz, bool connected)
    {
        return connected && dist2d == dist2d && dz == dz && dist2d <= NEAR_STEP_MAX_XY &&
            dz <= NEAR_STEP_MAX_DZ && dz >= -NEAR_STEP_MAX_DROP;
    }

    // NAV_UNSTUCK_THROUGHPUT_20261123: a rescue that found no destination
    // teleported nobody, so it does not use up a slot of the per-minute
    // rescue (teleport) limit.
    inline bool RescueSlotSpent(bool destinationFound)
    {
        return destinationFound;
    }
}
