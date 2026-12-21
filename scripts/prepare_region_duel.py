"""Freeze an arena and verify its estimators or compare its moves with the CLI."""
import argparse
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import runpy
import sqlite3
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
DEPTH = {'baseline': 0, 'turns': 1, 'focused': 2, 'combined': 3, 'layered': 4}


LAYERED_REVIEW = ['--duel-layered', '--duel-last-roll']
WIDE8 = [*LAYERED_REVIEW, '--duel-turn-beam', '8']
ALL8 = [*WIDE8, '--duel-turn-pace', 'all']
FIRST8 = [*ALL8, '--duel-first-turn-only']
DOUBLE8 = [*ALL8, '--duel-next-round-only']
FIRST16 = [*LAYERED_REVIEW, '--duel-turn-beam', '16', '--duel-turn-pace', 'all', '--duel-first-turn-only']
VS_FIRST8 = ('first16', 'double8')
REVIEW_MATCHES = {'pure': (5, ['--duel-pure']), 'wide8': (6, WIDE8),
                  'all8': (7, ALL8), 'first8': (8, FIRST8), 'first16': (9, FIRST16),
                  'double8': (10, DOUBLE8)}


def prepare_review_match(folder, candidate):
    """Compare every arena move to the native CLI using the same fixed budget."""
    folder.mkdir(parents=True, exist_ok=False)
    subprocess.run(['node', 'scripts/build.mjs'], cwd=ROOT, check=True)
    bridge = ROOT / 'build/burgundy'
    profile, candidate_flags = REVIEW_MATCHES[candidate]
    opponent = 'first8' if candidate in VS_FIRST8 else 'layered-review'
    opponent_flags = FIRST8 if opponent == 'first8' else LAYERED_REVIEW
    engine = compile_arena(folder, f'-DBURGUNDY_DEPTH_DUEL={profile}')
    count = 0
    # Last-roll review compares complete groups of 2, 3 or 4 choices.
    # Give it half a fixed budget divisible by all three group sizes.
    seed, mask, simulations = 85000101, 3, 1008
    for seat in (0, 1):
        output = subprocess.check_output([engine, *map(str, (seed, 11, 17, mask, seat, 30000, simulations))],
                                         text=True).splitlines()
        if len(output) < 3 or len(output[0].split()) != 6:
            raise ValueError('Invalid arena output')
        _, _, *opening = output[0].split()
        history = []
        widened_reply = False
        for line in output[1:-1]:
            tag, choice, actor, n, _, rnd, left, right, *details = line.split()
            pure = candidate == 'pure' and int(actor) == seat
            flags = candidate_flags if int(actor) == seat else opponent_flags
            position = [2, seed, 2, 2, len(history), *history, 2, mask, *opening]
            state = json.loads(subprocess.check_output(
                [bridge, '--duel-search', 'catboost', *flags, '--search-stats',
                 '--fixed-simulations', str(simulations)], input=' '.join(map(str, position))+'\n', text=True))
            stats = state['searchStats']
            if candidate in ('all8', 'first8', *VS_FIRST8):
                extra = [stats[k][i] for i in range(2 if candidate == 'first16' else 1)
                         for k in ('turnExtraNodes', 'turnExtraTried', 'turnExtraLeaders')]
                if candidate == 'double8':
                    extra.extend(stats['wideTurnNodes'])
                if len(details) != 11 + len(extra) or list(map(int, details[11:])) != extra:
                    raise ValueError('Inconsistent UCT beam coverage')
                if candidate in ('first8', *VS_FIRST8):
                    first, reply, later = stats['wideTurnNodes']
                    if later or (reply and flags != DOUBLE8) or first+reply < extra[0] or (flags == LAYERED_REVIEW and first):
                        raise ValueError('Unexpected widening outside the configured turns')
                    widened_reply |= reply > 0
                    if flags != FIRST16 and stats['turnExtraTried'][1]:
                        raise ValueError('Unexpected visits beyond rank eight')
            player, phase, roll = state['log'][-1][:3]
            if (tag != 'step' or state['choice'] != int(choice) or stats['simulations'] != int(n)
                    or player != int(actor) or (phase-1)*5 + roll != int(rnd)
                    or [p['score'] for p in state['players']] != [int(left), int(right)]
                    or (pure and (stats['reusedReveals'] or stats['lastRollCases'] or stats['turnPlan']))):
                raise ValueError(f'Arena mismatch in seat {seat} at step {len(history)+1}')
            history.append(choice)
        if not state['finished'] or output[-1] != f"done {state['ranking'][0]}":
            raise ValueError('Incomplete smoke match')
        if candidate == 'double8' and not widened_reply:
            raise ValueError('No widened replies for the double-width seat')
        count += len(history)
    report = dict(candidate=candidate, opponent=opponent, verified_actions=count,
                  flags=[candidate_flags, opponent_flags],
                  verified_seats=[0, 1], engine=hashlib.sha256(engine.read_bytes()).hexdigest())
    (folder / 'verified.json').write_text(json.dumps(report, indent=2)+'\n')
    print(report)


def prepare(collection, folder, candidate='layout', opponent='old'):
    import numpy as np

    analysis = collection / 'analysis'
    if (candidate in DEPTH) != (opponent == 'layout'):
        raise ValueError('Search experiments require the production region opponent')
    if opponent == 'aligned':
        if candidate != 'layout':
            raise ValueError('Matched training requires layout vs aligned')
        left, right = [json.loads((analysis / key / 'model.json').read_text())
                       for key in ('layout', 'aligned')]
        if (left['seed_groups'] != right['seed_groups'] or
                left['features'][:125] != right['features'] or left['trees'] != right['trees']):
            raise ValueError('Different opening splits, common features, or tree counts')
    # A running or completed match must retain its original binary and weights.
    folder.mkdir(parents=True, exist_ok=False)
    if candidate in DEPTH:
        flags = [f'-DBURGUNDY_DEPTH_DUEL={DEPTH[candidate]}']
    else:
        export = runpy.run_path(str(ROOT / 'scripts/export-duel-tree.py'))['export']
        if candidate == 'refit':
            export(analysis / 'refit/b', folder / 'refit-weights.hpp', 'ability-v1-b', 125)
            flags = ['-DBURGUNDY_REFIT_DUEL']
        else:
            export(analysis / 'layout', folder / 'region-weights.hpp', 'exploratory-v1-layout', 143)
            flags = ['-DBURGUNDY_REGION_DUEL']
        if opponent == 'aligned':
            export(analysis / 'aligned', folder / 'aligned-weights.hpp',
                   'exploratory-v1-aligned', 125, 'ability_weights')
            flags.append('-DBURGUNDY_ALIGNED_OPPONENT')
    engine = compile_arena(folder, *flags)
    actual = replay_collection(collection, engine)
    report = dict(candidate=candidate, opponent=opponent, games=len(actual), positions=25*len(actual),
                  engine=hashlib.sha256(engine.read_bytes()).hexdigest())
    with np.load(analysis / 'estimates.npz') as predictions:
        for index, key in enumerate((candidate, opponent)):
            expected = predictions['layout' if key in DEPTH else key]
            values = actual[:, :25, index]
            if values.shape != expected.shape:
                raise ValueError(f'Unexpected prediction shape for {key}')
            error = float(np.max(np.abs(values - expected)))
            if not error < 1e-6:
                raise ValueError(f'{key} prediction mismatch: {error}')
            report[key + '_max_error'] = error
    (folder / 'verified.json').write_text(json.dumps(report, indent=2)+'\n')
    print(report)


def compile_arena(folder, *macros):
    engine = folder / 'arena'
    flags = ['-std=c++17', '-O3', '-Wall', '-Wextra', *macros]
    if sys.platform == 'darwin':
        sdk = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
        headers = Path(sdk) / 'usr/include/c++/v1'
        if headers.is_dir():
            flags += ['-isystem', str(headers)]
    subprocess.run([os.environ.get('CXX', 'c++'), *flags,
                    '-Icpp', '-Iscripts', '-I' + str(folder), 'cpp/game.cpp', 'cpp/data.cpp',
                    'cpp/search.cpp', 'cpp/value_features.cpp', 'cpp/value_model.cpp',
                    'scripts/region-duel.cpp', '-o', engine], cwd=ROOT, check=True)
    return engine


def replay_collection(collection, engine):
    import numpy as np

    with closing(sqlite3.connect((collection / 'games.sqlite').as_uri() + '?mode=ro', uri=True)) as db:
        rows = db.execute('SELECT seed,expansions,map0,map1,castle0,castle1,steps,history,'
                          'score0,score1 FROM games ORDER BY seq').fetchall()
    lines = []
    for row in rows:
        moves = json.loads(row[7])
        if len(moves) != row[6]:
            raise ValueError('Incomplete reference history')
        lines.append(' '.join(map(str, [*row[:7], *moves])))
    output = subprocess.check_output([engine, '--verify'], input='\n'.join(lines)+'\n', text=True)
    actual = np.fromstring(output, sep=' ').reshape(len(rows), 26, 2)
    np.testing.assert_array_equal(actual[:, 25, :], [r[-2:] for r in rows])
    return actual[:, :25, :]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('collection', type=Path, nargs='?', help='Training collection for model comparisons')
    parser.add_argument('output', type=Path, help='New directory for this match')
    parser.add_argument('--candidate', choices=('layout', 'refit', *REVIEW_MATCHES, *DEPTH), default='layout')
    parser.add_argument('--opponent', choices=('old', 'aligned', 'layout', 'layered-review', 'first8'), default='old')
    args = parser.parse_args()
    if args.candidate in REVIEW_MATCHES or args.opponent in ('layered-review', 'first8'):
        expected = 'first8' if args.candidate in VS_FIRST8 else 'layered-review'
        if args.candidate not in REVIEW_MATCHES or args.opponent != expected or args.collection:
            parser.error('Use first16/double8 vs first8, or pure/wide8/all8/first8 vs layered-review with only an output directory')
        prepare_review_match(args.output.resolve(), args.candidate)
    elif args.collection:
        prepare(args.collection.resolve(), args.output.resolve(), args.candidate, args.opponent)
    else:
        parser.error('This comparison requires a training collection')
