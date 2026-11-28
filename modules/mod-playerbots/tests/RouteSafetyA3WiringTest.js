// ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A3
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const read = (name) => fs.readFileSync(path.join(__dirname, "../src/playerbot", name), "utf8").replaceAll("\r", "");
const node = read("TravelNode.cpp");
const movement = read("strategy/actions/MovementActions.cpp");

function section(source, start, end) {
    const from = source.indexOf(start);
    const to = source.indexOf(end, from + start.length);
    assert.ok(from >= 0 && to > from, start);
    return source.slice(from, to);
}
function ordered(source, ...tokens) {
    let index = -1;
    for (const token of tokens) {
        const next = source.indexOf(token, index + 1);
        assert.ok(next > index, token);
        index = next;
    }
}

const policy = section(node, "Context TravelNodeMap::travelRouteSafetyContext", "bool TravelNodeMap::walkAllowed");
assert.ok(!policy.includes("IsOrganicCreateBotAccount"));
ordered(policy, "ai->IsRealPlayer()", "Instanceable()", "InBattleGround()", "HasRealPlayerMaster()",
    "HashMapHolder<Player>::ReadGuard", "leaderAi->IsRealPlayer()", "roster->members", "ctx.active = true");
assert.ok(node.includes("isGossipTaxiNode(node) || isOrganicOnlyNode(node)"));
assert.ok(node.includes("RouteTaxiFare"));
assert.ok(read("strategy/values/DeadValues.cpp").includes("recoveryRouteSafetyContext(bot).active"));
assert.ok(read("strategy/actions/ReviveFromCorpseAction.cpp").includes("IsSafeSpiritHealerActivation"));
assert.ok(read("TravelMgr.cpp").includes("routeSafety = TravelNodeMap::travelRouteSafetyContext(player)"));
console.log("PASS autonomous R2 scope, group ownership, private nodes and legacy consumers");

const graph = section(node, "TravelNodeRoute TravelNodeMap::getRoute(WorldPosition", "TravelPath TravelNodeMap::getFullPath");
ordered(graph, "getRoute(startNode, endNode, unit, safety", "!walkAllowed(endPath, safety)",
    "hasPath && walkAllowed(newStartPath, safety)", "startPath = std::move(newStartPath)");
ordered(graph, "getRoute(botNode, endNode, bot, safety", "!walkAllowed(endPath, safety)", "startPath.clear()");
const full = section(node, "TravelPath TravelNodeMap::getFullPath", "bool TravelNodeMap::cropUselessNode");
ordered(full, "&& walkAllowed(beginPath, safety)", "return markSnap(TravelPath(beginPath))",
    "getRoute(routeStart, endPos, beginPath, endPath, unit, &safety)", "route.isEmpty()",
    "ShouldUsePartialPath(fallbackApplies, sameMap", "!walkAllowed(beginPath, safety)",
    "partial.MarkPartialWalk(");
assert.ok(!full.includes("IsOrganicCreateBotAccount") && !full.includes("ProgressCache"));
console.log("PASS direct route, graph connectors, hearthstone connector and M1 checks");

const dispatch = section(movement, "bool MovementAction::DispatchMovement", "Unit* MovementAction::GetMover");
ordered(dispatch, "safeSnapLeg(movePosition", "!walkAllowed(2,", "mm.MovePoint(");
ordered(dispatch, "GeneratePathAvoidingHazards(path)", "ResolveWalkZ(bot, p.x, p.y, p.z",
    "safeSnapLeg(path[1]", "!walkAllowed(pointPath.size()", "mm.MovePath(");
const move = section(movement, "bool MovementAction::MoveTo2(", "bool MovementAction::MoveTo(uint32");
ordered(move, "!playerDirectedMovement", "travelRouteSafetyContext(bot)", "ResolvePartialFallbackPath",
    "(safety.active || endPos.getMapId()", "movePath.makeShortCut", "movePath.ClipPath",
    "!safety.active && !movePath.RequiresNativeTravel()", "if (movePath.IsPartialWalk())", "DispatchMovement(std::move(movePath)");
assert.ok(read("strategy/actions/GoAction.cpp").includes("SetPlayerTravelOrder(requester->GetSession() && ai->IsRealPlayer(requester))"));
assert.ok(read("strategy/actions/MoveToTravelTargetAction.cpp").includes("playerDirectedMovement = target->IsPlayerTravelOrder()"));
console.log("PASS local fallback, shortcut, corrected dispatch, M1 native movement and player orders");
