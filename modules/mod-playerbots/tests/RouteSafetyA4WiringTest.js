const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const repo = path.resolve(__dirname, "../../..");
const read = (file) => fs.readFileSync(path.join(repo, file), "utf8").replaceAll("\r","");
const bot = (file) => read("modules/mod-playerbots/src/playerbot/" + file);
function ordered(source, ...tokens) {
    let i = -1;
    for (const token of tokens) {
        const next = source.indexOf(token, i + 1);
        assert.ok(next > i, token);
        i = next;
    }
}
const nodes = bot("TravelNode.cpp");
const travel = bot("TravelMgr.cpp");
const move = bot("strategy/actions/MovementActions.cpp");
const recovery = bot("strategy/values/DeadValues.cpp");
const group = read("src/game/Group/Group.cpp");
const player = read("src/game/Objects/Player.cpp");
ordered(travel, "routeSafety = TravelNodeMap::travelRouteSafetyContext(player)", "GetKnownTaxiMask()",
    "safeReachable(center, routeSafety, info.GetKnownTaxi(), info.GetMoney())", "hasReachableNodeNear");
ordered(nodes, "KnowsTaxiNode(known, path->from)", "KnowsTaxiNode(known, path->to)", "GetTaxiPath(path->from");
ordered(nodes.slice(nodes.indexOf("auto traverse =")), "RouteTaxiFare", "fare > money - spent",
    "traverse(false)", "traverse(true)", "CanAffordRoundTrip");
ordered(move, "option.m_gOptionId == GOSSIP_ACTION_INFO_DEF", "HandleGossipSelectOptionOpcode(select)",
    "bool const graphTaxi", "if (!graphTaxi &&", "ActivateTaxiPathTo({tEntry->from, tEntry->to}");
console.log("PASS owner taxi snapshot, known endpoints, return fare and native activation");

assert.ok(!nodes.includes("group->GetMemberSlots()"));
ordered(group, "void Group::PublishRouteRoster()", "std::atomic_store(&m_routeRoster->current",
    "m_memberSlots.clear();\n    PublishRouteRoster();", "m_memberSlots.erase(slot);", "PublishRouteRoster();");
assert.ok(player.includes("std::atomic_store(&m_routeRosterSource"));
assert.ok(recovery.includes("bot->GetRouteRoster()"));
assert.ok(recovery.includes("recoveryRouteSafetyContext(bot).active"));
assert.ok(!recovery.includes("IsOrganicCreateBotAccount"));
assert.ok(bot("PlayerbotAI.cpp").includes("deathLoop.enabled && UsesConsistentDeathRecovery(this)"));
console.log("PASS roster publications and autonomous recovery scope");

ordered(move, "bool const reusePartial =", "if (reusePartial ||", "GetPartialWalkProgress().Allow",
    "DispatchMovement(std::move(movePath)");
ordered(move, "start = bot->movespline->ComputePosition()", "Movement::FindSplineTransport(*bot, transportGuid)",
    "CalculatePassengerPosition(start.x", "AllowsWalk(bot->GetMapId()");
const choose = bot("strategy/actions/ChooseTravelTargetAction.cpp");
ordered(choose, "char const* rejected = GetDeathLoopRejectReason", "std::stable_sort(alternatives",
    "FirstUsablePoint(alternatives", "eligible(point) && !GetDeathLoopRejectReason");
console.log("PASS M1 reuse, world-space spline safety and ranked spawn continuation");
