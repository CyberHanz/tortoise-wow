// Source wiring test for TRAVEL_PROGRESS_20261122 (tmp/IMPL_TRAVEL_PROGRESS_20261122.md).
// Run: node tests/TravelProgressWiringTest.js   Pure rules: tests/TravelProgressTest.cpp.
const fs = require("fs");
const path = require("path");
const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");

let failed = 0;
function expect(condition, name) { console.log((condition ? "PASS " : "FAIL ") + name); if (!condition) failed++; }
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) { if (text[i] === "{") depth++; else if (text[i] === "}") depth--; i++; }
    return text.slice(start, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");

const rules = pb("TravelProgress.h"), mgr = pb("TravelMgr.cpp"), mgrH = pb("TravelMgr.h");
const choose = pb("strategy", "actions", "ChooseRpgTargetAction.cpp");
const cfgH = pb("PlayerbotAIConfig.h"), cfgC = pb("PlayerbotAIConfig.cpp"), conf = pb("aiplayerbot.conf.dist.in");
const rpgSub = pb("strategy", "actions", "RpgSubActions.cpp"), rpgTrig = pb("strategy", "triggers", "RpgTriggers.cpp");

for (const [n, t] of Object.entries({ rules, mgr, mgrH, choose, cfgH, cfgC })) expect(t.includes("TRAVEL_PROGRESS_20261122"), `marker in ${n}`);
expect(!/#include "/.test(rules), "TravelProgress.h stays standalone");
expect(!/\b(51561|57367|54679|6171|6172|1786|1790)\b/.test(strip(rules) + strip(body(mgr, "void TravelTarget::SampleTravelProgress"))), "no ids");

// tracker lifecycle
expect(/travel_progress::Tracker travelProgress;/.test(mgrH), "tracker member");
const setTarget = strip(body(mgr, "void TravelTarget::SetTarget("));
expect(/if \(!sameDestination\)\s*\{\s*travelProgress\.Reset\(\);/.test(setTarget), "new destination resets");
const setStatus = strip(body(mgr, "void TravelTarget::SetStatus("));
expect(/case TravelStatus::TRAVEL_STATUS_TRAVEL:[\s\S]*?travelProgress\.NewBudget\([\s\S]*?break;/.test(setStatus), "TRAVEL starts a budget baseline");
expect(/case TravelStatus::TRAVEL_STATUS_WORK:[\s\S]*?travelProgress\.Reset\(\);/.test(setStatus), "arrival resets");

// sampling: cheap, no path search
const sample = strip(body(mgr, "void TravelTarget::SampleTravelProgress"));
expect(/IsInCombat\(\)/.test(sample) && /PLAYER_FLAGS_GHOST/.test(sample) && /IsTaxiFlying\(\)/.test(sample) && /GetTransport\(\)/.test(sample), "no credit in combat/dead/taxi/transport");
expect(!/getRoute|GetPath|PathFinder|FindNearest|sObjectMgr|Query/.test(sample), "no path search or lookups");
const cs = strip(body(mgr, "void TravelTarget::CheckStatus("));
expect(cs.indexOf("ApplyTravelPause();") < cs.indexOf("SampleTravelProgress();") &&
    /if \(m_status == TravelStatus::TRAVEL_STATUS_TRAVEL\)\s*SampleTravelProgress\(\);/.test(cs), "sample once per status check, TRAVEL only");

// expiry branch
const expiry = cs.slice(cs.indexOf("if (statusTime != 0 && GetTimeLeft() <= 0 && !IsForced())"), cs.indexOf('"status_time_exceeded"'));
const ext = expiry.indexOf("ExtendOnProgress(");
expect(ext > 0 && expiry.indexOf("ExpiredTravelStep::Arrive") < ext && expiry.indexOf("ExpiredTravelStep::Extend)") < ext, "after arrival and close-extend");
expect(/ExtendOnProgress\(travelProgress, sPlayerbotAIConfig\.travelProgressMaxExtensions, moveRetryMaxed\)/.test(expiry), "bounded by config, not after a failed route");
expect(!/IncRetry\(false\)[\s\S]*progress_extended/.test(expiry.slice(ext)), "refresh count (5/5) not used");
expect(/\+\+travelProgress\.extensions;\s*SetExpireIn\(travel_progress::ExtensionMs\(dist, bot->GetSpeed\(MOVE_RUN\), sPlayerbotAIConfig\.maxWaitForMove\)\);/.test(expiry), "extension counted and sized");
expect(cs.indexOf("progress_extended") < cs.indexOf("quest_travel_recovery::IsStalledTrip("), "stalled check still on the real expiry");

// RPG: own quest taker WORK keeps to the taker
const gt = strip(body(choose, "ChooseRpgTargetAction::GetTargets"));
expect(/bool const ownTakerWork = travelTarget->IsOwnQuestTakerWork\(\);/.test(gt), "own taker work flag");
expect(/if \(ownTakerWork && !isTravelTarget\)/.test(gt) && gt.indexOf("ownTakerWork && !isTravelTarget") > gt.indexOf("getMaxRelevance(guidP, definitions)"), "side targets skipped after the reason is known");
const otw = body(gt, "if (ownTakerWork && !isTravelTarget)");
for (const r of ["starting a quest at", "handing in a quest at", "using an item on", "repairing at", "selling items to"]) expect(otw.includes(`"${r}"`), `need kept: ${r}`);
expect(/organicObjectiveWork = organicLevelGuard &&\s*travelTarget->GetStatus\(\) == TravelStatus::TRAVEL_STATUS_WORK && travelTarget->IsOrganicOwnObjective\(\)/.test(gt), "R6 objective rule unchanged");

// config
expect(/uint32 travelProgressMaxExtensions = 6;/.test(cfgH) && /"AiPlayerbot\.TravelProgressMaxExtensions", 6/.test(cfgC) && /^AiPlayerbot\.TravelProgressMaxExtensions = 6$/m.test(conf), "config default 6, documented");

// earlier fixes intact
expect(/rpgRevisitDelay = 300, rpgMaxIdleTime = 30/.test(cfgH) && rpgSub.includes("AfterIdleExecute") && rpgTrig.includes("IsConversationGossipOption"), "RPG repeat fix intact");
expect(mgr.includes("RecoverTakerActivation") && mgr.includes("OwnTakerActivation"), "Symbol of Life (taker activation) intact");
expect(/IncRetry\(false\);\s*SetStatus\(TravelStatus::TRAVEL_STATUS_READY\);\s*return;/.test(mgr), "range guard B unchanged");

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);
