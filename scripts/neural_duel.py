"""Compare three residual estimators on the saved region audit, by whole game."""
import argparse
import copy
import hashlib
import json
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
import tabm
import torch
from torch import nn

from duel_tree import split

NAMES = ('mlp', 'resnet', 'tabm')
WIDTH = 64
SEEDS = (20261220, 20261221, 20261222)


class Block(nn.Module):
    def __init__(self):
        super().__init__()
        self.path = nn.Sequential(nn.BatchNorm1d(WIDTH), nn.Linear(WIDTH, WIDTH),
                                  nn.ReLU(), nn.Dropout(.2), nn.Linear(WIDTH, WIDTH))

    def forward(self, x):
        return x + self.path(x)


def network(name):
    if name == 'tabm':
        return tabm.TabM.make(n_num_features=143, d_out=1, k=4, n_blocks=2,
                              d_block=WIDTH, dropout=.2)
    if name == 'resnet':
        return nn.Sequential(nn.Linear(143, WIDTH), Block(), Block(),
                             nn.BatchNorm1d(WIDTH), nn.ReLU(), nn.Linear(WIDTH, 1))
    if name == 'mlp':
        return nn.Sequential(nn.Linear(143, WIDTH), nn.ReLU(), nn.Dropout(.2),
                             nn.Linear(WIDTH, WIDTH), nn.ReLU(), nn.Dropout(.2),
                             nn.Linear(WIDTH, 1))
    raise ValueError(name)


def data(folder):
    with np.load(folder/'refit/features.npz') as raw:
        seeds = raw['seeds'].reshape(-1, 25)
        y = raw['y'].reshape(-1, 25)
        groups = raw['groups'].reshape(-1, 25)
    x = np.load(folder/'audit.npz')['z'][:, :, 3:146].copy()
    if (not np.all(seeds == seeds[:, :1]) or len(np.unique(seeds)) != len(seeds)
            or not np.all(y == y[:, :1]) or not np.all(x[:, :, 0] == np.arange(1, 26))
            or not np.all(groups == np.array([split(s) for s in seeds[:, 0]])[:, None])):
        raise ValueError('Inconsistent audit rows or seed splits')
    np.testing.assert_array_equal(x[:, :, 1], np.load(folder/'estimates.npz')['manual'])
    bucket = np.array([int(hashlib.sha256(f'recheck/{s}'.encode()).hexdigest(), 16) % 40
                       for s in seeds[:, 0]])
    np.testing.assert_array_equal(bucket % 5, np.load(folder/'cv.npz')['fold'])
    return x, y, groups[:, 0], bucket


def normalize(x, scale):
    features = torch.tensor(x.reshape(-1, 143), dtype=torch.float32)
    features[:, 0] -= 13
    return (features / scale).clamp(-6, 6)


def residual(net, rows):
    # The round is shared. Only the other columns change sign on a seat swap.
    opposite = -rows
    opposite[:, 0] = rows[:, 0]
    a, b = net(torch.cat((rows, opposite))).reshape(2, len(rows), -1)
    return (a - b) * .5


@torch.no_grad()
def predict(net, rows):
    net.eval()
    return torch.cat([residual(net, b).mean(1) for b in rows.split(1024)]) * 16


def fit(job, extra=None):
    folder, out, name, fold, seed = job
    torch.set_num_threads(1)
    torch.manual_seed(seed)
    x, y, groups, bucket = data(folder)
    if fold is None:
        train, dev = groups == 'train', groups == 'validation'
        evaluate = np.ones_like(train)
    else:
        keep = (groups != 'test') & (bucket % 5 != fold)
        train, dev = keep & (bucket >= 5), keep & (bucket < 5)
        evaluate = (groups != 'test') & (bucket % 5 == fold)
    train_x, train_y = x[train], y[train]
    if extra is not None:
        # Augmentation never changes the reference validation or evaluation rows.
        with np.load(extra) as added:
            train_x = np.concatenate([train_x, added['x']])
            train_y = np.concatenate([train_y, added['y']])
    centered = train_x.copy()
    centered[:, :, 0] -= 13
    scale = torch.tensor(np.maximum(np.sqrt((centered**2).mean((0, 1))), .05), dtype=torch.float32)
    features = normalize(train_x, scale)
    target = torch.tensor(((train_y-train_x[:, :, 1])/16).reshape(-1, 1), dtype=torch.float32)
    val = normalize(x[dev], scale)
    label = torch.tensor((y[dev]-x[dev, :, 1]).ravel())
    net = network(name)
    optimizer = torch.optim.AdamW(net.parameters(), lr=.002, weight_decay=.01)
    best = float('inf')
    for epoch in range(1, 51):
        net.train()
        for idx in torch.randperm(len(features)).split(512):
            optimizer.zero_grad(set_to_none=True)
            # Each TabM member gets its own loss, averaging only at inference.
            loss = (residual(net, features[idx])-target[idx]).square().mean()
            loss.backward()
            optimizer.step()
        mae = (predict(net, val)-label).abs().mean().item()
        if mae < best:
            best, chosen, weights = mae, epoch, copy.deepcopy(net.state_dict())
        if epoch - chosen >= 6:
            break
    net.load_state_dict(weights)
    pred = x[evaluate, :, 1] + predict(net, normalize(x[evaluate], scale)).numpy().reshape(-1, 25)
    if fold is None:
        torch.save(dict(name=name, weights=weights, scale=scale), out/f'{name}-{seed}.pt')
    stats = dict(name=name, fold=fold, seed=seed, epoch=chosen, validation=best,
                 parameters=sum(p.numel() for p in net.parameters()))
    print(stats, flush=True)
    return stats, pred


def compare(folder, out, jobs):
    x, y, groups, bucket = data(folder)
    out.mkdir(parents=True, exist_ok=False)
    cv = {'catboost': np.load(folder/'cv.npz')['layout']}
    fixed = {'catboost': np.load(folder/'estimates.npz')['layout']}
    runs = []
    hold = groups == 'test'
    tasks = [(folder, out, name, f, SEEDS[0]+f) for f in range(5) for name in NAMES]
    tasks += [(folder, out, name, None, s) for s in SEEDS for name in NAMES]
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        for run, pred in pool.map(fit, tasks):
            name, f = run['name'], run['fold']
            runs.append(run)
            if f is None:
                fixed[f"{name}-{run['seed']}"] = pred
            else:
                cv.setdefault(name, np.full_like(y, np.nan, dtype=float))[(bucket%5 == f) & ~hold] = pred
    errors = {k: abs(p[~hold]-y[~hold]).mean(1) for k, p in cv.items()}
    if not all(np.isfinite(e).all() for e in errors.values()):
        raise ValueError('Missing fold predictions')
    winner = min(NAMES, key=lambda n: errors[n].mean())
    metrics = {}
    for name, err in errors.items():
        key = name
        if name in NAMES:
            selected = min((r for r in runs if r['name']==name and r['fold'] is None),
                           key=lambda r: r['validation'])
            key = f"{name}-{selected['seed']}"
        ae = abs(fixed[key] - y)
        metrics[name] = dict(key=key, cv=float(err.mean()),
                             folds=[float(err[bucket[~hold]%5 == i].mean()) for i in range(5)],
                             validation=float(ae[groups=='validation'].mean()), test=float(ae[hold].mean()))
    np.savez_compressed(out/'predictions.npz', **fixed)
    np.savez_compressed(out/'folds.npz', **cv)
    report = dict(winner=winner, metrics=metrics, runs=runs)
    (out/'comparison.json').write_text(json.dumps(report, indent=2)+'\n')
    print(winner, metrics, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('analysis', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    compare(args.analysis, args.output, args.jobs)
