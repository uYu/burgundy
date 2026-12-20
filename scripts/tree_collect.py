"""Collect two-player B vs B games. See docs/tree-collection.md for the run commands."""
import argparse
import concurrent.futures as cf
from collections import Counter
import fcntl
import hashlib
import itertools
import json
import os
from pathlib import Path
import random
import signal
import sqlite3
import subprocess
import threading
import time

BLOCK = 1170
ROOT = Path(__file__).resolve().parents[1]
TEMPLATE = Path(__file__).with_name('tree-report.html')


def catalog(engine):
    rows = subprocess.check_output([engine, '--catalog'], text=True).splitlines()
    result = []
    for row in rows:
        label, a, b, *sites = row.split()
        result.append(dict(label=label, recommended=[int(a), int(b)], sites=list(map(int, sites))))
    if len(rows) != 18 or any(len(set(m['sites'])) != 4 for m in result):
        raise ValueError('Expected 18 maps with four castle sites each')
    return result


def schedule(boards, first_seed, block):
    """Each group of 18 games uses every layout once per initiative position."""
    rng = random.Random(f'ability-v1/{first_seed}/{block}')
    groups = []
    for mask in (0, 3):
        pairs = [list(itertools.product(m['sites'], repeat=2)) for m in boards]
        for options in pairs:
            rng.shuffle(options)
        for i in range(16):
            groups.append([('grid', mask, a, a, *pairs[a][i]) for a in range(18)])
    # Per unordered pair, use opposite rules for the two initiative orders.
    # Swap the assignment on the next pass. Rotate sites independently by map.
    order = list(range(18))
    rng.shuffle(order)
    offsets = [rng.randrange(4) for _ in boards]
    for gap in range(1, 18):
        group = []
        for j, a in enumerate(order):
            b = order[(j + gap) % 18]
            on = ((b - a) % 18 < 9 or ((b - a) % 18 == 9 and a < b)) ^ bool(block % 2)
            group.append(('mixed', 3 if on else 0, a, b,
                          boards[a]['sites'][(gap + offsets[a]) % 4],
                          boards[b]['sites'][(gap + offsets[b]) % 4]))
        groups.append(group)
    for fixed in (0, 1):
        for i in range(8):
            group = []
            for a, m in enumerate(boards):
                starts = m['recommended'].copy()
                starts[1 - fixed] = m['sites'][(i + offsets[a]) % 4]
                group.append(('anchor', 3, a, a, *starts))
            groups.append(group)
    # Interleave group types so even a partial cycle represents each stratum.
    buckets = {}
    for group in groups:
        rng.shuffle(group)
        buckets.setdefault(group[0][:2] if group[0][0] == 'grid' else group[0][:1], []).append(group)
    ranked = []
    for bucket in buckets.values():
        rng.shuffle(bucket)
        ranked.extend(((i + rng.random()) / len(bucket), g) for i, g in enumerate(bucket))
    jobs = []
    for _, group in sorted(ranked):
        for category, mask, a, b, x, y in group:
            seq = block * BLOCK + len(jobs)
            jobs.append(dict(seq=seq, seed=first_seed + seq, category=category, mask=mask,
                             maps=[a + 1, b + 1], castles=[x, y]))
    return jobs


def play(engine, spec, ms, deadline, stop, live, slot):
    args = [spec['seed'], spec['mask'], *spec['maps'], *spec['castles'], ms, deadline]
    start = time.monotonic()
    moves = []
    searches = simulations = micros = 0
    first = result = None
    with subprocess.Popen([engine, *map(str, args)], text=True, stdout=subprocess.PIPE) as child:
        try:
            for line in child.stdout:
                command, *fields = line.split()
                values = list(map(int, fields))
                if command == 'start':
                    first, = values
                elif command == 'step':
                    move, sims, us, turn, score0, score1 = values
                    if us > (ms * 3 + 500) * 1000:
                        raise ValueError(f'Search interrupted ({us} us)')
                    moves.append(move)
                    if sims:
                        searches += 1
                        simulations += sims
                        micros += us
                    scores = [score0, score1][::1 - 2 * first]
                    live[slot] = dict(spec, steps=len(moves), turn=turn, scores=scores, updated=time.time())
                elif command == 'done':
                    winner, *tiles = values
                    if len(tiles) != 18 or turn != 25 or not searches:
                        raise ValueError('Incomplete game summary')
                    result = dict(seq=spec['seq'], seed=spec['seed'], category=spec['category'],
                                  expansions=spec['mask'], first_seat=first, map0=spec['maps'][first],
                                  map1=spec['maps'][1-first], castle0=spec['castles'][first],
                                  castle1=spec['castles'][1-first], score0=score0, score1=score1, winner=winner,
                                  steps=len(moves), history=json.dumps(moves, separators=(',', ':')),
                                  searches=searches, simulations=simulations, search_us=micros,
                                  elapsed_ms=round((time.monotonic()-start)*1000),
                                  tiles=json.dumps(tiles, separators=(',', ':')), completed=time.time())
                else:
                    raise ValueError('Unexpected engine output')
                if stop.is_set() and result is None:
                    return None
            if child.wait() or (result is None and time.time() < deadline - .1):
                raise RuntimeError(f'Engine stopped unexpectedly at step {len(moves)}')
        finally:
            if child.poll() is None:
                child.kill()
    return result


SCHEMA = """
CREATE TABLE IF NOT EXISTS run (
 id INTEGER PRIMARY KEY CHECK(id=1), config TEXT, started REAL, deadline REAL,
 status TEXT, updated REAL, live TEXT);
CREATE TABLE IF NOT EXISTS games (
 seq INTEGER UNIQUE NOT NULL, seed INTEGER PRIMARY KEY, category TEXT NOT NULL,
 expansions INTEGER CHECK(expansions IN (0,3)), first_seat INTEGER CHECK(first_seat IN (0,1)),
 map0 INTEGER, map1 INTEGER, castle0 INTEGER, castle1 INTEGER, score0 INTEGER, score1 INTEGER,
 winner INTEGER, steps INTEGER, history TEXT NOT NULL CHECK(json_array_length(history)=steps),
 searches INTEGER, simulations INTEGER, search_us INTEGER, elapsed_ms INTEGER,
 tiles TEXT CHECK(json_array_length(tiles)=18), completed REAL);
CREATE TABLE IF NOT EXISTS errors (at REAL, seed INTEGER, message TEXT);
"""


def report(db, path, config, boards, live, status, started, deadline):
    now = time.time()
    counts = Counter()
    tiles = [0] * 18
    sites = [Counter() for m in boards]
    coverage = [set(), set()]
    mixed = set()
    for r in db.execute('SELECT seq,category,expansions,first_seat,map0,map1,castle0,castle1,steps,searches,simulations,search_us,tiles,completed FROM games'):
        for k in ('steps', 'searches', 'simulations', 'search_us'):
            counts[k] += r[k]
        counts['games'] += 1
        counts[r['category']] += 1
        counts['expanded'] += r['expansions'] != 0
        counts['recent'] += r['completed'] >= now - 1800
        for i, n in enumerate(json.loads(r['tiles'])):
            tiles[i] += n
        f = r['first_seat']
        a, b = r[f'map{f}'], r[f'map{1-f}']
        x, y = r[f'castle{f}'], r[f'castle{1-f}']
        sites[a-1][x] += 1
        sites[b-1][y] += 1
        if a != b:
            mixed.add((a, b))
        else:
            coverage[bool(r['expansions'])].add((a, x, y))
    rows = [live.get(i) for i in range(config['jobs'])]
    with db:
        db.execute('UPDATE run SET status=?, updated=?, live=?', (status, now, json.dumps(rows)))
    data = dict(config=config, started=started, deadline=deadline, now=now, status=status, live=rows,
                counts=counts, tiles=tiles, sites=sites, boards=boards, grid=list(map(len, coverage)),
                mixed=len(mixed), size=(path/'games.sqlite').stat().st_size,
                errors=db.execute('SELECT COUNT(*) FROM errors').fetchone()[0])
    out = path/'progress.html'
    tmp = out.with_suffix('.tmp')
    tmp.write_text(TEMPLATE.read_text().replace('__DATA__', json.dumps(data, separators=(',', ':'))))
    tmp.replace(out)


def run(args):
    path = args.dir.resolve()
    engine = path/'engine'
    boards = catalog(engine)
    config = dict(schema='ability-selfplay-v1', jobs=args.jobs, ms=args.budget_ms,
                  first_seed=args.first_seed, hours=args.hours, model='B', block=BLOCK,
                  sha256=hashlib.sha256(engine.read_bytes()).hexdigest())
    # Lock the run directory. A restart replays only interrupted games, keeping the deadline.
    lock = os.open(path, os.O_RDONLY)
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    db = sqlite3.connect(path/'games.sqlite', timeout=15)
    db.row_factory = sqlite3.Row
    db.executescript(SCHEMA)
    old = db.execute('SELECT * FROM run').fetchone()
    if old:
        if json.loads(old['config']) != config:
            raise ValueError('Run settings or engine changed')
        started, deadline = old['started'], old['deadline']
    else:
        started = time.time()
        deadline = started + args.hours * 3600
        with db:
            db.execute('INSERT INTO run VALUES (1,?,?,?,"starting",?,"[]")',
                       (json.dumps(config), started, deadline, started))
    done = {r[0] for r in db.execute('SELECT seq FROM games')}
    stop = threading.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.set())
    live, pending, retries = {}, {}, Counter()
    current, jobs = -1, []
    seq = 0
    status = 'running'
    publish = lambda: report(db, path, config, boards, live, status, started, deadline)
    print('Started', time.ctime(started), 'until', time.ctime(deadline), config, flush=True)
    pool = cf.ThreadPoolExecutor(max_workers=args.jobs)

    def submit(slot, item):
        live[slot] = dict(item, turn=1, steps=0, scores=[0, 0], updated=time.time())
        task = pool.submit(play, engine, item, args.budget_ms, deadline, stop, live, slot)
        pending[task] = (slot, item)

    try:
        publish()
        last = time.monotonic()
        while pending or (not stop.is_set() and time.time() < deadline):
            while len(pending) < args.jobs and not stop.is_set() and time.time() < deadline:
                while seq in done:
                    seq += 1
                if current != seq // BLOCK:
                    current = seq // BLOCK
                    jobs = schedule(boards, args.first_seed, current)
                slot = next(i for i in range(args.jobs) if i not in live)
                submit(slot, jobs[seq % BLOCK])
                seq += 1
            if not pending:
                break
            completed, _ = cf.wait(pending, timeout=2, return_when=cf.FIRST_COMPLETED)
            for future in completed:
                slot, item = pending.pop(future)
                live.pop(slot)
                try:
                    row = future.result()
                except Exception as e:
                    retries[item['seed']] += 1
                    with db:
                        db.execute('INSERT INTO errors VALUES (?,?,?)', (time.time(), item['seed'], str(e)))
                    print('Retry', item['seed'], str(e), flush=True)
                    if retries[item['seed']] >= 3:
                        raise
                    if not stop.is_set() and time.time() < deadline:
                        submit(slot, item)
                    continue
                if row:
                    with db:
                        db.execute(f"INSERT INTO games ({','.join(row)}) VALUES ({','.join(':'+k for k in row)})", row)
                    done.add(row['seq'])
                    if len(done) % 50 == 0:
                        print(time.ctime(), len(done), 'verified games', flush=True)
            if time.monotonic() - last >= 5:
                publish()
                last = time.monotonic()
        status = 'paused' if stop.is_set() else 'finished'
    except BaseException:
        status = 'error'
        raise
    finally:
        stop.set()
        pool.shutdown(wait=True)
        live.clear()
        publish()
        db.close()
        os.close(lock)
        print(status, time.ctime(), len(done), 'verified games', flush=True)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--dir', type=Path, required=True)
    ap.add_argument('--jobs', type=int, default=8)
    ap.add_argument('--hours', type=float, default=12)
    ap.add_argument('--budget-ms', type=int, default=1000)
    ap.add_argument('--first-seed', type=int, default=73000001)
    args = ap.parse_args()
    if not (1 <= args.jobs <= 64 and 0 < args.hours <= 720 and 1 <= args.budget_ms <= 30000
            and 0 < args.first_seed < 2**32):
        ap.error('Invalid run parameters')
    run(args)
