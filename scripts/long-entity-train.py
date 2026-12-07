"""Time-boxed two-player entity training with a concurrent teacher and paired CPU arenas."""
import argparse
from collections import OrderedDict
from concurrent.futures import ThreadPoolExecutor
import fcntl
import json
import os
from pathlib import Path
import runpy
import signal
import statistics
import subprocess
import sys
import time
import uuid

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
policy = runpy.run_path(str(HERE/'graph-policy.py'))
jobs = runpy.run_path(str(HERE/'run-value-job.py'))
atomic_json = jobs['atomic_json']
TRAIN_SEED = 17100000
ARENA_SEED = 15201000
METRICS = ('policy_ce','teacher_top1','margin_mae_points','transition_loss')


def save_weights(path, payload):
    tmp = path.with_suffix('.tmp')
    torch.save(payload,tmp)
    tmp.replace(path)


def child(cmd, logfile, cpu=True):
    env=os.environ.copy()
    env.pop('SWANLAB_API_KEY',None)
    if cpu: env['CUDA_VISIBLE_DEVICES']=''
    with logfile.open('ab') as log:
        return subprocess.Popen([sys.executable,'-u',*map(str,cmd)],stdin=subprocess.DEVNULL,
                                stdout=log,stderr=subprocess.STDOUT,env=env,start_new_session=True)


def evaluate(run, engine, hour, count, workers):
    net=policy['load_net'](run/'checkpoints'/f'{hour}h.pt')
    directory=run/'arena'/f'{hour}h'
    directory.mkdir(parents=True,exist_ok=True)
    def one(i):
        seed,seat=ARENA_SEED+i//2,i%2
        path=directory/f'{seed}-{seat}.json'
        if not path.exists():
            result=policy['play'](net,str(engine),seed,seat,round_scores=True)
            atomic_json(path,result)
        return json.loads(path.read_text())
    with ThreadPoolExecutor(workers) as pool:
        games=list(pool.map(one,range(count)))
    scores=np.asarray([g['scores'] for g in games])
    margins=scores[:,0]-scores[:,1]
    wins=sum(g['won'] for g in games)
    metrics=dict(games=count,candidate_wins=wins,baseline_wins=count-wins,win_rate=wins/count,
                 candidate_score_mean=float(scores[:,0].mean()),baseline_score_mean=float(scores[:,1].mean()),
                 score_margin_mean=float(margins.mean()),candidate_seat0_win_rate=statistics.mean(g['won'] for g in games[::2]),
                 candidate_seat1_win_rate=statistics.mean(g['won'] for g in games[1::2]))
    for i,name in enumerate(('candidate','baseline')):
        for q in (10,50,90): metrics[f'{name}_score_p{q}']=float(np.percentile(scores[:,i],q))
    rounds=[dict(round=i+1,candidate_score_mean=a,baseline_score_mean=b,score_margin_mean=a-b)
            for i,(a,b) in enumerate(np.mean([g['round_scores'] for g in games],axis=0))]
    atomic_json(directory/'summary.json',dict(metrics=metrics,rounds=rounds))


def run_training(args):
    run=args.run_dir
    train=run/'train'
    data=run/'data'
    checkpoints=run/'checkpoints'
    for path in (train,data,checkpoints): path.mkdir(parents=True,exist_ok=True)
    schedule=list(range(0,args.hours+1,args.interval_hours))
    config=dict(name=run.name,swan_project='burgundy-value',hours=args.hours,interval_hours=args.interval_hours,
                games=args.games,teacher_workers=args.teacher_workers,arena_workers=args.arena_workers,
                entity_layers=3,entity_width=256,physical_gpu=os.environ.get('CUDA_VISIBLE_DEVICES'),
                initialization='scratch',learning_rate=.0005,batch_size=64,replay_games=160,
                transition_weight=.5,teacher_ms=100,arena_seed=ARENA_SEED,teacher_seed=TRAIN_SEED,
                source=str(args.seed_data),validation_games=24)
    manifest=run/'job.json'
    if manifest.exists():
        job=json.loads(manifest.read_text())
        if job['config']!=config: raise ValueError('Existing job has different settings')
    else:
        job=dict(id=uuid.uuid4().hex[:8],config=config)
        atomic_json(manifest,job)
    tracker=jobs['Tracker'](run,config,job['id'],args.swan_mode)
    torch.manual_seed(373)
    rng=np.random.default_rng(373)
    files=sorted(args.seed_data.glob('*.jsonl.gz'))
    if len(files)<25: raise ValueError('Missing seed training or validation games')
    baseline,holdout=files[:-24],files[-24:]
    valid=policy['read_games'](holdout,str(args.engine),True,True,True)
    boards=json.loads(subprocess.check_output([args.engine,'maps']))
    size=len(valid[0][0][2])
    net=policy['Policy'](boards,size,True,True,True,True,256,3).to(args.device)
    optimizer=torch.optim.AdamW(net.parameters(),lr=.0005)
    report=dict(model='gnn',features='entities',entity_width=256,entity_layers=3,
                transition_weight=.5,params=sum(p.numel() for p in net.parameters()))
    replay=OrderedDict()
    def add(file):
        if file not in replay:
            replay[file]=policy['read_games']([file],str(args.engine),True,True,True)
            if len(replay)>config['replay_games']: replay.popitem(last=False)
    resume=train/'resume.pt'
    step=0
    seen=set()
    if resume.exists():
        state=torch.load(resume,map_location='cpu',weights_only=True)
        net.load_state_dict(state['weights'])
        optimizer.load_state_dict(state['optimizer'])
        step=state['step']
        seen=set(state['seen'])
        rng.bit_generator.state=state['rng']
        for file in state['replay']: add(Path(file))
    else:
        for file in baseline: add(file)
    if 'started_unix' not in job:
        job['started_unix']=time.time()
        atomic_json(manifest,job)
    start=job['started_unix']
    deadline=start+args.hours*3600
    metrics_file=train/'train_metrics.jsonl'
    def log(values):
        row=dict(step=step,generation=step,elapsed_seconds=time.time()-start,**values)
        with metrics_file.open('a') as stream: stream.write(json.dumps(row,allow_nan=False)+'\n')
        tracker.training()
    def payload():
        return dict(weights=net.state_dict(),boards=boards,size=size,report=dict(report,step=step))
    def recovery():
        save_weights(resume,dict(weights=net.state_dict(),optimizer=optimizer.state_dict(),step=step,
                                 replay=list(map(str,replay)),seen=sorted(seen),rng=rng.bit_generator.state))
    def freeze(hour):
        path=checkpoints/f'{hour}h.pt'
        meta=checkpoints/f'{hour}h.json'
        if not meta.exists():
            save_weights(path,payload())
            now=time.time()
            atomic_json(meta,dict(generation=step,step=step,captured_unix=now,updated_unix=now,
                                  scheduled_unix=start+hour*3600))
            recovery()
    collector=arena=None
    arena_hour=None
    collection_seed=TRAIN_SEED
    def next_seed():
        nonlocal collection_seed
        while all((data/f'{i}.jsonl.gz').exists() for i in range(collection_seed,collection_seed+256)):
            collection_seed+=256
        return collection_seed
    last_validation=last_recovery=last_scan=0
    all_new=[]
    next_new=0
    arena_failures={}
    collector_failures=0
    finished=False
    try:
        while True:
            now=time.time()
            for hour in schedule:
                if now>=start+3600*hour: freeze(hour)
            if arena is not None and arena.poll() is not None:
                if arena.returncode:
                    arena_failures[arena_hour]=arena_failures.get(arena_hour,0)+1
                    if arena_failures[arena_hour]>=3: raise RuntimeError(f'Arena {arena_hour}h failed three times')
                arena=None
            for hour in schedule:
                meta=checkpoints/f'{hour}h.json'
                if not meta.exists() or hour in tracker.state['uploaded_hours']: continue
                summary=run/'arena'/f'{hour}h'/'summary.json'
                if summary.exists():
                    tracker.evaluation(hour,json.loads(meta.read_text()),json.loads(summary.read_text()))
                elif arena is None:
                    arena=child([__file__,'arena','--run-dir',run,'--engine',args.engine,'--hour',hour,
                                 '--games',args.games,'--arena-workers',args.arena_workers],run/'arena.log')
                    arena_hour=hour
            if collector is not None and collector.poll() is not None:
                collector_failures=collector_failures+1 if collector.returncode else 0
                if collector_failures>=3: raise RuntimeError('Teacher collection repeatedly failed')
                collector=None
            if now<deadline and collector is None:
                collector=child([HERE/'graph-data.py',args.engine,data,'--games',256,'--seed',next_seed(),
                                 '--jobs',args.teacher_workers],run/'teacher.log')
            status=dict(state='training' if now<deadline else 'finishing_arena',pid=os.getpid(),step=step,
                        training_ends_unix=deadline,updated_unix=now,seen_new_games=len(seen),
                        arena_hour=arena_hour if arena else None,evaluated=tracker.state['uploaded_hours'])
            atomic_json(run/'status.json',status)
            if now>=deadline:
                if collector is not None:
                    jobs['stop_children']([collector]); collector=None
                if len(tracker.state['uploaded_hours'])==len(schedule):
                    finished=True
                    atomic_json(run/'status.json',dict(status,state='finished'))
                    break
                time.sleep(5); continue
            if now-last_scan>=20:
                all_new=sorted(data.glob('*.jsonl.gz'))
                pending=[p for p in all_new if p.name not in seen]
                next_new=0; last_scan=now
            for file in pending[next_new:next_new+10]:
                add(file); seen.add(file.name)
            next_new+=10
            archive=baseline+all_new
            for idx in rng.integers(len(archive),size=2): add(archive[idx])
            rows=[r for game in replay.values() for r in game]
            order=rng.choice(len(rows),size=min(4096,len(rows)),replace=False)
            began=time.monotonic()
            values=policy['epoch'](net,rows,args.device,order,optimizer)
            step+=(len(order)+63)//64
            log(dict(zip(('train/'+k for k in METRICS),values)) | {
                'data/new_games_ready':len(all_new),'data/new_games_used':len(seen),
                'data/replay_states':len(rows),'data/replay_games':len(replay),
                'system/states_per_second':len(order)/(time.monotonic()-began),
                'system/gpu_memory_mib':torch.cuda.max_memory_allocated()/2**20 if args.device.startswith('cuda') else 0})
            if now-last_validation>=300:
                with torch.no_grad(): values=policy['epoch'](net,valid,args.device,np.arange(len(valid)))
                log(dict(zip(('validation/'+k for k in METRICS),values)))
                last_validation=now
            if now-last_recovery>=900:
                recovery(); last_recovery=now
    finally:
        jobs['stop_children']([collector,arena])
        if tracker.sdk: tracker.sdk.finish(state='success' if finished else 'crashed')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=('train','arena'))
    p.add_argument('--run-dir',type=Path,required=True)
    p.add_argument('--engine',type=Path,required=True)
    p.add_argument('--seed-data',type=Path)
    p.add_argument('--device',default='cuda:0')
    p.add_argument('--hours',type=int,default=24)
    p.add_argument('--interval-hours',type=int,default=2)
    p.add_argument('--games',type=int,default=100)
    p.add_argument('--teacher-workers',type=int,default=12)
    p.add_argument('--arena-workers',type=int,default=8)
    p.add_argument('--hour',type=int)
    p.add_argument('--swan-mode',choices=('online','disabled'),default='online')
    args=p.parse_args()
    if min(args.hours,args.interval_hours,args.games,args.teacher_workers,args.arena_workers)<1 or args.games%2 or args.hours%args.interval_hours:
        p.error('Expected a positive even arena size and whole checkpoint intervals')
    args.run_dir=args.run_dir.resolve()
    args.engine=args.engine.resolve()
    torch.set_num_threads(1)
    if args.mode=='arena':
        return evaluate(args.run_dir,args.engine,args.hour,args.games,args.arena_workers)
    args.seed_data=args.seed_data.resolve()
    args.run_dir.mkdir(parents=True,exist_ok=True)
    with (args.run_dir/'runner.lock').open('a') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        def stop(signum,frame): raise KeyboardInterrupt
        signal.signal(signal.SIGTERM,stop)
        run_training(args)


if __name__=='__main__': main()
