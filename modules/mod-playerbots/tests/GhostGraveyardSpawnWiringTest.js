// Run with node modules/mod-playerbots/tests/GhostGraveyardSpawnWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const player = fs.readFileSync(path.join(__dirname, "..", "..", "..", "src", "game", "Objects", "Player.cpp"), "utf8");

const schedule = player.slice(
    player.indexOf("void Player::ScheduleRepopAtGraveyard()"),
    player.indexOf("void Player::RepopAtGraveyard()"));
const repop = player.slice(
    player.indexOf("void Player::RepopAtGraveyard()"),
    player.indexOf("void Player::JoinedChannel"));
const updateGate = player.slice(
    player.indexOf("if (m_repopAtGraveyardPending && !HasPendingMovementChange())"),
    player.indexOf("if (m_repopAtGraveyardPending && !HasPendingMovementChange())") + 180);

assert.match(schedule, /IsInWorld\(\) && GetSession\(\)->IsConnected\(\) && !Script_IsMachineDriven\(this\)/);
assert.match(schedule, /m_repopAtGraveyardPending = true;/);
assert.match(schedule, /RepopAtGraveyard\(\);/);

assert.match(updateGate, /m_repopAtGraveyardPending && !HasPendingMovementChange\(\)/);
assert.doesNotMatch(updateGate, /Script_IsMachineDriven/);

const dead = repop.slice(repop.indexOf("if (IsAlive())"));
assert.match(dead, /TeleportTo\(ClosestGrave->map_id, ClosestGrave->x, ClosestGrave->y, ClosestGrave->z, orientation, TeleOptions\);[\s\S]*Script_IsMachineDriven\(this\) && IsBeingTeleportedNear\(\) && !IsHasDelayedTeleport\(\)\)\s*ExecuteTeleportNear\(\);/);
assert.match(repop, /repopAtEntrance/);
assert.match(repop, /ResurrectPlayer\(1\.0f\);/);

console.log("PASS GHOST_GRAVEYARD_SPAWN_20261121 wiring");
