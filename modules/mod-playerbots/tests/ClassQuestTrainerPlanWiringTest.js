// Run with node modules/mod-playerbots/tests/ClassQuestTrainerPlanWiringTest.js.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const root = path.join(__dirname, "..", "src", "playerbot");
const read = file => fs.readFileSync(path.join(root, file), "utf8");

const plan = read("ClassQuestTrainerPlan.h");
const planCpp = read("ClassQuestTrainerPlan.cpp");
const travel = read("TravelMgr.cpp");
const values = read("strategy/values/TravelValues.cpp");
const choose = read("strategy/actions/ChooseTravelTargetAction.cpp");
const chooseH = read("strategy/actions/ChooseTravelTargetAction.h");
const trainer = read("strategy/values/TrainerValues.cpp");
const quests = read("strategy/values/QuestValues.cpp");
const strategy = read("strategy/generic/TravelStrategy.cpp");
const triggers = read("strategy/triggers/TravelTriggers.cpp");
const triggerCtx = read("strategy/triggers/TriggerContext.h");
const valueCtx = read("strategy/values/ValueContext.h");
const learn = read("strategy/actions/TrainerAction.cpp");

assert.match(plan, /CLASS_QUEST_TRAINER_PLAN_20261121/);
assert.match(plan, /kInterruptCooldownSeconds = 600/);
assert.match(plan, /kMinTargetAgeSeconds = 120/);
assert.match(plan, /kTrainerNearbyYards = 800/);
assert.match(plan, /kTrainerUsefulYards = 2000/);
assert.match(plan, /kCheapSpellCopper = 1000/);
assert.match(plan, /if \(nearbyTurnIn\)\s*return false;/);
assert.match(plan, /return affordableCount > 0 && moneyAfterReserves >= cheapestCost;/);

assert.match(travel, /free quest log slots"\) < 1/);
assert.doesNotMatch(travel, /free quest log slots"\) < (?:5|10)/);

assert.match(values, /CanAffordPartialTraining\(money, cheapest, affordable\)/);
assert.match(values, /if \(!AI_VALUE2\(bool, "has all money for", \(uint32\)budgetType\)\)/);
assert.match(trainer, /NoteSpellCost\(spell->spellCost/);
assert.match(trainer, /HasRealPlayerMaster\(\)/);
assert.match(trainer, /TRAINER_TYPE_CLASS/);
assert.match(trainer, /GetTrainerSpellState/);
assert.match(choose, /TrainerSearchYards\(affordable, cheapest\)/);
assert.match(choose, /searchYards <= 0\.f/);
assert.match(choose, /SearchMaxDistance\(FacilityTravelLimitApplies/);
assert.match(strategy, /GateTravelRequest\(hasTarget, key, mayClass, mayTrainer\)/);
assert.match(strategy, /ReadTravelInterrupt\(ai\)/);
assert.match(choose, /class quest interrupt at/);
assert.match(choose, /trainer interrupt at/);
assert.match(chooseH, /RequestNamedTravelTargetAction[\s\S]*isUseful\(\) override/);
assert.match(chooseH, /RequestQuestTravelTargetAction[\s\S]*isUseful\(\) override/);

assert.match(quests, /NearbyClassQuestGiverValue::Calculate/);
assert.match(quests, /GetRequiredClasses\(\) & classMask/);
assert.match(quests, /CanTakeQuest\(quest, false\)/);
assert.match(quests, /free quest log slots"\) < 1/);
assert.match(valueCtx, /nearby class quest giver/);
assert.match(valueCtx, /nearby class trainer/);
assert.match(triggerCtx, /has nearby quest taker/);
assert.match(triggers, /2 \* MINUTE \* IN_MILLISECONDS/);
assert.match(triggers, /TRAVEL_STATUS_TRAVEL && status != TravelStatus::TRAVEL_STATUS_READY/);
assert.match(triggers, /IsForced\(\) \|\| target->IsGroupCopy\(\)/);
assert.match(planCpp, /status == uint8\(TravelStatus::TRAVEL_STATUS_READY\) \|\| status == uint8\(TravelStatus::TRAVEL_STATUS_TRAVEL\)/);

assert.match(learn, /free money for", \(uint32\)NeedMoneyFor::spells\) < cost/);
assert.match(learn, /autoTrainSpells != "free"/);
assert.doesNotMatch(plan, /TeleportTo/);
assert.doesNotMatch(planCpp, /TeleportTo|CompleteQuest|learnSpell/);
assert.doesNotMatch(plan, /IsOrganic/);

console.log("PASS CLASS_QUEST_TRAINER_PLAN_20261121 wiring");
