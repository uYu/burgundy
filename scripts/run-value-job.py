"""Run continued value training, freeze timed checkpoints and track paired arenas on SwanLab."""
import argparse
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import signal
import subprocess
import sys
import time
import uuid


ROOT = Path(__file__).resolve().parents[1]



def read_json(path):
    return json.loads(path.read_text())


def atomic_json(path, data):
    temporary = path.with_suffix('.json.tmp')
    temporary.write_text(json.dumps(data, indent=2, allow_nan=False) + '\n')
    temporary.replace(path)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def stamp(hour):
    return f'{hour:g}h'


def committed_checkpoint(train, index, scheduled):
    # The trainer commits the header before publishing its manifest. It owns
    # the milestone timer, so a delayed supervisor can catch up exactly.
    path = train / 'milestones' / f'{index}.json'
    if not path.is_file():
        return None
    meta = read_json(path)
    if abs(meta['scheduled_unix'] - scheduled) > 1:
        raise ValueError(f'Unexpected milestone time for {path}')
    if digest((train / meta['weight_path']).read_bytes()) != meta['sha256']:
        raise ValueError(f'Corrupt checkpoint at {path}')
    print(f"Checkpoint {index} ready, generation {meta['generation']}, {meta['sha256'][:12]}", flush=True)
    return meta


class Tracker:
    def __init__(self, directory, config, run_id, mode):
        self.directory = directory
        self.cursor = directory / 'telemetry.json'
        self.state = read_json(self.cursor) if self.cursor.exists() else {
            'train_offset': 0, 'uploaded_hours': [], 'last_train_step': -1}
        self.sdk = None
        self.charts = False
        if mode == 'online':
            os.environ['SWANLAB_ON_ONLINE_ERROR'] = 'raise'
            os.environ.setdefault('SWANLAB_TERMINAL_PROXY_TYPE', 'none')
            import swanlab
            self.sdk = swanlab
            if os.environ.get('SWANLAB_API_KEY'):
                swanlab.login(api_key=os.environ['SWANLAB_API_KEY'], save=False)
            run = swanlab.init(project=config['swan_project'], experiment_name=config['name'],
                               id=run_id, resume='allow', mode='online', public=False,
                               config=config, logdir=str(directory / 'swanlog'))
            info = {'id': run.id, 'url': run.url, 'project': config['swan_project']}
            atomic_json(directory / 'swanlab.json', info)
            print(json.dumps(info), flush=True)
            if hasattr(swanlab, 'define_metric'):
                for prefix in ('train', 'validation', 'data', 'system'):
                    swanlab.define_metric(prefix + '/*', x_axis='axes/update')
                for prefix in ('arena', 'phases'):
                    swanlab.define_metric(prefix + '/*', x_axis='axes/checkpoint_hours')
            try:
                from pyecharts import options
                self.charts = hasattr(swanlab, 'echarts') and options is not None
            except ImportError:
                pass

    def log(self, data, step=None):
        if self.sdk is not None:
            self.sdk.log(data, step=step)

    def training(self):
        path = self.directory / 'train/train_metrics.jsonl'
        if not path.exists():
            return
        with path.open('rb') as fh:
            fh.seek(self.state['train_offset'])
            while line := fh.readline():
                if not line.endswith(b'\n'):
                    break
                row = json.loads(line)
                step = int(row['step'])
                data = {key: value for key, value in row.items()
                        if '/' in key and isinstance(value, (int, float)) and math.isfinite(value)}
                # Loss and validation may be emitted separately at the same step.
                data.update({'axes/update': step, 'progress/generation': row['generation'],
                             'progress/training_hours': row['elapsed_seconds'] / 3600})
                self.log(data, step=step)
                self.state.update(train_offset=fh.tell(), last_train_step=step)
                atomic_json(self.cursor, self.state)

    def evaluation(self, hour, meta, summary):
        if hour in self.state['uploaded_hours']:
            return
        rounds = summary['rounds']
        if [r['round'] for r in rounds] != list(range(1, 26)):
            raise ValueError('Evaluation has incomplete round scores')
        metrics = {f'arena/{k}': v for k, v in summary['metrics'].items()
                   if isinstance(v, (int, float)) and math.isfinite(v)}
        metrics.update({'axes/checkpoint_hours': hour, 'arena/model_generation': meta['generation'],
                        'arena/model_step': meta['step'],
                        'arena/weight_age_seconds': meta['captured_unix'] - meta['updated_unix'],
                        'arena/checkpoint_delay_seconds': meta['captured_unix'] - meta['scheduled_unix']})
        for phase, r in enumerate(rounds[4::5], 1):
            for name in ('candidate_score_mean', 'baseline_score_mean', 'score_margin_mean'):
                metrics[f'phases/phase_{phase}_{name}'] = r[name]
        # Each checkpoint retains its own round curves; all rounds contain
        # cumulative scores after that round, including true final scoring.
        prefix = 'rounds_' + stamp(hour)
        for r in rounds:
            self.log({f'{prefix}/{name}': r[name] for name in
                      ('candidate_score_mean', 'baseline_score_mean', 'score_margin_mean')},
                     step=r['round'])
        if self.charts:
            chart = self.sdk.echarts.Line()
            chart.add_xaxis([str(r['round']) for r in rounds])
            chart.add_yaxis('快速价值模型', [r['candidate_score_mean'] for r in rounds])
            chart.add_yaxis('100ms MCTS', [r['baseline_score_mean'] for r in rounds])
            metrics['rounds/mean_score_by_round'] = chart
        self.log(metrics, step=round(hour * 3600))
        self.state['uploaded_hours'].append(hour)
        atomic_json(self.cursor, self.state)


def start(script, arguments, log):
    env = os.environ.copy()
    env.pop('SWANLAB_API_KEY', None)
    env['PYTHONUNBUFFERED'] = '1'
    with log.open('ab') as output:
        return subprocess.Popen([sys.executable, str(ROOT / 'scripts' / script), *map(str, arguments)],
                                cwd=ROOT, env=env, stdin=subprocess.DEVNULL,
                                stdout=output, stderr=subprocess.STDOUT, start_new_session=True)


def stop_children(processes):
    for p in processes:
        if p is not None and p.poll() is None:
            os.killpg(p.pid, signal.SIGTERM)
    for p in processes:
        if p is not None and p.poll() is None:
            try:
                p.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(p.pid, signal.SIGKILL)
                p.wait()


def worker_owns(path):
    # A SIGKILL of the supervisor can leave its worker alive. These are
    # the same locks used by the trainer and arena on their output folders.
    if not path.exists():
        return False
    with path.open('r') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return True
    return False


def supervise(args, directory):
    config = {k: v for k, v in vars(args).items() if k not in ('run_dir', 'poll_seconds')}
    config['initialization'] = 'scratch'
    sources = sorted((ROOT / 'cpp').glob('*.cpp')) + sorted(
        p for p in (ROOT / 'cpp').glob('*.hpp') if p.name != 'value_weights.hpp')
    config['engine_sha256'] = digest(b''.join(p.name.encode() + b'\0' + p.read_bytes() for p in sources))
    manifest = directory / 'job.json'
    if manifest.exists():
        job = read_json(manifest)
        if job['config'] != config:
            raise ValueError('Existing job has a different engine, schedule, or settings')
    else:
        job = {'id': uuid.uuid4().hex[:8], 'config': config}
        atomic_json(manifest, job)
    status_path = directory / 'job-status.json'
    if status_path.exists() and read_json(status_path)['state'] == 'finished':
        print('All checkpoints have been evaluated.', flush=True)
        return
    tracker = Tracker(directory, config, job['id'], args.swan_mode)
    if 'started_unix' not in job:
        job['started_unix'] = time.time()
        atomic_json(manifest, job)
    started = job['started_unix']
    deadline = started + args.hours * 3600
    train = directory / 'train'
    train.mkdir(exist_ok=True)
    hours = [i * args.interval_hours for i in range(round(args.hours / args.interval_hours) + 1)]
    checkpoints = {h: directory / 'checkpoints' / stamp(h) for h in hours}
    frozen, attempts = {}, {}
    trainer = arena = None
    current = None
    trainer_done = False
    finished = False
    train_attempt = 0
    heartbeat = 0
    last_state = {}
    try:
        while True:
            now = time.time()
            for index, h in enumerate(hours):
                if h not in frozen and now >= started + h * 3600:
                    meta = committed_checkpoint(train, index, started + h * 3600)
                    if meta is not None:
                        frozen[h] = meta

            if trainer is not None and trainer.poll() is not None:
                code = trainer.returncode
                trainer = None
                if code and train_attempt >= 3:
                    raise RuntimeError(f'Trainer exited {code}, see train.log')
                trainer_done = code == 0
            if trainer_done and now >= deadline and any(
                    not (train / 'milestones' / f'{index}.json').exists() for index in range(len(hours))):
                raise RuntimeError('Trainer ended with missing scheduled milestones')
            existing_trainer = trainer is None and worker_owns(train / 'train.lock')
            if trainer is None and not existing_trainer and not trainer_done and (now < deadline or len(frozen) < len(hours)):
                train_attempt += 1
                trainer = start('long-value-train.py', [
                    '--run-dir', train, '--device', args.device, '--hours', args.hours,
                    '--jobs', args.train_workers, '--deadline-unix', deadline,
                    '--started-unix', started, '--interval-seconds', args.interval_hours * 3600], directory / 'train.log')

            if arena is not None and arena.poll() is not None:
                if arena.returncode and attempts[current] >= 3:
                    raise RuntimeError(f'{stamp(current)} arena exited {arena.returncode}, see arena.log')
                if not arena.returncode and not (checkpoints[current] / 'arena/summary.json').exists():
                    raise RuntimeError(f'{stamp(current)} arena exited without its summary')
                arena = current = None

            tracker.training()
            if arena is None:
                current = None
            for h, meta in frozen.items():
                target = checkpoints[h] / 'arena'
                summary = target / 'summary.json'
                if h in tracker.state['uploaded_hours']:
                    continue
                if summary.exists():
                    result = read_json(summary)
                    if (len(list((target / 'games').glob('*.json'))) != args.games
                            or result['metrics']['games'] != args.games
                            or result['config']['weights_sha256'] != meta['sha256']
                            or result['config']['baseline_time_ms'] != args.time_ms
                            or result['config']['first_seed'] != args.first_seed):
                        raise RuntimeError(f'Incomplete or mismatched game records at {stamp(h)}')
                    tracker.evaluation(h, meta, result)
                    print(f'{stamp(h)} evaluation complete: {args.games} games', flush=True)
                elif current is None and arena is None:
                    if worker_owns(target / '.eval.lock'):
                        current = h
                        continue
                    attempts[h] = attempts.get(h, 0) + 1
                    target.mkdir(parents=True, exist_ok=True)
                    arena = start('evaluate-checkpoint.py', [
                        '--weights', train / meta['weight_path'], '--output-dir', target,
                        '--jobs', args.eval_workers, '--games', args.games, '--first-seed',
                        args.first_seed, '--time-ms', args.time_ms], checkpoints[h] / 'arena.log')
                    current = h

            count = (len(list((checkpoints[current] / 'arena/games').glob('*.json')))
                     if current is not None else 0)
            state = {'state': 'running', 'trainer_pid': trainer.pid if trainer else None,
                     'training_active': bool(trainer or existing_trainer),
                     'arena_pid': arena.pid if arena else None, 'arena_hour': current,
                     'arena_games_so_far': count, 'frozen_hours': list(frozen),
                     'evaluated_hours': tracker.state['uploaded_hours'][:], 'stops_training_unix': deadline}
            if state != last_state or now - heartbeat >= 60:
                atomic_json(status_path, dict(state, updated_unix=now))
                last_state = state
            if now - heartbeat >= 60:
                tracker.log({'job/elapsed_hours': (now - started) / 3600,
                             'job/evaluated_checkpoints': len(state['evaluated_hours']),
                             'job/frozen_checkpoints': len(frozen),
                             'job/completed_arena_games': len(state['evaluated_hours']) * args.games
                             + (count if current not in state['evaluated_hours'] else 0)})
                heartbeat = now
            if (len(tracker.state['uploaded_hours']) == len(hours) and
                    trainer is None and not existing_trainer and arena is None and now >= deadline):
                finished = True
                break
            time.sleep(args.poll_seconds)
    finally:
        stop_children((trainer, arena))
        if tracker.sdk:
            if finished:
                tracker.sdk.finish()
            else:
                tracker.sdk.finish(state='crashed')
        atomic_json(status_path, dict(last_state, state='finished' if finished else 'interrupted',
                                      trainer_pid=None, arena_pid=None, updated_unix=time.time()))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--run-dir', type=Path, required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--hours', type=float, default=12)
    p.add_argument('--interval-hours', type=float, default=2)
    p.add_argument('--games', type=int, default=100)
    p.add_argument('--train-workers', type=int, default=4)
    p.add_argument('--eval-workers', type=int, default=6)
    p.add_argument('--first-seed', type=int, default=7100000)
    p.add_argument('--time-ms', type=int, default=100)
    p.add_argument('--device', default='cuda:0')
    p.add_argument('--swan-project', default='burgundy-value')
    p.add_argument('--swan-mode', choices=('online', 'disabled'), default='online')
    p.add_argument('--poll-seconds', type=float, default=2)
    args = p.parse_args()
    if not all(math.isfinite(n) and n > 0 for n in (args.hours, args.interval_hours, args.poll_seconds)):
        p.error('Set positive finite intervals')
    if min(args.train_workers, args.eval_workers, args.time_ms, args.games) < 1 or args.games % 2:
        p.error('Set positive worker counts and budget, and an even game count')
    if not math.isclose(args.hours / args.interval_hours, round(args.hours / args.interval_hours)):
        p.error('The schedule must end on a checkpoint')
    directory = args.run_dir.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    with (directory / 'supervisor.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        def interrupt(signum, frame):
            raise KeyboardInterrupt
        signal.signal(signal.SIGTERM, interrupt)
        supervise(args, directory)


if __name__ == '__main__':
    main()
