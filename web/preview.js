const bonuses = [
  '', '任选一次额外行动', '免费出售一叠货物', '免费拿取建筑',
  '免费拿取城堡、矿山或知识', '免费拿取船只或牲畜', '免费建造预备地块', '装载货物',
  '使用白骰额外行动', '选择一种建筑效果',
]

function placementCost(state, selected, site) {
  if (state.effect === 8) return site.whiteWorkers
  return state.effect ? 0 : site.workers[selected]
}

export function placementReason(state, selected, slot, cell) {
  const player = state.players[state.active]
  const tile = player.storage[slot]
  const [, , face, color] = state.boards[player.map - 1][cell]
  const site = state.placementSites?.[cell]
  if (state.effect && ![1, 6, 8].includes(state.effect)) return '请先结算当前奖励。'
  if (!state.effect && player.used.every(Boolean)) return '骰子已用完，本回合不能再用骰子建造。'
  if (tile.color !== 6 && color !== tile.color) return '地形不符。'
  if (!site) return '这里未与已建地块相邻，请选择共边的空格。'
  if (!site.allowed[slot] && tile.color === 6) return '这个区域已有客栈，每个区域只能建一座客栈。'
  if (!site.allowed[slot]) return `这座城镇已有「${tile.name}」，同一城镇不能重复建造。`
  const cost = placementCost(state, selected, site)
  if (cost > player.workers) {
    const die = state.effect === 8 ? `白骰 ${state.white}` : player.dice[selected]
    return `${die} 点调至 ${face} 点需 ${cost} 名工人，现有 ${player.workers} 名，还差 ${cost - player.workers} 名。`
  }
  return ''
}

export function noPlacementReason(state, selected, slot) {
  const player = state.players[state.active]
  const tile = player.storage[slot]
  const layout = state.boards[player.map - 1]
  const vacant = layout.flatMap((cell, index) =>
    (tile.color === 6 || cell[3] === tile.color) && !player.estate[index] ? [index] : [])
  if (!vacant.length) return '这种地形已经建满。'
  const sites = state.placementSites
  const reachable = vacant.filter(index => sites?.[index]?.allowed[slot])
  const closest = reachable.sort((left, right) =>
    placementCost(state, selected, sites[left]) - placementCost(state, selected, sites[right]))[0]
  return placementReason(state, selected, slot, closest ?? vacant.find(index => sites?.[index]) ?? vacant[0])
}

export function followUp(player, action) {
  const moves = action.preview.builds
  const dice = player.dice.filter((face, index) => !player.used[index] && index !== action.die)
  const costs = new Map()
  for (const move of moves) {
    const previous = costs.get(move.cell)
    if (!previous || previous.workers > move.workers) costs.set(move.cell, move)
  }
  const ready = [...costs.values()].filter(move => !move.workers).length
  const adjusted = costs.size - ready
  const counts = [
    ready && `免工 ${ready} 格`,
    adjusted && `调点 ${adjusted} 格`,
  ].filter(Boolean)
  const summary = dice.length
    ? `余骰 ${dice.join(' / ')} 点 · ${counts.join('，') || '暂无可建位置'}`
    : '无剩余骰子，无法立即建造'
  return { costs, summary }
}

export function outcome(state, action) {
  const result = action.preview
  if (!result) return ''
  const player = state.players[state.active]
  if (result.builds) return followUp(player, action).summary
  const parts = []
  if (action.kind === 'place') {
    const tile = player.storage[action.tile]
    if (result.score) {
      const other = result.score - result.area - result.phase - result.color
      const detail = [
        result.area && `区域 +${result.area}`,
        result.phase && `阶段 +${result.phase}`,
        result.color && `颜色奖励 +${result.color}`,
        other && `${tile.color === 3 ? '牲畜' : tile.name} +${other}`,
      ].filter(Boolean)
      parts.push(`即时 +${result.score} 分（${detail.join('、')}）`)
    }
    if (result.effect === 7) parts.push('船轨 +1')
    if (result.effect) parts.push(result.hasBonus ? bonuses[result.effect] :
      result.effect === 7 ? '空船返航' : '暂无可用奖励')
    if (tile.color === 5 || tile.color === 2) parts.push(tile.desc)
  } else if (result.score) parts.push(`${result.score} 分`)
  const gain = action.kind === 'place' ? '获得 ' : ''
  if (result.silver) parts.push(`${gain}${result.silver} 枚银币`)
  if (result.workers) parts.push(`${gain}${result.workers} 名工人`)
  return parts.join(' · ')
}

export function highlightSites(map, moves, pinned = false) {
  if (!map) return () => {}
  const marks = []
  map.classList.add('forecast')
  if (pinned) {
    for (const cell of map.querySelectorAll('.hex:not(.built)')) {
      cell.removeAttribute('title')
      cell.removeAttribute('aria-description')
      cell.setAttribute('aria-label', `第 ${Number(cell.dataset.cell) + 1} 格 · 当前不是预测落点`)
    }
  }
  for (const move of moves) {
    const target = map.querySelector(`[data-cell="${move.cell}"]`)
    if (!target) continue
    target.setAttribute('data-cost', move.workers || '✓')
    if (pinned) {
      const cost = move.workers ? `耗 ${move.workers} 工人` : '免工'
      target.setAttribute('aria-label', `预测落点 · 第 ${move.cell + 1} 格 · ${cost}`)
    }
    marks.push(target)
  }
  if (pinned) return
  return () => {
    map.classList.remove('forecast')
    for (const target of marks) target.removeAttribute('data-cost')
  }
}
