#!/usr/bin/env python3
"""Compile current production rules, adapter, native assist and ClipPath bodies.

Only map/object storage is deterministic test data. No server or DB is started.
The output directory is explicit so this can run with g++ or clang++ locally.
"""
from pathlib import Path
import argparse
import re
import subprocess

ROOT = Path(__file__).resolve().parents[3]
BOT = ROOT / 'modules/mod-playerbots/src/playerbot'

def body(text, signature):
    start = text.index(signature)
    brace = text.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--compiler', default='g++')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    creature = (ROOT / 'src/game/Objects/Creature.cpp').read_text()
    (args.out / 'NativeLocalAssist.inc').write_text(body(creature, 'bool Creature::CanAssistTo('))
    (args.out / 'NativeLocalScope.inc').write_text(body(
        (BOT / 'strategy/values/DeadValues.cpp').read_text(), 'bool ai::UsesConsistentDeathRecovery('))
    adapter = (BOT / 'LocalPullSafetyWiring.h').read_text()
    (args.out / 'NativeLocalPull.inc').write_text(adapter[adapter.index('namespace ai'):])
    node = (BOT / 'TravelNode.cpp').read_text()
    clip = body(node, 'void TravelPath::ClipPath(')
    (args.out / 'NativeLocalClip.inc').write_text(clip)
    # Contract checks around the production call sites: the native body above
    # is exercised below, while these protect untouched eligibility/lifecycles.
    grind = (BOT / 'strategy/values/GrindTargetValue.cpp').read_text()
    assert grind.index('return unit;') < grind.index('local_pull::Candidates')
    assert grind.index('quest item is used on it') < grind.index('pullCandidates.Add')
    assert 'if (!localPullSafety && verdict' in grind
    assert 'if (local_pull::Applies(ai))\n        memberCount = 1;' in grind
    assert 'risk.Allowed(safety.Limit()) && safety.LevelAllowed(target, quest)' in grind
    movement = (BOT / 'strategy/actions/MovementActions.cpp').read_text()
    assert '!playerDirectedMovement && !react && requestPriority != MovementPriority::MOVEMENT_COMBAT' in movement
    assert movement.index('TryContinueRunningMove(lastMove') < movement.index('movePath.ClipPath')
    empty = movement[movement.index('LOCAL_PULL_SAFETY_20261123: refusal'):]
    assert empty.index('failedPathRetryUntil = nowMs + sPlayerbotAIConfig.pathFailureRetryMs') < empty.index('return false;')
    assert 'CachedTargets()' in clip and 'GetUntypedValue("possible targets")' in clip
    assert 'AI_VALUE_LAZY(std::list<ObjectGuid>, "possible targets")' not in clip
    code = re.sub(r'//[^\n]*', '', adapter)
    assert 'Cell::Visit' not in code and 'PathFinder(' not in code and 'setArea(' not in code
    assert 'roster->members' in code and 'HashMapHolder<Player>::ReadGuard' in code
    assert 'GetMemberSlots()' not in code
    header = (BOT / 'strategy/values/PossibleTargetsValue.h').read_text()
    assert 'return lastCheckTime ? &value : nullptr;' in header
    command = [args.compiler, '-std=c++17', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
               '-fsanitize=undefined', '-fno-sanitize-recover=all', '-I'+str(args.out),
               '-I'+str(BOT), str(Path(__file__).with_suffix('.cpp')),
               '-o', str(args.out / 'LocalPullSafetyRegressionTest')]
    subprocess.run(command, check=True)
    subprocess.run([str(args.out / 'LocalPullSafetyRegressionTest')], check=True)
    print('Local pull source contracts passed')

if __name__ == '__main__':
    main()
