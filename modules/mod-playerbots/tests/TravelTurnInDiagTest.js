const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const headerPath = path.join(root, "src", "playerbot", "TravelTurnInDiag.h");
const diagHeaderPath = path.join(root, "src", "playerbot", "QuestLevelingDiag.h");
const diagPath = path.join(root, "src", "playerbot", "QuestLevelingDiag.cpp");
const choosePath = path.join(root, "src", "playerbot", "strategy", "actions", "ChooseTravelTargetAction.cpp");
const movePath = path.join(root, "src", "playerbot", "strategy", "actions", "MoveToTravelTargetAction.cpp");
const movementPath = path.join(root, "src", "playerbot", "strategy", "actions", "MovementActions.cpp");
const strategyPath = path.join(root, "src", "playerbot", "strategy", "generic", "TravelStrategy.cpp");

function extractFunctions(text) {
    const results = [];
    const sig = /inline\s+(?:std::string|uint32)\s+(\w+)\s*\(([^)]*)\)\s*\{/g;
    let match;
    while ((match = sig.exec(text))) {
        let depth = 1;
        let i = sig.lastIndex;
        while (i < text.length && depth > 0) {
            if (text[i] === "{") depth++;
            else if (text[i] === "}") depth--;
            i++;
        }
        const params = match[2].split(",").map((param) => param.trim().split(/\s+/).pop().replace("&", "")).join(", ");
        let body = text.slice(sig.lastIndex, i - 1);
        body = body.replace(/std::string\s+(\w+)\s*;/g, "let $1 = '';");
        body = body.replace(/!(\w+)\.empty\(\)/g, "!($1.length === 0)");
        body = body.replace(/(\w+)\.empty\(\)/g, "$1.length === 0");
        body = body.replace(/(\w+)\.rfind\("([^"]+)",\s*0\)\s*==\s*0/g, '$1.indexOf("$2") === 0');
        body = body.replace(/uint32\s+(\w+)\s*=/g, "let $1 =");
        body = body.replace(/(\d+)u/g, "$1");
        results.push({ name: match[1], params, body });
        sig.lastIndex = i;
    }
    return results;
}

const headerText = fs.readFileSync(headerPath, "utf8");
const functions = extractFunctions(headerText);
const names = functions.map((fn) => fn.name);
const expected = ["TravelGroupBlockReason", "TravelApplyChannel", "TravelMoveChannel"];
if (names.join(",") !== expected.join(","))
    throw new Error("unexpected functions: " + names.join(", "));

const source = functions.map((fn) => "function " + fn.name + "(" + fn.params + ") {" + fn.body + "}").join("\n");
const policy = new Function(source + "\nreturn { " + names.join(", ") + " };")();

const diagHeader = fs.readFileSync(diagHeaderPath, "utf8");
const diagText = fs.readFileSync(diagPath, "utf8");
const chooseText = fs.readFileSync(choosePath, "utf8");
const moveText = fs.readFileSync(movePath, "utf8");
const movementText = fs.readFileSync(movementPath, "utf8");
const strategyText = fs.readFileSync(strategyPath, "utf8");

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}

expect(policy.TravelGroupBlockReason(false, false, false, false) === "", "No group strategy has no move reason");
expect(policy.TravelGroupBlockReason(true, false, false, false) === "follow", "Follow is its own reason");
expect(policy.TravelGroupBlockReason(false, true, false, false) === "stay", "Stay is its own reason");
expect(policy.TravelGroupBlockReason(false, false, true, false) === "wander", "Wander is its own reason");
expect(policy.TravelGroupBlockReason(false, false, false, true) === "guard", "Guard is its own reason");
expect(policy.TravelGroupBlockReason(true, true, false, true) === "follow+stay+guard", "Every active group strategy is named");

expect(policy.TravelApplyChannel(true, "ok") === 5, "Active taker uses its own slot");
expect(policy.TravelApplyChannel(false, "empty") === 6, "Empty search uses its own slot");
expect(policy.TravelApplyChannel(false, "moved") === 7, "Moved search uses its own slot");
expect(policy.TravelApplyChannel(false, "can_turn_in") === 8, "Inactive taker uses its own slot");
expect(policy.TravelApplyChannel(false, "hostile") === 8, "Hostile stays with the inactive slot");
expect(policy.TravelApplyChannel(true, "enemy_zone") === 9, "Enemy zone uses its own slot");
expect(policy.TravelApplyChannel(true, "area_level") === 18, "Area level uses its own slot");
expect(policy.TravelApplyChannel(false, "none") === 19, "Unclassified search uses its own slot");
expect(policy.TravelApplyChannel(false, "not_taker") === 20, "Non-taker uses its own slot");

expect(policy.TravelMoveChannel("follow") === 10, "Follow move uses its own slot");
expect(policy.TravelMoveChannel("follow+stay") === 10, "Combined follow stays on the follow slot");
expect(policy.TravelMoveChannel("stay") === 11, "Stay move uses its own slot");
expect(policy.TravelMoveChannel("wander") === 12, "Wander move uses its own slot");
expect(policy.TravelMoveChannel("guard") === 13, "Guard move uses its own slot");
expect(policy.TravelMoveChannel("loot") === 14, "Available loot uses its own slot");
expect(policy.TravelMoveChannel("loot_pending") === 15, "Pending loot uses its own slot");
expect(policy.TravelMoveChannel("free_move") === 16, "Free move uses its own slot");
expect(policy.TravelMoveChannel("empty_path") === 17, "Empty path uses its own slot");

const slots = [
    policy.TravelApplyChannel(true, "ok"),
    policy.TravelApplyChannel(false, "empty"),
    policy.TravelApplyChannel(false, "moved"),
    policy.TravelApplyChannel(false, "can_turn_in"),
    policy.TravelApplyChannel(true, "enemy_zone"),
    policy.TravelApplyChannel(true, "area_level"),
    policy.TravelMoveChannel("follow"),
    policy.TravelMoveChannel("stay"),
    policy.TravelMoveChannel("wander"),
    policy.TravelMoveChannel("guard"),
    policy.TravelMoveChannel("loot"),
    policy.TravelMoveChannel("loot_pending"),
    policy.TravelMoveChannel("free_move"),
    policy.TravelMoveChannel("empty_path"),
];
expect(new Set(slots).size === slots.length, "Apply and move reasons do not share a throttle slot");

expect(headerText.includes("TRAVEL_TURNIN_DIAG_INTERVAL_MS = 10000"), "Logging interval is 10 seconds");
expect(diagHeader.includes("kFocusRavanne") === false, "Focus guids stay in the diag source");
expect(diagText.includes("uint32 const kFocusRavanne = 970;"), "Ravanne guid 970");
expect(diagText.includes("uint32 const kFocusMalurith = 2190;"), "Malurith guid 2190");
expect(diagText.includes("IsFocusBot(bot->GetGUIDLow())"), "Apply and move logs are focus-only");
expect(diagText.includes("TRAVEL_TURNIN_DIAG_INTERVAL_MS"), "Logs use the shared interval");
expect(diagText.includes("[TravelApply]"), "TravelApply is written to the diag log");
expect(diagText.includes("[TravelMove]"), "TravelMove is written to the diag log");
expect(diagText.includes("GetPurpose() != TravelDestinationPurpose::QuestTaker"), "Move logs require a QuestTaker target");

expect(chooseText.includes('futureTravelPurposeName == "quest"'), "A failed quest search logs TravelApply");
expect(chooseText.includes('notePoint(false, "moved"'), "Moving too far is recorded");
expect(chooseText.includes('notePoint(true, "enemy_zone"'), "Enemy zone is recorded as active but not applied");
expect(chooseText.includes('notePoint(true, "area_level"'), "Area level is recorded as active but not applied");
expect(chooseText.includes("TakerInactiveClause"), "An inactive taker keeps its clause");
expect(chooseText.includes('active ? "ok" : QuestLevelingDiag::TakerInactiveClause'), "An applied taker is checked again");
expect(chooseText.includes("return hasTarget;"), "Selection still returns the same result");

const groupAt = moveText.indexOf('if (!travelTarget->IsForced())');
const groupReturn = moveText.indexOf("return false;", groupAt);
expect(groupAt !== -1 && groupReturn !== -1 && moveText.indexOf("LogTravelMoveTarget", groupAt) < groupReturn,
    "Group refusal is logged and still returns false");
expect(moveText.includes('HasStrategy("follow"') && moveText.includes('HasStrategy("stay"') &&
    moveText.includes('HasStrategy("wander"') && moveText.includes('HasStrategy("guard"'),
    "Group gate still requires follow, stay, wander or guard");
expect(moveText.includes('LogTravelMoveTarget(bot, "loot_pending"'), "Pending loot is named");
expect(moveText.includes('LogTravelMoveTarget(bot, "loot"'), "Available loot is named");
expect(moveText.includes('LogTravelMoveTarget(bot, "free_move"'), "Free-move refusal is named");

const pathAt = movementText.indexOf("IsDistanceGreaterThan(totalDistance, maxDist * 3)");
const pathLog = movementText.indexOf('LogTravelMoveTarget(bot, "empty_path"', pathAt);
const pathReturn = movementText.indexOf("return false;", pathLog);
expect(pathAt !== -1 && pathLog !== -1 && pathReturn !== -1 && pathLog < pathReturn,
    "Empty path is logged inside the existing distance stop");
expect(movementText.includes("ai->StopMoving();"), "Empty path still stops the bot");

expect(strategyText.includes("QUEST_TAKER_FULL_LOG_RELEVANCE"), "Full-log turn-in priority is unchanged");
expect(strategyText.includes("QUEST_TAKER_RELEVANCE"), "Turn-in priority is unchanged");
expect(strategyText.includes("QUEST_TRAVEL_RELEVANCE"), "Ordinary quest priority is unchanged");
expect(!strategyText.includes("TravelApply") && !strategyText.includes("TravelMove"), "Strategy priorities were not edited");

if (failed) {
    console.log(failed + " failed");
    process.exit(1);
}
console.log("all passed");
