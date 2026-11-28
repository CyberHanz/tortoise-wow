// Source wiring test for QUESTTAKER_WORK_FOCUS_20261122: direct turn-in (T),
// range guard (B), check mail (C); tmp/IMPL_QUESTTAKER_WORK_FINAL_20261122.md.
// Run: node tests/QuestTakerWorkFocusWiringTest.js
// Pure rules: tests/QuestTakerWorkFocusTest.cpp.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");
const repoTmp = path.join(root, "..", "..", "tmp");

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

const rules = pb("QuestTakerWorkFocus.h");
const mgr = pb("TravelMgr.cpp"), mgrH = pb("TravelMgr.h");
const policy = pb("TravelMovePolicy.h");
const trigH = pb("strategy", "triggers", "TravelTriggers.h"), trigC = pb("strategy", "triggers", "TravelTriggers.cpp");
const ctx = pb("strategy", "triggers", "TriggerContext.h");
const actH = pb("strategy", "actions", "TravelAction.h"), actC = pb("strategy", "actions", "TravelAction.cpp");
const actCtx = pb("strategy", "actions", "ActionContext.h");
const strat = pb("strategy", "generic", "TravelStrategy.cpp");
const mail = pb("strategy", "actions", "CheckMailAction.cpp");

// ---- markers / standalone rules
for (const [n, t] of Object.entries({ rules, mgr, mgrH, policy, trigH, trigC, ctx, actH, actC, actCtx, strat, mail }))
    expect(t.includes("QUESTTAKER_WORK_FOCUS_20261122"), `marker in ${n}`);
expect(!/#include "/.test(rules), "QuestTakerWorkFocus.h stays standalone");

// ---- T: trigger, action, registration, strategy node, relevance
expect(/class TravelTakerInRangeTrigger : public Trigger/.test(trigH) && /"travel taker in range", questtaker_work::TURNIN_CHECK_INTERVAL_S/.test(trigH), "trigger with the throttle interval");
const trigBody = strip(body(trigC, "bool TravelTakerInRangeTrigger::IsActive("));
expect(/if \(target->OwnTakerTurnInObject\(\) != nullptr\)\s*return true;/.test(trigBody), "trigger uses OwnTakerTurnInObject first");
expect(trigBody.indexOf("OwnTakerTurnInObject") < trigBody.indexOf("OwnTakerActivation(nullptr, nullptr)") &&
    /ActivationStep::Activate \|\| step == questtaker_work::ActivationStep::Recover/.test(trigBody), "then the taker activation (A)");
expect(/creators\["travel taker in range"\]/.test(ctx), "trigger registered");
expect(/creators\["turn in at travel taker"\]/.test(actCtx), "action registered");
const node = strip(body(strat, "void TravelStrategy::InitNonCombatTriggers("));
expect(/"travel taker in range",\s*NextAction::array\(0, new NextAction\("turn in at travel taker", QuestTakerTurnInRelevance\)/.test(node), "travel strategy node");
expect(/constexpr float QuestTakerTurnInRelevance = 6.975f;/.test(policy), "relevance 6.975");
const exec = strip(body(actC, "bool TurnInAtTravelTakerAction::Execute("));
expect(/DoSpecificAction\("talk to quest giver", Event\("turn in at travel taker", p\), true\)/.test(exec), "existing talk to quest giver (QuestAction/TurnInQuest, core checks)");
expect(/CMSG_QUESTGIVER_COMPLETE_QUEST/.test(exec) && /questGiver->GetObjectGuid\(\)/.test(exec), "the destination npc as object, as rpg end quest");
expect(/NoteTakerTurnInAttempt\(handedIn\)/.test(exec), "attempt result goes to the travel target");
const useful = strip(body(actC, "bool TurnInAtTravelTakerAction::isUseful("));
expect(/IsOwnQuestTakerWork\(\)/.test(useful) && /IsInCombat\(\)/.test(useful), "isUseful: own taker WORK, not in combat");

// ---- T: TravelTarget helpers
const own = strip(body(mgr, "bool TravelTarget::IsOwnQuestTakerWork("));
for (const k of ["TRAVEL_STATUS_WORK", "forced", "groupMember", "TravelDestinationPurpose::QuestTaker", "HasRealPlayerMaster()"])
    expect(own.includes(k), `own taker WORK reads ${k}`);
expect(own.indexOf("TRAVEL_STATUS_WORK") < own.indexOf("dynamic_cast"), "status gate before the cast");
const look = strip(body(mgr, "WorldObject* TravelTarget::OwnTakerTurnInObject("));
const iGate = look.indexOf("IsOwnQuestTakerWork()"), iPre = look.indexOf("TurnInDue(pre)"),
      iVal = look.indexOf("can turn in quest npc"), iFind = look.indexOf("FindNearestCreature");
expect(iGate >= 0 && iGate < iPre && iPre < iVal && iVal < iFind, "order: status gate, life/combat, turn-in value, then one npc lookup");
expect(count(look, "FindNearestCreature") === 1 && count(look, "FindNearestGameObject") === 1, "one lookup by entry (creature or GO), no scan of lists");
expect(!/possible rpg targets|nearest npcs|getQuestStatusMap|for \(/.test(look), "no quest or npc list scans");
expect(/GetDistance2d\(bot, questGiver\) <= INTERACTION_DISTANCE/.test(look) && /npc_los_fix::BotSeesNpc\(bot, questGiver\)/.test(look), "range and sight as QuestAction::ProcessQuests");
const note = strip(body(mgr, "void TravelTarget::NoteTakerTurnInAttempt("));
expect(/CheckStatus\(nullptr\)/.test(note), "success: normal status check ends the step");
expect(/NoteQuestTravelFailure\(quest_travel_recovery::Failure::ConditionFalse, "condition_false"\);\s*SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\);/.test(note), "repeated refusal: existing recovery + COOLDOWN");
expect(/takerTurnInFailures = 0; \/\/ QUESTTAKER_WORK_FOCUS_20261122/.test(mgr), "failure count reset when WORK starts");

// ---- B: range guard
const cs = strip(body(mgr, "void TravelTarget::CheckStatus("));
const guard = cs.slice(cs.lastIndexOf("if (IsOwnQuestTakerWork() && wPosition)"));
expect(guard.length > 50, "guard present in CheckStatus");
expect(cs.indexOf("if (IsOwnQuestTakerWork() && wPosition)") > cs.indexOf("SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN)"), "guard after the destination/condition block");
for (const k of ["IsMaxRetry(false)", "IsAlive()", "PLAYER_FLAGS_GHOST", "IsInCombat()", "IsTaxiFlying()", "GetTransport()", "IsMoving()", "WorkRangeLimit(", "GetExpiredTime()", "AllowActivity(TRAVEL_ACTIVITY)", "FindNearestCreature"])
    expect(guard.includes(k), `guard reads ${k}`);
expect(/IncRetry\(false\);\s*SetStatus\(TravelStatus::TRAVEL_STATUS_READY\);\s*return;/.test(guard), "guard: retry +1, then READY");

// ---- no new logging / diagnostics, no teleports or quest state writes in the new code
const fresh = [rules, own, look, note, guard, exec, useful, strip(body(trigC, "bool TravelTakerInRangeTrigger::IsActive("))].join("\n");
expect(!/Log::Instance|sLog\.|TellDebug|TravelStatusReason|botdiag|LogAction/.test(fresh), "no new log lines or diag events");
expect(!/Teleport|SetQuestStatus|RewardQuest\(|CompleteQuest\(|AreaExploredOrEventHappens|MovePoint|MoveTo\(/.test(fresh), "no teleport, quest state write or movement");
expect(!/\b(1786|1787|1789|1790|6172|6173|6866|51561)\b/.test(fresh) && !/Elsea|Henze/i.test(fresh), "no hardcoded quest/npc/bot ids or names");
const origMgr = (() => { try { return fs.readFileSync(path.join(repoTmp, "questtaker-work-20261122", "before", "modules", "mod-playerbots", "src", "playerbot", "TravelMgr.cpp"), "utf8"); } catch (e) { return null; } })();
if (origMgr !== null)
    expect(count(origMgr, "Log::Instance().out(") === count(mgr, "Log::Instance().out("), "TravelMgr.cpp: no additional log calls");

// ---- RPG unchanged (the earlier rpg refocus is superseded and removed)
const orig = (p) => { try { return fs.readFileSync(path.join(repoTmp, "questtaker-work-20261122", "before", "modules", "mod-playerbots", "src", "playerbot", ...p), "utf8"); } catch (e) { return null; } };
for (const p of [["strategy", "generic", "RpgStrategy.cpp"], ["strategy", "actions", "RpgSubActions.cpp"], ["strategy", "actions", "RpgSubActions.h"],
                 ["strategy", "triggers", "RpgTriggers.cpp"], ["strategy", "triggers", "RpgTriggers.h"], ["strategy", "actions", "ChooseRpgTargetAction.cpp"]]) {
    const o = orig(p);
    if (o !== null) expect(o === pb(...p), `${p[p.length - 1]} identical to before this work (normal rpg unchanged)`);
}
expect(!/quest taker work refocus/.test(ctx), "rpg refocus trigger no longer registered");

// ---- C: check mail
const mexec = strip(body(mail, "bool CheckMailAction::Execute("));
expect(/return questtaker_work::CheckMailSucceeded\(ids.size\(\)\);/.test(mexec), "check mail: success only when processed");
expect(!/return true;/.test(mexec), "no unconditional success left");
const omail = orig(["strategy", "actions", "CheckMailAction.cpp"]);
if (omail !== null) {
    expect(body(omail, "void CheckMailAction::ProcessMail(") === body(mail, "void CheckMailAction::ProcessMail("), "ProcessMail (items/money/return) byte-identical");
    expect(body(omail, "bool CheckMailAction::isUseful(") === body(mail, "bool CheckMailAction::isUseful("), "isUseful byte-identical");
}

// ---- A: taker activation (QUESTITEM_TAKER_20261122)
const qv = pb("strategy", "values", "QuestValues.cpp"), qvH = pb("strategy", "values", "QuestValues.h");
const chain = pb("QuestChainFix.h"), cond = pb("QuestTakerCondition.h");
expect(/struct TakerActivationLink/.test(qvH) && /QuestTakerActivationLinks\(uint32 creatureEntry\)/.test(qvH), "link data declared");
const build = strip(body(qv, "TakerActivationData BuildTakerActivation("));
for (const k of ["GetCreatureQuestInvolvedRelationsMap()", "ITEM_CLASS_QUEST", "ItemSpellOnUse(", "GetSpellScriptTargetBounds(", "kTargetDead", "SPAWN_FLAG_DEAD", "DoCreatureData(", "GetGOQuestInvolvedRelationsMap()"])
    expect(build.includes(k), `link build reads ${k}`);
expect(/static TakerActivationData const data = BuildTakerActivation\(\);/.test(qv), "built once (function-local static)");
const act = strip(body(mgr, "questtaker_work::ActivationStep TravelTarget::OwnTakerActivation("));
const aGate = act.indexOf("IsOwnQuestTakerWork()"), aLinks = act.indexOf("QuestTakerActivationLinks("),
      aVal = act.indexOf("can turn in quest npc"), aAlive = act.indexOf("FindNearestCreature(uint32(entry), lookupRange, true)"),
      aCorpse = act.indexOf("FindNearestCreature(uint32(entry), lookupRange, false)");
expect(aGate >= 0 && aGate < aLinks && aLinks < aVal && aVal < aAlive && aAlive < aCorpse, "activation order: status gate, link hash lookup, value, living taker, corpse");
expect(/if \(!links\)[^\n]*\n\s*return ActivationStep::None;/.test(act), "takers without a link stop at the hash lookup");
expect(/TargetStateOk\(link.type, false, corpse->IsCorpse\(\)\)/.test(act) && /HasItemCount\(link.itemId, 1\)/.test(act), "state match and carried item");
expect(/questtaker_work::NextActivation\(in\)/.test(act) && /MAX_ACTIVATION_ATTEMPTS/.test(act), "pure rule decides, attempts bounded");
const rec = strip(body(mgr, "void TravelTarget::RecoverTakerActivation("));
expect(/NoteQuestTravelFailure\(quest_travel_recovery::Failure::ConditionFalse, "taker_needs_item"\);\s*SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\);/.test(rec), "no item / spent: existing recovery + COOLDOWN");
expect(/takerActivationAttempts = 0; \/\/ QUESTITEM_TAKER_20261122/.test(mgr), "attempts reset when WORK starts");
const actExec = strip(body(actC, "bool TurnInAtTravelTakerAction::ActivateTaker("));
expect(/return target \? ActivateTaker\(target\) : false;/.test(exec), "turn-in first, activation only without a turn-in object");
expect(/GetAction\("use"\)/.test(actExec) && /UseCarriedItem\(GetMaster\(\), itemId, taker, nullptr\)/.test(actExec), "existing UseAction cast (core spell checks)");
expect(/NoteTakerActivationAttempt\(\)/.test(actExec) && /QuestItemCastStarted\(bot, outcome.spellId\)/.test(actExec) && /KeepCastDuration/.test(actExec), "attempt counted, cast protected for its cast time");
expect(/MustStopBeforeCast/.test(actExec) && /RecoverTakerActivation\(\)/.test(actExec), "stop before cast; recovery step");
expect(/inline bool TakerActivationMissing\(bool takerNeedsActivation, bool carriesActivationItem\)/.test(cond), "F4a helper");
const tnas = strip(body(chain, "inline bool TargetNeedsAutoStep("));
expect(/TakerActivationMissing\(\s*QuestTakerActivationRequired\(a\), QuestTakerActivationCarried\(bot, a\)\)/.test(tnas) && /complete &&/.test(tnas), "F4a: a taker that needs a missing item keeps the item step");
const freshA = [build, act, rec, actExec, tnas, strip(body(qv, "bool ai::QuestTakerActivationCarried("))].join("\n");
expect(!/Log::Instance|TellDebug|botdiag|LogAction/.test(freshA), "A: no new log lines");
expect(!/Teleport|SetQuestStatus|RewardQuest\(|CompleteQuest\(|SetDeathState|Respawn/.test(freshA), "A: no teleport, quest state write or forced revive");
expect(!/\b(1783|1786|1790|6171|6172|6177|6866|8593|57367|51561)\b/.test(freshA) && !/Henze|Narm|Damord|Elsea|Symbol/i.test(freshA), "A: no hardcoded ids or names");

if (failed) { console.log(`FAILED ${failed}`); process.exit(1); }
console.log("OK");
