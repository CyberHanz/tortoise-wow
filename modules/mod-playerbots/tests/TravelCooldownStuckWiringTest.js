// TRAVEL_COOLDOWN_STUCK_FIX_20261121: production wiring for spent-retry
// COOLDOWN / route-failure expire. No build required.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const root = path.join(__dirname, '../src/playerbot');
const read = file => fs.readFileSync(path.join(root, file), 'utf8');

const policy = read('TravelMovePolicy.h');
assert.match(policy, /RouteFailureShouldExpire/);
assert.match(policy, /SpentRetryActiveCooldownNeedsExpire/);
assert.match(policy, /TRAVEL_COOLDOWN_STUCK_FIX_20261121/);

const move = read('strategy/actions/MoveToTravelTargetAction.cpp');
assert.match(move, /RouteFailureShouldExpire\(true\)/);
assert.match(move, /TRAVEL_STATUS_EXPIRED/);
assert.match(move, /move_retry_max/);
// Route failure must not park an active destination in COOLDOWN.
const retryBlock = move.slice(move.indexOf('if (target->IsMaxRetry(true))'),
    move.indexOf('target->SetForced(false)', move.indexOf('if (target->IsMaxRetry(true))')));
assert.match(retryBlock, /SetStatus\(TravelStatus::TRAVEL_STATUS_EXPIRED\)/);
assert.doesNotMatch(retryBlock, /SetStatus\(TravelStatus::TRAVEL_STATUS_COOLDOWN\)\s*;/);

const travel = read('strategy/actions/TravelAction.cpp');
assert.match(travel, /spent_retry_cooldown/);
assert.match(travel, /SpentRetryActiveCooldownNeedsExpire/);

const values = read('strategy/values/TravelValues.cpp');
assert.match(values, /SpentRetryActiveCooldownNeedsExpire/);
assert.match(values, /TravelTargetTimedOutValue::Calculate/);

console.log('TravelCooldownStuckWiringTest passed');
