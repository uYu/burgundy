"""Optional offline tree pipeline tests. Run from the repository root."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

import numpy as np
from catboost import CatBoostRegressor

from scripts import duel_tree as tree


# The series is recorded by engine role, while the training target is by seat.
HISTORY = [
    3, 3, 17, 4, 4, 7, 1, 1, 4, 3, 5, 7, 0, 3, 15, 9, 2, 2, 3, 0, 10, 2, 3, 1,
    17, 1, 11, 2, 0, 0, 21, 2, 0, 5, 30, 4, 2, 0, 3, 4, 1, 0, 1, 3, 1, 0, 2, 3,
    3, 2, 4, 18, 18, 33, 24, 11, 56, 5, 3, 17, 1, 9, 5, 1, 6, 27, 3, 1, 1, 17, 2,
    0, 13, 6, 77, 1, 27, 15, 13, 11, 19, 29, 9, 0, 10, 5, 8, 0, 16, 17, 1, 10, 26,
    8, 3, 1, 19, 12, 6, 2, 0, 5, 0, 13, 6, 27, 10, 4, 1, 14, 9, 11, 8, 4, 30, 0,
    12, 7, 0, 25, 3, 0, 9, 2, 0, 13, 1, 5, 13, 0, 4, 23, 13, 16, 7,
]
GAME = dict(seed=330009, map=5, castles=[-2, -2], history=HISTORY, steps=len(HISTORY), classicSteps=len(HISTORY),
            seats=[1, 0], scores=[199, 225], finished=True)


class ReplayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        cls.binary = tree.build_reader(cls.root)
        cls.file = cls.root / 'game-001.json'
        cls.file.write_text(json.dumps(GAME))

    def test_replay_and_seats(self):
        games = tree.read_games([self.file, self.file])
        seeds, x, y = tree.replay(self.binary, games)
        self.assertEqual(x.shape, (25, 120))
        self.assertTrue(np.all(seeds == GAME['seed']) and np.all(y == 26))
        self.assertAlmostEqual(x[5, 1], 15.93780494)
        self.assertEqual(x[5, 2], -11)
        wrong = {tree.replay_key(GAME): (199, 225)}
        with self.assertRaises(ValueError):
            tree.replay(self.binary, wrong)

    def test_legacy_purchase_prefix(self):
        modern = dict(GAME, classicSteps=0)
        self.assertEqual(tree.replay_key(modern)[4], len(HISTORY))
        self.assertEqual(tree.replay_key(GAME)[4:7], (-2, len(HISTORY), len(HISTORY)))
        for invalid in (-1, True, len(HISTORY) + 1):
            with self.assertRaises(ValueError):
                tree.replay_key(dict(GAME, classicSteps=invalid))

    def test_no_future_information(self):
        first = dict(seed=GAME['seed'], map=5, castles=[-2, -2], history=HISTORY[:24])
        def snapshot(game):
            line = ' '.join(map(str, tree.replay_key(game)))
            return subprocess.check_output([self.binary, '6'], input=line, text=True)
        self.assertEqual(snapshot(first), snapshot(GAME))
        self.assertEqual(snapshot(first), snapshot(dict(first, history=HISTORY[:24] + [99999])))

    def test_antisymmetry_and_contributions(self):
        _, x, y = tree.replay(self.binary, tree.read_games([self.file]))
        # Only a tiny synthetic fit for exercising the inference path.
        model = CatBoostRegressor(iterations=4, depth=2, verbose=False, thread_count=1,
                                  allow_writing_files=False)
        model.fit(x, y - x[:, 1])
        flipped = tree.mirror(x)
        np.testing.assert_array_equal(tree.mirror(flipped), x)
        np.testing.assert_allclose(tree.correction(model, x), -tree.correction(model, flipped))
        detail = tree.explain(self.binary, self.file, 6, model)
        self.assertAlmostEqual(sum(detail['contributions'].values()), detail['adjustment'])
        self.assertAlmostEqual(detail['corrected'], x[5, 1] + tree.correction(model, x)[5])


if __name__ == '__main__':
    unittest.main()
