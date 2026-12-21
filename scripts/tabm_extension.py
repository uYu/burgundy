"""Use independent historical matches to augment only the training side of TabM."""
import argparse
from concurrent.futures import ProcessPoolExecutor
from contextlib import closing
from functools import partial
import json
from pathlib import Path
import sqlite3
import subprocess
import zlib

import numpy as np

from neural_duel import SEEDS, data, fit
from region_duel import paired


def extract(analysis, matches, destination):
    seen = set(np.load(analysis/'refit/features.npz')['seeds'].ravel())
    lines, reference, seeds = [], [], []
    for match in matches:
        with closing(sqlite3.connect((match.resolve()/'match.sqlite').as_uri()+'?mode=ro', uri=True)) as db:
            rows = [(json.loads(record), json.loads(zlib.decompress(blob)))
                    for record, blob in db.execute('SELECT record,moves FROM games ORDER BY game')]
        new = {g['seed'] for g, _ in rows}
        if (seen & new or len(new) != 36 or len(rows) != 72
                or len(paired(g for g, _ in rows)) != 36):
            raise ValueError(f'Expected 36 independent pairs in {match}')
        seen.update(new)
        for g, moves in rows:
            seq = [m[0] for m in moves]
            if len(seq) != g['steps']:
                raise ValueError('Missing moves')
            seat = g['seat']
            seeds.append(g['seed'])
            reference.append([*g['scores'][::1-2*seat], g['first'], seat if g['win'] else 1-seat])
            lines.append(' '.join(map(str, [g['seed'], g['mask'], *g['maps'], *g['castles'], len(seq), *seq])))
    # This frozen audit reader produced the original 143 columns, in physical seat order.
    result = subprocess.run([analysis/'probe'], input='\n'.join(lines)+'\n', text=True,
                            capture_output=True, check=True)
    checked = np.fromstring(result.stderr, sep=' ').reshape(len(lines), -1)
    np.testing.assert_array_equal(checked[:, :4], reference)
    x = np.fromstring(result.stdout, sep=' ').reshape(len(lines), 25, 162)[:, :, 3:146]
    if not np.isfinite(x).all() or not np.all(x[:, :, 0] == np.arange(1, 26)):
        raise ValueError('Invalid audit rows')
    y = np.repeat(checked[:, :1] - checked[:, 1:2], 25, axis=1)
    np.savez_compressed(destination, x=x, y=y, seeds=seeds)


def run(args):
    folder, out = args.analysis, args.output
    out.mkdir(parents=True, exist_ok=False)
    extra = out/'added.npz'
    extract(folder, args.matches, extra)
    _, y, groups, bucket = data(folder)
    cv = np.full_like(y, np.nan, dtype=float)
    test = groups == 'test'
    tasks = [(folder, out, 'tabm', i, SEEDS[0]+i) for i in range(5)]
    tasks.extend((folder, out, 'tabm', None, s) for s in SEEDS)
    fixed, runs = {}, []
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        for stats, pred in pool.map(partial(fit, extra=extra), tasks):
            runs.append(stats)
            f = stats['fold']
            if f is None:
                fixed[stats['seed']] = pred
            else:
                cv[(bucket % 5 == f) & ~test] = pred
    seed = min((r for r in runs if r['fold'] is None), key=lambda r: r['validation'])['seed']
    errors = abs(fixed[seed] - y)
    report = dict(added_games=len(np.load(extra)['seeds']), matches=list(map(str,args.matches)),
                  seed=seed, runs=runs, cv=float(abs(cv[~test]-y[~test]).mean()),
                  validation=float(errors[groups=='validation'].mean()), test=float(errors[test].mean()))
    np.savez_compressed(out/'predictions.npz', cv=cv, fixed=fixed[seed])
    (out/'report.json').write_text(json.dumps(report, indent=2, allow_nan=False)+'\n')
    print(report)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('analysis', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('matches', type=Path, nargs='+')
    p.add_argument('--jobs', type=int, default=2)
    run(p.parse_args())
