import assert from 'node:assert/strict'
import { test } from 'node:test'
import { decisionHints } from '../web/decision.js'
import { cargoConfirmation, cargoDetails, cargoOptions, cargoPicker } from '../web/cargo.js'
import { followUp, noPlacementReason, placementReason } from '../web/preview.js'
import { board, estate, hero, market, phaseSupply, seats, turn } from '../web/view.js'

function example() {
  const layout = [2, 3, 2, 5, 6].map((face, i) => [i, 0, face, 0])
  const player = {
    map: 1,
    estate: [null, null, null, null, { color: 0, name: '城堡' }],
    used: [0, 0],
    dice: [2, 5],
    silver: 2,
    workers: 1,
    storage: [],
    goods: [0, 0, 0, 0, 0, 0],
    sold: [0, 0, 0, 0, 0, 0],
    score: 0,
    ships: 0,
  }
  return {
    active: 0,
    finished: false,
    effect: 0,
    players: [player, { ...player }],
    boards: [layout],
    depots: Array.from({ length: 7 }, () => []),
    depotGoods: Array.from({ length: 6 }, () => Array(6).fill(0)),
    actions: [
      { kind: 'take', die: 0, depot: 1, workers: 0 },
      { kind: 'take', die: 0, depot: 2, workers: 1 },
      { kind: 'take', die: 1, depot: 4, workers: 0 },
      { kind: 'buy', die: -1, depot: 0, workers: 2 },
      { kind: 'buy', die: -1, depot: 6, workers: 0 },
    ],
  }
}
test('Forecast counts distinct cells at the cheapest available cost across both dice', () => {
  const player = example().players[0]
  const prediction = followUp(player, { die: -1, preview: { builds: [
    { die: 0, cell: 1, workers: 1 }, { die: 1, cell: 1, workers: 0 }, { die: 1, cell: 2, workers: 1 },
  ] } })
  assert.equal(prediction.costs.size, 2)
  assert.equal(prediction.costs.get(1).workers, 0)
  assert.match(prediction.summary, /免工 1 格，调点 1 格/)
})

test('Blocked cells distinguish adjacency, building uniqueness and worker shortages', () => {
  const state = example()
  state.players[0].storage = [{ name: '银行', color: 4 }]
  state.boards[0].forEach(cell => { cell[3] = 4 })
  state.placementSites = [null, { allowed: [0] }, { allowed: [1], workers: [0, 2] }]
  assert.match(placementReason(state, 1, 0, 0), /未与已建地块相邻/)
  assert.match(placementReason(state, 1, 0, 1), /已有「银行」/)
  assert.match(placementReason(state, 1, 0, 2), /需 2 名工人，现有 1 名，还差 1 名/)
})

test('Inns fit any terrain, respect region limits and use the white die for worker hints', () => {
  const state = example()
  state.players[0].storage = [{ name: '客栈', color: 6 }]
  state.placementSites = [null, { allowed: [0] }, { allowed: [1], workers: [0, 3], whiteWorkers: 2 }]
  assert.match(placementReason(state, 0, 0, 1), /区域已有客栈/)
  assert.equal(placementReason(state, 0, 0, 2), '')
  state.effect = 8
  state.white = 4
  state.players[0].used = [1, 1]
  assert.match(noPlacementReason(state, -1, 0), /白骰 4 点调至 2 点需 2 名工人/)
})

test('The selected die highlights its own depot and same-number empty cells', () => {
  const s = example()
  const a = decisionHints(s, 0, true),
    b = decisionHints(s, 1, true)
  assert.equal(a.face, 2)
  assert.equal(a.depots[1].tone, 'ready')
  assert.equal(a.depots[1].sameFace, true)
  assert.deepEqual(a.depots[2], { tone: 'adjust', sameFace: false, workers: 1 })
  assert.equal(a.depots[4].tone, 'muted')
  assert.equal(
    a.depots[0].tone,
    'muted',
    'Independent worker purchase must not look like a die action',
  )
  assert.equal(a.depots[6].tone, 'neutral')
  assert.deepEqual(
    a.cells.map((h) => h.tone),
    ['match', 'muted', 'match', 'muted', 'neutral'],
  )
  assert.equal(b.face, 5)
  assert.equal(b.depots[4].tone, 'ready')
  assert.deepEqual(
    b.cells.map((h) => h.tone),
    ['muted', 'muted', 'muted', 'match', 'neutral'],
  )
})
test('Placement feedback distinguishes empty matching cells, legal placement, and worker cost', () => {
  const s = example()
  s.actions.push(
    { kind: 'place', die: 0, cell: 0, workers: 0 },
    { kind: 'place', die: 0, cell: 1, workers: 2 },
    { kind: 'place', die: 0, cell: 1, workers: 1 },
    { kind: 'place', die: 0, cell: 3, workers: 0 },
  )
  const { cells } = decisionHints(s, 0, true)
  assert.deepEqual(
    cells.map((h) => h.tone),
    ['ready', 'adjust', 'match', 'ready', 'neutral'],
  )
  assert.equal(cells[1].workers, 1)
  assert.equal(
    cells[3].sameFace,
    false,
    'Knowledge may give a free off-face placement',
  )
  assert.match(board(s, 0, 0, true), /花费 1 名工人可建造/)
  assert.doesNotMatch(board(s, 1, 0, true), /target-(?:ready|match|adjust)/)
  assert.doesNotMatch(
    board(s, 0, 0, true, true),
    /target-(?:ready|match|adjust)/,
  )
})
test('AI, completed games, spent dice, purchases and bonus actions have distinct guidance', () => {
  const s = example()
  assert.equal(decisionHints(s, 0, false).mode, 'idle')
  s.finished = true
  assert.equal(decisionHints(s, 0, true).mode, 'idle')
  s.finished = false
  s.players[0].used = [1, 0]
  assert.equal(decisionHints(s, 0, true).mode, 'idle')
  s.players[0].used = [1, 1]
  const purchase = decisionHints(s, 0, true)
  assert.equal(purchase.mode, 'purchase')
  assert.equal(purchase.depots[6].tone, 'ready')
  assert.deepEqual(purchase.depots[0], { tone: 'adjust', sameFace: false, workers: 2 })
  assert.ok(purchase.cells.every((h) => h.tone === 'neutral'))
  s.effect = 7
  s.actions = [{ kind: 'collect', die: -1, depot: 3, depot2: 4, mask: 1 }]
  s.depotGoods[4][0] = 2
  const ship = decisionHints(s, 0, true)
  assert.equal(ship.mode, 'bonus')
  assert.equal(ship.depots[4].tone, 'ready')
  assert.equal(ship.depots[3].tone, 'muted')
  s.effect = 6
  s.actions = [{ kind: 'place', die: -1, cell: 0, workers: 0 }]
  const hall = decisionHints(s, 0, true)
  assert.equal(hall.cells[0].tone, 'ready')
  assert.ok(hall.depots.every((h) => h.tone === 'neutral'))
})
test('Action panel labels selection, spent dice and the reason building is unavailable', () => {
  const s = example(),
    g = { humans: 1 }
  const initial = turn(s, g, 0, true, false)
  assert.match(initial, /已选中/)
  assert.match(initial, /可选/)
  assert.match(initial, /预备区为空/)
  s.players[0].used[0] = 1
  const next = turn(s, g, 1, true, false)
  assert.match(
    next,
    /aria-pressed="false" aria-label="第 1 枚骰子，2 点，已用"/,
  )
  assert.match(
    next,
    /aria-pressed="true" aria-label="第 2 枚骰子，5 点，已选中"/,
  )
  s.effect = 6
  assert.doesNotMatch(turn(s, g, 1, true, false), /aria-pressed="true"/)
})

test('The market moves its primary outline with the die and labels goods independently', () => {
  const s = example()
  s.depotGoods[5][0] = 1
  const marketTwo = market(s, 0, true)
  const marketFive = market(s, 1, true)
  assert.equal((marketTwo.match(/class="depot depot-match"/g) || []).length, 1)
  assert.match(marketTwo, /class="depot depot-match" aria-label="二号仓"/)
  assert.match(marketFive, /class="depot depot-match" aria-label="五号仓"/)
  assert.match(marketTwo, /class="cargo-label">货物<\/span>/)
  s.effect = 7
  s.actions = [{ kind: 'collect', die: -1, depot: 4, depot2: 5, mask: 1 }]
  const loading = market(s, 0, true)
  assert.match(loading, /data-cmd="cargo:5"/)
  assert.doesNotMatch(loading, /data-cmd="cargo:4"/)
})

test('An opponent estate is discoverable, inspectable and leads back to the active estate', () => {
  const s = example(),
    g = { humans: 1 }
  const roster = seats(s, g, 0)
  assert.match(roster, /aria-controls="estate-panel"/)
  assert.match(roster, /查看领地/)
  const viewingOpponent = seats(s, g, 1)
  assert.match(viewingOpponent, /data-cmd="seat:0"[^>]*aria-pressed="false"[^>]*aria-current="true"/)
  assert.match(viewingOpponent, /data-cmd="seat:1"[^>]*aria-pressed="true"/)
  assert.doesNotMatch(viewingOpponent, /data-cmd="seat:1"[^>]*aria-current=/)
  assert.doesNotMatch(seats({ ...s, finished: true }, g, 1), /aria-current=/)
  s.players[1].workers = 7
  const own = estate(s, g, 0, 0, true)
  assert.match(own, /<span>工人<\/span><b>1<\/b>/)
  const away = estate(s, g, 1, 0, true)
  assert.match(away, /<span>工人<\/span><b>7<\/b>/)
  assert.match(away, /菲利普的领地/)
  assert.match(away, /返回我的领地/)
  assert.doesNotMatch(away, /class="hex c\d target-(?:ready|match|adjust)/)
})

test('Adjacent depots offer unique shipments with quantities attributed to the actual sources', () => {
  const state = example()
  state.players[0].goods = [0, 1, 0, 1, 0, 0]
  state.depotGoods[5] = [0, 1, 2, 0, 0, 0]
  state.depotGoods[0] = [0, 2, 0, 0, 1, 0]
  state.actions = [
    { kind: 'collect', depot: 4, depot2: 5, mask: 6 },
    { kind: 'collect', depot: 5, depot2: -1, mask: 6 },
    { kind: 'collect', depot: 5, depot2: 0, mask: 6 },
    { kind: 'collect', depot: 5, depot2: 0, mask: 18 },
  ]
  const options = cargoOptions(state)
  assert.deepEqual(options.map(option => option.index), [1, 2, 3])
  assert.deepEqual(options[1].goods, [0, 3, 2, 0, 0, 0])
  assert.match(cargoPicker(state), /6 \+ 1 号仓/)
  const preview = cargoConfirmation(state, 2, false)
  assert.match(preview, /6 号仓取 2号×1、3号×2/)
  assert.match(preview, /1 号仓取 2号×2，留下 5号×1/)
  assert.match(preview, /装船后 3 \/ 3 种 · 2号×4、3号×2、4号×1/)
})

test('Ship markers use current track rank even on a tie, and supply follows the phase and round', () => {
  const s = example()
  const g = { count: 2, humans: 1 }
  Object.assign(s, { phase: 2, round: 3, white: 6, phaseGoods: [3, 2, 4, 2, 1], track: [1, 0], order: [0, 1] })
  s.boards[0][0][3] = 1
  s.players.forEach(p => { p.ships = 1 })
  const html = hero(s, g) + market(s, 0, true, undefined, g)
  assert.match(html, /第 8 轮/)
  assert.match(html, /B 阶段 · 3\/5 轮/)
  assert.deepEqual([...html.matchAll(/aria-label="([^"]+)，船轨第 (\d+) 格，顺位第 (\d+)"/g)].map(m => m.slice(1)), [
    ['菲利普', '1', '1'], ['你', '1', '2'],
  ])
  assert.deepEqual([...html.matchAll(/class="track-stop"><\/span><span class="ship-marker s(\d)" data-ship-seat="(\d)"/g)].map(m => m.slice(1)), [
    ['1', '1'], ['0', '0'],
  ])
  assert.match(html, /B 阶段货物点数/)
  assert.match(html, /class="track-gap">同格先行</)
  assert.match(html, /class="track-name">菲利普</)
  s.players[1].ships = 0
  s.track = [0, 1]
  const ahead = hero(s, g)
  assert.match(ahead, /class="track-gap">领先 1 格</)
  assert.match(ahead, /class="track-gap">落后 1 格</)
  assert.match(html, /本轮投入 6 号仓/)
  assert.match(html, /本轮白骰 6 点[^>]*>白骰<span class="die mini white-roll"[^>]*data-face="6"/)
  for (const compact of [true, false]) {
    const row = phaseSupply(s, compact)
    assert.deepEqual([...row.matchAll(/第 (\d) 轮货物 (\d) 点，(已投|本轮|待投)/g)].map(m => m.slice(1)), [
      ['1', '4', '已投'], ['2', '3', '已投'], ['3', '5', '本轮'], ['4', '3', '待投'], ['5', '2', '待投'],
    ])
    assert.deepEqual([...row.matchAll(/<b>(\d)点<\/b>/g)].map(m => Number(m[1])), [4, 3, 5, 3, 2])
    assert.match(row, /<small>本轮<\/small>.*<b>5点<\/b>/)
  }
  Object.assign(s, { phase: 3, round: 1, phaseGoods: [0, 1, 2, 3, 4] })
  const newPhase = market(s, 0, true, undefined, g)
  assert.match(newPhase, /C 阶段货物点数/)
  assert.match(newPhase, /第 1 轮货物 1 点，本轮/)
  assert.doesNotMatch(newPhase, /点，已投/)
  s.round = 5
  assert.doesNotMatch(phaseSupply(s, true), /待投/)
})

test('Compact tables show the white die and a single ship marker per player in live rank order', () => {
  for (const count of [2, 3, 4]) for (const location of ['market', 'status']) {
    const s = example()
    const g = { count, humans: count }
    s.order = Array.from({ length: count }, (_, id) => id)
    s.track = [...s.order].reverse()
    s.players = s.order.map(id => ({ ...s.players[0], ships: id ? 2 : 0 }))
    Object.assign(s, { white: 4, phase: 1, round: 2, phaseGoods: [1, 2, 3, 4, 5] })
    const html = hero(s, g, null, '', location) + market(s, 0, true, undefined, g, location)
    assert.match(html, /class="white-die".*data-face="4"/)
    assert.match(html, /class="ship-track ship-summary">船轨/)
    assert.deepEqual([...html.matchAll(/data-ship-seat="(\d)" aria-label="[^"]+，船轨第 (\d+) 格，顺位第 (\d+)"/g)].map(m => m.slice(1).map(Number)),
      s.track.map((id, rank) => [id, s.players[id].ships, rank + 1]))
    assert.equal((html.match(/data-ship-seat=/g) || []).length, count)
  }
})

test('The market explains how to inspect a tile and keeps full cargo details behind the quantity', () => {
  const state = example()
  state.depotGoods[0] = [1, 0, 0, 0, 0, 0]
  state.depotGoods[5] = [1, 1, 2, 1, 2, 1]
  const html = market(state, 0, true)
  assert.match(html, /查看地块效果/)
  assert.match(html, /点六角地块看效果/)
  assert.match(html, /data-cmd="explain-cargo:5" data-total="8"/)
  const details = cargoDetails(state, 5)
  assert.match(details, /<section aria-current="true">\s*<strong>6 号仓/)
  assert.ok(details.indexOf('6 号仓') < details.indexOf('1 号仓'))
  assert.match(details, /5 号货物，共 2 枚/)
  assert.equal(details.match(/class="good-tag"/g).length, 7)
})

test('Depot goods show quantity alone and retain accessible identities while loading', () => {
  const state = example()
  Object.assign(state, { phase: 1, round: 1, white: 1, phaseGoods: [0, 1, 2, 3, 4] })
  state.depotGoods[0] = [0, 1, 2, 0, 0, 1]
  for (const loading of [false, true]) {
    if (loading) {
      state.effect = 7
      state.actions = [{ kind: 'collect', die: -1, depot: 0, depot2: -1, mask: 38 }]
    }
    const html = market(state, 0, true)
    assert.equal(html.includes('load-cargo'), loading)
    assert.doesNotMatch(html, /class="good-type"/)
    assert.match(html, /aria-label="3 号货物，共 2 枚"/)
    assert.match(html, /×2/)
  }
})

test('Market, reserve and built tiles expose their own rule text for hover and focus', () => {
  const s = example()
  const warehouse = {
    color: 4,
    kind: 1,
    name: '仓库',
    desc: '可立即售出仓储中任意一种货物，按整叠计分并获得银币。',
  }
  const knowledge = {
    color: 5,
    kind: 23,
    name: '知识 23',
    scoringBuilding: 7,
    desc: '终局时，庄园内每座市政厅得 4 分。',
  }
  s.depots[5] = [warehouse]
  s.depots[6] = [knowledge]
  s.players[0].storage = [knowledge]
  s.players[0].estate[0] = warehouse
  s.players[0].estate[1] = knowledge
  const supply = market(s, 0, true)
  assert.equal((supply.match(/class="depot-vacant"/g) || []).length, 11)
  assert.match(supply, /data-knowledge="23"/)
  for (const [html, cmd, tile] of [
    [supply, 'depot:5:0', warehouse],
    [supply, 'depot:6:0', knowledge],
    [estate(s, { humans: 1 }, 0, 0, true), 'storage:0', knowledge],
    [board(s, 0, 0, true), 'cell:0', warehouse],
    [board(s, 0, 0, true), 'cell:1', knowledge],
  ]) {
    const button = html.match(
      new RegExp('<button[^>]*data-cmd="' + cmd + '"[^>]*>'),
    )?.[0]
    assert.ok(button?.includes(`data-tile-name="${tile.name}"`))
    assert.ok(button.includes(`aria-description="${tile.desc}"`))
    assert.equal(button.includes('data-scoring-building="7"'), tile === knowledge)
    assert.doesNotMatch(button, / title=/)
  }
})
