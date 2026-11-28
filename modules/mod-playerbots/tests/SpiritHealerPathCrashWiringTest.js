// Run with node modules/mod-playerbots/tests/SpiritHealerPathCrashWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const root = path.join(__dirname, "../src/playerbot");
const suffix = process.argv.includes("--before") ? ".bak-20261115-spirit-healer-path-crash" : "";
const read = file => fs.readFileSync(path.join(root, file + suffix), "utf8");
const worldHeader = read("WorldPosition.h");
const world = read("WorldPosition.cpp");
const movement = read("strategy/actions/MovementActions.cpp");
const contact = movement.slice(movement.indexOf("// SPIRIT_HEALER_APPROACH_FIX_20261115"),
    movement.indexOf("bool MovementAction::FlyDirect"));
const step = world.slice(world.indexOf("//A single pathfinding attempt"),
    world.indexOf("bool WorldPosition::isPathTo"));
const series = world.slice(world.indexOf("WorldPosition::getPathFromPath("),
    world.indexOf("WorldPosition::ClosestCorrectPoint("));

assert.match(contact, /PathFinder pathfinder\(bot\);[\s\S]*for \(float offset[^\n]*\n[\s\S]*point.getPathStepFrom\(start, pathfinder, bot, true\)/);
assert.match(worldHeader, /getPathStepFrom\(const WorldPosition& startPos, PathFinder& pathfinder,/);
assert.doesNotMatch(worldHeader, /getPathStepFrom\([^\n]*unique_ptr/);
assert.match(step, /PathFinder& pathfinder,[\s\S]*pathfinder.calculate\(start.getVector3\(\), end.getVector3\(\), false\)/);
assert.doesNotMatch(step, /pathfinder->/);
assert.match(step, /PathFinder pathfinder\(bot\);\s*return getPathStepFrom\(startPos, pathfinder, bot, forceNormalPath\);/);
assert.match(series, /if \(bot && instanceId == bot->GetInstanceId\(\)\)\s*pathfinder = std::make_unique<PathFinder>\(bot\);\s*else\s*pathfinder = std::make_unique<PathFinder>\(getMapId\(\), instanceId\);[\s\S]*getPathStepFrom\(currentPos, \*pathfinder, bot\)/);
assert.match(world, /ComputePathToRandomPoint[\s\S]*PathFinder pathfinder\(bot\);\s*pathfinder.setAreaCost\(NAV_AREA_WATER, 10.0f\);[\s\S]*getPathStepFrom\(start, pathfinder, bot\)/);
console.log("PASS SPIRIT_HEALER_PATH_CRASH_FIX_20261115 wiring");
