// NO_ROUTE_FIX_20261027 wiring: getFullPath snaps an off-mesh start onto the navmesh for
// eligible bot sessions, after the navmesh path made no step. Run: node tests/NoRouteFixWiringTest.js
const fs = require("fs");
const path = require("path");
const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");
let failed = 0;
function expect(c, n) { console.log((c ? "PASS " : "FAIL ") + n); if (!c) failed++; }
function body(text, sig) {
    const s = text.indexOf(sig); if (s < 0) return "";
    let i = text.indexOf("{", s) + 1, d = 1;
    while (i < text.length && d > 0) { if (text[i] === "{") d++; else if (text[i] === "}") d--; i++; }
    return text.slice(s, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");
const M = "NO_ROUTE_FIX_20261027", D = "NO_ROUTE_DIAG_20261027";
let node = "", hdr = "";
try { node = pb("TravelNode.cpp"); } catch (e) {}
try { hdr = pb("NoRouteFix.h"); } catch (e) {}
expect(hdr.includes(M), `${M} in NoRouteFix.h`);
expect(node.includes(M) && /#include "NoRouteFix\.h"/.test(node), `${M} in TravelNode.cpp and header included`);
expect(node.includes(D), `${D} marks the diag field`);

const full = strip(body(node, "TravelPath TravelNodeMap::getFullPath("));
const iBegin = full.indexOf("beginPath = endPos.getPathFromPath({ startPos }, unit, 40);");
const iOrg = full.indexOf("bool const noRouteSnapApplies");
const iSnapIf = full.indexOf("if (noRouteSnapApplies)");
const iTry = full.indexOf("no_route_fix::ShouldTrySnap(state)");
expect(full.includes("noRouteSnapApplies = fallbackPlayer && ai::GenericBotFixApplies(fallbackPlayer)"), "snap uses the synthetic bot gate");
const iSpell = full.indexOf("if (endPos.isPathTo(beginPath,sPlayerbotAIConfig.spellDistance)");
const iLock = full.indexOf("std::shared_lock<std::shared_timed_mutex> nodeMapLock");
expect(iBegin >= 0 && iOrg > iBegin, "original navmesh path first, unchanged call");
expect(iSnapIf > iOrg && iTry > iSnapIf && iSpell > iTry && iLock > iSpell, "snap: bot-session gate, before the spell-distance return and the node lock");
expect(/state\.beginPathSize = beginPath\.size\(\);/.test(full), "snap only decided on the result already computed");
expect(/state\.onTransport = fallbackPlayer->GetTransport\(\) != nullptr;/.test(full) && /IsTaxiFlying\(\)/.test(full) && /IsInWater\(\)/.test(full), "transport/taxi/water excluded");
expect(/ClosestCorrectPoint\(no_route_fix::kSnapRange, no_route_fix::kSnapHeight, fallbackPlayer->GetInstanceId\(\)\)/.test(full), "existing ClosestCorrectPoint, policy constants");
expect(/getPathFromPath\(\{ startPos, snapped \}, unit, 40\)/.test(full) && /SnapPathUsable\(snapPath\.size\(\)\)/.test(full), "path keeps the bot position first, one extra path only on success check");
expect(full.includes("getRoute(routeStart, endPos, beginPath, endPath, unit, &safety)") && /WorldPosition routeStart = startPos;/.test(full), "node route from routeStart (== startPos unless snapped)");
expect((full.match(/routeStart = /g) || []).length === 2, "routeStart only set to startPos or the snapped point");
expect(full.includes("ShouldUsePartialPath(fallbackApplies, sameMap") && full.includes("partial.MarkPartialWalk("), "M1 uses the eligible navmesh prefix");
expect(/start_snap=%s \(M1\)/.test(full), "diag field on the NO_ROUTE line");
const snapBlock = full.slice(iSnapIf, iSpell);
expect(!/Teleport|NearTeleport|Relocate|SetPosition/.test(snapBlock), "no teleport/relocation");
expect(!/getNodes|getNearestNode|for \(auto/.test(snapBlock), "no node/graph scan");
expect(!/\b\d{3,}\b/.test(snapBlock.replace(/20261027/g, "")), "no hardcoded ids/coordinates in the snap block");
expect(!/\b\d{3,}\.\d/.test(strip(hdr)), "no coordinates in the policy header");
expect(/if \(noRouteSnapApplies\)\s*\{\s*no_route_fix::StartState state;\s*state\.organic = true;/.test(full), "whole snap block behind noRouteSnapApplies");
console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);
