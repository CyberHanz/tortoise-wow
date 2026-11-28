// Source wiring test for QUEST_TAKER_CONDITION_20261122 (F4/F5) and
// TRAVEL_PREPARE_DIAG_20261122 (F3), tmp/ANALYSE_TRAVEL_PREPARE_20261122.md.
// Run: node tests/QuestTakerConditionWiringTest.js
// Pure rules: tests/QuestTakerConditionTest.cpp.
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

const cond = pb("QuestTakerCondition.h"), diagH = pb("TravelPrepareDiag.h");
const chain = pb("QuestChainFix.h"), rec = pb("QuestTravelRecovery.h");
const mgr = pb("TravelMgr.cpp");
const choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");
const debug = pb("strategy", "actions", "DebugAction.cpp");

// ---- markers / includes
for (const [n, t] of Object.entries({ cond, chain, rec, mgr, choose }))
    expect(t.includes("QUEST_TAKER_CONDITION_20261122"), `QUEST_TAKER_CONDITION_20261122 in ${n}`);
for (const [n, t] of Object.entries({ diagH, debug }))
    expect(t.includes("TRAVEL_PREPARE_DIAG_20261122"), `TRAVEL_PREPARE_DIAG_20261122 in ${n}`);
expect(/#include "playerbot\/QuestTakerCondition.h"/.test(chain), "QuestChainFix includes the rules");
expect(/#include "QuestTakerCondition.h"/.test(mgr), "TravelMgr includes the rules");
expect(/#include "playerbot\/QuestTakerCondition.h"/.test(choose), "ChooseTravelTarget includes the rules");
expect(/#include "playerbot\/TravelPrepareDiag.h"/.test(debug), "DebugAction includes the diag rules");
expect(!/#include/.test(cond.replace(/#include <cstdint>/, "")), "QuestTakerCondition.h stays standalone");

// ---- F4a: chain step only while A still needs it
const target = strip(body(chain, "inline bool TargetNeedsAutoStep"));
expect(/AutoStepTargetNeedsStep\(bot->GetQuestRewardStatus\(a\)/.test(target) && /QUEST_STATUS_COMPLETE/.test(target) &&
    /scriptOnlyTakers\.count\(a\)/.test(target), "TargetNeedsAutoStep: rewarded, COMPLETE and script-only taker");
const each = strip(body(chain, "inline bool ForEachOpenAutoStep"));
expect(/if \(!a \|\| !TargetNeedsAutoStep\(bot, a\)\)/.test(each), "ForEachOpenAutoStep skips an A that no longer needs the step");
const needObj = strip(body(chain, "inline bool AutoStepNeedsObjective"));
expect(/IsNeededChainStepFor\(bot, quest\)/.test(needObj) && !/IsChainStepFor\(bot, quest\)/.test(needObj.replace(/IsNeededChainStepFor/g, "")),
    "AutoStepNeedsObjective uses the needed-step test");
const isChain = strip(body(chain, "inline bool IsChainStepFor"));
expect(/HoldsOpenQuest\(bot, a\)\)\s*return true;/.test(isChain) && !/TargetNeedsAutoStep/.test(isChain),
    "IsChainStepFor unchanged (TESTBOT leveling users)");

// ---- F4b: taker condition accepts REWARD_REP for repeatable auto-complete only
const setTarget = strip(choose);
expect(/TakerConditionAcceptsRepeat\(takerQuest->IsAutoComplete\(\), takerQuest->IsRepeatable\(\)\)/.test(setTarget),
    "repeat condition gated on auto-complete + repeatable");
expect(/or::\{can turn in quest npc::" \+ qualifier \+ ",can repeat quest npc::" \+ qualifier \+ "\}\}"/.test(setTarget),
    "repeatable auto-complete taker: can turn in OR can repeat");
expect(/condition = "group or::\{following party,can turn in quest npc::" \+ qualifier \+ "\}";/.test(setTarget),
    "every other taker keeps the old condition");

// ---- F4c: class point sort
const sortAt = setTarget.indexOf("std::sort(classPoints.begin()");
const sortTxt = setTarget.slice(sortAt, sortAt + 300);
expect(/ClassPointBefore\(a\.handIn, a\.inLog, a\.dist, b\.handIn, b\.inLog, b\.dist\)/.test(sortTxt), "class points sorted by ClassPointBefore");
expect(/point\.inLog = bot->FindQuestSlot\(quest->GetQuestId\(\)\) < MAX_QUEST_LOG_SIZE;/.test(setTarget), "inLog from the own quest log");

// ---- F5a: retrip never counts a quest without status row as success
const rt = strip(body(mgr, "void TravelTarget::NoteQuestRetrip"));
expect(/ClassifyTakerStep\(known,/.test(rt), "taker step classified");
expect(/TakerStep::Unknown\)\s*return;/.test(rt), "unknown taker step: nothing recorded");
expect(/IsRetripSuccess\(/.test(rt) && /retrips\.Arrived\(key\)/.test(rt) && /RetripSettings\(\)/.test(rt), "retrip logic kept");
expect(/stepStillOpen = !known \|\| \(it->second\.m_status == QUEST_STATUS_NONE && !it->second\.m_rewarded\);/.test(rt), "giver rule unchanged");

// ---- F5b: condition failure of a taker noted in quest_travel_recovery
const cs = strip(body(mgr, "void TravelTarget::CheckStatus"));
const noteAt = cs.indexOf("Failure::ConditionFalse");
const coolAt = cs.indexOf('destinationInactive ? "destination_inactive" : "condition_false"');
expect(noteAt > 0 && coolAt > noteAt, "condition failure noted before the COOLDOWN");
expect(/IsTakerConditionFailure\(\s*takerRelation && takerRelation->GetPurpose\(\) == TravelDestinationPurpose::QuestTaker,\s*destinationInactive, conditionsInactive\)\)\s*NoteQuestTravelFailure\(quest_travel_recovery::Failure::ConditionFalse, "condition_false"\);/.test(cs),
    "taker condition failure -> NoteQuestTravelFailure");
const ntf = strip(body(mgr, "bool TravelTarget::NoteQuestTravelFailure"));
expect(/groupMember \|\| forced \|\| ai->HasRealPlayerMaster\(\)/.test(ntf), "group copies, forced and real-master trips excluded");
expect(/Settings const settings;/.test(ntf), "default (time-bounded) settings");
expect(/ConditionFalse/.test(rec), "Failure::ConditionFalse exists");

// ---- F3: debug stuck
const ds = strip(debug);
expect(/PrepareElapsedSec\(travelTarget->GetTimeLeft\(\)\) << "s elapsed, no deadline\)"/.test(ds), "PREPARE shows elapsed, no deadline");
expect(/DestinationLabel\(prepareStatus, emptyTarget\)/.test(ds), "previous destination labelled");
expect(/ClassifySearch\(\s*future\.valid\(\), future\.valid\(\) && !IsTravelSearchPending\(future\)\)/.test(ds), "search running / ready / consumed");
expect(/prepareStatus \? "Previous destination active: " : "Destination active: "/.test(ds), "previous trip conditions labelled");
expect(/elapsed=" << -row\.timeLeft << "s \(no deadline\)"/.test(ds), "aggregate PREPARE row shows elapsed");

// ---- generic: no hardcoded ids / names / teleports
const prod = [cond, diagH, target, each, needObj, rt, strip(body(mgr, "void TravelTarget::CheckStatus")).slice(Math.max(0, noteAt - 600), noteAt + 200), sortTxt].join("\n");
for (const id of ["1786", "1790", "6171", "6172", "6866", "57367", "51561"])
    expect(!new RegExp(`\\b${id}\\b`).test(prod), `no hardcoded id ${id}`);
expect(!/Elsea|Damord/.test(prod), "no bot names");
expect(!/Teleport/.test(prod), "no teleports");

console.log(failed ? `FAILED ${failed}` : "OK");
process.exit(failed ? 1 : 0);
