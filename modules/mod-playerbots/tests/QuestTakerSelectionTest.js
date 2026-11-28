const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const headerPath = path.join(root, "src", "playerbot", "QuestTakerSelection.h");
const travelPath = path.join(root, "src", "playerbot", "TravelMgr.cpp");
const choosePath = path.join(root, "src", "playerbot", "strategy", "actions", "ChooseTravelTargetAction.cpp");

function extractFunctions(text) {
    const results = [];
    const sig = /inline\s+(?:bool|MemberQuestFetchResult)\s+(\w+)\s*\(([^)]*)\)\s*\{/g;
    let match;
    while ((match = sig.exec(text))) {
        let depth = 1;
        let i = sig.lastIndex;
        while (i < text.length && depth > 0) {
            if (text[i] === "{") depth++;
            else if (text[i] === "}") depth--;
            i++;
        }
        // FOLLOWER_TURNIN_V2_20261029: keep C++ default arguments ("bool x = false") as JS defaults.
        const params = match[2].split(",").map((param) => {
            const [decl, def] = param.split("=").map((part) => part.trim());
            const name = decl.split(/\s+/).pop();
            return def === undefined ? name : name + " = " + def;
        }).join(", ");
        const body = text.slice(sig.lastIndex, i - 1).replace(/MemberQuestFetchResult::(\w+)/g, '"$1"');
        results.push({ name: match[1], params, body });
        sig.lastIndex = i;
    }
    return results;
}

function loadPolicy(headerText) {
    // FOLLOWER_TURNIN_V2_20261029: the header also holds the bounded member taker
    // helpers; this test only loads the two original policy functions.
    const wanted = ["TravelerMaySelectQuestTaker", "ClassifyMemberQuestFetch"];
    const functions = extractFunctions(headerText).filter((fn) => wanted.includes(fn.name));
    if (functions.length !== 2)
        throw new Error("expected TravelerMaySelectQuestTaker and ClassifyMemberQuestFetch, found " + functions.length);
    const source = functions.map((fn) => "function " + fn.name + "(" + fn.params + ") {" + fn.body + "}").join("\n");
    const names = functions.map((fn) => fn.name).join(", ");
    return new Function(source + "\nreturn { " + names + " };")();
}

const policy = loadPolicy(fs.readFileSync(headerPath, "utf8"));
let failed = 0;

function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}

function travelerRewarded(status, questId) {
    return !!status[questId];
}

function fetchTakers(members, status) {
    const takers = [];
    for (const member of members) {
        for (const row of member.rows) {
            const memberCanReward = !row.rewarded && row.canReward;
            if (policy.ClassifyMemberQuestFetch(row.rewarded, memberCanReward, travelerRewarded(status, row.id)) === "Taker")
                takers.push(row.id);
        }
    }
    return takers;
}

function contains(ids, questId) {
    return ids.indexOf(questId) !== -1;
}

function selectNearest(takers, points, status) {
    const ordered = points.slice().sort((a, b) => a.distance - b.distance);
    for (const point of ordered) {
        if (!contains(takers, point.questId)) continue;
        if (!policy.TravelerMaySelectQuestTaker(travelerRewarded(status, point.questId))) continue;
        if (!point.groupCanTurnIn) continue;
        return point.questId;
    }
    return 0;
}

function selectCopied(points, status) {
    const ordered = points.slice().sort((a, b) => a.distance - b.distance);
    for (const point of ordered) {
        if (!policy.TravelerMaySelectQuestTaker(travelerRewarded(status, point.questId))) continue;
        if (!point.groupCanTurnIn) continue;
        return point.questId;
    }
    return 0;
}

const ravanne = { name: "Ravanne", rows: [{ id: 35, rewarded: true, canReward: false }, { id: 37, rewarded: false, canReward: true }] };
const malurith = { name: "Malurith", rows: [{ id: 35, rewarded: false, canReward: true }] };
const points = [{ questId: 35, distance: 100, groupCanTurnIn: true }, { questId: 37, distance: 278, groupCanTurnIn: true }];
const ravanneRewarded = { 35: true, 37: false };
const ravanneTakers = fetchTakers([ravanne, malurith], ravanneRewarded);

expect(!contains(ravanneTakers, 35), "Ravanne fetch excludes rewarded quest 35");
expect(contains(ravanneTakers, 37), "Ravanne fetch keeps open quest 37");
expect(!policy.TravelerMaySelectQuestTaker(true), "Ravanne IsActive rejects quest 35");
expect(policy.TravelerMaySelectQuestTaker(false), "Ravanne IsActive still allows quest 37");
expect(selectNearest(ravanneTakers, points, ravanneRewarded) === 37, "Ravanne selects quest 37 when quest 35 is closer");

const malurithRewarded = { 35: false, 37: false };
const malurithTakers = fetchTakers([malurith, ravanne], malurithRewarded);
expect(contains(malurithTakers, 35), "Malurith fetch keeps quest 35");
expect(policy.TravelerMaySelectQuestTaker(false), "Malurith IsActive allows quest 35");
expect(selectNearest(malurithTakers, points, malurithRewarded) === 35, "Malurith selects nearer quest 35");

const sharedRavanne = { rows: [{ id: 35, rewarded: false, canReward: true }] };
const sharedMalurith = { rows: [{ id: 35, rewarded: false, canReward: true }] };
const neitherRewarded = { 35: false };
const sharedTakers = fetchTakers([sharedRavanne, sharedMalurith], neitherRewarded);
expect(contains(sharedTakers, 35), "Shared unrewarded quest 35 stays in the group fetch");
expect(selectNearest(sharedTakers, [{ questId: 35, distance: 100, groupCanTurnIn: true }], neitherRewarded) === 35,
    "Group still travels to a quest neither bot has rewarded");

const incomplete = { rows: [{ id: 35, rewarded: false, canReward: false }] };
expect(policy.ClassifyMemberQuestFetch(false, false, false) === "Objectives",
    "Unrewarded incomplete quest stays on the objective path");
expect(contains(fetchTakers([incomplete, malurith], neitherRewarded), 35),
    "Ravanne still fetches a partner turn-in she has not rewarded");

expect(selectCopied(points, ravanneRewarded) === 37, "Copied group target skips rewarded quest 35 and keeps quest 37");
expect(selectCopied([{ questId: 35, distance: 100, groupCanTurnIn: true }], ravanneRewarded) === 0,
    "Copied quest 35 alone is not a target for Ravanne");
expect(selectCopied([{ questId: 35, distance: 100, groupCanTurnIn: true }], malurithRewarded) === 35,
    "Copied quest 35 remains a target for Malurith");

expect(policy.ClassifyMemberQuestFetch(true, false, false) === "Skip", "Rewarded row is skipped before CanRewardQuest");
expect(policy.ClassifyMemberQuestFetch(false, true, false) === "Taker", "Repeatable or unrewarded completable quest is still a taker");

const travel = fs.readFileSync(travelPath, "utf8");
const choose = fs.readFileSync(choosePath, "utf8");
const takerAt = travel.indexOf("TravelerMaySelectQuestTaker(bot->GetQuestRewardStatus(GetQuestId()))");
const groupAt = travel.indexOf('following party,can turn in quest npc::');
expect(takerAt !== -1 && groupAt !== -1 && takerAt < groupAt, "IsActive checks the quest reward before the group turn-in");
expect(travel.indexOf("TravelerMaySelectQuestTaker") === takerAt, "IsActive reward check is only on the taker path");
expect(choose.includes("!memberRowRewarded && player->CanRewardQuest"), "Fetch does not call CanRewardQuest on a rewarded row");
// FOLLOWER_TURNIN_V2_20261029: the traveler reward status is read once into
// travelerRewarded; the 4th argument is false unless the bounded TESTBOT-leader
// exception (BoundedMemberTakerTest) says the offer is due.
expect(choose.includes("bool const travelerRewarded = bot->GetQuestRewardStatus(questId);") &&
    choose.includes("ClassifyMemberQuestFetch(memberRowRewarded, memberCanReward, travelerRewarded, memberOfferDue)"),
    "Fetch classifies a QuestTaker with the traveler reward status");
expect(policy.ClassifyMemberQuestFetch(false, true, true) === "Skip" && policy.ClassifyMemberQuestFetch(false, true, true, false) === "Skip",
    "Rewarded traveler without a due bounded offer still skips the taker (old loop guard)");

if (failed) {
    console.log(failed + " failed");
    process.exit(1);
}
console.log("all passed");
