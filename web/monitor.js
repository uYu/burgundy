const byId = (id) => document.getElementById(id)
let previousResults = ''
let latestSnapshot
let chartKey = ''
let scrollKey = ''

const svgNS = 'http://www.w3.org/2000/svg'
function draw(tag, attributes, label) {
  const el = document.createElementNS(svgNS, tag)
  for (const [key, value] of Object.entries(attributes)) el.setAttribute(key, value)
  if (label !== undefined) el.textContent = label
  return el
}

function renderTrend(data) {
  const selected = Number(byId('trend-game').value)
  const game = data.completed.find((entry) => entry.game === selected) || data.current
  const round = !game ? 0 : game.finished || game.winner !== undefined ? 25 : (game.phase - 1) * 5 + game.round
  const scores = Array.from({length: 25}, (_, i) => i < round ? game?.roundScores?.[i] ?? null : null)
  if (game && round >= 1 && round <= 25) scores[round - 1] = game.scores
  const key = JSON.stringify([game?.game, round, scores, data.players])
  if (chartKey === key) return
  chartKey = key
  const svg = byId('plot')
  const parts = []
  const left = 43, right = 698, top = 34, bottom = 205
  const x = (i) => left + (right - left) * i / 24
  const ceiling = 250
  const y = (n) => bottom - (bottom - top) * Math.min(n, ceiling) / ceiling
  for (let phase = 0; phase < 5; ++phase) {
    parts.push(draw('text', { x: x(phase * 5 + 2), y: 17, 'text-anchor': 'middle', class: 'phase' }, '阶段 ' + (phase + 1)))
    if (phase > 0) parts.push(draw('line', {x1: x(phase * 5 - .5), x2: x(phase * 5 - .5), y1: 23, y2: bottom, class: 'phase-boundary'}))
  }
  for (let value = 0; value <= ceiling; value += 50) {
    parts.push(draw('line', {x1: left, x2: right, y1: y(value), y2: y(value), class: 'grid'}))
    parts.push(draw('text', {x: left - 9, y: y(value) + 4, 'text-anchor': 'end'}, value))
  }
  for (let i = 0; i < 25; ++i) {
    parts.push(draw('text', {x: x(i), y: 225, 'text-anchor': 'middle', class: i + 1 === round ? 'current-round' : 'round-tick'}, i + 1))
  }
  for (const [player, color] of ['a', 'b'].entries()) {
    let path = ''
    let connected = false
    const points = []
    for (const [i, pair] of scores.entries()) {
      if (!pair || !Number.isFinite(pair[player])) {
        connected = false
        continue
      }
      const px = x(i), py = y(pair[player])
      path += (connected ? ' L' : ' M') + px + ' ' + py
      connected = true
      const r = i + 1 === round ? 4.5 : 2.3
      let point
      if (pair[player] > ceiling) {
        point = draw('polygon', {points: `${px},${py-5} ${px+4},${py+2} ${px-4},${py+2}`, class: 'point overflow ' + color})
      } else if (player === 0) {
        point = draw('circle', {cx: px, cy: py, r, class: 'point ' + color})
      } else {
        point = draw('polygon', {points: `${px},${py-r} ${px+r},${py} ${px},${py+r} ${px-r},${py}`, class: 'point ' + color})
      }
      point.append(draw('title', {}, `第 ${i+1} 轮 · ${data.players[player]} · ${pair[player]} 分`))
      points.push(point)
    }
    if (path) parts.push(draw('path', {d: path, class: 'series-path ' + color}), ...points)
  }
  svg.replaceChildren(...parts)
  const newScrollKey = `${game?.game}-${round}`
  if (scrollKey !== newScrollKey) {
    scrollKey = newScrollKey
    const viewport = byId('plot-window')
    const px = x(Math.max(0, round - 1)) * svg.clientWidth / 720
    if (px < viewport.scrollLeft || px > viewport.scrollLeft + viewport.clientWidth - 30)
      viewport.scrollLeft = Math.max(0, px - viewport.clientWidth * .75)
  }
}

byId('trend-game').addEventListener('change', () => {
  if (latestSnapshot) renderTrend(latestSnapshot)
})

function setText(element, text) {
  const value = String(text)
  if (element.textContent !== value) element.textContent = value
}

function setStatus(state, message) {
  byId('status').dataset.state = state
  setText(byId('status'), message)
}

function render(data) {
  latestSnapshot = data
  const { completed, current, players, wins } = data
  const messages = { waiting: '等待开赛', running: '比赛进行中', stopped: '比赛已停止', finished: '整组已结束', error: '比赛中断' }
  setStatus(data.status, data.error || messages[data.status])
  setText(byId('series-progress'), `已完赛 ${completed.length} / ${data.totalGames} 局`)
  for (const [i, side] of ['a', 'b'].entries()) {
    for (const name of document.querySelectorAll('.engine-' + side)) setText(name, players[i])
    setText(byId('wins-' + side), wins[i])
    setText(byId('score-' + side), current ? current.scores[i] : '–')
    let seat = ''
    if (current) {
      seat = `座位 ${current.seats[i] + 1}`
      if (data.status === 'running' && !current.finished && current.active === i) seat += ' · 行动中'
    }
    setText(byId('seat-' + side), seat)
  }
  setText(byId('game-title'), current ? `第 ${current.game} 局得分` : '本局得分')
  setText(byId('round'), !current ? '等待开局' : current.finished ? '已结算' : `阶段 ${current.phase} · 第 ${current.round} 轮`)
  byId('latest').hidden = !current?.lastMove
  if (current?.lastMove) {
    setText(byId('steps'), `第 ${current.steps} 步`)
    setText(byId('move'), current.lastMove)
  }
  const key = JSON.stringify([completed, players])
  if (key !== previousResults) {
    previousResults = key
    const table = byId('records')
    table.hidden = completed.length === 0
    byId('empty-results').hidden = !table.hidden
    const rows = completed.map((game) => {
      const row = document.createElement('tr')
      for (const value of [`第 ${game.game} 局`, ...game.scores, players[game.winner]]) {
        row.insertCell().textContent = value
      }
      return row
    })
    table.tBodies[0].replaceChildren(...rows)
    const picker = byId('trend-game')
    const previous = picker.value
    const options = completed.map((game) => {
      const hasTrend = game.roundScores?.slice(0, 24).some(Boolean)
      return new Option(`第 ${game.game} 局 · ${hasTrend ? '完赛' : '仅终局比分'}`, String(game.game))
    })
    picker.replaceChildren(new Option('当前局', ''), ...options)
    if (completed.some((game) => String(game.game) === previous)) picker.value = previous
  }
  renderTrend(data)
}

async function refresh() {
  try {
    const response = await fetch('/api/scoreboard', { cache: 'no-store', signal: AbortSignal.timeout(4000) })
    if (!response.ok) throw Error('Scoreboard unavailable')
    render(await response.json())
  } catch {
    setStatus('error', '连接中断，正在重试')
  } finally {
    setTimeout(refresh, 700)
  }
}

refresh()
