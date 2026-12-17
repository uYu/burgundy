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
async function loadTable(seed = 5, history = [], config = {}) {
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
    window: { configurable: true, value: surface },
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
        const setup = flags ? [2, mask, 1, 1, -1, -1] : [0]
        const args = [2, request.seed, mode, level, history.length, ...history, ...setup]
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
  assert.equal(form.match(/type="checkbox"/g).length, 1)
  assert.match(form, /板块扩展包/)
  for (const kind of [10, 9]) {
    assert.ok(form.includes(art({ color: 4, kind })), 'Setup must show the same crane and white castle as the board')
  }
  assert.doesNotMatch(form, /客栈|可自由组合|name="(?:tiles|whiteCastles|inns)"/)
  assert.deepEqual(table.saved.expansions, legacy)
  for (const enabled of [true, false]) {
    await table.submitNewGame(enabled)
    const expected = { tiles: enabled, whiteCastles: enabled, inns: false }
    assert.deepEqual(table.saved.expansions, expected)
    assert.deepEqual(table.state.expansions, expected)
    assert.ok(table.state.depots[6].every(tile => tile.color !== 6))
    assert.ok(table.html.includes(enabled ? '板块扩展包' : '经典基础版'))
    assert.doesNotMatch(guide('tiles', expected), /客栈/)
    assert.equal(table.newGameForm().includes('name="tilePack" checked'), enabled)
  }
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

test('Undo restores the loaded round, including AI actions, and persists its exact starting position', async () => {
  const previousRounds = [8, 6, 0, 6, 2]
  const aiActions = [11, 9, 4]
  const table = await loadTable(1, [...previousRounds, ...aiActions], { humans: 1 })
  assert.equal(table.state.round, 2)
  table.click('kind:workers')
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
  await confirmMove('buy', () => click('depot:6:0'))
  assert.equal(table.state.players[0].silver, 0)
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
