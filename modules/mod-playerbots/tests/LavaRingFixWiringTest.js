// LAVA_RING_FIX_20261028 wiring: (1) every height resolution that becomes an
// organic TESTBOT's spline point or landing goes through ai::ResolveWalkZ, which
// never leaves the bot below the ground under the point (core counts a liquid
// below the floor as "in liquid"); (2) a TESTBOT reports each new rest position
// once through Player::SetPosition so its environment flags (magma) are set.
// DROP_GUARD, NO_ROUTE_FIX/SAFETY and SWIM_TERRAIN_GUARD stay. No teleport,
// no Relocate, no MoveFall added. Fails against the tree without the fix.
// Run: node tests/LavaRingFixWiringTest.js
const fs = require("fs");
const path = require("path");
const root = path.resolve(__dirname, "..");
const pb = (...p) => { try { return fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8"); } catch (e) { return ""; } };
let failed = 0;
function expect(c, n) { console.log((c ? "PASS " : "FAIL ") + n); if (!c) failed++; }
function body(text, sig) {
    const s = text.indexOf(sig); if (s < 0) return "";
    let i = text.indexOf("{", s) + 1, d = 1;
    while (i < text.length && d > 0) { if (text[i] === "{") d++; else if (text[i] === "}") d--; i++; }
    return text.slice(s, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");
const M = "LAVA_RING_FIX_20261028";
const hdr = pb("LavaRingFix.h"), bh = pb("LavaRingFixBot.h"), mv = pb("strategy", "actions", "MovementActions.cpp");
const ai = pb("PlayerbotAI.cpp"), aih = pb("PlayerbotAI.h"), diag = pb("OrganicQuestDiag.h"), dg = pb("DropGuard.h");

expect([hdr, bh, mv, ai, aih, diag].every((t) => t.includes(M)), `${M} marker in all touched files`);
const h = strip(hdr);
expect(/return resolvedZ < groundZ \? groundZ : resolvedZ;/.test(h), "correction only raises to the ground, never lowers");
expect(/plannedZ - resolvedZ > kCheckBelow/.test(h), "only a lowered point is checked again");
expect(/return g\.organic && g\.inWorld && !g\.teleporting && !g\.onTransport && !g\.taxiFlight && g\.atRest;/.test(h), "heartbeat gate: organic, in world, at rest, not transport/taxi/teleport");
expect(!/TeleportTo|Relocate|MoveFall|SetPosition\(/.test(h), "policy header moves nothing");
expect(strip(bh).includes("float& z, UnderTerrain* under = nullptr)"), "ResolveWalkZ declared");

// helper definition
const m = strip(mv);
const helper = body(m, "void ai::ResolveWalkZ(Player* bot, float x, float y, float& z, UnderTerrain* under)");
expect(helper.length > 0, "ResolveWalkZ defined in MovementActions.cpp");
const iCore = helper.indexOf("bot->UpdateAllowedPositionZ(x, y, z);");
const iNeed = helper.indexOf("ground_resolve::NeedsCheck(plannedZ, z)");
const iOrg = helper.indexOf("GenericBotFixApplies");
const iGround = helper.indexOf("terrain->GetHeightStatic(x, y, plannedZ, true, DEFAULT_WATER_SEARCH)");
expect(iCore > 0 && iNeed > iCore && iOrg > iNeed && iGround > iOrg, "core resolution first, then only lowered points, eligible bot, then the same ground query");
expect(/ground_resolve::Correct\(z, groundZ\)/.test(helper) && /organic_diag::Kind::GroundFix/.test(helper), "correction + GROUND_FIX diagnostic");
expect(!/TeleportTo|Relocate|MoveFall|SetPosition/.test(helper), "helper only computes a height");

// DispatchMovement path points
const disp = m.slice(m.indexOf("bool MovementAction::DispatchMovement("), m.indexOf("Unit* MovementAction::GetMover("));
const iPlanned = disp.indexOf("dropGuardPlannedZ.push_back(p.z);");
const iSnap = disp.indexOf("ResolveWalkZ(bot, p.x, p.y, p.z, &under);");
const iCheck = disp.indexOf("drop_guard::Check(bot->GetPositionZ()");
const iMovePath = disp.indexOf("mm.MovePath(pointPath");
expect(iSnap > 0 && !/bot->UpdateAllowedPositionZ\(p\.x, p\.y, p\.z\)/.test(disp), "spline points resolved by ResolveWalkZ");
expect(iPlanned > 0 && iPlanned < iSnap && iSnap < iCheck && iCheck < iMovePath, "DROP_GUARD still judges the resolved points before mm.MovePath");
expect((disp.match(/if \(guard\.verdict != drop_guard::Verdict::Ok\)/g) || []).length === 2, "both DROP_GUARD decisions kept");

// jump / knockback landings
const doJump = body(m, "bool JumpAction::DoJump(");
expect(/ResolveWalkZ\(bot, ox, oy, oz\);/.test(doJump) && !/UpdateAllowedPositionZ/.test(doJump), "DoJump landing (in-place jump) uses ResolveWalkZ");
const a = strip(ai);
expect(/ai::ResolveWalkZ\(bot, bot->m_movementInfo\.pos\.x, bot->m_movementInfo\.pos\.y, landingHeight\);/.test(a), "simulated fall after a jump lands via ResolveWalkZ");
expect(/ai::ResolveWalkZ\(bot, ox, oy, oz\);/.test(a), "knockback landing uses ResolveWalkZ");
expect(!/bot->UpdateAllowedPositionZ\(bot->m_movementInfo\.pos\.x/.test(a), "no raw landing resolution left");

// heartbeat
const upd = body(a, "void PlayerbotAI::UpdateAI(uint32 elapsed, bool minimal)");
const iHb = upd.indexOf("env_heartbeat::Applies(gate) && env_heartbeat::Due(envReported");
const iLand = upd.indexOf("uint32 curTime = sWorld.GetCurrentMSTime();");
expect(iHb > 0 && iHb < iLand, "heartbeat in UpdateAI, before the jump landing block");
expect(/bot->SetPosition\(hx, hy, hz, bot->GetOrientation\(\)\);/.test(upd) && /envReported = env_heartbeat::Remember/.test(upd), "reports the unchanged position once and remembers it");
expect(/gate\.atRest = \(!bot->movespline \|\| bot->movespline->Finalized\(\)\) && !IsJumping\(\);/.test(upd), "only at rest (no spline, no jump)");
expect(upd.slice(Math.max(0, iHb - 900), iHb).includes("bot->IsInWorld() && bot->GetSession() && !IsRealPlayer()"), "bot session gate before heartbeat work");
expect(!/TeleportTo|NearTeleportTo|MoveFall/.test(upd.slice(Math.max(0, iHb - 900), iHb + 300)), "no teleport / fall added");
expect(/env_heartbeat::Reported envReported;/.test(strip(aih)), "per-bot reported position");

// diag + existing guards untouched
const d = strip(diag);
expect(/GroundFix = 5/.test(d) && /case Kind::GroundFix: return "GROUND_FIX";/.test(d) && /DropGuard = 4/.test(d), "diag kind GROUND_FIX added, DROP_GUARD kept");
expect(/constexpr float kMaxDrop = no_route_fix::kMaxSnapFall;/.test(strip(dg)), "DROP_GUARD limit unchanged");
expect(/static bool DropGuardApplies\(Player\* bot\)/.test(m) && /static bool DropGuardSafeWater/.test(m), "DROP_GUARD helpers unchanged");
expect(/constexpr float kMaxSnapFall = 14\.5f;/.test(strip(pb("NoRouteFix.h"))), "NO_ROUTE_SAFETY limit unchanged");
expect(/SWIM_TERRAIN_GUARD_20261026/.test(pb("WorldPosition.cpp")), "SWIM_TERRAIN_GUARD untouched");

console.log(failed ? `FAILED (${failed})` : "OK");
process.exit(failed ? 1 : 0);
