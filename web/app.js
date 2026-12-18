import { icon, crest } from './icons.js'
import {
  board,
  hero,
  recordedTurns,
  roundNumber,
  moveBadge,
  moveImage,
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
import { scoreDetail, scoreSheet } from './score.js'
import { depotTileActions } from './decision.js'
import { cargoConfirmation, cargoOptions, cargoPicker, shipment } from './cargo.js'
import { attachTileTooltip } from './tile-tooltip.js'
import { followUp, highlightSites, outcome, placementReason } from './preview.js'
import { attachDrag } from './drag.js'
import { capturePieces, animatePieces } from './piece-motion.js'
import { animateResources } from './resource-motion.js'
import { speeds, startsTurn, actionFrame, turnBanner, changes, rivalLog } from './opponent.js'
import { castleSelection, mapPreview, prepareOpening } from './opening.js'
const app = document.querySelector('#app'),
  dialog = document.querySelector('#dialog'),
  content = document.querySelector('#dialog-content')
const hideTileTooltip = attachTileTooltip(
  app,
  document.querySelector('#tile-tooltip'),
  previewMarket,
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
  opening: { index: 0 },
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
  playback = null,
  inspection = null,
  traceRequest = null,
  busy = false,
  timer,
  toastTimer,
  clearMotion,
  storeWarn = false
const human = () => s && !g.opening && !s.finished && !playback && !inspection && s.active < g.humans
const pace = () => speeds[g.speed] ?? speeds[1]
const introducing = () => !playback && !s.finished && !g.waitForAI && s.active >= g.humans && pace().intro && startsTurn(s)
const wideTable = window.matchMedia?.('(min-width: 1080px) and (aspect-ratio > 1/1)')
wideTable?.addEventListener('change', () => render())
function activeMap() {
  return app.querySelector(`[data-view-seat="${s.active}"] .hexmap`)
}
function previewMarket(button, note) {
  const move = s.actions[button.dataset.forecast]
  if (!move || busy || undoRoundOpen) return
  const player = s.players[s.active]
  const { summary, costs } = followUp(player, move)
  const payment = move.kind === 'buy' ? '银币购买' : move.die < 0 ? '奖励拿取' : `骰 ${player.dice[move.die]} 拿取`
  note.textContent = `${payment}${move.workers ? '（耗 ' + move.workers + ' 工人）' : ''} → ${summary}`
  if (!pendingAction && !tableChoice?.slotActions && tableChoice?.type !== 'hint' &&
      player.used.some((used, index) => !used && index !== move.die))
    return highlightSites(activeMap(), costs.values())
}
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
function displayedState() {
  return playback?.result ?? s
}
function render() {
  if (!s) return
  clearMotion?.()
  clearMotion = null
  hideTileTooltip()
  app.setAttribute('aria-busy', String(busy))
  if (g.opening) {
    app.innerHTML = castleSelection(g, s, busy)
    return
  }
  const scrollTop = app.querySelector('.table-scroll')?.scrollTop || 0
  const paired = g.count === 2
  const shown = inspection?.before ?? displayedState()
  const viewed = inspection || playback || introducing() ? shown.active : seat
  const besideBoard = wideTable?.matches && !paired && viewed === shown.active
  const review = undoRoundOpen ? null : inspection ?? playback
  const before = review?.before ?? s
  const locked = busy || undoRoundOpen || !!inspection
  const watching = !undoRoundOpen && (review || introducing())
  const dock = wideTable?.matches && paired ? { before, busy: locked, playback: review } : null
  const latest = recordedTurns(shown, g)[0]
  const controls = turn(before, g, selected, human(), locked, inspection ? traceControls() : actionStep(latest),
    !inspection && !undoRoundOpen && (!busy || aiController !== null) && roundStartIndex() >= 0, !inspection && canUndoStep(),
    review, !!dock)
  const journal = inspection?.turn ?? (watching && startsTurn(before) && review?.stage !== 'result'
    ? { id: before.active, phase: before.phase, round: before.round, moves: [] }
    : latest)
  const pendingMove = !inspection && review && review.stage !== 'result' ? review : null
  const focus = inspection?.step ?? (review?.stage === 'result' ? shown.log.length : -1)
  const statusLog = dock && journal?.id >= g.humans
    ? rivalLog(journal, focus, pendingMove, seatName(journal.id, g)) : ''
  const estateFor = (id) => estate(shown, g, id, selected, human(),
    inspection ? -1 : tableChoice?.storage ?? -1, inspection ? [] : tableChoice?.reserveTargets,
    !inspection && pendingAction && s.actions[pendingAction.index].kind === 'place'
      ? s.actions[pendingAction.index] : null,
    { controls: besideBoard ? controls : '', dock,
      journal: dock || id < g.humans ? '' : journal?.id === id ? rivalLog(journal, focus, pendingMove)
        : rivalLog(recordedTurns(shown, g, id)[0]),
      spotlight: watching && id === shown.active,
      banner: watching && !review && id === shown.active ? turnBanner(shown, g) : '' })
  app.innerHTML =
    (besideBoard || dock ? '' : controls) +
    hero(shown, g, inspection?.turn ?? latest, statusLog) +
    `<div class="table-jumps" aria-label="棋桌定位"${undoRoundOpen ? ' inert' : ''}>
      <button data-cmd="jump:home">领地</button><button data-cmd="jump:reserve">预备区</button>
      <button data-cmd="jump:market">公共货仓</button><button data-cmd="jump:others">${paired ? '对手' : '玩家'}</button>
    </div><div class="table-scroll"${undoRoundOpen && !besideBoard ? ' inert' : ''}>` +
    (paired ? '' : seats(shown, g, viewed)) +
    `<div class="table-grid${paired ? ' duel-table' : ''}${dock ? ' docked' : besideBoard ? ' side-table' : ''}">` +
    estateFor(paired ? 0 : viewed) +
    market(shown, selected, human(), selectedDepotMethod(), g) +
    (paired ? estateFor(1) : '') +
    '</div><footer class="table-foot">' +
    (paired ? terrainLegend() + `<div class="board-decision-key" aria-label="棋盘标记">
      <span><i class="key-match"></i>仅同点</span><span><i class="key-ready">✓</i>可直接建造</span>
      <span><i class="key-adjust">1</i>调点工人数</span></div>` : '') +
    '<small>' + icon('check', 13) + (storeWarn ? '本局暂未保存' : '本机自动保存') +
    ' · ' + activeRules(s) + '</small></footer></div>' + (dock ? controls : '')
  app.querySelector('.table-scroll').scrollTop = inspection ? inspection.scroll : scrollTop
  const rows = app.querySelector('.rival-rows')
  if (rows && rows.scrollHeight > rows.clientHeight) {
    const active = rows.querySelector('[aria-current]')
    rows.scrollTop = active ? active.offsetTop + active.offsetHeight - rows.clientHeight : rows.scrollHeight
  }
  if (inspection) {
    highlightIntent(inspection)
    for (const button of app.querySelectorAll('button:not([data-cmd^="trace:"]):not([data-cmd="leave-trace"]):not([data-cmd^="jump:"])'))
      button.disabled = true
    app.querySelector('[data-cmd="leave-trace"]')?.focus({ preventScroll: true })
    return
  }
  if (besideBoard && undoRoundOpen)
    for (const control of app.querySelectorAll('.table-scroll button:not(#action-panel button)'))
      control.disabled = true
  if (review?.stage === 'preview') {
    document.querySelector('#toast').classList.remove('show')
    highlightIntent(playback)
  } else if (review?.stage === 'moving') {
    highlightLanding(review)
  } else if (latest && latest.moves.at(-1).step === s.log.length && !pendingAction && !tableChoice) {
    const owner = `[data-view-seat="${latest.id}"]`
    for (const { entry } of latest.moves) {
      const move = entry[5]
      if (move.cell >= 0) app.querySelector(`${owner} [data-cell="${move.cell}"]`)?.classList.add('last-built')
      if (latest.phase === shown.phase)
        for (const depot of [move.depot, move.depot2])
          if (depot >= 0) app.querySelector(depot === 6 ? '.black-market' : '#depot-' + (depot + 1))?.classList.add('last-source')
    }
    const last = latest.moves.findLast(({ entry }) => entry[5].kind !== 'end')?.entry[5]
    if (last?.slot >= 0) app.querySelector(`${owner} [data-slot="${last.slot}"]`)?.classList.add('last-received')
  }
  if (watching && paired && !dock && window.matchMedia?.('(max-width: 720px)').matches) {
    if (!review) app.querySelector('.rival-active')?.scrollIntoView({ block: 'start' })
    if (review?.stage === 'preview') app.querySelector('.ai-source')?.scrollIntoView({ block: 'nearest' })
    if (review?.stage === 'moving') app.querySelector('.ai-destination')?.scrollIntoView({ block: 'nearest' })
    if (review?.stage === 'result') app.querySelector('.rival-log')?.scrollIntoView({ block: 'nearest' })
  }
  if (tableChoice?.type === 'cell' && seat === s.active)
    app
      .querySelector(`[data-cmd="cell:${tableChoice.cell}"]`)
      ?.classList.add('pending-target')
  const targetIndex = previewIndex()
  if (targetIndex !== undefined) {
    const a = s.actions[targetIndex]
    if (a.kind === 'collect') {
      const { depots, goods } = shipment(s, targetIndex)
      for (const depot of depots) {
        const source = app.querySelector('#depot-' + (depot + 1))
        source.classList.add('cargo-selected')
        for (const stack of source.querySelectorAll('[data-good]'))
          if (goods[stack.dataset.good]) stack.classList.add('cargo-chosen')
      }
    }
    if (a.kind === 'place' && seat === s.active) {
      app
        .querySelector(`[data-cmd="cell:${a.cell}"]`)
        ?.classList.add('pending-target')
    }
    if (a.kind === 'take' || a.kind === 'buy') {
      highlightSites(activeMap(), followUp(s.players[s.active], a).costs.values(), true)
      app
        .querySelector(`[data-cmd="depot:${a.depot}:${a.tile}"]`)
        ?.classList.add('pending-target')
    }
    if (a.kind === 'sell')
      app
        .querySelector(`[data-cmd="sell-good:${targetIndex}"]`)
        ?.classList.add('pending-target')
  }
}
function highlightIntent({ before, next }) {
  const action = before.actions[next.choice]
  const owner = `[data-view-seat="${before.active}"]`
  const mark = selector => app.querySelector(selector)?.classList.add('ai-source')
  if (action.kind === 'take' || action.kind === 'buy') {
    mark(`[data-cmd="depot:${action.depot}:${action.tile}"]`)
    app.querySelector(`${owner} .reserve-space:nth-child(${next.log.at(-1)[5].slot + 1})`)?.classList.add('ai-destination')
  } else if (action.kind === 'place') {
    mark(`${owner} [data-slot="${action.tile}"]`)
    app.querySelector(`${owner} [data-cell="${action.cell}"]`)?.classList.add('ai-target')
  } else if (action.kind === 'sell') {
    mark(`${owner} .goods-stacks [data-good="${action.good}"]`)
    app.querySelector(`${owner} .sold-tray`)?.classList.add('ai-destination')
  } else if (action.kind === 'collect') {
    for (const depot of shipment(before, next.choice).depots)
      mark(`#depot-${depot + 1} .depot-goods`)
    if (action.mask) app.querySelector(`${owner} .goods-tray`)?.classList.add('ai-destination')
  } else if (action.kind === 'workers' || action.kind === 'hire') {
    if (action.kind === 'hire') mark(`${owner} .treasury`)
    mark(`${owner} .workforce`)
  } else if (action.kind === 'copy') {
    const crane = before.log.findLast(entry => entry[0] === before.active && entry[5].kind === 'place')
    if (crane) app.querySelector(`${owner} [data-cell="${crane[5].cell}"]`)?.classList.add('last-built')
  }
}
function highlightLanding({ before, next }) {
  const owner = `[data-view-seat="${before.active}"]`
  const info = next.log.at(-1)[5]
  const destination = info.cell >= 0 ? `[data-cell="${info.cell}"]`
    : info.slot >= 0 ? `[data-slot="${info.slot}"]`
    : { sell: '.sold-tray', collect: '.goods-tray', workers: '.workforce', hire: '.workforce' }[info.kind]
  if (destination) app.querySelector(`${owner} ${destination}`)?.classList.add('ai-destination')
}
function previewIndex() {
  if (pendingAction) return pendingAction.index
  if (tableChoice?.type === 'hint') return tableChoice.list[0]
  if (tableChoice?.type === 'replace') return tableChoice.slotActions[0]
}
function setState(next, old = s) {
  playback = null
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
  if (g.count === 2 || wideTable?.matches || (g.humans > 1 && human() && (!old || old.active !== s.active)))
    seat = s.active
  if (seat >= g.count) seat = 0
}
function modal(title, body, kind = '') {
  if (aiController && !aiPaused) {
    stopAI()
    app.setAttribute('aria-busy', 'false')
  } else clearTimeout(timer)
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
function settings() {
  modal('操作设置', `<form id="preferences">
    <label>AI 行动速度<select name="speed">${speeds.map(({name, preview, moving, result}, index) =>
      `<option value="${index}"${index === (g.speed ?? 1) ? ' selected' : ''}>${name} · ${preview ? `选择 ${preview / 1000} 秒，执行 ${moving / 1000} 秒，结算 ${result / 1000} 秒` : `间隔 ${result / 1000} 秒`}</option>`
    ).join('')}</select></label>
    <p class="muted">标准和观赏会先提示对手回合，再逐步展示选择、执行和结算。点「暂停」可逐步看。快速和极速跳过演示，仍可点行动清单回看。</p>
    <label class="quick-option"><input type="checkbox" name="quick"${g.doubleClick ? ' checked' : ''}>双击同一地块、落点或货物直接确认</label>
    <h3>棋桌快捷操作</h3>
    <dl class="shortcuts">
      <dt>1 / 2</dt><dd>切换骰子</dd><dt>Enter</dt><dd>确认选中的行动</dd>
      <dt>Esc / 右键</dt><dd>取消选择</dd><dt>Ctrl / ⌘ + Z</dt><dd>撤销本轮最后一步真人行动</dd>
    </dl>
    <p>拖动货仓地块到预备区，或将预备地块拖至领地，松开后核对行动。手机长按地块可查看效果。</p>
    <button class="primary wide" type="submit">完成</button></form>`)
  const form = content.querySelector('#preferences')
  form.onsubmit = event => {
    event.preventDefault()
    g.speed = Number(form.speed.value)
    g.doubleClick = form.quick.checked
    save()
    close()
  }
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
  if (!s || g.opening || (s.finished && !playback) || human() || busy || inspection || traceRequest || manualAI || aiPaused || undoRoundOpen || g.waitForAI || dialog.open || document.hidden)
    return
  const speed = pace()
  const delay = playback ? speed[playback.stage] : introducing() ? speed.intro : speed.preview ? 700 : speed.result
  timer = setTimeout(advanceAI, delay)
}
document.addEventListener('visibilitychange', schedule)
let aiPaused = false
let manualAI = false
function advanceAI() {
  if (busy || g.opening || dialog.open || document.hidden || inspection || undoRoundOpen || g.waitForAI || (s.finished && !playback)) return
  clearTimeout(timer)
  if (playback?.stage === 'preview' && pace().moving) {
    const { before, next } = playback
    const pieces = capturePieces(app)
    playback = { before, next, stage: 'moving', result: actionFrame(before, next, true) }
    render()
    clearMotion = animatePieces(app, pieces, before, playback.result, before.actions[next.choice], pace().moving / 1050)
    return schedule()
  }
  if (playback && playback.stage !== 'result') return applyAI(playback.next)
  if (playback) {
    const { before } = playback
    playback = null
    if (wideTable?.matches || human()) seat = s.active
    if (!s.finished && !human() && !startsTurn(s)) return ai()
    render()
    animateTurn(before)
    if (human() && g.count === 2 && window.matchMedia?.('(max-width: 720px)').matches)
      app.querySelector(`[data-view-seat="${s.active}"]`)?.scrollIntoView({ block: 'start' })
    if (s.finished) return result()
    if (introducing()) return schedule()
  }
  if (!human()) ai()
}
function applyAI(next) {
  const before = s
  g.history.push(next.choice)
  setState(next)
  save()
  if (!pace().preview) return finishAction(before, next.choice)
  playback = { before, next, stage: 'result', result: actionFrame(before, next, false) }
  if (wideTable?.matches) seat = before.active
  render()
  clearMotion = animateResources(app, before, playback.result)
  schedule()
}
async function ai() {
  if (human() || busy || s.finished || dialog.open || aiPaused || undoRoundOpen || g.waitForAI) return
  const previous = s
  const controller = new AbortController()
  aiController = controller
  let next
  busy = true
  app.setAttribute('aria-busy', 'true')
  try {
    next = await request(g, 2, controller.signal)
    if (controller.signal.aborted) return
    if (next.choice < 0) throw Error('当前局面没有可用的 AI 行动。')
  } catch (e) {
    if (controller.signal.aborted) return
    aiPaused = true
    modal(
      'AI 行动暂停',
      '<p>' +
        escape(e.message) +
        '</p><button class="primary" data-cmd="retry">重试</button>',
    )
  }
  if (aiController !== controller) return
  aiController = null
  busy = false
  if (aiPaused) return render()
  if (!pace().preview) return applyAI(next)
  playback = { before: previous, next, stage: 'preview' }
  if (wideTable?.matches) seat = previous.active
  render()
  const table = app.querySelector('.table-scroll')
  if (g.count === 2 && table.scrollTop > 0 && table.scrollTop < 70 &&
      window.matchMedia('(min-width: 961px)').matches) table.scrollTop = 0
  schedule()
}
function selectAction(index, origin) {
  const action = s.actions[index]
  if (!human() || busy || !action || pendingAction?.index === index) return
  if (!['take', 'buy', 'sell', 'place', 'workers', 'skip', 'collect'].includes(action.kind))
    return commitAction(index)
  if (action.kind === 'place') {
    seat = s.active
    if (tableChoice?.storage !== action.tile) holdTile(action.tile)
  } else {
    if (action.preview?.builds) seat = s.active
    if (tableChoice?.type === 'destination' || tableChoice?.type === 'cell') tableChoice = null
  }
  pendingAction = { index, origin }
  render()
  app.querySelector('.action-confirmation')?.focus({ preventScroll: true })
  if (action.kind === 'place')
    app.querySelector('.hex.pending-target')?.scrollIntoView({ block: 'nearest' })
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
    action && !document.hidden && !dialog.open && app.ownerDocument?.defaultView &&
    !(previous.active >= g.humans && g.speed >= 2)
  // The old pieces are still on the table until render replaces them below.
  const before = visible ? capturePieces(app) : null
  render()
  if (action && !playback) {
    const who =
      previous.active === 0 && g.humans === 1
        ? ''
        : seatName(previous.active, g) + ' · '
    const benefit = action.kind === 'place' ? outcome(previous, action) : ''
    toast(who + action.label + (benefit ? ' · ' + benefit : ''))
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
  const newRound = !playback && (previous.round !== s.round || previous.phase !== s.phase)
  if (newRound) {
    for (const group of app.querySelectorAll('.dice-group')) group.classList.add('new-roll')
    const suppliedGood = s.phaseGoods[s.round - 1]
    app
      .querySelector(`#depot-${s.white} [data-good="${suppliedGood}"]`)
      ?.classList.add('new-delivery')
  } else if (action?.die >= 0) {
    const rosterDie = `[data-player="${previous.active}"] .seat-dice .die:nth-child(${action.die + 1})`
    app.querySelector(rosterDie)?.classList.add('die-played')
    if (displayedState().active === previous.active)
      app
        .querySelector(`[data-cmd="die:${action.die}"] .die`)
        ?.classList.add('die-played')
  }
  if (!playback && (s.active !== previous.active || newRound))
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
  seat = s.active
  if (action.die >= 0) selected = action.die
  chooseOnTable('turn', 'hint', '建议行动', { list: [choice] })
  app.querySelector('.pending-target')?.scrollIntoView({ block: 'nearest' })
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
    const benefit = outcome(s, a)
    if (benefit && a.kind !== 'workers') detail += ' · ' + benefit
    if (type === 'hint') {
      if (a.preview?.builds) detail += ' · ' + t.desc
      if (a.kind === 'workers') detail += ' · 工人可为后续行动调点'
    }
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
function canUndoStep() {
  const last = s.log.at(-1)
  return !undoRoundOpen && (!busy || aiController !== null) && !!last &&
    last[0] < g.humans && last[1] === s.phase && last[2] === s.round
}
function stopAI() {
  clearTimeout(timer)
  if (!aiController) return
  aiController.abort()
  aiController = null
  busy = false
}
function openRoundUndo() {
  if (undoRoundOpen || (busy && !aiController) || roundStartIndex() < 0) return
  stopAI()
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
async function undo(step = false) {
  const start = step ? g.history.length - 1 : roundStartIndex()
  if (step ? !canUndoStep() : !undoRoundOpen || busy || start < 0) return
  stopAI()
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
    toast(step ? '已撤销上一步。' : `已回到 ${phases[s.phase - 1]} 阶段第 ${s.round} 轮开始。`)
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
function opponentStep(latest) {
  const before = playback?.before ?? s
  const current = latest?.id === before.active && latest.phase === before.phase && latest.round === before.round
  const moves = current ? latest.moves : []
  const preview = playback?.stage === 'preview'
  const moving = playback?.stage === 'moving'
  const settled = playback?.stage === 'result'
  const entry = playback?.next.log.at(-1)
  const info = entry?.[5]
  const player = before.players[before.active]
  const name = seatName(before.active, g)
  const number = moves.length + (settled ? 0 : 1)
  const round = `第 ${roundNumber(before.phase, before.round)} 轮`
  const title = entry ? `第 ${number} 步 · ${preview ? '准备行动' : moving ? '执行中' : '行动结果'}` : '选择行动'
  const cost = info?.cost ? ` · 花费 ${info.cost} 名工人` : ''
  const dieText = info?.face ? `第 ${info.die + 1} 枚骰子 · ${info.face} 点${cost}`
    : info?.kind === 'hire' ? '不耗骰子'
    : entry ? (effectNames[before.effect] ? effectNames[before.effect] + '奖励' : '不耗骰子') : ''
  const description = entry ? escape(entry[4].split(' · 骰')[0]) : `本轮骰子 ${player.dice.join(' 点、')} 点`
  const details = []
  if (info?.slot >= 0) details.push(`放入预备区第 ${info.slot+1} 槽`)
  if (info?.kind === 'place' && info.piece && preview) details.push(escape(info.piece.desc))
  if (settled) {
    if (entry[3]) details.push(scoreDetail(s, entry))
    const resources = changes([entry], false)
    if (resources) details.push(resources)
    if (s.effect && info.kind !== 'hire') details.push(`触发${effectNames[s.effect]}奖励`)
  }
  const nextLabel = settled && s.finished ? '查看终局' : settled && s.active < g.humans ? '开始我的回合'
    : preview ? '执行这步' : moving ? '看结果' : '下一步'
  return `<div class="table-choice ai-feed ai-${playback?.stage ?? 'intro'}">
    ${moveImage(info)}
    <div role="status"><small><span class="ai-context">${name} · ${round}　</span>${title}${manualAI ? ' · 已暂停' : ''}</small>
    <strong>${dieText ? `<span class="ai-die">${dieText}</span><span class="ai-arrow"> → </span>` : ''}${description}${settled && entry[3] ? `　+${entry[3]} 分` : ''}</strong>
    ${details.length ? `<small>${details.join(' · ')}</small>` : ''}</div>
    <div class="ai-tools"><button class="primary" data-cmd="next-ai">${nextLabel}</button>
    <button data-cmd="toggle-ai">${manualAI ? '继续自动' : '暂停'}</button></div></div>`
}
function actionStep(latest) {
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
  if (playback || (!human() && !s.finished)) return opponentStep(latest)
  if (pendingAction && s.actions[pendingAction.index].kind === 'collect')
    return cargoConfirmation(s, pendingAction.index, busy)
  if (pendingAction) return actionConfirmation(s, pendingAction.index, busy)
  if (human() && s.effect === 7 && (!tableChoice || tableChoice.type === 'cargo'))
    return cargoPicker(s, tableChoice)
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
function cargoAt(depot, good, other) {
  if (busy || !human()) return
  const options = cargoOptions(s).filter(option =>
    option.depots.includes(depot) && (other === undefined || option.depots.includes(other)) &&
    (good === undefined || option.goods[good])).map(option => option.index)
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
  const forecast = s.actions[previewIndex()]
  if (forecast?.preview?.builds) {
    const move = followUp(player, forecast).costs.get(i)
    const tile = actionTile(forecast)
    if (!move) return toast(`按剩余骰子和工人，「${tile.name}」不能立即建在这里。`)
    const cost = move.workers ? `耗 ${move.workers} 名工人` : '免工'
    return toast(`这是预测落点。取得「${tile.name}」后可用 ${player.dice[move.die]} 点骰子建造，${cost}。`)
  }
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
    return toast(placementReason(s, selected, selectedStorage, i) || '当前不能在这里建造。')
  }
  if (!options.length) {
    const color = s.boards[player.map - 1][i][3]
    const slot = player.storage.findIndex(tile => tile.color === color || tile.color === 6)
    if (slot >= 0) return toast(placementReason(s, selected, slot, i) || '请先选择预备地块。')
    return toast(`这里是${colors[color]}格，预备区还没有这种地块。`)
  }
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
function salesLedger(id) {
  const player = s.players[id]
  const records = recordedTurns(s, g, id).flatMap(turn =>
    turn.moves.filter(({entry}) => entry[5].kind === 'sell').reverse())
  const score = records.reduce((sum, {entry}) => sum + entry[3], 0)
  const stacks = player.sold.map((count, good) =>
    `<div class="sale-type${count ? '' : ' unsold'}"><img class="sold-face" src="assets/goods/${good+1}.webp" alt="">
      <strong>${good+1} 号</strong><span>${count ? `已售 ${count} 枚` : '未出售'}</span></div>`).join('')
  const rows = records.map(({ entry, step }) => {
    const [, phase, round, gain, , info] = entry
    return `<button class="sale-entry" data-cmd="replay:${step}">
      <span>第 ${roundNumber(phase, round)} 轮<small>${info.face ? `骰子 ${info.face} 点` : '奖励出售'}</small></span>
      ${moveImage(info)}<strong>${info.good + 1} 号货物 ×${info.quantity}</strong>
      <span><b>+${gain} 分</b><small>银币 +${info.silver}${info.workers ? ` · 工人 ${info.workers > 0 ? '+' : ''}${info.workers}` : ''}</small></span>
      ${icon('arrow', 14)}</button>`
  }).join('')
  modal(`${seatName(id, g) === '你' ? '我' : seatName(id, g)}的出售记录`,
    `<div class="sales-total">已售 ${player.sold.filter(Boolean).length} 种 · ${player.sold.reduce((sum, count) => sum + count, 0)} 枚
    <b>卖货得分 ${score} 分</b></div><div class="sale-types">${stacks}</div>
    <h3>逐笔记录</h3>${rows}`, 'sales-dialog')
}
function opponents(onlySeat) {
  const groups = recordedTurns(s, g, onlySeat).map(({ id, phase, round, gain, moves }) =>
    `<section class="opponent-round"><h3>${seatName(id, g)} · 第 ${roundNumber(phase, round)} 轮
    <small>${phases[phase - 1]} 阶段第 ${round} 轮</small><b>+${gain} 分</b></h3>
    ${moves.map(({ entry, step }, index) => {
      const info = entry[5]
      const effects = [info.kind === 'place' && escape(info.piece.desc), scoreDetail(s, entry), ...[['银币', info.kind !== 'buy' && info.kind !== 'workers' && info.silver],
        ['工人', info.kind !== 'workers' && info.workers > 0 && info.workers], ['船轨', info.ships]]
        .filter(([, amount]) => amount).map(([name, amount]) => `${name} ${amount > 0 ? '+' : ''}${amount}`)]
        .filter(Boolean).join(' · ')
      return `<button data-cmd="replay:${step}"><b>${index+1}</b>${moveBadge(info)}${moveImage(info)}<span>${escape(entry[4])}
        ${effects ? `<small>${effects}</small>` : ''}</span>${icon('arrow', 15)}</button>`
    }).join('')}</section>`).join('')
  const title = onlySeat === undefined ? '对手行动' : `${seatName(onlySeat, g)}的行动记录`
  modal(title, '<p class="score-note">每回合按行动顺序排列，点任一步查看当时的棋盘。</p>' + groups)
}
// A trace always uses the position before the move. Even if a new round has
// started or the slot was reused, its die, source and destination still match.
async function trace(step) {
  if (undoRoundOpen || (busy && !aiController)) return
  const turn = recordedTurns(s, g).find(group => group.moves.some(move => move.step === step))
  if (!turn) return
  stopAI()
  traceRequest?.abort()
  const controller = new AbortController()
  traceRequest = controller
  try {
    const before = await request({ ...g, history: g.history.slice(0, step - 1) }, 0, controller.signal)
    if (controller.signal.aborted) return
    const next = { choice: g.history[step - 1], log: [s.log[step - 1]] }
    const scroll = inspection?.scroll ?? app.querySelector('.table-scroll').scrollTop
    inspection = { before, next, turn, step, scroll, stage: 'preview' }
    render()
    if (!wideTable?.matches)
      app.querySelector(`[data-view-seat="${turn.id}"]`)?.scrollIntoView({ block: 'nearest' })
  } catch (error) {
    if (!controller.signal.aborted) toast('读取行动失败，' + error.message)
  } finally {
    if (traceRequest === controller) {
      traceRequest = null
      schedule()
    }
  }
}
function leaveTrace() {
  traceRequest?.abort()
  traceRequest = null
  if (inspection) {
    const { step, scroll } = inspection
    inspection = null
    render()
    app.querySelector('.table-scroll').scrollTop = scroll
    app.querySelector(`.rival-row[data-cmd="trace:${step}"]`)?.focus({ preventScroll: true })
  }
  schedule()
}
function traceControls() {
  const { turn, step, next } = inspection
  const moves = turn.moves.filter(({ entry }) => entry[5].kind !== 'end')
  const index = moves.findIndex(move => move.step === step)
  const entry = next.log[0]
  const nav = (move, text) => `<button ${move ? `data-cmd="trace:${move.step}"` : 'disabled'}>${text}</button>`
  return `<div class="table-choice ai-feed ai-trace">
    ${moveImage(entry[5])}
    <div role="status"><small>回看 · ${seatName(turn.id, g)} · 第 ${roundNumber(turn.phase, turn.round)} 轮 · 第 ${index + 1} / ${moves.length} 步</small>
    <strong>${escape(entry[4])}</strong><small>${changes([entry])}</small></div>
    <div class="ai-tools">${nav(moves[index - 1], '上一步')}${nav(moves[index + 1], '下一步')}
    <button class="primary" data-cmd="leave-trace">返回对局</button></div></div>`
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
        ' · 第 ' + roundNumber(log[1], log[2]) + ' 轮 · ' +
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
        ' 返回行动记录</button>' +
        (log?.[5].kind === 'sell' ? `<button class="review-entry" data-cmd="sales:${id}">返回出售记录</button>` : '') +
        (recordedTurns(s, g).length ? '<button class="review-entry" data-cmd="opponents">对手行动</button>' : ''),
      'review-dialog',
    )
    if (log?.[5].cell >= 0)
      content.querySelector(`[data-cell="${log[5].cell}"]`)?.classList.add('last-built')
  } catch (e) {
    if (serial === reviewRequest && dialog.open)
      modal('对局回看', '<p>' + escape(e.message) + '</p>')
  }
}
function supply(s = displayedState()) {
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
      s.track.map((i) => `${seatName(i, g)}（${s.players[i].ships} 格）`).join(' → ') +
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
  modal(s.finished ? '终局计分' : '分数明细', scoreSheet(s, g), 'score-dialog')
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
            <option value="custom">自选 · 分别设置版图</option>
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
      '<p class="muted">先确定行动顺位，再依次选择起始城堡。</p>' +
      '<button type="submit" class="primary wide">确定先后手 ' +
      icon('arrow') +
      '</button></form>',
    'setup-dialog',
  )
  const form = document.querySelector('#new-form')
  const mapConfig = Array.from({ length: 4 }, (_, i) => g?.maps?.[i] || 1)
  function selectedMaps() {
    const mode = form.mapMode?.value
    if (mode === 'custom') return mapConfig.slice(0, +form.count.value)
    return Array(+form.count.value).fill(Number(mode) || 1)
  }
  function setupMaps() {
    if (!form.mapMode) return
    const area = form.querySelector('#map-setup')
    const custom = form.mapMode.value === 'custom'
    const maps = selectedMaps()
    if (form.mapMode.value === 'standard') {
      area.innerHTML = ''
      return
    }
    area.innerHTML = (custom ? maps : maps.slice(0, 1)).map((map, seat) => {
      const selector = custom ? `<label>庄园<select data-seat="${seat}">${s.boards.map((_, j) =>
        `<option value="${j + 1}"${j + 1 === map ? ' selected' : ''}>第 ${s.boardLabels[j]} 号公国</option>`
      ).join('')}</select></label>` : ''
      return `<div class="setup-seat"><h4>${custom ? seatName(seat, { humans: +form.humans.value }) : '全员共用'}</h4>
        ${selector}${mapPreview(s.boards[map - 1])}</div>`
    }).join('')
  }
  if (form.mapMode) {
    if (g?.maps && !g.maps.every(id => id === 1))
      form.mapMode.value = g.maps[0] > 9 && g.maps.every(id => id === g.maps[0]) ? String(g.maps[0]) : 'custom'
    form.mapMode.onchange = setupMaps
    form.querySelector('#map-setup').onchange = event => {
      mapConfig[event.target.dataset.seat] = Number(event.target.value)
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
      speed: g?.speed,
      doubleClick: g?.doubleClick,
      count: +form.count.value,
      humans: +form.humans.value,
      level: +form.level.value,
      expansions: tilePack(form.elements.tilePack.checked),
    }
    config.maps = selectedMaps()
    config.castles = Array(config.count).fill(-1)
    busy = true
    form.querySelector('[type=submit]').disabled = true
    try {
      const next = await request(config)
      prepareOpening(config, next)
      g = config
      seat = 0
      selected = 0
      aiPaused = false
      manualAI = false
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
async function chooseCastle(cmd, id, cell) {
  const { index, order } = g.opening
  if (busy || order[index] !== id) return
  if (cmd === 'castle') {
    if (id >= g.humans || s.boards[g.maps[id] - 1][cell]?.[3] !== 0) return
    g.castles[id] = cell
    save()
    render()
    app.querySelector(`.castle-options [data-cmd="castle:${id}:${cell}"]`)?.focus({ preventScroll: true })
    return
  }
  if (g.castles[id] < 0) return
  if (index + 1 < order.length) {
    g.opening.index++
    save()
    render()
    app.querySelector('.opening')?.scrollIntoView({ block: 'start' })
    return
  }
  busy = true
  render()
  try {
    const next = await request(g)
    if (order.some((seat, i) => seat !== next.order[i] || !next.players[seat].estate[g.castles[seat]]))
      throw Error('顺位或城堡位置与选址结果不一致。')
    delete g.opening
    setState(next, null)
    save()
  } catch (error) {
    toast(`开局失败，请重试。${error.message}`)
  } finally {
    busy = false
    render()
    schedule()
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
  if (g?.opening && s && (cmd === 'castle' || cmd === 'lock-start'))
    return chooseCastle(cmd, Number(x), Number(y))
  if (cmd === 'trace') return trace(Number(x))
  if (cmd === 'leave-trace') return leaveTrace()
  if ((inspection || traceRequest) && cmd !== 'jump') {
    if (!button.closest('.topbar')) return
    leaveTrace()
  }
  if (cmd === 'undo-round' && s) return openRoundUndo()
  if (cmd === 'cancel-undo') return cancelRoundUndo()
  if (cmd === 'confirm-undo' && s) return undo()
  if (cmd === 'undo-step' && s) return undo(true)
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
  if (cmd === 'settings' && g && s) return settings()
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
    case 'jump': {
      const home = human() ? s.active : 0
      if (!inspection && g.count !== 2 && ['home', 'reserve'].includes(x) && seat !== home) {
        seat = home
        render()
      }
      const owned = `[data-view-seat="${home}"]`
      const targets = {
        home: owned,
        reserve: owned + ' .estate-stock',
        market: '.market',
        others: g.count === 2 ? `[data-view-seat="${1 - home}"]` : '.roster',
      }
      app.querySelector(targets[x])?.scrollIntoView({ block: 'start' })
      break
    }
    case 'table':
      close()
      app
        .querySelector('.table-scroll')
        ?.scrollTo({ top: 0, behavior: 'smooth' })
      break
    case 'history':
      history()
      break
    case 'opponents':
      opponents()
      break
    case 'player-log':
      opponents(Number(x))
      break
    case 'sales':
      salesLedger(Number(x))
      break
    case 'toggle-ai':
      stopAI()
      manualAI = !manualAI
      render()
      schedule()
      break
    case 'next-ai':
      advanceAI()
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
      cargoAt(Number(x), y === undefined ? undefined : Number(y))
      break
    case 'route':
      cargoAt(Number(x), undefined, Number(y))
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
    case 'scores':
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
  if (!s || dialog.open || e.repeat || e.isComposing || e.altKey || e.shiftKey) return
  if (inspection || traceRequest) {
    if (e.key === 'Escape') leaveTrace()
    return
  }
  if (e.metaKey || e.ctrlKey) {
    if (e.key.toLowerCase() === 'z' && canUndoStep()) {
      e.preventDefault()
      undo(true)
    }
    return
  }
  if (busy) return
  if (e.key === 'Escape') {
    if (undoRoundOpen) return cancelRoundUndo()
    if (pendingAction || tableChoice) cancelChoice(true)
  }
  if (undoRoundOpen || !human()) return
  if (['1', '2'].includes(e.key)) {
    app.querySelector(`[data-cmd="die:${Number(e.key) - 1}"]:enabled`)?.click()
  }
  if (e.key === 'Enter' && pendingAction && !e.target.closest('button, a')) {
    e.preventDefault()
    commitAction(pendingAction.index)
  }
})
app.addEventListener('contextmenu', event => {
  if (event.pointerType === 'touch') return event.preventDefault()
  if (busy || dialog.open || !(undoRoundOpen || pendingAction || tableChoice)) return
  event.preventDefault()
  if (undoRoundOpen) cancelRoundUndo()
  else cancelChoice(false)
})
let previousClick
attachDrag(app, button => {
  if (!human() || busy || undoRoundOpen || previewIndex() !== undefined || seat !== s.active) return
  hideTileTooltip()
  const market = button.hasAttribute('data-forecast')
  const player = s.players[s.active]
  const moves = market
    ? followUp(player, s.actions[button.dataset.forecast]).costs.values()
    : s.actions.filter(move => move.kind === 'place' && onDice(move) && move.tile === Number(button.dataset.slot))
  const reset = highlightSites(activeMap(), moves)
  return {
    area: `[data-view-seat="${s.active}"] ${market ? '.reserve-spaces' : '.hex'}`,
    reset,
    drop(target) {
      if (busy || undoRoundOpen || !button.isConnected) return
      if (market) {
        const move = s.actions[button.dataset.forecast]
        tileAt(move.depot, move.tile)
        const slot = target.closest('[data-slot]')?.dataset.slot
        if (slot !== undefined && tableChoice?.type === 'replace' && !pendingAction)
          stockAt(Number(slot), false)
      } else {
        holdTile(Number(button.dataset.slot))
        render()
        cellAt(Number(target.closest('.hex').dataset.cell))
      }
    },
  }
})
app.addEventListener('click', event => {
  const cmd = event.target.closest('button')?.dataset.cmd
  const last = previousClick
  previousClick = null
  if (!g?.doubleClick || !event.detail || !/^(depot|cell|sell-good):/.test(cmd)) return
  if (last?.cmd === cmd && pendingAction?.origin === cmd && event.timeStamp - last.time < 400) {
    event.stopPropagation()
    commitAction(pendingAction.index)
  } else previousClick = { cmd, time: event.timeStamp }
})
async function start() {
  if (!g) {
    unavailable(Error('本机存档格式无法识别。可以新开一局。'))
    return
  }
  try {
    const initial = await request(g)
    prepareOpening(g, initial)
    setState(initial)
    save()
    render()
    schedule()
  } catch (e) {
    unavailable(e)
  }
}
start()
