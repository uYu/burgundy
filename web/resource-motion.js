import { overlayBounds, visibleRect } from './tile-tooltip.js'

const counters = [
  ['score', '分数'],
  ['workers', '工人'],
  ['silver', '银币'],
  ['ships', '船只'],
]

// Compare every seat: mine income and final scoring may change several players
// at once, even when a different player performed the action.
function resourceChanges(before, after) {
  const changes = counters.map(([key, label]) => ({
    key,
    label,
    delta: after[key] - before[key],
  }))
  after.goods.forEach((count, type) => {
    changes.push({
      key: 'goods',
      label: `${type + 1}号货物`,
      delta: count - before.goods[type],
    })
  })
  return changes.filter((change) => change.delta !== 0)
}

export function clipMotionLayer(layer, area) {
  const box = layer.getBoundingClientRect()
  const insets = [
    area.top - box.top,
    box.right - area.right,
    box.bottom - area.bottom,
    area.left - box.left,
  ]
  layer.style.clipPath =
    'inset(' + insets.map((gap) => Math.max(0, gap) + 'px').join(' ') + ')'
}

export function watchMotionViewport(view, frame, clear) {
  const left = frame?.scrollLeft
  const top = frame?.scrollTop
  const x = view.scrollX
  const y = view.scrollY
  function scrolled(event) {
    // Rendering restores the new table's scrollTop before motion begins. Its
    // queued scroll event can arrive after the overlay is already visible.
    if (
      event.target === frame &&
      frame.scrollLeft === left &&
      frame.scrollTop === top
    ) return
    if (
      event.target === view.document &&
      view.scrollX === x &&
      view.scrollY === y
    ) return
    clear()
  }
  view.addEventListener('scroll', scrolled, { capture: true, passive: true })
  view.addEventListener('resize', clear)
  return () => {
    view.removeEventListener('scroll', scrolled, true)
    view.removeEventListener('resize', clear)
  }
}

function badges(doc, changes) {
  const group = doc.createElement('span')
  group.className = 'resource-badges'
  for (const { label, delta } of changes) {
    const badge = doc.createElement('span')
    badge.className = delta > 0 ? 'resource-gain' : 'resource-cost'
    badge.textContent = `${label} ${delta > 0 ? '+' : '−'}${Math.abs(delta)}`
    group.append(badge)
  }
  return group
}

export function animateResources(app, previous, next) {
  const doc = app.ownerDocument
  const view = doc?.defaultView
  if (!view || doc.hidden || !previous || !next) return

  const estate = app.querySelector('#estate-panel')
  const results = next.finished ? doc.querySelector('dialog[open]') : null
  const toast = doc.querySelector('#toast.show')
  const groups = new Map()
  const toastLines = []

  next.players.forEach((player, i) => {
    const changes = resourceChanges(previous.players[i], player)
    if (!changes.length) return
    const seat = app.querySelector(`[data-cmd="seat:${i}"]`)
    const board = Number(estate?.dataset.viewSeat) === i ? estate : null
    const score = results
      ? results.querySelector(`[data-result-seat="${i}"] h3 b`)
      : seat?.querySelector('.seat-score')
    const targets = {
      score,
      workers: board?.querySelector('.workforce'),
      silver: board?.querySelector('.treasury'),
      goods: board?.querySelector('.goods-tray h3'),
      ships: board?.querySelector('.trade-totals'),
    }
    const visibleScore = visibleRect(score) ? score : null
    if (
      visibleScore &&
      player.score !== previous.players[i].score &&
      !view.matchMedia?.('(prefers-reduced-motion: reduce)').matches
    ) {
      visibleScore.animate?.(
        [
          { transform: 'scale(1)' },
          { transform: 'scale(1.12)' },
          { transform: 'scale(1)' },
        ],
        { duration: 360, easing: 'ease-out' },
      )
    }
    const offscreen = []
    for (const change of changes) {
      const local = results ? score : targets[change.key]
      const anchor =
        local !== score && visibleRect(local) ? local : visibleScore
      if (anchor) {
        if (!groups.has(anchor)) groups.set(anchor, [])
        groups.get(anchor).push(change)
      } else offscreen.push(change)
    }
    if (offscreen.length && toast && !results) {
      const line = doc.createElement('span')
      line.className = 'resource-toast-line'
      const name = seat?.querySelector('.seat-name strong')?.textContent
      if (name) line.append(doc.createTextNode(name))
      line.append(badges(doc, offscreen))
      toast.append(line)
      toastLines.push(line)
    }
  })

  if (!groups.size && !toastLines.length) return
  const layer = doc.createElement('div')
  layer.className = 'resource-motion-layer'
  layer.setAttribute('aria-hidden', 'true')
  const parent = results || app
  parent.append(layer)
  const origin = layer.getBoundingClientRect()
  const frame = results || app.querySelector('.table-scroll')
  const area = overlayBounds(frame || app)
  if (frame) clipMotionLayer(layer, area)
  for (const [anchor, changes] of groups) {
    const group = badges(doc, changes)
    const box = visibleRect(anchor, area)
    if (!box) continue
    const seat = visibleRect(anchor.closest('.seat'), area)
    const limits = seat || area
    group.style.maxWidth = `min(17rem, ${limits.right - limits.left - 8}px)`
    layer.append(group)
    const label = group.getBoundingClientRect()
    const center = (box.left + box.right - label.width) / 2
    const left = Math.max(
      limits.left + 4,
      Math.min(center, limits.right - 4 - label.width),
    )
    const below = box.bottom + 3
    const top =
      below + label.height + 5 < area.bottom
        ? below
        : box.top - label.height - 3
    group.style.left = `${left - origin.left}px`
    group.style.top = `${Math.max(area.top + 5, top) - origin.top}px`
  }

  function clear() {
    view.clearTimeout(timer)
    stopWatching()
    layer.remove()
    for (const line of toastLines) line.remove()
  }
  const timer = view.setTimeout(clear, 1650)
  const stopWatching = watchMotionViewport(view, frame, clear)
  return clear
}
