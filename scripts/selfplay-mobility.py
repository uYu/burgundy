"""Two-player ISMCTS self-play. Only seeds, aggregate metrics and weights persist."""
import argparse
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import fcntl
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess
import time
import uuid

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
training = runpy.run_path(str(HERE/'train-mobility.py'))
policy, save, write = (training[k] for k in ('policy','save','atomic_json'))
TRAIN, VALID, ARENA = 22000000, 21000000, 23000000
REPLAY, GROUP = 160, 8


def generate(engine, seed, sims):
    # Both seats use the native teacher. The engine emits public features over stdout.
    raw = subprocess.check_output([engine,str(seed),'-1',f'sims={sims}'],timeout=600)
    game = [json.loads(line) for line in raw.splitlines()]
    result = game.pop()
    if any(sum(r['visits']) not in (1,sims) for r in game):
        raise ValueError('Incomplete search')
    # The inference snapshot omits branch targets. Compute the supervised
    # version from public observations via a second in-memory pipe.
    policy['annotate_game'](engine,game,True,True,True)
    rows = []
    for r, y in zip(game,policy['forecast_targets'](game,result),strict=True):
        obs = policy['pack'](r,True,True)
        if len(obs[3])>1 and sum(obs[4]):
            rows.append((obs,y))
    if not rows:
        raise ValueError(f'Empty game at seed {seed}')
    return rows, result['scores']


def ordered_games(args, seeds):
    # Bound even finished futures when one seed takes longer than the others.
    with ThreadPoolExecutor(args.workers) as pool:
        pending = deque()
        for seed in seeds:
            pending.append(pool.submit(generate,args.engine,seed,args.sims))
            if len(pending)>=2*args.workers:
                yield pending.popleft().result()
        while pending:
            yield pending.popleft().result()


def evaluate(args, weights):
    arena = runpy.run_path(str(HERE/'two-ply-arena.py'))
    config = argparse.Namespace(engine=args.engine,weights=weights,seed=ARENA,
                                mode='model-puct',opponent='mcts',ms=100,opponent_ms=100,
                                cpuct=5.,live_dir=None)
    arena['load_policy'](config.weights)
    def one(i):
        g = arena['play']((config,i))
        return g['won'], *g['scores']
    with ThreadPoolExecutor(min(args.workers,8)) as pool:
        scores = np.asarray(list(pool.map(one,range(args.arena_games))))
    return dict(games=len(scores),wins=int(scores[:,0].sum()),win_rate=float(scores[:,0].mean()),
                model_score=float(scores[:,1].mean()),mcts_score=float(scores[:,2].mean()),
                margin=float((scores[:,1]-scores[:,2]).mean()))


def train(args):
    out = args.out
    torch.set_num_threads(1)
    torch.manual_seed(373)
    config = dict(name=out.name,swan_project='burgundy-value',initialization='scratch',
                  source='two-player ISMCTS self-play',teacher_sims=args.sims,workers=args.workers,
                  train_seed=TRAIN,validation_seed=VALID,arena_seed=ARENA,seed=373,
                  train_games=args.games,validation_games=args.validation_games,arena_games=args.arena_games,
                  arena_ms=100,cpuct=5.,entity_width=256,entity_layers=3,features='mobility',replay_games=REPLAY,
                  group=GROUP,batch_size=64,learning_rate=.0005,device=args.device,
                  physical_gpu=os.environ.get('CUDA_VISIBLE_DEVICES','cpu'),
                  engine_sha256=hashlib.sha256(Path(args.engine).read_bytes()).hexdigest())
    if args.hours:
        config.update(train_games=None,hours=args.hours,interval_hours=2)
    manifest = out/'job.json'
    if manifest.exists():
        job = json.loads(manifest.read_text())
        old = job['config']
        if old!=config:
            if not (args.extend and old.get('train_games') and
                    dict(old,train_games=None,hours=args.hours,interval_hours=2)==config):
                raise ValueError('Run settings changed')
            if not (out/'resume.pt').exists():
                raise ValueError('Missing original training state')
            job.update(config=config,original_games=old['train_games'])
            write(manifest,job)
        elif (out/'status.json').exists() and json.loads((out/'status.json').read_text())['state']=='finished':
            return
    else:
        if (out/'resume.pt').exists() or (out/'gnn.pt').exists():
            raise ValueError('Expected a clean run directory')
        job = dict(config=config,id=uuid.uuid4().hex[:8],started=time.time())
        write(manifest,job)
    deadline = job['started']+3600*args.hours if args.hours else None
    limit = ARENA-TRAIN if deadline else args.games
    (out/'runner.pid').write_text(str(os.getpid())+'\n')
    try:
        tracker = training['jobs']['Tracker'](out,config,job['id'],args.swan_mode)
    except Exception as exc:
        if not args.extend or args.swan_mode!='online':
            raise
        # Keep training and local metrics if the original online run cannot reopen.
        write(out/'tracking-error.json',dict(error=type(exc).__name__,time=time.time()))
        tracker = training['jobs']['Tracker'](out,config,job['id'],'disabled')
    step = used = 0
    best = float('inf')
    done = False
    def status(state):
        write(out/'status.json',dict(state=state,step=step,games=used,total=config['train_games'],training_ends_unix=deadline,
              updated=time.time(),best_ce=best if np.isfinite(best) else None))
    def log(data):
        print(json.dumps(data,allow_nan=False),flush=True)
        tracker.log(data,step=step)
    arena_pool = ThreadPoolExecutor(1)
    pending = None
    schedule = deque(h for h in range(2,args.hours+1,2)
                     if args.arena_games and not (out/f'arena-{h}h.json').exists())
    def finish_arena():
        nonlocal pending
        hour, captured, future = pending
        result = future.result()
        write(out/f'arena-{hour}h.json',dict(result,step=captured,hour=hour))
        log({'axes/checkpoint_hours':hour,'arena/captured_step':captured,
             **{'arena/'+k:v for k,v in result.items()}})
        pending = None
    try:
        status('generating_validation')
        valid = [r for rows,_ in ordered_games(args,range(VALID,VALID+args.validation_games)) for r in rows]
        boards = json.loads(subprocess.check_output([args.engine,'maps']))
        size = len(valid[0][0][2])
        net = policy['Policy'](boards,size,True,True,True,True,256,3,True).to(args.device)
        opt = torch.optim.AdamW(net.parameters(),lr=config['learning_rate'])
        report = dict(model='gnn',features='mobility',entity_width=256,entity_layers=3,
                      params=sum(p.numel() for p in net.parameters()),metrics=training['metrics'])
        resume = out/'resume.pt'
        if resume.exists():
            state = torch.load(resume,map_location='cpu',weights_only=True)
            net.load_state_dict(state['weights'])
            opt.load_state_dict(state['optimizer'])
            used,step,best = state['games'],state['step'],state['best']
            del state
        status('training')
        replay = deque(maxlen=REPLAY)
        # Recreate only the last window on recovery, in original seed order.
        games = ordered_games(args,range(TRAIN+max(0,used-REPLAY),TRAIN+limit))
        for _ in range(min(used,REPLAY)):
            replay.append(next(games)[0])
        while used<limit:
            scores = []
            for _ in range(min(GROUP,limit-used)):
                rows,points = next(games)
                replay.append(rows)
                scores.extend(points)
                used+=1
            data = [r for game in replay for r in game]
            order = np.random.default_rng([373,used]).choice(len(data),min(len(data),4096),replace=False)
            values = policy['epoch'](net,data,args.device,order,opt)
            step+=(len(order)+63)//64
            metrics = dict(zip(('train/'+k for k in training['metrics']),values))
            metrics.update({'axes/update':step,'data/games':used,'data/replay_games':len(replay),
                            'data/replay_states':len(data),'data/teacher_score':float(np.mean(scores)),
                            'system/elapsed_s':time.time()-job['started']})
            final = used==limit or (deadline is not None and time.time()>=deadline)
            if pending and pending[2].done():
                finish_arena()
            if schedule and not pending and time.time()>=job['started']+3600*schedule[0]:
                hour = schedule.popleft()
                # One rolling CPU evaluation snapshot. Never persist the replay buffer.
                weights = out/'arena-current.pt'
                save(weights,dict(weights=net.state_dict(),boards=boards,size=size,
                                  report=dict(report,step=step,games=used)))
                pending = hour,step,arena_pool.submit(evaluate,args,weights)
            if used==GROUP or used%256==0 or final:
                with torch.inference_mode():
                    val = policy['epoch'](net,valid,args.device,np.arange(len(valid)))
                metrics.update(zip(('validation/'+k for k in training['metrics']),val))
                if not np.isfinite(val).all():
                    raise RuntimeError('Nonfinite validation')
                if val[0]<best:
                    best=float(val[0])
                    save(out/'gnn.pt',dict(weights=net.state_dict(),boards=boards,size=size,
                         report=dict(report,step=step,games=used,validation=val)))
                save(resume,dict(weights=net.state_dict(),optimizer=opt.state_dict(),step=step,games=used,best=best))
            status('training')
            log(metrics)
            if final:
                break
        games.close()
        if pending:
            status('evaluating')
            finish_arena()
        if args.arena_games and not deadline:
            status('evaluating')
            result = evaluate(args,out/'gnn.pt')
            write(out/'arena.json',result)
            log({'axes/checkpoint_hours':(time.time()-job['started'])/3600,
                 **{'arena/'+k:v for k,v in result.items()}})
        status('finished')
        done = True
    finally:
        arena_pool.shutdown(wait=True)
        if tracker.sdk:
            tracker.sdk.finish(state='success' if done else 'crashed')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine',type=Path,required=True)
    parser.add_argument('--out',type=Path,required=True)
    parser.add_argument('--device',default='cuda:0')
    parser.add_argument('--swan-mode',choices=['disabled','online'],default='disabled')
    for key,default in [('games',3000),('workers',12),('sims',800),('validation-games',24),('arena-games',100)]:
        parser.add_argument('--'+key,type=int,default=default)
    parser.add_argument('--hours',type=int,default=0,help='Even hours from original start, overriding game count')
    parser.add_argument('--extend',action='store_true',help='Wait for a fixed-game run and continue it')
    args = parser.parse_args()
    if args.hours<0 or args.hours%2 or (args.extend and not args.hours):
        parser.error('Expected a positive even duration for extension')
    if min(args.workers,args.games,args.validation_games,args.sims)<1 or args.arena_games<0 or args.arena_games%2:
        parser.error('Expected positive counts and an even, nonnegative arena size')
    if args.validation_games>TRAIN-VALID or args.games>ARENA-TRAIN:
        parser.error('Seed ranges overlap')
    args.engine,args.out=str(args.engine.resolve()),args.out.resolve()
    args.out.mkdir(parents=True,exist_ok=True)
    with (args.out/'run.lock').open('a') as lock:
        if args.extend:
            original = json.loads((args.out/'job.json').read_text())
            if original['config']['engine_sha256']!=hashlib.sha256(Path(args.engine).read_bytes()).hexdigest():
                raise ValueError('Different engine')
            with (args.out/'extension.lock').open('a') as guard:
                fcntl.flock(guard,fcntl.LOCK_EX|fcntl.LOCK_NB)
                write(args.out/'extension.json',dict(pid=os.getpid(),hours=args.hours,
                      training_ends_unix=original['started']+3600*args.hours,run_id=original['id']))
                print('Waiting for original run lock',flush=True)
                fcntl.flock(lock,fcntl.LOCK_EX)
        else:
            fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        try:
            train(args)
        except BaseException as e:
            write(args.out/'status.json',dict(state='failed',error=type(e).__name__))
            raise
