'use strict';
// Runs selected current C++ branches with deterministic stand-ins. No C++ build.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const repo = process.argv[1] === '-' ? process.cwd() : path.resolve(__dirname, '../../..');
const read = file => fs.readFileSync(path.join(repo, file), 'utf8').replaceAll('\r', '');
const root = 'modules/mod-playerbots/src/playerbot/';
const aiSource = read(root + 'PlayerbotAI.cpp');
const inviteSource = read(root + 'strategy/actions/InviteToGroupAction.cpp');
const acceptSource = read(root + 'strategy/actions/AcceptInvitationAction.h');
const leaveSource = read(root + 'strategy/actions/LeaveGroupAction.cpp');
const securitySource = read(root + 'PlayerbotSecurity.cpp');
let checks = 0;
function check(name, fn) {
    try { fn(); ++checks; } catch (e) { throw new Error(name + ': ' + e.message); }
}
function between(s, start, end) {
    const a = s.indexOf(start), b = s.indexOf(end, a + start.length);
    assert.ok(a >= 0 && b > a, start + ' / ' + end);
    return s.slice(a, b);
}
function body(s, token) {
    const i = s.indexOf(token);
    assert.ok(i >= 0, token);
    const a = s.indexOf('{', i + token.length);
    let depth = 1, quote = '', comment = '';
    for (let j = a + 1; j < s.length; ++j) {
        const c = s[j], n = s[j + 1];
        if (comment === 'line') { if (c === '\n') comment = ''; continue; }
        if (comment === 'block') { if (c === '*' && n === '/') { comment = ''; ++j; } continue; }
        if (quote) { if (c === '\\') ++j; else if (c === quote) quote = ''; continue; }
        if (c === '/' && n === '/') { comment = 'line'; ++j; continue; }
        if (c === '/' && n === '*') { comment = 'block'; ++j; continue; }
        if (c === '"' || c === "'") { quote = c; continue; }
        if (c === '{') ++depth;
        if (c === '}' && --depth === 0) return s.slice(a + 1, j);
    }
    throw new Error('unclosed ' + token);
}
function classic(s) {
    const stack = [true];
    return s.split('\n').filter(line => {
        const m = line.match(/^\s*#(ifdef|ifndef)\s+(\w+)/);
        if (m) { const defined = m[2] === 'MANGOSBOT_ZERO'; stack.push(stack.at(-1) && (m[1] === 'ifdef' ? defined : !defined)); return false; }
        if (/^\s*#else/.test(line)) { const old = stack.pop(); stack.push(stack.at(-1) && !old); return false; }
        if (/^\s*#endif/.test(line)) { stack.pop(); return false; }
        return stack.at(-1);
    }).join('\n');
}
const cpp = s => classic(s).replace(/\/\/[^\n]*/g, '').replace(/\/\*[\s\S]*?\*\//g, '')
    .replaceAll('->', '.').replaceAll('::', '.')
    .replace(/\b(?:PlayerbotAI|Player|Group|ObjectGuid|uint32|int32|bool)\s*\*?\s*const\s+/g, 'const ')
    .replace(/\b(?:PlayerbotAI|Player|Group)\s*\*\s*(?=\w)/g, 'let ')
    .replace(/\b(?:uint32|int32|bool)\s+(?=\w)/g, 'let ')
    .replace(/\bauto\s*\*\s*/g, 'let ').replace(/\bbool const\s+/g, 'const ')
    .replace(/\(int\)/g, '').replaceAll('nullptr', 'null');
const GrouperType = { SOLO: 0, MEMBER: 1, LEADER_2: 2, LEADER_3: 3, LEADER_4: 4, LEADER_5: 5, RAIDER_20: 20, RAIDER_MAX: 40 };
let roles = body(aiSource, 'GrouperType PlayerbotAI::GetGrouperType()');
roles = roles.replace('AiObjectContext* context = GetAiObjectContext();', '')
    .replace('int32 grouperOverride = AI_VALUE2(int32, "manual saved int", "grouper override");', 'const grouperOverride = override;');
roles = cpp(roles).replaceAll('GrouperType(grouperOverride)', 'grouperOverride')
    .replaceAll('IsRealPlayer()', 'real').replaceAll('HasRealPlayerMaster()', 'false');
const role = new Function('bot', 'real', 'override', 'sPlayerbotAIConfig', 'GetFixedBotNumber', 'GrouperType', 'BotTypeNumber', 'int32', roles);
function getRole(level, number, override = -1, real = false, enabled = true) {
    return role({ GetLevel: () => level }, real, override, { randomBotRaidNearby: enabled },
        (_type, max) => number % (max + 1), GrouperType, { GROUPER_TYPE_NUMBER: 2 }, x => x | 0);
}
for (const level of [1, 5, 9, 59]) for (const number of [0, 19, 20, 75, 85, 90, 95, 96, 97, 100]) {
    check('underlevel role capped ' + level + '/' + number, () => assert.ok(getRole(level, number) <= 5));
}
for (const override of [20, 40]) {
    check('underlevel saved override capped ' + override, () => assert.equal(getRole(59, 96, override), 5));
    check('player saved override retained ' + override, () => assert.equal(getRole(1, 96, override, true), override));
    check('level 60 saved override retained ' + override, () => assert.equal(getRole(60, 96, override), override));
}
check('ordinary party override retained', () => assert.equal(getRole(1, 96, 3), 3));
check('level 60 raider 20 retained', () => assert.equal(getRole(60, 96), 20));
check('level 60 raider 40 retained', () => assert.equal(getRole(60, 98), 40));
check('raid formation config still respected', () => assert.ok(getRole(60, 1872583848 + 50279, -1, false, false) <= 5));
const isReal = p => p.real;
const botAi = p => p && !p.withoutAi ? { IsRealPlayer: () => p.real } : null;
const person = (level = 59, real = false) => ({ level, real, guid: 1, GetLevel() { return this.level; }, GetObjectGuid() { return this.guid; } });
let invite = body(inviteSource, 'if (Group* group = inviter->GetGroup())');
invite = cpp(invite);
const inviteGuard = new Function('inviter', 'player', 'group', 'GetBotAI', 'MAX_GROUP_SIZE', invite + 'return true;');
function invitation(level, real, raid, count) {
    const inviter = person(level, real), player = person(60);
    const group = { IsRaidGroup: () => raid, GetMembersCount: () => count, converts: 0, ConvertToRaid() { ++this.converts; } };
    return [inviteGuard(inviter, player, group, botAi, 5), group.converts];
}
check('bot 59 cannot extend an existing small raid', () => assert.deepEqual(invitation(59, false, true, 2), [false, 0]));
check('bot 59 cannot convert full party', () => assert.deepEqual(invitation(59, false, false, 5), [false, 0]));
check('bot 59 can fill ordinary party', () => assert.deepEqual(invitation(59, false, false, 4), [true, 0]));
check('bot 60 can convert full party', () => assert.deepEqual(invitation(60, false, false, 5), [true, 1]));
check('player 1 can convert full party', () => assert.deepEqual(invitation(1, true, false, 5), [true, 1]));
check('player 1 can invite into raid', () => assert.deepEqual(invitation(1, true, true, 39), [true, 0]));
let acceptance = between(acceptSource, 'if (grp->IsRaidGroup()', '\n\t\t\tif (!ai->GetSecurity()');
acceptance = cpp(acceptance).replace(/WorldPacket data\(SMSG_GROUP_DECLINE, 10\);\s*data << bot.GetName\(\);\s*sServerFacade.SendPacket\(inviter, data\);/, 'decline();');
const acceptGuard = new Function('grp', 'inviter', 'bot', 'IsRealPlayer', 'decline', acceptance + 'return true;');
function accepted(raid, level, real) {
    let removed = 0;
    const value = acceptGuard({ IsRaidGroup: () => raid }, person(level, real), { UninviteFromGroup() { ++removed; } }, isReal, () => {});
    return [value, removed];
}
check('stale underlevel bot raid invitation refused', () => assert.deepEqual(accepted(true, 59, false), [false, 1]));
check('level 60 bot raid invitation retained', () => assert.deepEqual(accepted(true, 60, false), [true, 0]));
check('player 1 raid invitation retained', () => assert.deepEqual(accepted(true, 1, true), [true, 0]));
check('ordinary bot party invitation retained', () => assert.deepEqual(accepted(false, 1, false), [true, 0]));
const requestLevel = { PLAYERBOT_SECURITY_INVITE: 3, PLAYERBOT_SECURITY_ALLOW_ALL: 4 };
let invitationContext = between(securitySource, 'Group* const invitation = bot->GetGroupInvite();', '\n    PlayerbotSecurityLevel realLevel');
const bypass = new Function('bot', 'from', 'level', 'PlayerbotSecurityLevel', 'IsRealPlayer', cpp(invitationContext) + 'return Boolean(playerLedInvite);');
function ignoreLevel(real, leader, pending, level = 3) {
    return bypass({ GetGroupInvite: () => pending ? { IsLeader: () => leader } : null }, person(1, real), level, requestLevel, isReal);
}
check('real leader first party invitation gets level exception', () => assert.equal(ignoreLevel(true, true, true), true));
check('bot invitation gets no security exception', () => assert.equal(ignoreLevel(false, true, true), false));
check('nonleader invitation gets no exception', () => assert.equal(ignoreLevel(true, false, true), false));
check('ordinary chat gets no exception', () => assert.equal(ignoreLevel(true, true, false), false));
check('higher privilege request gets no exception', () => assert.equal(ignoreLevel(true, true, true, 4), false));
const levels = { PLAYERBOT_SECURITY_DENY_ALL: 0, PLAYERBOT_SECURITY_TALK: 1, PLAYERBOT_SECURITY_ALLOW_ALL: 4 };
const reasons = { PLAYERBOT_DENY_LOW_LEVEL: 'level', PLAYERBOT_DENY_GEARSCORE: 'gear', PLAYERBOT_DENY_OPPOSING: 'faction', PLAYERBOT_DENY_BG: 'bg', PLAYERBOT_DENY_LFG: 'lfg' };
let filters = between(securitySource, 'if (GetBotAI(bot)->IsOpposing(from))', '/*if (sServerFacade.UnitIsDead(bot))');
filters = cpp(filters).replaceAll('*reason', 'reason.value');
const securityFilters = new Function('bot', 'from', 'playerLedInvite', 'reason', 'sPlayerbotAIConfig', 'sWorld', 'GetBotAI', 'PlayerbotSecurityLevel', 'DenyReason',
    filters + 'return 3;');
function secured({ bypass = true, gear = false, opposing = false, bg = false, fromLevel = 1 } = {}) {
    const bot = { GetLevel: () => 60, GetGuildId: () => 0, InBattleGroundQueue: () => bg, GetObjectGuid: () => 7 };
    const from = { GetLevel: () => fromLevel, GetGuildId: () => 0 };
    const reason = {};
    const value = securityFilters(bot, from, bypass, reason, { levelCheck: 30, gearscorecheck: gear },
        { getConfig: key => key === 'maxlevel' ? 60 : false, GetLFGQueue: () => ({ IsPlayerInQueue: () => false }) },
        () => ({ IsOpposing: () => opposing, GetEquipGearScore: p => p === bot ? 100 : 1 }),
        levels, reasons);
    return [value, reason.value];
}
globalThis.CONFIG_BOOL_ALLOW_TWO_SIDE_INTERACTION_GROUP = 'crossfaction';
globalThis.CONFIG_UINT32_MAX_PLAYER_LEVEL = 'maxlevel';
check('normal level security remains', () => assert.deepEqual(secured({ bypass: false }), [1, 'level']));
check('only level security bypassed for player invite', () => assert.deepEqual(secured(), [3, undefined]));
check('gear security still applies', () => assert.deepEqual(secured({ gear: true, fromLevel: 30 }), [1, 'gear']));
check('faction security still applies', () => assert.deepEqual(secured({ opposing: true }), [0, 'faction']));
check('BG security still applies', () => assert.deepEqual(secured({ bg: true }), [1, 'bg']));
const needs = new Function('ai', cpp(body(leaveSource, 'bool NeedsUnderlevelRaidDisband(')));
let execute = cpp(body(leaveSource, 'bool LeaveFarAwayAction::Execute('))
    .replaceAll('GetValue<int32>', 'GetValue')
    .replace('sWorld.AddAsyncTask([groupId, leaderGuid]()', 'sWorld.AddAsyncTask(() =>')
    .replace(/for \(auto const& slot : group.GetMemberSlots\(\)\)/, 'for (const slot of group.GetMemberSlots())')
    .replace('delete group;', 'deleteGroup(group);');
const run = new Function('ai', 'bot', 'context', 'sWorld', 'sObjectMgr', 'GetBotAI', 'NeedsUnderlevelRaidDisband', 'uint32', 'int32', 'deleteGroup', 'Leave', execute);
function scene() {
    const tasks = [], calls = [], players = new Map(), groups = new Map();
    const player = (guid, level = 59, real = false) => {
        const p = person(level, real);
        Object.assign(p, { guid, group: null, safe: true, combat: false, instance: false, bg: false, queue: false, transport: false, taxi: false, teleport: false,
            GetGroup() { return this.group; }, IsInWorld() { return this.safe; }, IsBeingTeleported() { return this.teleport; },
            FindMap() { return {}; }, GetMap() { return { Instanceable: () => this.instance }; }, IsInCombat() { return this.combat; },
            InBattleGround() { return this.bg; }, InBattleGroundQueue() { return this.queue; }, GetTransport() { return this.transport; }, IsTaxiFlying() { return this.taxi; } });
        let pending = 0;
        p.context = { GetValue: () => ({ Get: () => pending, Set: v => { pending = v; } }) };
        p.ai = { GetBot: () => p, IsRealPlayer: () => p.real, GetAiObjectContext: () => p.context, GetGroupMaster: () => players.get(p.group?.leader) };
        players.set(guid, p);
        return p;
    };
    const leader = player(1), member = player(2);
    const group = { id: 7, leader: 1, raid: true, bg: false, members: [1, 2, 3],
        IsRaidGroup() { return this.raid; }, isBGGroup() { return this.bg; }, IsLeader(guid) { return this.leader === guid; },
        GetId() { return this.id; }, GetMemberSlots() { return this.members.map(guid => ({ guid })); },
        Disband() { calls.push('disband'); for (const p of players.values()) if (p.group === this) p.group = null; } };
    leader.group = member.group = group; groups.set(group.id, group);
    const invoke = () => run(leader.ai, leader, leader.context, { AddAsyncTask: task => tasks.push(task) },
        { GetPlayer: guid => players.get(guid), GetGroupById: id => groups.get(id), RemoveGroup: g => { calls.push('remove'); groups.delete(g.id); } },
        p => p.ai, needs, x => x >>> 0, x => x | 0, () => calls.push('delete'), () => { calls.push('normal leave'); return false; });
    return { leader, member, group, players, groups, tasks, calls, invoke };
}
check('one task per group; native disband includes offline members', () => {
    const s = scene(); s.invoke(); s.invoke();
    assert.equal(s.tasks.length, 1); assert.deepEqual(s.calls, []);
    s.tasks.shift()(); assert.deepEqual(s.calls, ['disband', 'remove', 'delete']);
    assert.equal(s.leader.GetGroup(), null); assert.equal(s.member.GetGroup(), null);
    assert.equal(s.leader.context.GetValue().Get(), 0);
});
for (const flag of ['combat', 'instance', 'bg', 'queue', 'transport', 'taxi', 'teleport']) {
    check('unsafe member defers and permits later retry: ' + flag, () => {
        const s = scene(); s.member[flag] = true; s.invoke(); s.tasks.shift()();
        assert.deepEqual(s.calls, []); assert.equal(s.leader.context.GetValue().Get(), 0);
        s.member[flag] = false; s.invoke(); s.tasks.shift()();
        assert.deepEqual(s.calls, ['disband', 'remove', 'delete']);
    });
}
check('loading member defers cleanup', () => {
    const s = scene(); s.member.safe = false; s.invoke(); s.tasks.shift()(); assert.deepEqual(s.calls, []);
});
check('promotion to a real player protects raid', () => {
    const s = scene(); s.invoke(); s.group.leader = 2; s.member.real = true;
    s.tasks.shift()(); assert.deepEqual(s.calls, []);
});
check('selfbot real player leader protects raid', () => {
    const s = scene(); s.leader.real = true; assert.equal(needs(s.leader.ai), false);
});
check('level 60 before callback protects raid', () => {
    const s = scene(); s.invoke(); s.leader.level = 60; s.tasks.shift()(); assert.deepEqual(s.calls, []);
});
check('group switch before callback protects replacement', () => {
    const s = scene(); s.invoke(); s.leader.group = { IsRaidGroup: () => false };
    s.tasks.shift()(); assert.deepEqual(s.calls, []);
});
check('missing group before callback is harmless', () => {
    const s = scene(); s.invoke(); s.groups.clear(); s.tasks.shift()(); assert.deepEqual(s.calls, []);
});
check('offline leader before callback is harmless', () => {
    const s = scene(); s.invoke(); s.players.delete(1); s.tasks.shift()(); assert.deepEqual(s.calls, []);
});
check('BG raid excluded', () => {
    const s = scene(); s.group.bg = true; assert.equal(needs(s.leader.ai), false);
});
check('ordinary party excluded', () => {
    const s = scene(); s.group.raid = false; assert.equal(needs(s.leader.ai), false);
});
check('new queued group stamp survives old callback', () => {
    const s = scene(); s.invoke(); s.leader.context.GetValue().Set(8);
    s.groups.clear(); s.tasks.shift()(); assert.equal(s.leader.context.GetValue().Get(), 8);
});
check('cleanup retains native lifecycle and owner boundary', () => {
    assert.match(leaveSource, /AddAsyncTask\(\[groupId, leaderGuid\]/);
    const world = read('src/game/World.cpp');
    assert.ok(world.indexOf('_asyncTasksBusy[workDone]()') < world.indexOf('sMapMgr.Update(diff)'));
    const action = body(leaveSource, 'bool LeaveFarAwayAction::isUseful()');
    assert.ok(action.indexOf('NeedsUnderlevelRaidDisband(ai)') < action.indexOf('HasActivePlayerMaster()'));
    const native = read('src/game/Group/Group.cpp');
    assert.match(body(native, 'void Group::Disband('), /OnDisband\(this\)/);
    assert.match(body(native, 'void Group::Disband('), /DELETE FROM group_member/);
});

let lfgLevels = between(body(inviteSource, 'bool LfgAction::Execute('), 'Group* const requestedGroup', 'std::string param = requestedSize;');
lfgLevels = cpp(lfgLevels).replace('std.string const requestedSize', 'const requestedSize');
const lfgLevelGate = new Function('requester', 'bot', 'event', 'IsRealPlayer', 'DEFAULT_MAX_LEVEL', lfgLevels + 'return true;');
let lfgRaid = between(body(inviteSource, 'bool LfgAction::Execute('), 'if (!IsRealPlayer(requester)', 'std::unordered_map');
lfgRaid = cpp(lfgRaid).replaceAll('param.empty()', '(param.length === 0)').replaceAll('std.stoi', 'Number');
const lfgRaidGate = new Function('requester', 'group', 'param', 'IsRealPlayer', 'MAX_GROUP_SIZE', lfgRaid + 'return true;');
function lfg(real, leaderLevel, botLevel, size, raid = false) {
    const requester = person(leaderLevel, real), bot = person(botLevel);
    const group = raid ? { IsRaidGroup: () => true, IsLeader: () => true } : null;
    requester.GetGroup = () => group;
    return lfgLevelGate(requester, bot, { getParam: () => size }, isReal, 60) &&
        lfgRaidGate(requester, group, size, isReal, 5);
}
check('player 1 LFG raid with bot 60', () => assert.equal(lfg(true, 1, 60, '40'), true));
check('player 60 LFG raid with bot 1', () => assert.equal(lfg(true, 60, 1, '40'), true));
check('ordinary LFG party level rule retained', () => assert.equal(lfg(true, 1, 60, '5'), false));
check('bot 59 cannot form raid through explicit LFG size', () => assert.equal(lfg(false, 59, 59, '20'), false));
check('bot 59 cannot extend existing raid through LFG', () => assert.equal(lfg(false, 59, 59, '5', true), false));
check('bot 59 can use ordinary LFG party', () => assert.equal(lfg(false, 59, 59, '5'), true));
check('bot 60 can use raid LFG', () => assert.equal(lfg(false, 60, 60, '40'), true));
const join = body(inviteSource, 'bool JoinGroupAction::Execute(');
const joinGuard = new Function('event', 'master', 'IsRealPlayer',
    cpp(between(join, 'if(event.getSource() == "create group"', 'group->ConvertToRaid();')) + 'return true; return false;');
check('create group command cannot convert bot 59 party', () => assert.equal(joinGuard({ getSource: () => 'create group' }, person(59), isReal), false));
check('create group command can convert bot 60 party', () => assert.equal(joinGuard({ getSource: () => 'create group' }, person(60), isReal), true));
check('create group command can convert player 1 party', () => assert.equal(joinGuard({ getSource: () => 'create group' }, person(1, true), isReal), true));
check('native raid capacity and Hardcore gates retained', () => {
    const groupHeader = read('src/game/Group/Group.h');
    const full = body(groupHeader, 'bool IsFull() const');
    const isFull = new Function('m_groupType', 'm_memberSlots', 'GROUPTYPE_NORMAL', 'MAX_GROUP_SIZE', 'MAX_RAID_SIZE', full);
    assert.equal(isFull(1, { size: () => 39 }, 0, 5, 40), false);
    assert.equal(isFull(1, { size: () => 40 }, 0, 5, 40), true);
    const handler = read('src/game/Handlers/GroupHandler.cpp');
    assert.match(body(handler, 'void WorldSession::HandleGroupInviteOpcode('), /HandleHardcoreInteraction/);
    assert.match(body(handler, 'void WorldSession::HandleGroupAcceptOpcode('), /HandleHardcoreInteraction/);
});

console.log('BotRaidPolicyTest: ' + checks + ' checks passed (extracted source; no C++ build).');

