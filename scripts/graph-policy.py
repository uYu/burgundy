"""Twin 37-cell estate encoders for an ISMCTS visit policy and final-margin head."""
import argparse
import gzip
import json
import statistics
import subprocess
import time
from pathlib import Path

import numpy as np
import torch
from torch import nn
from torch.nn import functional as F

from entity_policy import DEFAULT_ENTITY_WIDTH, DEFAULT_ENTITY_LAYERS, EntityPolicy, entity_sample, entity_batch
from tile_effects import ACTION_SCALES, PLAN_SCALES, MOBILITY_SCALES, annotate_game, printed_traits


def tile_traits():
    # Printed effect: terrain, trigger, target, amount, affected building/species.
    rows = [[0]*5, [1,1,1,1,0], [2,1,2,1,0], [3,2,3,1,0]]
    for species in range(1,5):
        rows.extend([4,1,4,n,species] for n in (2,3,4))
    for effect, amount in [(5,1),(6,1),(7,1),(8,1),(9,4),(3,2),(10,1),(4,4)]:
        rows.append([5,1,effect,amount,0])
    # Knowledge 1-14 modify placement, income, sales, shipping, buying,
    # livestock, die adjustment and recruiting, respectively.
    for target,amount in [(11,1),(9,1),(3,2),(9,1),(2,2),(8,1),(4,1),
                          (12,2),(13,1),(14,1),(15,1),(16,1),(3,1),(9,4)]:
        rows.append([6,3,target,amount,0])
    rows.append([6,4,17,3,0])
    rows.extend([6,4,18,4,b] for b in (1,8,2,3,4,5,6,7))
    rows.extend([[6,4,19,4,0],[6,4,20,1,0],[6,4,21,2,0]])
    t = torch.tensor(rows)
    return torch.cat([F.one_hot(col) for col in t.T], dim=1).float()


def pack(row, effects=False, entities=False):
    players = row['p']
    maps, cells, stats = [], [], []
    for estate, reserve, public, goods, sold, bonuses in players:
        maps.append(public[0]-1)
        cells.append(estate)
        reserve_counts = np.bincount(reserve, minlength=50)
        stats.extend([public[1]/200,public[2]/8,public[3]/8,public[4]/10,
                      public[5]/6,public[6]/6,*public[7:]])
        stats.extend(np.array(goods+sold+bonuses)/5)
        stats.extend(reserve_counts)
    for depot in row['depots']:
        stats.extend(np.bincount(depot, minlength=50))
    stats.extend(np.array(row['cargo']).ravel()/4)
    stats.extend(np.array(row['global'])/[5,5,6,7,1,1])
    stats.extend(np.array(row['claims'])/2)
    stats.extend(np.array(row['phasegoods'])/5)
    # Equivalent dice or duplicate faces can address different legal indices.
    # Sum their visits and return the first actual legal index for execution.
    indices, actions, visits, first = {}, [], [], []
    for i,a in enumerate(row['actions']):
        key = tuple(a)
        if key not in indices:
            indices[key] = len(actions)
            actions.append(a + row['effects'][i] if effects else a)
            visits.append(0)
            first.append(i)
        if row['visits']:
            visits[indices[key]] += row['visits'][i]
    return (maps, cells, np.asarray(stats, np.float32), np.asarray(actions, np.int16),
            visits, *((entity_sample(row,first),) if entities else ()), first)


def batch(rows, device):
    states, margins = zip(*rows)
    maps, cells, stats, actions, visits = zip(*(state[:5] for state in states))
    length = max(map(len, actions))
    action = np.zeros((len(rows),length,actions[0].shape[1]),np.int64)
    mask = np.zeros((len(rows),length),bool)
    target = np.zeros(mask.shape,np.float32)
    for i,a in enumerate(actions):
        action[i,:len(a)] = a
        mask[i,:len(a)] = True
        target[i,:len(a)] = visits[i]
    tensors = [torch.as_tensor(np.asarray(v),device=device) for v in
            (maps,cells,stats,action,mask,target,np.asarray(margins,np.float32))]
    if len(states[0])==7:
        tensors.append(entity_batch([state[5] for state in states],device))
    return tensors


class EstateLayer(nn.Module):
    def __init__(self, width, graph):
        super().__init__()
        self.graph = graph
        if not graph:
            self.mix = nn.ModuleList([nn.Linear(37,37) for _ in range(2)])
        self.update = nn.Sequential(nn.Linear(3*width,width), nn.GELU(), nn.Linear(width,width))
        self.norm = nn.LayerNorm(width)

    def forward(self, h, adj, region):
        if self.graph:
            # Region-node mean aggregation followed by broadcast to its cells.
            neighbors, group = adj @ h, region @ h
        else:
            neighbors, group = [layer(h.transpose(-2,-1)).transpose(-2,-1) for layer in self.mix]
        return self.norm(h + self.update(torch.cat([h,neighbors,group],dim=-1)))


class Policy(nn.Module):
    def __init__(self, boards, global_size, graph, effects=False, plans=False, entities=False,
                 entity_width=DEFAULT_ENTITY_WIDTH, entity_layers=DEFAULT_ENTITY_LAYERS, mobility=False):
        super().__init__()
        self.effects = effects
        self.plans = plans
        self.entities = entities
        self.mobility = mobility
        scales = ACTION_SCALES + (PLAN_SCALES if plans else ())
        if mobility:
            scales += MOBILITY_SCALES
            self.forecast = nn.Linear(entity_width,16)  # win, three horizons, six count/score pairs
        width = 128
        m = torch.tensor(boards)
        xy = m[:,:,:2]
        delta = xy[:,:,None]-xy[:,None,:]
        distance = torch.cat([delta,delta.sum(-1,keepdim=True)],-1).abs().amax(-1)
        adj = (distance==1).float()
        region = (m[:,:,None,4]==m[:,None,:,4]).float()
        self.register_buffer('adj', adj)
        self.register_buffer('group',region)
        features = torch.cat([xy.float()/3,F.one_hot(m[:,:,2]-1,6),F.one_hot(m[:,:,3],6),
                              region.sum(-1,keepdim=True)/8],-1)
        self.register_buffer('board',features)
        self.register_buffer('traits', printed_traits() if effects else tile_traits())
        if effects:
            self.register_buffer('action_scales', torch.tensor(scales))
        self.tile = nn.Embedding(50,32)
        self.function = nn.Linear(self.traits.shape[1],32)
        self.cell = nn.Linear(32+features.shape[-1]+2,width)
        self.layers = nn.ModuleList([EstateLayer(width,graph) for _ in range(4)])
        self.global_repr = nn.Sequential(nn.Linear(global_size,width),nn.GELU())
        self.context = nn.Sequential(nn.Linear(width*3,width),nn.GELU())
        self.value = nn.Linear(width,1)
        # Action kind, die, cost, depots, good and six-bit cargo selection.
        self.action = nn.Linear(8+7+1+8+7+6+8+64+width+(len(scales) if effects else 0),width)
        self.ranker = nn.Sequential(nn.Linear(width*2,width),nn.GELU(),nn.Linear(width,1))

        if entities:
            self.entity = EntityPolicy(entity_width, entity_layers)

    def encode_state(self,maps,cells,stats):
        faces = self.tile.weight + self.function(self.traits)
        adj, group = self.adj[maps], self.group[maps]
        occupied = (cells!=0).float().unsqueeze(-1)
        frontier = ((adj @ occupied)>0).float()*(1-occupied)
        group = group/group.sum(-1,keepdim=True)
        h = self.cell(torch.cat([faces[cells],self.board[maps],frontier,group@occupied],-1))
        adj = adj/adj.sum(-1,keepdim=True)
        for layer in self.layers:
            h=layer(h,adj,group)
        ctx=self.context(torch.cat([h.mean(-2).flatten(1),self.global_repr(stats)],-1))
        return faces,h,ctx

    def forward(self,maps,cells,stats,a,mask,entity_data=None,return_aux=False):
        faces,h,ctx=self.encode_state(maps,cells,stats)
        kind,cell,tile,die,cost,depot,good,cargo,discard,other=a[:,:,:10].unbind(-1)
        dest=h[torch.arange(len(a),device=a.device)[:,None],0,cell.clamp_min(0)]*(cell>=0).unsqueeze(-1)
        attr=torch.cat([F.one_hot(kind,8),F.one_hot(die,7),cost.unsqueeze(-1)/4,
                        F.one_hot(depot+1,8),F.one_hot(good+1,7),
                        (cargo.unsqueeze(-1)>>torch.arange(6,device=a.device))&1,
                        F.one_hot(other+1,8),faces[tile],faces[discard],dest],-1)
        if self.effects:
            attr=torch.cat([attr,a[:,:,10:]/self.action_scales],-1)
        logits=self.ranker(torch.cat([F.gelu(self.action(attr)),ctx[:,None].expand(-1,a.size(1),-1)],-1)).squeeze(-1)
        aux = None
        if self.entities:
            extra,aux,global_token = self.entity(h,ctx,faces,a,mask,entity_data,return_context=True)
            logits = logits+extra
        outputs = (logits.masked_fill(~mask,-1e8), self.value(ctx).squeeze(-1))
        if self.mobility and return_aux:
            return *outputs,aux,self.forecast(global_token)
        return (*outputs,aux) if return_aux else outputs


def forecast_targets(game, result):
    # Snapshots are relative to the acting seat. Capture the next round's
    # first decision for that player, and both scores at each round boundary.
    starts, opportunity = {26:result['scores']}, {}
    def number(row):
        phase, turn = row['global'][:2]
        return (phase-1)*5 + turn
    for row in game:
        n, seat = number(row), row['seat']
        if n not in starts:
            starts[n] = [row['p'][seat ^ i][2][1] for i in (0,1)]
        if (n,seat) not in opportunity:
            # Recover the pre-action table from the first legal action.
            features = np.asarray(row['effects'][0][-160:])
            before = (features[:80]-features[80:])[:72].reshape(6,12)
            opportunity[n,seat] = np.stack((before[:,3:6].sum(1)/12, before[:,9]/25),-1).ravel()
    for row in game:
        n, seat = number(row), row['seat']
        targets = np.full(17, np.nan, np.float32)
        score = row['p'][0][2][1]
        targets[0] = (result['scores'][seat]-result['scores'][1-seat])/30
        targets[1] = result['winner']==seat
        for i,horizon in enumerate((1,3,5)):
            if n+horizon in starts:
                targets[2+i] = (starts[n+horizon][seat]-score)/30
        if (n+1,seat) in opportunity:
            targets[5:] = opportunity[n+1,seat]
        yield targets


def read_games(files, engine, effects, plans=False, entities=False, mobility=False):
    rows=[]
    for path in files:
        with gzip.open(path,'rt') as f:
            game=[json.loads(line) for line in f]
        result=game.pop()
        scores=result['scores']
        if effects:
            annotate_game(engine, game, plans, entities, mobility)
        labels=forecast_targets(game,result) if mobility else [None]*len(game)
        for r,label in zip(game,labels,strict=True):
            obs=pack(r, effects, entities)
            if len(obs[3])>1 and sum(obs[4]):
                seat=r['seat']
                rows.append((obs,label if mobility else (scores[seat]-scores[1-seat])/30))
    return rows


def epoch(net,rows,device,order,optimizer=None,transition_weight=.5):
    net.train(optimizer is not None)
    totals=np.zeros(10 if net.mobility else 4 if net.entities else 3)
    for i in range(0,len(order),64):
        ids=order[i:i+64]
        maps,cells,stats,a,mask,target,margin,*extra=batch([rows[j] for j in ids],device)
        logits,val,aux,*forecast=net(maps,cells,stats,a,mask,*extra,return_aux=True)
        dist=target/target.sum(-1,keepdim=True)
        loss=-(dist*logits.log_softmax(-1)).sum(-1).mean()
        auxiliary=0
        if net.mobility:
            labels=margin[:,1:]
            margin=margin[:,0]
            pred=forecast[0]
            win=F.binary_cross_entropy_with_logits(pred[:,0],labels[:,0])
            valid=torch.isfinite(labels)
            errors=F.smooth_l1_loss(pred,labels.nan_to_num(),reduction='none')*valid
            def mean_loss(part):
                return errors[:,part].sum()/valid[:,part].sum().clamp_min(1)
            gains=[mean_loss(j) for j in (1,2,3)]
            mobility_loss=mean_loss(slice(4,None))
            # The archive contains teacher visits, not counterfactual returns.
            # Rank clearly separated, visited alternatives below the teacher's best.
            best,leader=target.max(-1,keepdim=True)
            weaker=(target>0) & (2*target<=best)
            rank=(F.softplus(logits-logits.gather(1,leader))*weaker).sum()/weaker.sum().clamp_min(1)
            auxiliary=.1*win+.3*sum(gains)/3+.5*mobility_loss+.1*rank
            totals[4:]+=torch.stack([win,*gains,mobility_loss,rank]).detach().cpu().numpy()*len(ids)
        if optimizer:
            optimizer.zero_grad()
            objective = loss+.15*F.smooth_l1_loss(val,margin)+auxiliary
            if aux is not None: objective = objective + transition_weight*aux
            objective.backward()
            nn.utils.clip_grad_norm_(net.parameters(),2)
            optimizer.step()
        hit=target.gather(1,logits.argmax(-1,keepdim=True))==target.amax(-1,keepdim=True)
        totals[:3]+=np.asarray([loss.item(),hit.float().mean().item(),(val-margin).abs().mean().item()*30])*len(ids)
        if aux is not None: totals[3]+=aux.item()*len(ids)
    return (totals/len(order)).tolist()


def train(args):
    files=sorted(args.data.glob('*.jsonl.gz'))
    if len(files)<=args.validation_games or args.validation_games<1:
        raise ValueError('Need separate training and validation games')
    split=len(files)-args.validation_games
    effects = args.features != 'legacy'
    entities = args.features == 'entities'
    plans = args.features in ('plans','entities')
    train_data,valid=[read_games(part,args.engine,effects,plans,entities) for part in (files[:split],files[split:])]
    boards=json.loads(subprocess.check_output([args.engine,'maps']))
    args.out.mkdir(parents=True,exist_ok=True)
    for name in args.models:
        torch.manual_seed(373)
        rng=np.random.default_rng(373)
        size=len(train_data[0][0][2])
        net=Policy(boards,size,name=='gnn',effects,plans,entities,
                   args.entity_width,args.entity_layers).to(args.device)
        optimizer=torch.optim.AdamW(net.parameters(), lr=.0005)
        best=float('inf')
        for n in range(args.epochs):
            training=epoch(net,train_data,args.device,rng.permutation(len(train_data)),optimizer,args.transition_weight)
            with torch.no_grad():
                val=epoch(net,valid,args.device,np.arange(len(valid)))
            report=dict(model=name,features=args.features,epoch=n+1,train_games=split,val_games=len(files)-split,
                        train_states=len(train_data),validation_states=len(valid),
                        params=sum(p.numel() for p in net.parameters()),train=training,validation=val)
            if entities:
                report.update(transition_weight=args.transition_weight, entity_width=args.entity_width,
                              entity_layers=args.entity_layers)
            print(json.dumps(report),flush=True)
            if val[0]<best:
                best=val[0]
                torch.save(dict(weights=net.state_dict(),size=size,boards=boards,report=report),args.out/(name+'.pt'))


def load_net(path):
    d=torch.load(path,map_location='cpu',weights_only=True)
    features=d['report'].get('features','legacy')
    net=Policy(d['boards'],d['size'],d['report']['model']=='gnn',
               features!='legacy', features in ('plans','entities','mobility'), features in ('entities','mobility'),
               d['report'].get('entity_width',48), d['report'].get('entity_layers',1), features=='mobility')
    net.load_state_dict(d['weights'])
    return net.eval()


@torch.inference_mode()
def play(net,engine,seed,seat,opponent=None,round_scores=False):
    cmd = [engine,str(seed),str(seat if opponent is None else -2),'100']
    effect_seats = (int(net.effects) << seat) | (int(bool(opponent and opponent.effects)) << (1-seat))
    effect_seats |= (int(net.plans) << (seat+2)) | (int(bool(opponent and opponent.plans)) << (3-seat))
    effect_seats |= (int(net.entities) << (seat+4)) | (int(bool(opponent and opponent.entities)) << (5-seat))
    effect_seats |= (int(net.mobility) << (seat+9)) | (int(bool(opponent and opponent.mobility)) << (10-seat))
    if round_scores: effect_seats |= 64
    if effect_seats:
        cmd.append(str(effect_seats))
    with subprocess.Popen(cmd,stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE,text=True,bufsize=1) as p:
        elapsed=[]
        try:
            for line in p.stdout:
                row=json.loads(line)
                if 'winner' in row:
                    if p.wait()!=0: raise RuntimeError('engine failed')
                    result=dict(seed=seed,seat=seat,scores=[row['scores'][seat],row['scores'][1-seat]],
                                won=int(row['winner']==seat),decision_ms=elapsed)
                    if round_scores:
                        rounds=[[r[seat],r[1-seat]] for r in row['round_scores']]
                        if len(rounds)!=25 or rounds[-1]!=result['scores']:
                            raise ValueError('Round scores disagree with final settlement')
                        result['round_scores']=rounds
                    return result
                start=time.perf_counter()
                policy = net if row['seat']==seat else opponent
                obs=pack(row, policy.effects, policy.entities)
                tensors=batch([(obs,0)],'cpu')
                logits,_=policy(*tensors[:5],*tensors[7:])
                k=obs[-1][int(logits.argmax())]
                if row['seat']==seat:
                    elapsed.append((time.perf_counter()-start)*1000)
                print(k,file=p.stdin,flush=True)
            raise RuntimeError('game ended before scoring')
        finally:
            if p.poll() is None: p.kill()


def arena(args):
    from concurrent.futures import ThreadPoolExecutor
    if args.games<2 or args.games%2: raise ValueError('arena requires paired games')
    opponent = load_net(args.opponent or args.out/'mlp.pt') if args.mode=='duel' else None
    for name in (('gnn',) if opponent else args.models):
        net=load_net(args.out/(name+'.pt'))
        with ThreadPoolExecutor(args.jobs) as pool:
            results=list(pool.map(lambda i:play(net,args.engine,args.seed+i//2,i%2,opponent),range(args.games)))
        (args.out/(name+'-'+args.mode+'.json')).write_text(json.dumps(results))
        print(name,'wins',sum(g['won'] for g in results),'/',len(results),'scores',
              [statistics.mean(g['scores'][i] for g in results) for i in range(2)],
              'mean decision ms',statistics.mean(t for g in results for t in g['decision_ms']),flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=('train','arena','duel'))
    p.add_argument('--engine',required=True,type=Path)
    p.add_argument('--out',required=True,type=Path)
    p.add_argument('--data',type=Path)
    p.add_argument('--features',choices=('legacy','effects','plans','entities'),default='legacy')
    p.add_argument('--models',nargs='+',choices=('mlp','gnn'),default=['gnn','mlp'])
    p.add_argument('--opponent',type=Path,help='checkpoint for the other seat in duel mode')
    p.add_argument('--device',default='cpu')
    p.add_argument('--entity-width',type=int,default=DEFAULT_ENTITY_WIDTH)
    p.add_argument('--entity-layers',type=int,default=DEFAULT_ENTITY_LAYERS)
    p.add_argument('--transition-weight',type=float,default=.5,help='public transition loss weight for entities')
    p.add_argument('--validation-games',type=int,default=24)
    p.add_argument('--epochs',type=int,default=8)
    p.add_argument('--games',type=int,default=32)
    p.add_argument('--jobs',type=int,default=4)
    p.add_argument('--seed',type=int,default=15201000)
    args=p.parse_args()
    args.engine=str(args.engine.resolve())
    torch.set_num_threads(1)
    if args.mode=='train': train(args)
    else: arena(args)
