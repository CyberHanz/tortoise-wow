#pragma once

// PORTAL_ZONE_START_20261127
//
// Deeprun Tram portals: AreaTrigger 2166 (map 369 -> map 0) and 2175 (map 0 ->
// map 369). Their travel nodes sit at trigger z - 4 (generateAreaTriggerNodes)
// and the navmesh has a seam on the portal plane, so a bot standing on the
// floor beside the portal, inside the trigger zone, can reach no start node:
// node 393 lies on an isolated layer 4 yd under the walk floor, node 387
// 2.25 yd above the floor over a separate mesh piece. getRoute found no start
// connection and returned no route (lastPath empty, Retry n/10).
//
// TravelNodeMap::getRoute uses this only after every normal start/end pair
// failed. A bot that stands inside the zone of one of these two triggers may
// start at that portal node, but only when the portal leads away from the
// bot's map to the destination's map. The route's first step must be that
// portal; getRoute checks that. The path is then { bot, portal entry, portal
// exit, ... } and the existing UpcommingSpecialMovement / HandleSpecialMovement
// / WithinAreaTrigger handling uses the portal (same 0.5 zone test). No
// teleport of its own, no change to pathfinding, height limits or costs.

#include <cstdint>

namespace ai
{
    namespace portal_zone_start
    {
        // Nodes searched around the bot. The 2166 zone (box, +3.5 yd) reaches
        // about 24 yd from its node at z - 4, the 2175 zone (r 13.5) 17.5 yd.
        constexpr float kNodeRange = 30.0f;

        inline bool IsDeeprunPortalTrigger(uint32_t triggerId)
        {
            return triggerId == 2166 || triggerId == 2175;
        }

        // botInZone: IsPointInAreaTriggerZone(trigger, bot, 0.5f).
        // portalTargetMap: map of the node the area-trigger link leads to.
        inline bool Applies(uint32_t triggerId, bool botInZone, uint32_t botMap, uint32_t nodeMap,
            uint32_t portalTargetMap, uint32_t destinationMap)
        {
            return IsDeeprunPortalTrigger(triggerId) && botInZone && botMap == nodeMap &&
                portalTargetMap != botMap && portalTargetMap == destinationMap;
        }
    }
}
