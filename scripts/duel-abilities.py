"""Replay one corpus, fit A/B/C and verify the actual C++ predictors for paired play."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys

import numpy as np
from catboost import CatBoostRegressor

from duel_tree import ROOT, FEATURES, SCHEMA, split, train, read_games, replay, metrics, correction

export = runpy.run_path(str(ROOT / 'scripts/export-duel-tree.py'))['export']


def compile_tool(output, entry, *options):
    flags = ['-std=c++17', '-O3', '-Wall', '-Wextra', '-Icpp', '-Iscripts']
    if sys.platform == 'darwin':
        sdk = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
        flags += ['-isystem', str(Path(sdk) / 'usr/include/c++/v1')]
    sources = ['cpp/game.cpp', 'cpp/data.cpp', 'cpp/search.cpp', 'cpp/value_features.cpp']
    if entry == 'cpp/bridge.cpp':
        sources.append('cpp/value_model.cpp')
    subprocess.run([os.environ.get('CXX', 'c++'), *flags, *options, *sources, entry, '-o', output],
                   check=True, cwd=ROOT)


def extract(work, games):
    reader = work / 'reader'
    compile_tool(reader, 'scripts/duel-tree-data.cpp', '-DBURGUNDY_ABILITY_DATA')
    names = FEATURES + subprocess.check_output([reader, '--names'], text=True).splitlines()
    seeds, X, y = replay(reader, games, len(names))
    groups = np.array([split(int(seed)) for seed in seeds])
    np.savez(work / 'features.npz', X=X, seeds=seeds, y=y, groups=groups, names=names)
    return seeds, X, y, groups, np.array(names)


def run(args):
    work = args.dir.resolve()
    work.mkdir(exist_ok=True, parents=True)
    games = read_games(args.games)
    if args.rebuild:
        with np.load(work / 'features.npz') as data:
            seeds, X, y, groups, names = [data[k] for k in ('seeds', 'X', 'y', 'groups', 'names')]
    else:
        seeds, X, y, groups, names = extract(work, games)
    if list(names[:120]) != FEATURES or len(X) != 25 * len(games):
        raise ValueError('Incompatible source data')
    indices = {'a': np.arange(120), 'b': np.r_[0:53, 79:86, 120:len(names)], 'c': np.arange(len(names))}
    for key in args.models:
        out = work / key
        out.mkdir(exist_ok=True)
        columns = indices[key]
        x = X[:, columns]
        schema = SCHEMA if key == 'a' else 'ability-v1-' + key
        if args.rebuild:
            meta = json.loads((out / 'model.json').read_text())
            if hashlib.sha256((out / 'value.cbm').read_bytes()).hexdigest() != meta['sha256']:
                raise ValueError('Model hash mismatch')
            model = CatBoostRegressor().load_model(str(out / 'value.cbm'))
        else:
            model, meta = train(out, seeds, x, y)
            meta['schema'] = schema
            (out / 'model.json').write_text(json.dumps(meta, indent=2) + '\n')
        prediction = x[:, 1] + correction(model, x)
        report = {}
        for group in ('train', 'validation', 'test'):
            mask = groups == group
            report[group] = metrics(seeds[mask], x[mask], y[mask], prediction[mask])
        (out / 'metrics.json').write_text(json.dumps(report, indent=2) + '\n')
        np.save(out / 'predictions.npy', prediction)
        importance = model.get_feature_importance(thread_count=1)
        (out / 'features.json').write_text(json.dumps(dict(zip(names[columns], importance)), indent=2) + '\n')
        print(key, len(columns), meta['trees'], {g: r['overall']['tree_mae'] for g, r in report.items()}, flush=True)

        # Keep the historical F120 reference independent of the live model.
        flags = ['-DBURGUNDY_F120_MODEL']
        if key != 'a':
            export(out, out / 'ability-weights.hpp', schema, len(columns))
            flags = ['-DBURGUNDY_ABILITY_MODEL', '-I' + str(out)]
        compile_tool(out / 'verify', 'scripts/duel-tree-data.cpp', '-DBURGUNDY_VERIFY_TREE', *flags)
        lines = ''.join(' '.join(map(str, k)) + '\n' for k in games)
        raw = subprocess.check_output([out / 'verify'], input=lines, text=True)
        values = np.fromstring(raw, sep=' ').reshape(len(games), 27)
        np.testing.assert_array_equal(values[:, :2], list(games.values()))
        diff = np.abs(values[:, 2:].ravel() - prediction)
        if not np.isfinite(diff).all() or diff.max() > 1e-6:
            raise ValueError(f'{key}: compiled prediction mismatch, max {diff.max()}')
        compile_tool(out / 'engine', 'cpp/bridge.cpp', *flags)
        print(key, 'checked', len(diff), 'max difference', diff.max(), flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dir', required=True, type=Path)
    parser.add_argument('--rebuild', action='store_true', help='Reuse the fitted models and extracted matrix')
    parser.add_argument('--models', default='abc', choices=('abc', 'a', 'b', 'c'))
    parser.add_argument('games', nargs='+', type=Path)
    run(parser.parse_args())
