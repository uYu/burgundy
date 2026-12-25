"""Freeze public candidate features and separate search targets for the root ranker."""
import argparse
from collections import Counter
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import zlib

import numpy as np

if __package__:
    from .duel_tree import ROOT, split
    from .tree_policy import SCHEMA, validate
else:
    from duel_tree import ROOT, split
    from tree_policy import SCHEMA, validate

FOLDS = ('train', 'validation', 'test', 'later', 'fresh')
GROUP = ('seed', 'step', 'budget', 'round', 'mask', 'size', 'winner', 'played', 'fold')


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for data in iter(lambda: f.read(1024*1024), b''):
            h.update(data)
    return h.hexdigest()


def labels(source, out):
    dbfile = source / 'games.sqlite'
    manifest = json.loads((source / 'candidate/model.json').read_text())
    if digest(dbfile) != manifest['snapshot_sha256']:
        raise ValueError('Game snapshot differs from the aligned CatBoost snapshot')
    labels = {s: k for k, seeds in manifest['seed_groups'].items() for s in seeds}
    if len(labels) != sum(map(len, manifest['seed_groups'].values())):
        raise ValueError('Repeated game seed across folds')
    out.mkdir(parents=True, exist_ok=True)
    if any(out.iterdir()):
        raise ValueError('Expected an empty directory')
    stats = Counter()
    seeds = {k: [] for k in FOLDS}
    with closing(sqlite3.connect(dbfile.resolve().as_uri()+'?mode=ro', uri=True)) as db, \
            (out/'replay.txt').open('w') as replay, (out/'edges.bin').open('wb') as edges, \
            (out/'queries.bin').open('wb') as queries:
        db.row_factory = sqlite3.Row
        conf = json.loads(db.execute('select config from run').fetchone()[0])
        if conf['root_schema'] != SCHEMA or conf['model'] != 'region-143':
            raise ValueError('Expected recorded CatBoost search roots')
        for (seed,) in db.execute('select seed from games order by seq'):
            k = labels[seed]
            if k not in ('fresh', 'later') and k != split(seed):
                raise ValueError('Changed split')
            seeds[k].append(seed)
        for fold, k in enumerate(FOLDS):
            for seed in seeds[k]:
                row = db.execute('select * from games where seed=?', (seed,)).fetchone()
                roots = json.loads(zlib.decompress(row['root_data']))
                if validate(row, roots) != (row['rank_groups'], row['rank_candidates']):
                    raise ValueError('Root counters disagree')
                print(seed, *(row[key] for key in ('map0','map1','castle0','castle1','expansions','steps',
                                                     'score0','score1')), file=replay)
                groups, candidates = [], []
                for step, r in enumerate(roots):
                    stats[r['source']] += 1
                    es = r['edges']
                    # Keep only complete comparisons. Never choose a candidate subset by its label.
                    keep = r['source'] == 'search' and all(n > 0 for _, n, total in es)
                    print(int(keep), json.dumps(r['inputs'], separators=(',', ':')), r['choice'], file=replay)
                    if not keep:
                        stats['partial'] += r['source'] == 'search'
                        continue
                    obs = r['inputs']['state']
                    rnd = (obs['phase'] - 1) * 5 + obs['round']
                    played = r['representatives'][r['choice']]
                    order = {a: i for i, (a, n, total) in enumerate(es)}
                    ordered = sorted(es)
                    ids = [a for a, _, _ in ordered]
                    if played not in ids:
                        stats['unmapped'] += 1
                    stats['different'] += played != r['uct']
                    stats['groups'] += 1
                    stats['candidates'] += len(es)
                    stats['over4'] += len(es) > 4
                    groups.append([seed, step, row['budget_ms'], rnd, row['expansions'], len(es),
                                   ids.index(r['uct']), ids.index(played) if played in ids else -1, fold])
                    candidates.extend((a, n, order[a]) for a, n, _ in ordered)
                queries.write(np.asarray(groups, dtype=np.int32).tobytes())
                edges.write(np.asarray(candidates, dtype=np.int32).tobytes())
            print(k, len(seeds[k]), 'games, cumulative', dict(stats), flush=True)
    (out/'labels.json').write_text(json.dumps(dict(seeds=seeds, counts=stats, fields=GROUP,
        snapshot=manifest['snapshot_sha256'], teacher=manifest['source_sha256']), indent=2)+'\n')


def compile_reader(out):
    engine = out/'rank-reader'
    flags = ['-std=c++17', '-O3', '-Wall', '-Wextra', '-pthread', '-Icpp']
    if sys.platform == 'darwin':
        sdk = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
        headers = Path(sdk) / 'usr/include/c++/v1'
        if headers.is_dir():
            flags.extend(['-isystem', str(headers)])
    subprocess.run([os.environ.get('CXX', 'c++'), *flags, 'cpp/game.cpp', 'cpp/data.cpp',
                    'cpp/value_features.cpp', 'cpp/value_model.cpp', 'scripts/root-rank-data.cpp',
                    '-o', engine], cwd=ROOT, check=True)
    return engine


def extract(out):
    engine = compile_reader(out)
    with (out/'replay.txt').open() as f:
        subprocess.run([engine, out], stdin=f, check=True)
    cols = (out/'fields.txt').read_text().split()
    groups = np.fromfile(out/'queries.bin', dtype=np.int32).reshape(-1, len(GROUP))
    edges = np.fromfile(out/'edges.bin', dtype=np.int32).reshape(-1, 3)
    data = np.memmap(out/'features.bin', mode='r', dtype=np.float32).reshape(-1, len(cols))
    ids = np.fromfile(out/'ids.bin', dtype=np.int32).reshape(-1, 3)
    if len(data) != len(edges) or len(cols) != len(set(cols)):
        raise ValueError('Inconsistent candidate matrix')
    np.testing.assert_array_equal(ids[:, 0], np.repeat(np.arange(len(groups)), groups[:, 5]))
    np.testing.assert_array_equal(ids[:, 1], edges[:, 0])
    # Recorded expansion order is for parity checks only. The engine recomputes it from public inputs.
    np.testing.assert_array_equal(ids[:, 2], edges[:, 2])
    for i in range(0, len(data), 100000):
        if not np.isfinite(data[i:i+100000]).all():
            raise ValueError('Nonfinite feature')
    artifacts = ['queries.bin','edges.bin','labels.json','fields.txt','features.bin','ids.bin','rank-reader']
    (out/'verified.json').write_text(json.dumps({f:digest(out/f) for f in artifacts}, indent=2)+'\n')
    print('Verified', len(groups), 'decisions, dimensions', data.shape, flush=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('stage', choices=('labels','extract'))
    p.add_argument('folder', type=Path)
    p.add_argument('--source', type=Path)
    args = p.parse_args()
    if args.stage == 'labels':
        if not args.source:
            p.error('--source required for labels')
        labels(args.source, args.folder)
    else:
        extract(args.folder.resolve())
