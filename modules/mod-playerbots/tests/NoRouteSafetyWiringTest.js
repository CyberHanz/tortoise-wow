// NO_ROUTE_SAFETY_20261027 wiring: the NO_ROUTE_FIX start snap is only used when the straight
// bot -> mesh point spline leg is safe (height rule, then one LOS ray on the bot's map, then the
// path); rejected snaps keep M1/NO_ROUTE with a start_snap reason. Fails against plain NO_ROUTE_FIX.
// Run: node tests/NoRouteSafetyWiringTest.js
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
const S = "NO_ROUTE_SAFETY_20261027";
let node = "", hdr = "", mv = "";
try { node = pb("TravelNode.cpp"); } catch (e) {}
try { hdr = pb("NoRouteFix.h"); } catch (e) {}
try { mv = pb("strategy", "actions", "MovementActions.cpp"); } catch (e) {}
expect(hdr.includes(S) && node.includes(S), `${S} in NoRouteFix.h and TravelNode.cpp`);
expect(hdr.includes("NO_ROUTE_FIX_20261027") && node.includes("NO_ROUTE_FIX_20261027") && node.includes("NO_ROUTE_DIAG_20261027"), "NO_ROUTE_FIX / NO_ROUTE_DIAG markers kept");
const h = strip(hdr);
expect(/constexpr float kMaxSnapUp = 1\.8f;/.test(h) && /constexpr float kMaxSnapFall = 14\.5f;/.test(h), "limits: walkable climb up, harmless fall down");
expect(/constexpr float kSnapHeight = 50\.0f;/.test(h), "search column unchanged");

const full = strip(body(node, "TravelPath TravelNodeMap::getFullPath("));
const iSnapIf = full.indexOf("if (noRouteSnapApplies)");
expect(full.includes("noRouteSnapApplies = fallbackPlayer && ai::GenericBotFixApplies(fallbackPlayer)"), "snap uses the synthetic bot gate");
const iSpell = full.indexOf("if (endPos.isPathTo(beginPath,sPlayerbotAIConfig.spellDistance)");
const blk = full.slice(iSnapIf, iSpell);
const iAccept = blk.indexOf("no_route_fix::AcceptSnap(");
const iHeight = blk.indexOf("noRouteSnapOutcome = no_route_fix::ClassifySnapHeight(noRouteSnapDz);");
const iHeightIf = blk.indexOf("if (noRouteSnapOutcome == no_route_fix::SnapOutcome::Ok)");
const iLos = blk.search(/losMap->(is|Is)InLineOfSight\(startPos\.getX\(\), startPos\.getY\(\), startPos\.getZ\(\) \+ losLift,\s*snapped\.getX\(\), snapped\.getY\(\), snapped\.getZ\(\) \+ losLift/);
const iLosIf = blk.indexOf("if (losClear)\n                        snapPath = endPos.getPathFromPath({ startPos, snapped }, unit, 40);");
const iDecide = blk.search(/noRouteSnapOutcome = no_route_fix::DecideSnap\(noRouteSnapDz, losClear,\s*no_route_fix::SnapPathUsable\(snapPath\.size\(\)\)\);/);
const iUse = blk.search(/if \(noRouteSnapOutcome == no_route_fix::SnapOutcome::Ok\)\s*\{\s*beginPath = snapPath;\s*routeStart = snapped;\s*\}/);
expect(iAccept >= 0 && iHeight > iAccept && iHeightIf > iHeight, "height rule right after AcceptSnap, before anything else");
expect(iLos > iHeightIf && iLosIf > iLos && iDecide > iLosIf && iUse > iDecide, "order: height -> one LOS ray -> path only if LOS clear -> decision -> use");
expect((blk.match(/InLineOfSight\(/g) || []).length === 2 && /#if defined\(MANGOSBOT_TWO\) \|\| MAX_EXPANSION == 2/.test(node.slice(node.indexOf(S))), "exactly one LOS ray per build variant");
expect(/Map\* const losMap = fallbackPlayer->GetMap\(\);/.test(blk) && /bool const losClear = losMap &&/.test(blk), "LOS on the bot's own map, fail-safe without map");
expect(/getPathFromPath\(\{ startPos, snapped \}, unit, 40\)/.test(blk) && (blk.match(/getPathFromPath\(/g) || []).length === 1, "single snap path query, bot position kept first");
expect((blk.match(/beginPath = /g) || []).length === 1 && (blk.match(/routeStart = /g) || []).length === 1, "beginPath/routeStart only changed on Ok");
expect(!/noRouteSnapUsed|noRouteSnapTried/.test(full), "old used/tried flags replaced by the outcome");
expect(/no_route_fix::SnapOutcome noRouteSnapOutcome = no_route_fix::SnapOutcome::None;/.test(full) && /noRouteSnapOutcome = no_route_fix::SnapOutcome::Fail;/.test(blk), "none unless tried, fail until proven ok");
expect(/no_route_fix::FormatSnapOutcome\(snapText, sizeof\(snapText\), noRouteSnapOutcome, noRouteSnapDz\);/.test(full) && /start_snap=%s \(M1\)/.test(full), "diag start_snap reason on the NO_ROUTE line");
for (const t of ['"none"', '"fail"', '"reject_up_%+.1f"', '"reject_fall_%+.1f"', '"reject_los"', '"ok_%+.1f"'])
    expect(h.includes(t), `reason ${t}`);
// rejects keep M1 / NO_ROUTE: walkPath and getRoute untouched
expect(full.includes("ShouldUsePartialPath(fallbackApplies, sameMap") && full.includes("getRoute(routeStart, endPos, beginPath, endPath, unit, &safety)"), "M1 and graph share R2 context");
expect(/if \(noRouteSnapApplies\)\s*\{\s*no_route_fix::StartState state;\s*state\.organic = true;/.test(full), "Bot sessions: whole block still behind noRouteSnapApplies");
expect(/state\.onTransport = fallbackPlayer->GetTransport\(\) != nullptr;/.test(blk) && /IsTaxiFlying\(\)/.test(blk) && /IsInWater\(\)/.test(blk), "transport/taxi/water gate unchanged");
expect(!/Teleport|NearTeleport|Relocate|SetPosition/.test(blk) && !/\b\d{3,}\b/.test(blk.replace(/20261027/g, "")), "no teleport, no hardcoded ids/coordinates");
// the movement chain the rules protect is unchanged: bot inserted as vertex 0, one spline
expect(/mm\.MovePath\(/.test(mv) || /MovePath\(/.test(mv), "MovementActions still dispatches via MovePath (leg is a straight spline)");
const dispatch = strip(body(mv, "bool MovementAction::DispatchMovement("));
const iResolve = dispatch.indexOf("ResolveWalkZ(bot, p.x, p.y, p.z, &under)");
const iFinalSnap = dispatch.indexOf("!safeSnapLeg(path[1].getMapId(), pointPath[1])");
expect(iResolve >= 0 && iFinalSnap > iResolve && dispatch.indexOf("mm.MovePath(pointPath") > iFinalSnap,
    "resolved first spline leg checked before native MovePath");
expect(dispatch.indexOf("LiftUnderTerrainZ") < dispatch.indexOf("!safeSnapLeg(movePosition.getMapId()") &&
    dispatch.indexOf("!safeSnapLeg(movePosition.getMapId()") < dispatch.indexOf("mm.MovePoint("), "corrected direct leg checked before MovePoint");
expect(dispatch.includes("ClassifySnapHeight(delta.z)") && dispatch.includes("isInLineOfSight(from.x"), "final checks use resolved coordinates");
expect(full.includes("return markSnap(TravelPath(beginPath))") && full.includes("TravelPath partial = markSnap(TravelPath(beginPath))") &&
    full.includes("return markSnap(std::move(movePath))"), "snap provenance on direct, M1 and graph returns");
expect(mv.includes("!lastMove.lastPath.HasStartSnap()") && mv.includes("!movePath.RequiresNativeTravel()"),
    "an off-mesh entry cannot bypass validation via a cached route or travel teleport");
console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);
