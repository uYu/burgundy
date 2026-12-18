import { loadsFrom } from './decision.js'
import { goodTag, total } from './view.js'

const typeCount = goods => goods.filter(Boolean).length
const describe = goods => goods.map((count, good) => count ? `${good + 1}号×${count}` : '').filter(Boolean).join('、')
const sourceName = depots => depots.map(depot => depot + 1).join(' + ') + ' 号仓'

export function shipment(state, index) {
  const move = state.actions[index]
  const depots = [move.depot, move.depot2].filter(depot =>
    depot >= 0 && loadsFrom(move, depot, state.depotGoods))
  const goods = state.players[state.active].goods.map((_, good) => move.mask & (1 << good)
    ? total(depots.map(depot => state.depotGoods[depot][good])) : 0)
  return { index, depots, goods, mask: move.mask }
}

export function cargoOptions(state) {
  const unique = new Map()
  state.actions.forEach((move, index) => {
    if (move.kind !== 'collect') return
    const option = shipment(state, index)
    const key = option.depots.join('+') + ':' + option.mask
    if (!unique.has(key) || move.depot2 < 0) unique.set(key, option)
  })
  return [...unique.values()].sort((left, right) => Number(!left.mask) - Number(!right.mask) ||
    left.depots.length - right.depots.length || left.depots[0] - right.depots[0] || left.mask - right.mask)
}

function stacks(goods) {
  return goods.map((count, good) => count ? goodTag(good, count) : '').join('')
}

export function cargoDetails(state, depot) {
  const order = [depot, ...state.depotGoods.map((_, index) => index).filter(index => index !== depot)]
  const rows = order.map(index => {
    const goods = state.depotGoods[index]
    if (!total(goods)) return ''
    return `<section${index === depot ? ' aria-current="true"' : ''}>
      <strong>${index + 1} 号仓</strong><div>${stacks(goods)}</div></section>`
  }).join('')
  const note = state.effect === 7 ? '当前无法从这座货仓装货。' : '建造船只后可以装货，同号货物可以叠放。'
  return `<div class="cargo-details">${rows}</div><p class="muted">${note}</p>`
}

export function cargoPicker(state, selection) {
  const held = state.players[state.active].goods
  const all = cargoOptions(state)
  const options = selection ? all.filter(option => selection.list.includes(option.index)) : all
  const routes = new Map()
  for (const option of options) {
    const key = option.depots.join('+')
    if (!routes.has(key)) routes.set(key, [])
    routes.get(key).push(option)
  }
  const hasPairs = all.some(option => option.depots.length > 1)
  const grouped = !selection && options.length > 6 && routes.size > 1
  const choices = [...routes.values()].map(group => {
    const first = group[0]
    if (!first.mask) return `<button class="empty-ship" data-cmd="play:${first.index}">空船返航 · 不拿货</button>`
    const source = sourceName(first.depots)
    if (grouped && group.length > 1)
      return `<button data-cmd="route:${first.depots.join(':')}"><b>${source}</b>${group.length} 种装法 ›</button>`
    return group.map(option => `<button data-cmd="play:${option.index}"><b>${source}</b>${stacks(option.goods)}</button>`).join('')
  }).join('')
  const prompt = all.some(option => option.mask)
    ? `${hasPairs ? '知识 5 可选相邻双仓' : '任选一仓'}，同号叠放，能装的都要拿`
    : typeCount(held) === 3 ? '已满 3 种，没有同号货物可叠放' : '各仓暂无货物'
  return `<section class="table-choice cargo-picker" tabindex="-1">
    <div><strong>装船 · 已存 ${typeCount(held)} / 3 种</strong> <span>${describe(held) || '暂无存货'}</span>
      <small>${prompt}</small></div>
    ${selection ? '<button class="cargo-change" data-cmd="cancel-placement">重选货仓</button>' : ''}
    <div class="cargo-options">${choices}</div>
  </section>`
}

export function cargoConfirmation(state, index, busy) {
  const { depots, goods, mask } = shipment(state, index)
  const after = state.players[state.active].goods.map((count, good) => count + goods[good])
  const details = depots.map(depot => {
    const source = state.depotGoods[depot]
    const take = source.map((count, good) => mask & (1 << good) ? count : 0)
    const left = describe(source.map((count, good) => count - take[good]))
    return `<span>${depot + 1} 号仓取 ${describe(take)}${left ? `，留下 ${left}` : ''}</span>`
  }).join('')
  const disabled = busy ? ' disabled' : ''
  return `<section class="table-choice action-confirmation cargo-confirmation" tabindex="-1">
    <div role="status"><strong>${mask ? `装船 ${total(goods)} 枚` : '空船返航 · 本次不拿货'}</strong>
    ${mask ? `<div class="cargo-breakdown">${details}</div>` : ''}
    <small>装船后 ${typeCount(after)} / 3 种 · ${describe(after) || '暂无存货'}</small></div>
    <div class="confirmation-controls">
      <button class="primary" data-cmd="confirm-action"${disabled}>${mask ? '确认装船' : '确认空船返航'}</button>
      <button data-cmd="cancel-confirmation"${disabled}>重选</button></div></section>`
}
