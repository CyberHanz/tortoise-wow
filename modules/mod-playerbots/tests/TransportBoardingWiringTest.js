const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const read = (name) => fs.readFileSync(path.join(__dirname, "../src/playerbot", name), "utf8");
const position = read("WorldPosition.cpp");
const movement = read("strategy/actions/MovementActions.cpp");

function section(source, start, end) {
    const from = source.indexOf(start);
    const to = source.indexOf(end, from + start.length);
    assert.ok(from >= 0 && to > from, start);
    return source.slice(from, to);
}

function ordered(source, ...tokens) {
    let offset = 0;
    for (const token of tokens) {
        const index = source.indexOf(token, offset);
        assert.ok(index >= offset, token);
        offset = index + token.length;
    }
}

const nav = section(position, "DeckReject RandomNavMeshDeckPoint(", "void LogTransportPlacement(");
ordered(nav, "setIncludeFlags(NAV_GROUND)", "setExcludeFlags(NAV_STEEP_SLOPES)", "acquireRead()",
    "findRandomPoint(", "findDistanceToWall(", "dtStatusDetail(status, DT_OUT_OF_NODES)",
    "relaxedMargin - nav.erosion", "fullNavClearance = wallDist >= needed",
    "floorOffset - 1.0f", "CalculatePassengerPosition(");
assert.equal(nav.match(/findDistanceToWall\(/g).length, 1);

const placement = section(position, "DeckReject CheckDeckPlacement(", "struct TransportNavMesh");
ordered(placement, "offsets[8]", "probe.SetOnTransport(", "probe.getZ()", "probe.isOnTransport(",
    "CheckUsableDeckFloor(pos, margin, stats)", "CheckOpenDeckClearance(pos, margin)");

const search = section(position, "uint32 radius, Player* botForPath", "WorldPosition::getGridPairs(");
ordered(search, "kRelaxedRadius = 1.0f", "kMaxDeckAttempts = 100", "kMaxDeckAttempts> relaxedCandidates",
    "botForPath ? TransportNavMesh() : GetTransportNavMesh(transport)",
    "pos.SetOnTransport(", "mesaElevatorGeometryFix || pos.isOnTransport(transport)",
    "tries < kMaxDeckAttempts", "RandomNavMeshDeckPoint(nav, transport, fullMargin, kRelaxedRadius,",
    "relaxedCandidates[relaxedCount++] = {pos, false}", "checkCenter(pos)",
    "CheckDeckPlacement(pos, transPos, transport, fullMargin,", '"full"', "return pos;",
    "relaxedCandidates[relaxedCount++] = {pos, true}", "pos.getPathStepFrom(botForPath, botForPath, false)",
    "i < relaxedCount", "!candidate.centerChecked && !checkCenter(candidate.pos)",
    "CheckDeckPlacement(candidate.pos, transPos, transport, kRelaxedRadius,", '"relaxed"', "return candidate.pos;",
    '"none"', "return WorldPosition();", "botForPath->SetTransport(oldTrans)");
assert.equal(search.match(/RandomNavMeshDeckPoint\(/g).length, 1);
assert.match(search, /if \(!fullNavClearance\)\s*\{\s*relaxedCandidates\[relaxedCount\+\+\] = \{pos, false\};\s*continue;/);
assert.ok(!search.includes("190549"));

const board = section(movement, "bool MovementAction::MoveOnTransport(", "namespace");
ordered(board, "!transport->IsInWorld()", "transport->FindMap() != bot->FindMap()", "auto isAttached",
    "bot->GetTransport() == transport", "transport->GetPassengers().count(bot)", "GetTransportGuid() == transport->GetObjectGuid()");
ordered(board, "if (doTeleport && botTrans == transport)", "return isAttached();",
    "if (doTeleport && transport->GetPassengers().count(bot))", "return false;",
    "RandomPointOnTrans(", "if (!transPos)", "return false;",
    "PlayerRelocation(", "ClearTransportData()", "transport->AddPassenger(bot, true)",
    "if (!isAttached())", "return false;", '"BoardTransport"', "bot->SendHeartBeat()");
ordered(board, "if (path.empty())", "getPathStepFrom(botPos, bot)", "transport->AddPassenger(bot, true)",
    "if (!isAttached())", "return false;", "if (botTrans != transport)", '"BoardTransport"');
assert.equal(board.match(/"BoardTransport"/g).length, 2);

const use = section(movement, "bool MovementAction::UseTransport(", "// A route link");
ordered(use, "*liftBoardingFailedAtDock = false;", "auto isElevatorTransport",
    "info && info->type == GAMEOBJECT_TYPE_TRANSPORT", "MoveOffTransport(", "RequestElevatorUpdate(",
    "if (!positionIsCurrent)", "return false;",
    "if (transport && dockPosition.mapid == bot->GetMapId() && dockDistanceSq(transport) < INTERACTION_DISTANCE * INTERACTION_DISTANCE)",
    "bool const boarded = MoveOnTransport(ai, transport, doTeleport) && bot->GetTransport() == transport;",
    "*liftBoardingFailedAtDock = !boarded && isElevatorTransport(transport);", "return boarded;");
assert.equal(use.match(/\*liftBoardingFailedAtDock = !boarded/g).length, 1);

const special = section(movement, "bool MovementAction::HandleSpecialMovement(", "bool MovementAction::");
const approach = section(special, "if (nextPoint.type == PathNodeType::NODE_TRANSPORT)",
    "if (currentPoint.type == PathNodeType::NODE_TRANSPORT)");
ordered(approach, "usedTransport && bot->GetTransport()", "RecordTransportLeg(", "WaitForReach(1000.0f)");
assert.ok(!approach.includes("TeleportTo("));

const atStop = section(special, "if (currentPoint.type == PathNodeType::NODE_TRANSPORT)",
    "if (nextPoint.type == PathNodeType::NODE_FLIGHTPATH");
ordered(atStop, "&liftBoardingFailedAtDock", "if (!bot->GetTransport())",
    "if (usedTransport || liftBoardingFailedAtDock)",
    "return bot->TeleportTo(nextPoint.point.getMapId()", "else if (usedTransport)", "RecordTransportLeg(",
    "WaitForReach(1000.0f)", "return true;");
assert.equal(atStop.match(/TeleportTo\(/g).length, 1, "boats and zeppelins wait on boarding failure");
assert.ok(!atStop.includes('"BoardTransport"'), "lift/tram fallback is not boarding");

console.log("PASS deck safety, attachment, lift/tram fallback and boat/zeppelin retry wiring");
