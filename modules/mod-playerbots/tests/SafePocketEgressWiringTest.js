// SAFE_POCKET_EGRESS_FIX_20261118: wiring of the one-way pocket egress in
// TravelNodeMap::safeReachable (incl. _P1). Read-only source checks.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const repo = path.resolve(__dirname, "../../..");
const bot = (file) => fs.readFileSync(path.join(repo, "modules/mod-playerbots/src/playerbot", file), "utf8").replaceAll("\r", "");
function ordered(source, ...tokens) {
    let i = -1;
    for (const token of tokens) {
        const next = source.indexOf(token, i + 1);
        assert.ok(next > i, token);
        i = next;
    }
}
const nodes = bot("TravelNode.cpp");
const safety = bot("RouteSafety.h");
const body = nodes.slice(nodes.indexOf("TravelNodeMap::safeReachable("), nodes.indexOf("void TravelNodeMap::noteRouteSafety("));
assert.ok(body.length > 0);
// _P1: fare and unknown taxi still return before the danger check, the
// danger refusal itself is unchanged, and only the third pass accepts a
// danger-refused hop entering the round-trip area.
ordered(body, "bool dangerReturn = false;", "relaxInto = nullptr;", "auto traverse =", "teleportSpell",
    "RouteTaxiFare", "return;", "if (fare > money - spent)", "return;",
    "if (!linkAllowed(reverse ? next : node, reverse ? node : next, path, policy))",
    "path->getPathType() != TravelNodePathType::walk", "if (reverse && hop && !relaxInto)", "dangerReturn = true;",
    "route_safety::LiftsReturnObligation(", "route_safety::LinkRefusal::Danger, hop, relaxInto->count(node) != 0", "return;");
assert.ok(!body.includes("fare > money - spent ||"), "fare check split, not merged with danger");
assert.ok(!body.includes("LinkRefusal::Fare"), "a fare refusal is never relaxed");
assert.ok(!body.includes("hopAccepted") && !body.includes("OneWayPocketEgress"), "hop-presence rule removed");
// Escape stays first and unchanged; the unchanged round trip comes before
// the danger-only third pass, which keeps budget and danger filters.
ordered(body, "auto const forward = traverse(false);", "if (escaping)", "return result;",
    "auto const backward = traverse(true);", "CanAffordRoundTrip(money, fare, back->second)", "result.insert(node);",
    "if (dangerReturn && result.size() < forward.size())", "relaxInto = &roundTrip;", "auto const relaxed = traverse(true);",
    "relaxInto = nullptr;", "!roundTrip.count(node)", "route_safety::CanAffordRoundTrip(money, fare, back->second)",
    "!grid.StartsInDanger(node->getMapId()", "return result;");
ordered(safety, "SAFE_POCKET_EGRESS_FIX_20261118_P1", "enum class LinkRefusal : uint8_t { None, Fare, Danger };",
    "inline bool LiftsReturnObligation(LinkRefusal refusal, bool hop, bool entersRoundTripArea)",
    "return refusal == LinkRefusal::Danger && hop && entersRoundTripArea;");
assert.ok(!safety.includes("OneWayPocketEgress"));
// Regression model covers both _P1 counterexamples.
const test = fs.readFileSync(path.join(repo, "tests/architecture/SafePocketEgressTest.cpp"), "utf8");
ordered(test, "counterexample A", "local.hop(2, 8, Safe());", "local.hop(8, 2, Safe());", "CHECK(r.count(6) && r.count(7));",
    "counterexample B", "flightPocket(unknownBack, 10, false);", "flightPocket(poorBack, 10, true);",
    "flightPocket(dearBack, 500, true);", "CHECK(!r.count(2) && !r.count(4));");
// No place, map or name special case.
assert.ok(!/Grom|Booty|12452|12407/.test(body));
console.log("PASS SAFE_POCKET_EGRESS_FIX_20261118_P1 wiring");
