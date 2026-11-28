#!/usr/bin/env python3
# GHOST_WATER_PATH_PROGRESS_20261120 route regression test.
# Extracts the production TravelPath::cutTo, shouldMoveToNextPoint,
# getNextPoint and ClipPath from src/playerbot/TravelNode.cpp, and MoveTo2's
# surface lift and DispatchMovement's GHOST_WATER_PATH_PROGRESS block from
# src/playerbot/strategy/actions/MovementActions.cpp, and the core
# PathFinder GHOST_STEEP_START_POCKET block from src/game/Maps/PathFinder.cpp,
# compiles them with
# WaterPathRouteHarness.cpp and runs the scenarios. When the Detour
# sources (dep/recastnavigation) and the map 0 data (data-7272-new or the
# directory given with --data) are present, the real Lordamere Lake navmesh
# scenario runs too; otherwise it is reported as skipped.
# Usage: python3 WaterPathRouteTest.py [--root X:/] [--data DIR/] [--travelnode FILE] [--movement FILE] [--pathfinder FILE] [--pre]
import argparse, glob, os, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser()
ap.add_argument('--root', default=os.path.normpath(os.path.join(here, '..', '..', '..')))
ap.add_argument('--data', default=None)
ap.add_argument('--travelnode', default=None)
ap.add_argument('--movement', default=None)
ap.add_argument('--pathfinder', default=None)
ap.add_argument('--pre', action='store_true', help='source without WaterPathProgress (comparison run)')
a = ap.parse_args()

module = os.path.join(a.root, 'modules', 'mod-playerbots')
src = a.travelnode or os.path.join(module, 'src', 'playerbot', 'TravelNode.cpp')
text = open(src, encoding='utf-8', errors='replace').read()

def function(signature):
    i = text.index(signature)
    j = text.index('{', i)
    depth = 0
    for k in range(j, len(text)):
        if text[k] == '{': depth += 1
        elif text[k] == '}':
            depth -= 1
            if depth == 0:
                return text[i:k + 1] + '\n\n'
    raise SystemExit('unterminated ' + signature)

fragment = ''.join(function(s) for s in (
    'bool TravelPath::cutTo(',
    'bool TravelPath::shouldMoveToNextPoint(',
    'std::vector<PathNodePoint>::iterator TravelPath::getNextPoint(',
    'void TravelPath::ClipPath('))

moves = open(a.movement or os.path.join(module, 'src', 'playerbot', 'strategy', 'actions', 'MovementActions.cpp'),
             encoding='utf-8', errors='replace').read()

def block(src, start, end, required=True):
    i = src.find(start)
    if i < 0:
        if required:
            raise SystemExit('missing block ' + start)
        return ''
    return src[i:src.index(end, i)] + '\n'

dispatch = moves[moves.index('bool MovementAction::DispatchMovement('):]
lift = block(moves[moves.index('bool MovementAction::MoveTo2('):], '    uint32 td31WaterAdj = 0;', '\n\n    if (!react)')
guard = block(dispatch, '    // GHOST_WATER_PATH_PROGRESS_20261120', '    // Same-endpoint short-circuit', required=not a.pre)

work = tempfile.mkdtemp(prefix='waterpathroute-')
open(os.path.join(work, 'route_fragment.inc'), 'w').write(fragment)
open(os.path.join(work, 'lift_block.inc'), 'w').write(lift)
open(os.path.join(work, 'guard_block.inc'), 'w').write(guard)
pathfinder_src = a.pathfinder or os.path.join(a.root, 'src', 'game', 'Maps', 'PathFinder.cpp')
pocket = ''
if os.path.isfile(pathfinder_src):
    pf = open(pathfinder_src, encoding='utf-8', errors='replace').read()
    pocket = block(pf, '    // GHOST_STEEP_START_POCKET_20261120', '    // BOT_STEEP_SLOPES_C1_20261002: the search did not leave', required=False)
open(os.path.join(work, 'pocket_block.inc'), 'w').write(pocket)
cmd = ['g++', '-std=c++17', '-O1', '-w', '-I' + work, '-I' + os.path.join(module, 'src', 'playerbot')]
if a.pre: cmd.append('-DWPR_PRE')
if 'PointsArray pocketSwimPrefix' in pocket: cmd.append('-DWPR_POCKET_SWIM')
if 'Unit const* mover)' not in fragment: cmd.append('-DWPR_OLD_SIGNATURE')  # comparison runs on older sources
if 'bool localPullSafety)' in fragment: cmd.append('-DWPR_LOCAL_PULL_SIGNATURE')
detour = os.path.join(a.root, 'dep', 'recastnavigation', 'Detour')
data = a.data or os.path.join(a.root, 'data-7272-new') + os.sep
run = [os.path.join(work, 'route')]
if os.path.isdir(os.path.join(detour, 'Source')) and os.path.isfile(os.path.join(data, 'mmaps', '000.mmap')):
    cmd += ['-DWPR_NAVMESH', '-I' + os.path.join(detour, 'Include')] + sorted(glob.glob(os.path.join(detour, 'Source', '*.cpp')))
    run.append(data)
else:
    print('SKIP real navmesh scenario: Detour sources or map 0 data not found')
cmd += [os.path.join(here, 'WaterPathRouteHarness.cpp'), '-o', run[0]]
if subprocess.call(cmd) != 0:
    sys.exit('FAIL WaterPathRouteTest: harness does not compile')
sys.exit(subprocess.call(run))
