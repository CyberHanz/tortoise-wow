const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const headerPath = path.join(root, "src", "playerbot", "QuestTakerPriority.h");
const strategyPath = path.join(root, "src", "playerbot", "strategy", "generic", "TravelStrategy.cpp");
const choosePath = path.join(root, "src", "playerbot", "strategy", "actions", "ChooseTravelTargetAction.cpp");
const valuesHeaderPath = path.join(root, "src", "playerbot", "strategy", "values", "QuestValues.h");
const valuesPath = path.join(root, "src", "playerbot", "strategy", "values", "QuestValues.cpp");
const contextPath = path.join(root, "src", "playerbot", "strategy", "values", "ValueContext.h");

function extractFunctions(text) {
    const results = [];
    const sig = /inline\s+(?:float|bool)\s+(\w+)\s*\(([^)]*)\)\s*\{/g;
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
        body = body.replace(/(\w+)\.find\(([^)]*)\)\s*!=\s*std::string::npos/g, "$1.indexOf($2) !== -1");
        body = body.replace(/QuestTravelFetchKind::(\w+)/g, '"$1"');
        body = body.replace(/([0-9]+\.[0-9]+)f/g, "$1");
        results.push({ name: match[1], params, body });
        sig.lastIndex = i;
    }
    return results;
}

function loadPolicy(headerText) {
    const constants = {};
    const constRe = /inline constexpr float (QUEST_\w+) = ([0-9.]+)f;/g;
    let found;
    while ((found = constRe.exec(headerText)))
        constants[found[1]] = found[2];

    let translated = headerText;
    for (const [name, value] of Object.entries(constants))
        translated = translated.split(name).join(value);

    const functions = extractFunctions(translated);
    const names = functions.map((fn) => fn.name);
    const expected = [
        "QuestTravelRelevance",
        "QuestTravelSourceIsOwnTurnIn",
        "IncludeInOwnTurnInSearch",
        "OwnTurnInMaySearchBeyondTakers",
        "QuestTurnInSkipsAllowRoll",
    ];
    if (names.join(",") !== expected.join(","))
        throw new Error("unexpected functions: " + names.join(", "));

    const source = functions.map((fn) => "function " + fn.name + "(" + fn.params + ") {" + fn.body + "}").join("\n");
    const policy = new Function(source + "\nreturn { " + names.join(", ") + " };")();
    policy.constants = constants;
    return policy;
}

const headerText = fs.readFileSync(headerPath, "utf8");
const strategyText = fs.readFileSync(strategyPath, "utf8");
const chooseText = fs.readFileSync(choosePath, "utf8");
const valuesHeader = fs.readFileSync(valuesHeaderPath, "utf8");
const valuesText = fs.readFileSync(valuesPath, "utf8");
const contextText = fs.readFileSync(contextPath, "utf8");
const policy = loadPolicy(headerText);

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}

function winner(candidates) {
    return candidates.filter((candidate) => candidate.active).sort((a, b) => b.relevance - a.relevance)[0];
}

const quest = policy.QuestTravelRelevance(false, false);
const taker = policy.QuestTravelRelevance(true, false);
const full = policy.QuestTravelRelevance(true, true);
const Taker = "Taker";
const Objective = "Objective";
const Giver = "Giver";

expect(policy.constants.QUEST_TRAVEL_RELEVANCE === "6.36", "ordinary quest constant is 6.36");
expect(policy.constants.QUEST_TAKER_RELEVANCE === "6.66", "turn-in constant is 6.66");
expect(policy.constants.QUEST_TAKER_FULL_LOG_RELEVANCE === "6.82", "full-log constant is 6.82");
expect(quest === 6.36, "ordinary quest travel stays 6.36");
expect(taker === 6.66, "own turn-in is 6.66");
expect(full === 6.82, "full log turn-in is 6.82");
expect(policy.QuestTravelRelevance(false, true) === quest, "a full log without a rewardable quest stays 6.36");

expect(winner([
    { name: "quest taker", relevance: taker, active: true },
    { name: "gather mining", relevance: 6.5, active: true },
    { name: "gather skinning", relevance: 6.5, active: true },
    { name: "quest", relevance: quest, active: true },
]).name === "quest taker", "Ravanne turn-in beats GatherMining and GatherSkinning");

expect(winner([
    { name: "mail", relevance: 6.6, active: true },
    { name: "quest taker", relevance: taker, active: true },
    { name: "quest", relevance: quest, active: true },
]).name === "quest taker", "Malurith turn-in beats Mail");

expect(winner([
    { name: "gather mining", relevance: 6.5, active: true },
    { name: "quest", relevance: quest, active: true },
]).name === "gather mining", "without a rewardable quest, mining stays above quest travel");

expect(winner([
    { name: "mail", relevance: 6.6, active: true },
    { name: "quest", relevance: quest, active: true },
]).name === "mail", "without a rewardable quest, mail stays above quest travel");

expect(winner([
    { name: "repair", relevance: 6.93, active: true },
    { name: "quest taker", relevance: full, active: true },
    { name: "money mail", relevance: 6.79, active: true },
]).name === "repair", "repair stays above a full-log turn-in");

expect(winner([
    { name: "quest taker", relevance: full, active: true },
    { name: "money mail", relevance: 6.79, active: true },
    { name: "money quest", relevance: 6.78, active: true },
    { name: "mail", relevance: 6.6, active: true },
    { name: "gather mining", relevance: 6.5, active: true },
]).name === "quest taker", "a full 20/20 log turn-in beats money-mail, mail and mining");

expect(winner([
    { name: "choose group", relevance: 6.65, active: true },
    { name: "quest taker", relevance: taker, active: true },
]).name === "quest taker", "own turn-in is above copying a group travel target");

expect(!policy.IncludeInOwnTurnInSearch(true, false, Taker), "Ravanne quest 35 is rewarded and is not searched");
expect(policy.IncludeInOwnTurnInSearch(true, true, Taker), "Ravanne quest 37 is her own QuestTaker");
expect(!policy.IncludeInOwnTurnInSearch(false, true, Taker), "Malurith quest 35 is not added to Ravanne's raised search");
expect(policy.IncludeInOwnTurnInSearch(true, true, Taker), "Malurith quest 35 is his own QuestTaker");
expect(policy.IncludeInOwnTurnInSearch(true, true, Taker) && policy.IncludeInOwnTurnInSearch(true, true, Taker), "a shared unrewarded quest stays eligible for each bot who can reward it");
expect(!policy.IncludeInOwnTurnInSearch(true, true, Objective), "own objectives stay off the raised search");
expect(!policy.IncludeInOwnTurnInSearch(true, true, Giver), "quest givers stay off the raised search");

const turnInSource = "and::{has strategy::rpg quest,has quest to turn in}";
const fullSource = "and::{has strategy::rpg quest,has quest to turn in,quest log full}";
const ordinarySource = "has strategy::rpg quest";
const moneySource = "and::{has strategy::rpg quest,should get money}";
expect(policy.QuestTravelSourceIsOwnTurnIn(turnInSource), "6.66 source is own turn-in");
expect(policy.QuestTravelSourceIsOwnTurnIn(fullSource), "6.82 source is own turn-in");
expect(!policy.QuestTravelSourceIsOwnTurnIn(ordinarySource), "ordinary quest travel is not own turn-in");
expect(!policy.QuestTravelSourceIsOwnTurnIn(moneySource), "money quest travel is not own turn-in");
expect(!policy.OwnTurnInMaySearchBeyondTakers(true), "an empty own turn-in does not fall back to objectives or a giver");
expect(policy.OwnTurnInMaySearchBeyondTakers(false), "ordinary quest travel may still search objectives and givers");
expect(policy.QuestTurnInSkipsAllowRoll(true, true), "full log with a rewardable quest skips the allow roll");
expect(!policy.QuestTurnInSkipsAllowRoll(true, false), "turn-in with free slots keeps the allow roll");
expect(!policy.QuestTurnInSkipsAllowRoll(false, true), "full log without a rewardable quest keeps the allow roll");

expect(strategyText.includes('{"val::and::{has strategy::rpg quest,has quest to turn in,quest log full}", "request quest travel target", QUEST_TAKER_FULL_LOG_RELEVANCE}'), "strategy registers the 6.82 trigger");
expect(strategyText.includes('{"val::and::{has strategy::rpg quest,has quest to turn in}", "request quest travel target", QUEST_TAKER_RELEVANCE}'), "strategy registers the 6.66 trigger");
expect(strategyText.includes('{"val::has strategy::rpg quest", "request quest travel target", QUEST_TRAVEL_RELEVANCE}'), "ordinary quest travel still uses 6.36");
expect(strategyText.includes('{"val::and::{has strategy::rpg quest,should get money}", "request quest travel target", 6.78f}'), "money quest travel stays 6.78");
expect(strategyText.includes("TravelDestinationPurpose::GatherMining, 6.5f"), "mining stays 6.50");
expect(strategyText.includes("TravelDestinationPurpose::GatherSkinning, 6.5f"), "skinning stays 6.50");
expect(strategyText.includes("TravelDestinationPurpose::GatherHerbalism, 6.5f"), "herbalism stays 6.50");
expect(strategyText.includes("TravelDestinationPurpose::GatherFishing, 6.5f"), "fishing stays 6.50");
expect(strategyText.includes("TravelDestinationPurpose::Mail, 6.6f"), "unconditional mail stays 6.60");
expect(strategyText.includes("TravelDestinationPurpose::Mail, 6.79f"), "money mail stays 6.79");
expect(strategyText.includes("TravelDestinationPurpose::Grind, 6.35f"), "grind stays 6.35");
expect(strategyText.includes('{"val::not::travel target active","choose group travel target", 6.65f}'), "group travel copy stays 6.65");
expect(strategyText.includes("TravelDestinationPurpose::Repair, 6.93f"), "repair stays 6.93");

expect(chooseText.includes("QuestTravelSourceIsOwnTurnIn(event.getSource())"), "Execute branches on the turn-in event source");
expect(chooseText.includes("IncludeInOwnTurnInSearch(true, travelerCanReward, QuestTravelFetchKind::Taker)"), "raised search calls the own-taker filter");
expect(chooseText.includes("!questStatus.m_rewarded && bot->CanRewardQuest"), "raised search uses this bot's CanRewardQuest");
expect(chooseText.includes("if (ownTurnIn)\n            break;"), "raised search does not walk group members");
expect(chooseText.includes("ClassifyMemberQuestFetch("), "ordinary group quest fetch is still present");
expect((chooseText.match(/OwnTurnInMaySearchBeyondTakers\(ownTurnIn\)/g) || []).length === 4, "giver, objective, fallback and plan searches are gated");
expect(chooseText.includes("if (QuestTurnInSkipsAllowRoll(selfCanReward, questLogFull))\n        return true;"), "full-log turn-in returns before the allow roll");
expect(chooseText.includes('return urand(1, 100) < 95;'), "ordinary quest allow roll stays 95%");
expect(chooseText.includes('return urand(1, 100) < 90;'), "money quest allow roll stays 90%");

const hasTurnIn = valuesText.slice(valuesText.indexOf("bool HasQuestToTurnInValue::Calculate()"), valuesText.indexOf("bool QuestLogFullValue::Calculate()"));
expect(hasTurnIn.includes("questStatus.m_rewarded"), "own turn-in value skips rewarded rows");
expect(hasTurnIn.includes("bot->CanRewardQuest(quest, false)"), "own turn-in value uses CanRewardQuest");
expect(!hasTurnIn.includes("group members"), "own turn-in value does not read party quests");
expect(valuesText.includes('return AI_VALUE(uint8, "free quest log slots") == 0;'), "full log is zero free slots, not the status-map size");
expect(valuesHeader.includes('BoolCalculatedValue(ai, "has quest to turn in"'), "has quest to turn in is declared");
expect(valuesHeader.includes('BoolCalculatedValue(ai, "quest log full"'), "quest log full is declared");
expect(contextText.includes('creators["has quest to turn in"]'), "has quest to turn in is registered");
expect(contextText.includes('creators["quest log full"]'), "quest log full is registered");

if (failed) {
    console.log(failed + " failed");
    process.exit(1);
}
console.log("all passed");
