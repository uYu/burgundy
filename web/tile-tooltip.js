import { art } from './view.js'

// Overlays use viewport coordinates. A piece on the table can be inside the
// window while hidden behind the scrollport's edge.
export function overlayBounds(element) {
  const root = element.ownerDocument.documentElement
  const frame = element.closest('.table-scroll, dialog[open]')
  if (!frame)
    return { left: 0, top: 0, right: root.clientWidth, bottom: root.clientHeight }
  const box = frame.getBoundingClientRect()
  const left = box.left + frame.clientLeft
  const top = box.top + frame.clientTop
  return {
    left: Math.max(0, left),
    top: Math.max(0, top),
    right: Math.min(root.clientWidth, left + frame.clientWidth),
    bottom: Math.min(root.clientHeight, top + frame.clientHeight),
  }
}

export function visibleRect(element, area) {
  if (!element) return null
  const box = element.getBoundingClientRect()
  const { left, right, top, bottom } = area || overlayBounds(element)
  const rect = {
    left: Math.max(left, box.left),
    right: Math.min(right, box.right),
    top: Math.max(top, box.top),
    bottom: Math.min(bottom, box.bottom),
  }
  return rect.left < rect.right && rect.top < rect.bottom ? rect : null
}

export function attachTileTooltip(app, tooltip, previewMarket, onLookup) {
  const building = tooltip.querySelector('.tile')
  const name = tooltip.querySelector('strong')
  const label = tooltip.querySelector('small')
  const effect = tooltip.querySelector('p')
  const note = tooltip.querySelector('.forecast-note')
  let anchor = null, lookup, lookupLabel
  let reset, timer, touched

  function hide() {
    clearTimeout(timer)
    reset?.()
    reset = null
    tooltip.hidden = true
    anchor?.classList.remove('reading-tile')
    anchor = null
  }

  function enterLookup(toggle) {
    hide()
    lookup = toggle
    lookupLabel = lookup.querySelector('span').textContent
    lookup.setAttribute('aria-pressed', 'true')
    lookup.querySelector('span').textContent = '退出查看'
    onLookup(true)
  }

  function exitLookup() {
    hide()
    if (!lookup) return
    lookup.setAttribute('aria-pressed', 'false')
    lookup.querySelector('span').textContent = lookupLabel
    lookup = null
    onLookup(false)
  }

  function position() {
    const area = overlayBounds(anchor)
    const bounds = visibleRect(anchor, area)
    if (!bounds) return hide()
    const margin = 8
    const limit = anchor.dataset.scoringBuilding ? '22rem' : '18rem'
    tooltip.style.maxWidth = `min(${limit}, ${area.right - area.left - margin * 2}px)`
    tooltip.style.maxHeight = `${area.bottom - area.top - margin * 2}px`
    const { width, height } = tooltip.getBoundingClientRect()
    const right = area.right - width - margin
    const bottom = area.bottom - height - margin
    let left = (bounds.left + bounds.right - width) / 2
    let top = bounds.bottom
    // In lookup mode keep the other market tiles and the exit button tappable.
    const market = lookup && anchor.closest('.market')?.getBoundingClientRect()
    if (market && market.top - height >= area.top + margin) top = market.top - height
    else if (market && market.left - width - margin >= area.left + margin) {
      left = market.left - width - margin
      top = (bounds.top + bounds.bottom - height) / 2
    } else if (bounds.top - height >= area.top + margin) top = bounds.top - height
    else if (top > bottom) {
      const east = bounds.right + margin
      const west = bounds.left - width - margin
      if (east <= right || west >= area.left + margin) {
        left = east <= right ? east : west
        top = (bounds.top + bounds.bottom - height) / 2
      }
    }
    if (lookup) {
      const button = lookup.getBoundingClientRect()
      if (top < button.bottom && top + height > button.top && left + width > button.left && left < button.right)
        top = button.top - height >= area.top + margin ? button.top - height : button.bottom
    }
    tooltip.style.left = Math.max(area.left + margin, Math.min(left, right)) + 'px'
    tooltip.style.top = Math.max(area.top + margin, Math.min(top, bottom)) + 'px'
  }

  function show(tile, pinned = false) {
    if (!tile || tile === anchor) return
    if (tile.hasAttribute('data-build') && tile.closest('.forecast, .pending-target')) return
    hide()
    anchor = tile
    if (pinned) tile.classList.add('reading-tile')
    const kind = Number(tile.dataset.scoringBuilding)
    building.innerHTML = kind ? art({ color: 4, kind }) :
      pinned ? tile.querySelector('.tile')?.innerHTML || '' : ''
    name.textContent = tile.dataset.tileName
    label.textContent = tile.hasAttribute('data-build') ? '建造预览'
      : kind ? '建筑计分'
      : tile.dataset.knowledge ? '知识地块编号 ' + tile.dataset.knowledge : '建造效果'
    effect.textContent = tile.getAttribute('aria-description')
    note.textContent = ''
    if (tile.hasAttribute('data-forecast')) reset = previewMarket(tile, note)
    tooltip.hidden = false
    position()
  }

  // Repainting an AI step under a stationary mouse also fires pointerover.
  app.addEventListener('pointermove', (e) => {
    if (!lookup && !e.buttons && e.pointerType !== 'touch') show(e.target.closest('[data-tile-name]'))
  })
  app.addEventListener('pointerdown', (event) => {
    touched = null
    clearTimeout(timer)
    if (event.pointerType !== 'touch' || lookup) return
    hide()
    const tile = event.target.closest('[data-tile-name]')
    if (tile) timer = setTimeout(() => {
      show(tile, true)
      touched = tile
    }, 450)
  })
  app.addEventListener('pointercancel', hide)
  app.addEventListener('pointerup', () => clearTimeout(timer))
  app.addEventListener('click', (event) => {
    const toggle = event.target.closest('.lookup')
    if (toggle) {
      event.stopImmediatePropagation()
      return lookup ? exitLookup() : enterLookup(toggle)
    }
    if (lookup) {
      const tile = event.target.closest('[data-tile-name]')
      if (tile || event.target.closest('.hex, .reserve-space')) {
        event.preventDefault()
        event.stopImmediatePropagation()
        if (!tile || tile === anchor) return hide()
        return show(tile, true)
      }
      exitLookup()
    }
    if (touched?.contains(event.target)) {
      event.preventDefault()
      event.stopPropagation()
      touched = null
    }
  }, true)
  app.addEventListener('pointerout', (e) => {
    if (
      anchor &&
      !lookup &&
      e.pointerType !== 'touch' &&
      !anchor.contains(e.relatedTarget)
    ) {
      hide()
    }
  })
  app.addEventListener('focusin', (e) => {
    if (!lookup && e.target.matches(':focus-visible'))
      show(e.target.closest('[data-tile-name]'))
  })
  app.addEventListener('focusout', () => { if (!lookup) hide() })
  document.addEventListener('keydown', (e) => {
    if (e.key !== 'Escape') return
    if (lookup) e.stopImmediatePropagation()
    exitLookup()
  })
  window.addEventListener('blur', hide)
  window.addEventListener(
    'scroll',
    () => {
      if (anchor && (lookup || anchor.matches(':focus-visible'))) {
        position()
        return
      }
      hide()
    },
    true,
  )
  window.addEventListener('resize', hide)
  return { enterLookup, exitLookup }
}
