// TRAVEL_EXPIRED_ARRIVAL_20261121: an expired TRAVEL clock that is already
// inside WithinUseRange starts work before the close-extend can refresh it.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const root = path.join(__dirname, '../src/playerbot');
const read = file => fs.readFileSync(path.join(root, file), 'utf8');
const header = read('QuestGoTravel.h');
const mgr = read('TravelMgr.cpp');

assert.match(header, /TRAVEL_EXPIRED_ARRIVAL_20261121/);
assert.match(header, /enum class ExpiredTravelStep/);
assert.match(header, /inline ExpiredTravelStep ExpiredTravelOnTimer\(float distance, float useRange, float travelRadius, bool moveRetryMaxed, bool extendRetryMaxed\)/);
assert.match(header, /if \(WithinUseRange\(distance, useRange, travelRadius\)\)\s*return ExpiredTravelStep::Arrive;/);
assert.doesNotMatch(header, /\b(1689|6928|7728|92015)\b/);

const expiry = mgr.indexOf('if (statusTime != 0 && GetTimeLeft() <= 0 && !IsForced())');
assert.ok(expiry !== -1, 'expired-timer block kept, and still skips forced travel');
const running = mgr.indexOf('if (GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL)', expiry);
assert.ok(running > expiry, 'the running-timer arrival block is still after the expiry block');
const expiredBlock = mgr.slice(expiry, running);

assert.match(expiredBlock, /ExpiredTravelOnTimer\(\s*dist, useRange, radius, moveRetryMaxed, extendRetryMaxed\)/);
assert.match(expiredBlock, /QuestUseRange\(bot, tDestination->GetEntry\(\)\)/);
assert.match(expiredBlock, /tDestination->GetRadiusMin\(\)/);
const arrive = expiredBlock.indexOf('ExpiredTravelStep::Arrive');
const extend = expiredBlock.indexOf('IncRetry(false)');
assert.ok(arrive !== -1 && extend !== -1 && arrive < extend, 'arrival is decided before a close-extend increment');
assert.match(expiredBlock, /if \(step == quest_go_travel::ExpiredTravelStep::Arrive\)[\s\S]*beginArrivedWork\(\);\s*return;/);
assert.match(expiredBlock, /if \(step == quest_go_travel::ExpiredTravelStep::Extend\)[\s\S]*IncRetry\(false\)/);
assert.doesNotMatch(expiredBlock, /\b(1689|6928|7728|92015)\b/);

const workStart = mgr.indexOf('auto beginArrivedWork');
assert.ok(workStart !== -1 && workStart < expiry, 'arrived work is defined before the expiry branch uses it');
const workBody = mgr.slice(workStart, expiry);
assert.match(workBody, /SetStatus\(TravelStatus::TRAVEL_STATUS_WORK\)/);
assert.match(workBody, /arrived_travel_once/);

// WORK and cooldown timeouts stay on the expiry path, after the TRAVEL step.
assert.match(expiredBlock, /objective_extended/);
assert.match(expiredBlock, /SetStatus\(TravelStatus::TRAVEL_STATUS_EXPIRED\)/);

const runningBlock = mgr.slice(running, mgr.indexOf('if (GetStatus() != TravelStatus::TRAVEL_STATUS_COOLDOWN)', running));
assert.match(runningBlock, /quest_go_travel::WithinUseRange\(\s*pointDistance, useRange, tDestination->GetRadiusMin\(\)\)/);
assert.match(runningBlock, /beginArrivedWork\(\)/);
assert.doesNotMatch(runningBlock, /ExpiredTravelOnTimer/);

console.log('TravelExpiredArrivalWiringTest passed');
