// GHOST_WATER_PATH_PROGRESS_20261120 wiring test. Run: node WaterPathProgressWiringTest.js
'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');

const bot = path.join(__dirname, '..', 'src', 'playerbot');
const read = (rel) => fs.readFileSync(path.join(bot, rel), 'utf8');
const node = read('TravelNode.cpp');
const move = read(path.join('strategy', 'actions', 'MovementActions.cpp'));
const header = read('WaterPathProgress.h');
const nodeH = read('TravelNode.h');

const between = (src, from, to) => {
    const a = src.indexOf(from);
    assert.ok(a >= 0, 'missing ' + from);
    const b = src.indexOf(to, a + from.length);
    assert.ok(b > a, 'missing ' + to);
    return src.slice(a, b);
};

assert.ok(!/#include\s+"(?!WaterPathProgress)/.test(header), 'WaterPathProgress.h stays free of game headers');
assert.ok(!/InColumn|ProgressDistance|VerticalOnlyLeg/.test(header + node + move), 'rejected first-version rules are gone');

// getNextPoint: the closest-point scan is the original 3D scan.
assert.ok(/#include "WaterPathProgress\.h"/.test(node), 'TravelNode.cpp includes the helper');
const next = between(node, 'TravelPath::getNextPoint(', 'bool TravelPath::UpcommingSpecialMovement(');
const scan = between(next, '//Get the closest point on the path to start from.', 'if (startP == fullPath.end())');
assert.ok(/float curDist = p->point\.distance\(startPos\);/.test(scan), 'closest point stays 3D');
assert.ok(!/water_path|surfaceSwimRoute/.test(scan), 'no water rule inside the scan');

// Surface swim route: same condition as MoveTo2's surface lift, evaluated
// lazily, and only for a mover known to be in water from cached state.
assert.ok(/getNextPoint\(WorldPosition startPos, float maxDist, bool onTransport, Unit const\* mover = nullptr\)/.test(nodeH), 'mover parameter, off by default');
assert.ok(/bool const swimmer = mover && \(mover->GetTypeId\(\) == TYPEID_PLAYER \? mover->IsInWater\(\) :\s*mover->m_movementInfo\.HasMovementFlag\(MOVEFLAG_SWIMMING\)\);/.test(next),
    'swimmer from the player environment flag or the unit swim flag');
assert.ok(/surfaceRoute = swimmer && !onTransport && dest\.getMapId\(\) == startPos\.getMapId\(\) && !dest\.isUnderWater\(\) \? 1 : 0;/.test(next),
    'destination query only after the cheap swimmer test');
assert.ok(!/startPos\.isInWater\(\)|startPos\.isUnderWater\(\)/.test(next), 'no WorldPosition water query for the start');
assert.ok(/getNextPoint\(mover, 0\.0f, false, mover\)/.test(node), 'ClipPath passes its mover');
assert.ok(/WorldPosition const& dest = fullPath\.back\(\)\.point;/.test(next), 'destination is the route end');
assert.ok(/return p\.isWalkable\(\) && p\.point\.getMapId\(\) == startPos\.getMapId\(\) && p\.point\.getZ\(\) < startPos\.getZ\(\);/.test(next),
    'only walkable points below the swimmer');
// Every water rule checks the cheap geometry before the water lookup.
for (const m of next.matchAll(/surfaceSwimRoute\(\)/g)) {
    const before = next.slice(Math.max(0, m.index - 400), m.index);
    if (/auto surfaceSwimRoute/.test(before.slice(-40))) continue;
    assert.ok(/&&\s*$/.test(before), 'surfaceSwimRoute() is the last operand');
}
assert.ok(/while \(passedHorizontally\(startP\)\)\s*\+\+startP;/.test(next), 'advance in route order only');
assert.ok(/water_path::StandsAbove\(/.test(next) && /moveDist = 0\.0f;/.test(next), 'standing above = standing on');
assert.ok(/shouldMoveToNextPoint\(startPos, fullPath\.begin\(\), fullPath\.end\(\), p, moveDist, maxDist\)/.test(next),
    'existing advance loop (special nodes) unchanged');
assert.ok(/!\(project > 0\.0f && project < 1\.0f\) && below\(\*startP\) && below\(\*nextP\)/.test(next) &&
    /water_path::Project2D\(/.test(next), '2D projection only as fallback for points below');

// DispatchMovement: only a rise straight above a swimmer at the surface fails.
const dispatch = between(move, 'bool MovementAction::DispatchMovement(', 'Unit* MovementAction::GetMover(');
const guard = dispatch.indexOf('water_path::SurfaceRiseOnlyLeg(');
assert.ok(guard > 0, 'DispatchMovement uses SurfaceRiseOnlyLeg');
assert.ok(guard < dispatch.indexOf('if (pointDispatch)\n    {\n        if (mm.GetCurrentMovementGeneratorType() == POINT_MOTION_TYPE)'),
    'guard runs before the same-point short-circuit');
assert.ok(guard < dispatch.indexOf('float const pathEndDistance = path.back().distance(curPos);'),
    'guard runs before the at-destination short-circuit');
const block = dispatch.slice(dispatch.indexOf('GHOST_WATER_PATH_PROGRESS_20261120'), guard + 260);
assert.ok(/short-circuits below, which would also answer success\.\s*if \(movePath\.IsSurfaceLifted\(\)\)\s*\{/.test(block), 'guard only for legs MoveTo2 lifted');
assert.ok(/!bot->IsFlying\(\) && !bot->IsFreeFlying\(\) && !bot->GetTransport\(\)/.test(block), 'no flying or passengers');
assert.ok(/swimming && !startSnap && !splineRunning && !path\.empty\(\) && requestEnd/.test(block), 'only swimmers without a running spline or snap leg');
assert.ok(/legMinRise = std::min\(legMinRise, p\.getZ\(\) - live\.getZ\(\)\);/.test(block), 'rise measured per leg point');
assert.ok(/&& !sServerFacade\.IsUnderwater\(bot\)\)\s*return false;/.test(block), 'only at the surface, checked last');

// MoveTo2 still lifts only for a destination that is not under water, and a
// declined dispatch is still recorded as a path failure.
const mt2 = between(move, 'bool MovementAction::MoveTo2(', 'bool MovementAction::MoveTo(uint32 mapId');
assert.ok(/movePath\.getFront\(\)\.getMapId\(\) == endPos\.getMapId\(\) && !endPos\.isUnderWater\(\)/.test(mt2), 'surface lift condition unchanged');
const lift = between(mt2, 'uint32 td31WaterAdj = 0;', 'if (!react)');
assert.ok(/if \(!p\.point\.setAtWaterSurface\(\)\)\s*allLifted = false;/.test(lift) && /else\s*allLifted = false;/.test(lift) &&
    /if \(allLifted\)\s*movePath\.MarkSurfaceLifted\(\);/.test(lift), 'path marked only when every point was lifted');
assert.ok(/surfaceLifted = false; \}/.test(nodeH) && /bool IsSurfaceLifted\(\) const \{ return surfaceLifted; \}/.test(nodeH), 'flag reset by clear()');
assert.ok(/if \(!drtDispatched\)[\s\S]*?failedPathRetryUntil = nowMs \+ sPlayerbotAIConfig\.pathFailureRetryMs;/.test(mt2),
    'MoveTo2 failure record unchanged');

console.log('PASS WaterPathProgressWiringTest');
