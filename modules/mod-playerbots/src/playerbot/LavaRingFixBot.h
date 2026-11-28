#pragma once

// LAVA_RING_FIX_20261028 (LavaRingFix.h): bot-facing helper.
// UpdateAllowedPositionZ for a bot; for an organic TESTBOT a resolved height
// below the ground under the point (a liquid level below the floor) is
// raised to that ground. Other bots and players: exactly
// Player::UpdateAllowedPositionZ. Defined in MovementActions.cpp.

class Player;

namespace ai
{
    // UNDERGROUND_MOVEMENT_FIX_20261101: result of the under-terrain check.
    enum class UnderTerrain { No, Lifted, Uncorrectable };

    // under: optional, UNDERGROUND_MOVEMENT_FIX_20261101 result for (x, y, z).
    void ResolveWalkZ(Player* bot, float x, float y, float& z, UnderTerrain* under = nullptr);

    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115: scope of the generic movement /
    // hazard / underground fixes. Every bot driven by PlayerbotAI (TESTBOT,
    // RNDBOT, pinned bots, bots of real players); never a real player's own
    // character (PlayerbotAI::IsRealPlayer). No account-type classification.
    bool GenericBotFixApplies(Player* bot);

    // UNDERGROUND_MOVEMENT_FIX_20261101: was organic TESTBOTs only (same gate
    // as the lava ring fix). ALL_BOTS_GENERIC_FIX_SCOPE_20261115: now
    // GenericBotFixApplies; the WMO / liquid / depth rules of
    // LiftUnderTerrainZ are unchanged.
    bool UndergroundFixApplies(Player* bot);

    // UNDERGROUND_MOVEMENT_FIX_20261101: a point more than 1 yd below the raw
    // terrain (.map, no vmaps) on a continent, with no WMO (cave, tunnel,
    // building) under it and not in liquid, is raised to the surface at the
    // same x/y (Lifted). Deeper than 20 yd: Uncorrectable, z unchanged.
    // Anything else (or not a TESTBOT / on a transport): No, z unchanged.
    UnderTerrain LiftUnderTerrainZ(Player* bot, float x, float y, float& z);
}
