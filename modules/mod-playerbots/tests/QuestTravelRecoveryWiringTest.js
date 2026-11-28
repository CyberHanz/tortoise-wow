// Source wiring test for QUEST_TRAVEL_RECOVERY_20261016.
// Run: node tests/QuestTravelRecoveryWiringTest.js
// The behaviour itself is covered by QuestTravelRecoveryTest.cpp; this checks
// that the call sites use it, and that nothing else was touched.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const read = (...parts) => fs.readFileSync(path.join(root, "src", "playerbot", ...parts), "utf8");

const choose = read("strategy", "actions", "ChooseTravelTargetAction.cpp");
const moveTo = read("strategy", "actions", "MoveToTravelTargetAction.cpp");
const mgr = read("TravelMgr.cpp");
const mgrH = read("TravelMgr.h");
const strategy = read("strategy", "generic", "TravelStrategy.cpp");
const header = read("QuestTravelRecovery.h");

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

// --- Problem 1: the shared quest block ---
const execute = body(choose, "bool ChooseTravelTargetAction::Execute(Event& event)");
expect(execute.includes('AI_VALUE2(bool, "manual bool", "future travel turn in only")'), "Execute reads which kind of quest search it consumes");
expect(/if \(searchRan && turnInOnlySearch\)\s*travelTarget->NoteTurnInSearchFailed\(\);/.test(execute) &&
    /if \(quest_travel_recovery::FailedSearchBlocksQuestTravel\(turnInOnlySearch\)\)\s*SET_AI_VALUE2\(bool, "no active travel destinations", futureTravelPurpose, true\);/.test(execute),
    "a failed hand-in-only search backs off instead of setting the quest block");
expect((execute.match(/"no active travel destinations", futureTravelPurpose, true/g) || []).length === 1, "the quest block is set in exactly one place");
expect(execute.includes("travelTarget->NoteTurnInSearchSelected()"), "a selected hand-in target clears the back-off");

const request = body(choose, "bool RequestQuestTravelTargetAction::Execute(Event& event)");
expect(request.includes("recovery->IsTurnInSearchBackingOff()"), "the request reads the hand-in back-off");
expect(/if \(boundedTurnIn && turnInBackoff\)\s*return false;/.test(request) && request.includes("ownTurnInRequest && !turnInBackoff"),
    "the autonomous hand-in trigger waits during back-off while ordinary quest requests still run");
expect((request.match(/IsQuestStepSuppressed\(questId, quest_travel_recovery::Kind::Taker\)/g) || []).length === 2, "own and group quest takers skip suppressed takers");
expect(request.includes("quest_travel_recovery::MayUseTurnInOnlySearch(turnInBackoff, !handInOnly.empty())"), "turn-in-only narrowing respects the back-off");
expect(request.includes('SET_AI_VALUE2(bool, "manual bool", "future travel turn in only", turnInOnly);'), "every quest search records whether it was hand-in only");
expect(request.indexOf('"future travel turn in only"') > request.indexOf("std::async"), "the flag is recorded after the search is built, from the final turnInOnly");
expect(!/std::async[\s\S]*recovery->/.test(request.slice(request.indexOf("std::async"), request.indexOf("search_started"))),
    "the asynchronous search never touches the per-bot recovery state");
expect((request.match(/IsQuestStepSuppressed\(step\.questId/g) || []).length === 3, "LLM plan steps skip suppressed points, native search runs instead");

// --- Problem 2: per-bot route failure memory ---
const setBest = body(choose, "bool ChooseTravelTargetAction::SetBestTarget(");
expect(setBest.includes('AI_VALUE(TravelTarget*, "travel target")'), "SetBestTarget reads the persistent travel target memory");
expect(setBest.includes("!target->IsForced() && recovery && recovery->IsQuestTravelSuppressed(destination)"), "suppressed quest points are skipped unless forced");
expect(setBest.indexOf("IsQuestTravelSuppressed") < setBest.indexOf("isEnemyHomeZoneFor"), "suppression is checked before the other per-point checks");

expect(/bool const remembered = target->NoteQuestTravelFailure\(\s*quest_travel_recovery::Failure::Unreachable, "unreachable"\);/.test(moveTo) &&
    /if \(RouteFailureShouldExpire\(true,\s*remembered\)\)/.test(moveTo) &&
    /SetStatus\(TravelStatus::TRAVEL_STATUS_EXPIRED\)/.test(moveTo) &&
    /SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\)/.test(moveTo) &&
    /target->SetForced\(false\);/.test(moveTo),
    "move retry limit notes unreachable before forced is cleared; expire only when remembered");
expect((moveTo.match(/NoteQuestTravelFailure/g) || []).length === 1, "MoveToTravelTargetAction counts only the retry limit");

const checkStatus = body(mgr, "void TravelTarget::CheckStatus(");
expect(checkStatus.includes("quest_travel_recovery::IsStalledTrip(travelStartDistance, Distance(bot))"), "an expired budget is checked for progress");
expect(checkStatus.includes("quest_travel_recovery::IsInterruption("), "combat, death, taxi/transport and pending loot are not route failures");
{
    const expiry = checkStatus.slice(checkStatus.indexOf('"status_time_exceeded"'));
    expect(expiry.indexOf("Failure::Stalled") >= 0 && expiry.indexOf("Failure::Stalled") < expiry.indexOf("SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED)"),
        "stalled is noted on budget expiry, before the status changes");
}
// QUEST_TAKER_DEADZONE_20261020
expect(checkStatus.includes("!stalled && !bot->IsMoving() && GetQuestTravelKey(tDestination, deadzoneKey)"), "deadzone needs a stopped bot, never overlaps stalled");
expect(checkStatus.includes("quest_travel_recovery::IsDeadzoneTrip(deadzoneKey.kind, travelStartDistance, Distance(bot))"), "deadzone uses the giver/taker kind and trip progress");
{
    const expiry = checkStatus.slice(checkStatus.indexOf('"status_time_exceeded"'));
    const dz = expiry.indexOf("Failure::Deadzone");
    expect(dz >= 0 && dz > expiry.indexOf("if (!interrupted)") && dz < expiry.indexOf("SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED)"),
        "deadzone is noted on budget expiry, behind the interruption check");
}
// QUEST_TAKER_CONDITION_20261122: the third note is the taker condition failure (F5b), outside the expiry branch.
expect((checkStatus.match(/NoteQuestTravelFailure\(quest_travel_recovery::Failure::/g) || []).length === 3 &&
    (checkStatus.match(/NoteQuestTravelFailure\(quest_travel_recovery::Failure::ConditionFalse, "condition_false"\)/g) || []).length === 1 &&
    /if \(stalled\)\s*NoteQuestTravelFailure\(quest_travel_recovery::Failure::Stalled, "stalled"\);\s*else\s*NoteQuestTravelFailure\(quest_travel_recovery::Failure::Deadzone, "deadzone"\);/.test(checkStatus),
    "CheckStatus records exactly one of the two mutually exclusive expiry failures");
const release = body(mgr, "bool TravelTarget::ReleaseLeashedOwnTarget(");
expect(/NoteQuestTravelFailure\(quest_travel_recovery::Failure::Unreachable, "free_move"\);\s*SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\);/.test(release),
    "the independent free-move failure is recorded before cooldown");
expect(checkStatus.includes("NoteQuestTravelArrival();"), "arrival clears the record");
expect(!checkStatus.includes("COOLDOWN);\n            NoteQuestTravelFailure"), "condition/destination cooldown (quest finished, target gone) is never a failure");

const failure = body(mgr, "bool TravelTarget::NoteQuestTravelFailure(");
expect(failure.includes("groupMember || forced || ai->HasRealPlayerMaster()"), "group copies, forced trips and real-player trips are never remembered");
expect(/return false;/.test(failure) && /return true;/.test(failure), "NoteQuestTravelFailure reports whether memory recorded");
expect(!/CharacterDatabase|WorldDatabase|PQuery|Execute\(/.test(failure + body(mgr, "void TravelTarget::NoteTurnInSearchFailed(")), "no database access");

const copy = body(mgr, "void TravelTarget::CopyTarget(");
expect(/sameDestination = target->tDestination == tDestination;[\s\S]*samePoint = sameDestination && \(target->wPosition == wPosition \|\|\s*\(target->wPosition && wPosition && \*target->wPosition == \*wPosition\)\);/.test(copy) &&
    /if \(!samePoint\)\s*\{\s*moveRetryCount = 0;\s*moveAttemptDistance = -1\.f;\s*\}/.test(copy) &&
    (copy.match(/moveRetryCount\s*=/g) || []).length === 1,
    "a different destination or point clears movement retries, while the same point keeps them");
expect(!copy.includes("questTravelRecovery"), "CopyTarget does not copy or reset the recovery state");
expect(mgr.includes("travelStartDistance = (wPosition && bot) ? Distance(bot) : 0.0f;"), "travel start distance recorded when TRAVEL starts");
expect(mgrH.includes("quest_travel_recovery::State questTravelRecovery;"), "state lives on the travel target");

// --- Untouched: priorities, level guard, no teleports/rewards ---
expect(!strategy.includes("QUEST_TRAVEL_RECOVERY"), "TravelStrategy priorities untouched");
expect(mgr.includes("constexpr int32 questAreaLevelMargin = 5;"), "quest area level margin stays 5");
// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119: measured at the group gate level.
expect(mgr.includes("if (!info.HasFocusQuest() && IsLocationClearlyTooHigh(position, gateLevel))"), "level guard still applied to every purpose");
const patchedBits = [header, failure, body(mgr, "void TravelTarget::NoteTurnInSearchFailed(")].join("\n");
expect(!/TeleportTo|RewardQuest|CompleteQuest|SetQuestStatus|AddQuest/.test(patchedBits), "no teleport, reward, completion or quest status change");
expect(!/llm|Llm|Ollama/.test(header), "recovery logic has no LLM dependency");

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
