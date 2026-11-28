// QUEST_ITEM_KILL_HANDOFF_20261122. No C++ compilation or server required.
// Execute production pure expressions and the production nearest-free predicate
// under bounded JS mocks; separately verify their native wiring and SQL fixtures.
const fs = require('fs');
const path = require('path');
const assert = require('assert/strict');
const repo = path.resolve(__dirname, '../../..');
const read = p => fs.readFileSync(path.join(repo, p), 'utf8').replace(/\r\n/g, '\n');
const pb = p => read('modules/mod-playerbots/src/playerbot/' + p);
const strip = s => s.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
function body(s, signature) {
    const start = s.indexOf(signature);
    assert.ok(start >= 0, signature);
    let i = s.indexOf('{', start), end = i + 1, depth = 1;
    for (; depth && end < s.length; ++end) {
        if (s[end] === '{') ++depth;
        if (s[end] === '}') --depth;
    }
    assert.equal(depth, 0);
    return s.slice(i + 1, end - 1);
}
const rules = pb('QuestItemUse.h');
function pure(name, args) {
    const source = strip(body(rules, 'inline ' + (name === 'ActiveKillEntry' ? 'int32 ' : 'bool ') + name + '('));
    // These production bodies contain only ordinary Boolean/arithmetic syntax.
    assert.doesNotMatch(source, /::|->|\b(?:uint32|int32)\b/);
    return new Function(...args, source);
}
const needsKill = pure('NeedsKill', ['incomplete', 'rewarded', 'entry', 'spell', 'have', 'need']);
const objectiveOpen = pure('ObjectiveOpen', ['incomplete', 'rewarded', 'items', 'needItems', 'credits', 'needCredits']);
const activeEntry = pure('ActiveKillEntry', ['destEntry', 'objectiveEntry']);
const preferKill = pure('PreferKillTarget', ['candidateActive', 'currentActive', 'distance', 'currentDistance']);
assert.equal(preferKill(true, false, 30, 2), true);
assert.equal(preferKill(false, true, 2, 30), false);
assert.equal(preferKill(true, true, 10, 20), true);
assert.equal(preferKill(true, true, 20, 10), false);
assert.equal(preferKill(false, false, 10, 20), true);
for (const [args, expected] of [
    [[true, false, 77, 0, 0, 1], true], [[true, false, 77, 0, 1, 2], true],
    [[true, false, 77, 0, 2, 2], false], [[true, false, 77, 0, 3, 2], false],
    [[true, false, 77, 0, 0, 0], false], [[false, false, 77, 0, 0, 1], false],
    [[true, true, 77, 0, 0, 1], false], [[true, false, -77, 0, 0, 1], false],
    [[true, false, 0, 0, 0, 1], false], [[true, false, 77, 9, 0, 1], false]
]) assert.equal(needsKill(...args), expected, JSON.stringify(args));
assert.equal(activeEntry(-30, 77), 77);
assert.equal(activeEntry(55, 77), 77); // indirect creature use point
assert.equal(activeEntry(55, 0), 55); // ordinary loot trip
assert.equal(activeEntry(-30, 0), 0);
// Cast -> alive -> native counter increment -> stop, repeated / multi-kill cases.
for (const required of [1, 3]) {
    for (let have = 0; have <= required; ++have) {
        assert.equal(needsKill(true, false, 77, 0, have, required), have < required);
        assert.equal(objectiveOpen(true, false, 1, 1, have, required), have < required);
    }
}
assert.equal(objectiveOpen(false, false, 0, 1, 0, 1), false);
assert.equal(objectiveOpen(true, true, 0, 1, 0, 1), false);
assert.equal(objectiveOpen(true, false, 0, 1, 1, 1), true); // item mechanisms retained

const qv = pb('strategy/values/QuestValues.cpp');
const focusOnly = new Function('spellInfo', 'MAX_EFFECT_INDEX', 'TARGET_UNIT_CASTER',
    strip(body(qv, 'bool SelfCastAtFocus(')).replace(/->/g, '.').replace(/uint8 i/g, 'let i'));
const kill = body(qv, 'Unit* ai::QuestItemUseKillFirst(');
let check = strip(body(kill, 'auto check ='))
    .replace(/->/g, '.').replace(/uint32\(killEntry\)/g, 'Number(killEntry)')
    .replace(/float const distance/g, 'const distance');
assert.doesNotMatch(check, /::|->|\b(?:uint32|float)\b/);
const predicate = new Function('bot', 'range', 'killEntry', 'sServerFacade',
    'let nearest = range; return candidate => {' + check + '};');
const bot = { GetDistance: c => c.distance, IsWithinDistInMap: (c, r) => c.sameMap && c.distance <= r };
function creature(options = {}) {
    const c = Object.assign({ entry: 77, distance: 10, alive: true, friendly: false,
        tapped: false, ours: false, sameMap: true }, options);
    return Object.assign(c, { GetEntry: () => c.entry, IsAlive: () => c.alive,
        HasLootRecipient: () => c.tapped, IsTappedBy: () => c.ours });
}
function nearest(candidates) {
    const accepts = predicate(bot, 30, 77, { IsFriendlyTo: (_, c) => c.friendly });
    let result = null;
    for (const c of candidates) if (accepts(c)) result = c;
    return result;
}
const free = creature(), foreign = creature({ distance: 2, tapped: true });
assert.equal(nearest([foreign, free]), free);
assert.equal(nearest([free, foreign]), free); // traversal order independent
for (const c of [creature({ alive: false }), creature({ friendly: true }), foreign,
    creature({ sameMap: false }), creature({ entry: 99 }), creature({ distance: 31 })])
    assert.equal(nearest([c]), null);
const groupTap = creature({ tapped: true, ours: true });
assert.equal(nearest([groupTap]), groupTap);
assert.equal(nearest([]), null); // expired / despawned summon permits normal retry
assert.match(kill, /quest->ReqSpell\[objective\]/);
assert.match(kill, /Cell::VisitAllObjects\(bot, searcher, range, true\)/);
assert.doesNotMatch(kill, /FindNearestCreature/);

const use = body(qv, 'bool CanUseItemOn::Calculate()');
assert.match(use, /!QuestItemUseIsIndirect\(quest->GetQuestId\(\), uint8\(objective\), itemId\)/);
assert.ok(use.indexOf('QuestItemUseKnownTarget(') < use.indexOf('SelfCastItemTargetsObject('));
const indirect = body(qv, 'bool ai::QuestItemUseIsIndirect(');
assert.match(indirect, /QuestRitualObjects\(questId, objective\)/);
assert.match(indirect, /link.sourceItem == itemId/);
assert.match(indirect, /quest->ReqSpell\[objective\]/);
assert.match(indirect, /!registry.active\[index\]/);
assert.match(indirect, /if \(link.direct\)\s*return false/); // direct/corpse uses preserved
const active = body(qv, 'int32 ai::ActiveQuestKillEntry(');
assert.match(active, /HasRealPlayerMaster/);
assert.match(active, /bot->InBattleGround\(\)/);
assert.match(active, /isRaidGroup\(\) && !quest->IsAllowedInRaid/);
assert.match(active, /QuestItemUseIsIndirect\(quest->GetQuestId\(\), slot\)/);
assert.match(active, /ForEachNearMember/);
assert.match(active, /quest_item_use::NeedsKill\(/);
const need = body(qv, 'bool NeedForQuestValue::Calculate()');
assert.ok(need.indexOf('quest_item_use::NeedsKill(') < need.indexOf('QuestObjectiveHasEntry('));
const grind = pb('strategy/values/GrindTargetValue.cpp');
assert.match(grind, /activeKillEntry = ActiveQuestKillEntry\(ai\)/);
assert.match(grind, /activeKillEntry > 0 && entry == uint32\(activeKillEntry\)/);
assert.match(grind, /PreferKillTarget\(activeKill, questResultActive, questDist, questDistance\)/);
for (const guard of ['CanFreeTarget(', 'AttackersValue::IsValid(', 'IsPossibleTarget(', 'fake_combat_fix::IsIgnored(',
    'IsInStartArea(', 'testbot_leveling::JudgeTarget(']) assert.ok(grind.includes(guard), guard);
const attack = body(pb('strategy/actions/ChooseTargetActions.cpp'), 'bool AttackAnythingAction::isUseful()');
const handoff = attack.indexOf('== ActiveQuestKillEntry(ai)');
assert.ok(handoff > 0 && handoff < attack.indexOf('target->CanAttackOnSight(bot)'));
for (const guard of ['HasRealPlayerMaster()', 'WeakNoPullApplies(', 'testbot_leveling::JudgeRest(',
    'STRATEGY_TYPE_HEAL', 'ResurrectionSicknessBlocksActivity(']) assert.ok(attack.indexOf(guard) < handoff, guard);
const action = body(pb('strategy/actions/MoveToTravelTargetAction.cpp'), 'bool UseQuestItemAction::Execute(');
assert.ok(action.indexOf('QuestItemUseObjectiveOpen(') < action.indexOf('UseCarriedItem('));
assert.match(pb('strategy/triggers/TravelTriggers.cpp'), /QuestItemUseObjectiveOpen\(bot, dest->GetQuestId\(\), dest->GetObjective\(\)\)/);

// Local SQL baseline: all three Binding variants have a real kill objective;
// their mixed SEND_EVENT / ACTIVATE_OBJECT spells do not satisfy SelfCastAtFocus.
function sqlRow(table, id) {
    const sql = read('sql/base/tw_world_' + table + '.sql');
    const cols = [...sql.matchAll(/^\s*`([^`]+)`/gm)].map(m => m[1]);
    const row = sql.match(new RegExp('\\(' + id + ",((?:[^'()]|'(?:\\\\.|[^'\\\\])*')*)\\)"));
    assert.ok(row, table + ':' + id);
    const vals = row[0].slice(1, -1).match(/'(?:\\.|[^'\\])*'|[^,]+/g).map(v => v.trim());
    assert.equal(cols.length, vals.length, table);
    return Object.fromEntries(cols.map((c, i) => [c, vals[i]]));
}
for (const id of [1471, 1504, 1689]) {
    const quest = sqlRow('quest_template', id);
    const item = sqlRow('item_template', +quest.SrcItemId);
    const spell = sqlRow('spell_template', +item.spellid_1);
    assert.equal(+quest.ReqCreatureOrGOId1, 5676);
    assert.equal(+quest.ReqCreatureOrGOCount1, 1);
    assert.equal(+quest.ReqSpellCast1, 0);
    assert.equal(+spell.effect1, 61);
    assert.equal(+spell.effect2, 86);
    assert.equal(+spell.effectImplicitTargetA2, 40);
    assert.equal(focusOnly({ RequiresSpellFocus: +spell.requiresSpellFocus,
        Effect: [1, 2, 3].map(i => +spell['effect' + i]),
        EffectImplicitTargetA: [1, 2, 3].map(i => +spell['effectImplicitTargetA' + i]),
        EffectImplicitTargetB: [1, 2, 3].map(i => +spell['effectImplicitTargetB' + i]) }, 3, 1), false);
    const event = sqlRow('event_scripts', +spell.effectMiscValue1);
    assert.equal(+event.command, 10);
    assert.equal(+event.datalong, 5676);
    assert.equal(+event.datalong2, 180000);
    assert.equal(+event.dataint3, -1); // no scripted AttackStart: bot has to initiate
}
assert.equal(+sqlRow('creature_template', 5676).flags_extra & 2, 2); // NO_AGGRO
assert.equal(JSON.parse(read('docs/core-audit/db-spawn_refs.json')).filter(r => r.entry === 5676).length, 0);
const credit = body(read('src/game/Objects/Player.cpp'), 'void Player::KilledMonsterCredit(');
assert.match(credit, /if \(qInfo->ReqSpell\[j\] != 0\)\s*continue/);
assert.match(credit, /q_status.m_creatureOrGOcount\[j\] = curkillcount \+ addkillcount/);
assert.match(credit, /q_status.uState = QUEST_CHANGED/); // normal persistence unchanged
assert.ok(credit.indexOf('curkillcount + addkillcount') < credit.indexOf('SendQuestUpdateAddCreatureOrGo('));
const packet = body(pb('strategy/actions/QuestAction.cpp'), 'bool QuestUpdateAddKillAction::Execute(');
assert.match(packet, /p >> questId >> entry >> available >> required >> guid/);
assert.match(packet, /QuestItemUseNote\(bot, "credit"/);
assert.match(packet, /source=native_packet/);
const addedHelpers = ['bool ai::QuestItemUseIsIndirect(', 'bool ai::QuestItemUseKnownTarget(',
    'bool ai::QuestItemUseObjectiveOpen(', 'int32 ai::ActiveQuestKillEntry(',
    'Unit* ai::QuestItemUseKillFirst('].map(s => strip(body(qv, s))).join('\n');
assert.doesNotMatch(addedHelpers, /\b(?:1471|1504|1689|5676|7728|9221|9222)\b/);
assert.doesNotMatch(addedHelpers + strip(action), /\b(?:KilledMonsterCredit|CompleteQuest|TeleportTo|NearTeleportTo|SetLootRecipient|AttackStart|SaveToDB)\s*\(/);
for (const source of [qv, read('modules/mod-playerbots/src/playerbot/strategy/values/QuestValues.h'),
    read('modules/mod-playerbots/src/playerbot/QuestItemUse.h'),
    read('modules/mod-playerbots/src/playerbot/strategy/values/GrindTargetValue.cpp'),
    read('modules/mod-playerbots/src/playerbot/strategy/actions/ChooseTargetActions.cpp')])
    assert.doesNotMatch(source, /QuestItemUseCombatNote|combatLog\[/, 'temporary combat probes retired');
console.log('PASS QuestItemKillHandoff: production predicates, nearest-free search, three Binding SQL fixtures, guards, credit and stop wiring (no gameplay simulation)');
