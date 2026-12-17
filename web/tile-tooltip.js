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

export function attachTileTooltip(app, tooltip) {
  const building = tooltip.querySelector('.tile')
  const name = tooltip.querySelector('strong')
  const label = tooltip.querySelector('small')
  const effect = tooltip.querySelector('p')
  let anchor = null

  function hide() {
    tooltip.hidden = true
    anchor = null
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
    if (bounds.top - height >= area.top + margin) top = bounds.top - height
    else if (top > bottom) {
      const east = bounds.right + margin
      const west = bounds.left - width - margin
      if (east <= right || west >= area.left + margin) {
        left = east <= right ? east : west
        top = (bounds.top + bounds.bottom - height) / 2
      }
    }
    tooltip.style.left = Math.max(area.left + margin, Math.min(left, right)) + 'px'
    tooltip.style.top = Math.max(area.top + margin, Math.min(top, bottom)) + 'px'
  }

  function show(tile) {
    if (!tile || tile === anchor) return
    anchor = tile
    const kind = Number(tile.dataset.scoringBuilding)
    building.innerHTML = kind ? art({ color: 4, kind }) : ''
    name.textContent = tile.dataset.tileName
    label.textContent = kind ? '建筑计分' : tile.dataset.knowledge ? '知识地块编号 ' + tile.dataset.knowledge : '建造效果'
    effect.textContent = tile.getAttribute('aria-description')
    tooltip.hidden = false
    position()
  }

  app.addEventListener('pointerover', (e) => {
    if (e.pointerType !== 'touch') show(e.target.closest('[data-tile-name]'))
  })
  app.addEventListener('pointerout', (e) => {
    if (
      anchor &&
      e.pointerType !== 'touch' &&
      !anchor.contains(e.relatedTarget)
    ) {
      hide()
    }
  })
  app.addEventListener('focusin', (e) => {
    if (e.target.matches(':focus-visible'))
      show(e.target.closest('[data-tile-name]'))
  })
  app.addEventListener('focusout', hide)
  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape') hide()
  })
  window.addEventListener('blur', hide)
  window.addEventListener(
    'scroll',
    () => {
      if (anchor?.matches(':focus-visible')) {
        position()
        return
      }
      hide()
    },
    true,
  )
  window.addEventListener('resize', hide)
  return hide
}
