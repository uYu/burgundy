const byId = (id) => document.getElementById(id)
let previousResults = ''
let latestSnapshot
let chartKey = ''
let scrollKey = ''
let pickerKey = ''

const svgNS = 'http://www.w3.org/2000/svg'
function draw(tag, attributes, label) {
  const el = document.createElementNS(svgNS, tag)
  for (const [key, value] of Object.entries(attributes)) el.setAttribute(key, value)
  if (label !== undefined) el.textContent = label
  return el
}

function selectedGame(data) {
  const selected = Number(byId('trend-game').value)
  return data.playing?.find(entry => entry.game === selected) || data.completed.find(entry => entry.game === selected) || data.current
}
function renderTrend(data) {
  const game = selectedGame(data)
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
  if (latestSnapshot) render(latestSnapshot)
})

function showGame(event) {
  const button = event.target.closest('button[data-game]')
  if (!button) return
  byId('trend-game').value = button.dataset.game
  render(latestSnapshot)
  byId('game-title').scrollIntoView({block: 'start', behavior: 'smooth'})
}
byId('live-grid').addEventListener('click', showGame)
byId('records').addEventListener('click', showGame)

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
  const { completed, players, wins } = data
  const playing = data.playing || []
  const messages = { waiting: '等待开赛', running: '比赛进行中', delayed: '比分更新延迟', stopped: '比赛已停止', finished: '整组已结束', error: '比赛中断' }
  const choices = [...playing, ...completed]
  const keyChoices = choices.map(g => String(g.game) + (g.finished || g.winner !== undefined ? 'f' : 'p')).join(',')
  if (pickerKey !== keyChoices) {
    pickerKey = keyChoices
    const picker = byId('trend-game')
    const previous = picker.value
    picker.replaceChildren(new Option('自动跟随当前局', ''), ...choices.map(g => {
      const finished = g.finished || g.winner !== undefined
      const hasTrend = g.roundScores?.slice(0, 24).some(Boolean)
      const label = finished ? (hasTrend ? '完赛' : '仅终局比分') : '直播'
      return new Option(`第 ${g.game} 局 · ${label}`, String(g.game))
    }))
    if (choices.some(g => String(g.game) === previous)) picker.value = previous
  }
  const current = selectedGame(data)
  setStatus(data.status, data.error || messages[data.status])
  setText(byId('series-progress'), `已完赛 ${completed.length} / ${data.totalGames} 局`)
  if (data.playing) {
    byId('match-settings').hidden = false
    const budgets = data.simulations ? `双方每步 ${data.simulations} 次模拟` :
      data.budgetMs === data.opponentBudgetMs ? `双方每步 ${data.budgetMs / 1000} 秒` :
      `每步 ${data.budgetMs / 1000} 秒 / ${data.opponentBudgetMs / 1000} 秒`
    const maps = data.mapMode === 'recorded' ? '前 20 轮沿用棋谱，第 21 轮起对测 · ' :
      data.mapMode === 'random' ? '随机地图 · ' : ''
    const search = data.castleMatch && data.searchUnit === 'deeper-action'
      ? '双方逐动作加深（复用骰局） · ' : ''
    setText(byId('match-settings'), `${search}${maps}${data.totalGames / 2} 个开局 · 交换座位 · ${budgets}`)
    byId('live-games').hidden = !playing.length
    setText(byId('live-count'), `进行中的对局 · ${playing.length} 局`)
    const grid = byId('live-grid')
    if (byId('live-games').open) {
      const buttons = new Map(Array.from(grid.children, el => [Number(el.dataset.game), el]))
      for (const g of playing) {
        const el = buttons.get(g.game) ?? document.createElement('button')
        el.dataset.game = g.game
        if (!el.children.length) {
          el.append(document.createElement('span'), document.createElement('strong'), document.createElement('small'))
        }
        el.setAttribute('aria-pressed', String(g.game === current?.game))
        setText(el.children[0], `第 ${g.game} 局`)
        setText(el.children[1], g.scores.join(' ∶ '))
        setText(el.children[2], `${(g.phase - 1) * 5 + g.round}/25 轮`)
        if (!el.parentNode) grid.append(el)
        buttons.delete(g.game)
      }
      for (const el of buttons.values()) el.remove()
    }
    byId('mean-scores').hidden = !completed.length
    if (completed.length) {
      const means = key => [0, 1].map(i =>
        (completed.reduce((sum, game) => sum + game[key][i], 0) / completed.length).toFixed(1)).join(' ∶ ')
      const knowledge = completed.every(game => game.knowledgeScores)
        ? `　知识板块　${means('knowledgeScores')}` : ''
      setText(byId('mean-scores'), `已完赛场均比分　${means('scores')}${knowledge}`)
    }
  }
  for (const [i, side] of ['a', 'b'].entries()) {
    for (const name of document.querySelectorAll('.engine-' + side)) setText(name, players[i])
    setText(byId('wins-' + side), wins[i])
    setText(byId('score-' + side), current ? current.scores[i] : '–')
    let seat = ''
    if (current) {
      const firstSeat = (current.game - 1) % 2
      const seatIndex = (current.seats || [firstSeat,1-firstSeat])[i]
      seat = `座位 ${seatIndex + 1}`
      if (current.castles) seat += ` · 开局${seatIndex === current.firstSeat ? '先手' : '后手'} · 第 ${current.castles[seatIndex] + 1} 格`
      if (data.status === 'running' && !current.finished && current.winner === undefined && current.active === i) seat += ' · 行动中'
    }
    setText(byId('seat-' + side), seat)
  }
  setText(byId('game-title'), current ? `第 ${current.game} 局得分` : '本局得分')
  const roundText = !current ? '等待开局' : current.finished || current.winner !== undefined ? '已结算' : `阶段 ${current.phase} · 第 ${current.round} 轮`
  const opening = current?.castles ? `${current.map} 号图 · ` :
    current?.map ? `${current.map} 号图 · 第 ${current.castle + 1} 格 · ` : ''
  setText(byId('round'), opening + (current && data.playing ? `种子 ${current.seed} · ${roundText}` : roundText))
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
      const select = document.createElement('button')
      select.dataset.game = game.game
      select.textContent = `第 ${game.game} 局`
      select.title = '查看该局得分走势'
      row.insertCell().append(select)
      for (const value of [...game.scores, players[game.winner]]) {
        row.insertCell().textContent = value
      }
      return row
    })
    table.tBodies[0].replaceChildren(...rows)
  }
  renderTrend(data)
}

async function refresh() {
  try {
    const response = await fetch('/api/scoreboard', { cache: 'no-store', signal: AbortSignal.timeout(4000) })
    if (!response.ok) throw Error('Scoreboard unavailable')
    const data = await response.json()
    render(data)
    if (data.status === 'finished' || data.status === 'stopped') return
  } catch {
    setStatus('error', '连接中断，正在重试')
  }
  setTimeout(refresh, 700)
}

refresh()
