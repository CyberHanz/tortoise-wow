// DROP_GUARD_20261028 wiring: the common dispatcher judges eligible bots'
// ground spline legs after UpdateAllowedPositionZ. A leg that falls
// more than the harmless 14.5 yd, or a point the height resolution lowered that far, is not
// launched (return false -> MoveTo2 records the path failure). Water landings are exempt,
// magma/slime are not. Real players, transport, taxi, flying and swimming are excluded.
// A rejected dispatch can retry through native danger escape and the same dispatcher.
// Run: node tests/DropGuardWiringTest.js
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
const M = "DROP_GUARD_20261028";
let hdr = "", mv = "", diag = "", nr = "", node = "";
try { hdr = pb("DropGuard.h"); } catch (e) {}
try { mv = pb("strategy", "actions", "MovementActions.cpp"); } catch (e) {}
try { diag = pb("OrganicQuestDiag.h"); } catch (e) {}
try { nr = pb("NoRouteFix.h"); } catch (e) {}
try { node = pb("TravelNode.cpp"); } catch (e) {}

expect(hdr.includes(M) && mv.includes(M) && diag.includes(M), `${M} in DropGuard.h, MovementActions.cpp, OrganicQuestDiag.h`);
const h = strip(hdr);
expect(/constexpr float kMaxDrop = no_route_fix::kMaxSnapFall;/.test(h), "limit is the NO_ROUTE_SAFETY harmless fall (14.5), not a new number");
expect(/#include "NoRouteFix.h"/.test(hdr), "DropGuard.h reuses NoRouteFix.h");
expect(/return g\.organic && !g\.onTransport && !g\.taxiFlight && !g\.flying && !g\.swimming;/.test(h), "gate: organic ground movement only");
expect(/snapDrop > kMaxDrop \|\| legDrop > kMaxDrop\) && !safeWater\(i\)/.test(h), "rule: snap drop or leg drop, water exempt, liquid asked only for a broken leg");
expect(/float prev = startZ;/.test(h) && /for \(std::size_t i = 1; i < n; \+\+i\)/.test(h), "point 0 is the live position, never judged");
expect(!/TeleportTo|Relocate|NearTeleport|MoveFall/.test(h), "policy header moves nothing");

const m = strip(mv);
expect(/#include "playerbot\/DropGuard\.h"/.test(mv), "MovementActions.cpp includes DropGuard.h");
const applies = body(m, "static bool DropGuardApplies(Player* bot)");
expect(applies.includes("GenericBotFixApplies(bot)") && /if \(!gate\.organic\)\s*return false;/.test(applies),
    "gate: synthetic bot session checked first");
expect(/GetTransport\(\)/.test(applies) && /IsTaxiFlying\(\)/.test(applies) && /IsFlying\(\)/.test(applies) && /IsInWater\(\)/.test(applies) && /MOVEFLAG_SWIMMING/.test(applies) && /IsUnderwater/.test(applies),
    "gate inputs: transport, taxi, flying, water");
const wet = body(m, "static bool DropGuardSafeWater(Player* bot, float x, float y, float z)");
expect(/getLiquidStatus\(x, y, z, MAP_ALL_LIQUIDS, &data\)/.test(wet) && /LIQUID_MAP_IN_WATER \| LIQUID_MAP_UNDER_WATER/.test(wet) &&
    /MAP_LIQUID_TYPE_MAGMA \| MAP_LIQUID_TYPE_SLIME/.test(wet), "water exemption excludes magma and slime");
const log = body(m, "static void DropGuardLog(");
expect(/organic_diag::Kind::DropGuard/.test(log) && /dispatch declined reason=%s kind=%s/.test(log), "DROP_GUARD diagnostic line");

const disp = m.slice(m.indexOf("bool MovementAction::DispatchMovement("), m.indexOf("Unit* MovementAction::GetMover("));
expect(disp.length > 0, "DispatchMovement found");
// point branch
const iPointIf = disp.indexOf("if (pointDispatch)", disp.indexOf("mm.Clear()"));
const iPtGuard = disp.indexOf("if (!generatePath && DropGuardApplies(bot) && movePosition.getMapId() == bot->GetMapId())");
const iMovePoint = disp.indexOf("mm.MovePoint(");
expect(iPointIf > 0 && iPtGuard > iPointIf && iPtGuard < iMovePoint, "point branch: straight raw leg judged before mm.MovePoint");
expect(/drop_guard::CheckLeg\(bot->GetPositionZ\(\), movePosition\.getZ\(\)/.test(disp), "point leg from the live position to the raw point");
// path branch
const iPlanned = disp.indexOf("dropGuardPlannedZ.push_back(p.z);");
// LAVA_RING_FIX_20261028: the per-point snap is ai::ResolveWalkZ (UpdateAllowedPositionZ + ground correction).
const iSnap = disp.indexOf("ResolveWalkZ(bot, p.x, p.y, p.z, &under);");
const iCheck = disp.indexOf("drop_guard::Check(bot->GetPositionZ(), dropGuardPlannedZ.data(), resolvedZ.data(), pointPath.size()");
const iMovePath = disp.indexOf("mm.MovePath(pointPath");
expect(iPlanned > 0 && iPlanned < iSnap, "planned heights recorded before the per-point snap");
expect(iCheck > iSnap && iCheck < iMovePath, "path judged after the snap, before mm.MovePath");
const guardBlocks = disp.split("if (guard.verdict != drop_guard::Verdict::Ok)").length - 1;
expect(guardBlocks === 2, "two guard decisions (point, path)");
const rets = (disp.match(/if \(guard\.verdict != drop_guard::Verdict::Ok\)\s*\{[\s\S]*?return false;\s*\}/g) || []).length;
expect(rets === 2, "a rejected leg returns false (no spline launched)");
expect(/bool const dropGuard = DropGuardApplies\(bot\);/.test(disp) && /if \(dropGuard\)\s*\{\s*dropGuardPlannedZ\.reserve/.test(disp),
    "ineligible units allocate no drop-guard buffers");
expect(!/DropGuard[\s\S]{0,400}(TeleportTo|Relocate|NearTeleportTo|MoveFall)/.test(disp), "no teleport / relocation added");
// MoveTo2 keeps recording the failure
const mt2 = m.slice(m.indexOf("bool MovementAction::MoveTo2("), m.indexOf("bool MovementAction::MoveTo(uint32 mapId"));
const declined = body(mt2, "if (!drtDispatched)");
expect(/bool const drtDispatched = DispatchMovement\(/.test(mt2) &&
    /failedPathRetryUntil = nowMs \+ sPlayerbotAIConfig\.pathFailureRetryMs;[\s\S]*?return TryDangerEscape\(safety, lastMove\);/.test(declined),
    "MoveTo2 records a declined dispatch before attempting danger escape");
const escape = body(m, "bool MovementAction::TryDangerEscape(");
expect(/walkAllowed\(path, safety\)\s*&&\s*DispatchMovement\(/.test(escape) && !/\b(?:MovePoint|MovePath|TeleportTo)\(/.test(escape),
    "danger escape walks through the same guarded dispatcher after route safety");
expect((m.match(/\bDispatchMovement\(/g) || []).length === 3 && (mt2.match(/\bDispatchMovement\(/g) || []).length === 1 &&
    (escape.match(/\bDispatchMovement\(/g) || []).length === 1,
    "DispatchMovement has one definition and two verified callers");

// diag kind
const d = strip(diag);
expect(/DropGuard = 4/.test(d) && /case Kind::DropGuard: return "DROP_GUARD";/.test(d), "organic_diag::Kind::DropGuard");
expect(/SwimTerrain = 3/.test(d) && /kSwimTerrainIntervalMs/.test(d), "existing kinds/throttle unchanged");

// existing safety checks stay
expect(/constexpr float kMaxSnapUp = 1\.8f;/.test(strip(nr)) && /constexpr float kMaxSnapFall = 14\.5f;/.test(strip(nr)), "NO_ROUTE_SAFETY limits unchanged");
expect(node.includes("NO_ROUTE_SAFETY_20261027") && node.includes("NO_ROUTE_FIX_20261027"), "NO_ROUTE_FIX / NO_ROUTE_SAFETY untouched");
expect(/SWIM_TERRAIN_GUARD_20261026/.test(pb("WorldPosition.cpp")), "SWIM_TERRAIN_GUARD untouched");

console.log(failed ? `FAILED (${failed})` : "OK");
process.exit(failed ? 1 : 0);
