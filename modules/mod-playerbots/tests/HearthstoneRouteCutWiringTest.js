// HEARTHSTONE_ROUTE_CUT_FIX_20261119: wiring of the teleport leg cut.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const repo = path.resolve(__dirname, "../../..");
const read = (file) => fs.readFileSync(path.join(repo, file), "utf8").replaceAll("\r", "");
const bot = (file) => read("modules/mod-playerbots/src/playerbot/" + file);

function ordered(source, ...tokens) {
    let previous = -1;
    for (const token of tokens) {
        const offset = source.indexOf(token, previous + 1);
        assert.ok(offset > previous, token);
        previous = offset;
    }
}

const planner = bot("TravelNode.cpp");
const movement = bot("strategy/actions/MovementActions.cpp");
const header = bot("TeleportPathCut.h");

// Rule header.
ordered(header, "HEARTHSTONE_ROUTE_CUT_FIX_20261119", "namespace teleport_path_cut",
    "inline Cut ForTeleport(bool startIsTeleport, std::uint32_t startEntry, std::uint32_t nextEntry)",
    "(startIsTeleport && startEntry == nextEntry) ? Cut::Start : Cut::Next");

// Planner: include and the cut in UpcommingSpecialMovement.
assert.ok(planner.includes('#include "TeleportPathCut.h"  // HEARTHSTONE_ROUTE_CUT_FIX_20261119'));
const special = planner.slice(planner.indexOf("bool TravelPath::UpcommingSpecialMovement"),
    planner.indexOf("void TravelPath::ClipPath"));
ordered(special, "auto startP = getNextPoint(startPos, maxDist, onTransport);",
    "nextP = std::next(nextP);",
    "if (nextP->type == PathNodeType::NODE_TELEPORT)",
    "teleport_path_cut::ForTeleport(startP->type == PathNodeType::NODE_TELEPORT,",
    "startP->entry, nextP->entry) == teleport_path_cut::Cut::Start;",
    "cutTo(keepStart ? *startP : *nextP, false);", "return true;");
assert.ok(!special.includes("cutTo(*nextP, false);"), "old teleport cut removed");

// Leg shape the rule relies on: two NODE_TELEPORT points with the spell.
ordered(planner, "nodePath->getPathType() == TravelNodePathType::teleportSpell",
    "travelPath.addPoint(*prevNode->getPosition(), PathNodeType::NODE_TELEPORT, nodePath->getPathObject());",
    "travelPath.addPoint(*node->getPosition(), PathNodeType::NODE_TELEPORT, nodePath->getPathObject());");
ordered(planner, "p->type == PathNodeType::NODE_TELEPORT && nextP->type == PathNodeType::NODE_TELEPORT && p->entry == nextP->entry",
    "return false; //Use the teleport");

// Consumer: front = departure, next = arrival is what casts.
const handle = movement.slice(movement.indexOf("bool MovementAction::HandleSpecialMovement"));
ordered(handle, "PathNodePoint currentPoint = path.getPath().front();",
    "nextPoint = *std::next(path.getPath().begin());",
    "if (nextPoint.type == PathNodeType::NODE_TELEPORT && nextPoint.entry)",
    "if (nextPoint.entry == 8690) // Hearthstone",
    'ai->DoSpecificAction("hearthstone", Event("move action"), true)');
ordered(movement.slice(movement.indexOf("bool MovementAction::MoveTo2")),
    "bool specialMovement = movePath.UpcommingSpecialMovement(startPos, sPlayerbotAIConfig.reactDistance,bot->GetTransport());",
    "bool const special = HandleSpecialMovement(movePath);", "return special;");

// Architecture test registered.
const arch = read("tests/architecture/CMakeLists.txt");
ordered(arch, "add_executable(HearthstoneRouteCutTest HearthstoneRouteCutTest.cpp)",
    "add_test(NAME HearthstoneRouteCutTest COMMAND HearthstoneRouteCutTest)");

console.log("HearthstoneRouteCutWiringTest OK");
