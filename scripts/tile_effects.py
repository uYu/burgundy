"""Printed tile effects and the public snapshot adapter for native rule previews."""
import json
import subprocess

import torch


def printed_traits():
    # Multi-hot namespaces share e.g. the worker output across different triggers.
    rows = [set()]

    def face(terrain, when, effect, scope, amount=1, targets=()):
        rows.append({f'color/{terrain}', f'when/{when}', f'effect/{effect}', f'per/{scope}',
                     f'amount/{amount}', *(f'target/{name}' for name in targets)})

    face('castle', 'place', 'free-action', 'placement')
    face('ship', 'place', 'advance-and-load', 'chosen-depot')
    face('mine', 'phase-end', 'silver', 'mine')
    for species in ('sheep', 'pig', 'cow', 'goat'):
        for count in (2, 3, 4):
            face('pasture', 'place', 'score-matching-herd', 'pasture-region', count, [species])

    buildings = ('warehouse', 'carpenter', 'church', 'market', 'boarding-house', 'bank',
                 'city-hall', 'watchtower')
    for name, (effect, scope, amount, targets) in zip(buildings, [
        ('free-sale', 'goods-stack', 1, []),
        ('free-take', 'numbered-depot', 1, ['building']),
        ('free-take', 'numbered-depot', 1, ['castle', 'mine', 'knowledge']),
        ('free-take', 'numbered-depot', 1, ['ship', 'pasture']),
        ('workers', 'placement', 4, []), ('silver', 'placement', 2, []),
        ('free-place', 'reserve', 1, []), ('points', 'placement', 4, []),
    ]):
        face('building', 'place', effect, scope, amount, [name, *targets])

    for event, effect, scope, amount, targets in [
        ('place', 'allow-duplicates', 'town-region', 1, ['building']),
        ('phase-end', 'workers', 'mine', 1, []),
        ('sell', 'silver', 'goods-stack', 2, []), ('sell', 'workers', 'goods-stack', 1, []),
        ('load', 'adjacent-depots', 'shipping', 2, []),
        ('buy', 'buy-with-workers', 'purchase', 2, ['building']),
        ('score-herd', 'points', 'matching-animal-tile', 1, []),
        ('adjust-die', 'pips', 'worker', 2, []),
        ('place', 'free-pip', 'placement', 1, ['building']),
        ('place', 'free-pip', 'placement', 1, ['ship', 'pasture']),
        ('place', 'free-pip', 'placement', 1, ['castle', 'mine', 'knowledge']),
        ('take', 'free-pip', 'numbered-depot', 1, []),
        ('recruit', 'silver', 'action', 1, []), ('recruit', 'workers', 'action', 4, []),
        ('endgame', 'points', 'sold-goods-type', 3, []),
    ]:
        face('knowledge', event, effect, scope, amount, targets)
    for i in (0, 7, 1, 2, 3, 4, 5, 6):
        face('knowledge', 'endgame', 'points', 'building', 4, [buildings[i]])
    for scope, amount in [('animal-species', 4), ('sold-good', 1), ('color-bonus', 2)]:
        face('knowledge', 'endgame', 'points', scope, amount)
    vocabulary = sorted(set.union(*rows))
    return torch.tensor([[key in row for key in vocabulary] for row in rows], dtype=torch.float)


# Correspond to ActionFeatures::values(). Use fixed game units across training and play.
ACTION_SCALES = (20, 20, 5, 12, 4, 7, 2, 4, 4, 8, 6, 20, 8, 20)


# Order matches PlanField, followed by the public reward-face mask.
PLAN_SCALES = (5, 50, 20, 5, 10, 10, 3, 8, 3, 4, 6, 12, 4, 8, 4, 4,
               36, 36, 8, 6, 6, 12, 20, 12, 3, 4, 8, 20, 6, 1, 20, 4, 4) + (1,)*49


MOBILITY_SCALES = ((4,4,4,12,6,12,16,6,6,25,250,25)*6 + (24,3,12,6,6,36,16,12))*2


def annotate_game(engine, rows, plans=False, entities=False, mobility=False):
    lines = []
    for row in rows:
        estate, reserve, public, goods, sold, bonuses = row['p'][0]
        fields = [*public[:9], *estate, len(reserve), *reserve, *goods, *sold, *bonuses,
                  *row['global'], *row['claims']]
        for depot in row['depots']:
            fields.extend([len(depot), *depot])
        for cargo in row['cargo']:
            fields.extend(cargo)
        if 'usedKnowledge6' in row:
            fields.append(row['usedKnowledge6'])
        lines.append(' '.join(map(str, fields)))
    mode = 'annotate-entities' if entities else ('annotate-plans' if plans else 'annotate')
    if mobility:
        mode = 'annotate-mobility'
    result = subprocess.run([engine, mode], input='\n'.join(lines)+'\n',
                            capture_output=True, text=True, check=True)
    for row, line in zip(rows, result.stdout.splitlines(), strict=True):
        moves, effects, *extra = json.loads(line)
        if entities:
            row['branches'], = extra
            if len(row['branches'])!=len(moves): raise ValueError('Branch count mismatch')
        if moves != row['actions'] or len(effects) != len(moves):
            raise ValueError('Archived legal moves differ from reconstructed public state')
        row['effects'] = effects
