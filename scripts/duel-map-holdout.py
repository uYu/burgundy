"""Test F120 or the ability model on layouts withheld from fit and early stopping."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path

import numpy as np

from duel_tree import FEATURES, ROUNDS, build_reader, correction, read_games, replay, split, train


def run(work, games, abilities, jobs):
    work.mkdir(parents=True, exist_ok=True)
    seeds, x, y = replay(build_reader(work), games)
    if abilities:
        with np.load(abilities) as data:
            matrix = data['X']
            np.testing.assert_array_equal(data['seeds'], seeds)
            np.testing.assert_array_equal(data['y'], y)
            np.testing.assert_array_equal(matrix[:, :120], x)
            if list(data['names'][:120]) != FEATURES or matrix.shape[1] != 185:
                raise ValueError('Expected features.npz from duel-abilities.py')
            x = matrix[:, np.r_[0:53, 79:86, 120:185]]
    maps = np.repeat([k[1] for k in games], ROUNDS)
    test = np.array([split(int(s)) == 'test' for s in seeds])

    def fit(name, keep):
        out = work / name
        out.mkdir(exist_ok=True)
        model, meta = train(out, seeds[keep], x[keep], y[keep])
        if abilities:
            meta['schema'] = 'ability-v1-b'
        (out / 'model.json').write_text(json.dumps(meta, indent=2) + '\n')
        return model

    # Each test position is predicted twice, once by the reference trained
    # on all layouts and once by the model that has never seen its layout.
    def evaluate_layout(layout):
        if layout is None:
            model = fit('reference', np.ones(len(x), dtype=bool))
            return test, np.abs(x[test, 1] + correction(model, x[test]) - y[test])
        evaluate = test & (maps == layout)
        # Drop whole seeds, even if some replays use several maps per seed.
        excluded = np.unique(seeds[maps == layout])
        keep = ~np.isin(seeds, excluded) & ~test
        # train() records test seed IDs but never fits or stops on those rows.
        model = fit(f'without-{layout}', keep | evaluate)
        return evaluate, np.abs(x[evaluate, 1] + correction(model, x[evaluate]) - y[evaluate])

    layouts = np.unique(maps[test])
    errors = np.full((2, len(x)), np.nan)
    result = {}
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        predictions = pool.map(evaluate_layout, [None, *layouts])
        errors[0, test] = next(predictions)[1]
        for layout, (evaluate, error) in zip(layouts, predictions):
            errors[1, evaluate] = error
            result[str(layout)] = dict(test_seeds=len(np.unique(seeds[evaluate])),
                                       mae=errors[:, evaluate].mean(axis=1).tolist())
    if not np.isfinite(errors[:, test]).all():
        raise ValueError('Missing test predictions')
    np.save(work / 'errors.npy', errors[:, test])

    # Match the historical MAE's position weights. Resample whole opening
    # seeds so all rounds, swaps, and engine variants stay together.
    keys, ids, sizes = np.unique(seeds[test], return_inverse=True, return_counts=True)
    delta = errors[1, test] - errors[0, test]
    totals = np.bincount(ids, weights=delta)
    sample = np.random.default_rng(20261217).integers(len(keys), size=(20000, len(keys)))
    ci = np.quantile(totals[sample].sum(axis=1) / sizes[sample].sum(axis=1), [.025, .975])
    summary = dict(test_seeds=len(keys), test_positions=int(test.sum()), layouts=result,
                   mae=errors[:, test].mean(axis=1).tolist(), change=float(delta.mean()),
                   change_95=ci.tolist())
    (work / 'metrics.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(summary)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dir', required=True, type=Path)
    parser.add_argument('--abilities', type=Path, help='Use B with the given features.npz')
    parser.add_argument('--jobs', default=1, type=int)
    parser.add_argument('games', type=Path, nargs='+')
    args = parser.parse_args()
    run(args.dir, read_games(args.games), args.abilities, args.jobs)
