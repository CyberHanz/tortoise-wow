#pragma once

// HEARTHSTONE_ROUTE_CUT_FIX_20261119: pure rule for
// TravelPath::UpcommingSpecialMovement (TravelNode.cpp).
//
// A teleport-spell route leg (hearthstone 8690, mage teleports) is stored by
// TravelNodeRoute::buildPath as two NODE_TELEPORT points with the spell as
// entry: T0 = departure, T1 = arrival. MovementAction::HandleSpecialMovement
// casts only when the point AFTER the path front is a NODE_TELEPORT point
// with an entry (front = T0, next = T1).
//
// getNextPoint stops ON T0 when the bot is within reach of it
// (shouldMoveToNextPoint: TELEPORT -> TELEPORT, same entry) and also when
// the route starts at the bot (getFullPath hearthstone branch: no walkable
// point before T0). The old cut then went to nextP = T1: front T1, next = a
// walk point on the arrival map, so no branch of HandleSpecialMovement
// matched, it returned false without casting and without clearing lastPath,
// and every MoveTo2 replanned or reused the same route. Only a bot that was
// still further than reactDistance from T0 (startP = a walk point, nextP =
// T0) got front T0 / next T1 and could cast.
//
// Rule: when startP itself is the departure point of the same teleport leg,
// keep startP as the front; otherwise keep nextP (unchanged behaviour).

#include <cstdint>

namespace teleport_path_cut
{
    enum class Cut
    {
        Start, // keep startP as the path front
        Next   // keep nextP as the path front (old behaviour)
    };

    // Called only when nextP is a NODE_TELEPORT point.
    inline Cut ForTeleport(bool startIsTeleport, std::uint32_t startEntry, std::uint32_t nextEntry)
    {
        return (startIsTeleport && startEntry == nextEntry) ? Cut::Start : Cut::Next;
    }
}
