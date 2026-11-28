// GHOST_HEALER_ANCHOR_PROGRESS_20261120 + GHOST_STEEP_START_POCKET_20261120 wiring.
// Run: node modules/mod-playerbots/tests/GhostRecoveryP3WiringTest.js
'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');

const bot = path.join(__dirname, '..', 'src', 'playerbot');
const coreMaps = path.join(__dirname, '..', '..', '..', 'src', 'game', 'Maps');
const read = (p) => fs.readFileSync(p, 'utf8');
const actions = read(path.join(bot, 'strategy', 'actions', 'ReviveFromCorpseAction.cpp'));
const approach = read(path.join(bot, 'SpiritHealerApproach.h'));
const between = (src, from, to) => {
    const a = src.indexOf(from);
    assert.ok(a >= 0, 'missing ' + from);
    const b = src.indexOf(to, a + from.length);
    assert.ok(b > a, 'missing ' + to);
    return src.slice(a, b);
};

// Anchor checks use the committed route and an explicit waiting observation.
const healer = between(actions, 'bool SpiritHealerAction::Execute', 'bool SpiritHealerAction::isUseful');
const anchorWalk = healer.slice(healer.indexOf('bool const unsafeAnchor'));
assert.ok(/if \(consistentRecovery\)/.test(anchorWalk), 'preserve native recovery exceptions');
assert.ok(anchorWalk.includes('SpiritHealerApproach::RemainingRouteDistance(position, movement.lastPath.getPath()'));
assert.ok(anchorWalk.includes('remaining, IsWaitingNotStuck(ai, bot), now)'));
assert.ok(anchorWalk.indexOf('AnchorProgress(') < anchorWalk.indexOf('if (MoveTo(grave.getMapId()'));
assert.ok(healer.includes('m_healerApproach.ResetAnchor();'), 'failure ends the observation');
assert.ok(approach.includes('if (waiting)') && approach.includes('!(anchor == anchorTarget)'));
assert.ok(!approach.includes('now - anchorSeen'), 'sampling cadence is not a pause');
assert.ok(approach.includes('routeProgress') && approach.includes('dx * dx + dy * dy + dz * dz >= 1.0f'));

// Core PathFinder: pocket start retried from a steep neighbour at tie distance.
const pf = read(path.join(coreMaps, 'PathFinder.cpp'));
const build = between(pf, 'void PathInfo::BuildPolyPath(', 'void PathInfo::BuildPointPath(');
const pocket = between(build, '// GHOST_STEEP_START_POCKET_20261120', '// BOT_STEEP_SLOPES_C1_20261002: the search did not leave');
assert.ok(build.indexOf('// GHOST_STEEP_START_POCKET_20261120') > build.indexOf('uc_route_diag::Note("detour_findPath'), 'after the corridor is built');
assert.ok(/noSteepSlopes\(\) && startPoly != INVALID_POLYREF && endPoly != INVALID_POLYREF && startPoly != endPoly &&\s*m_polyLength == 1 && m_pathPolyRefs\[0\] == startPoly/.test(pocket),
    'only when the steep-free corridor cannot leave the start polygon');
assert.ok(/\(neighbourFlags & NAV_STEEP_SLOPES\)/.test(pocket) && /auto navRead = m_navMesh->acquireRead\(\);/.test(pocket), 'steep neighbours of the start polygon');
assert.ok(/distToSteep > distToStartPoly \+ STEEP_START_TIE_DIST/.test(pocket), 'same tie distance as the C1 start rule');
assert.ok(pocket.includes('m_sourceUnit->GetTerrain()->IsSwimmable') && pocket.includes('buildSurfaceSwimPath(previous, swimEntry)'), 'native validated swimming entry only');
assert.ok(pocket.includes('neighbourFlags & seedExcludeFlags') && pocket.includes('NAV_MAGMA | NAV_SLIME'), 'preserve other terrain restrictions');
assert.ok(/findPath\(steepNeighbours\[i\], endPoly, startPoint, endPoint,\s*&m_filter,/.test(pocket), 'same steep-free filter');
assert.ok(/retryPolys\[retryLength - 1\] == endPoly/.test(pocket) && pocket.includes('retryPolys + lastExit') && pocket.includes('startOnSteep = false;'), 'excluded seed is dropped from the retained corridor');
console.log('PASS GhostRecoveryP3WiringTest');
