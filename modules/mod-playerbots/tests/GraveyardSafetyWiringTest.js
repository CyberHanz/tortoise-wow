// Run with node modules/mod-playerbots/tests/GraveyardSafetyWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const repository = path.resolve(__dirname, "../../..");
const read = file => fs.readFileSync(path.join(repository, file), "utf8");
const bots = file => read("modules/mod-playerbots/src/playerbot/" + file);

const mgr = read("src/game/ObjectMgr.cpp");
const npc = read("src/game/Handlers/NPCHandler.cpp");
const native = npc.slice(npc.indexOf("void WorldSession::SendSpiritResurrect()"),
    npc.indexOf("void WorldSession::HandleBinderActivateOpcode("));
const values = bots("strategy/values/DeadValues.cpp");
const actions = bots("strategy/actions/ReviveFromCorpseAction.cpp");
const healer = actions.slice(actions.indexOf("bool SpiritHealerAction::Execute"),
    actions.indexOf("bool SpiritHealerAction::isUseful"));
const danger = bots("RouteSafety.h");
const targets = bots("strategy/values/PossibleTargetsValue.cpp");
const state = bots("DeathLoopGuard.h");

// Missing corpse or matching graves leave the player in place. A different
// grave, including a missing ghost grave, uses the native corpse grave.
assert.match(mgr, /ObjectMgr::GetSpiritResurrectionDestination[\s\S]*?return corpseGrave && corpseGrave != GetClosestGraveYard\(x, y, z, mapId, team\) \? corpseGrave : nullptr;/);
assert.match(native, /ResurrectPlayer\(0.5f, true\)[\s\S]*DurabilityLossAll\(0.25f, true\)[\s\S]*GetClosestGraveYard\([\s\S]*SpawnCorpseBones\(\)[\s\S]*GetSpiritResurrectionDestination\(corpseGrave,[\s\S]*TeleportTo\(destination->map_id[\s\S]*else[\s\S]*UpdateObjectVisibility\(\)/);
assert.match(values, /GetSpiritResurrectionDestination\(corpseGrave,[\s\S]*return dest \? WorldPosition\(dest\) : interaction;/);
assert.match(danger, /includeMobs && WalkLevel\(team, map, x, y\) > level \+ cfg.mobMargin[\s\S]*IsTrapGuardLevel\(GuardWithin/);
assert.match(values, /IsUnsafeHealerLanding\(bot, GetSpiritHealerLanding\(bot, corpseGrave, WorldPosition\(grave\)\)\)/);
assert.match(values, /NearestSafeGraveyard[\s\S]*data.team != bot->GetTeam\(\)[\s\S]*HasSpiritHealerNear[\s\S]*IsTrapGraveyard/);
assert.match(actions, /GetSpiritHealerLanding\(bot, corpseGrave, interaction\);\s*if \(IsUnsafeHealerLanding\(bot, landing\)\)[\s\S]*IsSafeReclaimPosition\(bot, context, &landing\)/);
assert.match(targets, /HasResurrectionAggroAt[\s\S]*landing.getMapId\(\) != player->GetMapId\(\)[\s\S]*Cell::VisitAllObjects\(landing.getX\(\), landing.getY\(\), player->GetMap\(\), searcher, range, true\)/);
assert.match(healer, /if \(consistentRecovery && nearestSpiritHealer\)\s*\{\s*safeActivation = IsSafeSpiritHealerActivation[\s\S]*if \(!\*safeActivation\)[\s\S]*?nearestSpiritHealer = nullptr;/);
assert.match(healer, /if \(consistentRecovery && !safeActivation.value_or\(false\)\)\s*return healerFailed\(true\);[\s\S]*HandleSpiritHealerActivateOpcode/);
assert.match(healer, /if \(!grave \|\| unsafeAnchor\)\s*return healerFailed\(unsafeAnchor \|\| safeActivation == false\);[\s\S]*if \(MoveTo\(grave/);
assert.doesNotMatch(healer, /\bTeleportTo\(|\bResurrectPlayer\(/);
assert.match(healer, /!recovery->CanRetryHealer\(time\(nullptr\)\)[\s\S]*NoteHealerFailure\(time\(nullptr\), unsafeLanding\);\s*if \(recovery->IsCorpseFallbackExhausted\(\)\)\s*recovery->ObserveCorpseRetry\(CanResumeCorpseRun/);
assert.match(actions, /static bool CanResumeCorpseRun[\s\S]*corpse->GetInstanceId\(\) != bot->GetInstanceId\(\)[\s\S]*IsWithinDistInMap\(bot, CORPSE_RECLAIM_RADIUS, true\) && IsSafeReclaimPosition\(bot, context\)[\s\S]*body.getPathStepFrom\(WorldPosition\(bot\), bot, true\)[\s\S]*path.size\(\) >= 2 && body.isPathTo\(path, 2.0f\) &&\s*IsSafeReclaimPosition\(bot, context, &path.back\(\)\)/);
assert.match(state, /void ObserveCorpseRetry\(bool ready\)\s*\{\s*\(void\)ready;\s*\}/);
assert.doesNotMatch(state, /StartCorpseFallback\(\)/);
assert.match(read("modules/mod-playerbots/tests/GraveyardSafetyTest.cpp"), /using namespace ai::route_safety;/);
console.log("PASS GRAVEYARD_SAFETY_FIX_20261115 wiring");
