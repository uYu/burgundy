"""Regression tests for the offline sampler. No self-play or training dependency."""
from collections import Counter
from itertools import permutations, product
import unittest

from scripts.tree_collect import BLOCK, schedule


class ScheduleTest(unittest.TestCase):
    def setUp(self):
        self.boards = [dict(sites=[0, 1, 2, 3], recommended=[i % 4, (i + 1) % 4])
                       for i in range(18)]
        self.games = schedule(self.boards, 73000001, 0)

    def test_coverage(self):
        self.assertEqual(len(self.games), BLOCK)
        self.assertEqual(sum(g['mask'] == 3 for g in self.games), 729)
        self.assertEqual([g['seed'] for g in self.games], list(range(73000001, 73000001 + BLOCK)))
        for i in range(0, BLOCK, 18):
            for pos in (0, 1):
                self.assertEqual(sorted(g['maps'][pos] for g in self.games[i:i+18]), list(range(1, 19)))
        grid = Counter((g['mask'], *g['maps'], *g['castles']) for g in self.games if g['category'] == 'grid')
        self.assertEqual(grid, Counter((mask, m, m, a, b) for mask, m, a, b
                                       in product((0, 3), range(1, 19), range(4), range(4))))
        anchors = [g for g in self.games if g['category'] == 'anchor']
        self.assertEqual(len(anchors), 288)
        for g in anchors:
            self.assertEqual(g['mask'], 3)
            rec = self.boards[g['maps'][0]-1]['recommended']
            self.assertTrue(any(a == b for a, b in zip(rec, g['castles'])))

    def test_cross_board_rules_and_resume(self):
        self.assertEqual(self.games, schedule(self.boards, 73000001, 0))
        second = schedule(self.boards, 73000001, 1)
        self.assertTrue({g['seed'] for g in self.games}.isdisjoint(g['seed'] for g in second))
        def masks(games):
            return {tuple(g['maps']): g['mask'] for g in games if g['category'] == 'mixed'}
        first, later = masks(self.games), masks(second)
        self.assertEqual(set(first), set(permutations(range(1, 19), 2)))
        for (a, b), mask in first.items():
            self.assertEqual(mask + first[b, a], 3)
            self.assertEqual(mask + later[a, b], 3)


if __name__ == '__main__':
    unittest.main()
