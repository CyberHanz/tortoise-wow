// STEEP_START_TIE_FIX_20261121 wiring.
// Run: node modules/mod-playerbots/tests/SteepStartTieFixWiringTest.js
'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');

const pfPath = path.join(__dirname, '..', '..', '..', 'src', 'game', 'Maps', 'PathFinder.cpp');
const pf = fs.readFileSync(pfPath, 'utf8');
const between = (src, from, to) => {
    const a = src.indexOf(from);
    assert.ok(a >= 0, 'missing ' + from);
    const b = src.indexOf(to, a + from.length);
    assert.ok(b > a, 'missing ' + to);
    return src.slice(a, b);
};

const build = between(pf, 'void PathInfo::BuildPolyPath(', 'void PathInfo::BuildPointPath(');
const tie = between(build,
    '// Detour never filters the start polygon',
    'uc_route_diag::Note("native_polys start=');

assert.ok(tie.includes('STEEP_START_TIE_FIX_20261121'), 'fix marker on the C1 tie');
assert.ok(tie.includes('STEEP_START_TIE_DIST'), 'still uses the C1 tie distance');
assert.ok(tie.includes('hasUsableNonSteepNeighbour'), 'dead-end neighbour probe');
assert.ok(/neighbourFlags & NAV_STEEP_SLOPES/.test(tie), 'skips steep neighbours');
assert.ok(tie.includes('m_filter.getIncludeFlags()') && tie.includes('m_filter.getExcludeFlags()'),
    'same passFilter contract as the search');
assert.ok(tie.includes('neighbourPoly->getType() != DT_POLYTYPE_GROUND'), 'ground neighbours only');
assert.ok(tie.includes('acquireRead()'), 'navmesh read scope for link walk');
assert.ok(/CanSwim\(\) && m_sourceUnit->IsInWater\(\)/.test(tie) && tie.includes('IsSwimmable(startPos'),
    'swimmers keep the tie for GHOST_STEEP_START_POCKET');
assert.ok(tie.includes('hasUsableNonSteepNeighbour || swimmingStart'), 'usable neighbour or swim keeps tie');
assert.ok(tie.includes('startOnSteep = true') && tie.includes('rejected=dead_end_nonsteep'),
    'dry dead-end keeps the steep start');

// GHOST pocket recovery must remain after the corridor is built.
const ghost = between(build, '// GHOST_STEEP_START_POCKET_20261120',
    '// BOT_STEEP_SLOPES_C1_20261002: the search did not leave');
assert.ok(build.indexOf('STEEP_START_TIE_FIX_20261121') < build.indexOf('GHOST_STEEP_START_POCKET_20261120'),
    'tie fix runs before GHOST');
assert.ok(ghost.includes('buildSurfaceSwimPath') && ghost.includes('IsSwimmable'),
    'GHOST swim recovery untouched');

assert.ok(!/Ravanne|5529|guid\s*970|Dun Morogh/i.test(tie), 'no Ravanne-specific conditionals');

console.log('PASS SteepStartTieFixWiringTest');
