"""Boosted correction of the long-range duel estimate using completed replays."""
import argparse
from contextlib import closing
import csv
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
SCHEMA = 'round-v1'
ROUNDS = 25
# First three fields come from the round reader. The rest follow the order
# of the public feature groups in cpp/value_features.cpp.
FEATURES = """
round planning_margin secured_margin future_rounds rounds_to_income dice_left
active first_next_round can_buy workers silver goods goods_types largest_shipment
sold_types earned_score estate_size future_mine_income best_ship_load frontier_faces
one_tile_points color_bonuses_in_reach reserve_size ready_reserves affordable_reserves
free_reserves best_reserve_completion best_reserve_herd market_fits market_affordable
take_and_build best_market_completion best_market_herd die_adjustments knowledge_points
""".split()
FEATURES += [f'{group}_{tile}' for group in ('built', 'open', 'reserve')
             for tile in ('castle', 'ship', 'mine', 'pasture', 'building', 'knowledge')]
FEATURES += [f'{prefix}_{i + 1}' for prefix, count in
             [('knowledge', 26), ('pending', 7), ('reserve_building', 8), ('reserve_knowledge', 26)]
             for i in range(count)]


def build_reader(work):
    compiler = os.environ.get('CXX', 'c++')
    flags = ['-std=c++17', '-O3', '-Icpp']
    if sys.platform == 'darwin':
        sdk = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
        headers = Path(sdk) / 'usr/include/c++/v1'
        if headers.is_dir():
            flags += ['-isystem', str(headers)]
    binary = work.resolve() / 'duel-tree-data'
    dependencies = [*ROOT.glob('cpp/*.[ch]pp'), ROOT / 'scripts/duel-tree-data.cpp']
    if binary.exists() and all(p.stat().st_mtime <= binary.stat().st_mtime for p in dependencies):
        return binary
    subprocess.run([compiler, *flags, 'cpp/game.cpp', 'cpp/data.cpp', 'cpp/search.cpp',
                    'cpp/value_features.cpp', 'scripts/duel-tree-data.cpp', '-o', binary],
                   cwd=ROOT, check=True)
    return binary


def split(seed):
    # The map, starting sites, seats and policies can all vary for the same seed.
    fold = int(hashlib.sha256(f'duel-tree/{seed}'.encode()).hexdigest(), 16) % 10
    return 'validation' if fold == 0 else 'test' if fold == 1 else 'train'


def replay_key(game):
    castles = game.get('castles', [game.get('castle', -1)] * 2)
    if len(castles) != 2 or not 0 <= game['seed'] <= 0xffffffff:
        raise ValueError('Invalid castles or seed')
    classic = game.get('classicSteps', 0)
    if type(classic) is not int or not 0 <= classic <= len(game['history']):
        raise ValueError('Invalid classic replay length')
    prefix = (-2, classic) if classic else ()
    key = (game['seed'], game['map'], *castles, *prefix, len(game['history']), *game['history'])
    if any(not isinstance(x, int) or isinstance(x, bool) for x in key):
        raise ValueError('Invalid replay tokens')
    return key


def records(root):
    if root.suffix == '.sqlite' and root.is_file():
        # Read committed, verified games only. Every field here is in seat order.
        with closing(sqlite3.connect(root.resolve().as_uri() + '?mode=ro', uri=True)) as db:
            run = db.execute('SELECT config FROM run WHERE id=1').fetchone()
            if not run or json.loads(run[0]).get('schema') != 'ability-selfplay-v1':
                raise ValueError(f'Unknown replay database in {root}')
            rows = db.execute('SELECT seed,map0,map1,castle0,castle1,expansions,steps,history,score0,score1 '
                              'FROM games ORDER BY seq')
            for seed, a, b, x, y, mask, steps, moves, left, right in rows:
                history = json.loads(moves)
                if steps != len(history) or not 1 <= b <= 18 or mask not in (0, 3):
                    raise ValueError(f'Invalid replay for seed {seed}')
                key = replay_key(dict(seed=seed, map=a, castles=[x, y], history=history))
                if a != b or mask:
                    key = (*key[:4], -1, b, mask, *key[4:])
                yield key, (left, right)
        return
    files = sorted(root.glob('game-*.json')) if root.is_dir() else [root]
    for path in files:
        game = json.loads(path.read_text())
        if not game['finished'] or game['steps'] != len(game['history']):
            raise ValueError(f'Incomplete game in {path}')
        seats = game['seats']
        if sorted(seats) != [0, 1]:
            raise ValueError(f'Invalid seats or seed in {path}')
        yield replay_key(game), tuple(game['scores'][seats.index(s)] for s in (0, 1))


def read_games(paths):
    unique = {}
    for root in paths:
        found = False
        for key, scores in records(root):
            found = True
            if key in unique and scores != unique[key]:
                raise ValueError(f'Conflicting scores in {root}')
            unique[key] = scores
        if not found:
            raise ValueError(f'No replays in {root}')
    return unique


def replay(binary, games, columns=len(FEATURES)):
    # Feed the engine only initial conditions and moves, never outcome fields.
    data = ''.join(' '.join(map(str, k)) + '\n' for k in games)
    result = subprocess.run([binary], input=data, text=True, check=True, stdout=subprocess.PIPE)
    values = np.fromstring(result.stdout, sep=' ').reshape(len(games), -1)
    scores = values[:, :2]
    if not np.isfinite(values).all() or not np.array_equal(scores, list(games.values())):
        raise ValueError('Non-finite value or replayed score mismatch')
    rows = values[:, 2:].reshape(len(games), ROUNDS, columns)
    if not np.all(rows[:, :, 0] == np.arange(1, ROUNDS + 1)):
        raise ValueError('Missing or duplicate round')
    seeds = np.repeat([k[0] for k in games], ROUNDS)
    return seeds, rows.reshape(len(seeds), -1), np.repeat(scores[:, 0] - scores[:, 1], ROUNDS)


def mirror(x):
    # Round is the only shared feature. Every other column is seat 0 minus seat 1.
    opposite = -x
    opposite[:, 0] = x[:, 0]
    return opposite


def correction(model, x):
    return (model.predict(x, thread_count=1) - model.predict(mirror(x), thread_count=1)) / 2


def explain(binary, path, number, model):
    from catboost import Pool
    # No scores, final results, policy identities or moves after this round
    # are used. A prefix ending just before the first move is sufficient.
    key = replay_key(json.loads(path.read_text()))
    line = ' '.join(map(str, key)) + '\n'
    raw = subprocess.check_output([binary, str(number)], input=line, text=True)
    x = np.fromstring(raw, sep=' ').reshape(1, len(FEATURES))
    if x[0, 0] != number or not np.isfinite(x).all():
        raise ValueError('Invalid round snapshot')
    pair = Pool(np.vstack((x, mirror(x))))
    terms = model.get_feature_importance(pair, type='ShapValues', thread_count=1)
    effects = (terms[0, :-1] - terms[1, :-1]) / 2
    adjustment = correction(model, x)[0]
    if not np.isclose(effects.sum(), adjustment, rtol=0, atol=1e-6):
        raise ValueError('Inconsistent SHAP decomposition')
    return dict(round=number, perspective='seat 0 minus seat 1', planning=x[0, 1],
                adjustment=adjustment, corrected=x[0, 1] + adjustment,
                contributions={FEATURES[j]: effects[j] for j in np.argsort(-np.abs(effects))
                               if effects[j] != 0})


def metrics(seeds, x, y, prediction):
    def scores(mask):
        baseline_error = np.abs(x[mask, 1] - y[mask])
        model_error = np.abs(prediction[mask] - y[mask])
        return dict(baseline_mae=baseline_error.mean(), tree_mae=model_error.mean(),
                    gain=(baseline_error - model_error).mean(),
                    baseline_rmse=np.sqrt(np.mean(baseline_error**2)),
                    tree_rmse=np.sqrt(np.mean(model_error**2)))

    # Cluster paired errors by opening seed. Rounds in one game are dependent.
    delta = np.abs(x[:, 1] - y) - np.abs(prediction - y)
    keys, ids = np.unique(seeds, return_inverse=True)
    sums = np.bincount(ids, weights=delta)
    sizes = np.bincount(ids)
    sampled = np.random.default_rng(20261215).integers(len(keys), size=(5000, len(keys)))
    means = sums[sampled].sum(axis=1) / sizes[sampled].sum(axis=1)
    return dict(games=len(x) // ROUNDS, seeds=len(keys), positions=len(x),
                overall=scores(slice(None)), gain_95=np.quantile(means, [.025, .975]).tolist(),
                phases={letter: scores((x[:, 0] - 1) // 5 == i) for i, letter in enumerate('ABCDE')})


def train(directory, seeds, x, y):
    from catboost import CatBoostRegressor
    groups = np.array([split(int(seed)) for seed in seeds])
    fit, dev, test = [groups == k for k in ('train', 'validation', 'test')]
    if not all(np.any(m) for m in (fit, dev, test)):
        raise ValueError('Need distinct training, validation and test seeds')
    target = y - x[:, 1]
    # A seed replayed by many engines must not dominate fitting.
    _, inverse, counts = np.unique(seeds[fit], return_inverse=True, return_counts=True)
    weight = 1.0 / counts[inverse]
    weight /= weight.mean()
    model = CatBoostRegressor(iterations=600, depth=4, learning_rate=0.05,
                              l2_leaf_reg=50, loss_function='RMSE', eval_metric='MAE',
                              random_seed=20261215, allow_writing_files=False,
                              verbose=False, thread_count=1)
    model.fit(np.vstack((x[fit], mirror(x[fit]))), np.r_[target[fit], -target[fit]],
              sample_weight=np.tile(weight, 2),
              eval_set=(np.vstack((x[dev], mirror(x[dev]))), np.r_[target[dev], -target[dev]]),
              early_stopping_rounds=60, use_best_model=True)
    weights = directory / 'value.cbm'
    model.save_model(str(weights))
    return model, dict(schema=SCHEMA, columns=x.shape[1], trees=model.tree_count_,
                       sha256=hashlib.sha256(weights.read_bytes()).hexdigest(),
                       seed_groups={k: np.unique(seeds[groups == k]).tolist()
                                    for k in ('train', 'validation', 'test')})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=['train', 'evaluate', 'predict'])
    parser.add_argument('--dir', type=Path, required=True, help='model directory')
    parser.add_argument('--reader', type=Path, help='use a prebuilt replay executable')
    parser.add_argument('--output', type=Path, help='save external metrics and predictions here')
    parser.add_argument('--round', type=int, choices=range(1, 26), help='predict at start of round 1..25')
    parser.add_argument('games', type=Path, nargs='+', help='duel-series JSON files/directories or a collection .sqlite')
    args = parser.parse_args()
    if args.command == 'evaluate' and (not args.output or args.output.resolve() == args.dir.resolve()):
        parser.error('evaluate requires --output separate from --dir')
    if args.command == 'predict' and (not args.round or len(args.games) != 1 or not args.games[0].is_file()):
        parser.error('predict requires one game file and --round')
    work = args.output if args.command == 'evaluate' else args.dir
    work.mkdir(exist_ok=True, parents=True)
    spec = args.dir / 'model.json'
    if args.command != 'train':
        from catboost import CatBoostRegressor
        metadata = json.loads(spec.read_text())
        if metadata['schema'] != SCHEMA or len(FEATURES) != metadata['columns']:
            raise ValueError('Feature schema mismatch')
        weights = args.dir / 'value.cbm'
        if hashlib.sha256(weights.read_bytes()).hexdigest() != metadata['sha256']:
            raise ValueError('Weights do not match model.json')
        model = CatBoostRegressor().load_model(str(weights))
    if args.command == 'predict':
        result = explain(args.reader or build_reader(work), args.games[0], args.round, model)
        print(json.dumps(result, indent=2))
        return
    games = read_games(args.games)
    if args.command == 'evaluate':
        seen = {s for values in metadata['seed_groups'].values() for s in values}
        if seen.intersection(k[0] for k in games):
            raise ValueError('External evaluation seeds overlap the original dataset')
    binary = args.reader or build_reader(work)
    seeds, x, y = replay(binary, games)
    if args.command == 'train':
        model, metadata = train(args.dir, seeds, x, y)
        spec.write_text(json.dumps(metadata, indent=2) + '\n')
        groups = np.array([split(int(s)) for s in seeds])
    else:
        groups = np.repeat('external', len(seeds))
    prediction = x[:, 1] + correction(model, x)
    report = {}
    for group in np.unique(groups):
        mask = groups == group
        report[group] = metrics(seeds[mask], x[mask], y[mask], prediction[mask])
    if args.command == 'train':
        importance = model.get_feature_importance(thread_count=1)
        with (work / 'importance.csv').open('w', newline='') as fp:
            writer = csv.writer(fp)
            writer.writerow(['index', 'feature', 'importance_pct'])
            for i in np.argsort(-importance):
                writer.writerow([i, FEATURES[i], importance[i]])
    (work / 'metrics.json').write_text(json.dumps(report, indent=2) + '\n')
    with (work / 'predictions.csv').open('w', newline='') as fp:
        out = csv.writer(fp)
        out.writerow(['game', 'seed', 'split', 'round', 'final', 'planning', 'corrected'])
        for i in range(len(x)):
            out.writerow([i // ROUNDS + 1, seeds[i], groups[i], int(x[i, 0]),
                          int(y[i]), x[i, 1], prediction[i]])
    print('Trees:', metadata['trees'])
    for group, r in report.items():
        print(group, r['games'], 'games', r['seeds'], 'seeds', r['overall'], r['gain_95'])


if __name__ == '__main__':
    main()
