"""Check the opening schedule and inference unit without launching the arena."""
from collections import Counter
import unittest

from scripts.region_duel import paired, render_report, schedule, uncertainty


class RegionDuelTest(unittest.TestCase):
    def test_matched_refit_opponent(self):
        html = render_report(dict(config=dict(models=['layout-143', 'aligned-125'])))
        self.assertIn('区域增强版<small>143 列', html)
        self.assertIn('复训 B<small>125 列', html)
        self.assertNotIn('原版 B', html)
        self.assertNotRegex(html, r'__[A-Z]+__')

    def test_report_distinguishes_refit_from_region(self):
        for candidate, label, columns in [('refit-125', '复训 B', 125),
                                          ('layout-143', '区域增强版', 143)]:
            html = render_report(dict(config=dict(models=[candidate, 'ability-125'])))
            self.assertIn(f'{label}<small>{columns} 列', html)
            self.assertIn('原版 B<small>125 列', html)
            self.assertNotRegex(html, r'__[A-Z]+__')

    def test_swaps_and_coverage(self):
        rows = schedule(76000001)
        self.assertEqual(rows, schedule(76000001))
        self.assertEqual([g['game'] for g in rows], list(range(1, 73)))
        exposure = Counter()
        conditions = Counter()
        for i, (a, b) in enumerate(zip(rows[::2], rows[1::2])):
            self.assertEqual(a['seed'], 76000001+i)
            self.assertEqual(a['seat'], 0)
            self.assertEqual(b, dict(a, game=a['game']+1, seat=1))
            x, y = a['boards']
            exposure.update([x, y])
            conditions[x == y, a['mask']] += 1
        self.assertEqual(exposure, Counter({k: 4 for k in range(1, 19)}))
        self.assertEqual(conditions, {(same, mask): 9 for same in (False, True) for mask in (0, 3)})

    def test_pairing_and_tiebreaks(self):
        a = dict(seed=1, seat=0, first=1, mask=3, maps=[1, 3], castles=[2, 5],
                 scores=[172, 172], win=1)
        b = dict(a, seat=1, scores=[180, 190], win=0)
        self.assertEqual(paired([a, dict(b, seed=2)]), [])
        self.assertEqual(paired([b, a]), [(0.5, -5)])
        for change in [dict(first=0), dict(maps=[3, 1]), dict(mask=0),
                       dict(castles=[5, 2]), dict(seat=0)]:
            with self.assertRaises(ValueError):
                paired([a, dict(b, **change)])
        self.assertEqual(uncertainty([(0.5, -5)]), [[0.5, 0.5], [-5, -5]])


if __name__ == '__main__':
    unittest.main()
