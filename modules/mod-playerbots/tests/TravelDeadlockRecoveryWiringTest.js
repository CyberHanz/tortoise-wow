// Source wiring test for TRAVEL_DEADLOCK_RECOVERY_20261024.
// Run: node tests/TravelDeadlockRecoveryWiringTest.js
// The behaviour itself is covered by TravelDeadlockRecoveryTest.cpp; this checks
// that the call sites use it and that the existing recovery stays in place.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const read = (...parts) => fs.readFileSync(path.join(root, "src", "playerbot", ...parts), "utf8");

const choose = read("strategy", "actions", "ChooseTravelTargetAction.cpp");
const hunter = read("strategy", "hunter", "HunterActions.cpp");
const mgr = read("TravelMgr.cpp");
const mgrH = read("TravelMgr.h");
const cfgH = read("PlayerbotAIConfig.h");
const cfg = read("PlayerbotAIConfig.cpp");
const conf = read("aiplayerbot.conf.dist.in");
const header = read("TravelDeadlockRecovery.h");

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

// Config: default off, documented.
expect(/bool travelDeadlockRecovery = false;/.test(cfgH), "config field defaults to off");
expect(/travelDeadlockRecovery = config\.GetBoolDefault\("AiPlayerbot\.TravelDeadlockRecovery", false\);/.test(cfg), "config read with default off");
expect(/# AiPlayerbot\.TravelDeadlockRecovery = 0/.test(conf), "option documented in the conf template");

// Request gate.
const request = body(choose, "bool RequestTravelTargetAction::isUseful()");
const gate = request.indexOf("sPlayerbotAIConfig.travelDeadlockRecovery");
expect(gate > 0, "request gate is in RequestTravelTargetAction::isUseful");
expect(gate > request.indexOf('AI_VALUE(bool, "travel target active")') && gate > request.indexOf('AI_VALUE(bool, "can move around")'),
    "request gate runs after the cheap existing checks");
expect(gate < request.indexOf("!isAllowed()"), "request gate runs before isAllowed");
expect(/IsLeashExemptNamedRequest\(getQualifier\(\)\)/.test(request) && /dynamic_cast<RequestNamedTravelTargetAction const\*>\(this\)/.test(request),
    "exemption only for named requests");
expect(/group->IsLeader\(bot->GetObjectGuid\(\)\)/.test(request), "group leader is never gated");
expect(/NoteEvent\(travel_deadlock_recovery::FollowerRequestSkipped\)/.test(request), "skipped request is counted");
expect(!/TRAVEL_DEADLOCK_RECOVERY_20261024/.test(body(choose, "bool ChooseGroupTravelTargetAction::isUseful()")), "group copy is not touched");

// Route memory.
const failure = body(mgr, "bool TravelTarget::NoteQuestTravelFailure(");
expect(/if \(!bot \|\| !ai \|\| groupMember \|\| forced \|\| ai->HasRealPlayerMaster\(\)\)\s*return false;/.test(failure), "existing exemptions stay first");
expect(/if \(!GetQuestTravelKey\(tDestination, key\)\)\s*return NoteNonQuestRouteFailure\(reason\);/.test(failure), "only the no-quest-key branch is new");
expect(/questTravelRecovery\.memory\.Note\(key, failure/.test(failure), "quest memory note unchanged");
expect(/return true;/.test(failure), "quest memory path reports remembered");
const nonQuest = body(mgr, "bool TravelTarget::NoteNonQuestRouteFailure(char const* reason)");
expect(/sPlayerbotAIConfig\.travelDeadlockRecovery/.test(nonQuest), "route memory behind the config");
expect(/IsClassTrainerTravel\(\)/.test(nonQuest), "class trainer never remembered");
expect(/workRecovery\.memory\.NoteFailure\(key, WorldTimer::getMSTime\(\), settings\)/.test(nonQuest), "uses the existing work memory");
expect(/LogQuestTravelRecovery\(bot\)/.test(nonQuest), "per bot line only for focus / pinned bots");
expect(/return false;/.test(nonQuest) && /return true;/.test(nonQuest), "NoteNonQuestRouteFailure reports whether memory recorded");
expect(/bool NoteNonQuestRouteFailure\(char const\* reason\);/.test(mgrH), "helper declared");
expect(/#include "TravelDeadlockRecovery.h"/.test(mgrH), "header included");

// Leash release diagnostics.
const release = body(mgr, "bool TravelTarget::ReleaseLeashedOwnTarget()");
expect(release.indexOf("NeedsLeashedRelease()") < release.indexOf("NoteEvent("), "diagnostics only after a real release");
expect(/LeashReason\(followerLeash\)/.test(release), "release names follower_leash / free_move_blocked");
expect(/NoteQuestTravelFailure\(quest_travel_recovery::Failure::Unreachable, "free_move"\);\s*SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\);/.test(release),
    "release still records and cools down as before");

// Aggregate summary.
const note = body(mgr, "void ai::travel_deadlock_recovery::NoteEvent(Counter counter)");
expect(/AGGREGATE_WINDOW_SEC/.test(note) && /\[TravelDeadlock\] event=summary/.test(note), "one aggregated summary line");
expect(/constexpr std::uint32_t AGGREGATE_WINDOW_SEC = 300;/.test(header), "summary at most every 5 minutes");

// Feed pet.
const feed = body(hunter, "bool FeedPetAction::Execute(Event& event)");
expect(/GetMaxPower\(POWER_HAPPINESS\)/.test(feed), "feed pet fills happiness to the maximum");
expect(!/SetPower\(POWER_HAPPINESS, HAPPINESS_LEVEL_SIZE \* 2\);/.test(feed), "feed pet no longer stops at the HAPPY threshold");

// Existing markers stay.
for (const marker of ["QUEST_TRAVEL_RECOVERY_20261016", "TRAVEL_WORK_RECOVERY_20261018", "QUEST_TAKER_DEADZONE_20261020", "QUEST_CYCLE_20261022"])
    expect(mgr.includes(marker), marker + " still in TravelMgr.cpp");

if (failed) {
    console.log(failed + " failed");
    process.exit(1);
}
console.log("all passed");
