"""Read the compressed public observations and CatBoost root targets, one game at a time."""
from contextlib import closing
import json
import math
from pathlib import Path
import sqlite3
import zlib

SCHEMA = 'catboost-root-json-zlib-v1'
ACTION_FIELDS = ('kind', 'die', 'depot', 'tile', 'cell', 'discard', 'good', 'mask', 'depot2', 'workers')


def validate(row, roots):
    """Check the entire game before committing it, and again when reading."""
    moves, simulations, times = (json.loads(row[k]) for k in ('history', 'step_sims', 'step_us'))
    if not (len(roots) == len(moves) == len(simulations) == len(times) == row['steps']
            and sum(simulations) == row['simulations'] and sum(bool(n) for n in simulations) == row['searches']
            and sum(us for us, n in zip(times, simulations) if n) == row['search_us']):
        raise ValueError('Root data and replay lengths or search counts disagree')
    groups = candidates = 0
    for step, (r, move, sims) in enumerate(zip(roots, moves, simulations)):
        state, actions = r['inputs']['state'], r['inputs']['actions']
        edges, reps = r['edges'], r['representatives']
        if (state['active'] not in (0, 1) or (step == 0 and state['active'] != row['first_seat'])
                or state['expansions'] != row['expansions']
                or [p['map'] for p in state['players']] != [row['map0'], row['map1']]
                or not 0 <= move < len(actions) or move != r['choice']
                or any(len(a) != len(ACTION_FIELDS) for a in actions)):
            raise ValueError(f'Wrong root state or choice at step {step}')
        ids = {e[0] for e in edges}
        if (len(ids) != len(edges) or any(not 0 <= i < len(actions) or n < 0 or not math.isfinite(total)
                or (not n and total != 0) for i, n, total in edges)
                or (edges and (len(reps) != len(actions) or any(reps[i] != i for i in ids)
                               or not set(reps) <= ids | {-1})) or (not edges and reps)):
            raise ValueError(f'Bad root representatives at step {step}')
        if (sum(n for _, n, _ in edges) + 2*r['pairs'] != sims
                or not 0 <= r['gained'] + r['lost'] <= r['pairs'] or r['challenger'] not in ids | {-1}):
            raise ValueError(f'Bad visit or paired review counts at step {step}')
        if r['source'] == 'search':
            if len(edges) < 2 or not sims or max(edges, key=lambda e: (e[1], e[2]))[0] != r['uct']:
                raise ValueError(f'Inconsistent UCT leader at step {step}')
            visited = sum(n > 0 for _, n, _ in edges)
            if visited >= 2:
                groups += 1
                candidates += visited
        elif (sims or r['uct'] != -1 or not (
                (r['source'] == 'forced' and len(actions) == 1 and not edges)
                or (r['source'] == 'single' and len(edges) == 1 and move in ids)
                or (r['source'] == 'solved' and not edges and state['phase'] == state['round'] == 5))):
            raise ValueError(f'Invalid non-search choice at step {step}')
    return groups, candidates


def encode(row, lines):
    raw = ('[' + ','.join(lines) + ']').encode()
    groups, candidates = validate(row, json.loads(raw))
    row.update(rank_groups=groups, rank_candidates=candidates, root_data=zlib.compress(raw))


def read_roots(database, budget_ms=None):
    """Yield (seed, budget_ms, zero-based step, root). Only root['inputs'] is pre-search data."""
    with closing(sqlite3.connect(Path(database).resolve().as_uri() + '?mode=ro', uri=True)) as db:
        db.row_factory = sqlite3.Row
        config = json.loads(db.execute('SELECT config FROM run WHERE id=1').fetchone()[0])
        if config.get('root_schema') != SCHEMA:
            raise ValueError('Missing or incompatible root targets')
        # Short transactions allow the collector to commit concurrently with training.
        seeds = db.execute('SELECT seed FROM games WHERE ? IS NULL OR budget_ms=? ORDER BY seq',
                           (budget_ms, budget_ms)).fetchall()
        for seed, in seeds:
            row = db.execute('SELECT * FROM games WHERE seed=?', (seed,)).fetchone()
            roots = json.loads(zlib.decompress(row['root_data']))
            if validate(row, roots) != (row['rank_groups'], row['rank_candidates']):
                raise ValueError(f'Root data counters disagree for seed {seed}')
            for step, root in enumerate(roots):
                yield seed, row['budget_ms'], step, root


def ranking_groups(database, budget_ms=None):
    """One group per decision. Exclude aliases, unvisited moves and forced/solved choices."""
    for seed, ms, step, r in read_roots(database, budget_ms):
        edges = [(i, n, total) for i, n, total in r['edges'] if n]
        if len(edges) < 2:
            continue
        visits = sum(e[1] for e in edges)
        # Present in legal order. Search order and actual choice are labels, never features.
        yield dict(seed=seed, step=step, budget_ms=ms, inputs=r['inputs'], choice=r['choice'],
                   uct=r['uct'], representatives=r['representatives'],
                   targets=[dict(index=i, visits=n, fraction=n/visits, mean=total/n)
                            for i, n, total in sorted(edges)])
