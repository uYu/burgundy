// Knowledge 5 may name two depots even when only one supplies a selected good.
export function loadsFrom(action, depot, depotGoods) {
  return (
    action.kind === 'collect' &&
    (action.depot === depot || action.depot2 === depot) &&
    depotGoods[depot].some(
      (count, good) => count > 0 && action.mask & (1 << good),
    )
  )
}

// Use the C++ legal actions for all costs and permissions. The number printed
// on an empty hex is a visual reference even when no reserve tile fits there.
export function decisionHints(
  state,
  selectedDie,
  human,
  selectedStorage = -1,
  buying = false,
) {
  const player = state.players[state.active]
  const layout = state.boards[player.map - 1]
  let mode = 'idle'
  if (human && !state.finished) {
    if (state.effect) mode = 'bonus'
    else if (buying || player.used.every(Boolean)) mode = 'purchase'
    else if (
      (selectedDie === 0 || selectedDie === 1) &&
      !player.used[selectedDie]
    )
      mode = 'die'
  }
  const face = mode === 'die' ? player.dice[selectedDie] : null
  const actions = state.actions.filter((action) =>
    mode === 'die'
      ? action.die === selectedDie
      : mode !== 'idle' && action.die === -1,
  )
  const building = actions.some((action) => action.kind === 'place')
  const stocking = actions.some((action) =>
    ['take', 'collect', 'buy'].includes(action.kind),
  )
  const target = (guided, sameFace) => ({
    tone: sameFace ? 'match' : guided ? 'muted' : 'neutral',
    sameFace,
    workers: null,
  })
  const cells = layout.map((cell, i) => {
    const open = !player.estate[i]
    return target(
      open && (mode === 'die' || building),
      open && selectedStorage < 0 && cell[2] === face,
    )
  })
  const depots = state.depots.map((_, i) => {
    if (mode === 'die' && i === 6) return target(false, false)
    return target(mode === 'die' || stocking, i + 1 === face)
  })
  function mark(option, cost) {
    if (option.workers !== null && option.workers <= cost) return
    option.tone = cost ? 'adjust' : 'ready'
    option.workers = cost
  }
  for (const action of actions) {
    if (
      action.kind === 'place' &&
      (selectedStorage < 0 || selectedStorage === action.tile)
    )
      mark(cells[action.cell], action.workers)
    if (action.kind === 'take' || action.kind === 'buy')
      mark(depots[action.depot], action.workers)
    if (action.kind === 'collect' && action.mask) {
      for (const index of [action.depot, action.depot2]) {
        if (index >= 0 && loadsFrom(action, index, state.depotGoods))
          mark(depots[index], 0)
      }
    }
  }
  return { mode, face, cells, depots }
}

// Knowledge 6 can make both methods legal for the same numbered tile.
export function depotTileActions(state, die, depot, tile, method) {
  return state.actions.flatMap((a, index) =>
    (a.kind === 'take' || a.kind === 'buy') &&
    (!method || a.kind === method) &&
    a.depot === depot &&
    a.tile === tile &&
    (a.die === die || a.die < 0)
      ? [index]
      : [],
  )
}
