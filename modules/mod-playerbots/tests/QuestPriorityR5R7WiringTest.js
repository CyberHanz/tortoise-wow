// Source regression test for R5-R7 of testbot-quest-progress-audit-20261024.md:
//   QUEST_PRIORITY_R5_20261024 (R5), QUEST_RPG_FOCUS_R6_20261024 (R6),
//   QUEST_CITY_GATE_R7_20261024 (R7).
// Run: node tests/QuestPriorityR5R7WiringTest.js   (from modules/mod-playerbots)
// The pure rules are covered by tests/QuestPriorityR5R7Test.cpp.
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
    if (start < 0) throw new Error(`Missing function or class anchor: ${signature}`);
    const opening = requiredAnchor(text, "{", start);
    let i = opening + 1, depth = 1;
    while (i < text.length && depth > 0) {
        if (text[i] === "{") depth++;
        else if (text[i] === "}") depth--;
        i++;
    }
    if (depth !== 0) throw new Error(`Unclosed body: ${signature}`);
    return text.slice(start, i);
}
function requiredAnchor(text, anchor, from = 0) {
    const index = text.indexOf(anchor, from);
    if (index < 0) throw new Error(`Missing source anchor: ${anchor}`);
    return index;
}
const code = (text) => text.replace(/\/\/.*$/gm, "").replace(/\/\*[\s\S]*?\*\//g, "");

const header = read("OrganicQuestCycle.h");
const mgr = read("TravelMgr.cpp");
const choose = read("strategy", "actions", "ChooseTravelTargetAction.cpp");
const rpgChoose = read("strategy", "actions", "ChooseRpgTargetAction.cpp");
const rpgSubH = read("strategy", "actions", "RpgSubActions.h");
const rpgSub = read("strategy", "actions", "RpgSubActions.cpp");
const values = read("strategy", "values", "TravelValues.cpp");
const strategy = read("strategy", "generic", "TravelStrategy.cpp");

// ---- organic gate (unchanged, reused) ----
const organic = body(mgr, "bool TravelTarget::IsOrganicOwnTrip() const");
expect(organic.includes("IsOrganicCreateBotAccount") && organic.includes("groupMember") && organic.includes("forced") &&
       organic.includes("HasRealPlayerMaster"), "gate: organic account, own trip, no real master");

// ---- R5 ----
const refresh = code(body(choose, "bool RefreshTravelTargetAction::isUseful()"));
const r5At = requiredAnchor(refresh, "IsOrganicOwnTrip()");
expect(r5At > 0, "R5: refresh isUseful checks IsOrganicOwnTrip");
expect(/SkipTargetRefresh\(true,/.test(refresh), "R5: refresh isUseful uses SkipTargetRefresh only behind the organic gate");
expect(r5At < requiredAnchor(refresh, "IsActive(bot"), "R5: cheap gate runs before the destination IsActive check");
expect(/kind == organic_quest::RefreshKind::Pastime && AI_VALUE\(bool, "has quest to turn in"\)/.test(refresh),
       "R5: hand-in value only read for a pastime trip");
const kindFn = code(body(choose, "static organic_quest::RefreshKind OrganicRefreshKind("));
expect(/Grind:\s*return organic_quest::RefreshKind::Grind/.test(kindFn), "R5: grind maps to Grind");
for (const p of ["GenericRpg", "Explore", "Boss", "GatherSkinning", "GatherMining", "GatherHerbalism", "GatherFishing"])
    expect(kindFn.includes("TravelDestinationPurpose::" + p), `R5: ${p} is a pastime`);
for (const p of ["Repair", "Vendor", "AH", "Mail", "Trainer", "QuestGiver", "QuestTaker", "QuestObjective"])
    expect(!kindFn.includes("TravelDestinationPurpose::" + p), `R5: ${p} keeps its refresh`);
expect(strategy.includes('{"val::not::travel target active","refresh travel target", 6.7f}') &&
       strategy.includes('{"val::should get money", TravelDestinationPurpose::Grind, 6.77f}'),
       "R5: shared strategy relevances unchanged (RNDBOT)");

// ---- R6 ----
const targets = code(body(rpgChoose, "std::unordered_map<ObjectGuid, float> ChooseRpgTargetAction::GetTargets("));
expect(/organicObjectiveWork = organicLevelGuard &&\s*travelTarget->GetStatus\(\) == TravelStatus::TRAVEL_STATUS_WORK && travelTarget->IsOrganicOwnObjective\(\)/.test(targets),
       "R6: objective WORK gate = organic account + own objective in WORK");
const scoreAt = requiredAnchor(targets, "float relevance = getMaxRelevance(guidP, definitions);");
const r6At = requiredAnchor(targets, "if (organicObjectiveWork && !isTravelTarget)");
expect(r6At > scoreAt, "R6: filter runs after scoring the candidate");
const r6Block = body(targets, "if (organicObjectiveWork && !isTravelTarget)");
expect(requiredAnchor(r6Block, "rgpActionReason[guidP]") <
       requiredAnchor(r6Block, "SkipRpgTarget("), "R6: filter uses the reason getMaxRelevance set");
expect(r6Block.includes("RpgTargetAllowedInObjectiveWork(true, false, questOrNeed)"), "R6: header rule used");
expect(r6Block.includes("checked++"), "R6: skipped candidates still count toward maxCheck");
for (const name of ["starting a quest at", "handing in a quest at", "using an item on", "repairing at", "selling items to"]) {
    expect(rpgSubH.includes(`return "${name}"`), `R6: rpg action name "${name}" exists in RpgSubActions.h`);
    expect(r6Block.includes(`"${name}"`), `R6: "${name}" stays allowed during objective WORK`);
}
const isUseful = body(rpgChoose, "bool ChooseRpgTargetAction::isUseful()");
// FOLLOWER_TURNIN_V4_20261029 amended this pin: isUseful has exactly one
// follower turn-in exception at the travel gate; apart from that block R6
// still leaves isUseful without organic logic.
const v4Gate = /    \/\/ FOLLOWER_TURNIN_V4_20261029:[^\n]*\n(?:    \/\/[^\n]*\n)*    if \(AI_VALUE\(bool, "travel target traveling"\) && !FollowerTurnInPick\(ai\)\)\n        return false;\n/;
expect(v4Gate.test(isUseful), "R6/V4: isUseful travel gate has only the follower turn-in exception");
expect(!isUseful.replace(v4Gate, "").includes("organic"), "R6: ChooseRpgTargetAction::isUseful unchanged");
const startQuest = body(rpgSubH, "class RpgStartQuestAction");
expect(/AfterExecute\(doAction, true, ""\); if \(doAction\) rpg->setQuestDelay\(\); DoDelay\(\);/.test(startQuest),
       "R6: quest accept/hand-in shortens the pause after setDelay, before DoDelay");
expect(body(rpgSubH, "class RpgEndQuestAction").includes(": public RpgStartQuestAction") && !body(rpgSubH, "class RpgEndQuestAction").includes("Execute("),
       "R6: RpgEndQuestAction inherits that Execute");
const questDelay = code(body(rpgSub, "void RpgHelper::setQuestDelay()"));
expect(questDelay.includes("HasRealPlayerMaster()") && questDelay.includes("GetGroup()") &&
       questDelay.includes("IsOrganicCreateBotAccount") && questDelay.includes("QuestRpgDelayMs(true, sPlayerbotAIConfig.rpgDelay)"),
       "R6: short pause only for an organic solo bot without real master");
const setDelay = code(body(rpgSub, "void RpgHelper::setDelay(bool waitForGroup)"));
expect(!setDelay.includes("organic") && !setDelay.includes("Organic"), "R6: setDelay itself unchanged");

// ---- R7 ----
const named = body(values, "bool ShouldTravelNamedValue::Calculate()");
const city = code(named.slice(requiredAnchor(named, 'if (name == "city")'), requiredAnchor(named, 'else if (name == "pvp")')));
const r7At = requiredAnchor(city, "IsOrganicCreateBotAccount");
expect(r7At > requiredAnchor(city, '"is travel refresh"'), "R7: gate after the existing city checks");
expect(city.includes("!ai->HasRealPlayerMaster()"), "R7: no real player master");
expect(city.includes("AllowCityTrip(true, level, turnIn, openWork)"), "R7: header rule used");
expect(/turnIn = level >= organic_quest::ORGANIC_CITY_MIN_LEVEL && AI_VALUE\(bool, "has quest to turn in"\)/.test(city),
       "R7: hand-in value not read below the level");
expect(/level >= organic_quest::ORGANIC_CITY_MIN_LEVEL && !turnIn &&\s*!AI_VALUE2\(bool, "no active travel destinations", "quest"\)/.test(city),
       "R7: quest log only read above the level, without a hand-in, when quest search is not known-empty");
expect(city.includes("MAX_QUEST_LOG_SIZE") && city.includes("QUEST_STATUS_INCOMPLETE"), "R7: open objective = incomplete quest in the log");
expect(!/\b\d{3,}\b/.test(city.replace(/0x[0-9a-f]+/gi, "")), "R7: no hardcoded ids in the city gate");
expect(strategy.includes('{"val::should travel named::city","request named travel target::city", 6.85f}'),
       "R7: city relevance unchanged (RNDBOT)");

// ---- markers, no hardcoded quest ids ----
for (const [marker, texts] of [
    ["QUEST_PRIORITY_R5_20261024", [header, choose]],
    ["QUEST_RPG_FOCUS_R6_20261024", [header, rpgChoose, rpgSubH, rpgSub]],
    ["QUEST_CITY_GATE_R7_20261024", [header, values]],
]) {
    expect(texts.every((t) => t.includes(marker)), `marker ${marker} in every touched file`);
}
const r57 = code(header.slice(requiredAnchor(header, "// ---- R5 ----")));
expect(!/\b\d{4,}\b/.test(r57), "R5-R7 rules: no hardcoded quest/npc ids");

console.log(failed ? `${failed} FAILED` : "ALL PASS");
process.exit(failed ? 1 : 0);
