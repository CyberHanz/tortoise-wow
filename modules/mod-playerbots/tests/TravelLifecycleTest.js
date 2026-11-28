// TRAVEL_LIFECYCLE_20261122. Executes production completion aggregation and
// pre-action lifecycle dispatch with mocks; no compilation/server required.
'use strict';
const fs = require('fs'), path = require('path'), assert = require('assert/strict');
const repo = path.resolve(__dirname, '../../..');
const read = f => fs.readFileSync(path.join(repo, f), 'utf8').replace(/\r\n/g, '\n');
const pb = f => read('modules/mod-playerbots/src/playerbot/' + f);
const strip = s => s.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
function body(s, signature) {
    const start = s.indexOf(signature); assert.ok(start >= 0, signature);
    let i = s.indexOf('{', start), end = i + 1, depth = 1;
    for (; depth && end < s.length; ++end) { if (s[end] === '{') depth++; if (s[end] === '}') depth--; }
    assert.equal(depth, 0); return s.slice(i + 1, end - 1);
}
function pure(text, signature, args) { return new Function(...args, strip(body(text, signature))); }
const mgr = pb('TravelMgr.cpp'), ai = pb('PlayerbotAI.cpp'), hooks = pb('PlayerbotScripts.cpp');
const release = body(mgr, 'bool TravelTarget::ReleaseCompletedObjective(');
const inspect = strip(body(release, 'auto inspect ='))
    .replace(/auto const& /g, 'const ').replace(/auto const /g, 'const ').replace(/bool const /g, 'const ')
    .replace(/->/g, '.').replace(/::/g, '.');
const memberShort = pure(pb('GroupObjectiveProgress.h'), 'inline bool MemberShort(',
    ['incomplete', 'haveItems', 'needItems', 'haveCredits', 'needCredits']);
const needsExplore = pure(pb('ExplorationQuestTravel.h'), 'inline bool NeedsExploreObjective(',
    ['hasExploreFlag', 'isIncomplete', 'explored']);
const aggregate = new Function('members', 'quest', 'index', 'atTrigger', 'concrete', 'explore',
    'exploration_quest_travel', 'group_objective_progress', 'QUEST_STATUS_COMPLETE', 'QUEST_STATUS_INCOMPLETE',
    'let recorded = false, remaining = false; const inspect = member => {' + inspect +
    '}; for (const member of members) inspect(member); return {recorded, remaining};');
function row(status = 3, items = 0, credits = 0, explored = false, rewarded = false) {
    return {m_status: status, m_rewarded: rewarded, m_itemcount: [items], m_creatureOrGOcount: [credits], m_explored: explored};
}
function judge(rows, options = {}) {
    const o = Object.assign({needItems: 0, needCredits: 1, at: false, concrete: true, explore: false}, options);
    const quest = {GetQuestId: () => 44, ReqItemCount: [o.needItems], ReqCreatureOrGOCount: [o.needCredits]};
    const members = rows.map(r => ({getQuestStatusMap: () => ({find: () => r ? {second: r} : null, end: () => null})}));
    const result = aggregate(members, quest, 0, o.at, o.concrete, o.explore,
        {NeedsExploreObjective: needsExplore}, {MemberShort: memberShort}, 1, 3);
    return result.recorded && !result.remaining;
}
assert.equal(judge([row(1)]), true, 'native COMPLETE releases before timeout / progress extension');
assert.equal(judge([row(3, 0, 1)]), true, 'one objective done while quest remains incomplete');
assert.equal(judge([row(3, 0, 2)], {needCredits: 3}), false, 'partial multi-kill stays open');
assert.equal(judge([row(3, 0, 3)], {needCredits: 3}), true);
assert.equal(judge([row(3, 0, 1)], {needItems: 1}), false, 'item and creature requirements retained');
assert.equal(judge([row(3, 1, 1)], {needItems: 1}), true);
assert.equal(judge([null]), false, 'no completion evidence');
assert.equal(judge([row(4)]), false, 'failed is not completed');
assert.equal(judge([row(0, 0, 0, false, true)]), true, 'rewarded objective is obsolete');
assert.equal(judge([row(1), row(3)]), false, 'near member still needs objective');
assert.equal(judge([row(1), row(3, 0, 1)]), true, 'all relevant member objectives finished');
for (const order of [[row(3), row(1)], [row(1), row(3)]]) assert.equal(judge(order), false);
assert.equal(judge([row(3)], {concrete: false, explore: true}), false, 'explore event not fired');
assert.equal(judge([row(3, 0, 0, true)], {concrete: false, explore: true}), true);
assert.equal(judge([row(3, 0, 1)], {concrete: true, explore: true}), true, 'mixed concrete slot does not wait for unrelated explore');
assert.equal(judge([row(3, 0, 1)], {at: true, explore: true}), false, 'AT trip still owns its event');
assert.equal(judge([row(3, 0, 0, true)], {at: true, explore: true}), true, 'AT finished, other index requirements separate');
assert.equal(judge([row(3)], {concrete: false}), false, 'custom objective without native counter is unknown');
assert.match(release, /forced \|\| !IsActive\(\)/);
assert.match(release, /completedQuestId != objective->GetQuestId\(\)/);
assert.match(release, /bot->GetMap\(\)->GetPlayer\(groupMember\)/);
assert.match(release, /if \(!owner\)\s*return false/);
assert.match(release, /ForEachNearMember\(bot, inspect\)/);
assert.match(release, /workRecovery.memory.NoteSuccess\(key\)/);
assert.doesNotMatch(release, /NoteFailure|NoteWorkEnd|TRAVEL_STATUS_PREPARE|\.get\(\)|RewardQuest\(|CompleteQuest\(/);
const native = body(read('src/game/Objects/Player.cpp'), 'void Player::CompleteQuest(');
assert.ok(native.indexOf('SetQuestStatus(quest_id, QUEST_STATUS_COMPLETE)') < native.indexOf('OnPlayerCompleteQuest('));
assert.match(hooks, /ReleaseCompletedObjective\("native_complete", quest->GetQuestId\(\)\)/);
const checkStatus = body(mgr, 'void TravelTarget::CheckStatus(');
assert.ok(checkStatus.indexOf('ReleaseCompletedObjective(') < checkStatus.indexOf('AnyMemberProgressed('));
assert.match(checkStatus, /AnyMemberProgressed\(objectiveAtWork, objectiveNow\) && !IsMaxRetry\(false\) &&\s*IsDestinationActive\(true\) && IsConditionsActive\(\)/);

// Execute the actual pre-action block: a mail/service winner cannot starve it.
const start = ai.indexOf('// TRAVEL_LIFECYCLE_20261122: status');
const end = ai.indexOf('SC_PHASE("UpdateAIInternal.DoNextAction"', start);
let dispatch = strip(ai.slice(start, end)).replace(/->/g, '.').replace(/::/g, '.')
    .replace(/\.GetValue<[^>]+>/g, '.GetValue').replace(/auto\* /g, 'const ')
    .replace(/TravelTarget\* /g, 'const ').replace(/(?:time_t|TravelStatus|int32) const /g, 'const ')
    .replace(/uint32\(/g, 'Number(').replace(/nullptr/g, 'null')
    .replace(/for \(char const\* value : \{([^}]+)\}\)/g, 'for (const value of [$1])');
assert.doesNotMatch(dispatch, /->|::|GetValue</);
const run = new Function('bot', 'aiObjectContext', 'IsRealPlayer', 'IsStateActive', 'ResurrectionSicknessBlocksActivity',
    'time', 'BotState', 'PLAYER_FLAGS', 'PLAYER_FLAGS_GHOST', 'LOG_BOT_DIAG', 'Log', dispatch);
function scenario(options = {}) {
    const o = Object.assign({state: 'nc', alive: true, ghost: false, combat: false, taxi: false,
        transport: null, sickness: false, real: false, active: true, forced: false, next: 0, now: 100,
        status: 'COOLDOWN', timeLeft: -1000, leash: false}, options);
    let next = o.next, status = o.status, resets = 0; const calls = [];
    const bot = {IsAlive: () => o.alive, HasFlag: () => o.ghost, IsInCombat: () => o.combat,
        IsTaxiFlying: () => o.taxi, GetTransport: () => o.transport, GetName: () => 'fixture', GetGUIDLow: () => 9};
    const target = {IsActive: () => o.active, IsForced: () => o.forced, GetStatus: () => status,
        GetTimeLeft: () => o.timeLeft, ReleaseLeashedOwnTarget: () => {calls.push('leash'); return o.leash;},
        CheckStatus: source => {calls.push(source); status = 'EXPIRED';}};
    const ctx = {GetValue: name => name === 'manual time' ? {Get: () => next, Set: v => {next = v;}} :
        name === 'travel target' ? {Get: () => target} : {Reset: () => resets++}};
    run(bot, ctx, () => o.real, state => state === o.state, () => o.sickness,
        () => o.now, {BOT_STATE_NON_COMBAT: 'nc'}, 0, 1, 0, {Instance: () => ({out: () => calls.push('log')})});
    calls.push('check mail'); return {calls, next, resets};
}
const cooldown = scenario(); assert.ok(cooldown.calls.indexOf('ai_lifecycle') < cooldown.calls.indexOf('check mail'));
assert.equal(cooldown.next, 105); assert.equal(cooldown.resets, 4);
assert.ok(scenario({status: 'TRAVEL', timeLeft: -222000}).calls.includes('ai_lifecycle'));
assert.ok(scenario({status: 'WORK', timeLeft: 60000}).calls.includes('ai_lifecycle'));
for (const options of [{next: 105}, {state: 'dead'}, {state: 'combat'}, {alive: false}, {ghost: true},
    {combat: true}, {taxi: true}, {transport: {}}, {sickness: true}, {real: true}, {forced: true},
    {active: false, status: 'PREPARE'}]) assert.equal(scenario(options).calls.includes('ai_lifecycle'), false, JSON.stringify(options));
assert.equal(scenario({leash: true}).calls.includes('ai_lifecycle'), false);
assert.ok(ai.indexOf('botOutgoingPacketHandlers.Handle(helper') < start && start < end);
const activeMethod = body(mgr, 'bool TravelTarget::IsActive(');
assert.match(activeMethod, /TRAVEL_STATUS_PREPARE/);

const healer = pb('strategy/actions/ReviveFromCorpseAction.cpp');
for (const signature of ['bool SpiritHealerAction::Execute(', 'bool SpiritHealerAction::isUseful(']) {
    const source = body(healer, signature); assert.ok(source.indexOf('bot->IsAlive()') < source.indexOf('bot->GetCorpse()'));
    assert.match(body(source, 'if (bot->IsAlive())'), /return false;/);
}
assert.match(body(pb('strategy/values/DeadValues.cpp'), 'bool ShouldSpiritHealerValue::Calculate('), /if \(bot->IsAlive\(\)\)\s*return false;/);
// Preserve the existing resurrection hook, sickness hold and collapsed-path fix.
assert.match(ai, /void PlayerbotAI::OnResurrected\(\)[\s\S]*ResetResurrectionWait\(\)/);
assert.match(ai, /ResurrectionSicknessBlocksActivity\(bot\)[\s\S]*TRAVEL_STATUS_PREPARE/);
const collapsed = pure(pb('TravelMovePolicy.h'), 'inline bool CollapsedTravelPathIsNotProgress(', ['pathEndDistance', 'goalDistance', 'recalcDistance']);
assert.equal(collapsed(0, 100, 1), true); assert.equal(collapsed(0, 0, 1), false); assert.equal(collapsed(2, 100, 1), false);
assert.doesNotMatch(release + dispatch, /\b(?:1504|50931|54872|48805)\b|TeleportTo|NearTeleportTo|RewardQuest\(|RewardSinglePlayerAtKill/);
console.log('PASS TravelLifecycle: production completion aggregation, pre-action dispatch, timer/cache/ownership guards, live healer gates and preserved movement (mocked, no gameplay)');
