// Run with node modules/mod-playerbots/tests/SpiritHealerApproachWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const root = path.join(__dirname, "../src/playerbot/strategy/actions");
const read = file => fs.readFileSync(path.join(root, file), "utf8");
const actions = read("ReviveFromCorpseAction.cpp");
const moves = read("MovementActions.cpp");
const healer = actions.slice(actions.indexOf("bool SpiritHealerAction::Execute"),
    actions.indexOf("bool SpiritHealerAction::isUseful"));
const localMoveNear = moves.slice(moves.indexOf("// SPIRIT_HEALER_APPROACH_FIX_20261115"),
    moves.indexOf("bool MovementAction::FlyDirect"));

assert.match(healer, /CanInteractWithNPC\(candidate, UNIT_NPC_FLAG_SPIRITHEALER, &failure\)[\s\S]*nearestSpiritHealer = candidate;[\s\S]*npc_out_of_range_or_map/);
assert.match(healer, /std::array<ApproachCandidate, 2>/);
assert.match(healer, /IsSafeSpiritHealerActivation\(bot, context, corpseGrave\)[\s\S]*GetNPCIfCanInteractWith\([\s\S]*HandleSpiritHealerActivateOpcode[\s\S]*for \(ApproachCandidate const& entry : approaches\)/);
assert.match(healer, /m_healerApproach.CanApproach\(guid, now\)/);
// The existing corpse/healer latch records accepted walks inside this branch.
assert.match(healer, /m_healerApproach.Continue\([^\n]*\)\)\s*\{\s*noteHealerWalk\(\);\s*return true;\s*\}\s*m_healerApproach.Reject\(tracked, retryAt\);[\s\S]*for \(ApproachCandidate const& entry : approaches\)/);
assert.match(healer, /IsWithinDist3d\(contact.getX\(\), contact.getY\(\), contact.getZ\(\),\s*INTERACTION_DISTANCE \+ bot->GetObjectBoundingRadius\(\)\)[\s\S]*IsUnsafeHealerLanding\(bot, GetSpiritHealerLanding\(bot, corpseGrave, contact\)\)/);
assert.match(healer, /if \(healerAtAnchorVisible\)\s*return healerFailed/);
assert.match(localMoveNear, /for \(float offset : \{0.0f, M_PI_F \/ 2.0f, -M_PI_F \/ 2.0f\}\)[\s\S]*GetNearPoint[\s\S]*point.sqDistance\(previous\)[\s\S]*getPathStepFrom\(start, pathfinder, bot, true\)/);
assert.match(localMoveNear, /path.size\(\) < 2 \|\| !point.isPathTo\(path, 1.0f\)[\s\S]*start.distance\(path.back\(\)\) >= localRange \|\| !acceptContact\(path.back\(\)\)[\s\S]*MoveTo\(path.back\(\)\)/);
assert.doesNotMatch(localMoveNear, /TeleportTo|ResurrectPlayer/);
console.log("PASS SPIRIT_HEALER_APPROACH_FIX_20261115 wiring");
