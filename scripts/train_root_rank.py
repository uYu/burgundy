"""Train a CatBoost listwise ranker on pre-search actions, split by game seed."""
from argparse import ArgumentParser
import json
from pathlib import Path
import time

from catboost import CatBoostRanker, Pool
import numpy as np

if __package__:
    from .root_rank_data import FOLDS, GROUP, digest
else:
    from root_rank_data import FOLDS, GROUP, digest

PARAMS = dict(loss_function='QuerySoftMax', eval_metric='QuerySoftMax',
              iterations=400, depth=7, learning_rate=0.15, l2_leaf_reg=2.0,
              leaf_estimation_iterations=1, border_count=64, bootstrap_type='Bernoulli',
              sampling_unit='Group', subsample=0.70, rsm=0.85, random_seed=20261224,
              thread_count=1, allow_writing_files=False, verbose=10, od_wait=40, od_type='Iter')


def offsets(size):
    return np.r_[0, np.cumsum(size, dtype=np.int64)]


def targets(size, winner, visits):
    """Normalize within each decision so a longer search does not get more weight."""
    begin = offsets(size)[:-1]
    p = visits.astype(np.float64)**0.75
    p *= 0.6 / np.repeat(np.add.reduceat(p, begin), size)
    p[begin + winner] += 0.4
    np.testing.assert_allclose(np.add.reduceat(p, begin), 1)
    return p.astype(np.float32)


class Dataset:
    def __init__(self, folder):
        report = json.loads((folder/'verified.json').read_text())
        if not report or any(digest(folder / name) != value for name, value in report.items()):
            raise ValueError('Use an unchanged verified extraction')
        self.folder = folder
        self.features = (folder/'fields.txt').read_text().split()
        self.meta = json.loads((folder/'labels.json').read_text())
        self.groups = np.fromfile(folder/'queries.bin', np.int32).reshape(-1, len(GROUP))
        self.edges = np.fromfile(folder/'edges.bin', np.int32).reshape(-1, 3)
        self.x = np.memmap(folder/'features.bin', mode='r', dtype=np.float32).reshape(-1, len(self.features))
        self.ends = offsets(self.groups[:, 5])
        if self.ends[-1] != len(self.x) or np.any(np.diff(self.groups[:,8]) < 0):
            raise ValueError('Mismatched fold ranges')

    def part(self, k):
        i = FOLDS.index(k)
        a, b = np.searchsorted(self.groups[:,8], [i,i+1])
        g = self.groups[a:b]
        if set(np.unique(g[:,0])) != set(self.meta['seeds'][k]):
            raise ValueError('Changed seed partition')
        rows = slice(self.ends[a], self.ends[b])
        return g, self.edges[rows], self.x[rows]

    def pool(self, fold):
        g, edges, x = self.part(fold)
        size = g[:,5]
        y = targets(size, g[:,6], edges[:,1])
        groups = np.repeat(np.arange(len(g), dtype=np.int32), size)
        print(fold, len(g), 'decisions', x.shape, flush=True)
        return Pool(x, label=y, group_id=groups, feature_names=self.features, thread_count=1)


def train(data):
    folder = data.folder
    start = time.monotonic()
    tr, valid = data.pool('train'), data.pool('validation')
    model = CatBoostRanker(**PARAMS)
    model.fit(tr, eval_set=valid, use_best_model=True)
    model.save_model(str(folder/'policy.cbm'))
    meta = dict(parameters=PARAMS, trees=model.tree_count_, features=data.features,
                best_validation=model.get_best_score()['validation'], seconds=time.monotonic()-start,
                sha256=digest(folder/'policy.cbm'), data=digest(folder/'verified.json'),
                target='0.4 * UCT winner + 0.6 * normalized visits^0.75', schema='root-order-v1')
    (folder/'model.json').write_text(json.dumps(meta, indent=2)+'\n')
    (folder/'curve.json').write_text(json.dumps(model.get_evals_result())+'\n')
    print('Saved', model.tree_count_, 'trees', meta['best_validation'], 'in', round(meta['seconds']), 's')


if __name__ == '__main__':
    p = ArgumentParser(description=__doc__)
    p.add_argument('folder', type=Path)
    args = p.parse_args()
    train(Dataset(args.folder))
