// Source wiring test for NAV_ISLAND_STEP_20261123 (tmp/IMPL_BARRENS_CART_20261123.md).
// Run: node tests/NavIslandStepWiringTest.js   Pure rule: tests/NavIslandStepTest.cpp.
const fs = require("fs");
const path = require("path");
const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");

let failed = 0;
function expect(condition, name) { console.log((condition ? "PASS " : "FAIL ") + name); if (!condition) failed++; }
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");

const h = pb("NavUnstuck.h"), cpp = pb("NavUnstuck.cpp");
expect(h.includes("NAV_ISLAND_STEP_20261123") && cpp.includes("NAV_ISLAND_STEP_20261123"), "markers");
expect(/NEAR_STEP_MAX_CHECKED = 12;/.test(h) && /NEAR_STEP_MAX_DROP = 6\.0f;/.test(h) && /NEAR_STEP_MAX_XY = 3\.0f;/.test(h) && /NEAR_STEP_MAX_DZ = 3\.0f;/.test(h), "bounds");

const cs = cpp.indexOf("Destination ChooseDestination(Player* bot, Rejects& rej)");
const ce = cpp.indexOf("void Verify(Player* bot");
const choose = strip(cpp.slice(cs, ce));
const step = choose.indexOf("queryPolygons"), nodes = choose.indexOf("sTravelNodeMap.getNodes");
expect(cs > 0 && step > 0 && nodes > step, "near step before the travel node search");
const s = choose.slice(step, nodes);
expect(/setExcludeFlags\(sPlayerbotAIConfig\.excludeSteepSlopes \? NAV_STEEP_SLOPES : 0\)/.test(choose.slice(0, nodes)), "same steep filter as the bots");
expect(/dtAccessGate::Read navRead\(nav->accessGate\(\)\);/.test(choose.slice(0, step)), "navmesh read gate around the query");
expect(/if \(checked >= NavUnstuck::NEAR_STEP_MAX_CHECKED\)\s*break;/.test(s), "probe cap enforced");
expect(/Probe\(bot->GetMapId\(\), p\.x, p\.y, p\.z\)/.test(s) && /probe\.kind == ProbeKind::Connected/.test(s), "candidate proven connected by Probe");
expect(/NavUnstuck::NearStepAccepted\(/.test(s), "pure rule used");
expect(/GetHeight\(probe\.x, probe\.y, probe\.z \+ 2\.0f\)/.test(s) && /HEIGHT_MAX_DZ/.test(s) && /isUnderWater\(\)/.test(s), "height and water checks reused");
expect(/dest\.z = probe\.z \+ LAND_Z_OFFSET;/.test(s) && /dest\.found = true;/.test(s), "same destination landing");
expect(!/NearTeleportTo|TeleportTo|MovePoint|MoveTo|PathFinder|PathInfo\s+\w|calculate\(|findPath/.test(s), "no move or pathfinding in the step itself");

// rescue path unchanged: one ChooseDestination per gated rescue, existing caps and NearTeleportTo
const rescue = strip(cpp.slice(cpp.indexOf("ChooseDestination(bot, rej)") - 3000, cpp.indexOf("ChooseDestination(bot, rej)") + 3000));
expect((cpp.match(/ChooseDestination\(bot, rej\)/g) || []).length === 1, "single call site");
expect(/NearTeleportTo\(/.test(rescue) && /Capped\(/.test(rescue), "existing caps and NearTeleportTo");
expect(!/\b(181|3589|5810|4503608217306188|4503608217306187)\b/.test(s + strip(h)), "no coordinates, ids or poly refs");

// NAV_ISLAND_DROP_20261123 / NAV_UNSTUCK_THROUGHPUT_20261123
expect(/std::max\(NavUnstuck::NEAR_STEP_MAX_DZ, NavUnstuck::NEAR_STEP_MAX_DROP\)/.test(choose), "query reaches the drop depth");
const upd = strip(cpp.slice(cpp.indexOf("void Update(PlayerbotAI* ai)")));
const room = upd.indexOf("g_rescueBudget.HasRoom("), probeTake = upd.indexOf("g_probeBudget.Take(");
expect(room > 0 && probeTake > room, "rescue room checked before a probe is spent");
const resc = strip(cpp.slice(cpp.indexOf("void Rescue(PlayerbotAI* ai"), cpp.indexOf("namespace NavUnstuck", cpp.indexOf("void Rescue(PlayerbotAI* ai"))));
const give = resc.indexOf("g_rescueBudget.GiveBack()"), cd = resc.indexOf("ChooseDestination(bot, rej)"), tp = resc.indexOf("NearTeleportTo(");
expect(give > cd && give < tp && /RescueSlotSpent\(dest\.found\)/.test(resc), "slot returned only without destination, before any teleport");
expect(/PROBES_PER_MINUTE = 120;/.test(cpp) && !/navUnstuckMaxPerMinute\s*\*/.test(cpp), "limits unchanged");

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);
