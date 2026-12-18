import { die, escape, moveBadge, moveImage, roundNumber, seatName } from './view.js'
import { icon } from './icons.js'

export const speeds = [
  { name: '观赏', intro: 2000, plan: 1400, dice: 1600, preview: 2900, moving: 2500, result: 4100 },
  { name: '标准', intro: 1500, plan: 800, dice: 950, preview: 1550, moving: 1500, result: 1700 },
  { name: '快速', preview: 0, result: 200 },
  { name: '极速', preview: 0, result: 0 },
]

export function startsTurn(state) {
  const last = state.log.at(-1)
  return !last || last[0] !== state.active || last[1] !== state.phase || last[2] !== state.round
}

// The engine has already rolled the next round in some replies. Keep the
// acting turn on screen and expose only the changes from this one action.
export function actionFrame(before, next, moving) {
  const { active } = before
  const action = before.actions[next.choice]
  const entry = next.log.at(-1)
  const info = entry[5]
  const player = before.players[active]
  const players = [...before.players]
  players[active] = {
    ...next.players[active],
    dice: player.dice,
    used: player.used.map((used, i) => used || action.die === i),
    score: player.score + (moving ? 0 : entry[3]),
    silver: player.silver + (moving ? 0 : info.silver),
    workers: player.workers + (moving ? 0 : info.workers),
    ships: player.ships + info.ships,
  }
  const depots = before.depots.map((tiles, depot) =>
    depot === action.depot && ['take', 'buy'].includes(action.kind)
      ? tiles.filter((_, index) => index !== action.tile) : tiles)
  const depotGoods = before.depotGoods.map((goods, depot) =>
    action.kind === 'collect' && [action.depot, action.depot2].includes(depot)
      ? goods.map((count, good) => action.mask & (1 << good) ? 0 : count) : goods)
  return { ...before, players, depots, depotGoods, actions: [], track: next.track,
    log: moving ? before.log : next.log }
}

export function turnBanner(state, game) {
  const player = state.players[state.active]
  return `<div class="rival-arrival" role="status">
    <small>第 ${roundNumber(state.phase, state.round)} 轮</small>
    <strong>${seatName(state.active, game)}的回合</strong>
    <div>${player.dice.map(value => die(value)).join('')}</div>
  </div>`
}

const signed = amount => amount > 0 ? '+' + amount : String(amount)
export function changes(entries, includeScore = true) {
  const totals = { 工人: 0, 银币: 0, 船轨: 0, 得分: 0 }
  for (const entry of entries) {
    const info = entry[5]
    totals.工人 += info.workers
    totals.银币 += info.silver
    totals.船轨 += info.ships
    if (includeScore) totals.得分 += entry[3]
  }
  return Object.entries(totals).filter(([, amount]) => amount)
    .map(([key, amount]) => key + ' ' + signed(amount)).join(' · ')
}

function actionText(entry) {
  const info = entry[5]
  const source = info.depot === 6 ? '黑市' : `${info.depot + 1} 号仓`
  if (info.kind === 'take' || info.kind === 'buy')
    return `${source}${info.kind === 'buy' ? '买入' : '拿取'}${info.piece.name}`
  if (info.kind === 'place') return `建造${info.piece.name} · ${info.cell + 1}格`
  return entry[4].split(/ · 白?骰 /)[0]
}

export function rivalLog(turn, focus, pending, name = '') {
  if (!turn) return ''
  const { id, moves, phase, round } = turn
  const rows = moves.filter(({ entry }) => entry[5].kind !== 'end')
  const total = changes(rows.map(row => row.entry))
  const count = rows.length
  if (pending && pending.next.log.at(-1)[5].kind !== 'end')
    rows.push({ entry: pending.next.log.at(-1) })
  const roundLabel = `第 ${roundNumber(phase, round)} 轮`
  const progress = count ? `${count} 步` : '本轮行动'
  return `<section class="rival-log" aria-label="${roundLabel}对手行动">
    <div class="rival-heading"><strong>${name ? `${name} · ${roundLabel}` : `${roundLabel} · ${progress}`}</strong>
      <span title="${total}">${name ? `${progress}${turn.gain ? ` · +${turn.gain} 分` : ''}` : total}</span>
      ${count ? `<button data-cmd="trace:${rows[0].step}">${icon('history', 14)}逐步回看</button>` : ''}
      <button data-cmd="player-log:${id}">详情 ${icon('arrow', 12)}</button></div>
    <div class="rival-rows">${rows.map(({ entry, step }, index) => {
      const info = entry[5]
      const benefit = step ? changes([entry]) : pending.stage === 'moving' ? '执行中' : '准备行动'
      const white = entry[4].match(/ · 白骰 (\d)/)
      return `<button ${step ? `data-cmd="trace:${step}"` : 'disabled'} class="rival-row"${!step || step === focus ? ' aria-current="step"' : ''}
        title="${escape(entry[4])}${benefit ? ' · ' + benefit : ''}">
        <span class="rival-index">${index + 1}</span>
        ${white ? die(Number(white[1]), 'mini white-roll') : moveBadge(info)}${moveImage(info)}
        <span class="rival-text">${escape(actionText(entry))}</span>
        ${benefit ? `<b>${benefit}</b>` : ''}${step ? icon('arrow', 14) : ''}</button>`
    }).join('') || '<p>等待对手选择第一步</p>'}</div>
  </section>`
}
