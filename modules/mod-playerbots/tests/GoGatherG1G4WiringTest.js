// Source regression test for the GO/gather quest repairs G1-G4:
//   GO_DRY_VISIT_G1_20261024 (G1), GO_REQ_ITEM_G2_20261024 (G2),
//   GO_SAME_OBJECTIVE_G3_20261024 (G3), GO_WORK_FOCUS_G4_20261024 (G4).
// Run: node tests/GoGatherG1G4WiringTest.js   (from modules/mod-playerbots)
// The pure rules are covered by tests/GoGatherG1G4Test.cpp.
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
const idx = (text, s) => text.indexOf(s);

const header = read("OrganicQuestCycle.h");
const mgrH = read("TravelMgr.h");
const mgr = read("TravelMgr.cpp");
const loot = read("strategy", "actions", "LootAction.cpp");
const quest = read("strategy", "actions", "QuestAction.cpp");
const move = read("strategy", "actions", "MoveToTravelTargetAction.cpp");
const target = read("strategy", "actions", "ChooseTargetActions.cpp");

// ---- G1 ----
const workEnd = code(body(mgr, "void TravelTarget::NoteWorkEnd(travel_work_recovery::WorkEnd end)"));
const goBranch = workEnd.slice(idx(workEnd, "tDestination->GetEntry() < 0 && wPosition"), idx(workEnd, "bool const organic = IsOrganicOwnTrip();"));
expect(/bool spawnUnavailable = true;/.test(goBranch), "G1: spawnUnavailable defaults to true (old behaviour)");
expect(/if \(IsOrganicOwnTrip\(\)\)\s*\{[\s\S]*GoVisitCountsAsDry\(true, spawnReady, gathered, QuestGoInteractionActive\(\)\)/.test(goBranch),
       "G1: only an organic own trip computes the real dry flag");
expect(/QuestGameObjectPointReady\(wPosition,[\s\S]*bot->FindMap\(\)\)/.test(goBranch), "G1: live spawn readiness of the work point");
expect(/QuestGatherIncreased\(\s*workRecovery\.workStart\.questItems, QuestGatherProgress\(\)\)/.test(goBranch), "G1: gather count against the trip baseline");
expect(/SuppressWholeEntry\(true, false, spawnUnavailable\)/.test(goBranch) && !/SuppressWholeEntry\(true, false, true\)/.test(workEnd),
       "G1: the real flag is passed (no hardcoded true)");
expect(idx(goBranch, "QuestGameObjectPointReady") < idx(goBranch, "MarkQuestGameObjectDown"), "G1: readiness read before the 30 s mark");
expect(/if \(questObjective && !objectiveMoved &&\s*end != travel_work_recovery::WorkEnd::Crowded && end != travel_work_recovery::WorkEnd::Gathered\)/.test(workEnd),
       "G1: moved objective / Gathered never enter the dry branch");
expect(/tDestination->GetEntry\(\) > 0 && !organic_quest::CountsAsDryVisit/.test(workEnd), "G1: R3 kill rule untouched");
const interaction = code(body(mgr, "bool TravelTarget::QuestGoInteractionActive() const"));
expect(/questGathered/.test(interaction) && /RecentGoInteraction\(WorldTimer::getMSTime\(\), lastQuestGoInteractionMs\)/.test(interaction) &&
       /IsNonMeleeSpellCasted\(false\)/.test(interaction) && /IsPendingActive\(\)/.test(interaction),
       "G1: interaction = released gather, recent use, cast, pending loot");
for (const fn of ["void TravelTarget::NoteQuestGoInteraction()", "void TravelTarget::NoteQuestGoCredit()"]) {
    const b = code(body(mgr, fn));
    expect(/if \(!IsOwnQuestGameObjectWork\(\) \|\| !IsOrganicOwnTrip\(\)\)\s*return;/.test(b), `G1: ${fn} gated to organic own GO work`);
}
expect(/questGathered = true;/.test(code(body(mgr, "void TravelTarget::NoteQuestGoCredit()"))), "G1: a credit wakes the gather release");
const openLoot = code(body(loot, "bool OpenLootAction::Execute(Event& event)"));
expect(/\(result == LootOpenResult::Pending \|\| result == LootOpenResult::StartedNoResponse\) && lootObject\.guid\.IsGameObject\(\)[\s\S]*NoteQuestGoInteraction\(\)/.test(openLoot),
       "G1: a started GO open/use notes the interaction (not a Drop)");
expect(idx(openLoot, "NoteQuestGoInteraction") > idx(openLoot, "LootOpenResult::NotStarted"), "G1: nothing noted when nothing started");
for (const fn of ["bool QuestUpdateAddKillAction::Execute(Event& event)", "bool QuestUpdateAddItemAction::Execute(Event& event)"])
    expect(/NoteQuestGoCredit\(\)/.test(code(body(quest, fn))), `G1: ${fn.split("::")[0].replace("bool ", "")} wakes the release (delayed credit)`);
expect(/if \(used\)\s*target->NoteQuestGoInteraction\(\);/.test(code(body(move, "bool UseQuestItemAction::Execute(Event& event)"))),
       "G1: a quest item use on the object notes the interaction");
const firstRelease = code(mgr.slice(idx(mgr, "if (questGathered && (GetStatus() == TravelStatus::TRAVEL_STATUS_READY")));
expect(/ReleaseGatherWork\(\s*true, workRecovery\.workStart\.questItems, QuestGatherProgress\(\)\)/.test(firstRelease.slice(0, 1200)),
       "G1: the release still requires a real count increase");

// ---- G2 ----
expect(/SetExpireFast\(\); ResolveRequiredItems\(\);/.test(mgrH), "G2: requirement resolved once in the constructor");
const resolve = code(body(mgr, "void QuestObjectiveTravelDestination::ResolveRequiredItems()"));
expect(/if \(GetEntry\(\) >= 0\)\s*return;/.test(resolve), "G2: gameobject objectives only");
expect(/GetLockId\(\)/.test(resolve) && /LockNeedsKeyItem\(slotTypes, MAX_LOCK_CASE\)/.test(resolve) && /LOCK_KEY_ITEM/.test(resolve), "G2: lock key items");
expect(/ReqSpell\[objective\]/.test(resolve) && /SpellObjectiveOnGameObject\(quest->ReqCreatureOrGOId\[objective\], GetEntry\(\), spell\)/.test(resolve) &&
       /GetSrcItemId\(\)/.test(resolve) && /ReqSourceId\[i\]/.test(resolve) && /ReqItemId\[i\]/.test(resolve) && /Spells\[k\]\.SpellId == spell/.test(resolve),
       "G2: quest spell items from the template (source/required items whose spell is ReqSpell)");
const has = code(body(mgr, "bool QuestObjectiveTravelDestination::HasRequiredItems(Player* bot) const"));
expect(/requiredKeyItems\.empty\(\) && requiredSpellItems\.empty\(\)\)\)\s*return true;/.test(has) && /HasItemCount\(itemId, 1, false\)/.test(has),
       "G2: no requirement = no lookup; otherwise a bag count");
const activeWrapper = code(body(mgr, "bool QuestObjectiveTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const"));
expect(/return EvaluateActivity\(bot, info, false\);/.test(activeWrapper), "IsActive delegates to the shared objective checks");
const active = code(body(mgr, "bool QuestObjectiveTravelDestination::EvaluateActivity("));
expect(/if \(GetEntry\(\) < 0 && info\.IsOrganic\(\) && !ai->HasRealPlayerMaster\(\) && !HasRequiredItems\(bot\)\)\s*return false;/.test(active),
       "G2: IsActive gate is organic-only");
expect(idx(active, "need quest objective") >= 0 && idx(active, "need quest objective") < idx(active, "HasRequiredItems"), "G2: after the cached need check");

// ---- G3 ----
const g3 = firstRelease.slice(0, 2500);
expect(/bool const organicOwn = IsOrganicOwnTrip\(\);/.test(g3) && /stillNeeded = organicOwn && QuestObjectiveStillShort\(\) && IsDestinationActive\(\)/.test(g3),
       "G3: organic own trip and objective still short");
expect(/KeepGatherObjective\(organicOwn, stillNeeded, nextPoint != nullptr\)/.test(g3), "G3: keep only with a ready point");
expect(idx(g3, "NoteWorkEnd(travel_work_recovery::WorkEnd::Gathered)") < idx(g3, "SetTarget(tDestination, nextPoint)"),
       "G3: the gather is still recorded as a success first");
expect(/if \(keepObjective\)\s*\{[\s\S]*SetTarget\(tDestination, nextPoint\);\s*return;\s*\}\s*SetStatus\(TravelStatus::TRAVEL_STATUS_EXPIRED\);/.test(g3),
       "G3: otherwise expire and search as before");
const nearest = code(body(mgr, "WorldPosition* TravelTarget::FindNearestReadyGatherPoint() const"));
expect(/NearestOtherPoint\(candidates\.data\(\), candidates\.size\(\)\)/.test(nearest) && /tries < 5/.test(nearest) &&
       /QuestGameObjectPointReady\(candidate,/.test(nearest) && /IsLocationLevelValid/.test(nearest) && /IsInStartArea/.test(nearest) &&
       /GATHER_NEXT_SPAWN_RANGE/.test(nearest), "G3: R2 nearest-point rules, ready spawn, range, max 5 checks");
const short = code(body(mgr, "bool TravelTarget::QuestObjectiveStillShort() const"));
expect(/ReqItemCount\[index\] \+ quest->ReqCreatureOrGOCount\[index\]/.test(short) && /QuestObjectiveCount\(\)/.test(short), "G3: live counter check");

// ---- G4 ----
const own = code(body(mgr, "bool TravelTarget::IsOrganicOwnObjective() const"));
expect(/GetEntry\(\) != 0/.test(own) && !/GetEntry\(\) > 0/.test(own) && /IsOrganicOwnTrip\(\)/.test(own), "G4: own objective includes GO objectives, still organic-gated");
expect(/organic_quest::ObjectiveWorkWindowMs\(IsOrganicOwnObjective\(\), base\)/.test(mgr), "G4: R2 work window via IsOrganicOwnObjective");
const activeKill = body(active, "if (!skipKillableCheck && GetEntry() > 0 && !IsOut(botPos))");
expect(/NoAliveKeepsActive\(organicOwnWork/.test(activeKill), "G4: kill respawn grace stays behind entry > 0");
const attack = code(body(target, "bool AttackAnythingAction::isUseful()"));
expect(/if \(AI_VALUE\(bool, "travel target working"\)\)\s*\{[\s\S]*GetEntry\(\) < 0 && travelTarget->IsOrganicOwnObjective\(\)[\s\S]*AttackDuringGatherWork\(true, target->GetVictim\(\) == bot,/.test(attack),
       "G4: attack anything during own GO WORK only for attackers / quest mobs");
expect(idx(attack, "Attack before being attacked") < idx(attack, "AttackDuringGatherWork"), "G4: pre-emptive self defence still first");
expect(idx(attack, "AttackDuringGatherWork") < idx(attack, "CanFreeMoveTo"), "G4: before the travel free-move rule");
const down = code(mgr.slice(idx(mgr, "bool const goWorkDownCheck"), idx(mgr, "bool const goWorkDownCheck") + 1500));
expect(/m_status == TravelStatus::TRAVEL_STATUS_WORK && IsOwnQuestGameObjectWork\(\) && IsOrganicOwnTrip\(\)/.test(down) &&
       /EndGatherWorkOnDownSpawn\(true,/.test(down) && /QuestGoInteractionActive\(\)/.test(down), "G4: emptied-spawn WORK end organic-only, after grace");
expect(/if \(goWorkDownCheck\)\s*NoteWorkEnd\(travel_work_recovery::WorkEnd::Timeout\);/.test(down), "G4: early end goes through NoteWorkEnd (not-ready -> no dry)");

// ---- markers, no hardcoded ids, no config ----
for (const [marker, texts] of [
    ["GO_DRY_VISIT_G1_20261024", [header, mgrH, mgr, loot, quest, move]],
    ["GO_REQ_ITEM_G2_20261024", [header, mgrH, mgr]],
    ["GO_SAME_OBJECTIVE_G3_20261024", [header, mgrH, mgr]],
    ["GO_WORK_FOCUS_G4_20261024", [header, mgrH, mgr, target]],
]) {
    expect(texts.every((t) => t.includes(marker)), `marker ${marker} in every touched file`);
}
const g14 = code(header.slice(idx(header, "// ---- G1 ----")));
expect(!/\b\d{4,}\b/.test(g14.replace(/\d+ \* 1000/g, "")), "G1-G4 rules: no hardcoded quest/object/item ids");
const newCode = [goBranch, interaction, resolve, has, nearest, short, attack].join("\n");
expect(!/sPlayerbotAIConfig\.\w*(Gather|GoDry|GoWork)/.test(newCode), "no config option (always on for organic TESTBOTs)");

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);
