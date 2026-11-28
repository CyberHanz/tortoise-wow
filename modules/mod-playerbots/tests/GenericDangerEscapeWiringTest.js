// Run with node modules/mod-playerbots/tests/GenericDangerEscapeWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const root = path.join(__dirname, "../src/playerbot");
const read = file => fs.readFileSync(path.join(root, file), "utf8");
const action = file => read("strategy/actions/" + file);

const routes = read("TravelNode.cpp");
assert.match(routes, /ctx.escapeOnly = !bot->GetTransport\(\) && !bot->IsTaxiFlying\(\) && !bot->IsFlying\(\) &&\s*sTravelMgr.GetRouteDangerGrid\(\).StartsInDanger/);
assert.match(routes, /bool TravelNodeMap::linkAllowed[\s\S]*grid.AllowsWalk[\s\S]*danger.peakMob\[ctx.team\]/);
assert.match(routes, /linkAllowed\(currentNode->dataNode, linkNode, link.second, safety\)/);
assert.match(routes, /linkAllowed\(reverse \? next : node, reverse \? node : next, path, policy\)/);
assert.match(routes, /auto const forward = traverse\(false\);\s*if \(escaping\)[\s\S]*return result;[\s\S]*traverse\(true\)/);
// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: the escape destination rule
// (same map, not in danger) moved into a shared helper used by search and adoption.
assert.match(read("TravelMgr.cpp"), /routeSafety.escapeOnly = escaping;[\s\S]*if \(escaping\)[\s\S]*group_travel_guard::EscapeDestinationAllowed\(routeDangerGrid, routeSafety,[\s\S]*AllowsWalk/);
assert.match(read("GroupTravelLevelGuard.h"), /inline bool EscapeDestinationAllowed\([^)]*\)\s*\{\s*return map == centerMap && !grid.StartsInDanger\(map, x, y, ctx, cfg\);/);

const movement = action("MovementActions.cpp");
const emergency = movement.slice(movement.indexOf("bool MovementAction::TryDangerEscape"),
    movement.indexOf("bool MovementAction::MoveTo2"));
assert.match(emergency, /!safety.active \|\| bot->IsInCombat\(\)[\s\S]*StartsInDanger[\s\S]*retry->Set\(now \+ 10\)[\s\S]*getPathStepFrom[\s\S]*walkAllowed[\s\S]*DispatchMovement[\s\S]*StartsInDanger\(home.getMapId\(\)[\s\S]*GetItemByEntry\(6948\)[\s\S]*DoSpecificAction\("hearthstone", Event\("danger escape"\), true\)/);
assert.doesNotMatch(emergency, /\bTeleportTo\(|\bResurrectPlayer\(/);
assert.match(movement, /if \(Spell const\* cast = bot->GetCurrentSpell\(CURRENT_GENERIC_SPELL\)\)[\s\S]*Id == 8690[\s\S]*return true;[\s\S]*UpdateMovementState\(\)/);
assert.match(action("UseItemAction.cpp"), /event.getSource\(\) == "danger escape"[\s\S]*GetItemByEntry\(6948\)[\s\S]*"spell ready", 8690[\s\S]*CMSG_USE_ITEM[\s\S]*HandleUseItemOpcode\(packet\)[\s\S]*GetCurrentSpell\(CURRENT_GENERIC_SPELL\)/);
assert.match(action("ReviveFromCorpseAction.cpp"), /if \(canEscalate && IsUnsafeHealerLanding\(bot, corpsePos\)\)[\s\S]*GetSpiritHealerCorpseGrave[\s\S]*IsUnsafeHealerLanding\(bot, WorldPosition\(grave\)\)[\s\S]*CommitSpiritHealer\(\)/);
assert.match(action("DebugAction.cpp"), /disableActivityPriorities \?\s*"activity priorities disabled" : "real player master"/);
assert.match(action("ChooseTravelTargetAction.cpp"), /if \(boundedTurnIn && turnInBackoff\)\s*return false;[\s\S]*PublishQuestGameObjectAvailability[\s\S]*if \(boundedTurnIn && ownTakerFetches.empty\(\)\)[\s\S]*NoteTurnInSearchFailed\(\)/);

const unstuckHeader = action("UnstuckAction.h");
const unstuck = action("UnstuckAction.cpp");
const recovery = unstuck.slice(unstuck.indexOf("UnstuckAction::DangerEscapeResult UnstuckAction::TryStuckDangerEscape()"));
assert.match(unstuckHeader, /class UnstuckAction : public ai::MovementAction/);
assert.match(unstuckHeader, /bool isPossible\(\) override \{ return Action::isPossible\(\); \}/);
assert.match(unstuckHeader, /bool isUseful\(\) override \{ return Action::isUseful\(\); \}/);
assert.match(unstuck, /moveStuck = source\.find\("move stuck"\)[\s\S]*moveLongStuck = source\.find\("move long stuck"\)[\s\S]*if \(moveStuck \|\| moveLongStuck\)\s*\{\s*switch \(TryStuckDangerEscape\(\)\)/);
assert.match(unstuck, /case DangerEscapeResult::Deferred:\s*return false;\s*case DangerEscapeResult::InProgress:\s*return true;\s*case DangerEscapeResult::Failed:\s*return ai->DoSpecificAction\("reset", event, true\);\s*case DangerEscapeResult::NotApplicable:\s*break;/);
assert.ok(unstuck.indexOf("switch (TryStuckDangerEscape())") < unstuck.indexOf("UsesNativeMovementOnly(bot)"));
assert.match(recovery, /BOT_STATE_COMBAT\) \|\| bot->IsInCombat\(\)[\s\S]*TravelNodeMap::travelRouteSafetyContext\(bot\)[\s\S]*!safety\.active[\s\S]*!safety\.escapeOnly/);
assert.match(recovery, /IsPlayerTravelOrder\(\) \|\|\s*\(target->IsActive\(\) && destination && !dynamic_cast<NullTravelDestination const\*>\(destination\)\)/);
assert.match(recovery, /target->GetStatus\(\) == TravelStatus::TRAVEL_STATUS_PREPARE \|\|\s*IsTravelSearchPending\(\*AI_VALUE\(FutureDestinations\*, "future travel destinations"\)\)\)\s*return DangerEscapeResult::Deferred;[\s\S]*TravelNodeMap::travelRouteSafetyContext/);
assert.doesNotMatch(recovery, /wait_for|SetStatus|SetNullTravelTarget|UsesNativeMovementOnly|IsOrganic|IsRandomBot|GetAccountId|Raven Hill/);
assert.match(recovery, /AllowActivity\(TRAVEL_ACTIVITY\)[\s\S]*ai->CanMove\(\)[\s\S]*MovementAction::isUseful\(\)[\s\S]*"can move around"[\s\S]*IsLeashedFollower[\s\S]*loot->IsPendingActive\(\)[\s\S]*\.IsLootPossible\(bot\)[\s\S]*TryDangerEscape\(safety,/);
assert.match(recovery, /if \(!TryDangerEscape\(safety, AI_VALUE\(LastMovement&, "last movement"\), true\)\)\s*return DangerEscapeResult::Failed;/);
assert.match(recovery, /dangerEscapeSplineId && bot->movespline && bot->movespline->Initialized\(\) &&\s*!bot->movespline->Finalized\(\) && bot->movespline->GetId\(\) == \*dangerEscapeSplineId\)\s*return DangerEscapeResult::InProgress;/);
assert.match(recovery, /GetCurrentSpell\(CURRENT_GENERIC_SPELL\)\)\s*if \(cast->m_spellInfo->Id == 8690\)\s*return DangerEscapeResult::InProgress;\s*if \(!safety\.escapeOnly\)/);
assert.match(recovery, /dangerEscapeSplineId = bot->movespline->GetId\(\);\s*return DangerEscapeResult::InProgress;/);
assert.doesNotMatch(recovery, /DoSpecificAction|TeleportTo\(|ResurrectPlayer\(|\b(?:for|while)\s*\(/);
assert.match(emergency, /bot->IsMoving\(\) \|\| !bot->IsSelfMover\(\) \|\|\s*!LifecycleIsGroundMove\(bot\) \|\| bot->GetTransport\(\) \|\| bot->IsTaxiFlying\(\) \|\|\s*bot->IsBeingTeleported\(\) \|\| bot->IsNonMeleeSpellCasted\(false\)/);
assert.match(emergency, /if \(now < retry->Get\(\)\)\s*return false;\s*retry->Set\(now \+ 10\);[\s\S]*getPathStepFrom/);
assert.equal((emergency.match(/getPathStepFrom\(/g) || []).length, 1);
assert.match(emergency, /CanFreeMoveValue::CanFreeMoveTo\(ai, goal\)[\s\S]*getPathStepFrom[\s\S]*DispatchMovement\([\s\S]*Initialized\(\) && !bot->movespline->Finalized\(\) &&\s*bot->movespline->GetId\(\) != previousSplineId\)/);
assert.match(emergency, /CanFreeMoveValue::CanFreeMoveTo\(ai, home\)[\s\S]*DoSpecificAction\("hearthstone", Event\("danger escape"\), true\)[\s\S]*if \(!cast \|\| cast->m_spellInfo->Id != 8690\)\s*return false;\s*SetDuration\(ai->GetSpellCastDuration\(cast\)\);\s*return true;/);

console.log("PASS GENERIC_DANGER_ESCAPE_FIX_20261115 wiring");
