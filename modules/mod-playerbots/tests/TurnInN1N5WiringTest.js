// Source wiring test for the hand-in round (N1..N5, 20261025).
// Run: node tests/TurnInN1N5WiringTest.js
// Pure rules: tests/TurnInN1N5Test.cpp. This checks the hooks, that every new
// behaviour is gated to organic TESTBOTs, that nothing per tick was added and
// that no quest/NPC/location ids or teleports were hardcoded.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) { if (text[i] === "{") depth++; else if (text[i] === "}") depth--; i++; }
    return text.slice(start, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");

const reliable = pb("TurnInReliable.h");
const sub = pb("strategy", "actions", "RpgSubActions.cpp"), subH = pb("strategy", "actions", "RpgSubActions.h");
const strat = pb("strategy", "generic", "RpgStrategy.cpp");
const rec = pb("QuestTravelRecovery.h"), mgr = pb("TravelMgr.cpp"), mgrH = pb("TravelMgr.h");
const choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");
const routes = pb("GossipTaxiRoutes.h"), node = pb("TravelNode.cpp");
const move = pb("strategy", "actions", "MovementActions.cpp");
const ret = pb("QuestReturnPolicy.h");

// ---- markers
for (const [m, files] of [
    ["TURNIN_RELIABLE_N1_20261025", [reliable, sub, subH, strat]],
    ["TURNIN_BACKOFF_N2_20261025", [rec, mgr, mgrH, choose]],
    ["ISLAND_EXIT_TAXI_N3_20261025", [routes, node, move]],
    ["STALE_TURNIN_LEVEL_N4_20261025", [ret, choose]],
    ["AREA_LEVEL_N5_20261025", [mgr]],
]) expect(files.every((f) => f.includes(m)), "marker " + m);

// ---- earlier rounds still present
for (const m of ["TRAVEL_GRAPH_FALLBACK_M1_20261025", "QUEST_ACCEPT_LEVEL_M3_20261025", "MINE_ROUTE_M5_20261025",
    "GOBLIN_GOSSIP_TAXI_20261022", "QUEST_RPG_FOCUS_R6_20261024"])
    expect([node, mgr, choose, subH, ret, routes].some((f) => f.includes(m)), "kept " + m);

// ---- N1
const organicFn = body(sub, "bool ai::IsOrganicRpgBot(");
expect(/IsOrganicCreateBotAccount/.test(organicFn) && /HasRealPlayerMaster/.test(organicFn), "N1 organic gate excludes real masters");
const after = body(sub, "void RpgHelper::AfterExecute(");
expect(/urand\(0, 100\) < goToDifferentTargetChance/.test(after), "N1 cancel roll itself unchanged");
expect(/organic && HasValidTurnIn\(\)/.test(after), "N1 hand-in lookup only for organic bots (roll)");
const cancel = body(sub, "bool RpgCancelAction::Execute(");
expect(/organic && rpg->HasValidTurnIn\(\)/.test(cancel) && /AllowIgnoreOnCancel/.test(cancel), "N1 ignore skipped only for organic valid hand-in");
const end = body(sub, "void RpgEndQuestAction::OnQuestAction(");
expect(/NextFailures/.test(end) && /if \(!IsOrganicRpgBot\(ai\)\)\s*return;/.test(end), "N1 end quest counter organic only");
expect(/if \(doAction\) rpg->setQuestDelay\(\); DoDelay\(\); OnQuestAction\(doAction\);/.test(body(subH, "class RpgStartQuestAction")), "N1 counter hook after the R6 quest delay");
expect(/name == "rpg end quest" && IsOrganicRpgBot\(ai\)/.test(strat), "N1 multiplier: organic check after the name compare");
expect(!/Travel(Apply|Move)/.test(strat), "N1 RpgStrategy has no travel hooks");

// ---- N2
const miss = body(mgr, "void TravelTarget::NoteTakerMiss(");
expect(/IsOrganicOwnTrip\(\)/.test(miss) && /QuestTaker/.test(miss) && /QUEST_STATUS_COMPLETE/.test(miss), "N2 miss: organic own taker trip, quest complete");
expect(/TakerMissSettings\(\)/.test(miss) && /organicQuestDiag/.test(miss), "N2 back-off settings + diag log");
expect(/oldTarget->NoteTakerMiss\(newTarget->GetDestination\(\)\)/.test(body(choose, "void ChooseTravelTargetAction::setNewTarget(")), "N2 hook once per target change");
expect(/organicChoice && !heldObjective && objectiveStillShort/.test(choose) && /PreferObjectiveOverTaker\(organicChoice/.test(choose), "N2 objective preference organic only");
expect(/takerMisses\.IsSuppressed/.test(mgr) && /takerMisses\.AnySuppressed/.test(mgr), "N2 suppression read in both lookups");

// ---- N3
const gen = body(node, "uint32 TravelNodeMap::generateGossipTaxiNodes(");
expect(/GossipTaxiNodeSurfaceZ\(pos\)/.test(gen) && /runtimeNodes\.push_back/.test(gen), "N3 runtime node snapped to the surface");
// SPARKWATER_WALK_N3B_20261025: the N3 runtime walk-link loop is replaced by stored paths + endpoint diagnostics.
expect(!/buildPath\(|removeLinkTo/.test(strip(gen)) && /EndpointWalkProblem/.test(gen), "N3B no runtime walk-link pathfinding, endpoints checked");
expect(!/setHasToSave|hasToSave\(true/.test(strip(gen)), "N3 nodes not saved to the DB");
const resolve = body(move, "TravelPath MovementAction::ResolveMovePath(");
expect(resolve.includes("ai->IsRealPlayer()") && resolve.includes("IsLastPathOnBotLayer(lastMove.lastPath, startPosition)"), "N3 bot swimming lastPath goes through the layer check");
// GossipTaxiRoutes.h holds the reviewed GOBLIN_GOSSIP_TAXI route table (ids by design); only the N3 part is checked.
const routesN3 = routes.slice(routes.indexOf("ISLAND_EXIT_TAXI_N3_20261025"));
const added = strip(reliable + routesN3 + ret + body(sub, "bool ai::IsOrganicRpgBot(") + miss + gen + resolve);
expect(!/TeleportTo|NearTeleport/.test(added), "no teleports");

// ---- N4
expect(/quest_return::OverdueTurnIn\(bot->GetLevel\(\), questTemplate->GetQuestLevel\(\)\)/.test(choose) && /organicTurnIn && quest_return::OverdueTurnIn/.test(choose), "N4 overdue rule in the organic turn-in branch");
expect(/inline bool StaleTurnIn/.test(ret), "N4 M5 StaleTurnIn kept");

// ---- N5: safety checks untouched
expect(/ObjectiveQuestLevelAllowed\(GetQuestTemplate\(\)->GetQuestLevel\(\), info\.GetLevel\(\)\)/.test(mgr) && /ObjectiveCreatureLevelAllowed\(cInfo->MaxLevel, info\.GetLevel\(\)\)/.test(mgr), "N5 level safety checks unchanged");

// ---- no ids
expect(!/\b(41169|41185|41072|61663|61665|61666|5536|1833|1853|117|322|486)\b/.test(added + strip(body(choose, "bool ChooseTravelTargetAction::SetBestTarget("))), "no hardcoded quest/npc/node/zone ids");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);
