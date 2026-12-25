"""Measure root agreement on whole-game holdouts, including nontrivial shortlists."""
from argparse import ArgumentParser
import csv
import json
from pathlib import Path

from catboost import CatBoostRanker
import numpy as np

if __package__:
    from .train_root_rank import Dataset, offsets, digest
else:
    from train_root_rank import Dataset, offsets, digest

K = (1, 2, 3, 4, 6, 8, 12, 16)


def ranks(size, scores, prior):
    """One-based ranks, breaking a model-score tie in the original root order."""
    begin = offsets(size)[:-1]
    query = np.repeat(np.arange(len(size)), size)
    order = np.lexsort((prior, -scores, query))
    rank = np.empty(len(scores), dtype=np.int32)
    rank[order] = np.arange(len(rank)) - begin[query] + 1
    return rank


def metrics(size, leader, played, visits, rank):
    begin = offsets(size)[:-1]
    position = rank[begin + leader]
    if np.any(played < 0) or np.any(played >= size):
        raise ValueError('Final action has no representative')
    actual = rank[begin + played]
    return {**{f'top{k}': position <= k for k in K},
            'mrr': 1.0 / position, 'mean_rank': position,
            'played1': actual == 1, 'played4': actual <= 4,
            'visits4': np.add.reduceat(visits * (rank <= 4), begin) / np.add.reduceat(visits, begin)}


def paired_ci(seeds, diff):
    """Resample games, retaining every decision from the selected games."""
    unique, inverse, n = np.unique(seeds, return_inverse=True, return_counts=True)
    d = np.bincount(inverse, weights=diff)
    rng = np.random.default_rng(20261224)
    sample = rng.integers(len(n), size=(10000,len(n)))
    draws = d[sample].sum(axis=1) / n[sample].sum(axis=1)
    return np.quantile(draws, [.025,.975]).tolist()


def summarize(g, edge, x, scores, names, prior):
    seed, _, ms, rnd, expansion, size, winner, played, _ = g.T
    visits = edge[:,1]
    original = prior + 1
    ranked = ranks(size, scores, prior)
    controls = {'step': x[:,names.index('step_rank')].astype(np.int32) + 1, 'root': original,
                'turn': ranks(size, -x[:,names.index('turn_rank')], prior), 'ranker': ranked}
    results = {key: metrics(size, winner, played, visits, rank) for key, rank in controls.items()}
    subset = {'all': size > 1, 'over4': size > 4, 'over8': size > 8, 'over16': size > 16,
              'small': size <= 4, '2s': ms == 2000, '5s': ms == 5000,
              'base': expansion == 0, 'expanded': expansion != 0,
              'early': rnd <= 10, 'middle': (rnd > 10) & (rnd <= 20), 'late': rnd > 20}
    report = {}
    for key, mask in subset.items():
        if not mask.any():
            continue
        report[key] = part = dict(decisions=int(mask.sum()), games=len(np.unique(seed[mask])),
                                  candidates=int(size[mask].sum()))
        for name, values in results.items():
            part[name] = {k:float(v[mask].mean()) for k, v in values.items()}
        if key in ('all', 'over4'):
            for name in ('top1', 'top4'):
                a, b = (results[model][name][mask] for model in ('root','ranker'))
                delta = b.astype(int) - a
                part[name+'_change'] = dict(gained=int((delta>0).sum()), lost=int((delta<0).sum()),
                                             delta=float(delta.mean()), ci95=paired_ci(seed[mask], delta))
    return report, ranked


def evaluate(model, data, fold):
    g, edges, x = data.part(fold)
    scores = model.predict(x, thread_count=1)
    if not np.isfinite(scores).all():
        raise ValueError('Invalid model scores')
    # This prior was generated without search and verified against the frozen engine.
    idx = offsets(data.groups[:,5])[np.searchsorted(data.groups[:,8], g[0,8])]
    ids = np.memmap(data.folder/'ids.bin', mode='r', dtype=np.int32).reshape(-1,3)
    prior = ids[idx:idx+len(x),2]
    result, rank = summarize(g, edges, x, scores, data.features, prior)
    np.savez(data.folder/(fold+'-predictions.npz'), queries=g, legal=edges[:,0], visits=edges[:,1],
             original=prior+1, rank=rank, scores=scores)
    for key in ('all','over4','5s','2s'):
        if key not in result:
            continue
        r = result[key]
        print(fold, key, r['decisions'], *[(name, *(round(r[name][k]*100,2) for k in ('top1','top2','top4','top8')))
                                         for name in ('root','ranker')])
    return result


def run(data):
    folder = data.folder
    meta = json.loads((folder/'model.json').read_text())
    if (meta['data'] != digest(folder/'verified.json') or meta['sha256'] != digest(folder/'policy.cbm') or
            meta['features'] != data.features):
        raise ValueError('Model and feature schema differ')
    model = CatBoostRanker().load_model(str(folder/'policy.cbm'))
    if model.feature_names_ != data.features or model.tree_count_ != meta['trees']:
        raise ValueError('Unexpected loaded ranker')
    model.save_model(str(folder/'root-policy.cpp'), format='cpp')
    report = {name:evaluate(model, data, name) for name in ('validation','test','later','fresh')}
    (folder/'report.json').write_text(json.dumps(report, indent=2)+'\n')
    with (folder/'metrics.csv').open('w', newline='') as f:
        w = csv.writer(f, lineterminator='\n')
        fields = list(report['test']['all']['root'])
        w.writerow(['fold','subset','games','decisions','candidates','method', *fields])
        for fold, result in report.items():
            for key, r in result.items():
                for name in ('step','root','turn','ranker'):
                    w.writerow([fold,key,r['games'],r['decisions'],r['candidates'],name,
                                *[f'{r[name][k]:.8f}' for k in fields]])


if __name__ == '__main__':
    p = ArgumentParser(description=__doc__)
    p.add_argument('folder', type=Path)
    run(Dataset(p.parse_args().folder))
