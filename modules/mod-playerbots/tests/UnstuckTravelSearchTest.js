// No build required: execute the production search-ownership condition after
// mechanical C++ syntax substitution. Native future/thread tests live in
// tests/architecture/TravelFutureLifecycleTest.cpp and still need a test build.
// Optional argv[2]: pre-fix UnstuckAction.cpp, to reproduce the regression.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const root = path.join(__dirname, '../src/playerbot');
const read = file => fs.readFileSync(path.join(root, file), 'utf8');
const source = process.argv[2] ? fs.readFileSync(process.argv[2], 'utf8') :
    read('strategy/actions/UnstuckAction.cpp');
const helper = source.slice(source.indexOf('UnstuckAction::DangerEscapeResult UnstuckAction::TryStuckDangerEscape()'));
const guardStart = helper.indexOf('if (target->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE');
assert.ok(guardStart >= 0, 'production PREPARE guard exists');
const guardEnd = helper.indexOf('return DangerEscapeResult::Deferred;', guardStart) +
    'return DangerEscapeResult::Deferred;'.length;
const guard = helper.slice(guardStart, guardEnd)
    .replaceAll('target->GetStatus()', 'target.status')
    .replaceAll('TravelStatus::TRAVEL_STATUS_PREPARE', "'PREPARE'")
    .replaceAll('*AI_VALUE(FutureDestinations*, "future travel destinations")', 'future')
    .replaceAll('DangerEscapeResult::Deferred', 'true');
const exclusions = helper.match(/if \([^;]*?bot->IsInCombat\(\)\)\s*return DangerEscapeResult::NotApplicable;/);
assert.ok(exclusions, 'native death/combat exclusions exist');
const earlyReturn = exclusions[0]
    .replaceAll('bot->IsAlive()', 'alive')
    .replaceAll('ai->IsStateActive(BotState::BOT_STATE_COMBAT)', 'combatState')
    .replaceAll('bot->IsInCombat()', 'combat')
    .replaceAll('DangerEscapeResult::NotApplicable', 'false');
const defer = new Function('target', 'future', 'IsTravelSearchPending', 'alive', 'combatState', 'combat',
    earlyReturn + '\n' + guard + '\nreturn false;');
const beforeSafety = guardStart < helper.indexOf('TravelNodeMap::travelRouteSafetyContext');
const pending = future => future.valid && !future.ready;

// Model only the surrounding native lifecycle: the extracted guard decides
// whether automatic unstuck is allowed to invoke Reset(true). Geometry, engine
// scheduling and actual async workers are deliberately outside this JS test.
function unstuck(state, safetyActive, startsInDanger) {
    if ((beforeSafety || (safetyActive && startsInDanger)) &&
        defer(state, state.future, pending, state.alive !== false, !!state.combatState, !!state.combat))
        return false;
    state.status = 'EXPIRED';
    state.purpose = '';
    if (!pending(state.future)) state.future.valid = false;
    state.resets++;
    return true;
}
function request(state) {
    if (state.status === 'PREPARE' || pending(state.future)) return false;
    state.status = 'PREPARE';
    state.purpose = 'quest';
    state.future = {valid: true, ready: false};
    return true;
}
function choose(state, result) {
    if (state.status !== 'PREPARE' || !state.future.valid || pending(state.future)) return false;
    state.future.valid = false;
    state.status = result.length ? 'READY' : 'NONE';
    return result.length > 0;
}

for (const population of ['RNDBOT', 'TESTBOT', 'other autonomous bot']) {
    for (const [active, danger] of [[true, false], [false, false], [true, true]]) {
        const state = {status: 'EXPIRED', purpose: '', future: {valid: false}, resets: 0};
        assert.ok(request(state));
        for (let tick = 0; tick < 120; tick++) unstuck(state, active, danger);
        assert.equal(state.status, 'PREPARE', `${population}: stationary PREPARE outside danger was reset`);
        assert.equal(state.purpose, 'quest', 'search purpose survived repeated movement-stuck events');
        state.future.ready = true;
        unstuck(state, active, danger); // chooser has not run yet: ready still belongs to PREPARE
        assert.ok(choose(state, ['native destination']), 'completed search can reach native READY');
        assert.equal(state.resets, 0);
    }
}

// A full reset from another owner has already invalidated this search. Do not
// adopt the stale result or repeatedly reset while its worker is finishing.
const stale = {status: 'EXPIRED', purpose: '', future: {valid: true, ready: false}, resets: 0};
for (let tick = 0; tick < 120; tick++) {
    assert.equal(unstuck(stale, false, false), false);
    assert.equal(request(stale), false);
}
stale.future.ready = true;
assert.equal(choose(stale, ['stale destination']), false);
assert.ok(request(stale), 'ready stale future allows a new native request');
stale.future.ready = true;
assert.equal(choose(stale, []), false);
assert.equal(stale.status, 'NONE', 'empty search leaves PREPARE through the native chooser');
assert.equal(unstuck(stale, false, false), true, 'genuine idle recovery remains available');
assert.ok(request(stale));
stale.future.ready = true;
assert.ok(choose(stale, ['retry destination']));

// Also retain legacy reset behavior for every non-search status.
for (const status of ['NONE', 'EXPIRED', 'READY', 'TRAVEL', 'WORK', 'COOLDOWN']) {
    const state = {status, purpose: '', future: {valid: false}, resets: 0};
    assert.ok(unstuck(state, false, false), status);
}

for (const exception of [{alive: false}, {combat: true}, {combatState: true}]) {
    const state = {status: 'PREPARE', purpose: 'quest', future: {valid: true, ready: false}, resets: 0, ...exception};
    assert.ok(unstuck(state, false, false), 'death/combat retains legacy recovery');
}

const chooser = read('strategy/actions/ChooseTravelTargetAction.cpp');
const reset = read('PlayerbotAI.cpp');
assert.match(source, /if \(moveStuck \|\| moveLongStuck\)[\s\S]*TryStuckDangerEscape\(\)/);
assert.match(source, /case DangerEscapeResult::Deferred:\s*return false;/);
assert.match(helper, /!bot->IsAlive\(\) \|\| ai->IsStateActive\(BotState::BOT_STATE_COMBAT\) \|\| bot->IsInCombat\(\)\)\s*return DangerEscapeResult::NotApplicable;/);
assert.doesNotMatch(helper, /IsOrganic|IsRandomBot|GetAccountId|Palonia|14449|TeleportTo\(/);
assert.match(chooser, /GetStatus\(\) != TravelStatus::TRAVEL_STATUS_PREPARE\)\s*return false;/);
assert.match(reset, /target->SetStatus\(TravelStatus::TRAVEL_STATUS_EXPIRED\)[\s\S]*if \(!IsTravelSearchPending\(\*future\)\)\s*\*future = FutureDestinations\(\);[\s\S]*RESET_AI_VALUE2\(std::string, "manual string", "future travel purpose"\)/);
assert.match(read('strategy/values/TravelValues.h'), /future.valid\(\) && future.wait_for\(std::chrono::seconds\(0\)\) != std::future_status::ready/);
assert.equal((helper.match(/IsTravelSearchPending\(/g) || []).length, 1);
assert.ok(beforeSafety, 'ownership precedes all RouteSafety gates');
console.log('PASS unstuck/search lifecycle: repeated requests, pending/ready/stale/empty results, retry, all bot types, danger and RouteSafety off');
