// Source regression test for R1-R4 of testbot-quest-progress-audit-20261024.md:
//   QUEST_STEP_NO_COOLDOWN_20261024 (R1), QUEST_OBJECTIVE_WORK_20261024 (R2),
//   QUEST_DRY_VISIT_20261024 (R3), QUEST_MOB_PRIORITY_20261024 (R4).
// Run: node tests/OrganicQuestCycleWiringTest.js   (from modules/mod-playerbots)
// The pure rules are covered by tests/OrganicQuestCycleTest.cpp.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const read = (...parts) => fs.readFileSync(path.join(root, "src", "playerbot", ...parts), "utf8").replace(/\r\n/g, "\n");

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) {
        if (text[i] === "{") depth++;
        else if (text[i] === "}") depth--;
        i++;
    }
    return text.slice(start, i);
}
const code = (text) => text.replace(/\/\/.*$/gm, "").replace(/\/\*[\s\S]*?\*\//g, "");

const header = read("OrganicQuestCycle.h");
const mgrH = read("TravelMgr.h");
const mgr = read("TravelMgr.cpp");
const choose = read("strategy", "actions", "ChooseTravelTargetAction.cpp");
const grind = read("strategy", "values", "GrindTargetValue.cpp");
const attack = read("strategy", "actions", "ChooseTargetActions.cpp");

// ---- organic gate ----
const organic = body(mgr, "bool TravelTarget::IsOrganicOwnTrip() const");
expect(organic.includes("IsOrganicCreateBotAccount") && organic.includes("groupMember") && organic.includes("forced") &&
       organic.includes("HasRealPlayerMaster"), "gate: organic account, own trip, no real master");
expect(/organicAccount < 0/.test(organic) && /mutable int8 organicAccount = -1;/.test(mgrH), "gate: account check cached per target");
expect(!/\b(questId|GetQuestId\(\))\s*[=!]=\s*\d/.test(code(header + mgr.slice(mgr.indexOf("organic TESTBOT quest cycle")))), "no hard-coded quest id");

// ---- R1 ----
const check = body(mgr, "void TravelTarget::CheckStatus(char const* diagSource)");
const r1 = check.indexOf("QUEST_STEP_NO_COOLDOWN_20261024");
const cooldownMsg = check.indexOf("The target is cooling down because the destination was no longer active");
expect(r1 > 0 && r1 < cooldownMsg, "R1: step check runs before the cooldown");
expect(/if \(destinationInactive && IsOrganicOwnTrip\(\)\)/.test(check), "R1: only organic own trips, only an inactive destination");
expect(/SetStatus\(TravelStatus::TRAVEL_STATUS_EXPIRED\);\s*ai->GetAiObjectContext\(\)->ClearValues\("no active travel destinations"\);\s*return;\s*\}\s*\}\s*ai->TellDebug\(ai->GetMaster\(\), "The target is cooling down/.test(check),
    "R1: success goes to EXPIRED and clears the search flag");
expect(/SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\);\s*return;/.test(check.slice(cooldownMsg)), "R1: everything else keeps the old COOLDOWN");
const succeeded = body(mgr, "bool TravelTarget::QuestStepSucceeded() const");
expect(succeeded.includes("FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE") && succeeded.includes("GetQuestRewardStatus") &&
       succeeded.includes("QUEST_STATUS_COMPLETE") && succeeded.includes("objectiveAtWork"), "R1: success read from the quest log");

// ---- R2 ----
const objActive = body(mgr, "bool QuestObjectiveTravelDestination::EvaluateActivity(");
expect(/if \(!alive\)\s*\{[\s\S]*?NoAliveKeepsActive\(organicOwnWork/.test(objActive), "R2: no-alive respawn grace");
expect(/workingOnIt && info\.IsOrganic\(\) && target->IsOrganicOwnObjective\(\)/.test(objActive), "R2: grace only for the organic bot's own WORK");
expect(/KillDestinationExhausted\(workingOnIt, true, free/.test(objActive), "R2: F5 tapped-creature rule kept");
const setStatus = body(mgr, "void TravelTarget::SetStatus(TravelStatus status)");
expect(/statusTime = WorkExpireDelay\(\);/.test(setStatus), "R2: WORK window via WorkExpireDelay");
expect(/SetExpireIn\(WorkExpireDelay\(\)\);/.test(check), "R2: objective extension uses the same window");
expect(/ObjectiveWorkWindowMs\(IsOrganicOwnObjective\(\), base\)/.test(body(mgr, "uint32 TravelTarget::WorkExpireDelay() const")), "R2: longer window only for organic objectives");
expect(/ExpireInsteadOfCooldown\(true, kind == organic_quest::StepKind::Objective\)/.test(check), "R2: empty objective spot expires (refresh) instead of cooling down");
const refresh = body(choose, "bool RefreshTravelTargetAction::Execute(Event& event)");
const r2r = refresh.indexOf("QUEST_OBJECTIVE_WORK_20261024");
expect(r2r > 0 && r2r < refresh.indexOf("chancesToGoFar = { 10,20,90 }"), "R2: nearest-spawn refresh before the old random pick");
expect(/if \(!creatureRefresh && target->IsOrganicOwnObjective\(\)\)/.test(refresh) && /NearestOtherPoint\(candidates\.data\(\), candidates\.size\(\)\)/.test(refresh),
    "R2: refresh picks the nearest other point");
expect(refresh.includes("GetPreviousObjectivePoint()") && refresh.includes("SetPreviousObjectivePoint(target->GetPosition())"), "R2: current and previous point excluded");
expect(/IsLocationLevelValid\(\*candidate, info/.test(refresh) && /QuestGameObjectPointReady\(candidate/.test(refresh) && /IsInStartArea\(startZoneRace/.test(refresh),
    "R2: same level, quest-object and start-zone checks");
expect(/for \(uint8 i = 0; !creatureRefresh && i < 5 && !newPosition; i\+\+\)/.test(refresh), "R2: old random fallback remains outside creature exhaustion");
expect(/IsLocationClearlyTooHigh\(\*newPosition/.test(refresh) && /GetDeathLoopRejectReason/.test(refresh), "R2: level guard and death loop guard still checked after the pick");
expect(/previousObjectivePoint = nullptr;/.test(body(mgr, "void TravelTarget::SetTarget(")), "R2: previous point reset on a new destination");

// ---- R3 ----
expect(/if \(ownStatusCheck && workingOnIt && free\)\s*target->NoteWorkSawFreeTarget\(\);/.test(objActive), "R3: legacy observation is recorded only by the owning status check");
expect(/workSawFreeTarget = false;/.test(setStatus), "R3: reset at WORK start");
const workEnd = body(mgr, "void TravelTarget::NoteWorkEnd(travel_work_recovery::WorkEnd end)");
expect(/tDestination->GetEntry\(\) > 0 && !organic_quest::CountsAsDryVisit\(organic, workSawFreeTarget\)\)\s*return;/.test(workEnd), "R3: no dry visit without free targets (kill objectives only)");
expect(/settings\.baseSuppressMs = organic_quest::ORGANIC_DRY_BASE_MS;/.test(workEnd) && /settings\.maxSuppressMs = organic_quest::ORGANIC_DRY_MAX_MS;/.test(workEnd),
    "R3: shorter suppression for organic bots");
expect(workEnd.indexOf("MarkQuestGameObjectDown") < workEnd.indexOf("QUEST_DRY_VISIT_20261024"), "R3: quest gameobject handling unchanged");

// ---- R4 ----
expect(/organicObjectiveContext = travelTarget && \(travelTargetWorking \|\| travelTargetTraveling\) &&\s*travelTarget->IsOrganicOwnObjective\(\)/.test(grind),
    "R4: quest-mob priority only for the organic bot's own objective");
// QUEST_ITEM_KILL_HANDOFF_20261122: retain organic priority; resolved summon
// kills also receive it for RNDBOTs / nearby bot group helpers.
expect(/organicObjectiveContext && needForQuest/.test(grind) &&
    /PreferQuestTarget\(organicObjectiveContext \|\| activeKillEntry > 0, questResult != nullptr\)/.test(grind),
    "R4: nearest quest creature wins");
expect(/urand\(0, 100\) < 20 && travelTargetWorking && !isGrindTravelDest/.test(grind), "R4: old random rules kept for other bots");
const attackUseful = body(attack, "bool AttackAnythingAction::isUseful()");
const r4b = attackUseful.indexOf("QUEST_MOB_PRIORITY_20261024");
expect(r4b > 0 && r4b < attackUseful.indexOf("//Bot is traveling"), "R4: travelling exception before the travelling block");
expect(/travelTarget->IsOrganicOwnObjective\(\) && organic_quest::AttackWhileTravelling\(true,\s*AI_VALUE2\(bool, "need for quest"/.test(attackUseful), "R4: pull a quest creature on the way");
expect(attackUseful.indexOf("AllowActivity(GRIND_ACTIVITY)") < r4b && attackUseful.indexOf("IsPendingActive()") < r4b, "R4: activity and pending-loot gates still first");

// ---- markers ----
for (const [marker, texts] of [
    ["QUEST_STEP_NO_COOLDOWN_20261024", [header, mgrH, mgr]],
    ["QUEST_OBJECTIVE_WORK_20261024", [header, mgrH, mgr, choose]],
    ["QUEST_DRY_VISIT_20261024", [header, mgrH, mgr]],
    ["QUEST_MOB_PRIORITY_20261024", [header, grind, attack]],
]) {
    expect(texts.every((t) => t.includes(marker)), `marker ${marker} in every touched file`);
}

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);
