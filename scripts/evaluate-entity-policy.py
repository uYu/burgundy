"""Paired held-out diagnostics for the plans, entity and no-transition checkpoints."""
import argparse
import gzip
import json
import runpy
from pathlib import Path

import numpy as np
import torch

from entity_policy import TARGET_SCALES
from tile_effects import annotate_game


def has_reward_choice(row, face):
    for move, paths in zip(row['actions'], row['branches']):
        if move[2] != face:
            continue
        by_site = {}
        for site, follow, reward, _, good, _, landing, flags, *_ in paths:
            if follow == 8 or flags & 2:
                continue
            by_site.setdefault(site,set()).add((reward, good, landing))
        if any(len(choices)>1 for choices in by_site.values()):
            return True
    return False


@torch.inference_mode()
def evaluate(args):
    api = runpy.run_path(str(Path(__file__).with_name('graph-policy.py')))
    nets = [api['load_net'](p) for p in args.models]
    totals = {}
    def count(group, correct):
        totals[group] = totals.get(group,np.zeros(len(nets)+1,dtype=int)) + [1,*correct]

    files=sorted(args.data.glob('*.jsonl.gz'))[-args.validation_games:]
    if len(files)!=args.validation_games: raise ValueError('Missing held-out games')
    prediction_errors = np.zeros((len(nets),len(TARGET_SCALES)))
    nonzero = np.zeros(len(TARGET_SCALES))
    for file in files:
        with gzip.open(file,'rt') as stream: rows=[json.loads(line) for line in stream][:-1]
        annotate_game(str(args.engine.resolve()),rows,True,True)
        positions=[]
        for row in rows:
            state=api['pack'](row,True,True)
            if len(state[3])>1 and sum(state[4]): positions.append((state,row))
        for start in range(0,len(positions),32):
            group=positions[start:start+32]
            data=api['batch']([(s,0) for s,_ in group],'cpu')
            outputs=[]
            labels=data[7][2]
            changed=labels!=0
            nonzero+=changed.sum(0).numpy()
            for j,net in enumerate(nets):
                if net.entities:
                    predictions=[]
                    def capture(module, inputs, output): predictions.append(output)
                    hook=net.entity.transition.register_forward_hook(capture)
                    try: logits,_=net(*data[:5],data[7])
                    finally: hook.remove()
                    error=(predictions[0]*net.entity.scales-labels).abs()
                    prediction_errors[j]+=(error*changed).sum(0).numpy()
                else:
                    logits,_=net(*data[:5])
                outputs.append(logits.numpy())
            for i,(obs,row) in enumerate(group):
                actions=obs[3]; visits=np.asarray(obs[4])
                scores=[out[i,:len(visits)] for out in outputs]
                hits=[int(visits[s.argmax()]==visits.max()) for s in scores]
                count('all',hits)
                if row['global'][0]==1: count('phase_one',hits)
                for face,effect,name in [(18,4,'church'),(22,6,'city_hall')]:
                    if has_reward_choice(row,face): count(name+'_available_with_multiple_rewards',hits)
                    options={(a[2],a[1]) for a in actions if a[0] in (0,1)}
                    if row['global'][3]==effect and len(options)>1: count(name+'_resolving',hits)
                for lo,hi,name in [(16,23,'building_faces'),(24,49,'knowledge_faces')]:
                    select=(actions[:,0]==0)&(actions[:,2]>=lo)&(actions[:,2]<=hi)
                    ids=np.flatnonzero(select)
                    faces=actions[ids,2]
                    target={f:visits[ids[faces==f]].sum() for f in set(faces)}
                    if len(target)<2 or len(set(target.values()))==1: continue
                    count(name,[int(target[faces[s[ids].argmax()]]==max(target.values())) for s in scores])
    return dict(models=[str(p) for p in args.models],games=len(files),first_seed=files[0].name,
                last_seed=files[-1].name,counts_and_hits={k:v.tolist() for k,v in totals.items()},
                changed_target_count=nonzero.astype(int).tolist(),
                changed_target_mae=[(v/nonzero.clip(1)).tolist() if n.entities else None
                                    for v,n in zip(prediction_errors,nets)])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--engine',required=True,type=Path)
    p.add_argument('--models',nargs='+',required=True,type=Path)
    p.add_argument('--data',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--validation-games',type=int,default=24)
    torch.set_num_threads(1)
    args=p.parse_args()
    result=evaluate(args)
    args.out.write_text(json.dumps(result,indent=2)+'\n')
    print(result['counts_and_hits'])
