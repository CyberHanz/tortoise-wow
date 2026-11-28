// Run with node modules/mod-playerbots/tests/ClassQuestPriorityWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const root = path.join(__dirname, "..", "src", "playerbot");
const read = file => fs.readFileSync(path.join(root, file), "utf8");

const rule = read("ClassQuestPriority.h");
const choose = read("strategy/actions/ChooseTravelTargetAction.cpp");
const grey = read("TestbotLevelingWiring.h");

assert.match(rule, /kDetourYards = 120\.f/);
assert.match(rule, /kMissingSpellDetourYards = 40\.f/);
assert.match(rule, /if \(rewSpell && !knowsRewSpell\)/);
assert.match(rule, /if \(classHandIn\)\s*return true;/);
assert.match(rule, /ordinaryDist < 0\.f/);
assert.match(rule, /currentIsOrdinary && !missingRewardSpell/);
assert.match(rule, /if \(forced \|\| focusExcludesClass\)\s*return false;/);

assert.doesNotMatch(choose, /onlyClassQuest/);
assert.match(choose, /CLASS_QUEST_PRIORITY_20261121/);
assert.match(choose, /PreferClassPoint\(false, focusExcludes, point\.handIn, !point\.handIn/);
assert.match(choose, /!target->IsForced\(\) && !groupCopy && !movedTooFar/);
assert.match(choose, /quest->GetRequiredClasses\(\) & bot->getClassMask\(\)/);
assert.match(choose, /timedTurnIn\.find\(chosenQuest->GetQuestId\(\)\)/);
assert.match(choose, /focus\.find\(point\.questId\)/);

assert.match(grey, /CLASS_QUEST_PRIORITY_20261121[\s\S]*GetRequiredClasses\(\) & bot->getClassMask\(\)[\s\S]*QuestGiver\)\s*return nullptr;/);

console.log("PASS CLASS_QUEST_PRIORITY_20261121 wiring");
