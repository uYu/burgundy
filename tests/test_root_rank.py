"""Offline root ranking tests. Requires NumPy and CatBoost."""
import json
from pathlib import Path
import unittest
import numpy as np
from catboost import CatBoostRanker

from scripts.evaluate_root_rank import metrics, paired_ci, ranks
from scripts.train_root_rank import digest, targets


class RootRankTests(unittest.TestCase):
    def test_published_ranker_and_feature_order(self):
        folder = Path(__file__).resolve().parents[1] / 'models/root-rank-v1'
        meta = json.loads((folder / 'model.json').read_text())
        self.assertEqual(digest(folder / 'policy.cbm'), meta['sha256'])
        self.assertEqual(digest(folder / 'verified.json'), meta['data'])
        verified = json.loads((folder / 'verified.json').read_text())
        for name in ('fields.txt', 'labels.json'):
            self.assertEqual(digest(folder / name), verified[name])
        model = CatBoostRanker().load_model(str(folder / 'policy.cbm'))
        self.assertEqual(model.tree_count_, meta['trees'])
        self.assertEqual(model.feature_names_, meta['features'])
        self.assertEqual(model.feature_names_, (folder / 'fields.txt').read_text().split())

    def test_budget_invariant_targets(self):
        size = np.array([2, 3])
        winner = np.array([1, 0])
        visits = np.array([1, 4, 7, 2, 1])
        y = targets(size, winner, visits)
        np.testing.assert_allclose(y, targets(size, winner, visits * [5, 5, 2, 2, 2]))
        np.testing.assert_allclose(np.add.reduceat(y, [0, 2]), 1)
        self.assertGreater(y[1], y[0])
        self.assertGreater(y[2], y[3])

    def test_competition_stays_in_its_group_and_ties_follow_root(self):
        size = np.array([2, 5])
        scores = np.array([0, 0, 10, 9, 9, 11, 9])
        prior = np.array([1, 0, 4, 1, 2, 3, 0])
        rank = ranks(size, scores, prior)
        np.testing.assert_array_equal(rank, [2, 1, 2, 4, 5, 1, 3])
        visits = np.array([1, 5, 1, 1, 6, 1, 1])
        result = metrics(size, np.array([1, 2]), np.array([0, 3]), visits, rank)
        np.testing.assert_array_equal(result['top1'], [True, False])
        np.testing.assert_array_equal(result['top4'], [True, False])
        np.testing.assert_array_equal(result['played1'], [False, True])
        np.testing.assert_allclose(result['visits4'], [1, 0.4])
        np.testing.assert_allclose(result['mrr'], [1, 0.2])

    def test_reject_unrepresented_final_move(self):
        with self.assertRaises(ValueError):
            metrics(np.array([2]), np.array([1]), np.array([-1]), np.array([1, 2]), np.array([2, 1]))

    def test_ci_resamples_games_not_steps(self):
        self.assertEqual(paired_ci(np.array([2, 2, 2, 2]), np.array([1, 0, -1, 1])), [.25, .25])


if __name__ == '__main__':
    unittest.main()
