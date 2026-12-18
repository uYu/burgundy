export function attachDrag(app, start) {
  let origin, drag, ghost, target, suppressClick
  function clear() {
    target?.classList.remove('drop-target')
    ghost?.remove()
    drag?.reset()
    target = ghost = drag = origin = null
  }
  app.addEventListener('dragstart', event => event.preventDefault())
  app.addEventListener('pointerdown', event => {
    if (!event.isPrimary || event.button !== 0) return
    clear()
    suppressClick = false
    const button = event.target.closest('button[draggable="true"]')
    if (button && event.pointerType !== 'touch') {
      origin = { button, x: event.clientX, y: event.clientY, id: event.pointerId }
    }
  })
  window.addEventListener('pointermove', event => {
    if (!origin || event.pointerId !== origin.id) return
    if (!origin.button.isConnected || !(event.buttons & 1)) return clear()
    if (!drag) {
      if (Math.hypot(event.clientX - origin.x, event.clientY - origin.y) < 6) return
      drag = start(origin.button)
      if (!drag) return clear()
      suppressClick = true
      origin.button.setPointerCapture(origin.id)
      ghost = origin.button.querySelector('.tile').cloneNode(true)
      ghost.classList.add('drag-piece')
      document.body.append(ghost)
    }
    ghost.style.left = event.clientX + 'px'
    ghost.style.top = event.clientY + 'px'
    const next = document.elementFromPoint(event.clientX, event.clientY)?.closest(drag.area)
    if (next !== target) {
      target?.classList.remove('drop-target')
      target = next
      target?.classList.add('drop-target')
    }
  })
  window.addEventListener('pointerup', event => {
    if (!origin || event.pointerId !== origin.id) return
    const destination = document.elementFromPoint(event.clientX, event.clientY)
    const drop = drag && destination?.closest(drag.area) && drag.drop
    clear()
    if (drop) drop(destination)
  })
  app.addEventListener('click', event => {
    if (suppressClick && event.detail) {
      event.preventDefault()
      event.stopImmediatePropagation()
    }
    suppressClick = false
  }, true)
  window.addEventListener('blur', clear)
  window.addEventListener('pointercancel', clear)
  window.addEventListener('keydown', event => {
    if (event.key === 'Escape') clear()
  })
}
