// Keep separate engine flags so earlier games can replay their original supply.
export function tilePack(enabled) {
  return { tiles: enabled, whiteCastles: enabled, inns: false }
}

export function hasTilePack(expansions) {
  return !!(expansions?.tiles && expansions.whiteCastles)
}

export function activeRules(state) {
  const names = []
  const rules = state.expansions
  if (state.players.some(p => p.map > 9)) names.push('扩展版图')
  if (hasTilePack(rules)) names.push('板块扩展包')
  else if (rules?.tiles) names.push('新六角片')
  else if (rules?.whiteCastles) names.push('白城堡')
  if (rules?.inns) names.push('客栈')
  return names.join(' · ') || '经典基础版'
}
