#pragma once

#include <cmath>

// GHOST_WATER_PATH_PROGRESS_20261120
//
// MoveTo2 lifts underwater path points to the water surface, but only when the
// move's destination is not under water itself. On such a surface swim route
// the stored route (lastPath) keeps the navmesh points, which in a lake lie on
// the bed below the swimmer. Progress along it was measured in 3D only, so a
// swimmer exactly above a route vertex never "reached" it, and where the route
// continued steeply downward it never projected onto the next segment either.
// The leg collapsed to that vertex, MoveTo2 lifted it straight above the bot
// and DispatchMovement launched a rise-only move and reported success forever
// (Lordamere Lake ghosts walking to the Sepulcher spirit healer).
//
// The rules below only extend the route-order join (RouteOrderJoin.h): they
// advance that index in order and never skip special nodes or points that are
// not below the swimmer. Routes to an underwater destination keep their real
// heights and are not affected.
//
// Pure functions, no game types: shared by TravelPath::getNextPoint,
// MovementAction::DispatchMovement and standalone regression tests.
namespace ai
{
    namespace water_path
    {
        // Horizontal tolerance for "standing above this route point". A spline
        // ends exactly on its last point; this only absorbs float noise.
        constexpr float ReachedXY = 0.5f;

        // The swimmer is horizontally on a route point that lies below it.
        inline bool StandsAbove(float dx, float dy, float dz)
        {
            return dz < 0.0f && dx * dx + dy * dy <= ReachedXY * ReachedXY;
        }

        // Horizontal projection of the bot (b) on segment a->c. Same contract
        // as WorldPosition::projectOnSegment, z ignored.
        inline float Project2D(float bx, float by, float ax, float ay, float cx, float cy)
        {
            float const dx = cx - ax, dy = cy - ay;
            float const lenSq = dx * dx + dy * dy;
            if (lenSq == 0.0f)
                return 0.0f;
            return ((bx - ax) * dx + (by - ay) * dy) / lenSq;
        }

        // Dispatch, only for a leg MoveTo2 lifted onto the water surface: a
        // swimmer at the surface (in water, not under water) cannot rise any
        // further without moving horizontally, so such a leg ending straight
        // above it while the request is still horizontally away moves nothing.
        // Unlifted legs (native ascents, also just below the surface), rising
        // from depth, diving and any leg with horizontal length are real moves.
        inline bool SurfaceRiseOnlyLeg(bool atSurface, float legEndXY, float legMinRise, float requestXY, float recalcDistance)
        {
            return atSurface && legEndXY < recalcDistance && legMinRise > 0.0f && requestXY >= recalcDistance;
        }
    }
}
