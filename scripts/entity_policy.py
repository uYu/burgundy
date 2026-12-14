"""Action-conditioned public object encoder and branch transition predictor."""
import numpy as np
import torch
from torch import nn
from torch.nn import functional as F

# Each board has 37 cells. Token 0 is global, followed by both boards, then inventory.
FIRST_INVENTORY = 75
TARGET_SCALES = (15, 4, 2, 4, 8, 2, 5)


def entity_sample(row, first):
    piles = [row['p'][0][1], row['p'][1][1], *row['depots']]
    inventory = []
    lookup = {}
    for zone, pile in enumerate(piles):
        for face in pile:
            lookup[(zone, face)] = FIRST_INVENTORY + len(inventory)
            inventory.append((face, zone))
    records = []
    for action_index, original_index in enumerate(first):
        move = row['actions'][original_index]
        kind, _, face, _, _, depot = move[:6]
        source = lookup.get((0 if kind == 1 else depot+2, face), 0)
        for branch in row['branches'][original_index]:
            _, follow, reward, reward_depot = branch[:4]
            reward_token = lookup.get((0 if follow == 1 else reward_depot+2, reward), 0)
            records.append((action_index, source, reward_token, *branch))
    return np.asarray(inventory,np.int16).reshape(-1,2), np.asarray(records,np.int16)


def entity_batch(samples, device):
    width = max(len(inventory) for inventory, _ in samples)
    inventory = np.zeros((len(samples),width,2),np.int64)
    records = []
    for i,(objects,paths) in enumerate(samples):
        inventory[i,:len(objects)]=objects
        records.append(np.pad(paths,((0,0),(1,0)),constant_values=i))
    paths = np.concatenate(records)
    # Offline columns after index 11 are supervision only. Arena records stop at 11.
    addresses = torch.as_tensor(paths[:,:12].astype(np.int64),device=device)
    targets = torch.as_tensor(paths[:,12:].astype(np.float32),device=device) if paths.shape[1]>12 else None
    return torch.as_tensor(inventory,device=device), addresses, targets


DEFAULT_ENTITY_WIDTH = 256
DEFAULT_ENTITY_LAYERS = 3


class EntityPolicy(nn.Module):
    def __init__(self, width=DEFAULT_ENTITY_WIDTH, layers=DEFAULT_ENTITY_LAYERS):
        super().__init__()
        if layers < 1 or width < 4 or width % 4:
            raise ValueError('Entity encoder requires positive depth and width divisible by four')
        self.board = nn.Linear(128,width)
        self.global_state = nn.Linear(128,width)
        self.inventory = nn.Linear(32,width)
        self.zone = nn.Embedding(11,width)
        def encoder_layer():
            return nn.TransformerEncoderLayer(width,4,2*width,dropout=0,
                                              activation='gelu',batch_first=True)
        # Retain the first layer's checkpoint key for the original 1 x 48 model.
        self.encoder = encoder_layer()
        self.additional_layers = nn.ModuleList(encoder_layer() for _ in range(layers-1))
        # Global state, source object, building site, reward object, reward site,
        # source/reward/discarded faces, root/follow-up types, good, die, cost and path flags.
        self.branch = nn.Sequential(nn.Linear(5*width+4*32+8+9+7+7+1+4,width),
                                    nn.GELU(),nn.Linear(width,width),nn.LayerNorm(width))
        self.transition = nn.Linear(width,len(TARGET_SCALES))
        self.register_buffer('scales',torch.tensor(TARGET_SCALES))
        self.attention = nn.Linear(width+len(TARGET_SCALES),1)
        self.utility = nn.Sequential(nn.Linear(width+len(TARGET_SCALES),width),nn.GELU(),nn.Linear(width,1))

    def forward(self, h, ctx, faces, actions, mask, data, return_context=False):
        inventory, paths, targets = data
        seat = self.zone.weight[:2][None,:,None,:]
        board = (self.board(h)+seat).flatten(1,2)
        objects = self.inventory(faces[inventory[:,:,0]]) + self.zone(inventory[:,:,1]+2)
        tokens = torch.cat([self.global_state(ctx)[:,None],board,objects],dim=1)
        padding = F.pad(inventory[:,:,0]==0,(FIRST_INVENTORY,0),value=False)
        tokens = self.encoder(tokens,src_key_padding_mask=padding)
        for layer in self.additional_layers:
            tokens = layer(tokens,src_key_padding_mask=padding)
        b,a,source,target,site,follow,reward,_depot,good,discard,landing,flags = paths.T
        root = actions[b,a,:10]
        # Index 0 supplies global context when a site or object is absent.
        x = torch.cat([tokens[b,0],tokens[b,source],tokens[b,site+1],tokens[b,target],tokens[b,landing+1],
                       faces[root[:,2]],faces[reward],faces[discard],faces[root[:,8]],
                       F.one_hot(root[:,0],8),F.one_hot(follow,9),F.one_hot(good+1,7),
                       F.one_hot(root[:,3],7),root[:,4,None]/4,F.one_hot(flags,4)],dim=-1)
        embedding = self.branch(x)
        prediction = self.transition(embedding)
        option = torch.cat([embedding,prediction],-1)
        owner = b*actions.size(1)+a
        weights = self.attention(option).flatten()
        zeros = weights.new_zeros(mask.numel())
        maximum = zeros.scatter_reduce(0,owner,weights.detach(),reduce='amax',include_self=False)
        mass = (weights-maximum[owner]).exp()
        norm = zeros.index_add(0,owner,mass)
        score = zeros.index_add(0,owner,self.utility(option).flatten()*mass)/norm.clamp_min(1e-8)
        aux = None
        if targets is not None:
            loss = F.smooth_l1_loss(prediction,targets/self.scales,reduction='none').mean(-1)
            # Equal weight per decision and per legal action regardless of branch count.
            count = zeros.index_add(0,owner,torch.ones_like(loss))
            per_action = zeros.index_add(0,owner,loss)/count.clamp_min(1)
            aux = (per_action.view_as(mask).sum(-1)/mask.sum(-1)).mean()
        if return_context:
            return score.view_as(mask),aux,tokens[:,0]
        return score.view_as(mask),aux
