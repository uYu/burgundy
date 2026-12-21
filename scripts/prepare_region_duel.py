"""Freeze a region or refitted B model in a fresh arena and check both estimators."""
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

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
DEPTH = {'baseline': 0, 'turns': 1, 'focused': 2, 'combined': 3, 'layered': 4}


def prepare(collection, folder, candidate='layout', opponent='old'):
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
    parser.add_argument('collection', type=Path, help='Folder containing games.sqlite and analysis/')
    parser.add_argument('output', type=Path, help='New directory for this match')
    parser.add_argument('--candidate', choices=('layout', 'refit', *DEPTH), default='layout')
    parser.add_argument('--opponent', choices=('old', 'aligned', 'layout'), default='old')
    args = parser.parse_args()
    prepare(args.collection.resolve(), args.output.resolve(), args.candidate, args.opponent)
