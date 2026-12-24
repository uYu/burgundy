import { test } from 'node:test'
import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { build } from '../scripts/build.mjs'
import { castleOpening, duelPresets, engineSnapshot, openingFor, phaseFiveStarts, scoreboardPosition, seatsFor } from '../scripts/duel-utils.mjs'
import { decisionHints, depotTileActions } from '../web/decision.js'
import { art, market } from '../web/view.js'
import { scoreDetail, scoreSheet } from '../web/score.js'
import { outcome } from '../web/preview.js'
import { existsSync } from 'node:fs'
import { mkdtemp, rm, writeFile } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { join } from 'node:path'

const bin = build()
function call(
  mode,
  history = [],
  config = [0],
  level = 1,
  players = 3,
  seed = 135,
  flags = [],
) {
  const args = [
    players,
    seed,
    mode,
    level,
    history.length,
    ...history,
    ...config,
  ]
  const { status, stdout } = spawnSync(bin, flags, {
    input: args.join(' ') + '\n',
    encoding: 'utf8',
  })
  return { status, data: JSON.parse(stdout) }
}
test('The five public goods match each delivery without exposing future dice', () => {
  for (const count of [2, 4]) {
    const history = []
    const config = [2, 7, ...Array(count).fill(1), ...Array(count).fill(-1)]
    const play = (mode, flags) => call(mode, history, config, 1, count, 35, flags)
    for (const mode of [0, 1, 2]) assert.equal(play(mode, ['--phase-dice']).status, 1)
    let state = play(0).data
    const goods = state.phaseGoods
    assert.equal(goods.length, 5)
    for (let round = 1; round <= 5; ++round) {
      while (state.round < round && history.length < 200) {
        state = play(2).data
        history.push(state.choice)
      }
      assert.equal(state.phase, 1)
      assert.equal(state.round, round)
      assert.ok(!('rolls' in state))
      assert.deepEqual(state.phaseGoods, goods)
      assert.ok(state.depotGoods[state.white - 1][goods[round - 1]] > 0)
    }
  }
})

function twoPlayerSnapshot(seed, history = []) {
  const { status, data } = call(0, history, [0], 1, 2, seed)
  assert.equal(status, 0)
  return data
}
for (const [variant, config, seed] of [['base', [0], 7], ['expanded', [2, 7, 1, 1, -1, -1], 2]])
test(`Action receipts and knowledge subtotals reconcile through a full ${variant} game`, () => {
  const history = []
  let state
  do {
    const result = call(2, history, config, 1, 2, seed)
    assert.equal(result.status, 0)
    state = result.data
    history.push(state.choice)
    for (const [id, player] of state.players.entries()) {
      const earned = state.log.reduce((sum, entry) => sum + (entry[0] === id ? entry[3] : 0), 0)
      assert.equal(earned + player.finalPoints.reduce((sum, value) => sum + value, 0), player.score)
      assert.equal(player.knowledgeScores.reduce((sum, value) => sum + value, 0), player.projectedPoints[3])
    }
  } while (!state.finished && history.length < 400)
  assert.ok(state.finished)
  const html = scoreSheet(state, { count: 2, humans: 1 })
  assert.match(html, /知识逐块计分/)
  assert.doesNotMatch(html, /NaN|undefined/)
  for (const [id, player] of state.players.entries()) {
    assert.deepEqual(player.projectedPoints, player.finalPoints)
    for (const tile of player.estate.filter(tile => tile?.color === 5 && tile.kind >= 15)) {
      const shown = html.includes(`${tile.desc}</span><b>+${player.knowledgeScores[tile.kind]} 分`)
      assert.equal(shown, ![27, 28].includes(tile.kind))
    }
    assert.ok(html.includes(`data-result-seat="${id}">${player.score}</td>`))
  }
})

test('White castle and crane previews match their playable rewards and receipts', () => {
  // Replays of selling a good, buying the special building, and placing it on cell 12.
  for (const [seed, history, label] of [[15, [6, 10, 6], '使用白骰额外行动'], [35, [14, 5, 2], '选择一种建筑效果']]) {
    const replay = moves => call(0, moves, [2, 7, 1, 1, -1, -1], 1, 2, seed).data
    const before = replay(history.slice(0, -1))
    const move = before.actions[history.at(-1)]
    assert.ok(outcome(before, move).includes(label))
    const placed = replay(history)
    assert.equal(placed.effect, move.preview.effect)
    if (placed.effect === 8) {
      assert.equal(placed.white, 3)
      const costs = placed.placementSites.flatMap((site, index) =>
        site && placed.boards[0][index][2] === 6 ? [site.whiteWorkers] : [])
      assert.deepEqual(costs, [3])
    } else {
      const copy = placed.actions.findIndex(action => action.kind === 'copy' && action.tile === 8)
      assert.equal(placed.actions[copy].preview.score, 4)
      const after = replay([...history, copy])
      assert.equal(scoreDetail(after, after.log.at(-1)), '瞭望塔 +4')
      assert.match(scoreSheet(after, { humans: 1, count: 2 }), /瞭望塔 \+4/)
    }
  }
})

test('Duel versions accept a shared simulation cap and reject unknown versions', () => {
  const input = '2 135 1 2 0 0\n'
  const search = (...args) => {
    const { status, stdout } = spawnSync(bin, ['--fixed-simulations', '1024', ...args], { input, encoding: 'utf8' })
    return { status, data: JSON.parse(stdout) }
  }
  const baseline = search('--duel-search', 'v0.4').data
  assert.equal(baseline.searchStats, undefined)
  const { searchStats: stats, ...reported } = search('--search-stats', '--duel-search', 'v0.4').data
  assert.deepEqual(reported, baseline)
  assert.equal(stats.simulations, 1024)
  assert.ok(stats.elapsedUs > 0 && stats.treeActions > stats.simulations)
  assert.ok(stats.maxTreeDepth >= stats.treeActions / stats.simulations)
  assert.ok(stats.opponentPaths >= 0 && stats.opponentPaths <= stats.simulations)
  assert.ok(stats.nextRoundPaths >= 0 && stats.nextRoundPaths <= stats.simulations)
  assert.equal(stats.reusedReveals, 0)
  const widened = search('--duel-search', 'v0.7', '--search-stats').data.searchStats
  assert.equal(widened.simulations, 1024)
  assert.ok(widened.reusedReveals > 0 && widened.reusedReveals <= widened.nextRoundPaths)
  for (const sample of [stats, widened]) {
    const depths = sample.nextRoundDepthCounts
    assert.equal(depths.reduce((a, b) => a + b, 0), sample.simulations)
    assert.equal(sample.simulations - depths[0], sample.nextRoundPaths)
    assert.ok(sample.nextRoundForced + sample.nextRoundNewMoves <= sample.nextRoundPaths)
  }
  for (const version of ['v1', 'v2', 'v3', 'v0.4', 'v0.5', 'v0.6', 'v0.7', 'v0.8', 'v0.9', 'catboost']) {
    const { status, data } = search('--duel-search', version)
    assert.equal(status, 0)
    assert.ok(data.actions[data.choice])
  }
  const tree = duelPresets.get('catboost')
  const model = search('--search-stats', '--duel-search', tree.version, ...tree.flags).data
  const learned = model.searchStats
  // A different evaluator can pick the same action. Compare the entire fixed-count search.
  for (const options of [[], ['--duel-search', 'catboost120']]) {
    const actual = search('--search-stats', ...options).data
    actual.searchStats.elapsedUs = learned.elapsedUs
    assert.deepEqual(actual, model)
  }
  const hand = search('--search-stats', '--duel-search', 'v0.9').data.searchStats
  assert.equal(learned.simulations, hand.simulations)
  assert.equal(learned.rootVisited, hand.rootMoves)
  assert.ok(learned.firstReplays > 0)
  assert.notEqual(learned.branchingDecisions, hand.branchingDecisions)
  assert.equal(search('--duel-search', 'v4').data.choice, baseline.choice)
  assert.equal(search('--budget-ms', '1000').status, 1)
  assert.equal(search('--duel-search', 'invalid').status, 1)
  assert.equal(search('--duel-search').status, 1)
})
test('Shared duels use one simulation budget and preserve the replay action indices', () => {
  const run = (...args) => call(1, [], [1, 6, 6, 18, 2], 2, 2, 97530001,
    ['--fixed-simulations', '2048', '--search-stats', ...args])
  const baseline = run().data
  assert.equal(baseline.searchStats.perWorker, undefined)
  const { status, data } = run('--duel-shared')
  assert.equal(status, 0)
  assert.deepEqual(data.actions, baseline.actions)
  assert.ok(data.actions[data.choice])
  const stats = data.searchStats
  assert.equal(stats.perWorker.length, 4)
  assert.equal(stats.perWorker.reduce((a, b) => a + b, 0), 2048)
  assert.equal(stats.simulations, 2048)
  assert.equal(stats.turnDepthCounts.reduce((a, b) => a + b, 0), 2048)
  assert.equal(stats.rootMoves, baseline.searchStats.rootMoves)
  assert.equal(stats.rootVisited, stats.rootMoves)
  assert.ok(stats.collisions >= 0)
  for (const extra of [['--duel-pure'], ['--duel-shared'], ['--duel-search', 'v0.9'], ['--duel-layered']])
    assert.equal(run('--duel-shared', ...extra).status, 1)
})

function advancedReplay(seed, map, castle, history, ...flags) {
  const input = [2, seed, 1, 2, history.length, ...history, 1, map, map, castle, castle]
  const { status, stdout } = spawnSync(bin, ['--fixed-simulations', '2048', '--search-stats', ...flags],
    { input: input.join(' ') + '\n', encoding: 'utf8' })
  assert.equal(status, 0)
  return JSON.parse(stdout)
}

test('Advanced duels merge equivalent church purchases and keep silver when the opponent has no sites', () => {
  const history = [
    1, 2, 8, 10, 8, 1, 2, 7, 4, 4, 1, 2, 13, 0, 10, 3, 13, 3, 7, 1, 2, 0, 1, 18,
    3, 11, 1, 0, 5, 4, 1, 2, 2, 25, 12, 3, 6, 2, 1, 19, 4, 0, 4, 3, 17, 0, 0, 3,
    0, 3, 4, 0, 14, 6, 4, 22, 22, 3, 3, 3, 9, 3, 10, 0, 17, 0, 1, 9, 11, 9, 1, 14,
    1, 3, 2, 3, 3, 0, 6, 4, 15, 1, 2, 6, 3, 2, 0, 2, 13, 2, 10, 15, 3, 34, 33, 1,
    0, 8, 6, 1, 0, 6, 0, 6, 0, 3, 0, 13, 1, 1, 9, 6, 1, 24, 32, 3, 2, 0, 4, 1,
    6, 11, 5, 2, 2, 3, 6,
  ]
  const run = (...extra) => advancedReplay(540018, 7, 34, [...history, ...extra])
  const s = run()
  const baseline = advancedReplay(540018, 7, 34, history, '--duel-search', 'v0.9')
  assert.deepEqual(s.actions, baseline.actions)
  assert.equal(s.actions.length, 26)
  assert.equal(baseline.searchStats.rootMoves, 26)
  assert.equal(s.searchStats.rootMoves, 16)
  assert.equal(s.searchStats.rootVisited, 16)
  // Both copies of the church and both ships still have their original save indices.
  for (const index of [21, 22, 24, 25]) {
    const a = s.actions[index]
    assert.equal(a.kind, 'buy')
    assert.equal(s.depots[a.depot][a.tile].name, '教堂')
    assert.equal(s.players[s.active].storage[a.discard].name, '船只')
  }
  const { data: saved, status } = call(0, [...history, 25], [1, 7, 7, 34, 34], 2, 2, 540018)
  assert.equal(status, 0)
  assert.equal(saved.players[s.active].storage[2].name, '教堂')
  assert.equal(s.choice, 13)
  const next = run(s.choice)
  assert.equal(next.players[s.active].storage[1].name, '牛 ×4')
  assert.equal(next.players[s.active].silver, 2)
  assert.equal(next.actions[next.choice].kind, 'end')
})

test('Advanced duels can still take the last mine away from an opponent who can use it', () => {
  const history = [
    2, 1, 13, 0, 1, 1, 1, 0, 3, 1, 1, 1, 0, 39, 3, 15, 1, 3, 2, 0, 7, 10, 4, 2,
    12, 3, 29, 1, 18, 2, 2, 21, 9, 2, 7, 24, 2, 5, 24, 0, 9, 1, 2, 8, 1, 1, 2, 2,
    21, 1, 2, 1, 2, 6, 3, 6, 20, 32, 3, 3, 1, 36, 27, 2, 57, 1, 9, 13, 2, 3, 7, 1,
    1, 10, 0, 0, 0, 11, 0, 0, 3, 2, 0, 9, 0, 9, 2, 5, 35, 36, 10, 0, 1, 9, 60, 3,
    16, 21, 8, 19, 0, 20, 2, 10, 9, 12, 5, 6, 0, 45, 13, 0, 1, 6, 10, 5, 6, 1, 31, 4,
    5, 22, 15, 26, 40, 64, 8, 5,
  ]
  // Only the archived opening predates the knowledge 6 rules change.
  const run = (...extra) => advancedReplay(470013, 2, 21, [...history, ...extra], '--classic-steps', String(history.length))
  const s = run()
  // With the revised rules the AI may place a cow before denying the mine.
  const afterDie = s.actions[s.choice].kind === 'place' ? run(s.choice) : s
  const buy = afterDie.actions[afterDie.choice]
  assert.equal(buy.kind, 'buy')
  assert.equal(afterDie.depots[buy.depot][buy.tile].name, '矿山')
  // Check the buy-first line independently, including the subsequent discard.
  const mine = s.actions.findIndex(a => a.kind === 'buy' && s.depots[a.depot][a.tile].name === '矿山')
  const next = run(mine)
  const take = next.actions[next.choice]
  assert.equal(take.kind, 'take')
  assert.equal(next.players[s.active].storage[take.discard].name, '矿山')
  assert.equal(next.depots[take.depot][take.tile].name, '知识 16')
})

function checkLastRoll(record) {
  // Share the existing phase-five fixture. First test the final die, then the ship bonus.
  const history = record.history.slice(0, 140)
  const { flags } = duelPresets.get('catboost-layered-review')
  const run = (moves, count) => call(1, moves, [1, record.map, record.map, ...record.castles], 2, 2, record.seed,
    [...flags, '--search-stats', '--fixed-simulations', String(count)]).data
  const { choice, actions, searchStats: s } = run(history, 22000)
  assert.equal(s.lastRollCases, 2646)
  assert.equal(s.lastRollWeight, 7776)
  assert.equal(s.lastRollChoices.length, 4)
  assert.equal(s.lastRollChoices[0], s.shortChoice)
  assert.equal(actions[choice].kind, 'place')
  assert.equal(s.lastRollWins[s.lastRollChoices.indexOf(choice)], 180)
  assert.equal(Math.max(...s.lastRollWins), 180)
  assert.equal(s.simulations, 11000 + 4 * 2646)
  assert.equal(s.reusedProjections, 0)
  for (const depths of [s.turnDepthCounts, s.nextRoundTurnDepthCounts, s.nextRoundDepthCounts])
    assert.equal(depths.reduce((a, b) => a + b), s.simulations)
  const follow = run([...history, 5], 640)
  assert.equal(follow.actions[follow.choice].kind, 'collect')
  const partial = follow.searchStats
  assert.equal(partial.lastRollChoices.length, 4)
  assert.equal(partial.lastRollCases, 80)
  assert.equal(partial.simulations, 640)
  assert.ok(partial.lastRollWins.every(x => x >= 0 && x <= partial.lastRollWeight))
  assert.equal(run(history, 639).searchStats.lastRollCases, 0)
  assert.equal(run([], 640).searchStats.lastRollCases, 0)
}

test('Last-roll review rejects incompatible search settings', () => {
  const reject = (n, level, ...extra) => assert.equal(spawnSync(bin, ['--duel-last-roll', ...extra],
    { input: `${n} 135 1 ${level} 0 0\n` }).status, 1)
  reject(2, 1)
  reject(3, 2)
  reject(2, 2, '--duel-search', 'v0.9')
  reject(2, 2, '--duel-finale', 'wins')
  reject(2, 2, '--duel-last-roll')
})

test('Final-turn rollout experiment is limited to advanced two-player CatBoost', () => {
  const { version, flags } = duelPresets.get('catboost-endgame')
  const run = (count, level, ...args) => spawnSync(bin, [
    '--search-stats', '--fixed-simulations', '16', ...flags, ...args,
  ], { input: `${count} 135 1 ${level} 0 0\n`, encoding: 'utf8' })
  const opening = run(2, 2, '--duel-search', version)
  assert.equal(opening.status, 0)
  const { searchStats } = JSON.parse(opening.stdout)
  assert.equal(searchStats.lastTurnChecks, 0)
  assert.equal(searchStats.lastTurnImprovements, 0)
  assert.equal(run(2, 2, ...flags).status, 1)
  assert.equal(run(2, 2, '--duel-search', 'v0.9').status, 1)
  assert.equal(run(2, 1).status, 1)
  assert.equal(run(3, 2).status, 1)
})
test('Phase-five duels replay a shared opening and reserve paired draws only for win review', async t => {
  const dir = await mkdtemp(join(tmpdir(), 'burgundy-phase-five-'))
  t.after(() => rm(dir, { recursive: true, force: true }))
  const record = {
    finished: true, seed: 460032, map: 9, castles: [34, 20], seats: [0, 1], scores: [172, 170],
    history: [
      0, 0, 5, 1, 0, 5, 0, 3, 2, 1, 1, 5, 1, 3, 0, 0, 6, 18, 0, 12, 1, 1, 0, 0, 11, 0, 1, 1, 3, 30,
      5, 7, 0, 27, 25, 1, 2, 26, 2, 24, 2, 5, 2, 0, 9, 6, 38, 15, 1, 1, 10, 0, 1, 14, 7, 4, 22, 21,
      0, 24, 1, 30, 18, 8, 1, 12, 17, 1, 0, 6, 9, 5, 36, 8, 18, 53, 23, 37, 0, 8, 0, 6, 3, 5, 3, 21,
      2, 35, 29, 2, 1, 25, 2, 33, 31, 9, 0, 30, 27, 5, 29, 3, 24, 4, 1, 6, 1, 23, 2, 6, 6, 49, 0, 10,
      21, 2, 1, 11, 13, 0, 1, 34, 3, 2, 16, 29, 7, 50, 34, 25, 1, 51, 2, 49, 24, 2, 15, 15, 1, 15,
      6, 10, 5, 5, 3, 6,
    ],
  }
  await t.test('Last-roll review counts all permutations and checks follow-up actions', () => checkLastRoll(record))
  for (const game of [2, 1])
    await writeFile(join(dir, `game-${game}.json`), JSON.stringify({ ...record, game }))
  await assert.rejects(phaseFiveStarts(bin, dir, 2), /已完赛种子/)
  const [{ seed, prefix, opening }] = await phaseFiveStarts(bin, dir, 1)
  assert.deepEqual(prefix, record.history.slice(0, 117))
  const play = name => engineSnapshot(bin, seed, prefix, opening, {
    level: 2, args: [...duelPresets.get(name).flags, '--fixed-simulations', '1280', '--search-stats'],
  }, true)
  const margin = await play('catboost-five')
  assert.equal(margin.searchStats.simulatedPhaseEnds, 1280)
  assert.equal(margin.searchStats.pairedWorlds, 0)
  const { choice, searchStats: stats } = await play('catboost-wins')
  assert.equal(stats.simulations, 1280)
  assert.equal(stats.pairedWorlds, 128)
  assert.equal(stats.turnDepthCounts.reduce((a, b) => a + b), 1280)
  assert.ok(stats.winsGained > stats.winsLost && stats.winsGained + stats.winsLost <= 128)
  assert.equal(choice, stats.challenger)
  assert.notEqual(choice, stats.shortChoice)
  const reject = (n, level, ...flags) => assert.equal(spawnSync(bin, ['--duel-finale', 'wins', ...flags],
    { input: `${n} 135 1 ${level} 0 0\n` }).status, 1)
  reject(2, 1)
  reject(3, 2)
  reject(2, 2, '--duel-finale', 'margin')
  reject(2, 2, '--duel-search', 'v0.9')
  reject(2, 2, '--duel-horizon', 'six')
  reject(2, 2, '--duel-endgame')
})
test('Knowledge search can buy an early scoring tile without always preferring it to a mine', () => {
  // Same market, two decisions in the first round of the recorded map 6 duel.
  function purchase(history, ...options) {
    const input = [2, 210006, 1, 2, history.length, ...history, 1, 6, 6, 2, 18].join(' ') + '\n'
    const { status, stdout } = spawnSync(bin, ['--fixed-simulations', '1024', '--search-stats', ...options],
      { input, encoding: 'utf8' })
    assert.equal(status, 0)
    const { actions, choice, depots, searchStats } = JSON.parse(stdout)
    assert.ok(searchStats.firstReplays > 0)
    const move = actions[choice]
    assert.equal(move.kind, 'buy')
    return depots[move.depot][move.tile]
  }
  const opening = [2, 6]
  const reply = [...opening, 3, 7, 11]
  assert.equal(purchase(opening, '--duel-search', 'v0.8').color, 2)
  assert.equal(purchase(reply, '--duel-deeper').color, 4)
  const tile = purchase(reply, '--duel-search', 'v0.8')
  assert.deepEqual([tile.color, tile.kind], [5, 24])
})
test('Duel horizons keep v0.4 sampling and can simulate at least to phase end', () => {
  function run(...args) {
    const { status, stdout } = spawnSync(bin, ['--duel-search', 'v0.4', '--search-stats', '--fixed-simulations', '128', ...args], {
      input: '2 135 1 2 0 0\n', encoding: 'utf8',
    })
    return { status, ...JSON.parse(stdout) }
  }
  const base = run()
  const tree = run('--duel-horizon', 'tree4')
  assert.equal(tree.status, 0)
  assert.equal(tree.choice, base.choice)
  assert.equal(tree.searchStats.treeActions, base.searchStats.treeActions)
  assert.equal(tree.searchStats.thirdRoundPaths, 0)
  assert.equal(tree.searchStats.simulatedPhaseEnds, 0)
  for (const horizon of ['phase', 'six']) {
    const { status, searchStats } = run('--duel-horizon', horizon)
    assert.equal(status, 0)
    assert.equal(searchStats.simulations, 128)
    assert.equal(searchStats.reusedReveals, 0)
    assert.equal(searchStats.simulatedPhaseEnds, 128)
    assert.equal(searchStats.treePhaseEnds, 0)
  }
  assert.equal(run('--duel-horizon', 'invalid').status, 1)
  assert.equal(run('--duel-horizon', 'phase', '--duel-horizon', 'six').status, 1)
  assert.equal(run('--duel-search', 'v0.7', '--duel-horizon', 'phase').status, 1)
})

test('Duel turn search reports completed turns separately from actions and rollouts', () => {
  const run = (input, ...extra) => {
    const { status, stdout } = spawnSync(bin, [
      '--search-stats', '--duel-horizon', 'tree4', '--fixed-simulations', '1024', ...extra,
    ], { input, encoding: 'utf8' })
    return { status, ...JSON.parse(stdout) }
  }
  const input = '2 135 1 2 0 0\n'
  const original = run(input, '--duel-search', 'v0.4')
  const turns = run(input, '--duel-turns')
  assert.equal(turns.status, 0)
  assert.equal(turns.choice, turns.searchStats.turnPlan[0])
  assert.deepEqual(original.searchStats.turnPlan, [])
  for (const { searchStats: stats } of [original, turns]) {
    for (const counts of [stats.turnDepthCounts, stats.nextRoundTurnDepthCounts])
      assert.equal(counts.reduce((a, b) => a + b, 0), stats.simulations)
    assert.ok(stats.opponentTurnPaths <= stats.opponentPaths)
    assert.equal(stats.reusedReveals, 0)
  }
  const stats = turns.searchStats
  assert.equal(stats.turnDepthCounts[0], 0)
  assert.equal(stats.opponentTurnPaths, stats.opponentPaths)
  assert.equal(stats.nextRoundPaths, stats.simulations - stats.nextRoundTurnDepthCounts[0])
  assert.ok(stats.opponentTurnPaths > original.searchStats.opponentTurnPaths)
  assert.equal(run(input, '--duel-turns', '--duel-turns').status, 1)
  assert.equal(run(input, '--duel-turns', '--duel-search', 'v0.7').status, 1)
  assert.equal(run('3 135 1 2 0 0\n', '--duel-turns').status, 1)
})
test('Deeper v0.4 preserves the root turn policy and explores individual actions', () => {
  function run(count, ...args) {
    const { status, stdout } = spawnSync(bin, [
      '--search-stats', '--fixed-simulations', String(count), ...args,
    ], { input: '2 83333 1 2 3 0 6 2 1 2 2 33 33\n', encoding: 'utf8' })
    return { status, ...JSON.parse(stdout) }
  }
  const original = run(1, '--duel-search', 'v0.4')
  assert.equal(run(1, '--duel-deep').choice, original.choice)
  const base = run(2048, '--duel-search', 'v0.4')
  const { status, searchStats: stats } = run(2048, '--duel-deep')
  assert.equal(status, 0)
  assert.equal(stats.simulations, 2048)
  assert.equal(stats.reusedReveals, 0)
  assert.deepEqual(stats.turnPlan, [])
  assert.ok(stats.branchingDecisions <= stats.treeActions)
  assert.ok(stats.nextRoundPaths > base.searchStats.nextRoundPaths)
  assert.equal(run(1, '--duel-deeper').choice, original.choice)
  const deeper = run(2048, '--duel-deeper')
  assert.equal(deeper.status, 0)
  const focused = deeper.searchStats
  assert.equal(focused.simulations, 2048)
  assert.deepEqual(focused.turnPlan, [])
  assert.equal(focused.rootMoves, stats.rootMoves)
  assert.equal(focused.rootVisited, focused.rootMoves)
  assert.equal(stats.firstReplays, 0)
  assert.ok(focused.firstReplays > 0 && focused.firstReplays <= focused.nextRoundPaths)
  assert.ok(focused.reusedReveals >= focused.firstReplays)
  assert.ok(focused.branchingDecisions > stats.branchingDecisions)
  const completed = focused.nextRoundTurnDepthCounts.slice(2).reduce((a, b) => a + b, 0)
  assert.ok(focused.nextRoundCompared > 0 && focused.nextRoundCompared <= completed)
  for (const flag of ['--duel-turns', '--duel-deep', '--duel-deeper'])
    assert.equal(run(1, '--duel-deeper', flag).status, 1)
  assert.equal(run(1, '--duel-deeper', '--duel-search', 'v0.7').status, 1)
  assert.equal(run(1, '--duel-deep', '--duel-turns').status, 1)
  assert.equal(run(1, '--duel-deep', '--duel-search', 'v0.7').status, 1)
  assert.equal(run(1, '--duel-deep', '--duel-deep').status, 1)
})
test('Duel tuning preserves the default search and only narrows internal decisions', () => {
  function run(input, ...args) {
    const { status, stdout } = spawnSync(bin, ['--search-stats', '--fixed-simulations', '2048', ...args],
      { input, encoding: 'utf8' })
    const { choice, searchStats } = JSON.parse(stdout)
    if (searchStats) delete searchStats.elapsedUs
    return { status, choice, stats: searchStats }
  }
  const input = '2 83333 1 2 3 0 6 2 1 2 2 33 33\n'
  const defaults = ['--duel-width-pct', '100', '--duel-exploration-pct', '100',
    '--duel-reveal-min', '8', '--duel-fresh-every', '4']
  for (const [base, deeper] of [['v0.4-deeper', 'v0.4-focused'], ['v0.9', 'v0.9-focused'],
    ['catboost', 'catboost-focused']]) {
    const { version, flags } = duelPresets.get(base)
    const original = run(input, '--duel-search', version, ...flags)
    assert.equal(original.status, 0)
    assert.deepEqual(run(input, ...defaults, '--duel-search', version, ...flags), original)
    const tuned = run(input, '--duel-search', version, ...duelPresets.get(deeper).flags)
    assert.equal(tuned.status, 0)
    assert.equal(tuned.stats.rootVisited, original.stats.rootMoves)
    assert.ok(tuned.stats.firstReplays > original.stats.firstReplays)
    assert.ok(tuned.stats.thirdRoundPaths > original.stats.thirdRoundPaths)
  }
  for (const version of ['v0.8', 'v0.9', 'catboost'])
    assert.equal(run(input, '--duel-search', version, '--duel-horizon', 'six', ...defaults).status, 0)
  for (const [flag, bad] of [['--duel-width-pct', '9'], ['--duel-exploration-pct', '201'],
    ['--duel-reveal-min', '0'], ['--duel-fresh-every', '1'], ['--duel-reveal-min', '4x']]) {
    assert.equal(run(input, '--duel-deeper', flag, bad).status, 1)
    assert.equal(run(input, '--duel-deeper', ...defaults, flag, '10').status, 1)
  }
  assert.equal(run(input, '--duel-deeper', '--duel-reveal-min').status, 1)
  const base = run(input, '--duel-search', 'catboost').stats
  for (const preset of ['catboost-turns', 'catboost-combined', 'catboost-layered']) {
    const { version, flags } = duelPresets.get(preset)
    const { status, stats } = run(input, '--duel-search', version, ...flags)
    assert.equal(status, 0)
    assert.equal(stats.rootVisited, base.rootMoves)
    assert.deepEqual(stats.turnPlan, [])
    const completed = stats.nextRoundTurnDepthCounts.slice(4).reduce((a, b) => a + b, 0)
    assert.ok(stats.thirdRoundPaths > base.thirdRoundPaths)
    assert.ok(stats.thirdRoundCompared <= completed && completed <= stats.thirdRoundPaths)
    const fourth = stats.nextRoundTurnDepthCounts.slice(6).reduce((a, b) => a + b, 0)
    assert.ok(stats.fourthRoundCompared <= fourth && fourth <= stats.fourthRoundPaths)
    assert.ok(stats.fourthRoundPaths <= completed)
    assert.equal(stats.fifthRoundPaths + stats.sixthRoundPaths, 0)
    if (preset !== 'catboost-turns') assert.ok(stats.thirdRoundCompared > 0)
  }
  for (const args of [['--duel-layered'], ['--duel-future-turns'], ['--duel-search', 'v0.9'], defaults])
    assert.equal(run(input, '--duel-layered', ...args).status, 1)
  assert.equal(run(input, '--duel-future-turns', '--duel-future-turns').status, 1)
  assert.equal(run(input, '--duel-future-turns', '--duel-search', 'v0.9').status, 1)
  assert.deepEqual(run(input, ...defaults), run(input, '--duel-search', 'catboost'))
  assert.equal(run(input, '--duel-search', 'v0.4', ...defaults).status, 1)
  assert.equal(run(input, '--duel-search', 'v0.7', ...defaults).status, 1)
  for (const invalid of ['2 135 1 1 0 0\n', '3 135 1 2 0 0\n'])
    assert.equal(run(invalid, '--duel-search', 'v0.9', ...defaults).status, 1)
})
test('Pure MCTS explores each legal action once before revisiting and samples fresh worlds', () => {
  const { version, flags } = duelPresets.get('catboost-pure')
  const search = n => call(1, [], [2, 3, 11, 3, -2, -2], 2, 2, 86000001,
    ['--duel-search', version, ...flags, '--search-stats', '--fixed-simulations', String(n)]).data
  const first = search(1)
  const count = first.actions.length
  assert.ok(count > 4)
  for (const n of [1, count - 1, count, count + 1, 8192]) {
    const { choice, searchStats: stats } = search(n)
    assert.equal(stats.simulations, n)
    assert.equal(stats.rootMoves, count)
    assert.equal(stats.rootVisited, Math.min(n, count))
    assert.equal(stats.shortChoice, choice)
    assert.equal(stats.reusedReveals, 0)
    assert.equal(stats.reusedProjections, 0)
    assert.equal(stats.lastRollCases, 0)
    assert.deepEqual(stats.turnPlan, [])
    assert.deepEqual(stats.turnBeamNodes, [0, 0, 0, 0])
    if (n <= count) assert.equal(stats.treeActions, n)
    if (n === 8192) assert.ok(stats.nextRoundPaths > 0)
  }
  for (const extra of [flags, ['--duel-layered'], ['--duel-adaptive'], ['--duel-last-roll'], ['--duel-endgame'],
    ['--duel-search', 'v0.9'], ['--duel-horizon', 'six'], ['--duel-finale', 'wins'], ['--duel-width-pct', '60']])
    assert.equal(call(1, [], [0], 2, 2, 135, [...flags, ...extra]).status, 1)
  assert.equal(call(1, [], [0], 1, 2, 135, flags).status, 1)
  assert.equal(call(1, [], [0], 2, 3, 135, flags).status, 1)
})
test('Layered search separates the beam width from how quickly UCT tries more plans', () => {
  const input = '2 1 1 2 0 0\n'
  const run = (...flags) => spawnSync(bin, ['--fixed-simulations', '16384', '--search-stats', ...flags],
    { input, encoding: 'utf8' })
  const search = (...flags) => {
    const { status, stdout } = run(...flags)
    assert.equal(status, 0)
    const { choice, searchStats: stats } = JSON.parse(stdout)
    assert.equal(stats.simulations, 16384)
    assert.equal(stats.rootVisited, stats.rootMoves)
    assert.ok(stats.firstReplays > 0)
    assert.deepEqual(stats.turnPlan, [])
    delete stats.elapsedUs
    return { choice, ...stats }
  }
  const baseline = search('--duel-layered')
  assert.deepEqual(baseline, search('--duel-layered', '--duel-turn-beam', '4'))
  assert.deepEqual(baseline.wideTurnNodes, [0, 0, 0])
  const all8 = search(...duelPresets.get('catboost-all8').flags)
  assert.equal(all8.rootMoves, baseline.rootMoves)
  assert.ok(all8.wideTurnNodes.every(n => n > 0))
  assert.ok(all8.turnExtraTried[0] > 0)
  assert.equal(all8.turnExtraTried[1], 0)
  const double8 = search(...duelPresets.get('catboost-double8').flags)
  assert.equal(double8.rootMoves, baseline.rootMoves)
  assert.ok(double8.wideTurnNodes[0] > 0 && double8.wideTurnNodes[1] > 0)
  assert.equal(double8.wideTurnNodes[2], 0)
  assert.ok(double8.turnExtraTried[0] > 0)
  assert.equal(double8.turnExtraTried[1], 0)
  for (const width of [8, 16]) {
    const first = search(...duelPresets.get('catboost-first' + width).flags)
    assert.equal(first.rootMoves, baseline.rootMoves)
    assert.ok(first.wideTurnNodes[0] > 0)
    assert.deepEqual(first.wideTurnNodes.slice(1), [0, 0])
    assert.ok(first.turnExtraNodes[0] > 0 && first.turnExtraNodes[0] <= first.wideTurnNodes[0])
    assert.equal(first.turnExtraTried[1] > 0, width === 16)
    const slow = search(...duelPresets.get('catboost-wide' + width).flags)
    const fast = search(...duelPresets.get('catboost-gradual' + width).flags)
    assert.equal(fast.rootMoves, baseline.rootMoves)
    assert.ok(fast.turnExtraNodes[0] > slow.turnExtraNodes[0])
    if (width === 8) assert.ok(all8.turnExtraNodes[0] > fast.turnExtraNodes[0])
    assert.ok(fast.turnExtraLeaders[0] > 0)
    for (const [i, rank] of [4, 8].entries()) {
      assert.ok(fast.turnExtraLeaders[i] <= fast.turnExtraNodes[i])
      assert.ok(fast.turnExtraNodes[i] <= fast.turnExtraTried[i])
      assert.ok(fast.turnExtraTried[i] <= (width - rank) * fast.turnExtraNodes[i])
    }
  }
  for (const interval of [32, 64]) {
    const stepped = search(...duelPresets.get('catboost-wide8-step' + interval).flags)
    assert.ok(stepped.turnExtraNodes[0] > 0)
    assert.equal(stepped.turnExtraNodes[1], 0)
  }
  for (const flags of [['--duel-turn-beam', '8'], ['--duel-adaptive', '--duel-turn-pace', '32'],
    ['--duel-layered', '--duel-turn-pace', '0'], ['--duel-layered', '--duel-turn-pace', 'fast', '--duel-turn-pace', '64'],
    ['--duel-layered', '--duel-turn-beam', '17'],
    ['--duel-layered', '--duel-first-turn-only'],
    ['--duel-layered', '--duel-next-round-only'],
    [...duelPresets.get('catboost-double8').flags, '--duel-first-turn-only'],
    [...duelPresets.get('catboost-first8').flags, '--duel-next-round-only'],
    [...duelPresets.get('catboost-first8').flags, '--duel-first-turn-only'],
    ['--duel-layered', '--duel-turn-beam', '4', '--duel-turn-beam', '8']])
    assert.equal(run(...flags).status, 1)
})
test('Adaptive future turns expand the beam and actually sample the added complete lines', () => {
  const input = '2 135 1 2 0 0\n'
  const run = (count, ...flags) => {
    const { status, stdout } = spawnSync(bin, ['--fixed-simulations', String(count), '--search-stats', ...flags],
      { input, encoding: 'utf8' })
    assert.equal(status, 0)
    const { choice, actions, searchStats: stats } = JSON.parse(stdout)
    assert.ok(choice >= 0 && choice < actions.length)
    assert.equal(stats.simulations, count)
    assert.deepEqual(stats.turnPlan, [])
    return { choice, stats }
  }
  const adaptive = duelPresets.get('catboost-adaptive').flags
  const reviewed = duelPresets.get('catboost-adaptive-review').flags
  const baseline = run(2048, '--duel-layered').stats
  assert.deepEqual(baseline.turnBeamNodes, [0, 0, 0, 0])
  assert.equal(run(1, ...adaptive).choice, run(1, '--duel-layered').choice)
  assert.deepEqual(run(31, ...adaptive).stats.turnBeamNodes.slice(1), [0, 0, 0])
  const { stats } = run(98304, ...reviewed)
  assert.equal(stats.rootVisited, baseline.rootMoves)
  assert.equal(stats.rootMoves, baseline.rootMoves)
  const { turnBeamNodes: nodes, turnBeamAdded: added, turnBeamTried: tried, turnBeamLeaders: leaders } = stats
  for (let i = 0; i < 4; i++) {
    assert.ok(nodes[i] > 0 && (i === 0 || nodes[i] <= nodes[i - 1]))
    assert.ok(tried[i] > 0 && tried[i] <= added[i] && added[i] <= (4 << i) * nodes[i])
    assert.ok(leaders[i] <= tried[i])
  }
  assert.equal(leaders.reduce((sum, value) => sum + value, 0), nodes[1])
  assert.ok(leaders.slice(1).some(value => value > 0))
  assert.ok(run(2048, ...adaptive, '--duel-horizon', 'six').stats.turnBeamNodes[0] > 0)
  for (const extra of [adaptive, ['--duel-layered'], ['--duel-future-turns'], ['--duel-width-pct', '80'],
    ['--duel-search', 'v0.9']])
    assert.equal(spawnSync(bin, [...adaptive, ...extra], { input }).status, 1)
  for (const invalid of ['3 135 1 2 0 0\n', '2 135 1 1 0 0\n'])
    assert.equal(spawnSync(bin, adaptive, { input: invalid }).status, 1)
})
test('v0.4 accepts separate time budgets and rejects malformed limits', () => {
  function run(...args) {
    return spawnSync(bin, ['--duel-search', 'v0.4', '--budget-ms', ...args], {
      input: '2 135 1 2 0 0\n', encoding: 'utf8',
    })
  }
  for (const ms of ['0', '-1', '5ms', '30001']) assert.equal(run(ms).status, 1)
  assert.equal(run('5', '--budget-ms', '6').status, 1)
  assert.equal(run('5', '--fixed-simulations', '1024').status, 1)
  for (const ms of [1000, 2000]) {
    const start = performance.now()
    const result = run(String(ms))
    const elapsed = performance.now() - start
    assert.equal(result.status, 0)
    const { actions, choice } = JSON.parse(result.stdout)
    assert.ok(actions[choice])
    assert.ok(elapsed >= ms - 20 && elapsed < ms + 750, `Expected ${ms} ms, got ${elapsed} ms`)
  }
})
test('The 50-game series balances maps, swaps seats and keeps scores in budget order', () => {
  const { boards } = twoPlayerSnapshot(1)
  const first = 140001
  const openings = Array.from({ length: 25 }, (_, i) => openingFor(first + i, boards, first))
  for (const { map, castle } of openings) assert.equal(boards[map - 1][castle][3], 0)
  assert.equal(new Set(openings.map(({ map, castle }) => map + '/' + castle)).size, 25)
  for (const offset of [0, 9, 18]) {
    const block = openings.slice(offset, offset + 9)
    assert.equal(new Set(block.map(o => o.map)).size, block.length)
  }
  const state = {
    log: [[0, 1, 1, 2, 'A'], [1, 1, 1, 4, 'B'], [0, 1, 2, 6, 'C']],
    active: 1, players: [{ score: 8 }, { score: 4 }], finished: false, phase: 1, round: 2,
  }
  const labels = ['2s', '1s']
  const game1 = scoreboardPosition(state, 1, first, seatsFor(1), labels)
  const game2 = scoreboardPosition(state, 2, first, seatsFor(2), labels)
  assert.deepEqual(game1.scores, [8, 4])
  assert.deepEqual(game2.scores, [4, 8])
  assert.equal(game1.active, 1)
  assert.equal(game2.active, 0)
  assert.deepEqual(game2.roundScores.slice(0, 2), [[4, 2], [4, 8]])
  assert.equal(game2.lastMove, '1s · C')
  assert.equal(game2.knowledgeScores, undefined)
  state.finished = true
  state.players[0].finalPoints = [1, 2, 3, 4]
  state.players[1].finalPoints = [0, 1, 0, 3]
  assert.deepEqual(scoreboardPosition(state, 2, first, seatsFor(2), labels).knowledgeScores, [3, 4])
})
test('Castle series swaps only the policies, including when the random site matches the expert', async () => {
  const seed = 57, engine = { level: 2 }
  const shared = { map: 4, castle: 13 }
  const original = await engineSnapshot(bin, seed, [], shared, engine, false)
  assert.equal(original.active, 1)
  for (const game of [1, 2]) {
    const [expert, random] = seatsFor(game)
    const opening = await castleOpening(bin, seed, shared, expert)
    const state = await engineSnapshot(bin, seed, [], opening, engine, false)
    assert.equal(opening.firstSeat, original.active)
    assert.equal(opening.castles[expert], expert === original.active ? 23 : 13)
    assert.equal(opening.castles[random], shared.castle)
    assert.deepEqual(state.players.map(p => p.estate.findIndex(Boolean)), opening.castles)
    assert.deepEqual(state.depots, original.depots)
    assert.deepEqual(state.phaseGoods, original.phaseGoods)
    assert.equal(state.white, original.white)
    assert.deepEqual(state.players.map(p => p.dice), original.players.map(p => p.dice))
    assert.deepEqual(state.players[random], original.players[random])
  }
})
test('Expert budget matches keep both castles fixed by turn order when budgets swap seats', async () => {
  for (const seed of [5, 57]) {
    const shared = { map: 4, castle: 0 }
    const opening = await castleOpening(bin, seed, shared, 'both')
    const initial = await engineSnapshot(bin, seed, [], opening, { level: 2 }, false)
    assert.equal(opening.firstSeat, initial.active)
    assert.deepEqual(initial.order.map(seat => opening.castles[seat]), [23, 13])
    assert.deepEqual(initial.players.map(p => p.estate.findIndex(Boolean)), opening.castles)
    const budgetStarts = [1, 2].map(game => opening.castles[seatsFor(game)[0]])
    assert.deepEqual(budgetStarts.sort((a, b) => a - b), [13, 23])
  }
})
test('Two-player AI hints preserve the position and their chosen actions can be replayed', () => {
  const state = twoPlayerSnapshot(135)
  const { choice: initialChoice, ...original } = state
  assert.equal(initialChoice, -1)
  for (const level of [1, 2, 3, 4]) {
    const { choice, ...hint } = call(1, [], [0], level, 2).data
    assert.ok(choice >= 0 && choice < state.actions.length)
    assert.deepEqual(hint, original)
    const appliedHint = twoPlayerSnapshot(135, [choice])
    assert.equal(appliedHint.log[0][4], state.actions[choice].label)

    const auto = call(2, [], [0], level, 2).data
    if (level === 1 || level === 3) assert.equal(auto.choice, choice)
    assert.deepEqual({ ...auto, choice: -1 }, twoPlayerSnapshot(135, [auto.choice]))
  }
})
test('Manual and AI action histories give the same board, score and log', () => {
  const auto = call(2).data
  const manual = call(0, [auto.choice]).data
  assert.deepEqual({ ...auto, choice: -1 }, manual)
  assert.equal(manual.log.length, 1)
  assert.equal(call(0, [999999]).status, 1)
})
test('Each seat can choose a different estate and starting castle', () => {
  const boards = call(0).data.boards
  assert.equal(boards.length, 9)
  const maps = [2, 6, 9],
    castles = maps.map((m) => boards[m - 1].findIndex((c) => c[3] === 0))
  const custom = call(0, [], [1, ...maps, ...castles])
  assert.equal(custom.status, 0)
  for (const [seat, p] of custom.data.players.entries()) {
    assert.equal(p.map, maps[seat])
    assert.equal(p.estate[castles[seat]].color, 0)
  }
})
test('Expert castle picks follow the initial turn order on all nine estates', () => {
  const first = [19, 22, 33, 24, 32, 19, 35, 32, 35]
  const second = [19, 22, 33, 14, 32, 3, 35, 6, 21]
  for (const [seed, leader] of [[5, 0], [57, 1]]) {
    for (let map = 1; map <= 9; ++map) {
      const { status, data } = call(0, [], [1, map, map, -2, -2], 1, 2, seed)
      assert.equal(status, 0)
      assert.equal(data.active, leader)
      const sites = [first[map - 1] - 1, second[map - 1] - 1]
      assert.deepEqual(data.expertStarts[map - 1], sites)
      assert.deepEqual(data.order.map((seat) => data.players[seat].estate.findIndex(Boolean)), sites)
    }
  }
})
test('Expert picks coexist with manual and default sites and replay without extra draws', () => {
  // Seat 1 moves first. Both seats must use their own map and their actual position.
  for (const [requested, resolved] of [
    [[-2, -2], [13, 34]],
    [[0, -2], [0, 34]],
    [[-2, 15], [13, 15]],
    [[-1, -2], [-1, 34]],
  ]) {
    const replay = (sites) => call(0, [0], [1, 4, 9, ...sites], 2, 2, 57)
    const actual = replay(requested)
    assert.equal(actual.status, 0)
    assert.deepEqual(actual, replay(resolved))
  }
  const position = call(0, [], [1, 1, 6, -1, -2], 2, 2, 971).data
  assert.equal(position.players[0].estate.findIndex(Boolean), 18)
  assert.equal(position.players[1].estate.findIndex(Boolean), 18)
  assert.equal(call(0, [], [1, 1, 6, -1, -3], 2, 2).status, 1)
  assert.equal(call(0, [], [1, 1, 6, 5, -1, -2, -1], 2, 3).status, 1)
})
test('Expanded setup preserves classic replays and uses all 18 layouts', () => {
  const classic = call(0, [0, 0], [0], 1, 2).data
  const current = call(0, [0, 0], [2, 0, 1, 1, -1, -1], 1, 2).data
  assert.deepEqual(current.boardLabels.slice(9), ['10a', '10b', '10c', '10d', '10e', '10f', '10g', '10h', '14'])
  assert.equal(current.boards.length, 18)
  assert.ok(current.boards.every(board => board.length === 37))
  for (const key of ['boards', 'boardLabels', 'expertStarts']) current[key] = current[key].slice(0, 9)
  assert.deepEqual(current, classic)
  for (const config of [[2, 8, 1, 1, -1, -1], [2, 0, 19, 1, -1, -1]]) {
    assert.equal(call(0, [], config, 1, 2).status, 1)
  }
})
test('Module flags, mixed layouts and AI actions survive replay', () => {
  for (let mask = 0; mask < 8; mask++) {
    const config = [2, mask, 10, 18, -1, -2]
    const { status, data } = call(0, [], config, 1, 2)
    assert.equal(status, 0)
    assert.deepEqual(data.expansions, { tiles: !!(mask & 1), whiteCastles: !!(mask & 2), inns: !!(mask & 4) })
    assert.deepEqual(data.players.map(p => p.map), [10, 18])
    assert.equal(data.depots[6].filter(t => t.color === 6).length, Number(data.expansions.inns))
    const { choice, ...after } = call(2, [], config, 1, 2).data
    assert.ok(data.actions[choice])
    assert.deepEqual({ choice: -1, ...after }, call(0, [choice], config, 1, 2).data)
  }
})
test('Only building-scoring knowledge tiles link to the matching building artwork', () => {
  const seen = new Map()
  // Together these openings expose every building-scoring tile, including the white castle.
  for (const seed of [3, 4, 8, 12, 15, 20, 33, 35, 38]) {
    const { depots } = call(0, [], [2, 3, 1, 1, -1, -1], 1, 2, seed).data
    for (const tile of depots.flat()) {
      if (tile.scoringBuilding) seen.set(tile.name, tile.scoringBuilding)
      else assert.doesNotMatch(tile.desc, /终局时，庄园内每座/)
    }
  }
  assert.deepEqual(Object.fromEntries(seen), {
    '知识 16': 1, '知识 17': 8, '知识 18': 2, '知识 19': 3, '知识 20': 4,
    '知识 21': 5, '知识 22': 6, '知识 23': 7, '知识 29': 9,
  })
})
test('Unbought inns share one market position with the actual engine index', () => {
  const state = call(0, [], [2, 4, 1, 1, -1, -1], 1, 2).data
  const stock = state.depots[6]
  const index = stock.length - 1
  stock.push(stock[index], stock[index])
  const html = market(state, 0, true)
  assert.match(html, /黑市 · 客栈 ×3/)
  assert.ok(html.includes(`data-cmd="depot:6:${index}"`))
  assert.equal(html.match(/data-cmd="depot:6:/g).length, index + 1)
})
test('Expansion tiles and the legacy inn use their matching local WebP faces', () => {
  for (const [key, tile] of [
    ['a5-2', { color: 3, kind: 5, count: 2 }],
    ['b9', { color: 4, kind: 9 }],
    ['b10', { color: 4, kind: 10 }],
    ['k27', { color: 5, kind: 27 }],
    ['k28', { color: 5, kind: 28 }],
    ['k29', { color: 5, kind: 29 }],
    ['inn', { color: 6 }],
  ]) {
    const file = `assets/tiles/${key}.webp`
    assert.ok(art(tile).includes(`src="${file}"`), key)
    assert.ok(existsSync(new URL('../web/' + file, import.meta.url)), file)
  }
})
test('All 49 classic tile faces resolve to local artwork', () => {
  const tiles = [{ color: 0 }, { color: 1 }, { color: 2 }]
  for (let kind = 1; kind <= 4; kind++)
    for (let count = 2; count <= 4; count++)
      tiles.push({ color: 3, kind, count })
  for (let kind = 1; kind <= 8; kind++) tiles.push({ color: 4, kind })
  for (let kind = 1; kind <= 26; kind++) tiles.push({ color: 5, kind })
  for (const tile of tiles) {
    const [, file] = art(tile).match(/src="([^"]+)"/)
    assert.ok(existsSync(new URL('../web/' + file, import.meta.url)), file)
  }
})

test('Clicking a warehouse and then its destination spends the two selected dice in order', () => {
  const state = twoPlayerSnapshot(5)
  const warehouse = state.depots[0][0]
  assert.equal(warehouse.name, '仓库')
  const take = depotTileActions(state, 0, 0, 0)
  assert.equal(take.length, 1)
  const held = twoPlayerSnapshot(5, take)
  assert.deepEqual(held.players[0].storage, [warehouse])
  assert.deepEqual(held.players[0].used, [1, 0])
  assert.deepEqual(depotTileActions(held, 0, 0, 0), [])
  const cell = 11
  assert.equal(decisionHints(held, 1, true, 0).cells[cell].tone, 'ready')
  const place = held.actions.findIndex(
    (a) => a.kind === 'place' && a.tile === 0 && a.cell === cell && a.die === 1,
  )
  assert.notEqual(place, -1)
  const built = twoPlayerSnapshot(5, [...take, place])
  assert.deepEqual(built.players[0].estate[cell], warehouse)
  assert.deepEqual(built.players[0].storage, [])
  assert.deepEqual(built.players[0].used, [1, 1])
  assert.equal(built.effect, 2)
  const preview = held.actions[place].preview
  assert.equal(preview.effect, built.effect)
  assert.equal(preview.score, built.players[0].score)
  assert.equal(preview.area, 1)
  assert.equal(preview.phase, 10)
  assert.equal(preview.hasBonus, 1)
  assert.ok(built.actions.some((a) => a.kind === 'sell' && a.die === -1))
})

test('Acquisition previews use only the new tile and remaining dice and workers', () => {
  for (const [seed, history] of [
    [5, []], [8, []], [2, [5, 1]], [317, [3, 5, 12, 14, 2]],
    [317, [3, 5, 12, 14, 2, 2, 8, 14, 14]],
    [317, [3, 5, 12, 14, 2, 2, 8, 14, 14, 27, 4, 1, 12, 12, 12]],
  ]) {
    const state = twoPlayerSnapshot(seed, history)
    const player = state.players[state.active]
    for (const [index, action] of state.actions.entries()) {
      if (!['take', 'buy'].includes(action.kind)) continue
      const next = twoPlayerSnapshot(seed, [...history, index])
      const slot = action.discard < 0 ? player.storage.length : action.discard
      const sameTurn = next.active === state.active && next.round === state.round && next.phase === state.phase
      const expected = sameTurn ? next.actions
        .filter(move => move.kind === 'place' && move.tile === slot)
        .map(({ die, cell, workers }) => ({ die, cell, workers })) : []
      assert.deepEqual(action.preview.builds, expected)
    }
  }
})

test('A full reserve offers every replacement slot and limits building highlights to the selected tile', () => {
  // Take two tiles, let the opponent recruit twice, then take a third tile.
  const history = [0, 2, 9, 12, 1]
  const state = twoPlayerSnapshot(5, history)
  const player = state.players[0]
  assert.deepEqual(
    player.storage.map((t) => t.name),
    ['仓库', '牛 ×3', '知识 16'],
  )
  const die = 1
  const candidates = depotTileActions(state, die, 0, 0)
  assert.deepEqual(
    candidates.map((i) => state.actions[i].discard),
    [0, 1, 2],
  )
  const replacement = state.depots[0][0]
  const replaced = twoPlayerSnapshot(5, [...history, candidates[1]])
  assert.deepEqual(replaced.players[0].storage, [
    player.storage[0],
    replacement,
    player.storage[2],
  ])
  assert.equal(replaced.players[0].workers, player.workers - 1)

  const knowledge = decisionHints(state, die, true, 2)
  assert.equal(knowledge.cells[12].tone, 'adjust')
  assert.equal(knowledge.cells[12].workers, 1)
  const warehouse = decisionHints(state, die, true, 0)
  assert.ok(
    warehouse.cells.every((cell) => cell.workers === null && !cell.sameFace),
  )
})

test('A workshop offers a free depot tile after both dice are spent', () => {
  // Take the workshop with a worker, then build it with the remaining die.
  const history = [5, 1]
  const state = twoPlayerSnapshot(2, history)
  assert.equal(state.effect, 3)
  assert.deepEqual(state.players[0].used, [1, 1])
  const choices = depotTileActions(state, 1, 0, 0)
  assert.equal(choices.length, 1)
  const free = state.actions[choices[0]]
  assert.equal(free.kind, 'take')
  assert.equal(free.die, -1)
  assert.equal(free.workers, 0)
  const next = twoPlayerSnapshot(2, [...history, ...choices])
  assert.deepEqual(next.players[0].storage, [state.depots[0][0]])
})
