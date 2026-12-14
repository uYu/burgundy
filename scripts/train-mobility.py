"""Train from a frozen set of public ISMCTS archives. No games are generated."""
import argparse
from collections import deque
from concurrent.futures import ProcessPoolExecutor
import fcntl
import json
import math
from multiprocessing import get_context
import os
from pathlib import Path
import runpy
import subprocess
import time
import uuid

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
policy = runpy.run_path(str(HERE / 'graph-policy.py'))
jobs = runpy.run_path(str(HERE / 'run-value-job.py'))
atomic_json = jobs['atomic_json']
metrics = ('policy_ce', 'teacher_top1', 'margin_mae', 'transition_loss', 'win_bce',
           'gain_1_loss', 'gain_3_loss', 'gain_5_loss', 'mobility_loss', 'ranking_loss')
SEED = 373


def load_chunk(files, engine):
    return policy['read_games'](files, engine, True, True, True, True)


def batches(files, pool, args):
    # Bound the number of materialized games even if feature extraction is faster than SGD.
    chunks = iter(files[i:i+4] for i in range(0, len(files), 4))
    pending = deque()
    def fill():
        while len(pending) < args.workers * 2:
            chunk = next(chunks, None)
            if chunk is None:
                return
            pending.append((len(chunk), pool.submit(load_chunk, chunk, args.engine)))
    fill()
    rows = []
    count = 0
    while pending:
        n, future = pending.popleft()
        count += n
        rows.extend(future.result())
        fill()
        if len(rows) >= 4000 or not pending:
            yield count, rows
            count, rows = 0, []


def save(path, data):
    temporary = path.with_suffix('.tmp')
    torch.save(data, temporary)
    temporary.replace(path)


def train(args):
    out = args.out
    manifest = out / 'job.json'
    config = dict(name=out.name, swan_project='burgundy-value', source=str(args.data), epochs=args.epochs,
                  validation_games=args.validation_games, seed=SEED, initialization='scratch',
                  entity_width=256, entity_layers=3, learning_rate=.0005, batch_size=64,
                  features='mobility', physical_gpu=os.environ.get('CUDA_VISIBLE_DEVICES','cpu'))
    if manifest.exists():
        job = json.loads(manifest.read_text())
        if job['config'] != config:
            raise ValueError('Resume parameters differ from the original run')
    else:
        files = sorted(p.name for p in args.data.glob('*.jsonl.gz'))
        if len(files) <= args.validation_games:
            raise ValueError('Insufficient training archives')
        np.random.default_rng(SEED).shuffle(files)
        job = dict(config=config, id=uuid.uuid4().hex[:8], files=files)
        atomic_json(manifest, job)
    files = [args.data / name for name in job['files']]
    valid_files, train_files = files[:args.validation_games], files[args.validation_games:]
    print(f'Train games: {len(train_files)}, holdout games: {len(valid_files)}', flush=True)
    torch.set_num_threads(1)
    torch.manual_seed(SEED)
    boards = json.loads(subprocess.check_output([args.engine, 'maps']))
    with ProcessPoolExecutor(max_workers=args.workers, mp_context=get_context('spawn')) as pool:
        valid = [row for _, chunk in batches(valid_files, pool, args) for row in chunk]
        size = len(valid[0][0][2])
        net = policy['Policy'](boards, size, True, True, True, True, 256, 3, True).to(args.device)
        optimizer = torch.optim.AdamW(net.parameters(), lr=config['learning_rate'])
        meta = dict(model='gnn', features='mobility', entity_width=256, entity_layers=3,
                    train_games=len(train_files), val_games=len(valid_files), validation_states=len(valid),
                    params=sum(p.numel() for p in net.parameters()), metrics=metrics)
        print(json.dumps(meta),flush=True)
        first_epoch = consumed = step = 0
        best = math.inf
        resume = out / 'resume.pt'
        if resume.exists():
            state = torch.load(resume,map_location='cpu',weights_only=True)
            net.load_state_dict(state['weights'])
            optimizer.load_state_dict(state['optimizer'])
            first_epoch, consumed, step, best = (state[k] for k in ('epoch','consumed','step','best'))
            del state
        tracker = jobs['Tracker'](out, config, job['id'], args.swan_mode)
        done = False
        try:
            for epoch in range(first_epoch,args.epochs):
                order = np.random.default_rng(SEED+epoch).permutation(len(train_files))
                files = [train_files[i] for i in order[consumed:]]
                last_validation = consumed
                for count, rows in batches(files,pool,args):
                    # read_games groups rows per file. Count input files independently of row filtering.
                    start = time.monotonic()
                    row_order = np.random.default_rng([SEED,epoch,consumed]).permutation(len(rows))
                    values = policy['epoch'](net, rows, args.device, row_order, optimizer)
                    if not np.isfinite(values).all():
                        raise RuntimeError('Nonfinite training metrics')
                    consumed += count
                    step += (len(rows)+63)//64
                    last = consumed == len(train_files)
                    log = dict(zip(('train/'+k for k in metrics), values))
                    log.update({'axes/update':step, 'data/epoch':epoch+consumed/len(train_files),
                                'data/games':consumed, 'system/states_per_second':len(rows)/(time.monotonic()-start)})
                    if args.device.startswith('cuda'):
                        log['system/gpu_memory_mib'] = torch.cuda.max_memory_allocated()/2**20
                    if last or consumed-last_validation>=2048 or (epoch==0 and last_validation==0 and consumed>=128):
                        with torch.inference_mode():
                            val = policy['epoch'](net,valid,args.device,np.arange(len(valid)))
                        if not np.isfinite(val).all():
                            raise RuntimeError('Nonfinite validation metrics')
                        log.update(dict(zip(('validation/'+k for k in metrics),val)))
                        if val[0] < best:
                            best = float(val[0])
                            report = dict(meta,epoch=epoch+1,games_in_epoch=consumed,step=step,validation=val)
                            save(out/'gnn.pt', dict(weights=net.state_dict(),boards=boards,size=size,report=report))
                        last_validation = consumed
                    if last or last_validation==consumed or consumed//512 != (consumed-count)//512:
                        save(resume, dict(weights=net.state_dict(),optimizer=optimizer.state_dict(),
                             epoch=epoch+int(last),consumed=0 if last else consumed,step=step,best=best))
                    status = dict(state='training', epoch=epoch+1, games=consumed, total=len(train_files),
                                  step=step, best_ce=best if math.isfinite(best) else None, updated=time.time())
                    atomic_json(out/'status.json',status)
                    print(json.dumps(log),flush=True)
                    tracker.log(log,step=step)
                consumed = 0
            done = True
            atomic_json(out/'status.json',dict(state='finished',epoch=args.epochs,step=step,best_ce=best))
        finally:
            if tracker.sdk:
                tracker.sdk.finish(state='success' if done else 'crashed')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ('data','out','engine'):
        parser.add_argument('--'+field, type=Path, required=True)
    parser.add_argument('--device',default='cuda:0')
    parser.add_argument('--validation-games',type=int,default=128)
    parser.add_argument('--epochs',type=int,default=8)
    parser.add_argument('--workers',type=int,default=12)
    parser.add_argument('--swan-mode',choices=['online','disabled'],default='disabled')
    args = parser.parse_args()
    if min(args.epochs,args.validation_games,args.workers)<1:
        parser.error('Expected positive counts')
    args.data, args.out, args.engine = args.data.resolve(), args.out.resolve(), str(args.engine.resolve())
    args.out.mkdir(exist_ok=True,parents=True)
    with (args.out/'run.lock').open('a') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        try:
            train(args)
        except BaseException as error:
            atomic_json(args.out/'status.json',dict(state='failed',error=str(error)))
            raise
