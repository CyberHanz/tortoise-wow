const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");

const root = path.join(__dirname, "../src/playerbot");
const read = name => fs.readFileSync(path.join(root, name), "utf8");
const mgr = read("TravelMgr.cpp");
const choose = read("strategy/actions/ChooseTravelTargetAction.cpp");

const gate = mgr.slice(mgr.indexOf("bool TravelTarget::GenericBotCreatureWorkFixApplies"),
    mgr.indexOf("creature_work::Point CreatureWorkPoint"));
assert.match(gate, /QuestObjectiveTravelDestination/);
assert.match(gate, /GetEntry\(\) > 0/);
assert.match(gate, /groupMember \|\| forced/);
assert.match(gate, /HasRealPlayerMaster/);
assert.match(gate, /mapType == MAP_COMMON/);
assert.match(gate, /map->GetInstanceId\(\) < RESERVED_INSTANCES_LAST && !bot->InBattleGround\(\)/);
assert.doesNotMatch(gate, /Organic|Account|TESTBOT/);

const observation = mgr.slice(mgr.indexOf("bool TravelTarget::CheckCreatureWork"),
    mgr.indexOf("organic_quest::StepKind TravelTarget::GetStepKind"));
assert.equal((observation.match(/Cell::VisitAllObjects/g) || []).length, 1);
assert.match(observation, /NeedsPresenceQuery[\s\S]*Cell::VisitAllObjects\(bot, search, radius, true\)/);
assert.doesNotMatch(observation, /GetRespawnTime|std::mutex/);
assert.match(observation, /VisitMapPointsWhile/);
assert.match(mgr, /ownStatusCheck && !groupMember/);
assert.equal((mgr.match(/CheckCreatureWork\(/g) || []).length, 2);
assert.match(mgr, /if \(creatureEndReason\)\s*\{\s*bool const conditionsActive = IsConditionsActive\(\)/);
assert.match(mgr, /conditionsActive && WasCreatureSpotEmpty\(\) \?\s*TravelStatus::TRAVEL_STATUS_EXPIRED/);
assert.match(mgr, /creatureWork\.Failed[\s\S]*if \(organic \|\| generic\)/);
assert.doesNotMatch(read("TravelMgr.h").split("class TravelTarget")[0], /exhaustedCreaturePoints/);
assert.match(choose, /SnapshotExhaustedCreaturePoints\(travelInfo\);\s*\*AI_VALUE[^\n]*std::async[^\n]*travelInfo = std::move\(travelInfo\)/);
const partitions = mgr.slice(mgr.indexOf("PartitionedTravelList TravelMgr::GetPartitions"),
    mgr.indexOf("void TravelMgr::ShuffleTravelPoints"));
assert.match(partitions, /info\.ExhaustedCreaturePointAge\(spawn\)/);
assert.match(partitions, /if \(!kept && \(sawDown \|\| exhausted\)\)/);
assert.doesNotMatch(partitions, /\bTravelTarget\b|GetBotAI\(/);

const selector = choose.slice(choose.indexOf("static WorldPosition* SelectCreatureWorkPoint"),
    choose.indexOf("bool QuestObjectiveStarted"));
assert.match(selector, /GetDeathLoopRejectReason/);
assert.match(selector, /Tie\(guid->GetCounter\(\), bot->GetGUIDLow\(\)\)/);
assert.match(choose, /resumePoint = SelectCreatureWorkPoint/);
assert.match(choose, /if \(!chosenDestination && exhaustedFallback && !movedTooFar\)/);
assert.match(choose, /creatureRefresh && target->ExhaustedCreaturePointAge\(oldDestination, newPosition[\s\S]*WatchdogRefuses/);
console.log("PASS creature work gate, ownership, bounded observation, selection and resume wiring");
