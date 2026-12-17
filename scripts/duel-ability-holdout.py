"""Refit A/B/C while withholding specific public tile faces from train and validation."""
import argparse
import json
from pathlib import Path
import runpy

import numpy as np

from duel_tree import FEATURES, ROOT, correction, read_games, replay, split, train

# Knowledge occupies bits 0..25, buildings 26..33. The first case is primary.
CASES = {'K16+17': (16, 17), 'K16': (16,), 'K17': (17,), 'K8': (8,), 'K14': (14,),
         'B6': (32,), 'B7': (33,), 'B3': (29,)}


def load(args):
    with np.load(args.features) as data:
        X, seeds, y, groups, names = (data[k] for k in ('X', 'seeds', 'y', 'groups', 'names'))
    if list(names[:120]) != FEATURES or X.shape != (len(seeds), len(names)) or len(names) <= 120:
        raise ValueError('Expected features.npz from duel-abilities.py')
    args.dir.mkdir(parents=True, exist_ok=True)
    binary = args.dir.resolve() / 'exposure'
    compile_tool = runpy.run_path(str(ROOT / 'scripts/duel-abilities.py'))['compile_tool']
    compile_tool(binary, 'scripts/duel-ability-exposure.cpp', 'cpp/value_model.cpp')
    # The 34-bit masks are exactly representable in replay's float64 matrix.
    ids, observed, labels = replay(binary, read_games(args.games), len(FEATURES) + 1)
    np.testing.assert_array_equal(seeds, ids)
    np.testing.assert_array_equal(y, labels)
    np.testing.assert_array_equal(groups, [split(int(s)) for s in seeds])
    np.testing.assert_array_equal(X[:, 0], observed[:, 0])
    np.testing.assert_array_equal(X[:, 3:120], observed[:, 4:])
    return X, seeds, y, groups, observed[:, 1:4].astype(np.int64).T


def evaluate(work, case, X, seeds, y, groups, masks):
    market, reserve, built = masks
    bit = sum(1 << (i - 1) for i in CASES[case])
    # Almost every opening reveals each building by round 25. For buildings,
    # restrict all inputs to rounds 1..10. Labels still include the full game.
    building = case.startswith('B')
    limit = 10 if building else 25
    window = X[:, 0] <= limit
    exposed = ((market | reserve | built) & bit) != 0
    excluded = np.unique(seeds[window & exposed])
    clean = window & ~np.isin(seeds, excluded)
    held = reserve if building else (reserve | built)
    test = window & (groups == 'test') & ((held & bit) != 0)
    # train() uses the original seed split and never fits or stops on test rows.
    keep = clean & (groups != 'test') | test
    keys, ids, counts = np.unique(seeds[test], return_inverse=True, return_counts=True)
    if not len(keys):
        raise ValueError(f'No test positions for {case}')
    result = dict(through=limit, positions=int(test.sum()), trees={}, mae={}, gain_95={})
    errors = {}
    columns = {'A': np.arange(120), 'B': np.r_[0:53, 79:86, 120:X.shape[1]], 'C': np.arange(X.shape[1])}
    for key, cols in columns.items():
        out = work / case / key
        out.mkdir(parents=True, exist_ok=True)
        x = X[:, cols]
        model, meta = train(out, seeds[keep], x[keep], y[keep])
        result['seed_groups'] = meta['seed_groups']
        result['trees'][key] = meta['trees']
        pred = x[test, 1] + correction(model, x[test])
        errors[key] = np.bincount(ids, weights=np.abs(pred - y[test])) / counts
        result['mae'][key] = float(errors[key].mean())

    # Equal seed weights, with all rounds and repeated games clustered together.
    sample = np.random.default_rng(20261217).integers(len(keys), size=(20000, len(keys)))
    for key in ('B', 'C'):
        gain = errors['A'] - errors[key]
        result['gain_95'][key] = np.quantile(gain[sample].mean(axis=1), [.025, .975]).tolist()
    (work / case / 'metrics.json').write_text(json.dumps(result, indent=2) + '\n')
    print(case, len(keys), 'test seeds, MAE', result['mae'], 'gain vs A (95%)', result['gain_95'], flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dir', required=True, type=Path, help='Output directory for holdout fits')
    parser.add_argument('--features', required=True, type=Path, help='features.npz from duel-abilities.py')
    parser.add_argument('--case', choices=CASES, action='append', help='Repeat to select cases, default all')
    parser.add_argument('games', type=Path, nargs='+', help='Same replay paths in the same order as training')
    args = parser.parse_args()
    data = load(args)
    for case in args.case or CASES:
        evaluate(args.dir, case, *data)
