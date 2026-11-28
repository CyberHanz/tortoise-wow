// SWIM_TERRAIN_GUARD_20261026: source wiring test.
// Run from the repository root:  node modules/mod-playerbots/tests/SwimTerrainGuardWiringTest.js
// Pure rule: tests/SwimTerrainGuardTest.cpp. This checks that the guard is
// wired into the swim branches of the core PathFinder, that it is off unless
// the module installs the organic predicate, that it is gated to bot sessions, that nothing runs per tick, and that no teleport/relocation or
// hardcoded position was added.
const fs = require("fs");
const path = require("path");

const mod = path.resolve(__dirname, "..");
const repo = path.resolve(mod, "..", "..");
const read = (...p) => fs.readFileSync(path.join(...p), "utf8");
const pb = (...p) => read(mod, "src", "playerbot", ...p);
const core = (...p) => read(repo, "src", "game", "Maps", ...p);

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
const count = (t, s) => t.split(s).length - 1;

const M = "SWIM_TERRAIN_GUARD_20261026";
const guardH = core("SwimTerrainGuard.h");
const pfH = core("PathFinder.h"), pf = core("PathFinder.cpp");
const wp = pb("WorldPosition.cpp");
const cfg = pb("PlayerbotAIConfig.cpp"), cfgH = pb("PlayerbotAIConfig.h");
const conf = pb("aiplayerbot.conf.dist.in");
const diag = pb("OrganicQuestDiag.h");

// ---- markers
for (const [name, text] of [["SwimTerrainGuard.h", guardH], ["PathFinder.h", pfH], ["PathFinder.cpp", pf],
    ["WorldPosition.cpp", wp], ["PlayerbotAIConfig.cpp", cfg], ["PlayerbotAIConfig.h", cfgH],
    ["aiplayerbot.conf.dist.in", conf], ["OrganicQuestDiag.h", diag]])
    expect(text.includes(M), "marker in " + name);

// ---- pure rule: no server types, core water tolerance
const g = strip(guardH);
expect(!/#include\s+"/.test(g), "SwimTerrainGuard.h includes no server headers");
expect(/kTolerance\s*=\s*2\.0f/.test(g), "tolerance is the core water definition (2 yd)");
expect(/kEndSkip\s*=\s*3\.0f/.test(g), "end volume of 3 yd not judged");
expect(/kMaxSamples\s*=\s*256/.test(g), "sample count bounded");

// ---- core: off by default, predicate only, evaluated only in swim branches
const pfs = strip(pf);
expect(/std::atomic<PathInfo::SwimTerrainGuardPredicate>\s+s_swimTerrainGuard\{nullptr\}/.test(pfs), "core predicate defaults to null (legacy behaviour)");
expect(/static void SetSwimTerrainGuard\(SwimTerrainGuardPredicate predicate\)/.test(pfH), "PathInfo::SetSwimTerrainGuard declared");
const build = strip(body(pf, "void PathInfo::BuildPolyPath("));
expect(count(build, "swimTerrainGuardActive()") === 2, "guard asked in exactly the two swim branches of BuildPolyPath");
expect(/canSwimToDestination && swimTerrainGuardActive\(\) && swimLineCutsTerrain\(startPos, endPos\)/.test(build), "straight underwater line checked before BuildUnderwaterPath");
expect(/PATHFIND_NORMAL \| PATHFIND_NOT_USING_PATH\) && swimTerrainGuardActive\(\)/.test(build), "swimmable mesh-hole shortcut checked");
expect(build.indexOf("swimLineCutsTerrain(startPos, endPos)") < build.indexOf("if (canSwimToDestination || m_sourceUnit->CanFly())"), "check runs before the swim/fly branch");
expect(/buildSurfaceSwimPath\(startPos, endPos\)/.test(build), "surface route tried first (water navigation kept)");
expect(/m_pathPoints\[1\] = m_pathPoints\[0\];\s*m_type = PATHFIND_NOPATH;/.test(build), "declined hole shortcut does not move the unit");
for (const fn of ["bool PathInfo::calculate(Vector3", "void PathInfo::createFilter()", "void PathInfo::updateFilter()"])
    expect(!strip(body(pf, fn)).includes("swimLineCutsTerrain"), "no terrain sampling in " + fn);
const active = strip(body(pf, "bool PathInfo::swimTerrainGuardActive()"));
expect(/m_swimGuardState == 0/.test(active) && /m_transport \|\| m_sourceUnit->GetTransport\(\)/.test(active), "predicate cached per PathInfo, transports excluded");
const cut = strip(body(pf, "bool PathInfo::swimLineCutsTerrain("));
expect(cut.includes("GetSwimGuardGround(x, y, z)"), "core and module use native WMO liquid on buried samples");
const floor = strip(body(core("GridMap.cpp"), "float TerrainInfo::GetSwimGuardGround("));
expect(floor.indexOf("GetHeightStatic(x, y, 0.0f, false)") < floor.indexOf("adtGround - z > SwimTerrainGuard::kTolerance") &&
    floor.indexOf("adtGround - z > SwimTerrainGuard::kTolerance") < floor.indexOf("getLiquidStatus(x, y, z, MAP_ALL_LIQUIDS)") &&
    /LIQUID_MAP_IN_WATER \| LIQUID_MAP_UNDER_WATER \| LIQUID_MAP_WATER_WALK/.test(floor) &&
    /return z;[\s\S]*return adtGround;/.test(floor), "ADT floor retained when no native liquid validates the sample");
const surf = strip(body(pf, "bool PathInfo::buildSurfaceSwimPath("));
expect(/swimLineCutsTerrain\(legs\[i\], legs\[i \+ 1\]\)/.test(surf) && /FindCollisionModel/.test(surf), "every surface leg checked against heightmap and vmap");
expect(/PATHFIND_NORMAL \| PATHFIND_UNDERWATER/.test(surf), "surface route has the same type as BuildUnderwaterPath");
expect(/FindCollisionModel\(startPos\.x/.test(build), "existing vmap collision test kept");

// ---- module: organic only, config switch, diagnostics only behind OrganicQuestDiag
const cfgs = strip(cfg);
expect(/static bool OrganicSwimTerrainGuardUnit\(Unit const\* unit\)/.test(cfgs), "organic predicate defined");
expect(/GenericBotFixApplies/.test(strip(body(cfg, "static bool OrganicSwimTerrainGuardUnit("))), "predicate uses the bot-session gate");
expect(/PathInfo::SetSwimTerrainGuard\(organicSwimTerrainGuard \? &OrganicSwimTerrainGuardUnit : nullptr\)/.test(cfgs), "config installs/removes the predicate");
expect(/GetBoolDefault\("AiPlayerbot\.OrganicSwimTerrainGuard", true\)/.test(cfgs), "config key read, default on");
expect(/bool organicSwimTerrainGuard = true;/.test(cfgH), "config member");
expect(/^AiPlayerbot\.OrganicSwimTerrainGuard = 1$/m.test(conf), "conf.dist entry");
const wps = strip(wp);
const og = strip(body(wp, "bool OrganicSwimGuard(Unit const* unit)"));
expect(/organicSwimTerrainGuard/.test(og) && /GenericBotFixApplies/.test(og) && /GetTransport\(\)/.test(og), "module guard: switch + bot session + no transport");
expect(count(wps, "SwimSegmentCutsTerrain(") === 4, "module guard used at 3 call sites (+ definition)");
expect(/SwimSegmentCutsTerrain\(from, p, bot, "water_to_land"\)/.test(wps), "WaterToLandStep step checked");
expect(/SwimSegmentCutsTerrain\(retvec\[i - 1\], retvec\[i\], bot, "swim_route"\)/.test(wps), "swim route legs checked");
expect(/SwimSegmentCutsTerrain\(from, aim, unit, "dive", true\)/.test(wps), "underwater dive checked (vertical escape allowed only here)");
expect(/if \(pathfinder\.SwimTerrainGuardHit\(\)\)\s*NoteSwimGuard\(bot, "core", start, end\);/.test(wps),
       "core decision visible in diagnostics through the constructed PathFinder reference");
const note = strip(body(wp, "void NoteSwimGuard("));
expect(/OrganicDiagEnabled/.test(note), "diagnostics only with OrganicQuestDiag");
expect(/SwimTerrain = 3/.test(diag) && /"SWIM_TERRAIN"/.test(diag), "diag kind SWIM_TERRAIN");

// ---- nothing per tick, no relocation, no hardcoded positions
const added = [guardH, body(pf, "bool PathInfo::swimTerrainGuardActive()"), body(pf, "bool PathInfo::swimLineCutsTerrain("),
    body(pf, "bool PathInfo::buildSurfaceSwimPath("), body(wp, "bool OrganicSwimGuard("), body(wp, "void NoteSwimGuard("),
    body(wp, "bool SwimSegmentCutsTerrain("), body(cfg, "static bool OrganicSwimTerrainGuardUnit(")].map(strip).join("\n");
expect(!/NearTeleportTo|TeleportTo|Relocate\(|SetPosition\(|GetMotionMaster/.test(added), "no teleport, relocation or motion in the new code");
expect(!/-?\d{3,}\.\d+/.test(added.replace(/-100000\.0f/g, "")), "no hardcoded coordinates in the new code");
expect(!/Update\(|OnUpdate|UpdateAI/.test(added), "no per-tick hook");

// ---- SWIM_ESCAPE_THROTTLE_20261026
const M2 = "SWIM_ESCAPE_THROTTLE_20261026";
const tm = pb("TravelMgr.cpp");
for (const [name, text] of [["SwimTerrainGuard.h", guardH], ["WorldPosition.cpp", wp], ["OrganicQuestDiag.h", diag], ["TravelMgr.cpp", tm]])
    expect(text.includes(M2), "marker " + M2 + " in " + name);
// A: pure rule, strictly vertical and rising, buried start, valid end
const esc = strip(body(guardH, "inline bool IsVerticalEscape("));
expect(/kVerticalXY\s*=\s*0\.25f/.test(g), "vertical tolerance 0.25 yd");
expect(/dx \* dx \+ dy \* dy > kVerticalXY \* kVerticalXY/.test(esc), "escape: horizontal offset bounded (no sideways route)");
expect(/!\(bz > az\)/.test(esc), "escape: must rise");
expect(/groundStart - az > kTolerance/.test(esc), "escape: start must already be under the terrain");
expect(/bz >= groundEnd - kTolerance/.test(esc), "escape: end at most 2 yd under the floor");
expect(/groundEnd <= kInvalidHeight/.test(esc), "escape: end needs terrain data");
// A: module wiring, dive only, own position only, core untouched
const sct = strip(body(wp, "bool SwimSegmentCutsTerrain("));
expect(/bool allowVerticalEscape = false/.test(sct), "escape off by default for every call site");
expect(/allowVerticalEscape && StartsAtUnit\(from, unit\) &&\s*SwimTerrainGuard::IsVerticalEscape\(/.test(sct), "escape needs dive flag + bot's own position + pure rule");
expect(count(wps, "IsVerticalEscape(") === 1, "escape evaluated in exactly one place in the module");
expect(count(wps, ', true)') >= 1 && /"water_to_land"\);/.test(wps) && /"swim_route"\)\)/.test(wps), "water_to_land and swim_route keep the strict rule");
expect(!pfs.includes("IsVerticalEscape"), "core PathFinder unchanged by the escape");
const sau = strip(body(wp, "bool StartsAtUnit("));
expect(/<= 1\.0f/.test(sau) && /GetMapId\(\) != from\.getMapId\(\)/.test(sau), "start within 1 yd of the bot, same map");
expect(/OrganicSwimGuard\(unit\)/.test(sct), "escape stays behind the organic TESTBOT gate");
// B: throttle per bot + at=
const note2 = strip(body(wp, "void NoteSwimGuard("));
expect(/SubjectFromTag\(where\)/.test(note2) && !/73856093u/.test(note2), "SWIM_TERRAIN subject = call site, not destination cell");
expect(/kSwimTerrainIntervalMs = 60000/.test(diag) && /IntervalFor\(Kind kind\)/.test(diag), "SWIM_TERRAIN interval 60 s");
expect(/organic_diag::IntervalFor\(kind\)/.test(strip(body(tm, "void TravelMgr::LogOrganicDiag("))), "LogOrganicDiag uses the per-kind interval");
const added2 = [esc, sct, sau, note2].join("\n");
expect(!/NearTeleportTo|TeleportTo|Relocate\(|SetPosition\(|GetMotionMaster/.test(added2), "no teleport or relocation in the escape");
expect(!/-?\d{3,}\.\d+/.test(added2), "no hardcoded coordinates in the escape");

console.log(failed ? `FAILED (${failed})` : "ALL PASS");
process.exit(failed ? 1 : 0);
