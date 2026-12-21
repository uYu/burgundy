"""Run 36 seat-swapped openings on 18 boards and publish a local scoreboard."""
import argparse
import concurrent.futures as cf
from collections import Counter
import fcntl
import hashlib
import json
import os
from pathlib import Path
import random
import signal
import sqlite3
import statistics
import subprocess
import threading
import time
import zlib

TEMPLATE = Path(__file__).with_name('region-duel.html')
DEPTH = ('baseline', 'turns', 'focused', 'combined', 'layered')
CANDIDATES = {'layout': 'layout-143', 'refit': 'refit-125', 'tabm': 'tabm-143', 'blend': 'blend-143',
              'extended': 'extended-143', **{name: name+'-143' for name in DEPTH}}
OPPONENTS = {'old': 'ability-125', 'aligned': 'aligned-125', 'layout': 'layout-143'}
REPORT_LABELS = {'tabm-143': ('TabM', 'TabM', 143),
                 'baseline-143': ('区域版 CatBoost', '原版', 143),
                 'turns-143': ('跨轮整回合搜索', '跨轮版', 143),
                 'focused-143': ('适度深搜', '深搜版', 143),
                 'combined-143': ('跨轮整回合＋适度深搜', '组合版', 143),
                 'layered-143': ('分层深搜', '分层版', 143),
                 'blend-143': ('混合估值', '混合版', 143),
                 'extended-143': ('增训 TabM', '增训版', 143),
                 'layout-143': ('区域增强版', '区域版', 143),
                 'refit-125': ('复训 B', '复训 B', 125)}
LABELS = [str(i) for i in range(1, 10)] + ['10' + x for x in 'abcdefgh'] + ['14']


def schedule(first_seed):
    rng = random.Random('region-duel-v1/' + str(first_seed))
    order = list(range(1, 19))
    rng.shuffle(order)
    # Every map plays itself once and appears in two distinct mixed openings,
    # once as first and once as second, with expansion rules alternating.
    groups = [[], [], [], []]
    for i, m in enumerate(order):
        groups[i % 2].append((m, m, 3 * (i % 2)))
        groups[2 + i % 2].append((m, order[(i + 1) % 18], 3 * (i % 2)))
    for group in groups:
        rng.shuffle(group)
    pairs = []
    for four in zip(*groups):
        pairs.extend(rng.sample(four, 4))
    return [dict(game=2*i+side+1, seed=first_seed+i, boards=[a, b], mask=mask, seat=side)
            for i, (a, b, mask) in enumerate(pairs) for side in (0, 1)]


def play(engine, job, ms, live, slot, stop, simulations=None, depth=False, opponent_ms=None):
    cmd = [engine, *map(str, [job['seed'], *job['boards'], job['mask'], job['seat'], ms])]
    if opponent_ms is not None:
        if simulations:
            raise ValueError('Cannot mix fixed simulations with two clocks')
        cmd.extend(['0', str(opponent_ms)])
    elif simulations:
        cmd.append(str(simulations))
    start = time.monotonic()
    steps, rounds = [], []
    stats = [[0]*6 for _ in range(2)]
    if depth:
        # Search count and sums of per-search averages over rounds 1..20.
        for side in stats:
            side.extend([0]*6)
    first = winner = None
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True) as child:
        try:
            for line in child.stdout:
                if stop.is_set():
                    return None
                tag, *fields = line.split()
                values = list(map(int, fields))
                if tag == 'start':
                    first, m0, m1, c0, c1 = values
                    if [m0, m1][::1-2*first] != job['boards']:
                        raise ValueError('Unexpected initiative')
                    game = dict(job, first=first, maps=[m0, m1], castles=[c0, c1])
                elif tag == 'step':
                    choice, actor, sims, us, r, left, right, area, phase, color, *probe = values
                    # Frozen older arenas don't emit the last column.
                    if len(probe) not in ((7, 8) if depth else (0,)):
                        raise ValueError('Unexpected search diagnostics')
                    if simulations and sims not in (0, simulations):
                        raise ValueError(f'Unexpected simulation count {sims}')
                    who = actor ^ job['seat']
                    clock = opponent_ms if who and opponent_ms is not None else ms
                    if us > 1000 * (3 * clock + 500):
                        raise ValueError(f'Interrupted search at step {len(steps)+1}: {us} us')
                    steps.append(values)
                    # Aggregate in model order: candidate, opponent.
                    side = stats[who]
                    if sims:
                        side[0] += 1
                        side[1] += sims
                        side[2] += us
                        if depth and r <= 20:
                            actions, compared, third, both, fourth, roots, visited, *last = probe
                            if not (0 <= both <= third <= sims and 0 <= fourth <= third
                                    and 0 <= compared <= sims and 0 < visited <= roots):
                                raise ValueError('Inconsistent tree depth counters')
                            side[6] += 1
                            for k, count in enumerate(probe[:5], 7):
                                side[k] += count / sims
                            if last:
                                if not 0 <= last[0] <= fourth:
                                    raise ValueError('Inconsistent fourth round comparison count')
                                if len(side) == 12:
                                    side.append(0)
                                side[12] += last[0] / sims
                    side[3] += area
                    side[4] += phase
                    side[5] += color
                    scores = [left, right][::1-2*job['seat']]
                    if len(rounds) < r:
                        if len(rounds) != r-1:
                            raise ValueError('Skipped round')
                        rounds.append(scores)
                    rounds[-1] = scores
                    live[slot] = dict(game, round=r, scores=scores, steps=len(steps),
                                      updated=time.time(), seconds=time.monotonic()-start)
                elif tag == 'done':
                    winner, = values
                else:
                    raise ValueError('Unexpected arena record')
            if child.wait() or winner not in (0,1) or len(rounds) != 25 or not all(x[0] for x in stats):
                raise RuntimeError('Incomplete duel')
        finally:
            if child.poll() is None:
                child.kill()
    win = int(winner == job['seat'])
    if scores[win] > scores[1-win]:
        raise ValueError('Winner inconsistent with scores')
    row = dict(game, scores=scores, win=win, steps=len(steps), stats=stats, rounds=rounds,
               seconds=time.monotonic()-start, completed=time.time())
    return row, zlib.compress(json.dumps(steps, separators=(',', ':')).encode())


def paired(rows):
    pairs = {}
    for r in rows:
        pairs.setdefault(r['seed'], []).append(r)
    complete = []
    for games in pairs.values():
        if len(games) != 2:
            continue
        a,b = games
        if a['seat'] == b['seat'] or any(a[k] != b[k] for k in ('maps','castles','first','mask')):
            raise ValueError('Mismatched seat swap')
        complete.append(((a['win']+b['win'])/2, sum(r['scores'][0]-r['scores'][1] for r in games)/2))
    return complete


def uncertainty(pairs):
    rng = random.Random(20261220)
    n = len(pairs)
    draws = [tuple(sum(v)/n for v in zip(*rng.choices(pairs, k=n))) for _ in range(10000)]
    return [[sorted(col)[249], sorted(col)[9749]] for col in zip(*draws)]


def render_report(data):
    config = data['config']
    left, right = config['models']
    name, short, columns = REPORT_LABELS[left]
    if left == 'blend-143':
        pct = data['config']['tabm_percent']
        name = f'{pct}% TabM + {100-pct}% CatBoost'
    opponent = {'ability-125': '原版 B', 'aligned-125': '复训 B', 'layout-143': '区域版 CatBoost'}[right]
    if 'opponent_ms' in config:
        short = f"{config['ms']/1000:g} 秒方"
        name += f" · {config['ms']/1000:g} 秒"
        opponent += f" · {config['opponent_ms']/1000:g} 秒"
    return (TEMPLATE.read_text().replace('__NAME__', name).replace('__SHORT__', short)
            .replace('__COLUMNS__', str(columns)).replace('__OPPONENT__', opponent)
            .replace('__RIGHT_COLUMNS__', right.split('-')[-1])
            .replace('__MATCH__', json.dumps(data, separators=(',', ':'))))


def publish(folder, db, config, started, rows, live, status, errors):
    now = time.time()
    cards = [live.get(i) for i in range(config['jobs'])]
    games = sorted(rows.values(), key=lambda r:r['game'])
    pairs = paired(games)
    if status == 'finished' and len(pairs) != 36:
        raise ValueError('Missing seat swap')
    ci = uncertainty(pairs) if status == 'finished' else None
    data = dict(config=config, status=status, started=started, now=now, games=games,
                pairs=pairs, live=cards, errors=errors, ci=ci, labels=LABELS)
    with db:
        db.execute('UPDATE run SET status=?, updated=?, live=?, ci=?',
                   (status, now, json.dumps(cards), json.dumps(ci)))
    tmp = folder/'progress.tmp'
    tmp.write_text(render_report(data))
    tmp.replace(folder/'progress.html')
    if ci:
        won = sum(r['win'] for r in games)
        margins = [r['scores'][0]-r['scores'][1] for r in games]
        final = dict(config=config, wins=won, losses=72-won, mean_margin=statistics.mean(margins),
                     win_rate_95=ci[0], margin_95=ci[1], retries=errors,
                     sweeps=sum(w==1 for w,_ in pairs), splits=sum(w==0.5 for w,_ in pairs),
                     swept=sum(w==0 for w,_ in pairs))
        (folder/'result.json').write_text(json.dumps(final, indent=2)+'\n')


def run(args):
    folder = args.dir.resolve()
    engine = folder/'arena'
    verified = json.loads((folder/'verified.json').read_text())
    digest = hashlib.sha256(engine.read_bytes()).hexdigest()
    candidate = verified.get('candidate', 'layout')  # Original region arenas predate this field.
    opponent = verified.get('opponent', 'old')
    neural = ('tabm', 'blend', 'extended')
    if (candidate not in CANDIDATES or opponent not in OPPONENTS or digest != verified['engine'] or
            (opponent == 'aligned' and candidate != 'layout') or
            ((candidate in neural + DEPTH) != (opponent == 'layout')) or
            (candidate == 'blend' and verified.get('tabm_percent') not in range(1, 100)) or
            not all(0 <= verified[k+'_max_error'] < (1e-4 if k in neural else 1e-6)
                    for k in (candidate, opponent))):
        raise ValueError('Engine verification required')
    lock = os.open(folder, os.O_RDONLY)
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    tasks = schedule(args.first_seed)
    config = dict(schema='region-duel-v1', jobs=args.jobs, ms=args.budget_ms,
                  first_seed=args.first_seed, models=[CANDIDATES[candidate],OPPONENTS[opponent]],
                  engine=digest, schedule=hashlib.sha256(json.dumps(tasks).encode()).hexdigest())
    if args.simulations:
        config['simulations'] = args.simulations
    if args.opponent_ms is not None:
        if candidate not in DEPTH or args.simulations is not None or not 1 <= args.opponent_ms <= 30000:
            raise ValueError('Separate clocks require a search arena and time budgets of 1–30000 ms')
        config['opponent_ms'] = args.opponent_ms
    if candidate == 'blend':
        config['tabm_percent'] = verified['tabm_percent']
    if candidate == 'extended':
        config['added_games'] = verified['added_games']
    db = sqlite3.connect(folder/'match.sqlite', timeout=15)
    db.executescript("""
    CREATE TABLE IF NOT EXISTS run(id INTEGER PRIMARY KEY CHECK(id=1),config TEXT,started REAL,
        status TEXT,updated REAL,live TEXT,ci TEXT);
    CREATE TABLE IF NOT EXISTS games(game INTEGER PRIMARY KEY,seed INTEGER,seat INTEGER,
        record TEXT,moves BLOB,UNIQUE(seed,seat));
    CREATE TABLE IF NOT EXISTS errors(at REAL,game INTEGER,message TEXT);
    """)
    old = db.execute('SELECT config,started FROM run').fetchone()
    if old and json.loads(old[0]) != config:
        raise ValueError('Different settings or engine in this directory')
    started = old[1] if old else time.time()
    with db:
        db.execute('INSERT OR IGNORE INTO run VALUES(1,?,?,?,?,"[]","null")',
                   (json.dumps(config),started,'starting',started))
    rows = {i:json.loads(v) for i,v in db.execute('SELECT game,record FROM games')}
    for i, r in rows.items():
        if not all(r[k]==v for k,v in tasks[i-1].items()):
            raise ValueError('Saved schedule mismatch')
    errors = db.execute('SELECT COUNT(*) FROM errors').fetchone()[0]
    waiting = [t for t in tasks if t['game'] not in rows]
    live, pending, attempts = {}, {}, Counter()
    stop = threading.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.set())
    pool = cf.ThreadPoolExecutor(max_workers=args.jobs)
    status = 'running'
    def report():
        publish(folder, db, config, started, rows, live, status, errors)
    print('Started', time.ctime(started), config, flush=True)
    try:
        report()
        last = 0
        while pending or (waiting and not stop.is_set()):
            while waiting and len(pending)<args.jobs and not stop.is_set():
                item = waiting.pop(0)
                slot = next(i for i in range(args.jobs) if i not in live)
                live[slot] = dict(item, steps=0, round=1, scores=[0,0], updated=time.time(), seconds=0)
                f = pool.submit(play, engine, item, args.budget_ms, live, slot, stop,
                                args.simulations, candidate in DEPTH, args.opponent_ms)
                pending[f] = slot,item
            if not pending:
                break
            if time.monotonic()-last >= 3:
                report()
                last = time.monotonic()
            completed,_ = cf.wait(pending,timeout=1,return_when=cf.FIRST_COMPLETED)
            for future in completed:
                slot, item = pending.pop(future)
                live.pop(slot)
                i = item['game']
                try:
                    done = future.result()
                except Exception as exc:
                    with db:
                        db.execute('INSERT INTO errors VALUES (?,?,?)',(time.time(),i,str(exc)))
                    errors += 1
                    attempts[i] += 1
                    print('Retry',i,str(exc),flush=True)
                    if attempts[i] >= 3:
                        raise
                    waiting.insert(0,item)
                    continue
                if done is None:
                    continue
                row,moves = done
                rows[i] = row
                paired(rows.values())
                with db:
                    db.execute('INSERT INTO games VALUES (?,?,?,?,?)',
                               (i,row['seed'],row['seat'],json.dumps(row,separators=(',',':')),moves))
                print(time.ctime(),len(rows),'of 72, game',i,'scores',row['scores'],
                      candidate, 'wins',sum(r['win'] for r in rows.values()),flush=True)
                last = 0
        status = 'finished' if len(rows)==72 else 'paused'
    except BaseException:
        status = 'error'
        raise
    finally:
        stop.set()
        pool.shutdown(wait=True)
        live.clear()
        report()
        db.close()
        os.close(lock)
        print(status,time.ctime(),flush=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--dir', required=True, type=Path)
    p.add_argument('--first-seed', type=int, default=76000001)
    p.add_argument('--jobs', type=int, default=8)
    budget = p.add_mutually_exclusive_group()
    budget.add_argument('--budget-ms', type=int, default=2000)
    p.add_argument('--opponent-ms', type=int, help='Opponent budget in ms, defaults to --budget-ms')
    budget.add_argument('--simulations', type=int, help='Exact visits per search, with a 30s timeout')
    args = p.parse_args()
    if args.simulations is not None:
        if args.simulations <= 0:
            p.error('Simulation count must be positive')
        args.budget_ms = 30000
    if not (0 < args.first_seed <= 2**32-36 and 1 <= args.jobs <= 72 and 1 <= args.budget_ms <= 30000):
        p.error('Invalid match parameters')
    run(args)
