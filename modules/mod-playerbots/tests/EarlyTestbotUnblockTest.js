// EARLY_TESTBOT_UNBLOCK_20261022: static wiring checks (node, no build).
// Run from modules/mod-playerbots/tests: node EarlyTestbotUnblockTest.js
'use strict';
const fs = require('fs');
const path = require('path');

const src = path.join(__dirname, '..', 'src', 'playerbot');
const read = (p) => fs.readFileSync(path.join(src, p), 'utf8');

const travelMgr = read('TravelMgr.cpp');
const travelMgrH = read('TravelMgr.h');
const lockH = read('StartZoneLock.h');
const rpg = read(path.join('strategy', 'actions', 'ChooseRpgTargetAction.cpp'));
const travel = read(path.join('strategy', 'actions', 'ChooseTravelTargetAction.cpp'));

let failed = 0;
function check(name, ok) {
    console.log((ok ? 'PASS ' : 'FAIL ') + name);
    if (!ok) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return '';
    let i = text.indexOf('{', start), depth = 0;
    for (let j = i; j < text.length; j++) {
        if (text[j] === '{') depth++;
        else if (text[j] === '}' && --depth === 0) return text.slice(i, j + 1);
    }
    return '';
}

// 1. Box: loaded for everyone, filtered per search for non-organic bots.
const load = body(travelMgr, 'void TravelMgr::LoadQuestTravelTable()');
check('load: box check no longer skips a point', !/IsInBlackstoneOrThalassian\([^)]*\)\)\s*continue;/.test(load));
check('load: box points are counted', /startZoneBoxQuestPoints\+\+/.test(load) && /startZoneBoxOtherPoints\+\+/.test(load));
check('load: summary line', /EarlyTestbotUnblock: %u quest point links/.test(load));
const parts = body(travelMgr, 'PartitionedTravelList TravelMgr::GetPartitions(');
check('search: box applied only when not organic', /applyLegacyStartZoneBox\s*=\s*!info\.IsOrganic\(\)/.test(parts));
check('search: box check before level check', parts.indexOf('IsLegacyStartZoneBoxPoint(dest, *position)') > 0 &&
    parts.indexOf('IsLegacyStartZoneBoxPoint(dest, *position)') < parts.indexOf('IsLocationLevelValid(*position'));
check('search: box point falls back to farther points (sawDown)', /IsLegacyStartZoneBoxPoint\(dest, \*position\)\)\s*\{\s*sawDown = true;\s*return;/.test(parts));
const legacy = body(travelMgr, 'static bool IsLegacyStartZoneBoxPoint(');
check('legacy rule keeps Blackstone quest GOs', /GetEntry\(\) < 0 && position\.getMapId\(\) == 1/.test(legacy));
check('legacy rule leaves explore/fishing alone', /purpose < uint32\(TravelDestinationPurpose::GatherFishing\)/.test(legacy));

// 2. High Elf lock: bare zone cells within a radius, other races unchanged.
check('lock: High Elf radius 420', /\{ 10, 0, 5225, "Brinthilien", \{ 5533, 3881, 0, 0, 0, 0 \}, 420\.0f \}/.test(lockH));
check('lock: other entries have no radius', (lockH.match(/\}, \d+\.\d+f \}/g) || []).length === 1);
check('lock: zone cell needs areaId == zoneId and distance', /areaId == start\.zoneId && distance2d <= start\.zoneCellRadius/.test(lockH));
const inStart = body(travelMgr, 'bool TravelMgr::IsInStartArea(');
check('lock: listed areas first, zone cell second', inStart.indexOf('IsListedStartArea') < inStart.indexOf('AcceptsZoneCell'));
check('lock: candidate radius still applied', /startDistance > start_zone_lock::CANDIDATE_RADIUS/.test(inStart));

// 3. Hand-in before crowd limit, organic only.
check('rpg: crowd bypass gated by organicLevelGuard', /if \(crowded && organicLevelGuard &&/.test(rpg));
check('rpg: bypass uses can turn in quest npc', /AI_VALUE2\(bool, "can turn in quest npc", questEntry\)/.test(rpg));
check('rpg: crowd limit itself unchanged', /SkipCrowdedRpgTarget\(occupancy->second, isTravelTarget, urand\(5, 15\)\)/.test(rpg));

// 5. Diagnostics.
check('diag: declared', /static void LogEarlyQuestDiag\(Player\* bot/.test(travelMgrH));
check('diag: rate limited', /g_earlyQuestDiagLog\.Allow\(/.test(travelMgr));
check('diag: no_taker_destination for organic only', /if \(earlyQuestDiag\)/.test(travel) && /"no_taker_destination"/.test(travel));

// 4. No teleport, no quest credit added by this patch.
const added = [load, parts, legacy, inStart, body(travelMgr, 'void TravelMgr::LogEarlyQuestDiag(')].join('\n');
check('no teleport or quest credit in patched code', !/TeleportTo|KilledMonster|CompleteQuest|AreaExploredOrEventHappens|RewardQuest\(/.test(added));

console.log(failed ? failed + ' failed' : 'all passed');
process.exitCode = failed ? 1 : 0;
