// QUEST_ACTIVITY_20261125: execute the changed production decision fragments
// with deterministic data. No C++ build, server, database or filesystem writes.
'use strict';
const fs = require('fs'), path = require('path'), assert = require('assert/strict');
const root = path.resolve(__dirname, '../../..');
const pb = name => fs.readFileSync(path.join(root, 'modules/mod-playerbots/src/playerbot', name), 'utf8').replace(/\r\n/g, '\n');
const strip = text => text.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
function body(text, signature) {
    const start = text.indexOf(signature); assert.ok(start >= 0, signature);
    let i = text.indexOf('{', start), end = i + 1, depth = 1;
    while (depth && end < text.length) { if (text[end] === '{') depth++; if (text[end] === '}') depth--; end++; }
    assert.equal(depth, 0, signature); return text.slice(i + 1, end - 1);
}
const values = pb('strategy/values/QuestValues.cpp'), grind = pb('strategy/values/GrindTargetValue.cpp');
const travel = pb('TravelMgr.cpp'), item = pb('QuestItemUse.h');

// The actual destination lookup lambda: a finished wolf slot cannot borrow
// an open bear slot. Shared and organic-only destinations use the same slot.
const lookupBody = strip(body(values, '[questId, objective](uint32 p, bool organicOnlyMap)'))
    .replace(/nullptr/g, 'null').replace(/sTravelMgr\./g, 'mgr.');
const lookup = new Function('questId', 'objective', 'p', 'organicOnlyMap', 'mgr', 'purposes', lookupBody);
const mgr = {GetQuestDestinations: (p, q) => `${q}:shared:${p}`, GetOrganicOnlyQuestDestinations: (p, q) => `${q}:organic:${p}`};
for (const organic of [false, true]) {
    assert.equal(lookup(42, 1, 0, organic, mgr, [2, 4, 8, 16]), null);
    assert.equal(lookup(42, 1, 1, organic, mgr, [2, 4, 8, 16]), `42:${organic ? 'organic' : 'shared'}:4`);
}
const need = strip(body(values, 'bool NeedForQuestValue::Calculate()'));
const nonGrey = strip(body(grind, 'static bool TestbotNeededForNonGreyQuest('));
for (const code of [need, nonGrey]) {
    assert.ok(code.indexOf('value_cost::QuestObjectiveHasEntry(') < code.indexOf('AI_VALUE2(bool, "need quest objective"'), 'entry membership before AI lookup');
    assert.ok(code.indexOf('quest_item_use::NeedsKill(') < code.indexOf('value_cost::QuestObjectiveHasEntry('), 'dynamic kill handoff retained');
}
// Execute the two production fallback loops. A matching, completed slot must
// stay false; unrelated entries must cause zero AI-value/qualifier work.
for (const code of [need, nonGrey]) {
    let fallback = code.slice(code.indexOf('for (uint32 objective = 0;'), code.lastIndexOf('return false;')).replace(/\}\s*$/, '');
    fallback = fallback.replace('uint32 objective', 'let objective')
        .replace(/value_cost::QuestObjectiveHasEntry\([^;\n]*?, objective, [^\n]*?organic\)/g, 'hasEntry(objective)')
        .replace(/std::vector<std::string> qualifier = [^;]+;/g, 'qualify(objective);')
        .replace(/AI_VALUE2\(bool, "need quest objective", [^\n]+\)/g, 'needed(objective))')
        .replace(/&&\s*needed\(objective\)\)/g, '&& needed(objective))');
    const evaluate = new Function('QUEST_OBJECTIVES_COUNT', 'hasEntry', 'needed', 'qualify', fallback + '\nreturn false;');
    for (const [slot, open, expected] of [[-1, true, false], [0, false, false], [1, true, true], [3, true, true]]) {
        const calls = [], qualifiers = [];
        assert.equal(evaluate(4, p => p === slot, p => (calls.push(p), open), p => qualifiers.push(p)), expected);
        assert.deepEqual(calls, slot < 0 ? [] : [slot]);
        assert.ok(qualifiers.every(p => p === slot));
    }
}

// Execute the actual free-slot gate. Class/ordinary, fighting capability and
// grey cleanup cannot create the former 4-free / 5-required dead zone.
const possible = strip(body(travel, 'bool QuestRelationTravelDestination::IsPossible('));
const gate = possible.match(/if \(info.GetUint8Value\("free quest log slots"\) < \d+\)\s*return false;/g);
assert.equal(gate.length, 1);
const pickup = new Function('info', gate[0] + 'return true;');
for (let free = 0; free <= 10; free++)
    assert.equal(pickup({GetUint8Value: () => free}), free > 0);
assert.match(possible, /QUEST_TYPE_ELITE/); // dungeon/elite gates were not removed

// Execute the full production step-suppression body with mocked stores.
let step = strip(body(travel, 'bool TravelTarget::IsQuestStepSuppressed('))
    .replace(/DestinationList const\* const lists\[\] = \{([\s\S]*?)\};/, 'const lists = [$1];')
    .replace(/for \(DestinationList const\* list : lists\)/g, 'for (const list of lists)')
    .replace(/for \(TravelDestination const\* destination : \*list\)/g, 'for (const destination of list)')
    .replace(/bool found/g, 'let found').replace(/uint32 const now/g, 'const now')
    .replace(/nullptr/g, 'null').replace(/::/g, '.')
    .replace(/\bIsQuestTravelSuppressed\(/g, 'suppressed(');
const stepFn = new Function('questId', 'kind', 'sTravelMgr', 'template_range', 'bot', 'suppressed',
    'quest_travel_recovery', 'TravelDestinationPurpose', 'WorldTimer', 'questTravelRecovery', step);
function judge(shared, extra, organic, blocked, kind = 2) {
    const store = {GetQuestDestinations: () => shared, GetOrganicOnlyQuestDestinations: () => extra};
    const memory = {AnySuppressed: () => true};
    return stepFn(42, kind, store, {SeesTemplateExtension: () => organic}, {}, d => blocked.includes(d),
        {Kind: {Taker: 2}}, {QuestTaker: 32}, {getMSTime: () => 1000}, {memory, takerMisses: memory, retrips: memory});
}
assert.equal(judge(['A', 'B'], null, false, ['A']), false, 'B remains searchable after A fails');
assert.equal(judge(['A', 'B'], null, false, ['A', 'B']), true, 'all failed takers still back off');
assert.equal(judge(['A'], ['B'], true, ['A']), false, 'organic alternative remains visible');
assert.equal(judge(['A'], ['B'], false, ['A']), true, 'legacy bot does not gain organic-only data');
assert.equal(judge([], null, false, []), false, 'no taker is not evidence of a route failure');
assert.equal(judge(['A'], null, false, [], 1), true, 'objective suppression unchanged');
const choose = pb('strategy/actions/ChooseTravelTargetAction.cpp');
assert.match(choose, /recovery->IsQuestTravelSuppressed\(destination\)/, 'per-destination selection still filters failed taker');

// Execute the production per-item cooldown read, including invalidation by
// native progress before the failure gate (and a re-taken counter decrease).
const cooling = new Function('a', 'now', strip(body(item, 'inline bool CoolingDown(')));
let readCooldown = strip(body(values, 'bool ai::QuestItemUseCoolingDown('))
    .replace(/std::lock_guard<std::mutex> lock\(useMemoryMutex\);/g, '')
    .replace(/(?:uint32|auto) const /g, 'const ').replace(/->/g, '.').replace(/::/g, '.')
    .replace(/nullptr/g, 'null');
const readFn = new Function('bot', 'questId', 'objective', 'itemId', 'QuestObjectiveHave', 'useMemory', 'quest_item_use', 'time', readCooldown);
function read(have, attempt, at = 100) {
    let stored = {second: attempt};
    const inner = {find: () => stored, end: () => null, erase: () => { stored = null; }};
    const outer = {find: () => ({second: inner}), end: () => null};
    const result = readFn({GetGUIDLow: () => 7}, 42, 0, 99, () => have, outer, {Key: () => 1, CoolingDown: cooling}, () => at);
    return {result, erased: stored === null};
}
assert.deepEqual(read(1, {seen: true, lastHave: 1, until: 200}), {result: true, erased: false});
assert.deepEqual(read(2, {seen: true, lastHave: 1, until: 200}), {result: false, erased: true});
assert.deepEqual(read(0, {seen: true, lastHave: 1, until: 200}), {result: false, erased: true});
assert.deepEqual(read(1, {seen: true, lastHave: 1, until: 100}), {result: false, erased: false});
const constants = {};
for (const match of item.matchAll(/constexpr uint32 (k(?:Backoff\d|RestSeconds|ClassQuestCap)) = ([^;]+);/g))
    constants[match[1]] = new Function(...Object.keys(constants), 'return ' + match[2])(...Object.values(constants));
const backoff = new Function(...Object.keys(constants), 'cycle', 'classQuest', strip(body(item, 'inline uint32 BackoffSeconds(')));
for (const cls of [false, true]) {
    assert.equal(backoff(...Object.values(constants), 1, cls), 300);
    assert.equal(backoff(...Object.values(constants), 2, cls), 900);
    assert.equal(backoff(...Object.values(constants), 20, cls), 3600);
}
for (const code of [values, travel, pb('strategy/triggers/TravelTriggers.cpp'), pb('strategy/actions/MoveToTravelTargetAction.cpp')])
    assert.doesNotMatch(code, /QuestItemUseObjectiveCoolingDown/);
const use = strip(body(pb('strategy/actions/MoveToTravelTargetAction.cpp'), 'bool UseQuestItemAction::Execute('));
assert.match(use, /if \(remember && recordItem\)/, 'no anonymous item failure blocks the objective');
assert.match(use, /QuestItemUseCoolingDown\(bot, questId, objective, itemId\)/, 'real item failures still back off');
assert.doesNotMatch(use, /UseReason::NoTarget/, 'empty use point remains with native WORK recovery');
assert.match(use, /QuestItemUseKillFirst/); assert.match(use, /IsNonMeleeSpellCasted/);
// Rollback: native crowd rejection precedes broad scoring. The older
// organic hand-in exception remains the only bypass in this block.
const rpg = pb('strategy/actions/ChooseRpgTargetAction.cpp');
const crowdStart = rpg.indexOf('        if (crowded && organicLevelGuard &&');
const crowdEnd = rpg.indexOf('        // QUEST_RPG_FOCUS_R6_20261024:', crowdStart);
assert.ok(crowdStart >= 0 && crowdEnd > crowdStart);
const beforeCrowd = strip(rpg.slice(rpg.indexOf('        auto occupancy = targetCounts.find(guidP);'), crowdStart));
assert.doesNotMatch(beforeCrowd, /getMaxRelevance|GetTrigger|questPossible/);
assert.ok(rpg.indexOf('travelTarget->NoteWorkCrowded()', crowdStart) < rpg.indexOf('float relevance = getMaxRelevance(', crowdStart));
const crowdCode = strip(rpg.slice(crowdStart, crowdEnd))
    .replace(/int32 const questEntry = [^;]+;/, 'const questEntry = 7;')
    .replace('AI_VALUE2(bool, "can turn in quest npc", questEntry)', 'canTurnIn')
    .replace(/TravelMgr::LogEarlyQuestDiag\([^;]+;/, 'noteBypass();')
    .replace('SkipRpgTarget("Too many bots are rpging with this npc.");', 'return {skipped: true};')
    .replace('float relevance = getMaxRelevance(guidP, definitions);', 'const relevance = score();')
    .replace(/->/g, '.');
const crowdDecision = new Function('crowded', 'organicLevelGuard', 'canTurnIn', 'isTravelTarget', 'debug', 'entity', 'score', 'failWork', 'noteBypass',
    'let sametarget = 0, crowdedTravelTargetNoted = false; const bot = {}, occupancy = {second: 20}; ' +
    'const guidP = {IsCreature: () => entity === "creature", IsGameObject: () => entity === "go"}; ' +
    'const travelTarget = {NoteWorkCrowded: failWork};\n' + crowdCode + '\nreturn {skipped: false, relevance};');
for (const entity of ['creature', 'go']) {
    for (const [crowded, organic, handIn, own, debug, skipped, scoresExpected, failedExpected, bypassExpected] of [
        [true, false, false, true, false, true, 0, 1, 0],
        [true, false, true, true, false, true, 0, 1, 0],
        [true, true, true, true, false, false, 1, 0, 1],
        [true, true, true, false, false, false, 1, 0, 1],
        [true, true, false, true, false, true, 0, 1, 0],
        [true, false, false, false, false, true, 0, 0, 0],
        [true, false, false, true, true, true, 0, 0, 0],
        [false, false, false, true, false, false, 1, 0, 0]]) {
        let scores = 0, failed = 0, bypass = 0;
        const result = crowdDecision(crowded, organic, handIn, own, debug, entity,
            () => (++scores, 80), () => failed++, () => bypass++);
        assert.equal(result.skipped, skipped);
        assert.equal(scores, scoresExpected); assert.equal(failed, failedExpected); assert.equal(bypass, bypassExpected);
    }
}
const nativeScore = strip(body(rpg, 'float ChooseRpgTargetAction::getMaxRelevance('));
assert.match(nativeScore, /ai->HasStrategy/);
assert.match(nativeScore, /trigger->IsActive\(\)/);
const accept = strip(body(pb('strategy/actions/QuestAction.cpp'), 'bool QuestAction::AcceptQuest('));
assert.match(accept, /bot->CanTakeQuest\(quest, false\)/);
assert.match(accept, /bot->CanAddQuest\(quest, false\)/);
assert.match(accept, /HandleQuestgiverAcceptQuestOpcode/);
// The native permit is acquired before lookup and its RAII release remains
// before the early return. No graph/escape/seed work on an empty lookup.
const partitions = strip(body(travel, 'PartitionedTravelList TravelMgr::GetPartitions('));
const emptyGate = 'if (destinations.empty())\n        return pointMap;';
assert.ok(partitions.includes(emptyGate));
assert.ok(partitions.indexOf('permitRelease;') < partitions.indexOf(emptyGate));
assert.ok(partitions.indexOf('GetDestinations(') < partitions.indexOf(emptyGate));
for (const call of ['GetStableTravelSelectionSeed(', 'IsEscapeSearch(', 'safeReachable('])
    assert.ok(partitions.indexOf(emptyGate) < partitions.indexOf(call), call);
const emptyReturn = new Function('destinations', 'pointMap', partitions.slice(partitions.indexOf(emptyGate), partitions.indexOf('unsigned seed')) + 'return "continue";');
assert.equal(emptyReturn({empty: () => true}, 'empty-result'), 'empty-result');
assert.equal(emptyReturn({empty: () => false}, 'empty-result'), 'continue');
console.log('PASS QuestActivity: preserved quest gates, entry-first AI lookups, restored crowd-before-scoring order and empty travel early return (source fragments, no gameplay).');
