import { visibleRect } from './tile-tooltip.js'

// Resolve the whole route from the pre-move table. Storage and depot indexes
// can already refer to different tiles once the move has been applied.
export function actionRoute(before, next) {
  const info = next.log.at(-1)[5]
  const move = before.actions[next.choice]
  const owner = `[data-view-seat="${before.active}"]`
  const route = []
  const add = (stage, label, selector, title = label) =>
    route.push({ stage, label, selector, title })
  const slot = index => `${owner} .reserve-space:nth-child(${index + 1})`
  if (info.die >= 0)
    add('dice', `${info.face}点`, `[data-cmd="die:${info.die}"] .die`, `第 ${info.die + 1} 枚骰子 · ${info.face} 点`)
  if (info.kind === 'take' || info.kind === 'buy') {
    const depot = info.depot === 6 ? '黑市' : `${info.depot + 1}号仓`
    add('preview', depot, `[data-cmd="depot:${move.depot}:${move.tile}"]`)
    add('moving', `预备${info.slot + 1}`, slot(info.slot), `预备区第 ${info.slot + 1} 槽`)
  } else if (info.kind === 'place') {
    add('preview', `预备${move.tile + 1}`, slot(move.tile), `预备区第 ${move.tile + 1} 槽`)
    add('moving', `第${info.cell + 1}格`, `${owner} [data-cell="${info.cell}"]`)
  } else if (info.kind === 'sell') {
    add('preview', `${info.good + 1}号货`, `${owner} .goods-stacks [data-good="${info.good}"]`)
    // The sale ledger is hidden on small screens. The payment is always visible.
    add('moving', '银币', `${owner} .treasury`)
  } else if (info.kind === 'collect') {
    const depots = [info.depot, info.depot2].filter(d => d >= 0)
    if (depots.length) {
      add('preview', depots.map(d => d + 1).join('+') + '号仓',
        depots.map(d => `#depot-${d + 1} .depot-goods`).join(','))
      add('moving', '货物', `${owner} .goods-tray`)
    }
  } else if (info.kind === 'hire') {
    add('preview', '银币', `${owner} .treasury`)
    add('moving', '工人', `${owner} .workforce`)
  } else if (info.kind === 'workers') {
    add('preview', '工人', `${owner} .workforce`)
  } else if (info.kind === 'copy') {
    const crane = before.log.findLast(entry => entry[0] === before.active && entry[5].kind === 'place')
    if (crane) add('preview', '起重机', `${owner} [data-cell="${crane[5].cell}"]`)
  }
  return route
}

function currentStop({ route, stage }) {
  return stage === 'result' || stage === 'moving' ? route.length - 1
    : route.findIndex(stop => stop.stage === stage)
}

export function routeBar(review) {
  if (!review?.route.length) return ''
  const current = currentStop(review)
  return `<div class="ai-route">${review.route.map(({ label, title }, i) =>
    `<span class="route-stop" title="${title}"${i === current ? ' aria-current="step"' : ''}><b>${i + 1}</b>${label}</span>`
  ).join('<span class="route-arrow">→</span>')}</div>`
}

// Stop at the edge of each marker to keep the die and the tile face clear.
function connect(line, a, b) {
  line.hidden = true
  if (!a || !b) return
  const dx = b.x - a.x, dy = b.y - a.y
  const distance = Math.hypot(dx, dy)
  if (!distance) return
  const gap = r => Math.min(r.width / Math.abs(dx), r.height / Math.abs(dy)) * distance / 2 + 9
  const start = gap(a)
  const length = distance - start - gap(b)
  if (length < 16) return
  Object.assign(line.style, {
    left: a.x + dx * start / distance + 'px',
    top: a.y + dy * start / distance + 'px',
    width: length + 'px',
    transform: `rotate(${Math.atan2(dy, dx)}rad)`,
  })
  line.hidden = false
}

export function pointToAction(app, review, paused) {
  const view = app.ownerDocument?.defaultView
  if (!view || !review.route.length) return
  const current = currentStop(review)
  const landed = review.stage === 'moving' || review.stage === 'result'
  const layer = app.ownerDocument.createElement('div')
  layer.className = 'ai-cue' + (landed ? ' landing' : '') + (paused ? ' paused' : '')
  layer.dataset.stage = review.stage
  layer.setAttribute('aria-hidden', 'true')
  const pins = []
  review.route.forEach(({ selector }, i) => {
    // A removed piece's old index may now be occupied by a different piece.
    if (landed && i !== current) return
    for (const target of app.querySelectorAll(selector)) {
      const pin = app.ownerDocument.createElement('div')
      pin.className = 'ai-pin' + (i === current ? ' current' : '')
      pin.style.setProperty('--stop', i)
      pin.innerHTML = `<b>${i + 1}</b>`
      layer.append(pin)
      pins.push({ target, pin, i })
    }
  })
  const line = app.ownerDocument.createElement('div')
  line.className = 'ai-link'
  layer.append(line)
  app.append(layer)
  function position() {
    const stops = []
    for (const { target, pin, i } of pins) {
      const rect = visibleRect(target)
      pin.hidden = !rect
      if (!rect) continue
      const { left, top, right, bottom } = rect
      const width = right - left, height = bottom - top
      stops[i] ??= { x: left + width / 2, y: top + height / 2, width, height }
      Object.assign(pin.style, {
        left: left + 'px', top: top + 'px', width: width + 'px', height: height + 'px',
      })
      pin.classList.toggle('at-edge', left < 13)
    }
    const from = Math.max(0, current)
    connect(line, stops[from], stops[from + 1])
  }
  position()
  view.addEventListener('scroll', position, true)
  view.addEventListener('resize', position)
  return () => {
    view.removeEventListener('scroll', position, true)
    view.removeEventListener('resize', position)
    layer.remove()
  }
}
