"""Measure tree decisions on identical replay positions in rotated order."""
import argparse
import concurrent.futures as cf
from contextlib import closing
import csv
import json
from pathlib import Path
import sqlite3
import statistics
import subprocess
import zlib


def tune(width, exploration, draws, interval):
    return ['--duel-width-pct', str(width), '--duel-exploration-pct', str(exploration),
            '--duel-reveal-min', str(draws), '--duel-fresh-every', str(interval)]


PROFILES = {'base': [], 'six': ['--duel-horizon', 'six'],
            'focused': tune(60, 80, 4, 6), 'tight': tune(50, 65, 3, 8),
            'turns': ['--duel-future-turns'],
            'combined': ['--duel-future-turns', *tune(60, 80, 4, 6)]}
DEFAULT_PROFILES = list(PROFILES)
PROFILES['layered'] = ['--duel-layered']
for profile in ['combined', 'layered']:
    PROFILES[profile+'6'] = [*PROFILES[profile], '--duel-horizon', 'six']


def positions(path):
    # One game per seat and opening. The first 20 rounds always have a third round ahead.
    with closing(sqlite3.connect(path.resolve().as_uri() + '?mode=ro', uri=True)) as db:
        rows = db.execute('SELECT record,moves FROM games ORDER BY game').fetchall()
    for raw, data in rows:
        g = json.loads(raw)
        moves = json.loads(zlib.decompress(data))
        pair = (g['game'] - 1)//2
        rnd = 1 + (pair * 7) % 20
        side = (g['game'] - 1) % 2
        start = next(i for i, m in enumerate(moves) if m[4] == rnd)
        first = moves[start][1]
        # Skip forced moves, including duplicate legal actions merged at the root.
        step = next((i for i, m in enumerate(moves)
                     if m[4] == rnd and m[1] == (first ^ side) and m[2]), None)
        if step is None:
            continue
        prefix = [m[0] for m in moves[:step]]
        line = [2, g['seed'], 1, 2, step, *prefix, 2, g['mask'], *g['maps'], *g['castles']]
        yield dict(game=g['game'], seed=g['seed'], second=side, rnd=rnd, step=step), ' '.join(map(str,line))


def measure(job):
    args, position, line, name = job
    budget = ['--fixed-simulations', str(args.simulations)] if args.simulations else ['--budget-ms', str(args.ms)]
    command = [args.engine, '--duel-search', 'catboost', '--search-stats', *budget, *PROFILES[name]]
    s = json.loads(subprocess.check_output(command, input=line+'\n', text=True))
    stats = s['searchStats']
    n = stats['simulations']
    if (s['phase']-1)*5+s['round'] != position['rnd'] or not n or (args.simulations and n != args.simulations):
        raise ValueError((name, position, stats))
    counts = stats['nextRoundTurnDepthCounts']
    if (not stats['nextRoundCompared'] <= sum(counts[2:]) <= n or sum(counts) != n
            or not stats['thirdRoundCompared'] <= sum(counts[4:]) <= stats['thirdRoundPaths']
            or not stats['fourthRoundPaths'] <= sum(counts[4:])
            or not stats['fourthRoundCompared'] <= sum(counts[6:]) <= stats['fourthRoundPaths']
            or not stats['sixthRoundPaths'] <= sum(counts[8:]) <= stats['fifthRoundPaths'] <= sum(counts[6:])
            or not 0 < stats['rootVisited'] <= stats['rootMoves']):
        raise ValueError('Inconsistent tree depth accounting')
    return dict(**position, profile=name, choice=s['choice'], **stats)


def export_csv(path, rows):
    with path.open('w', encoding='utf-8-sig', newline='') as f:
        w = csv.writer(f, lineterminator='\n')
        w.writerow('开局种子 盘号 轮次 顺位 已走步数 搜索配置 动作索引 耗时微秒 模拟数 根候选 已访问根候选 '
                   '平均树内动作 平均分支决策 第二轮完整% 第二轮双方比较% 进入第三轮% 第三轮完整% 第三轮双方比较% 进入第四轮% '
                   '第四轮完整% 第四轮双方比较% 进入第五轮% 进入第六轮%'.split())
        for r in rows:
            n = r['simulations']
            turns = r['nextRoundTurnDepthCounts']
            counts = [sum(turns[2:]), r['nextRoundCompared'], r['thirdRoundPaths'],
                      sum(turns[4:]), r['thirdRoundCompared'], r['fourthRoundPaths'],
                      sum(turns[6:]), r['fourthRoundCompared'], r['fifthRoundPaths'], r['sixthRoundPaths']]
            w.writerow([r['seed'], r['game'], r['rnd'], '后手' if r['second'] else '先手', r['step'],
                        r['profile'], r['choice'], r['elapsedUs'], n, r['rootMoves'], r['rootVisited'],
                        round(r['treeActions']/n, 5), round(r['branchingDecisions']/n, 5),
                        *(round(100*c/n, 5) for c in counts)])


def summarize(rows):
    for name in dict.fromkeys(r['profile'] for r in rows):
        selected = [r for r in rows if r['profile'] == name]
        def mean(f):
            return round(statistics.mean(map(f, selected)), 4)
        def pct(f):
            return mean(lambda r: 100*f(r)/r['simulations'])
        print(name, dict(positions=len(selected), sims=mean(lambda r:r['simulations']),
                         ms=mean(lambda r:r['elapsedUs']/1000),
                         decisions=mean(lambda r:r['branchingDecisions']/r['simulations']),
                         actions=mean(lambda r:r['treeActions']/r['simulations']),
                         complete=pct(lambda r:sum(r['nextRoundTurnDepthCounts'][2:])),
                         compared=pct(lambda r:r['nextRoundCompared']),
                         third=pct(lambda r:r['thirdRoundPaths']),
                         completeThird=pct(lambda r:sum(r['nextRoundTurnDepthCounts'][4:])),
                         comparedThird=pct(lambda r:r['thirdRoundCompared']),
                         fourth=pct(lambda r:r['fourthRoundPaths']),
                         completeFourth=pct(lambda r:sum(r['nextRoundTurnDepthCounts'][6:])),
                         comparedFourth=pct(lambda r:r['fourthRoundCompared']),
                         fifth=pct(lambda r:r['fifthRoundPaths']),
                         sixth=pct(lambda r:r['sixthRoundPaths']),
                         replay=pct(lambda r:r['firstReplays']),
                         visited=sum(r['rootVisited'] for r in selected),
                         offered=sum(r['rootMoves'] for r in selected)), flush=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('database', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--csv', type=Path)
    p.add_argument('--engine', type=Path, default=Path('build/burgundy'))
    p.add_argument('--profiles', nargs='+', choices=PROFILES, default=DEFAULT_PROFILES)
    p.add_argument('--jobs', type=int, default=8)
    budget = p.add_mutually_exclusive_group()
    budget.add_argument('--ms', type=int, default=2000)
    budget.add_argument('--simulations', type=int)
    args = p.parse_args()
    if args.jobs < 1 or not 1 <= args.ms <= 30000 or (args.simulations is not None and args.simulations < 1):
        p.error('Invalid search budget or job count')
    tasks = []
    for i, (pos, line) in enumerate(positions(args.database)):
        k = i % len(args.profiles)
        tasks.extend((args, pos, line, name) for name in args.profiles[k:]+args.profiles[:k])
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(measure, tasks))
    if not rows:
        raise ValueError('No searchable positions found')
    if args.csv:
        export_csv(args.csv, rows)
    args.output.write_text(json.dumps(dict(ms=None if args.simulations else args.ms,
                                           simulations=args.simulations, rows=rows))+'\n')
    summarize(rows)
