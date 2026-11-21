// TRAVEL_COOLDOWN_STUCK_FIX_20261121: production wiring for spent-retry
// route-failure expire gated on recovery memory. No build required.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const root = path.join(__dirname, '../src/playerbot');
const read = file => fs.readFileSync(path.join(root, file), 'utf8');

const policy = read('TravelMovePolicy.h');
assert.match(policy, /RouteFailureShouldExpire\(bool moveRetriesExhausted, bool failureRemembered\)/);
assert.match(policy, /return moveRetriesExhausted && failureRemembered/);
assert.match(policy, /TRAVEL_COOLDOWN_STUCK_FIX_20261121/);
assert.doesNotMatch(policy, /SpentRetryActiveCooldownNeedsExpire/);

const move = read('strategy/actions/MoveToTravelTargetAction.cpp');
assert.match(move, /move_retry_max/);
const retryBlock = move.slice(move.indexOf('if (target->IsMaxRetry(true))'),
    move.indexOf('target->SetForced(false)', move.indexOf('if (target->IsMaxRetry(true))')));
// Note result drives the status choice.
assert.match(retryBlock, /bool const remembered = target->NoteQuestTravelFailure/);
assert.match(retryBlock, /RouteFailureShouldExpire\(true,\s*remembered\)/);
assert.match(retryBlock, /SetStatus\(TravelStatus::TRAVEL_STATUS_EXPIRED\)/);
assert.match(retryBlock, /SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\)/);
// Recorded-failure path must still be able to expire (not COOLDOWN-only).
assert.match(retryBlock,
    /if \(RouteFailureShouldExpire\(true,\s*remembered\)\)[\s\S]*TRAVEL_STATUS_EXPIRED[\s\S]*else[\s\S]*TRAVEL_STATUS_COOLDOWN/);

const mgrH = read('TravelMgr.h');
assert.match(mgrH, /bool NoteQuestTravelFailure\(/);
assert.match(mgrH, /bool NoteNonQuestRouteFailure\(/);

const mgr = read('TravelMgr.cpp');
const noteQuest = mgr.slice(mgr.indexOf('bool TravelTarget::NoteQuestTravelFailure('),
    mgr.indexOf('bool TravelTarget::NoteNonQuestRouteFailure('));
assert.match(noteQuest, /return false;/);
assert.match(noteQuest, /return NoteNonQuestRouteFailure\(reason\)/);
assert.match(noteQuest, /return true;/);
const noteNon = mgr.slice(mgr.indexOf('bool TravelTarget::NoteNonQuestRouteFailure('),
    mgr.indexOf('void TravelTarget::NoteQuestTravelArrival('));
assert.match(noteNon, /return false;/);
assert.match(noteNon, /return true;/);

// Secondary release branch removed: leash / LLM-avoid COOLDOWN stays intact.
const travel = read('strategy/actions/TravelAction.cpp');
assert.doesNotMatch(travel, /SpentRetryActiveCooldownNeedsExpire/);
assert.doesNotMatch(travel, /spent_retry_cooldown/);
assert.doesNotMatch(travel, /TravelMovePolicy\.h/);

const values = read('strategy/values/TravelValues.cpp');
assert.doesNotMatch(values, /SpentRetryActiveCooldownNeedsExpire/);
assert.doesNotMatch(values, /TravelMovePolicy\.h/);
assert.match(values, /TravelTargetTimedOutValue::Calculate/);

console.log('TravelCooldownStuckWiringTest passed');
