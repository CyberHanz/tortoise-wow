// Source wiring test for the hand-in fix (t12u, 20261027):
// QUEST_TURNIN_PRIO_20261027 / QUEST_TURNIN_DIAG_20261027 / QUEST_TURNIN_RETRIP_20261027.
// Run: node tests/QuestTurnInPrioWiringTest.js
// Pure rules: tests/QuestTurnInPrioTest.cpp. Checks the hooks, the organic
// gating, that relevances are unchanged, nothing per tick and no hardcoded ids.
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

const reliable = pb("TurnInReliable.h"), rec = pb("QuestTravelRecovery.h");
const sub = pb("strategy", "actions", "RpgSubActions.cpp"), subH = pb("strategy", "actions", "RpgSubActions.h");
const strat = pb("strategy", "generic", "RpgStrategy.cpp");
const mgr = pb("TravelMgr.cpp"), mgrH = pb("TravelMgr.h");

// ---- markers
for (const [m, files] of [
    ["QUEST_TURNIN_PRIO_20261027", { reliable, strat, sub, subH }],
    ["QUEST_TURNIN_DIAG_20261027", { reliable, sub, subH, mgr }],
    ["QUEST_TURNIN_RETRIP_20261027", { rec, mgr }],
])
    for (const [n, t] of Object.entries(files)) expect(t.includes(m), `${m} in ${n}`);

// ---- PRIO: multiplier wiring
const mult = strip(body(strat, "float RpgActionMultiplier::GetValue"));
expect(/QuestPrioMultiplier\(/.test(mult), "RpgActionMultiplier uses QuestPrioMultiplier");
expect(/OrganicOwnQuestRpgTarget\(ai,/.test(mult), "multiplier checks the own quest target");
const iOrg = mult.search(/!namedNext\s*&&\s*IsOrganicRpgBot\(ai\)/), iOwn = mult.indexOf("OrganicOwnQuestRpgTarget(");
expect(iOrg >= 0 && iOwn > iOrg, "organic gate comes before the quest-target lookup (RNDBOT path unchanged)");
expect(/KeepActive\(AI_VALUE2\(int32, "manual int", "turnin keep"\)\)/.test(mult), "prio bounded by the N1 keep counter");
expect(/return native;/.test(mult), "non-organic / non-target returns the old multiplier");
expect(/EndQuestMultiplier\(true/.test(mult), "N1 end quest multiplier kept");
// relevances unchanged
for (const [a, r] of [["rpg end quest", "1.090f"], ["rpg start quest", "1.080f"], ["rpg sell", "1.100f"],
    ["rpg ah sell", "1.110f"], ["rpg discover", "1.110f"], ["rpg repair", "1.095f"]])
    expect(new RegExp(`"${a}", ${r.replace(".", "\\.")}`).test(strat), `relevance ${a} ${r} unchanged`);

// ---- PRIO: own target helper
const own = strip(body(sub, "bool ai::OrganicOwnQuestRpgTarget"));
expect(own.length > 0 && subH.includes("bool OrganicOwnQuestRpgTarget(PlayerbotAI* ai, bool& questStepValid)"), "OrganicOwnQuestRpgTarget declared and defined");
expect(/"travel target"/.test(own) && /QuestRelationTravelDestination/.test(own), "uses the travel target giver/taker destination");
expect(/IsOwnQuestRpgTarget\(travel->GetEntry\(\), entry/.test(own), "entry of rpg target == travel target entry");
expect(/TRAVEL_STATUS_TRAVEL/.test(own) && /TRAVEL_STATUS_WORK/.test(own), "only an active trip");
expect(/"can turn in quest npc"/.test(own) && /"can accept quest npc"/.test(own), "quest step validated by the dialog values");

// ---- DIAG
const before = strip(body(sub, "void RpgHelper::BeforeExecute()"));
expect(/owner && sPlayerbotAIConfig\.organicQuestDiag && IsOrganicRpgBot\(ai\)/.test(before), "diag gated: owner + switch + organic");
const diag = strip(body(sub, "void RpgHelper::QuestTurnInDiag()"));
expect(/TurnInDiagDue\(/.test(diag) && /"turnin diag ms"/.test(diag), "diag rate-limited per bot");
expect(/entry != travel->GetEntry\(\)/.test(diag), "diag only at the own quest npc");
for (const f of ["action=", "relevance=", "prio=", "canTurnIn=", "dialog=", "qstatus=", "dist=", "combat=", "reason="])
    expect(diag.includes(f), `diag logs ${f}`);
expect(/LOG_BOT_DIAG/.test(diag), "diag uses the botdiag channel");
expect(/rpg->SetOwner\(this\)/.test(subH), "RpgSubAction registers itself as owner");
const logq = strip(body(mgr, "void TravelMgr::LogQuestTurnInDiag"));
expect(/!suppressSec && !sPlayerbotAIConfig\.organicQuestDiag/.test(logq) && /organicQuestDiag/.test(logq), "retrip log: suppressions always, rest behind the switch");
expect(/g_questTurnInDiagLog/.test(logq), "retrip log throttled");
expect(mgrH.includes("static void LogQuestTurnInDiag("), "LogQuestTurnInDiag declared");

// ---- RETRIP
const miss = strip(body(mgr, "void TravelTarget::NoteTakerMiss"));
expect(/IsOrganicOwnTrip\(\)/.test(miss), "NoteTakerMiss stays organic own trips only");
expect(/tDestination == newDestination\)\s*\{\s*NoteQuestRetrip\(true\);/.test(miss), "same destination re-pick is counted (was an early return)");
expect(/retrips\.Size\(\)\)\s*NoteQuestRetrip\(false\)/.test(miss), "success reset on leaving");
const rt = strip(body(mgr, "void TravelTarget::NoteQuestRetrip"));
expect(/IsRetripSuccess\(/.test(rt) && /retrips\.Arrived\(key\)/.test(rt), "success clears the counter");
expect(/IsRetripMiss\(/.test(rt) && /RetripSettings\(\)/.test(rt), "miss uses the retrip settings");
expect(/retrips/.test(strip(body(mgr, "bool TravelTarget::IsQuestTravelSuppressed"))), "travel search skips suppressed retrips");
expect(/retrips/.test(strip(body(mgr, "bool TravelTarget::HasTakerMiss"))), "HasTakerMiss sees retrips");
expect(/Memory retrips;/.test(rec), "State has a separate retrip memory");

// ---- no ids in production code of this change
const prod = [mult, own, before, diag, logq, miss, rt, strip(reliable), strip(rec)].join("\n");
for (const id of ["3091", "3059", "363", "1569", "41156", "41157", "41203", "61725", "61754", "80104", "9547"])
    expect(!new RegExp(`\\b${id}\\b`).test(prod), `no hardcoded id ${id}`);
expect(!/Teleport/.test(prod), "no teleports");

console.log(failed ? `FAILED ${failed}` : "OK");
process.exit(failed ? 1 : 0);
