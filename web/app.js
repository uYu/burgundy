import { icon, crest } from './icons.js'
import {
  board,
  hero,
  terrainLegend,
  seats,
  estate,
  turn,
  market,
  escape,
  seatName,
  actionNames,
  actionConfirmation,
  placementPicker,
  colors,
  art,
  effectNames,
  goodTag,
  phases,
  die,
} from './view.js'
import { guide } from './guide.js'
import { activeRules, hasTilePack, tilePack } from './expansions.js'
import { depotTileActions, loadsFrom } from './decision.js'
import { attachTileTooltip } from './tile-tooltip.js'
import { capturePieces, animatePieces } from './piece-motion.js'
import { animateResources } from './resource-motion.js'
const app = document.querySelector('#app'),
  dialog = document.querySelector('#dialog'),
  content = document.querySelector('#dialog-content')
const hideTileTooltip = attachTileTooltip(
  app,
  document.querySelector('#tile-tooltip'),
)
document.querySelector('#brand-mark').innerHTML = crest
const key = 'burgundy.table.v1'
const difficultyNames = ['入门', '中级', '高级']
const newSeed = () => crypto.getRandomValues(new Uint32Array(1))[0]
const defaults = () => ({
  version: 1,
  seed: newSeed(),
  count: 2,
  humans: 1,
  level: 1,
  history: [],
})
function load() {
  try {
    const raw = localStorage.getItem(key)
    if (!raw) return defaults()
    const v = JSON.parse(raw)
    if (
      v.version !== 1 ||
      !Number.isInteger(v.humans) ||
      v.humans < 1 ||
      v.humans > v.count
    )
      throw Error('无法读取存档。')
    // Older saves could pin a search variant or use a separate model level.
    if (v.level === 3 || v.level === 4) v.level = 2
    delete v.duelSearch
    return v
  } catch {
    return null
  }
}
let g = load(),
  s = null,
  seat = 0,
  selected = 0,
  tableChoice = null,
  pendingAction = null,
  undoRoundOpen = false,
  aiController = null,
  busy = false,
  timer,
  toastTimer,
  clearMotion,
  storeWarn = false
const human = () => s && !s.finished && s.active < g.humans
function toast(msg, scoringBuilding) {
  const el = document.querySelector('#toast')
  el.textContent = msg
  if (scoringBuilding) {
    el.insertAdjacentHTML('afterbegin', `<span class="tile" aria-hidden="true">${art({ color: 4, kind: scoringBuilding })}</span>`)
  }
  el.classList.add('show')
  clearTimeout(toastTimer)
  toastTimer = setTimeout(() => el.classList.remove('show'), 3200)
}
function inspectTile(tile) {
  toast(tile.name + ' · ' + tile.desc, tile.scoringBuilding)
}
function save() {
  try {
    localStorage.setItem(key, JSON.stringify(g))
  } catch {
    if (!storeWarn) {
      storeWarn = true
      toast('浏览器未能保存本局，关闭页面前请留意。')
    }
  }
}
async function request(config, mode = 0, signal) {
  const r = await fetch('./api/game', {
    method: 'POST',
    signal,
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      count: config.count,
      seed: config.seed,
      history: config.history,
      maps: config.maps,
      castles: config.castles,
      expansions: config.expansions,
      mode,
      level: mode === 1 ? 2 : config.level,
    }),
  })
  const result = await r.json()
  if (!r.ok || result.error) throw Error(result.error || '读取棋桌失败。')
  return result
}
function render() {
  if (!s) return
  clearMotion?.()
  clearMotion = null
  hideTileTooltip()
  app.setAttribute('aria-busy', String(busy))
  const scrollTop = app.querySelector('.table-scroll')?.scrollTop || 0
  const paired = g.count === 2
  const estateFor = (id) => estate(s, g, id, selected, human(),
    tableChoice?.storage ?? -1, tableChoice?.reserveTargets,
    pendingAction && s.actions[pendingAction.index].kind === 'place'
      ? s.actions[pendingAction.index] : null)
  app.innerHTML =
    turn(s, g, selected, human(), busy || undoRoundOpen, actionStep(),
      !undoRoundOpen && (!busy || aiController !== null) && roundStartIndex() >= 0) +
    `<div class="table-scroll"${undoRoundOpen ? ' inert' : ''}>` +
    hero(s, g) +
    (paired ? '' : seats(s, g, seat)) +
    `<div class="table-grid${paired ? ' duel-table' : ''}">` +
    estateFor(paired ? 0 : seat) +
    market(s, selected, human(), selectedDepotMethod(), g) +
    (paired ? estateFor(1) : '') +
    '</div><footer class="table-foot">' +
    (paired ? terrainLegend() + `<div class="board-decision-key" aria-label="棋盘标记">
      <span><i class="key-match"></i>同骰点</span><span><i class="key-ready">✓</i>可直接建造</span>
      <span><i class="key-adjust">1</i>调点工人数</span></div>` : '') +
    '<small>' + icon('check', 13) + (storeWarn ? '本局暂未保存' : '本机自动保存') +
    ' · ' + activeRules(s) + '</small></footer></div>'
  app.querySelector('.table-scroll').scrollTop = scrollTop
  if (tableChoice?.type === 'cell' && seat === s.active)
    app
      .querySelector(`[data-cmd="cell:${tableChoice.cell}"]`)
      ?.classList.add('pending-target')
  if (pendingAction) {
    const a = s.actions[pendingAction.index]
    if (a.kind === 'place' && seat === s.active) {
      app
        .querySelector(`[data-cmd="cell:${a.cell}"]`)
        ?.classList.add('pending-target')
    }
    if (a.kind === 'take' || a.kind === 'buy') {
      app
        .querySelector(`[data-cmd="depot:${a.depot}:${a.tile}"]`)
        ?.classList.add('pending-target')
    }
    if (a.kind === 'sell')
      app
        .querySelector(`[data-cmd="sell-good:${pendingAction.index}"]`)
        ?.classList.add('pending-target')
  }
}
function setState(next, old = s) {
  clearSelection()
  undoRoundOpen = false
  s = next
  const p = s.players[s.active]
  if (
    !old ||
    old.active !== s.active ||
    old.round !== s.round ||
    old.phase !== s.phase ||
    p.used[selected]
  )
    selected = p.used[0] ? 1 : 0
  if (g.count === 2 || (g.humans > 1 && human() && (!old || old.active !== s.active)))
    seat = s.active
  if (seat >= g.count) seat = 0
}
function modal(title, body, kind = '') {
  clearTimeout(timer)
  hideTileTooltip()
  content.innerHTML =
    '<div class="modal-head"><h2 id="dialog-title">' +
    title +
    '</h2><button autofocus aria-label="关闭" class="round-button" data-cmd="close">' +
    icon('close') +
    '</button></div><div class="modal-body">' +
    body +
    '</div>'
  dialog.className = kind
  if (!dialog.open) dialog.showModal()
}
function close() {
  if (dialog.open) dialog.close()
}
dialog.addEventListener('close', () => {
  aiPaused = false
  schedule()
})
dialog.addEventListener('click', (e) => {
  if (e.target !== dialog) return
  const b = dialog.getBoundingClientRect()
  if (
    e.clientX < b.left ||
    e.clientX > b.right ||
    e.clientY < b.top ||
    e.clientY > b.bottom
  )
    close()
})
function schedule() {
  clearTimeout(timer)
  if (!s || s.finished || human() || busy || undoRoundOpen || g.waitForAI || dialog.open || document.hidden)
    return
  timer = setTimeout(ai, 2300)
}
document.addEventListener('visibilitychange', schedule)
let aiPaused = false
async function ai() {
  if (human() || busy || s.finished || dialog.open || aiPaused || undoRoundOpen || g.waitForAI) return
  const previous = s
  const controller = new AbortController()
  aiController = controller
  let index
  busy = true
  app.setAttribute('aria-busy', 'true')
  try {
    const next = await request(g, 2, controller.signal)
    if (controller.signal.aborted) return
    if (next.choice < 0) throw Error('当前局面没有可用的 AI 行动。')
    index = next.choice
    g.history.push(index)
    setState(next)
    save()
  } catch (e) {
    if (controller.signal.aborted) return
    aiPaused = true
    modal(
      'AI 行动暂停',
      '<p>' +
        escape(e.message) +
        '</p><button class="primary" data-cmd="retry">重试</button>',
    )
  } finally {
    if (aiController === controller) {
      aiController = null
      finishAction(previous, index)
    }
  }
}
function selectAction(index, origin) {
  const action = s.actions[index]
  if (!human() || busy || !action || pendingAction?.index === index) return
  if (!['take', 'buy', 'sell', 'place'].includes(action.kind))
    return commitAction(index)
  if (action.kind === 'place') {
    seat = s.active
    if (tableChoice?.storage !== action.tile) holdTile(action.tile)
  } else if (tableChoice?.type === 'destination' || tableChoice?.type === 'cell') {
    tableChoice = null
  }
  pendingAction = { index, origin }
  render()
  app.querySelector('.action-confirmation')?.focus({ preventScroll: true })
}
async function commitAction(index) {
  if (busy || !human() || !s.actions[index]) return
  const previous = s
  const history = [...g.history, index]
  seat = s.active
  busy = true
  close()
  render()
  try {
    const next = await request({ ...g, history })
    g.history = history
    setState(next)
    save()
  } catch (e) {
    toast(e.message)
  } finally {
    finishAction(previous, index)
  }
}
function finishAction(previous, index) {
  busy = false
  const action = previous !== s && previous.actions[index]
  const visible =
    action && !document.hidden && !dialog.open && app.ownerDocument?.defaultView
  // The old pieces are still on the table until render replaces them below.
  const before = visible ? capturePieces(app) : null
  render()
  if (action) {
    const who =
      previous.active === 0 && g.humans === 1
        ? ''
        : seatName(previous.active, g) + ' · '
    toast(who + action.label)
  }
  const showFinalAfterMotion = s.finished && visible && !window.matchMedia('(prefers-reduced-motion: reduce)').matches
  if (s.finished && !dialog.open && !showFinalAfterMotion) result()
  if (visible) {
    const clearPieces = animatePieces(app, before, previous, s, action)
    const clearResources = animateResources(app, previous, s)
    animateTurn(previous, action)
    const finalTimer = showFinalAfterMotion ? setTimeout(() => {
      if (!dialog.open) result()
    }, 2100) : null
    clearMotion = () => {
      clearTimeout(finalTimer)
      clearPieces?.()
      clearResources?.()
    }
  }
  schedule()
}
function animateTurn(previous, action) {
  const newRound = previous.round !== s.round || previous.phase !== s.phase
  if (newRound) {
    app.querySelector('.dice-group')?.classList.add('new-roll')
    const suppliedGood = s.phaseGoods[s.round - 1]
    app
      .querySelector(`#depot-${s.white} [data-good="${suppliedGood}"]`)
      ?.classList.add('new-delivery')
  } else if (action.die >= 0) {
    const rosterDie = `[data-player="${previous.active}"] .seat-dice .die:nth-child(${action.die + 1})`
    app.querySelector(rosterDie)?.classList.add('die-played')
    if (s.active === previous.active)
      app
        .querySelector(`[data-cmd="die:${action.die}"] .die`)
        ?.classList.add('die-played')
  }
  if (s.active !== previous.active || newRound)
    app
      .querySelector(`[data-player="${s.active}"] .seat-shield`)
      ?.classList.add('turn-start')
  if (s.effect)
    app.querySelector('.turn .instruction')?.classList.add('bonus-revealed')
}
async function hint() {
  if (!human() || busy) return
  busy = true
  render()
  let choice
  try {
    choice = (await request(g, 1)).choice
  } catch (e) {
    toast(e.message)
  } finally {
    busy = false
  }
  const action = s.actions[choice]
  if (!action) return render()
  if (action.die >= 0) selected = action.die
  chooseOnTable('turn', 'hint', '建议行动', { list: [choice] })
}
const indices = (fn) => s.actions.flatMap((a, i) => (fn(a) ? [i] : []))
const onDice = (a) => a.die < 0 || a.die === selected
function actionTile(a) {
  if (a.kind === 'take' || a.kind === 'buy') return s.depots[a.depot][a.tile]
  if (a.kind === 'place') return s.players[s.active].storage[a.tile]
  if (a.kind === 'copy') return { color: 4, kind: a.tile }
}
function actionButtons(choices, type) {
  const pickingMethod = type === 'payment'
  const btn = (i) => {
    const a = s.actions[i],
      t = actionTile(a)
    let title = a.label.replace(/ · (?:白)?骰 [1-6].*$/, '')
    let detail = a.die >= 0
      ? `使用 ${s.players[s.active].dice[a.die]} 点骰子`
      : a.kind === 'buy' ? '花费 2 枚银币' : '不消耗骰子'
    if (s.effect === 8 && a.kind !== 'hire') detail = `使用白骰 ${s.white} 点`
    if (a.kind === 'copy') detail = '仅复制效果，终局另计'
    if (pickingMethod) title = actionNames[a.kind]
    if (type === 'cell') {
      title = t.name
      detail = `预备区第 ${a.tile + 1} 槽`
    }
    if (a.workers) detail += ` · 花费 ${a.workers} 名工人`
    return (
      '<button class="choice" data-cmd="' +
      (pickingMethod ? 'pay:' : 'play:') +
      i +
      '">' +
      (t
        ? '<span class="tile">' + art(t) + '</span>'
        : '<span class="choice-icon">' +
          icon(
            a.kind === 'collect'
              ? 'ship'
              : a.kind === 'sell'
                ? 'sell'
                : a.kind === 'workers'
                  ? 'workers'
                  : 'arrow',
            20,
          ) +
          '</span>') +
      '<span><strong>' +
      escape(title) +
      '</strong><small>' +
      escape(detail) +
      '</small></span>' +
      icon('arrow', 16) +
      '</button>'
    )
  }
  const sorted = [...choices].sort(
    (a, b) => s.actions[a].workers - s.actions[b].workers,
  )
  return '<div class="choices">' + sorted.map(btn).join('') + '</div>'
}
function clearSelection() {
  tableChoice = null
  pendingAction = null
}
// Each history index corresponds to one engine log entry, stamped before play.
function roundStartIndex() {
  return s.log.findIndex(([, phase, round]) => phase === s.phase && round === s.round)
}
function openRoundUndo() {
  if (undoRoundOpen || (busy && !aiController) || roundStartIndex() < 0) return
  clearTimeout(timer)
  if (aiController) {
    aiController.abort()
    aiController = null
    busy = false
  }
  undoRoundOpen = true
  render()
  app.querySelector('[data-cmd="cancel-undo"]')?.focus({ preventScroll: true })
}
function cancelRoundUndo() {
  if (!undoRoundOpen || busy) return
  undoRoundOpen = false
  render()
  app.querySelector('[data-cmd="undo-round"]')?.focus({ preventScroll: true })
  schedule()
}
async function undoRound() {
  const start = roundStartIndex()
  if (!undoRoundOpen || busy || start < 0) return
  const config = { ...g, history: g.history.slice(0, start) }
  busy = true
  render()
  try {
    const restored = await request(config)
    if (restored.active >= config.humans) config.waitForAI = true
    else delete config.waitForAI
    g = config
    seat = restored.active
    setState(restored, null)
    save()
    toast(`已回到 ${phases[s.phase - 1]} 阶段第 ${s.round} 轮开始。`)
  } catch (e) {
    toast('撤回失败，可重试。' + e.message)
  } finally {
    busy = false
    render()
    const focus = undoRoundOpen ? '[data-cmd="cancel-undo"]'
      : g.waitForAI ? '[data-cmd="continue-ai"]' : '.die-btn.chosen'
    app.querySelector(focus)?.focus({ preventScroll: true })
    schedule()
  }
}
function actionStep() {
  if (undoRoundOpen) {
    const entries = s.log.slice(roundStartIndex())
    const players = [...new Set(entries.map(([id]) => id))]
      .map((id) => seatName(id, g) + (id >= g.humans ? '（AI）' : ''))
    const disabled = busy ? ' disabled' : ''
    return `<section class="action-confirmation table-choice" aria-label="撤回确认">
      <div class="confirmation-summary"><div><strong>${phases[s.phase - 1]} 阶段第 ${s.round} 轮 · 撤回 ${entries.length} 步行动？</strong>
      <p>${players.join('、')}将回到本轮掷骰、投货后的状态。</p></div></div>
      <div class="confirmation-controls"><button class="primary" data-cmd="confirm-undo"${disabled}>确认撤回</button>
      <button data-cmd="cancel-undo"${disabled}>取消</button></div></section>`
  }
  if (g.waitForAI && !human() && !s.finished)
    return `<div class="table-choice choice-message"><strong role="status">已回到轮初，${seatName(s.active, g)}先行动。</strong><button data-cmd="continue-ai">继续 AI 回合</button></div>`
  if (pendingAction) return actionConfirmation(s, pendingAction.index, busy)
  if (!tableChoice) return ''
  if (tableChoice.type === 'place' || tableChoice.type === 'destination')
    return placementPicker(s, selected, tableChoice.storage)
  const { message, list } = tableChoice
  return `<div class="table-choice" tabindex="-1">
    <div class="choice-message"><strong role="status">${escape(message)}</strong>
    <button data-cmd="cancel-placement">取消</button></div>
    ${list ? actionButtons(list, tableChoice.type) : ''}</div>`
}
function chooseOnTable(area, type, message, options = {}) {
  pendingAction = null
  tableChoice = { area, type, message, ...options }
  if (area === 'reserve') {
    seat = s.active
    const choices =
      options.slotActions || indices((a) => a.kind === 'place' && onDice(a))
    tableChoice.reserveTargets = choices.map((i) =>
      type === 'replace' ? s.actions[i].discard : s.actions[i].tile,
    )
  }
  showTableChoice(options.keyboard)
}
function showTableChoice(keyboard) {
  const { area, type, list } = tableChoice
  render()
  app.querySelector('.table-choice')?.focus({ preventScroll: true })
  if (type === 'place') {
    if (keyboard) app.querySelector('.placement-tile')?.focus({ preventScroll: true })
    return
  }
  if (list) return
  // Bring the requested physical piece into view while the action bar stays in place.
  let target
  if (area === 'reserve') target = app.querySelector('.available-slot')
  if (area === 'market') {
    const available = '.market-tile:not(.inspect-only)'
    target =
      (type === 'take' && app.querySelector('.depot-match ' + available)) ||
      app.querySelector(available)
  }
  if (area === 'board')
    target =
      app.querySelector('.hex.target-ready') ||
      app.querySelector('.hex.target-adjust')
  target?.scrollIntoView({ block: 'nearest' })
  if (keyboard) target?.focus({ preventScroll: true })
}
function selectedDepotMethod() {
  const type = tableChoice?.type
  return type === 'take' || type === 'buy' ? type : null
}
function tileAt(
  depot,
  index,
  method = selectedDepotMethod(),
  origin = `depot:${depot}:${index}`,
) {
  const t = s.depots[depot]?.[index]
  if (!t || busy) return
  if (!human()) return inspectTile(t)
  const choices = depotTileActions(s, selected, depot, index, method)
  if (!choices.length) {
    if (method === 'buy' || (depot === 6 && method !== 'take'))
      return toast('当前无法购买这块地块。购买需要 2 银币，每回合限购一次。')
    if (
      method === 'take' &&
      depotTileActions(s, selected, depot, index, 'buy').length
    )
      return toast('这里可以用 2 银币购买。取消拿取后，再点该地块即可购买。')
    return toast(
      s.effect
        ? '当前奖励无法领取这块地块。'
        : '这枚骰子无法拿取该地块，可以换一枚骰子。',
    )
  }
  const take = choices.find((i) => s.actions[i].kind === 'take')
  const buy = choices.find((i) => s.actions[i].kind === 'buy')
  if (take !== undefined && buy !== undefined)
    return chooseOnTable('turn', 'payment', `如何取得「${t.name}」？`, {
      list: [take, buy],
    })
  if (s.actions[choices[0]].discard >= 0) {
    const payment =
      s.actions[choices[0]].kind === 'buy' ? '花 2 银币购买' : '领取'
    return chooseOnTable(
      'reserve',
      'replace',
      `预备区已满。要${payment}「${t.name}」，请先选要替换的旧地块。`,
      { slotActions: choices },
    )
  }
  selectAction(choices[0], origin)
}
function cargoAt(depot) {
  if (busy || !human()) return
  const options = indices((a) => loadsFrom(a, depot, s.depotGoods))
  if (options.length === 1) return selectAction(options[0], `cargo:${depot}`)
  if (options.length)
    chooseOnTable('market', 'cargo', '选择本次装船的货物', { list: options })
}
function cellAt(i) {
  const player = s.players[seat],
    t = player.estate[i]
  if (busy) return
  const held = seat === s.active && player.storage[tableChoice?.storage]
  if (t && held)
    return toast(`第 ${i + 1} 格已有「${t.name}」，手中仍是「${held.name}」。`)
  if (t) return inspectTile(t)
  if (!human() || seat !== s.active)
    return toast('正在查看' + seatName(seat, g) + '的领地。')
  if (!player.storage.length) return toast('预备区为空，先从货仓拿取一块地块。')
  const selectedStorage = tableChoice?.storage ?? -1
  const options = indices(
    (a) =>
      a.kind === 'place' &&
      a.cell === i &&
      onDice(a) &&
      (selectedStorage < 0 || a.tile === selectedStorage),
  )
  if (!options.length && held) {
    const terrain = s.boards[player.map - 1][i][3]
    if (held.color !== 6 && terrain !== held.color)
      return toast(`这里是${colors[terrain]}格。「${held.name}」需要放在${colors[held.color]}格。`)
    return toast(`「${held.name}」当前无法建在第 ${i + 1} 格，仍可选择其他落点。`)
  }
  if (!options.length)
    return toast('这里无法建造。请选择带有勾号或工人标记的格子。')
  if (options.length === 1) return selectAction(options[0], `cell:${i}`)
  chooseOnTable('reserve', 'cell', `第 ${i + 1} 格 · 选择要建造的地块`, {
    cell: i,
    list: options,
    slotActions: options,
  })
}
function stockAt(i, keyboard) {
  const t = s.players[seat].storage[i]
  if (!t || busy) return
  if (!human() || seat !== s.active) return inspectTile(t)
  if (tableChoice?.storage === i) return
  if (tableChoice?.slotActions) {
    const field = tableChoice.type === 'replace' ? 'discard' : 'tile'
    const index = tableChoice.slotActions.find(
      (index) => s.actions[index][field] === i,
    )
    if (index === undefined) return toast('这个地块无法放在所选格子。')
    return selectAction(index, `storage:${i}`)
  }
  holdTile(i)
  showTableChoice(keyboard)
}
function holdTile(i) {
  pendingAction = null
  tableChoice = { area: 'board', type: 'destination', storage: i }
}
function chooseKind(kind, keyboard) {
  if (!human() || busy) return
  const options = indices((a) => a.kind === kind && onDice(a))
  if (!options.length) return
  if (kind === 'take' || kind === 'buy') {
    const text =
      kind === 'buy'
        ? '点选要用 2 银币购买的地块。'
        : '点选货仓中的六角地块，收入预备区。'
    return chooseOnTable('market', kind, text, { keyboard })
  }
  if (kind === 'place') {
    seat = s.active
    clearSelection()
    const tiles = new Set(options.map((index) => s.actions[index].tile))
    if (tiles.size === 1) return stockAt(s.actions[options[0]].tile, keyboard)
    return chooseOnTable('reserve', 'place', '', { keyboard })
  }
  if (options.length === 1) return selectAction(options[0], `kind:${kind}`)
  chooseOnTable('turn', kind, actionNames[kind], { list: options })
}
function history() {
  if (!s) return
  modal(
    '行动记录',
    s.log.length
      ? '<button class="review-entry" data-cmd="replay:' +
          g.history.length +
          '">' +
          icon('history', 16) +
          ' 逐步回看</button><ol class="history">' +
          [...s.log]
            .reverse()
            .map(
              ([i, p, r, score, label]) =>
                '<li><small>' +
                phases[p - 1] +
                ' · 第 ' +
                r +
                ' 轮</small><div><b>' +
                seatName(i, g) +
                '</b> ' +
                escape(label) +
                (score ? ' <em>+' + score + ' 分</em>' : '') +
                '</div></li>',
            )
            .join('') +
          '</ol>'
      : '<p class="notice">本局尚未执行行动。</p>',
  )
}
let reviewRequest = 0
async function replay(step) {
  if (!Number.isInteger(step) || step < 0 || step > g.history.length) return
  const serial = ++reviewRequest
  modal('对局回看', '<p class="muted">正在读取棋桌…</p>', 'review-dialog')
  try {
    const snap = await request({ ...g, history: g.history.slice(0, step) })
    if (
      serial !== reviewRequest ||
      !dialog.open ||
      dialog.className !== 'review-dialog'
    )
      return
    const log = snap.log.at(-1),
      id = log ? log[0] : snap.active,
      p = snap.players[id]
    const text = log
      ? seatName(id, g) +
        ' · ' +
        log[4] +
        (log[3] ? '（+' + log[3] + ' 分）' : '')
      : '初始布置'
    modal(
      '对局回看',
      '<div class="review-controls"><button data-cmd="replay:' +
        (step - 1) +
        '" ' +
        (!step ? 'disabled' : '') +
        '>上一步</button><b>第 ' +
        step +
        ' / ' +
        g.history.length +
        ' 步</b><button data-cmd="replay:' +
        (step + 1) +
        '" ' +
        (step === g.history.length ? 'disabled' : '') +
        '>下一步</button></div>' +
        '<p>' +
        escape(text) +
        '</p>' +
        board(snap, id, -1, false, true) +
        '<div class="review-summary"><b>' +
        seatName(id, g) +
        '的领地</b><span>' +
        p.score +
        ' 分 · ' +
        p.silver +
        ' 银币 · ' +
        p.workers +
        ' 工人</span></div>' +
        '<p class="review-summary"><b>预备区</b><span>' +
        (p.storage.map((t) => escape(t.name)).join('、') || '空') +
        '</span></p><button class="review-entry" data-cmd="history">' +
        icon('list', 16) +
        ' 返回行动记录</button>',
      'review-dialog',
    )
  } catch (e) {
    if (serial === reviewRequest && dialog.open)
      modal('对局回看', '<p>' + escape(e.message) + '</p>')
  }
}
function supply() {
  const round = s.round
  modal(
    '阶段投货与顺位',
    '<p>白骰决定本轮货物落入的货仓。阶段内的五枚货物已翻开。</p><div class="supply-line">' +
      s.phaseGoods
        .map(
          (v, i) =>
            '<div class="' +
            (i === round - 1 ? 'now' : '') +
            '"><small>第 ' +
            (i + 1) +
            ' 轮</small>' +
            goodTag(v, 1) +
            '<small>' +
            (i < round ? '已投放' : '待投放') +
            '</small></div>',
        )
        .join('') +
      '</div><p class="context-note">' +
      die(s.white, 'mini') +
      ' 本轮白骰将货物送入 ' +
      s.white +
      ' 号仓。</p><h3>顺位轨道</h3><p>' +
      s.track.map((i) => seatName(i, g)).join(' → ') +
      '</p><h3>本轮行动顺序</h3><p>' +
      s.order.map((i) => seatName(i, g)).join(' → ') +
      '</p><h3>颜色完成奖励</h3><div class="bonuses">' +
      colors
        .map((c, j) => {
          const holder = (k) => {
            const i = s.players.findIndex((p) => p.bonuses[j] === k)
            return i < 0 ? '可领取' : seatName(i, g)
          }
          return (
            '<div><b><i class="c' +
            j +
            '"></i>' +
            c +
            '</b><br>首位 ' +
            (g.count + 3) +
            ' 分 · ' +
            holder(1) +
            '<br>次位 ' +
            g.count +
            ' 分 · ' +
            holder(2) +
            '</div>'
          )
        })
        .join('') +
      '</div>',
  )
}
function result() {
  const labels = ['余货', '银币', '工人', '知识']
  modal(
    '终局计分',
    '<div class="winner">' +
      icon('crown', 32) +
      '<h3>' +
      seatName(s.ranking[0], g) +
      '获胜</h3></div>' +
      s.ranking
        .map((i, rank) => {
          const p = s.players[i],
            add = p.finalPoints.reduce((a, b) => a + b, 0)
          return (
            '<section class="result" data-result-seat="' +
            i +
            '"><h3>' +
            (rank + 1) +
            '. ' +
            seatName(i, g) +
            '<b>' +
            p.score +
            ' 分</b></h3><p>对局积分 ' +
            (p.score - add) +
            '　' +
            labels.map((x, j) => x + ' +' + p.finalPoints[j]).join('　') +
            '</p></section>'
          )
        })
        .join('') +
      '<button class="primary wide" data-cmd="new">开始新对局</button>',
  )
}
function newGame() {
  if (busy) {
    toast('本次行动结算后即可新开对局。')
    return
  }
  modal(
    '新对局',
    '<form id="new-form"><div class="setup-players"><label>玩家人数<select name="count">' +
      [2, 3, 4]
        .map(
          (i) =>
            '<option ' +
            (i === (g?.count || 2) ? 'selected' : '') +
            ' value="' +
            i +
            '">' +
            i +
            ' 人</option>',
        )
        .join('') +
      '</select></label><label>本机玩家<select name="humans"></select></label><label>AI 难度<select name="level">' +
      difficultyNames
        .map(
          (n, i) =>
            '<option value="' +
            i +
            '" ' +
            (i === (g?.level ?? 1) ? 'selected' : '') +
            '>' +
            n +
            '</option>',
        )
        .join('') +
      '</select></label></div>' +
      (s
        ? `<label class="setup-layout">公国版图<select name="mapMode">
            <option value="standard">标准 · 一号公国</option>
            <option value="custom">自选 · 分别设置版图与城堡</option>
            ${s.boardLabels?.length > 9 ? '<optgroup label="扩展版图 · 全员共用">' +
              s.boardLabels.slice(9).map((name, i) =>
                `<option value="${i + 10}">${name} 号公国 · ${i === 8 ? '德国锦标赛' : 'Spielbox'}</option>`).join('') +
              '</optgroup>' : ''}
           </select></label><div id="map-setup"></div>`
        : '') +
      `<label class="tile-pack">
        <span class="pack-art" aria-hidden="true">
          <span class="tile">${art({ color: 4, kind: 10 })}</span>
          <span class="tile">${art({ color: 4, kind: 9 })}</span>
        </span>
        <span><strong>板块扩展包</strong><small>起重机、鹅、白城堡和知识 27–29</small></span>
        <input type="checkbox" name="tilePack" ${hasTilePack(g?.expansions) ? 'checked' : ''}>
      </label>` +
      (s && !s.finished && g.history.length
        ? '<p class="notice">开始后会替换本机当前的对局存档。</p>'
        : '') +
      '<button type="submit" class="primary wide">开始对局 ' +
      icon('arrow') +
      '</button></form>',
    'setup-dialog',
  )
  const form = document.querySelector('#new-form')
  const mapConfig = Array.from({ length: 4 }, (_, i) => ({
    id: g?.maps?.[i] || 1,
    castle: g?.autoStarts?.[i] ? -2 : g?.castles?.[i],
  }))
  function startFor(m, seat) {
    if (m.castle === -2 && +form.count.value !== 2) return -1
    const auto = +form.count.value === 2 && seat >= +form.humans.value
    return m.castle ?? (auto ? -2 : -1)
  }
  function setupMaps() {
    if (!form.mapMode) return
    const area = form.querySelector('#map-setup')
    if (form.mapMode.value === 'standard') {
      area.innerHTML = ''
      return
    }
    const shared = Number(form.mapMode.value)
    if (shared) for (const m of mapConfig) {
      if (m.id !== shared) { m.id = shared; m.castle = undefined }
    }
    area.innerHTML = mapConfig
      .slice(0, +form.count.value)
      .map((m, seat) => {
        const cells = s.boards[m.id - 1]
        const start = startFor(m, seat)
        const [first, second] = start === -2 ? s.expertStarts[m.id - 1] : []
        const options = cells
          .flatMap((v, i) =>
            v[3] === 0
              ? [
                  '<option value="' +
                    i +
                    '" ' +
                    (start === i ? 'selected' : '') +
                    '>第 ' +
                    (i + 1) +
                    ' 格 · ' +
                    v[2] +
                    ' 点</option>',
                ]
              : [],
          )
          .join('')
        return (
          '<div class="setup-seat"><h4>' +
          seatName(seat, { humans: +form.humans.value }) +
          '</h4>' + (shared ? '' : '<label>庄园<select data-seat="' +
          seat +
          '" data-field="id">' +
          s.boards
            .map(
              (_, j) =>
                (j === 9 ? '<optgroup label="扩展版图">' : '') + '<option value="' +
                (j + 1) +
                '" ' +
                (m.id === j + 1 ? 'selected' : '') +
                '>第 ' +
                (s.boardLabels?.[j] ?? j + 1) +
                ' 号公国</option>',
            )
            .join('') +
          (s.boards.length > 9 ? '</optgroup>' : '') + '</select></label>') +
          '<div class="setup-map" aria-label="选择起始城堡">' +
          cells
            .map(([q, r, d, c], i) => {
              const center = start === -1 && m.id === 1 && q === 0 && r === 0
              const order = first !== second && (i === first ? '先' : i === second ? '后' : '')
              const marked = start === i || center || i === first || i === second
              const hint = order ? '（' + order + '手）' : ''
              return (
                '<button type="button" title="第 ' +
                (i + 1) +
                ' 格 · ' +
                d +
                ' 点' + hint + '" aria-label="第 ' +
                (i + 1) +
                ' 格，' +
                colors[c] +
                '，' +
                d +
                ' 点' + hint + '" data-start="' +
                seat +
                ':' +
                i +
                '" ' +
                (c === 0 ? '' : 'disabled') +
                ' class="c' +
                c +
                ' ' +
                (marked ? 'selected' : '') +
                '" style="left:' +
                (50 + (q + r / 2) * 14.2857) +
                '%;top:' +
                (50 + r * 13.63636) +
                '%">' +
                (marked ? order || '★' : c === 0 ? d : '') +
                '</button>'
              )
            })
            .join('') +
          '</div><label>起始城堡<select data-seat="' +
          seat +
          '" data-field="castle"><option value="-1">' +
          (m.id === 1 ? '默认 · 中央城堡' : '随机城堡格') +
          '</option>' +
          (+form.count.value === 2
            ? `<option value="-2" ${start === -2 ? 'selected' : ''}>${m.id > 9 ? '推荐选址 · 按地形' : '高手选址 · 按先后手'}</option>`
            : '') +
          options +
          '</select></label></div>'
        )
      })
      .join('')
  }
  if (form.mapMode) {
    if (g?.maps) form.mapMode.value = g.maps[0] > 9 && g.maps.every(id => id === g.maps[0])
      ? String(g.maps[0]) : 'custom'
    form.mapMode.onchange = setupMaps
    form.querySelector('#map-setup').onchange = (e) => {
      const { seat, field } = e.target.dataset
      if (field === 'id') {
        mapConfig[seat].id = +e.target.value
        mapConfig[seat].castle = undefined
      }
      if (field === 'castle') mapConfig[seat].castle = +e.target.value
      setupMaps()
    }
    form.querySelector('#map-setup').onclick = (e) => {
      const button = e.target.closest('[data-start]')
      if (!button || button.disabled) return
      const [seat, i] = button.dataset.start.split(':').map(Number)
      mapConfig[seat].castle = i
      setupMaps()
    }
  }
  function seatsSelect(num) {
    const old = Number(form.humans.value) || g?.humans || 1
    form.humans.innerHTML = Array.from(
      { length: num },
      (_, i) =>
        '<option value="' +
        (i + 1) +
        '" ' +
        (Math.min(num, old) === i + 1 ? 'selected' : '') +
        '>' +
        (i === 0
          ? '1 人 · 对战 AI'
          : i + 1 === num
            ? num + ' 人 · 同机轮流'
            : i + 1 + ' 人 · 其余为 AI') +
        '</option>',
    ).join('')
    form.level.disabled = +form.humans.value === num
    setupMaps()
  }
  seatsSelect(+form.count.value)
  form.count.onchange = () => seatsSelect(+form.count.value)
  form.humans.onchange = () => {
    form.level.disabled = +form.humans.value === +form.count.value
    setupMaps()
  }
  form.onsubmit = async (e) => {
    e.preventDefault()
    if (busy) return
    const config = {
      ...defaults(),
      count: +form.count.value,
      humans: +form.humans.value,
      level: +form.level.value,
      expansions: tilePack(form.elements.tilePack.checked),
    }
    if (form.mapMode && form.mapMode.value !== 'standard') {
      config.maps = mapConfig.slice(0, config.count).map((m) => m.id)
      config.castles = mapConfig.slice(0, config.count).map(startFor)
    }
    busy = true
    form.querySelector('[type=submit]').disabled = true
    try {
      const next = await request(config)
      if (config.castles?.includes(-2)) {
        // Keep replays stable if the expert picks change in a later version.
        config.autoStarts = config.castles.map((cell) => cell === -2)
        config.castles = config.castles.map((cell, i) =>
          cell === -2 ? next.players[i].estate.findIndex(Boolean) : cell,
        )
      }
      g = config
      seat = 0
      selected = 0
      aiPaused = false
      setState(next, null)
      save()
      close()
    } catch (err) {
      toast(err.message)
      form.querySelector('[type=submit]').disabled = false
    } finally {
      busy = false
      render()
      schedule()
    }
  }
}
function unavailable(e) {
  hideTileTooltip()
  app.setAttribute('aria-busy', 'false')
  app.innerHTML =
    '<div class="error-box"><h2>未能打开棋桌</h2><p>' +
    escape(e.message) +
    '</p><button class="primary" data-cmd="reload">重新读取</button> <button data-cmd="new">开始新对局</button></div>'
}
document.addEventListener('click', (e) => {
  const button = e.target.closest('button[data-cmd]')
  if (!button || button.disabled) return
  const [cmd, x, y] = button.dataset.cmd.split(':')
  if (cmd === 'undo-round' && s) return openRoundUndo()
  if (cmd === 'cancel-undo') return cancelRoundUndo()
  if (cmd === 'confirm-undo' && s) return undoRound()
  if (cmd === 'continue-ai' && g?.waitForAI && !busy && !undoRoundOpen) {
    delete g.waitForAI
    save()
    render()
    schedule()
    return
  }
  if (pendingAction) {
    if (busy) return
    if (cmd === 'confirm-action') {
      commitAction(pendingAction.index)
      return
    }
    if (cmd === 'cancel-confirmation') {
      cancelChoice(e.detail === 0)
      return
    }
  }
  if (cmd === 'close') {
    close()
    return
  }
  if (cmd === 'new') {
    newGame()
    return
  }
  if (cmd === 'rules' || cmd === 'guide') {
    modal('规则手册', guide(x || 'play', s?.expansions), 'guide-dialog')
    return
  }
  if (cmd === 'reload') {
    location.reload()
    return
  }
  if (!s) return
  switch (cmd) {
    case 'table':
      close()
      app
        .querySelector('.table-scroll')
        ?.scrollTo({ top: 0, behavior: 'smooth' })
      break
    case 'history':
      history()
      break
    case 'replay':
      replay(Number(x))
      break
    case 'seat': {
      seat = Number(x)
      render()
      const estate = document.getElementById('estate-panel')
      const heading = estate
        .querySelector('.panel-head')
        .getBoundingClientRect()
      const table = estate.closest('.table-scroll').getBoundingClientRect()
      if (e.detail === 0) estate.focus({ preventScroll: true })
      if (
        heading.top < table.top ||
        heading.bottom > table.bottom ||
        window.matchMedia('(max-width: 720px)').matches
      )
        estate.scrollIntoView({ block: 'start' })
      break
    }
    case 'die': {
      if (Number(x) === selected && seat === s.active) return
      const storage = tableChoice?.storage
      const pickingTile = tableChoice?.type === 'place'
      const preview = pendingAction && s.actions[pendingAction.index]
      clearSelection()
      selected = Number(x)
      seat = s.active
      if (pickingTile) return chooseOnTable('reserve', 'place', '', { keyboard: e.detail === 0 })
      if (storage !== undefined) {
        holdTile(storage)
        if (preview?.kind === 'place') {
          const next = s.actions.findIndex(
            (a) => a.kind === 'place' && a.tile === storage &&
              a.cell === preview.cell && onDice(a),
          )
          if (next >= 0) return selectAction(next, `cell:${preview.cell}`)
        }
      }
      render()
      if (e.detail === 0)
        app
          .querySelector('[data-cmd="die:' + selected + '"]')
          ?.focus({ preventScroll: true })
      break
    }
    case 'locate': {
      const depot = document.getElementById('depot-' + x)
      depot.focus({ preventScroll: true })
      depot.scrollIntoView({ block: 'nearest' })
      break
    }
    case 'depot':
      tileAt(Number(x), Number(y))
      break
    case 'pay': {
      const index = Number(x)
      if (tableChoice?.type === 'payment' && tableChoice.list.includes(index)) {
        const action = s.actions[index]
        tileAt(action.depot, action.tile, action.kind, `pay:${index}`)
      }
      break
    }
    case 'cargo':
      cargoAt(Number(x))
      break
    case 'sell-good': {
      const index = Number(x)
      if (
        seat === s.active &&
        s.actions[index]?.kind === 'sell' &&
        onDice(s.actions[index])
      )
        selectAction(index, `sell-good:${index}`)
      break
    }
    case 'explain-cargo':
      toast(
        s.effect === 7
          ? '本次装船无法从这里装入货物。'
          : '建造船只后，点这里装货。六角地块可用骰子拿到预备区。',
      )
      break
    case 'hold':
      if (!human() || busy) return
      if (seat !== s.active) {
        seat = s.active
        render()
      }
      stockAt(Number(x), e.detail === 0)
      break
    case 'inspect-cell':
    case 'inspect-storage': {
      const owner = Number(x)
      const p = s.players[owner]
      const t = (cmd === 'inspect-cell' ? p.estate : p.storage)[Number(y)]
      if (t) inspectTile(t)
      else toast(seatName(owner, g) + '的领地 · 第 ' + (Number(y) + 1) + ' 格')
      break
    }
    case 'storage':
      stockAt(Number(x), e.detail === 0)
      break
    case 'cell':
      cellAt(Number(x))
      break
    case 'kind':
      chooseKind(x, e.detail === 0)
      break
    case 'cancel-placement':
      cancelChoice(e.detail === 0)
      break
    case 'hint':
      hint()
      break
    case 'play':
      selectAction(Number(x), `play:${x}`)
      break
    case 'result':
      result()
      break
    case 'supply':
      supply()
      break
    case 'retry':
      aiPaused = false
      close()
      schedule()
      break
  }
})
function cancelChoice(keyboard) {
  const origin = pendingAction?.origin
  const slot = tableChoice?.storage ?? -1
  const fromReserve = tableChoice?.area === 'reserve'
  clearSelection()
  render()
  if (keyboard) {
    const back =
      slot >= 0
        ? `[data-cmd="storage:${slot}"]`
        : fromReserve
          ? (g.count === 2 ? '#reserve-tray-' + s.active : '#reserve-tray')
          : '.turn .move:not(:disabled)'
    const source = origin && app.querySelector(`[data-cmd="${origin}"]`)
    const target = source || app.querySelector(back)
    target?.focus({ preventScroll: true })
  }
}
document.addEventListener('keydown', (e) => {
  if (e.key !== 'Escape' || dialog.open || busy) return
  if (undoRoundOpen) return cancelRoundUndo()
  if (pendingAction || tableChoice) cancelChoice(true)
})
async function start() {
  if (!g) {
    unavailable(Error('本机存档格式无法识别。可以新开一局。'))
    return
  }
  try {
    setState(await request(g))
    save()
    render()
    schedule()
  } catch (e) {
    unavailable(e)
  }
}
start()
