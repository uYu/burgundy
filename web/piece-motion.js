import { art } from './view.js'
import { overlayBounds } from './tile-tooltip.js'
import { clipMotionLayer, watchMotionViewport } from './resource-motion.js'

function motionWindow(app) {
  const view = app.ownerDocument?.defaultView
  if (
    !view?.Element?.prototype.animate ||
    view.matchMedia('(prefers-reduced-motion: reduce)').matches
  )
    return null
  return view
}

// Remember table positions in scroll-content coordinates across a render.
function position(element, view, maxWidth = Infinity) {
  if (!element) return null
  const box = element.getBoundingClientRect()
  if (!box.width || !box.height) return null
  const x = box.left + box.width / 2
  const y = box.top + box.height / 2
  const area = overlayBounds(element)
  if (x < area.left || x >= area.right || y < area.top || y >= area.bottom)
    return null
  const table = element.closest('.table-scroll')
  const origin = table?.getBoundingClientRect()
  return {
    onTable: Boolean(table),
    x: table ? x - origin.left + table.scrollLeft : x + view.scrollX,
    y: table ? y - origin.top + table.scrollTop : y + view.scrollY,
    width: Math.min(box.width, maxWidth),
  }
}

export function capturePieces(app) {
  const view = motionWindow(app)
  if (!view) return null
  const points = new Map()
  for (const button of app.querySelectorAll(
    '.market-tile, .reserve-space.stored',
  )) {
    points.set(
      button.dataset.cmd,
      position(button.querySelector('.tile'), view),
    )
  }
  for (const stack of app.querySelectorAll(
    '.depot .good-tag, .goods-stacks .good-tag',
  )) {
    const source = stack.closest('.depot')?.id || 'stock'
    points.set(
      `${source}:good:${stack.dataset.good}`,
      position(stack.querySelector('.good-face'), view),
    )
  }
  return {
    points,
    viewSeat: Number(app.querySelector('#estate-panel')?.dataset.viewSeat),
    width: view.innerWidth,
    confirmation: position(app.querySelector('.confirmation-art img'), view),
  }
}

export function animatePieces(app, before, previousState, nextState, action) {
  const view = motionWindow(app)
  if (!view || !before || !action || app.ownerDocument.hidden) return
  const actor = previousState.active
  const previous = previousState.players[actor]
  const next = nextState.players[actor]
  const ownBoard =
    Number(app.querySelector('#estate-panel')?.dataset.viewSeat) === actor
  const badge = app.querySelector(`[data-cmd="seat:${actor}"] .seat-shield`)
  const layer = app.ownerDocument.createElement('div')
  layer.className = 'piece-motion-layer'
  layer.setAttribute('aria-hidden', 'true')
  const flights = []
  const table = app.querySelector('.table-scroll')
  const tableArea = table && overlayBounds(table)
  const tableBox = table?.getBoundingClientRect()
  let tableOnly = true

  function visiblePoint(point) {
    if (!point || (point.onTable && !table)) return null
    const x = point.x +
      (point.onTable ? tableBox.left - table.scrollLeft : -view.scrollX)
    const y = point.y +
      (point.onTable ? tableBox.top - table.scrollTop : -view.scrollY)
    const bounds = point.onTable ? tableArea : overlayBounds(app)
    if (x < bounds.left || y < bounds.top || x >= bounds.right || y >= bounds.bottom)
      return null
    return { ...point, x, y }
  }

  function fly(markup, good, from, to, duration, delay, fadeIn) {
    const piece = app.ownerDocument.createElement('span')
    piece.className = good ? 'moving-piece moving-good' : 'moving-piece'
    piece.innerHTML = markup
    piece.style.width = to.width + 'px'
    piece.style.left = to.x - to.width / 2 + 'px'
    piece.style.top = to.y - (to.width * (good ? 1 : 166 / 144)) / 2 + 'px'
    layer.append(piece)
    const dx = from.x - to.x,
      dy = from.y - to.y
    const scale = from.width / to.width
    const frames = [
      {
        transform: `translate(${dx}px, ${dy}px) scale(${scale})`,
        opacity: fadeIn ? 0 : 0.98,
      },
      {
        offset: 0.52,
        transform: `translate(${dx * 0.45}px, ${dy * 0.45 - 8}px) scale(${(scale + 1) * 0.53})`,
        opacity: 1,
      },
      { offset: 0.8, opacity: 0.96 },
      { transform: 'none', opacity: 0 },
    ]
    flights.push(
      piece.animate(frames, {
        duration,
        delay,
        easing: 'ease-in-out',
        fill: 'both',
      }),
    )
  }

  function transfer(markup, good, source, destination, maxWidth) {
    const from =
      before.width === view.innerWidth
        ? visiblePoint(source) || visiblePoint(before.confirmation)
        : null
    const landing = visiblePoint(position(destination, view, maxWidth))
    const to = landing || visiblePoint(position(badge, view, 28))
    if (!from && !to) return
    if ((from && !from.onTable) || (to && !to.onTable)) tableOnly = false
    if (!layer.isConnected) app.ownerDocument.body.append(layer)
    const delay = Math.min(flights.length * 16, 60)
    if (!good && landing) {
      // Reveal only the newly placed tile as the travelling copy lands. Existing
      // stacks of goods stay on the table when another shipment arrives.
      const face = destination.querySelector('.art-corrected, .tile-art')
      if (face)
        flights.push(
          face.animate(
            [{ opacity: 0 }, { opacity: 0, offset: 0.76 }, { opacity: 1 }],
            { duration: from ? 405 : 275, delay, fill: 'backwards' },
          ),
        )
    }
    if (
      from &&
      to &&
      Math.hypot(to.x - from.x, to.y - from.y) <
        Math.min(620, view.innerWidth * 0.72)
    ) {
      fly(markup, good, from, to, 420, delay, false)
      return
    }
    // Distant endpoints get a short lift and landing at their real positions.
    if (from)
      fly(
        markup,
        good,
        from,
        { ...from, y: from.y - 15, width: from.width * 0.8 },
        225,
        delay,
        false,
      )
    if (to)
      fly(
        markup,
        good,
        { ...to, y: to.y - 15, width: to.width * 0.82 },
        to,
        285,
        delay + (from ? 120 : 0),
        true,
      )
  }

  if (action.kind === 'take' || action.kind === 'buy') {
    const slot = action.discard >= 0 ? action.discard : previous.storage.length
    const destination =
      ownBoard && app.querySelector(`[data-cmd="storage:${slot}"] .tile`)
    transfer(
      art(next.storage[slot]),
      false,
      before.points.get(`depot:${action.depot}:${action.tile}`),
      destination,
    )
  } else if (action.kind === 'place') {
    const source =
      before.viewSeat === actor && before.points.get(`storage:${action.tile}`)
    const destination =
      ownBoard &&
      app.querySelector(`[data-cmd="cell:${action.cell}"] .hex-face`)
    transfer(art(next.estate[action.cell]), false, source, destination)
  } else if (action.kind === 'sell') {
    const source =
      before.viewSeat === actor &&
      before.points.get(`stock:good:${action.good}`)
    transfer(
      goodsFace(action.good),
      true,
      source,
      ownBoard && app.querySelector('.trade-totals'),
      22,
    )
  } else if (action.kind === 'collect') {
    for (const depot of [action.depot, action.depot2]) {
      if (!previousState.depotGoods[depot]) continue
      previousState.depotGoods[depot].forEach((count, good) => {
        if (!count || !(action.mask & (1 << good))) return
        const destination =
          ownBoard &&
          app.querySelector(`.goods-stacks [data-good="${good}"] .good-face`)
        transfer(
          goodsFace(good),
          true,
          before.points.get(`depot-${depot + 1}:good:${good}`),
          destination,
        )
      })
    }
  }

  if (!flights.length) return
  if (tableOnly && tableArea) clipMotionLayer(layer, tableArea)
  function clear() {
    if (!layer.isConnected) return
    layer.remove()
    for (const flight of flights) flight.cancel()
    stopWatching()
  }
  const stopWatching = watchMotionViewport(view, table, clear)
  Promise.allSettled(flights.map((flight) => flight.finished)).then(clear)
  return clear
}

function goodsFace(good) {
  return `<img class="good-face" src="assets/goods/${good + 1}.webp" alt="">`
}
