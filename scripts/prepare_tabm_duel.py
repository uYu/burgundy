"""Freeze the winning TabM checkpoint and verify both evaluators on the original games."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
import torch

from prepare_region_duel import compile_arena, replay_collection


def export(checkpoint, path):
    state = torch.load(checkpoint, map_location='cpu', weights_only=True)
    if state['name'] != 'tabm':
        raise ValueError('TabM checkpoint required')
    weights = state['weights']
    tensors = dict(scale=state['scale'], head=weights['output.weight'].squeeze(-1))
    for i in range(2):
        for key, field in [('w', 'weight'), ('b', 'bias'), ('r', 'r'), ('s', 's')]:
            value = weights[f'backbone.blocks.{i}.0.{field}']
            tensors[f'{key}{i}'] = value.T if key == 'w' else value
    with path.open('w') as out:
        print('#pragma once\nnamespace burgundy::neural {', file=out)
        for key, tensor in tensors.items():
            dims = ''.join(f'[{d}]' for d in tensor.shape)
            print(f'inline constexpr float {key}{dims} = {{', file=out)
            for row in tensor.reshape(-1, tensor.shape[-1]).tolist():
                values = ','.join(f'{v:.9e}f' for v in row)
                print(('{' + values + '}' if tensor.ndim > 1 else values) + ',', file=out)
            print('};', file=out)
        print('}', file=out)


def prepare(collection, training, folder, percent=100, extension=None):
    report = json.loads((training/'comparison.json').read_text())
    if report['winner'] != 'tabm':
        raise ValueError('This exporter requires TabM to win cross-validation')
    key = report['metrics']['tabm']['key']
    if extension:
        extra = json.loads((extension/'report.json').read_text())
        key = f"tabm-{extra['seed']}"
        if percent != 100 or extra['added_games'] <= 0:
            raise ValueError('Expected a standalone extended TabM')
    folder.mkdir(parents=True, exist_ok=False)
    export((extension or training)/(key+'.pt'), folder/'tabm-weights.hpp')
    flags = ['-DBURGUNDY_NEURAL_DUEL']
    candidate = 'tabm' if percent == 100 else 'blend'
    if candidate == 'blend':
        flags.append(f'-DBURGUNDY_TABM_PERCENT={percent}')
    elif extension:
        candidate = 'extended'
    engine = compile_arena(folder, *flags)
    actual = replay_collection(collection, engine)
    info = dict(candidate=candidate, opponent='layout', checkpoint=key, tabm_percent=percent,
                games=len(actual), positions=len(actual)*25,
                engine=hashlib.sha256(engine.read_bytes()).hexdigest())
    with np.load(training/'predictions.npz') as pred:
        cat = pred['catboost']
        if extension:
            info['added_games'] = extra['added_games']
            with np.load(extension/'predictions.npz') as new:
                mixed = new['fixed']
        else:
            mixed = cat + (pred[key] - cat) * (percent / 100)
        for i, (name, ref, limit) in enumerate([(candidate, mixed, 1e-4), ('layout', cat, 1e-6)]):
            values = actual[:, :, i]
            error = float(abs(values-ref).max())
            if values.shape != ref.shape or not error < limit:
                raise ValueError(f'{name} prediction mismatch {error}')
            info[name+'_max_error'] = error
    (folder/'verified.json').write_text(json.dumps(info, indent=2)+'\n')
    print(info)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('collection', type=Path)
    p.add_argument('training', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--tabm-percent', type=int, default=100, help='TabM share, remainder is region CatBoost')
    p.add_argument('--extension', type=Path, help='Output directory of tabm_extension.py')
    args = p.parse_args()
    if not 1 <= args.tabm_percent <= 100:
        p.error('Expected a TabM share from 1 to 100')
    prepare(args.collection.resolve(), args.training.resolve(), args.output.resolve(),
            args.tabm_percent, args.extension)
