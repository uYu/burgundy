import { test } from 'node:test'
import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { build } from '../scripts/build.mjs'
import { openingFor, scoreboardPosition, seatsFor } from '../scripts/duel-utils.mjs'
import { decisionHints, depotTileActions } from '../web/decision.js'
import { art } from '../web/view.js'
import { existsSync } from 'node:fs'

const bin = build()
function call(
  mode,
  history = [],
  config = [0],
  level = 1,
  players = 3,
  seed = 135,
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
  const { status, stdout } = spawnSync(bin, [], {
    input: args.join(' ') + '\n',
    encoding: 'utf8',
  })
  return { status, data: JSON.parse(stdout) }
}
function twoPlayerSnapshot(seed, history = []) {
  const { status, data } = call(0, history, [0], 1, 2, seed)
  assert.equal(status, 0)
  return data
}
test('Duel versions accept a shared simulation cap and reject unknown versions', () => {
  const input = '2 135 1 2 0 0\n'
  const search = (...args) => {
    const { status, stdout } = spawnSync(bin, ['--fixed-simulations', '1024', ...args], { input, encoding: 'utf8' })
    return { status, data: JSON.parse(stdout) }
  }
  const defaultChoice = search().data.choice
  for (const version of ['v1', 'v2', 'v3', 'v0.4', 'v0.5']) {
    const { status, data } = search('--duel-search', version)
    assert.equal(status, 0)
    assert.ok(data.actions[data.choice])
    if (version === 'v0.4') assert.equal(data.choice, defaultChoice)
  }
  assert.equal(search('--duel-search', 'v4').data.choice, defaultChoice)
  assert.equal(search('--budget-ms', '1000').status, 1)
  assert.equal(search('--duel-search', 'invalid').status, 1)
  assert.equal(search('--duel-search').status, 1)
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
test('Opening search depends only on the map and replays with explicit sites', () => {
  const start = (p) => p.estate.findIndex(Boolean)
  const pair = call(0, [], [1, 6, 6, -2, -2], 2, 2, 57).data
  const site = start(pair.players[0])
  assert.equal(pair.boards[5][site][3], 0)
  assert.equal(start(pair.players[1]), site)
  const position = call(0, [], [1, 1, 6, -1, -2], 2, 2, 971).data
  assert.equal(start(position.players[0]), 18)
  assert.equal(start(position.players[1]), site)
  assert.deepEqual(call(0, [], [1, 1, 6, -1, site], 2, 2, 971).data, position)
  assert.equal(call(0, [], [1, 1, 6, -1, -3], 2, 2).status, 1)
  assert.equal(call(0, [], [1, 1, 6, 5, -1, -2, -1], 2, 3).status, 1)
})
test('All 49 tile faces resolve to local artwork', () => {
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
  assert.ok(built.actions.some((a) => a.kind === 'sell' && a.die === -1))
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
