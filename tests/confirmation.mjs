import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { setImmediate as nextTurn } from 'node:timers/promises'
import { test } from 'node:test'
import { build } from '../scripts/build.mjs'
import { guide } from '../web/guide.js'
import { art } from '../web/view.js'

// Extract one rendered element, including nested elements of the same type.
function region(html, id) {
  const opening = new RegExp(`<(\\w+)\\b[^>]*\\bid="${id}"[^>]*>`, 'g')
  const openings = [...html.matchAll(opening)]
  assert.equal(openings.length, 1, `Expected one #${id}`)
  const [start] = openings
  const tags = new RegExp(`</?${start[1]}\\b[^>]*>`, 'g')
  tags.lastIndex = start.index
  let depth = 0
  let match
  while ((match = tags.exec(html))) {
    depth += match[0].startsWith('</') ? -1 : 1
    if (!depth) return html.slice(start.index, tags.lastIndex)
  }
  assert.fail(`Unclosed #${id}`)
}

let fixtureId = 0
async function loadTable(seed = 5, history = [], config = {}, wide = false) {
  const binary = build()
  let save = { version: 1, count: 2, humans: 2, seed, level: 1, history, ...config }
  const requests = []
  let state, handleClick

  // The real app renders its controls and installs one delegated click handler.
  // Layout, pointer events and focus have no bearing on the action history.
  const surface = {
    addEventListener() {},
    setAttribute() {},
    focus() {},
    scrollIntoView() {},
    classList: { add() {}, remove() {} },
    querySelector() {
      return surface
    },
    querySelectorAll() {
      return []
    },
  }
  const app = { ...surface, innerHTML: '' }
  const dialog = { ...surface, showModal() { this.open = true }, close() { this.open = false } }
  const content = { ...surface, innerHTML: '' }
  const form = {
    ...surface, count: { value: save.count }, humans: { value: save.humans },
    level: { value: save.level }, elements: { tilePack: { checked: false } },
  }
  const document = {
    querySelector: (selector) => ({
      '#app': app, '#dialog': dialog, '#dialog-content': content, '#new-form': form,
    }[selector] ?? surface),
    addEventListener(type, listener) {
      if (type === 'click') handleClick = listener
    },
  }
  Object.defineProperties(globalThis, {
    document: { configurable: true, value: document },
    window: { configurable: true, value: {
      ...surface,
      matchMedia: () => ({ matches: wide, addEventListener() {} }),
    } },
    localStorage: {
      configurable: true,
      value: {
        getItem: () => JSON.stringify(save),
        setItem: (_, value) => {
          save = JSON.parse(value)
        },
      },
    },
    fetch: {
      configurable: true,
      value: async (_, options) => {
        const request = JSON.parse(options.body)
        const { history, mode, level } = request
        requests.push(request)
        const flags = request.expansions
        const mask = (flags?.tiles ? 1 : 0) | (flags?.whiteCastles ? 2 : 0) | (flags?.inns ? 4 : 0)
        const setup = flags || request.maps ? [2, mask,
          ...(request.maps ?? Array(request.count).fill(1)),
          ...(request.castles ?? Array(request.count).fill(-1))] : [0]
        const args = [request.count, request.seed, mode, level, history.length, ...history, ...setup]
        state = JSON.parse(
          execFileSync(binary, { input: args.join(' ') + '\n' }),
        )
        return { ok: true, json: async () => state }
      },
    },
  })
  await import(`../web/app.js?fixture=${++fixtureId}`)
  await nextTurn()

  function button(cmd) {
    assert.ok(
      app.innerHTML.includes(`data-cmd="${cmd}"`),
      `Expected control ${cmd}`,
    )
    const element = { ...surface, dataset: { cmd } }
    return () => handleClick({ detail: 1, target: { closest: () => element } })
  }

  function step() {
    const panel = region(app.innerHTML, 'action-panel')
    const html = region(app.innerHTML, 'action-step')
    assert.ok(panel.includes(html))
    const outside = app.innerHTML.replace(html, '')
    assert.doesNotMatch(
      outside,
      /data-cmd="(?:kind:|play:|pay:|hint"|confirm-action|cancel-confirmation|cancel-placement)/,
    )
    assert.doesNotMatch(
      outside,
      /class="[^"]*\b(?:action-confirmation|table-choice|placement-prompt)\b/,
    )
    return html
  }

  function click(cmd) {
    button(cmd)()
  }

  function cancelChoice() {
    if (step().includes('data-cmd="cancel-placement"'))
      click('cancel-placement')
  }

  function pickPayment(kind) {
    const methods = [...step().matchAll(/data-cmd="pay:(\d+)"/g)].map(
      ([, index]) => Number(index),
    )
    assert.deepEqual(
      methods.map((index) => state.actions[index].kind).sort(),
      ['buy', 'take'],
    )
    click('pay:' + methods.find((index) => state.actions[index].kind === kind))
  }

  async function confirmMove(kind, select) {
    const before = structuredClone(save)
    const count = requests.length
    select()
    assert.match(step(), /data-cmd="confirm-action"/)
    click('cancel-confirmation')
    assert.doesNotMatch(app.innerHTML, /data-cmd="confirm-action"/)
    assert.deepEqual(save, before)
    assert.equal(requests.length, count)
    cancelChoice()
    select()
    assert.deepEqual(save, before)
    assert.equal(requests.length, count)
    const actions = state.actions
    const confirm = button('confirm-action')
    confirm()
    confirm()
    await nextTurn()
    assert.equal(requests.length, count + 1)
    const index = save.history.at(-1)
    assert.deepEqual(save.history, [...before.history, index])
    assert.equal(actions[index].kind, kind)
    assert.doesNotMatch(app.innerHTML, /data-cmd="confirm-action"/)
  }

  return {
    click,
    newGameForm() {
      // The new game button lives in the static header, outside #app.
      const button = { dataset: { cmd: 'new' } }
      handleClick({ detail: 1, target: { closest: () => button } })
      return region(content.innerHTML, 'new-form')
    },
    submitNewGame(enabled) {
      form.elements.tilePack.checked = enabled
      return form.onsubmit({ preventDefault() {} })
    },
    step,
    cancelChoice,
    pickPayment,
    confirmMove,
    requests,
    get saved() { return structuredClone(save) },
    get html() { return app.innerHTML },
    get modalHtml() { return content.innerHTML },
    get state() {
      return state
    },
    get history() {
      return save.history
    },
  }
}

test('New games offer a single tile pack without inns and preserve old saves until submit', async () => {
  const legacy = { tiles: true, whiteCastles: false, inns: true }
  const table = await loadTable(5, [0], { expansions: legacy })
  assert.deepEqual(table.state.expansions, legacy)
  assert.match(table.html, /新六角片 · 客栈/)
  assert.match(guide('tiles', legacy), /客栈/)
  const form = table.newGameForm()
  assert.doesNotMatch(form, /data-start=|data-field="castle"|data-cmd="castle:/)
  assert.match(form, /先确定行动顺位，再依次选择起始城堡/)
  assert.equal(form.match(/type="checkbox"/g).length, 1)
  assert.match(form, /板块扩展包/)
  for (const kind of [10, 9]) {
    assert.ok(form.includes(art({ color: 4, kind })), 'Setup must show the same crane and white castle as the board')
  }
  assert.doesNotMatch(form, /客栈|可自由组合|name="(?:tiles|whiteCastles|inns)"/)
  assert.deepEqual(table.saved.expansions, legacy)
  for (const enabled of [true, false]) {
    await table.submitNewGame(enabled)
    assert.match(table.html, /开局顺位/)
    assert.doesNotMatch(table.html, /id="action-panel"|公共货仓|data-cmd="die:/)
    const expected = { tiles: enabled, whiteCastles: enabled, inns: false }
    assert.deepEqual(table.saved.expansions, expected)
    assert.deepEqual(table.state.expansions, expected)
    assert.ok(table.state.depots[6].every(tile => tile.color !== 6))
    assert.ok(table.html.includes(enabled ? '板块扩展包' : '经典基础版'))
    assert.doesNotMatch(guide('tiles', expected), /客栈/)
    assert.equal(table.newGameForm().includes('name="tilePack" checked'), enabled)
  }
})

test('Human starts follow the drawn order, survive reload and keep first turn and workers intact', async () => {
  for (const count of [2, 3, 4]) {
    const maps = [10, 18, 4, 1].slice(0, count)
    let table = await loadTable(5, [], {
      count, humans: count, maps, castles: Array(count).fill(-1), opening: { index: 0 },
    })
    const { order, boards } = table.state
    const chosen = []
    for (const [i, id] of order.entries()) {
      const cell = boards[maps[id] - 1].findIndex(c => c[3] === 0)
      chosen[id] = cell
      assert.ok(table.html.includes(`data-cmd="lock-start:${id}" disabled`))
      assert.doesNotMatch(table.html, /id="action-panel"|公共货仓|data-cmd="die:/)
      table.click(`castle:${id}:${cell}`)
      if (i === 0) table = await loadTable(5, [], table.saved)
      assert.ok(table.html.includes(`data-cmd="castle:${id}:${cell}" aria-pressed="true"`))
      table.click(`lock-start:${id}`)
      await nextTurn()
    }
    assert.equal(table.saved.opening, undefined)
    assert.equal(table.state.active, order[0])
    assert.deepEqual(table.state.order, order)
    assert.deepEqual(table.saved.castles, chosen)
    assert.match(table.html, /id="action-panel"/)
    assert.deepEqual(table.state.players.map(p => p.estate.findIndex(Boolean)), chosen)
    assert.deepEqual(order.map(id => table.state.players[id].workers), order.map((_, i) => i + 1))
    assert.ok(table.requests.every(request => request.seed === 5 && request.mode === 0))
  }
})

test('The duel opponent uses the expert start for its actual place in the order', async () => {
  const positions = new Set()
  for (const seed of [1, 2, 3, 4, 5]) {
    const table = await loadTable(seed, [], { humans: 1, maps: [2, 2], castles: [-1, -1], opening: { index: 0 } })
    const index = table.state.order.indexOf(1)
    positions.add(index)
    assert.equal(table.saved.castles[1], table.state.expertStarts[1][index])
    assert.equal(table.saved.castles[0], -1)
    assert.doesNotMatch(table.html, /id="action-panel"/)
    assert.equal(table.requests.length, 1)
  }
  assert.equal(positions.size, 2)
})

test('Only three difficulties remain and old model saves resume at advanced level', async () => {
  for (const level of [0, 1, 2, 3, 4]) {
    const table = await loadTable(5, [0], { level, duelSearch: 'v0.4-deeper' })
    assert.equal(table.saved.level, Math.min(level, 2))
    assert.deepEqual(table.history, [0])
    assert.ok(!('duelSearch' in table.saved))
    assert.ok(!('duelSearch' in table.requests[0]))
    const form = table.newGameForm()
    assert.doesNotMatch(form, /duelSearch|duel-version/)
    const options = form.match(/<select name="level">(.*?)<\/select>/)[1]
    assert.deepEqual([...options.matchAll(/<option value="(\d)"[^>]*>(.*?)<\/option>/g)]
      .map(([, id, label]) => [id, label]), [['0', '入门'], ['1', '中级'], ['2', '高级']])
    assert.ok(options.includes(`value="${table.saved.level}" selected`))
  }
})

test('A preview identifies the die and target before the game saves or consumes the action', async () => {
  const history = [8, 6, 0, 6, 2]
  const table = await loadTable(1, history, { humans: 1 })
  assert.match(table.html, /rival-arrival/)
  table.click('next-ai')
  await nextTurn()
  assert.equal(table.requests.length, 2)
  assert.deepEqual(table.history, history)
  assert.match(table.step(), /准备行动/)
  const move = table.state.log.at(-1)
  assert.ok(table.step().includes(move[4].split(' · 骰')[0]))
  assert.ok(table.step().includes(`第 ${move[5].die + 1} 枚骰子 · ${move[5].face} 点`))
  assert.match(table.html, /将使用/)
  table.click('toggle-ai')
  assert.match(table.step(), /已暂停/)
  assert.deepEqual(table.history, history)
  table.click('next-ai')
  assert.match(table.step(), /执行中/)
  assert.deepEqual(table.history, history)
  table.click('next-ai')
  assert.deepEqual(table.history, [...history, table.state.choice])
  assert.equal(table.requests.length, 2)
  assert.match(table.step(), /行动结果/)
  assert.match(table.html, /class="rival-row" aria-current="step"/)
  assert.match(table.html, /刚使用/)
  table.click('player-log:1')
  assert.ok(table.modalHtml.includes(move[4]))
  assert.match(table.modalHtml, /菲利普的行动记录/)
})

test('Inspecting an opponent move restores the original die and preserves the pending human choice', async () => {
  const history = [8, 6, 0, 6, 2, 11, 9, 4]
  const table = await loadTable(1, history, { humans: 1 }, true)
  table.click('kind:workers')
  const pending = table.step()
  const saved = table.saved
  assert.match(table.html, /逐步回看/)
  assert.match(table.html, /<section class="phase-strip"[^>]*>[\s\S]*<section class="rival-log"[\s\S]*逐步回看[\s\S]*分数明细/)
  assert.doesNotMatch(region(table.html, 'estate-panel-1'), /rival-log/)
  table.click('trace:6')
  await nextTurn()
  assert.deepEqual(table.requests.at(-1).history, history.slice(0, 5))
  assert.match(table.html, /将使用/)
  assert.match(table.step(), /返回对局/)
  assert.doesNotMatch(region(table.html, 'estate-panel-1'), /rival-log/)
  table.click('trace:7')
  await nextTurn()
  assert.deepEqual(table.requests.at(-1).history, history.slice(0, 6))
  table.click('leave-trace')
  assert.equal(table.step(), pending)
  assert.deepEqual(table.saved, saved)
  assert.ok(table.requests.every(req => req.mode === 0))
})

test('Paused opponents advance once and keep their review available', async () => {
  const table = await loadTable(1, [8, 6, 0, 6, 2], { humans: 1 })
  table.click('toggle-ai')
  assert.match(table.step(), /已暂停/)
  table.click('next-ai')
  await nextTurn()
  assert.equal(table.history.length, 5)
  assert.match(table.step(), /准备行动/)
  table.click('next-ai')
  assert.match(table.step(), /执行中/)
  table.click('next-ai')
  assert.equal(table.history.length, 6)
  assert.match(table.step(), /第 1 步/)
  assert.match(table.step(), /继续自动/)
  table.click('opponents')
  assert.match(table.modalHtml, /菲利普 · 第 2 轮/)
  assert.match(table.modalHtml, /data-cmd="replay:6"/)
  assert.ok(table.modalHtml.includes(table.state.log.at(-1)[4]))
  assert.equal(table.requests.length, 2)
})

test('Wide duels put dice in the active header and confirmation and undo below both boards', async () => {
  const table = await loadTable(5, [], {}, true)
  assert.match(table.html, /duel-table docked/)
  assert.ok(table.html.endsWith(region(table.html, 'action-panel')))
  assert.doesNotMatch(region(table.html, 'action-panel'), /data-cmd="die:/)
  assert.equal(table.html.match(/data-cmd="die:/g).length, 2)
  for (const id of [0, 1])
    assert.ok(region(table.html, 'estate-panel-' + id).includes(`data-cmd="player-log:${id}"`))
  assert.match(region(table.html, 'estate-panel-1'), /resting-dice/)
  table.click('die:1')
  assert.match(region(table.html, 'estate-panel-0'), /data-cmd="die:1" aria-pressed="true"/)
  assert.ok(table.step().includes(`已选 ${table.state.players[0].dice[1]} 点`))
  await table.confirmMove('workers', () => table.click('kind:workers'))
  table.click('undo-round')
  assert.match(table.html, /class="table-scroll" inert/)
  assert.match(table.step(), /data-cmd="confirm-undo"/)
  table.click('cancel-undo')
  assert.match(table.step(), /data-cmd="kind:take"/)
})

test('The last opposing action keeps the old round and dice visible until handoff', async () => {
  const table = await loadTable(2, [11, 5, 1, 3], { humans: 1 }, true)
  function checkLogPlacement() {
    assert.equal(table.html.match(/class="rival-log"/g)?.length, 1)
    assert.ok(table.html.indexOf('class="rival-log"') < table.html.indexOf('class="table-scroll"'))
    assert.doesNotMatch(region(table.html, 'estate-panel-1'), /rival-log/)
  }
  const original = table.state
  assert.equal(original.active, 1)
  table.click('next-ai')
  await nextTurn()
  checkLogPlacement()
  table.click('toggle-ai')
  table.click('next-ai')
  assert.match(table.step(), /执行中/)
  checkLogPlacement()
  table.click('next-ai')
  checkLogPlacement()
  assert.equal(table.state.round, 2)
  assert.match(table.step(), /开始我的回合/)
  assert.match(table.html, /class="round-badge"[^>]*><strong>第 1 轮/)
  assert.ok(table.html.includes(`本轮投入 ${original.white} 号仓`))
  const shownDice = [...region(table.html, 'estate-panel-1').matchAll(/data-face="(\d)"/g)]
  assert.deepEqual(shownDice.slice(0, 2).map(match => Number(match[1])), original.players[1].dice)
  assert.match(table.step(), /行动结果/)
  assert.match(region(table.html, 'estate-panel-1'), /data-cmd="die:0"/)
  assert.match(region(table.html, 'estate-panel-0'), /resting-dice/)
  table.click('next-ai')
  checkLogPlacement()
  assert.match(table.html, /class="round-badge"[^>]*><strong>第 2 轮/)
  assert.ok(table.html.includes(`本轮投入 ${table.state.white} 号仓`))
  assert.match(table.step(), /data-cmd="kind:take"/)
  assert.match(region(table.html, 'estate-panel-0'), /data-cmd="die:0"/)
  assert.match(region(table.html, 'estate-panel-1'), /resting-dice/)
  assert.equal(table.requests.length, 2)
})

test('Undo restores the loaded round, including AI actions, and persists its exact starting position', async () => {
  const previousRounds = [8, 6, 0, 6, 2]
  const aiActions = [11, 9, 4]
  const table = await loadTable(1, [...previousRounds, ...aiActions], { humans: 1 })
  assert.equal(table.state.round, 2)
  assert.match(table.html, /data-cmd="undo-step"[^>]* disabled/)
  table.click('kind:workers')
  table.click('confirm-action')
  await nextTurn()
  const before = table.saved
  table.click('undo-round')
  assert.match(table.step(), /A 阶段第 2 轮 · 撤回 4 步/)
  assert.match(table.step(), /菲利普（AI）、你/)
  table.click('cancel-undo')
  assert.deepEqual(table.saved, before)
  table.click('undo-round')
  table.click('confirm-undo')
  table.click('confirm-undo')
  await nextTurn()
  assert.deepEqual(table.history, previousRounds)
  assert.equal(table.requests.length, 3)
  assert.equal(table.saved.waitForAI, true)
  assert.match(table.step(), /继续 AI 回合/)
  assert.match(table.html, /data-cmd="undo-round"[^>]* disabled/)
  const restored = table.state
  const reloaded = await loadTable(1, table.history, table.saved)
  assert.deepEqual(reloaded.state, restored)
  assert.match(reloaded.step(), /继续 AI 回合/)
  assert.deepEqual(restored, JSON.parse(execFileSync(build(), {
    input: [2, 1, 0, 1, previousRounds.length, ...previousRounds, 0].join(' '),
  })))
})

test('Recruiting requires confirmation and step undo preserves the previous move and dice', async () => {
  const table = await loadTable()
  await table.confirmMove('take', () => table.click('depot:0:0'))
  const before = table.state
  await table.confirmMove('workers', () => table.click('kind:workers'))
  assert.equal(table.state.players[0].workers, before.players[0].workers + 2)
  table.click('undo-step')
  await nextTurn()
  assert.deepEqual(table.history, [0])
  assert.deepEqual(table.state, before)
  table.click('undo-step')
  await nextTurn()
  assert.deepEqual(table.history, [])
  assert.match(table.html, /data-cmd="undo-step"[^>]* disabled/)
})

test('Previews show the remaining roll, immediate points and bonus before committing', async () => {
  const table = await loadTable()
  table.click('depot:0:0')
  const benefit = region(table.step(), 'confirmation-benefit')
  assert.match(benefit, /余骰 3 点/)
  assert.match(benefit, /免工 2 格/)
  const forecast = table.step()
  table.click('cell:11')
  assert.equal(table.step(), forecast)
  assert.deepEqual(table.history, [])
  table.click('confirm-action')
  await nextTurn()
  table.click('cell:11')
  assert.match(table.step(), /即时 \+11 分（区域 \+1、阶段 \+10）/)
  assert.match(table.step(), /免费出售一叠货物/)
  assert.deepEqual(table.history, [0])
  table.click('confirm-action')
  await nextTurn()
  assert.equal(table.state.effect, 2)
  table.click('kind:skip')
  assert.match(table.step(), /确认放弃/)
  table.click('cancel-confirmation')
  assert.equal(table.state.effect, 2)
  table.click('undo-step')
  await nextTurn()
  assert.deepEqual(table.history, [0])
  assert.equal(table.state.players[0].score, 0)
})

test('The live ledger distinguishes a completed region from unawarded resources', async () => {
  const table = await loadTable()
  await table.confirmMove('take', () => table.click('depot:0:0'))
  await table.confirmMove('place', () => table.click('cell:11'))
  table.click('scores')
  assert.match(table.modalHtml, /终局试算 · 尚未计入当前得分/)
  assert.match(table.modalHtml, /当前得分<\/th><td>11<\/td>/)
  assert.match(table.modalHtml, /区域面积 \+1 · 阶段奖励 \+10/)
  assert.deepEqual(table.state.players[0].finalPoints, [0, 0, 0, 0])
  assert.equal(table.state.players[0].projectedPoints[0], 3)
  assert.equal(table.state.effect, 2)
})

test('Undo at game end restores only phase E round five, including the original roll and final scoring', async () => {
  const binary = build()
  const moves = []
  const snapshot = () => JSON.parse(execFileSync(binary, {
    input: [2, 4, 0, 1, moves.length, ...moves, 0].join(' '),
  }))
  let state = snapshot(), lastRound, checkpoint
  while (!state.finished) {
    if (state.phase === 5 && state.round === 5 && !lastRound) {
      lastRound = state
      checkpoint = [...moves]
    }
    const index = state.actions.findIndex((a) => a.kind === 'workers')
    assert.ok(index >= 0)
    moves.push(index)
    state = snapshot()
  }
  const table = await loadTable(4, moves)
  assert.match(table.html, /第 25 轮/)
  assert.equal(table.state.log.at(-1)[3], 0)
  table.click('result')
  assert.match(table.modalHtml, /终局加分合计/)
  assert.match(table.modalHtml, /最终得分/)
  assert.doesNotMatch(table.modalHtml, /终局试算/)
  for (const [id, player] of table.state.players.entries()) {
    assert.ok(table.modalHtml.includes(`data-result-seat="${id}">${player.score}</td>`))
    assert.deepEqual(player.finalPoints, player.projectedPoints)
  }
  table.click('undo-round')
  assert.match(table.step(), /E 阶段第 5 轮/)
  table.click('confirm-undo')
  await nextTurn()
  assert.deepEqual(table.state, lastRound)
  assert.deepEqual(table.history, checkpoint)
  assert.match(table.html, /data-cmd="undo-round"[^>]* disabled/)
})

test('Selecting a die, taking, building in either order, selling, and buying use one action panel', async () => {
  const table = await loadTable()
  const { click, step, cancelChoice, confirmMove } = table
  assert.match(step(), /data-cmd="kind:take"/)
  click('kind:take')
  assert.match(step(), /货仓/)
  click('depot:0:0')
  assert.match(step(), /data-cmd="confirm-action"/)
  click('die:1')
  assert.doesNotMatch(step(), /data-cmd="confirm-action"/)
  click('die:0')
  assert.deepEqual(table.history, [])

  await confirmMove('take', () => click('depot:0:0'))
  assert.equal(table.state.players[0].storage[0].name, '仓库')
  click('storage:0')
  click('storage:0')
  assert.match(step(), /高亮格/)
  cancelChoice()
  click('cell:11')
  assert.match(step(), /领地第 12 格/)
  assert.match(step(), /确认建造/)
  click('cancel-confirmation')
  cancelChoice()
  await confirmMove('place', () => {
    click('storage:0')
    assert.match(step(), /仓库/)
    assert.match(step(), /高亮格/)
    click('cell:11')
  })
  assert.equal(table.state.players[0].estate[11].name, '仓库')
  const sale = table.state.actions.findIndex((action) => action.kind === 'sell')
  const good = table.state.actions[sale].good
  const soldCount = table.state.players[0].goods[good]
  const beforeSale = table.history.slice()
  click('sell-good:' + sale)
  assert.match(step(), /整叠售出可得/)
  assert.match(step(), /data-cmd="confirm-action"/)
  click('cancel-confirmation')
  assert.deepEqual(table.history, beforeSale)
  await confirmMove('sell', () => {
    click('kind:sell')
    assert.ok(step().includes(`data-cmd="play:${sale}"`))
    click('play:' + sale)
  })
  assert.equal(table.state.players[0].silver, 2)
  const soldTray = (id) => region(table.html, 'estate-panel-' + id).split('aria-label="已售货物"')[1]
  assert.match(soldTray(0), new RegExp(soldCount + ' 枚 · 1 种'))
  assert.match(soldTray(0), new RegExp('aria-label="' + (good + 1) + ' 号货物，共 ' + soldCount + ' 枚"'))
  assert.match(soldTray(1), />暂无已售货物<\/section>/)
  const record = table.state.log.at(-1)[5]
  assert.equal(record.good, good)
  assert.equal(record.quantity, soldCount)
  assert.equal(record.face, 0)
  const soldStep = table.history.length
  await confirmMove('buy', () => click('depot:6:0'))
  assert.equal(table.state.players[0].silver, 0)
  const reloaded = await loadTable(5, table.history)
  reloaded.click('sales:0')
  assert.ok(reloaded.modalHtml.includes(`${good + 1} 号货物 ×${soldCount}`))
  assert.ok(reloaded.modalHtml.includes(`卖货得分 ${soldCount * 2} 分`))
  assert.match(reloaded.modalHtml, /奖励出售/)
  assert.equal(reloaded.modalHtml.match(/未出售/g).length, 5)
  assert.ok(reloaded.modalHtml.includes(`data-cmd="replay:${soldStep}"`))
})

test('A placement preview keeps its tile on map clicks until explicit confirmation', async () => {
  const history = [0, 2, 9, 12]
  const table = await loadTable(5, history)
  const { click, step } = table
  for (const id of [0, 1]) {
    const panel = region(table.html, 'estate-panel-' + id)
    assert.equal([...region(panel, 'estate-map-' + id).matchAll(/data-cell="/g)].length, 37)
    assert.ok(region(panel, 'reserve-tray-' + id))
  }
  click('storage:0')
  assert.match(step(), /1 工人 · 2 格/)
  click('die:1')
  assert.match(step(), /当前没有可建位置/)
  assert.match(step(), /data-cmd="die:0">换用 2 点骰子/)
  click('die:0')
  assert.match(step(), /1 工人 · 2 格/)
  click('cell:11')
  const preview = step()
  click('inspect-cell:1:11')
  assert.equal(step(), preview)
  click('inspect-cell:1:18')
  assert.equal(step(), preview)
  assert.match(preview, /建造「仓库」/)
  assert.match(preview, /领地第 12 格/)
  assert.match(preview, /花费 1 名工人/)
  click('die:0')
  assert.equal(step(), preview)
  click('depot:6:0') // Insufficient silver to buy this tile.
  assert.equal(step(), preview)
  click('cell:11')
  assert.equal(step(), preview)
  click('storage:0')
  assert.equal(step(), preview)
  click('cell:18') // Occupied by the starting castle.
  assert.equal(step(), preview)
  click('cell:0') // The warehouse cannot be built here.
  assert.equal(step(), preview)
  click('cell:25')
  assert.match(step(), /领地第 26 格/)
  assert.match(step(), /建造「仓库」/)
  assert.deepEqual(table.history, history)
  assert.equal(table.requests.length, 1)
  const workers = table.state.players[0].workers
  click('confirm-action')
  await nextTurn()
  assert.equal(table.state.players[0].estate[25].name, '仓库')
  assert.equal(table.state.players[0].workers, workers - 1)
  assert.equal(table.requests.length, 2)
})

test('The action bar offers compatible slots, keeps the held tile on die changes and cancels in one click', async () => {
  const table = await loadTable(8, [3, 2, 11, 12])
  const { click, step } = table
  click('kind:place')
  assert.match(step(), /选择要建造的地块/)
  for (const slot of [0, 1]) {
    assert.match(step(), new RegExp(`data-cmd="hold:${slot}" aria-pressed="false"`))
    assert.match(step(), new RegExp(`预备区第 ${slot + 1} 槽 · 瞭望塔 · 2 格可建`))
  }
  click('die:1')
  assert.match(step(), /选择要建造的地块/)
  click('hold:0')
  assert.match(step(), /免工 · 2 格/)
  click('hold:1')
  assert.match(step(), /data-cmd="hold:1" aria-pressed="true"/)
  click('die:0')
  assert.match(step(), /1 工人 · 2 格/)
  click('cell:11')
  assert.match(step(), /预备区第 2 槽 → 领地第 12 格/)
  click('cancel-confirmation')
  click('cell:11')
  const options = [...step().matchAll(/data-cmd="play:(\d+)"/g)].map((m) => Number(m[1]))
  assert.deepEqual(options.map((i) => table.state.actions[i].tile), [0, 1])
  click('play:' + options[1])
  assert.match(step(), /预备区第 2 槽 → 领地第 12 格/)
  assert.match(step(), /花费 1 名工人/)
  click('die:1')
  assert.match(step(), /预备区第 2 槽 → 领地第 12 格/)
  assert.match(step(), /使用第 2 枚骰子（3 点）/)
  assert.doesNotMatch(step(), /花费 1 名工人/)
  click('cancel-confirmation')
  assert.match(step(), /data-cmd="kind:place"/)
  click('storage:1')
  const held = step()
  click('die:1')
  assert.equal(step(), held)
  click('die:0')
  assert.match(step(), /高亮格/)
  click('cell:25')
  assert.match(step(), /预备区第 2 槽 → 领地第 26 格/)
  assert.equal(table.requests.length, 1)
})

test('Full reserve replacement and a search suggestion stay in the same action panel', async () => {
  const history = [0, 2, 9, 12, 1]
  const table = await loadTable(5, history)
  const { click, step } = table
  click('depot:0:0')
  assert.match(step(), /预备区已满/)
  click('storage:1')
  assert.match(step(), /替换预备区第 2 槽的「牛 ×3」/)
  click('cancel-confirmation')
  table.cancelChoice()
  assert.deepEqual(table.history, history)
  assert.equal(table.requests.length, 1)
  click('hint')
  await nextTurn()
  assert.equal(table.requests.at(-1).level, 2)
  assert.equal(table.saved.level, 1)
  assert.match(step(), /建议行动/)
  assert.ok(step().includes(`data-cmd="play:${table.state.choice}"`))
  table.cancelChoice()
  assert.doesNotMatch(step(), /data-cmd="play:/)
  assert.deepEqual(table.history, history)
})

test('A ship with multiple cargo choices uses the action panel for its choices', async () => {
  const history = [15, 14, 13, 15, 14, 14, 31, 15, 6, 12]
  const table = await loadTable(7, history)
  assert.match(table.step(), /装船 · 已存 2 \/ 3 种/)
  table.click('cargo:2')
  assert.match(table.step(), /3 号仓取 1号×1/)
  table.click('cancel-confirmation')
  table.click('play:0')
  assert.match(table.step(), /确认空船返航/)
  table.click('cancel-confirmation')
  table.click('cargo:5')
  const step = table.step()
  assert.match(step, /装船/)
  const choices = [...step.matchAll(/data-cmd="play:(\d+)"/g)]
  assert.deepEqual(
    new Set(choices.map(([, i]) => table.state.actions[i].mask)),
    new Set([8, 16]),
  )
  table.cancelChoice()
  assert.deepEqual(table.history, history)
  assert.equal(table.requests.length, 1)
  await table.confirmMove('collect', () => {
    table.click('cargo:5:3')
    assert.match(table.step(), /6 号仓取 4号×1，留下 5号×1/)
    assert.match(table.step(), /装船后 3 \/ 3 种/)
  })
  assert.equal(table.state.depotGoods[5][3], 0)
  assert.equal(table.state.depotGoods[5][4], 1)
  assert.equal(table.state.players[1].goods[3], 1)
})

test('Knowledge 6 asks how to pay only when both methods are legal', async () => {
  const history = [3, 5, 12, 14, 2]
  const table = await loadTable(317, history)
  const { click, step, cancelChoice } = table
  const tile = 'depot:5:0'
  for (const [kind, cost] of [
    ['take', /使用第 2 枚骰子/],
    ['buy', /支付 2 枚银币/],
  ]) {
    click(tile)
    table.pickPayment(kind)
    assert.match(step(), cost)
    assert.match(step(), /data-cmd="confirm-action"/)
    click('cancel-confirmation')
    cancelChoice()

    click('kind:' + kind)
    click(tile)
    assert.match(step(), cost)
    assert.doesNotMatch(step(), /data-cmd="pay:/)
    click('cancel-confirmation')
    cancelChoice()
  }
  click('depot:0:0')
  assert.match(step(), /支付 2 枚银币/)
  assert.match(step(), /data-cmd="confirm-action"/)
  assert.deepEqual(table.history, history)
  assert.equal(table.requests.length, 1)
})

test('Choosing a payment method with a full reserve then asks which tile to replace', async () => {
  const history = [3, 5, 12, 14, 2, 0, 14, 13, 13, 0, 0, 36, 11, 11]
  const table = await loadTable(317, history)
  await table.confirmMove('buy', () => {
    table.click('depot:3:0')
    table.pickPayment('buy')
    assert.match(table.step(), /预备区已满/)
    assert.doesNotMatch(table.step(), /data-cmd="confirm-action"/)
    table.click('storage:2')
    assert.match(table.step(), /替换预备区第 3 槽/)
  })
  assert.equal(table.state.players[0].silver, 0)
})
