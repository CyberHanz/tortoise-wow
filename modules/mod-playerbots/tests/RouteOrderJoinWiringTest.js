// ROUTE_ORDER_JOIN_20261121: source wiring of the route-order join and the
// ground MovePath no-spline failure. Run:
// node modules/mod-playerbots/tests/RouteOrderJoinWiringTest.js
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const root = path.join(__dirname, "../src/playerbot");
const read = name => fs.readFileSync(path.join(root, name), "utf8");
const rules = read("RouteOrderJoin.h");
const travel = read("TravelNode.cpp");
const move = read("strategy/actions/MovementActions.cpp");

const between = (text, start, end) => {
    const a = text.indexOf(start);
    assert.ok(a >= 0, "missing: " + start);
    const b = text.indexOf(end, a + start.length);
    assert.ok(b > a, "missing end: " + end);
    return text.slice(a, b);
};

assert.doesNotMatch(rules, /#include\s+"/);
assert.doesNotMatch(rules, /Teleport|NearTeleport|MovePoint\(/);
assert.match(rules, /kOnRoute = 5\.0f/);
assert.match(rules, /kChordSlack = 5\.0f/);
assert.match(rules, /inline bool GroundMovePathRequiresSpline/);
assert.match(rules, /inline bool ClipGapExceeds/);
assert.match(rules, /inline bool LongClimbIsTooSteep/);
assert.match(rules, /kPlayerClimbTan = 1\.27994163219f/);
assert.match(rules, /inline bool VerticalGroundLegIsNotProgress/);

const next = between(travel, "TravelPath::getNextPoint(", "bool TravelPath::UpcommingSpecialMovement(");
const land = between(next, "if (!onTransport)", "if (startP == fullPath.end())");
assert.match(land, /SelectLandStart/);
assert.doesNotMatch(land, /minDist/);
assert.match(next, /passedHorizontally/);
assert.match(next, /surfaceSwimRoute/);

const dispatch = between(move, "bool MovementAction::DispatchMovement(", "Unit* MovementAction::GetMover(");
const gate = between(dispatch, "ROUTE_ORDER_JOIN_20261121", "WaitForReach(launchedLength)");
assert.match(gate, /GroundMovePathRequiresSpline\(!pointDispatch/);
assert.match(gate, /IsTaxiFlying\(\)/);
assert.match(gate, /GetTransport\(\) != nullptr/);
assert.match(gate, /IsFlying\(\) \|\| bot->IsFreeFlying\(\)/);
assert.match(gate, /!splineRunning && \(groundPath \|\| startSnap \|\| partialWalk/);
assert.match(dispatch, /if \(path\.empty\(\)\)\s*return false;/);
assert.match(dispatch, /VerticalGroundLegIsNotProgress/);
const clip = between(travel, "void TravelPath::ClipPath(", "std::ostringstream TravelPath::print(");
assert.match(clip, /ClipGapExceeds/);
assert.match(clip, /LongClimbIsTooSteep/);
assert.doesNotMatch(clip, /sqDistance\(prevP->point\) > 125/);

console.log("RouteOrderJoin wiring passed.");
