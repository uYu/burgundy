import { icon } from './icons.js'
import { art, colors, seatName, terrainLegend } from './view.js'
import { activeRules } from './expansions.js'

const terrain = ['castle', 'ship', 'mine', 'wheat', 'town', 'book']
const rank = (index, count) => index === 0 ? '先手' : count === 2 ? '后手' : `第 ${index + 1} 位`
const position = (q, r) => `left:${50 + (q + r / 2) * 14.2857}%;top:${50 + r * 13.63636}%`

export function mapPreview(cells) {
  return `<div class="setup-map" aria-hidden="true">${cells.map(([q, r, , color]) =>
    `<span class="c${color}" style="${position(q, r)}">${color === 0 ? icon('castle', 11) : ''}</span>`
  ).join('')}</div>`
}

// Pin the engine's order and machine choices once. The roll and market are
// only shown after every start has been confirmed with the same seed.
export function prepareOpening(game, state) {
  if (!game.opening || game.opening.order) return
  game.opening.order = [...state.order]
  game.maps = state.players.map(player => player.map)
  game.castles = state.players.map((player, id) => {
    if (id < game.humans) return -1
    if (game.count === 2) return state.expertStarts[player.map - 1][state.order.indexOf(id)]
    return player.estate.findIndex(Boolean)
  })
}

export function castleSelection(game, state, busy) {
  const { order, index } = game.opening
  const id = order[index]
  const ai = id >= game.humans
  const name = seatName(id, game)
  const map = game.maps[id]
  const layout = state.boards[map - 1]
  const selected = game.castles[id]
  const label = state.boardLabels[map - 1]
  const recommendation = game.count === 2 ? state.expertStarts[map - 1][index] : -1
  const orderRow = order.map((seat, i) => {
    const confirmed = i < index
    return `<li class="s${seat}"${i === index ? ' aria-current="step"' : ''}>
      <b>${rank(i, order.length)}</b><strong>${seatName(seat, game)}</strong>
      <span>${icon('workers', 17)} ${i + 1} 工人</span>
      <small>${confirmed ? `已选第 ${game.castles[seat] + 1} 格` : i === index ? ai ? '已选址' : '选址中' : '等待选址'}</small>
    </li>`
  }).join('')
  const control = cell => `data-cmd="castle:${id}:${cell}" aria-pressed="${selected === cell}"${ai || busy ? ' disabled' : ''}`
  const hexes = layout.map(([q, r, face, color], cell) => {
    const built = selected === cell
    const tag = color === 0 ? 'button' : 'span'
    const attr = color === 0 ? `${control(cell)} aria-label="第 ${cell + 1} 格，城堡，${face} 点"` : ''
    const title = `第 ${cell + 1} 格 · ${colors[color]} · ${face} 点`
    return `<${tag} ${attr} title="${title}" class="hex c${color}${built ? ' built' : ''}" style="${position(q, r)}">
      <span class="hex-face">${built ? art({ color: 0 }) :
        `<span class="terrain-print">${icon(terrain[color], 24)}</span><span class="cell-value">${face}</span>`}</span>
    </${tag}>`
  }).join('')
  const options = layout.map(([q, r, face, color], cell) => {
    if (color !== 0) return ''
    const hint = cell === recommendation ? '推荐' : !q && !r ? '中央' : ''
    return `<button ${control(cell)}>${icon(selected === cell ? 'check' : 'castle', 20)}
      第 ${cell + 1} 格 <span>${face} 点</span>${hint ? `<small>${hint}</small>` : ''}</button>`
  }).join('')
  const next = order[index + 1]
  const proceed = next === undefined ? '进入第一轮' : `下一位 · ${seatName(next, game)}`
  return `<section class="opening" aria-label="起始城堡选址">
    <header><h1>${icon('flag', 26)} 开局顺位</h1><span>${activeRules(state)} · ${game.count} 人局</span></header>
    <ol>${orderRow}</ol>
    <div class="opening-body panel">
      <div class="opening-board"><div class="map"><div class="hexmap">${hexes}</div></div>${terrainLegend()}</div>
      <section class="opening-picker">
        <div class="opening-rank">第 ${label} 号公国　·　${name} · ${rank(index, order.length)}</div>
        <h2>${ai ? `${name}已选择城堡` : '选择起始城堡'}</h2>
        <p>${ai ? `${name}从第 ${selected + 1} 格开始，拥有 ${index + 1} 名工人。` : '点击版图上的红色城堡格，或从下方选择起点。'}</p>
        <div class="castle-options">${options}</div>
        <button class="primary wide" data-cmd="lock-start:${id}"${selected < 0 || busy ? ' disabled' : ''}>
          ${busy ? '正在准备…' : (ai ? '' : '确认选址 · ') + proceed} ${icon('arrow', 17)}</button>
        <p class="muted">所有玩家选定后，公布第一轮骰子与货仓。</p>
      </section>
    </div>
  </section>`
}
