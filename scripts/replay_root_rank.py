"""Check a frozen ranker against played actions from a completed seat-swapped arena."""
from argparse import ArgumentParser
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import subprocess
import zlib

from catboost import CatBoostRanker
import numpy as np

from evaluate_root_rank import ranks
from root_rank_data import compile_reader, digest
from train_root_rank import offsets


def games(folder, reserved):
    with closing(sqlite3.connect((folder/'match.sqlite').resolve().as_uri()+'?mode=ro', uri=True)) as db:
        status, config = db.execute('select status,config from run').fetchone()
        config = json.loads(config)
        if (status != 'finished' or config['engine'] != digest(folder/'arena') or
                config['models'] != ['sharedfast-143','layout-143'] or config['threads'] != [4,1]):
            raise ValueError('Expected completed shared-tree versus original CatBoost duel')
        data = db.execute('select record,moves from games order by game').fetchall()
    if len(data) != 72:
        raise ValueError('Incomplete schedule')
    expected, lines = [], []
    for i, (record, blob) in enumerate(data):
        g = json.loads(record)
        if g['seed'] in reserved:
            raise ValueError('Duel opening overlaps the training corpus')
        tokens = [g['seed'], *g['maps'], *g['castles'], g['mask'], g['steps'], *g['scores'][::1-2*g['seat']]]
        for j,s in enumerate(json.loads(zlib.decompress(blob))):
            shared = sum(s[11:]) > 0
            if shared and (s[1] != g['seat'] or sum(s[11:]) != s[2]):
                raise ValueError('Shared-search counters disagree')
            if s[2]:
                expected.append((i,j,s[1],s[1]^g['seat'],int(shared)))
            tokens.extend([2 if shared else int(s[2]>0), s[0]])
        lines.append(' '.join(map(str,tokens)))
    return '\n'.join(lines)+'\n', np.asarray(expected)


def run(folder, match, out):
    meta = json.loads((folder/'model.json').read_text())
    reserved = {s for seedlist in json.loads((folder/'labels.json').read_text())['seeds'].values()
                for s in seedlist}
    if meta['sha256'] != digest(folder/'policy.cbm') or meta['data'] != digest(folder/'verified.json'):
        raise ValueError('Changed ranker or data manifest')
    inputs, expected = games(match, reserved)
    out.mkdir(parents=True, exist_ok=True)
    engine = compile_reader(out)
    subprocess.run([engine,out,'--duel'],input=inputs,text=True,check=True)
    cols = (out/'fields.txt').read_text().split()
    if cols != meta['features']:
        raise ValueError('Feature mismatch')
    played = np.loadtxt(out/'played.txt',dtype=np.int32)
    np.testing.assert_array_equal(played[:,:3], expected[:,:3])
    group, legal, prior = np.fromfile(out/'ids.bin',np.int32).reshape(-1,3).T
    size = np.bincount(group)
    np.testing.assert_array_equal(np.repeat(np.arange(len(played)),size), group)
    selected = legal == played[group,3]
    np.testing.assert_array_equal(np.add.reduceat(selected,offsets(size)[:-1]),1)
    x = np.fromfile(out/'features.bin',np.float32).reshape(-1,len(cols))
    model = CatBoostRanker().load_model(str(folder/'policy.cbm'))
    scores = model.predict(x,thread_count=1)
    original = prior[selected]+1
    predicted = ranks(size,scores,prior)[selected]
    result = {}
    for name, mask in [('new',expected[:,3]==0), ('shared_only',expected[:,4]==1), ('old',expected[:,3]==1)]:
        for suffix, keep in [('',mask),('_over4',mask & (size>4))]:
            part = dict(games=len(np.unique(expected[keep,0])), decisions=int(keep.sum()))
            for method, order in [('original', original), ('ranker',predicted)]:
                part[method] = {f'top{k}':float((order[keep]<=k).mean()) for k in (1,2,4,8)}
            result[name+suffix] = part
    (out/'agreement.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,ensure_ascii=False))


if __name__ == '__main__':
    p = ArgumentParser(description=__doc__)
    p.add_argument('folder', type=Path)
    p.add_argument('match', type=Path)
    p.add_argument('output', type=Path)
    a = p.parse_args()
    run(a.folder.resolve(),a.match.resolve(),a.output.resolve())
