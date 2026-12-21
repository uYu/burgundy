"""Check the opening schedule and inference unit without launching the arena."""
from collections import Counter
import unittest

from scripts.region_duel import check_beam, paired, render_report, schedule, uncertainty


class RegionDuelTest(unittest.TestCase):
    def test_widening_the_reply_only_on_the_double8_seat(self):
        html = render_report(dict(config=dict(models=['double8-143', 'first8-143'], ms=5000)))
        self.assertIn('双层 8<small>143 列', html)
        self.assertIn('单层 8<small>143 列', html)
        self.assertIn('对先手和后手都立即开放 8 条', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')
        probe = [0]*8 + [3, 10, 2]
        check_beam(probe+[2, 1, 0], (8, 8), 0)
        check_beam(probe+[3, 0, 0], (8, 8), 1)
        for side, counts in [(1, [2, 1, 0]), (0, [2, 1, 1]), (0, [1, 1, 0]), (0, [])]:
            with self.assertRaises(ValueError):
                check_beam(probe+counts, (8, 8), side)

    def test_first_sixteen_against_first_eight(self):
        html = render_report(dict(config=dict(models=['first16-143', 'first8-143'], ms=5000)))
        self.assertIn('单层 16<small>143 列', html)
        self.assertIn('单层 8<small>143 列', html)
        self.assertIn('接手玩家和更深层均保持束宽 4', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_beam_coverage_follows_model_after_swap(self):
        base = [0]*8
        check_beam(base+[2, 18, 1, 2, 12, 1], (16, 8), 0)
        check_beam(base+[2, 6, 1, 0, 0, 0], (16, 8), 1)
        check_beam(base+[2, 6, 1], (8, 4), 0)
        for widths, side, fields in [((8, 4), 1, [1, 1, 0]), ((16, 8), 1, [2, 6, 1, 1, 1, 0]),
                                     ((16, 8), 0, [1, 3, 0, 2, 2, 0]), ((16, 8), 0, [1, 3, 0])]:
            with self.assertRaises(ValueError):
                check_beam(base+fields, widths, side)

    def test_only_first_turn_is_wide(self):
        html = render_report(dict(config=dict(models=['first8-143', 'layered-review-143'], ms=5000)))
        self.assertIn('首个整回合 8 · 后续 4<small>143 列', html)
        self.assertIn('原分层版 · 束宽 4<small>143 列', html)
        self.assertIn('接手玩家和更深层都与右侧相同', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_all_eight_against_original_four(self):
        html = render_report(dict(config=dict(models=['all8-143', 'layered-review-143'], ms=5000)))
        self.assertIn('束宽 8 · 全部开放<small>143 列', html)
        self.assertIn('原分层版 · 束宽 4<small>143 列', html)
        self.assertIn('起初开放 2 条', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_fixed_beam_match_keeps_the_original_pace(self):
        html = render_report(dict(config=dict(models=['wide8-143', 'layered-review-143'], ms=5000)))
        self.assertIn('分层版 · 束宽 8<small>143 列', html)
        self.assertIn('分层版 · 束宽 4<small>143 列', html)
        self.assertIn('原选招节奏和末轮骰局复核', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_pure_mcts_faces_layered_with_review(self):
        html = render_report(dict(config=dict(models=['pure-143', 'layered-review-143'], ms=5000)))
        self.assertIn('纯 MCTS<small>143 列', html)
        self.assertIn('分层版＋末轮复核<small>143 列', html)
        self.assertIn('第三轮双方比较', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_same_engine_two_clocks(self):
        html = render_report(dict(config=dict(models=['baseline-143', 'layout-143'],
                                             ms=5000, opponent_ms=2000)))
        self.assertIn('区域版 CatBoost · 5 秒<small>143 列', html)
        self.assertIn('区域版 CatBoost · 2 秒<small>143 列', html)
        self.assertIn('5 秒方 胜率', html)
        self.assertNotIn('相同预算', html)

    def test_search_profiles_use_region_weights(self):
        for profile in ('focused', 'turns', 'combined', 'layered'):
            html = render_report(dict(config=dict(models=[profile+'-143', 'layout-143'])))
            self.assertIn('区域版 CatBoost<small>143 列', html)
            self.assertIn('第三轮双方比较', html)
            self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_extended_tabm_report(self):
        html = render_report(dict(config=dict(models=['extended-143', 'layout-143'], added_games=216)))
        self.assertIn('增训 TabM<small>143 列', html)
        self.assertIn('"added_games":216', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_blend_report_shows_both_weights(self):
        html = render_report(dict(config=dict(models=['blend-143', 'layout-143'], tabm_percent=70)))
        self.assertIn('70% TabM + 30% CatBoost<small>143 列', html)
        self.assertIn('区域版 CatBoost<small>143 列', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

    def test_tabm_faces_production_region(self):
        html = render_report(dict(config=dict(models=['tabm-143', 'layout-143'])))
        self.assertIn('TabM<small>143 列', html)
        self.assertIn('区域版 CatBoost<small>143 列', html)
        self.assertNotRegex(html, r'__[A-Z_]+__')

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
