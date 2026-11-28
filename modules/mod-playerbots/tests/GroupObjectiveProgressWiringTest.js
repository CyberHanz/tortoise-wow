// GROUP_OBJECTIVE_PROGRESS_20261121: source wiring of GroupObjectiveProgress.h.
// Run: node modules/mod-playerbots/tests/GroupObjectiveProgressWiringTest.js
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const root = path.join(__dirname, "../src/playerbot");
const read = name => fs.readFileSync(path.join(root, name), "utf8");
const mgr = read("TravelMgr.cpp");
const mgrH = read("TravelMgr.h");
const wiring = read("GroupObjectiveProgressWiring.h");
const rules = read("GroupObjectiveProgress.h");
const choose = read("strategy/actions/ChooseTravelTargetAction.cpp");
const grind = read("strategy/values/GrindTargetValue.cpp");
const testbot = read("TestbotLevelingWiring.h");
const drop = read("strategy/actions/DropQuestAction.cpp");

const between = (text, start, end) => {
    const a = text.indexOf(start);
    assert.ok(a >= 0, "missing: " + start);
    const b = text.indexOf(end, a + start.length);
    assert.ok(b > a, "missing end: " + end);
    return text.slice(a, b);
};

// Pure rules stay standalone and generic.
assert.doesNotMatch(rules, /#include\s+"/);
assert.doesNotMatch(rules + wiring, /Organic|TESTBOT|AccountId|HasRealPlayerMaster/);

// Members: the bot plus group members of its own map within reactDistance;
// counters per member, no sum.
const near = between(wiring, "inline void ForEachNearMember", "inline Snapshot TakeSnapshot");
assert.match(near, /fn\(bot\);/);
assert.match(near, /map->GetPlayer\(slot\.guid\)/);
assert.match(near, /sPlayerbotAIConfig\.reactDistance/);
assert.match(near, /IsWithinDistInMap\(member, range\)/);
assert.doesNotMatch(near, /sObjectMgr\.GetPlayer|GetFirstMember/);
const snap = between(wiring, "inline Snapshot TakeSnapshot", "inline bool AnyNearMemberShort");
assert.match(snap, /snapshot\.push_back\(\{ member->GetObjectGuid\(\)\.GetRawValue\(\)/);
assert.doesNotMatch(snap, /\+=/);
assert.doesNotMatch(wiring, /SetValue|Set\(|DropQuest|SetStatus/); // read-only

// TravelTarget: baseline per member, used by every progress decision.
assert.match(mgrH, /group_objective_progress::Snapshot objectiveAtWork;/);
assert.match(mgr, /objectiveAtWork = QuestObjectiveSnapshot\(\);/);
assert.equal((mgr.match(/QuestObjectiveCount\(\) > objectiveAtWork|nowObjective > objectiveAtWork|objectiveNow > objectiveAtWork/g) || []).length, 0);
assert.equal((mgr.match(/AnyMemberProgressed\(objectiveAtWork,/g) || []).length, 3);

const extend = between(mgr, "group_objective_progress::Snapshot objectiveNow = QuestObjectiveSnapshot();", "NoteWorkEnd(travel_work_recovery::WorkEnd::Timeout);");
assert.match(extend, /AnyMemberProgressed\(objectiveAtWork, objectiveNow\) && !IsMaxRetry\(false\)/); // retry cap kept
assert.match(extend, /objectiveAtWork = std::move\(objectiveNow\);/);
assert.match(extend, /SetExpireIn\(WorkExpireDelay\(\)\)/);

const workEnd = between(mgr, "void TravelTarget::NoteWorkEnd", "void TravelTarget::NoteWorkCrowded");
assert.match(workEnd, /bool const objectiveMoved = questObjective &&\s*group_objective_progress::AnyMemberProgressed/);
assert.match(workEnd, /NoteDryObjectiveVisit\(key/);       // stagnation still suppresses
assert.match(workEnd, /if \(groupMember \|\| forced \|\| ai->HasRealPlayerMaster\(\)\)\s*return;/);
assert.match(workEnd, /NoteFailure\(key/);

// The organic gather keep (GO_SAME_OBJECTIVE_G3) still reads only the own log.
const ownShort = between(mgr, "bool TravelTarget::QuestObjectiveStillShort() const", "WorldPosition* TravelTarget::FindNearestReadyGatherPoint");
assert.doesNotMatch(ownShort, /group_objective_progress/);

// Remember / resume: members count on own trips, never for a group copy.
assert.match(choose, /static bool QuestObjectiveStillShort\(Player\* bot, QuestObjectiveTravelDestination\* dest, bool withMembers\)/);
assert.match(choose, /QuestObjectiveStillShort\(bot, leaving, !oldTarget->IsGroupCopy\(\)\)/);
assert.match(choose, /QuestObjectiveStillShort\(bot, remembered, !groupCopy\)/);
assert.equal((choose.match(/QuestObjectiveStillShort\(bot, \w+\)/g) || []).length, 0);
const stillShort = between(choose, "static bool QuestObjectiveStillShort(Player* bot", "// FOLLOWER_TURNIN_V4_20261029");
assert.match(stillShort, /withMembers && !exploration_quest_travel::IsAreaTriggerQuestEntry/);

// Turn-in preemption: a member's started, short objective keeps the ordinary
// search; the own path and the traveler's suppressions are unchanged.
const startedOpen = between(choose, "bool StartedObjectiveStillOpen(Player* bot", "bool ChooseTravelTargetAction::SetBestTarget");
assert.match(startedOpen, /auto destinationOpen = \[&\]/);
assert.match(startedOpen, /recovery->IsWorkSuppressed\(destination\) \|\| recovery->IsQuestTravelSuppressed\(destination\)/);
assert.match(startedOpen, /group_objective_progress::ForEachNearMember\(bot,/);
assert.match(startedOpen, /if \(memberOpen \|\| member == bot\)/);
assert.match(startedOpen, /MemberStartedShort\(true, status\.m_itemcount\[objective\]/);
assert.ok(startedOpen.indexOf("for (auto const& [questId, status] : bot->getQuestStatusMap())") <
    startedOpen.indexOf("ForEachNearMember"));
assert.match(choose, /bool const startedObjective = StartedObjectiveStillOpen\(bot, recovery\);/);

// SetBestTarget keep / started / gather preferences see near members.
const best = between(choose, "bool ChooseTravelTargetAction::SetBestTarget", "bool ChooseGroupTravelTargetAction::Execute");
const member = between(best, "auto memberObjective = [&]", "auto objectiveStillShort = [&]");
assert.match(member, /if \(groupCopy \|\| !objective/);
assert.match(member, /memberObjectiveCache/);
assert.match(best, /QuestObjectiveStarted\(bot, destination\) \|\| memberObjective\(destination, true\)/);
// Work / route suppression is still checked before any preference.
assert.match(best, /recovery->IsWorkSuppressed\(destination\)/);
assert.match(best, /recovery->IsQuestTravelSuppressed\(destination\)/);

// Grind: only the active objective creature is exempt; the filters stay.
const pick = between(grind, "Unit* GrindTargetValue::FindTargetForGrinding", "int GrindTargetValue::GetTargetingPlayerCount");
assert.match(pick, /AI_VALUE\(TravelTarget\*, "leader travel target"\)/);
assert.match(pick, /if \(travelTargetWorking \|\| travelTargetTraveling\)/);
assert.match(pick, /objective->GetEntry\(\) > 0 &&\s*group_objective_progress::AnyNearMemberShort/);
assert.match(pick, /HelpsActiveObjective\(activeObjectiveEntry, entry, true\);\s*if \(helpsActiveObjective\)\s*needForQuest = true;/);
assert.match(pick, /bool neededNonGrey = helpsActiveObjective;/);
assert.match(pick, /testbot_leveling::SkipGreyTarget\(true, testbotCfg, true, false, neededNonGrey\)/);
assert.match(pick, /!MaNGOS::XP::Gain\(bot, creature\) && urand\(0, 50\)/);
assert.ok(pick.indexOf("activeObjectiveEntry = objective") < pick.indexOf("for (std::list<ObjectGuid>::iterator tIter"));

// Grey trip rule: givers keep SkipGiver (checked before), solo unchanged.
const grey = between(testbot, "inline char const* GreyQuestTripRefused", "inline bool GreyTakerNear");
assert.ok(grey.indexOf("JudgeGreyQuestTravel(true, cfg, true, giver, distance)") < grey.indexOf("GreyObjectiveTripAllowed"));
assert.match(grey, /GreyObjectiveTripAllowed\(bot->GetGroup\(\) != nullptr, !giver,\s*group_objective_progress::AnyNearMemberShort\(bot, quest, objective->GetObjective\(\), true\)\)/);

// Grey clean-up keeps the quest of the group's objective trip only.
const clean = between(drop, "bool CleanQuestLogAction::Execute", "uint8 totalQuests = 0;");
assert.match(clean, /AI_VALUE\(TravelTarget\*, "leader travel target"\)/);
assert.match(clean, /KeepGreyQuestOfGroupTrip\(bot->GetGroup\(\) != nullptr, questId, activeTripQuest\)/);
assert.ok(clean.indexOf("KeepGreyQuestOfGroupTrip") < clean.indexOf("ai->DropQuest(questId)"));

console.log("PASS group objective progress: per-member baseline, recovery kept, remember/resume, selection, grind, grey trip and clean-up wiring");
