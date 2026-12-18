import { decisionHints, depotTileActions, loadsFrom } from './decision.js'
import { icon } from './icons.js'
import { noPlacementReason, outcome, placementReason } from './preview.js'
export const phases = ['A', 'B', 'C', 'D', 'E']
const ord = ['一', '二', '三', '四', '五', '六']
export const colors = ['城堡', '河流', '矿山', '牧场', '城镇', '知识']
const terrainIcons = ['castle', 'ship', 'mine', 'wheat', 'town', 'book']
export const goods = ['Ⅰ', 'Ⅱ', 'Ⅲ', 'Ⅳ', 'Ⅴ', 'Ⅵ']
export const escape = (s) =>
  String(s).replace(
    /[&<>"']/g,
    (c) =>
      ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[
        c
      ],
  )
export function seatName(seat, game) {
  if (seat < game.humans) return game.humans === 1 ? '你' : '领主' + ord[seat]
  return ['菲利普', '玛格丽特', '查理', '伊莎贝尔'][seat - game.humans]
}
export function art(t) {
  const key = [
    'castle',
    'ship',
    'mine',
    'a' + t.kind + '-' + t.count,
    'b' + t.kind,
    'k' + t.kind,
    'inn',
  ][t.color]
  const base =
    '<img class="tile-art" src="assets/tiles/' + key + '.webp" alt="">'
  if (t.color !== 5 || ![15, 26].includes(t.kind)) return base
  // Only these two scores differ from the Special Edition artwork.
  const symbols =
    '<rect x="39" y="97" width="17" height="18" rx="2" fill="#791e17"/><text x="47.5" y="112.5" fill="#fff2d3">' +
    (t.kind === 15 ? 3 : 2) +
    '</text>'
  return (
    '<span class="art-corrected">' +
    base +
    '<svg class="edition-mark" aria-hidden="true" viewBox="0 0 144 166" text-anchor="middle" font-size="19" font-family="Georgia,serif" font-weight="bold">' +
    symbols +
    '</svg></span>'
  )
}
const pips = [
  [],
  [4],
  [0, 8],
  [0, 4, 8],
  [0, 2, 6, 8],
  [0, 2, 4, 6, 8],
  [0, 2, 3, 5, 6, 8],
]
export const die = (v, cls = '') =>
  '<span class="die ' +
  cls +
  '" aria-label="' +
  v +
  ' 点" data-face="' + v + '">' +
  Array.from(
    { length: 9 },
    (_, i) => '<i class="' + (pips[v].includes(i) ? 'pip' : '') + '"></i>',
  ).join('') +
  '</span>'
const total = (a) => a.reduce((x, y) => x + y, 0)
function goodTag(i, n, compact = false) {
  const face = i + 1
  const label = `${face} 号货物，共 ${n} 枚`
  return `<span class="good-tag" data-good="${i}" role="img" aria-label="${label}" title="${label}">
    <img class="good-face" src="assets/goods/${face}.webp" width="96" height="96" alt="">
    ${compact ? '' : `<span class="good-type" aria-hidden="true">${face}号</span>`}<b aria-hidden="true">×${n}</b>
  </span>`
}
export const roundNumber = (phase, round) => (phase - 1) * 5 + round
export function recordedTurns(state, game, onlySeat) {
  const turns = []
  const home = state.active < game.humans ? state.active : 0
  for (const [index, entry] of (state.log ?? []).entries()) {
    const [id, phase, round, score] = entry
    if (onlySeat === undefined ? id === home : id !== onlySeat) continue
    const previous = turns.at(-1)
    if (!previous || previous.id !== id || previous.phase !== phase || previous.round !== round)
      turns.push({ id, phase, round, moves: [], gain: 0 })
    turns.at(-1).moves.push({ entry, step: index + 1 })
    turns.at(-1).gain += score
  }
  return turns.reverse()
}
export function moveSummary(entry, compact = false) {
  const [, , , score, label, info] = entry
  const summary = label.split(' · 骰')[0].replace(/（地块 (\d+) · \d+ 点）/, '（$1格）')
    .replace(/（(\d+) 号仓）/, '（$1仓）')
    .replace(/出售 (\d+) 号货物 ×/, '卖出$1号×')
  const effects = [['银币', info?.kind !== 'buy' && info?.kind !== 'workers' && info?.silver],
    ['工人', info?.kind !== 'buy' && info?.kind !== 'workers' && info?.workers], ['船轨', info?.ships], ['分', !compact && score]]
    .filter(([, amount]) => amount).map(([name, amount]) => `${amount > 0 ? '+' : ''}${amount}${name}`)
  return escape([summary, ...effects].join(' '))
}
export function moveBadge(info) {
  if (info?.face) return die(info.face, 'mini')
  return `<span class="move-origin">${({ buy: '购买', collect: '装船', end: '结束', skip: '放弃', hire: '换工', copy: '复制' })[info?.kind] || '奖励'}</span>`
}
export function moveImage(info) {
  if (info?.piece) return `<span class="tile">${art(info.piece)}</span>`
  if (info?.quantity) return `<img class="sold-face" src="assets/goods/${info.good + 1}.webp" alt="">`
  return ''
}
export function hero(s, g, latest = recordedTurns(s, g)[0], statusLog = '', trackView = 'full') {
  const order = s.order.map(id => seatName(id, g)).join(' → ')
  const actions = latest?.moves.filter(({ entry }) => entry[5]?.kind !== 'end')
  const recent = latest && (actions.length ? actions : latest.moves)
  const summary = recent?.map(({ entry }) => moveSummary(entry, true)).join(' → ')
  return `<section class="phase-strip" aria-label="对局状态">
    <button class="round-badge" data-cmd="supply" aria-haspopup="dialog" title="投货、后续骰子与顺位 · ${order}"><strong>第 ${roundNumber(s.phase, s.round)} 轮<small> / 25</small></strong>
      <span>${phases[s.phase-1]} 阶段 · ${s.round}/5 轮</span></button>
    ${statusLog || (latest ? `<button class="last-turn" data-cmd="opponents" title="${summary}">
      <strong>${seatName(latest.id, g)} · 第 ${roundNumber(latest.phase, latest.round)} 轮${latest.gain ? `　+${latest.gain} 分` : ''}</strong>
      <span>${summary}</span><b>回看 ${icon('arrow', 13)}</b></button>`
      : `<span class="phase-order"><span>本轮顺序　</span>${order}</span>`)}
    ${trackView === 'status' ? supplyStatus(s, g, true) : g.count === 2 && trackView === 'full' ? shipTrack(s, g, true) : ''}
    <button class="score-link" data-cmd="scores">${icon('crown', 17)}${s.finished ? '终局计分' : '分数明细'}</button></section>`
}
export function terrainLegend() {
  return '<div class="legend" aria-label="领地地形">' + colors.map((name, i) =>
    `<span><i class="c${i}">${icon(terrainIcons[i], 14)}</i>${name}</span>`).join('') + '</div>'
}
const shields = ['castle', 'wheat', 'ship', 'crown']
function playerDice(p) {
  return p.dice.map((v, j) => die(v, 'mini' + (p.used[j] ? ' used' : ''))).join('')
}
export function seats(s, g, viewedSeat) {
  const buttons = s.players.map((p, i) => {
    const viewing = i === viewedSeat
    const name = seatName(i, g)
    const subtitle = viewing
      ? icon('check', 12) + '正在查看'
      : '查看领地' + icon('arrow', 13)
    return `<button class="seat${viewing ? ' watch' : ''}" data-player="${i}" data-cmd="seat:${i}"
      aria-pressed="${viewing}" aria-controls="estate-panel"${i === s.active && !s.finished ? ' aria-current="true"' : ''}
      title="查看${name}的领地、地块与货物">
      <span class="seat-shield s${i}">${icon(shields[i], 22)}</span>
      <span class="seat-name"><strong>${name}</strong> <small>${i < g.humans ? '玩家' : 'AI'}</small>
        <em class="seat-link">${subtitle}</em></span>
      <span class="seat-dice" title="本轮骰子">${playerDice(p)}</span>
      <span class="seat-score">${p.score}<small>分</small></span>
    </button>`
  })
  return (
    '<div class="roster" aria-label="选择要查看的玩家领地">' +
    buttons.join('') +
    '</div>'
  )
}
function panelHeading(mark, text, aside = '') {
  return (
    '<div class="panel-head"><h2>' +
    icon(mark, 21) +
    text +
    '</h2>' +
    aside +
    '</div>'
  )
}
function tileHelp(tile, label) {
  const name = escape(label)
  if (!tile?.desc) return `aria-label="${name}" title="${name}"`
  const knowledge = tile.color === 5 ? ` data-knowledge="${tile.kind}"` : ''
  const building = tile.scoringBuilding ? ` data-scoring-building="${tile.scoringBuilding}"` : ''
  return `aria-label="${name}" data-tile-name="${escape(tile.name)}"${knowledge}${building} aria-description="${escape(tile.desc)}"`
}
export function board(
  s,
  seat,
  activeDie,
  human,
  readOnly = false,
  selectedStorage = -1,
  placement = null,
  paired = false,
) {
  const p = s.players[seat]
  const acting = human && seat === s.active && !readOnly && !s.finished
  const selectedTile = acting ? p.storage[selectedStorage] : null
  const { cells } = decisionHints(
    s,
    activeDie,
    acting,
    selectedTile ? selectedStorage : -1,
  )
  const layout = s.boards[p.map - 1]
  const descriptions = {
    match: '骰点相同，当前无可放置地块',
    ready: '可直接建造',
    adjust: '可花工人调点建造',
  }
  const keys = [
    ['match', '仅同点'],
    ['ready', '可直接建造'],
    ['adjust', '调点所需工人数'],
  ].filter(([tone]) =>
    cells.some(hint => hint.tone === tone),
  )
  const help = !paired && keys.length
    ? '<div class="board-decision-key" aria-label="本次行动的落点提示">' +
      keys
        .map(
          ([tone, label]) =>
            '<span><i class="key-' +
            tone +
            '" aria-hidden="true">' +
            (tone === 'ready' ? '✓' : tone === 'adjust' ? '1' : '') +
            '</i>' +
            label +
            '</span>',
        )
        .join('') +
      '</div>'
    : ''
  const hexes = layout
    .map(([q, r, d, c], i) => {
      const x = 50 + (q + r / 2) * 14.2857
      const y = 50 + r * 13.63636
      const t = p.estate[i]
      const preview =
        acting && placement?.cell === i ? p.storage[placement.tile] : null
      const hint = cells[i]
      const hoverTile = !placement && hint.workers !== null ? selectedTile : null
      let action =
        hint.tone === 'adjust'
          ? '花费 ' + hint.workers + ' 名工人可建造'
          : descriptions[hint.tone]
      let feedback = ''
      if (acting && !t && hint.workers !== null) {
        const choices = s.actions.filter(move => move.kind === 'place' && move.cell === i &&
          (move.die < 0 || move.die === activeDie) && (!selectedTile || move.tile === selectedStorage))
        feedback = choices.map(move => {
          const cost = move.workers ? `耗 ${move.workers} 工人` : '免工'
          return [p.storage[move.tile]?.name, cost, outcome(s, move)].filter(Boolean).join(' · ')
        }).join('\n')
      } else if (selectedTile && !t && (selectedTile.color === c || selectedTile.color === 6)) {
        action = placementReason(s, activeDie, selectedStorage, i)
      }
      const title = [
        preview
          ? `待确认建造「${preview.name}」`
          : t
            ? '已建 · ' + t.name
            : colors[c] + '空地',
        d + ' 点',
        '第 ' + (i + 1) + ' 格',
        action,
      ]
        .filter(Boolean)
        .join(' · ')
      let mark = ''
      if (hint.tone === 'ready')
        mark = '<span class="cell-mark" aria-hidden="true">✓</span>'
      if (hint.tone === 'adjust')
        mark =
          '<span class="cell-mark" aria-hidden="true">' +
          hint.workers +
          '</span>'
      if (selectedTile && hint.workers !== null)
        mark = `<span class="cell-mark placement-cost" aria-hidden="true">${hint.workers ? hint.workers + ' 工人' : '✓ 免工'}</span>`
      const cls = ['hex', 'c' + c, 'target-' + hint.tone]
      if (hint.sameFace) cls.push('same-face')
      if (t) cls.push('built')
      return (
        '<button ' +
        (readOnly ? 'disabled ' : '') +
        `data-cell="${i}" data-cmd="${paired && !acting ? 'inspect-cell:' + seat : 'cell'}:` +
        i +
        '" ' +
        (feedback ? `aria-label="${escape(title)}" data-tile-name="第 ${i + 1} 格" data-build aria-description="${escape(feedback)}"`
          : tileHelp(readOnly ? null : t, title)) +
        ' class="' +
        cls.join(' ') +
        '" style="left:' +
        x +
        '%;top:' +
        y +
        '%"><span class="hex-face">' +
        (preview
          ? '<span class="placement-preview" aria-hidden="true">' +
            art(preview) +
            '</span>'
          : t
            ? art(t)
            : '<span class="terrain-print">' +
              icon(terrainIcons[c], 26) +
              '</span><span class="cell-value">' +
              d +
              '</span>' +
              (hoverTile
                ? `<span class="placement-hover" aria-hidden="true">${art(hoverTile)}</span>`
                : '')) +
        mark +
        '</span></button>'
      )
    })
    .join('')
  const resources = readOnly || paired
    ? ''
    : `<div class="map-resources" aria-label="领地资源">
    <div class="map-resource workforce">${icon('workers', 22)}<span>工人</span><b>${p.workers}</b></div>
    <div class="map-resource treasury">${icon('silver', 22)}<span>银币</span><b>${p.silver}</b></div>
  </div>`
  return (
    '<div class="map"' +
    (readOnly ? '' : ` id="estate-map${paired ? '-' + seat : ''}"`) +
    '>' +
    resources +
    '<span class="map-number">第 ' + (s.boardLabels?.[p.map - 1] ?? p.map) + ' 号公国' +
    `</span><span class="compass" aria-hidden="true">N<span>✧</span></span><div class="hexmap${selectedTile ? ' placing' : ''}">` +
    hexes +
    '</div></div>' +
    help
  )
}
function recentTurn(state, game, view) {
  const latest = recordedTurns(state, game, view)[0]
  if (!latest) return '<div class="estate-no-moves">尚未行动</div>'
  const moves = latest.moves.filter(({ entry }) => entry[5]?.kind !== 'end')
  const visible = moves.length ? moves : latest.moves
  const rows = visible.slice(-2).map(({ entry, step }) =>
    `<button class="estate-move" data-cmd="replay:${step}" title="${escape(entry[4])}">
      ${moveBadge(entry[5])}${moveImage(entry[5])}<span>${moveSummary(entry, true)}</span>
      ${entry[3] ? `<b>+${entry[3]} 分</b>` : ''}</button>`).join('')
  return `<section class="estate-history" aria-label="最近行动">
    <button class="estate-log-link" data-cmd="player-log:${view}"><strong>第 ${roundNumber(latest.phase, latest.round)} 轮</strong>
    <span>${moves.length > 2 ? `全部 ${moves.length} 步` : '看历史'} ${icon('arrow', 12)}</span></button>
    <div>${rows}</div></section>`
}
function duelHeader(s, g, view, title, num, selected, human, dock) {
  const player = s.players[view]
  const current = view === s.active && !s.finished
  const ai = view >= g.humans
  const status = s.finished ? '对局结束' : current ? (human ? '你的回合' : '正在行动')
    : player.used.every(Boolean) ? '本轮已行动' : '等待行动'
  const roll = current
    ? rollButtons(dock.before, selected, human, dock.busy, dock.playback)
    : `<div class="dice-group resting-dice" role="group" aria-label="${title}的骰子">
       ${player.dice.map((face, i) => `<span class="die-btn${player.used[i] ? ' spent' : ''}"
         aria-label="${face} 点，${player.used[i] ? '已用' : '未用'}">${die(face)}</span>`).join('')}</div>`
  return `<header class="duel-head seat" data-player="${view}"${current ? ' aria-current="true"' : ''}>
    <span class="seat-shield s${view}">${icon(shields[view], 25)}</span>
    <div class="seat-name"><h2>${title}</h2>${ai ? '<small>AI</small>' : ''}<span class="seat-status">${status}</span></div>
    <div class="estate-totals" aria-label="领地资源">
      <span class="workforce">${icon('workers', 16)}工人 <b>${player.workers}</b></span>
      <span class="treasury">${icon('silver', 16)}银币 <b>${player.silver}</b></span>
      <span>已建 ${num}/37</span>
    </div>
    <div class="turn-dice">${roll}</div>
    <button class="seat-score" data-cmd="scores" title="查看分数明细">得分 <b>${player.score}</b></button>
  </header>`
}
function soldTray(player, view) {
  const stacks = player.sold.map((count, good) => count ? goodTag(good, count) : '').join('')
  if (!stacks) return '<section class="sold-tray sold-empty" aria-label="已售货物">暂无已售货物</section>'
  return `<section class="sold-tray" aria-label="已售货物">
    <button class="sold-overview" data-cmd="sales:${view}">
      <span class="sold-heading"><strong>已售货物</strong><small>${total(player.sold)} 枚 · ${player.sold.filter(Boolean).length} 种</small></span>
      <span class="sold-stacks">${stacks}</span>
      <span class="sold-link">明细 ${icon('arrow', 12)}</span>
    </button></section>`
}
export function estate(
  s,
  g,
  view,
  activeDie,
  human,
  selectedStorage = -1,
  reserveTargets = [],
  placement = null,
  { controls = '', dock = null, journal = '', spotlight = false, banner = '' } = {},
) {
  const p = s.players[view],
    num = p.estate.filter(Boolean).length
  const paired = g.count === 2
  const beside = !!controls
  const suffix = paired ? '-' + view : ''
  const acting = human && view === s.active && !s.finished
  const held = Array.from({ length: 3 }, (_, i) => {
    const t = p.storage[i]
    if (!t)
      return '<div class="reserve-space vacant"><span class="reserve-socket" aria-hidden="true"></span><span>空位</span></div>'
    const selected = acting && selectedStorage === i
    const toggle = acting
      ? `aria-pressed="${selected}" aria-controls="estate-map${suffix}"`
      : ''
    const target = acting && reserveTargets.includes(i)
    return `<button class="reserve-space stored${target ? ' available-slot' : ''}" draggable="${acting}" data-slot="${i}" data-cmd="${paired && !acting ? 'inspect-storage:' + view : 'storage'}:${i}" ${tileHelp(t, t.name)} ${toggle}>
      <span class="reserve-socket"><span class="tile">${art(t)}</span></span>
      <span class="reserve-label">${selected ? icon('check', 12) : ''}${escape(t.name)}</span></button>`
  }).join('')
  const home = s.active < g.humans ? s.active : 0
  const owner = seatName(view, g)
  const title = owner === '你' ? '我的领地' : owner + '的领地'
  const homeName = seatName(home, g)
  const back =
    view === home
      ? ''
      : `<button class="return-estate" data-cmd="seat:${home}">${icon('arrow', 13)}返回${homeName === '你' ? '我' : homeName}的领地</button>`
  const meta = `<div class="estate-meta">${back}<span class="quiet">已建 <strong>${num}</strong> / 37</span></div>`
  const current = view === s.active && !s.finished
  const header = dock ? duelHeader(s, g, view, title, num, activeDie, human, dock)
    : paired ? `<header class="duel-head seat" data-player="${view}"${current ? ' aria-current="true"' : ''}>
    <span class="seat-shield s${view}">${icon(shields[view], 20)}</span>
    <div class="seat-name"><h2>${title}</h2><small>${view < g.humans ? '玩家' : 'AI'}</small></div>
    ${beside ? '' : `<span class="seat-dice" title="本轮骰子">${playerDice(p)}</span>`}
    <div class="estate-completion"><span>已建 ${num}/37</span><progress aria-label="已建地块" max="37" value="${num}"></progress></div>
    <div class="estate-totals" aria-label="领地资源">
      <span class="workforce">${icon('workers', 15)}工人 <b>${p.workers}</b></span>
      <span class="treasury">${icon('silver', 15)}银币 <b>${p.silver}</b></span>
      <button class="seat-score" data-cmd="scores" title="查看分数明细">得分 <b>${p.score}</b></button>
    </div>
    </header>` : panelHeading('castle', title, meta)
  const goodsOnHand = p.goods
    .map((count, good) => {
      if (!count) return ''
      const token = goodTag(good, count)
      if (!acting) return token
      const sale = s.actions.findIndex(
        (a) =>
          a.kind === 'sell' &&
          a.good === good &&
          (a.die < 0 || a.die === activeDie),
      )
      if (sale < 0) return token
      const cost = s.actions[sale].workers
      const note = cost ? `耗 ${cost} 工人` : '可出售'
      return `<button class="sell-stack" data-cmd="sell-good:${sale}" aria-label="出售 ${good + 1} 号货物，共 ${count} 枚，${cost ? note : '无需工人'}">
      ${token}<small>${note}</small></button>`
    })
    .join('')
  const activity = dock ? '' : beside
    ? `<aside class="estate-side" aria-label="${owner}的骰子和行动">
        ${controls}${journal || recentTurn(s, g, view)}
      </aside>`
    : `<div class="estate-activity">${journal || recentTurn(s, g, view)}${soldTray(p, view)}</div>`
  const foot = dock ? `<div class="estate-foot">${soldTray(p, view)}
    <button class="log-shortcut" data-cmd="player-log:${view}" title="查看${owner}的行动记录">${icon('history', 15)}记录</button></div>`
    : beside ? soldTray(p, view) : ''
  return `<section id="estate-panel${suffix}" data-view-seat="${view}" class="panel estate${spotlight ? ' rival-active' : ''}" tabindex="-1" aria-label="${title}">
    ${paired || beside ? header + activity : `<div>${header}${activity}</div>`}
    <div class="estate-board">
      ${banner}
      ${paired ? '' : terrainLegend()}
      ${board(s, view, activeDie, human, false, selectedStorage, placement, paired)}
    </div>
    <div class="estate-stock"><div class="estate-trays">
      <section id="reserve-tray${suffix}" tabindex="-1" aria-label="地块预备区">
        <h3>${icon('take', 17)}地块预备区 <small>${p.storage.length} / 3</small></h3>
        <div class="reserve-spaces">${held}</div>
      </section>
      <section class="goods-tray" aria-label="持有货物">
        <h3>${icon('box', 17)}持有货物</h3>
        <div class="goods-stacks">${goodsOnHand || '<span class="no-goods">暂无货物</span>'}</div>
      </section>
    </div></div>${foot}</section>`
}
export const actionNames = {
  take: '拿取地块',
  place: '建造地块',
  sell: '出售货物',
  workers: '招募工人',
  hire: '银币换工人',
  copy: '选择建筑效果',
  buy: '购买地块',
  collect: '装载货物',
  skip: '放弃奖励',
  end: '结束回合',
}
export const purchasePrice = action => action.workers ? `${action.workers} 名工人` : '2 枚银币'
export function purchaseOptions(actions) {
  const silver = actions.some(a => a.kind === 'buy' && !a.workers)
  const workers = actions.some(a => a.kind === 'buy' && a.workers)
  if (silver && workers) return { name: actionNames.buy, icon: 'sell', prompt: '选编号仓的米色建筑用 2 名工人，选黑市地块用 2 枚银币。' }
  if (workers) return { name: '工人购买', icon: 'workers', prompt: '花 2 名工人，选择编号货仓中的一块米色建筑。' }
  return { name: '银币购买', icon: 'silver', prompt: '花 2 枚银币，选择一块黑市地块。' }
}
export const effectNames = [
  '',
  '城堡',
  '仓库',
  '木工作坊',
  '教堂',
  '集市',
  '市政厅',
  '船只',
  '白城堡',
  '起重机',
]

export function placementPicker(s, selected, slot = -1) {
  const p = s.players[s.active]
  const builds = s.actions.filter((a) => a.kind === 'place')
  const current = builds.filter((a) => a.die === selected || a.die < 0)
  const tiles = p.storage.map((tile, i) => {
    const count = current.filter((a) => a.tile === i).length
    const availability = count ? `${count} 格可建` : '暂无落点'
    const label = `预备区第 ${i + 1} 槽 · ${tile.name} · ${availability}`
    return `<button type="button" class="placement-tile" data-cmd="hold:${i}" aria-pressed="${i === slot}" ${tileHelp(tile, label)}>
      <span class="tile">${art(tile)}</span><span><strong>${escape(tile.name)}</strong><small>${availability}</small></span></button>`
  }).join('')

  let title = '选择要建造的地块', detail = '', switchDie = ''
  if (slot >= 0) {
    const costs = new Map()
    for (const a of current.filter((a) => a.tile === slot))
      costs.set(a.workers, (costs.get(a.workers) || 0) + 1)
    if (costs.size) {
      title = '点地图上的高亮格预览'
      detail = [...costs].sort(([a], [b]) => a - b).map(([cost, count]) =>
        `${cost ? cost + ' 工人' : '免工'} · ${count} 格`
      ).join('　')
    } else {
      title = s.effect ? '当前奖励无法建造这块地块' : '当前没有可建位置'
      const other = builds.find((a) => a.tile === slot && a.die >= 0 && a.die !== selected)
      detail = noPlacementReason(s, selected, slot)
      if (other) switchDie = `<button type="button" class="placement-switch" data-cmd="die:${other.die}">换用 ${p.dice[other.die]} 点骰子</button>`
    }
  }
  return `<section class="table-choice placement-picker" tabindex="-1" aria-label="选择建造地块与位置">
    <div class="placement-tiles" role="group" aria-label="预备地块">${tiles}</div>
    <div class="placement-instruction" role="status"><strong>${title}</strong>${detail ? `<small>${detail}</small>` : ''}${switchDie}</div>
    <button type="button" class="placement-cancel" data-cmd="cancel-placement">取消</button></section>`
}

export function actionConfirmation(s, index, busy = false) {
  const a = s.actions[index]
  const verbs = { take: '拿取', buy: '购买', place: '建造', sell: '出售', workers: '招募', skip: '放弃' }
  const verb = a && verbs[a.kind]
  if (!verb) return ''

  const p = s.players[s.active]
  let subject, illustration, detail
  let benefit = outcome(s, a)
  if (a.kind === 'workers' || a.kind === 'skip') {
    subject = a.kind === 'workers' ? '工人' : '本次奖励'
    illustration = icon(a.kind === 'workers' ? 'workers' : 'arrow', 28)
    detail = a.kind === 'workers' ? '获得 ' + benefit : '将跳过本次额外行动'
    benefit = ''
  } else if (a.kind === 'sell') {
    const quantity = p.goods[a.good]
    subject = `${a.good + 1} 号货物（${quantity} 枚）`
    illustration = goodTag(a.good, quantity)
    detail = '整叠售出可得 ' + benefit
    benefit = ''
  } else {
    const placing = a.kind === 'place'
    const tile = placing ? p.storage[a.tile] : s.depots[a.depot][a.tile]
    subject = `「${tile.name}」`
    illustration = `<span class="tile">${art(tile)}</span>`
    if (placing) {
      const face = s.boards[p.map - 1][a.cell][2]
      detail = `预备区第 ${a.tile + 1} 槽 → 领地第 ${a.cell + 1} 格（${face} 点）`
    } else {
      const depot = a.depot === 6 ? '黑市' : ord[a.depot] + '号仓'
      detail =
        a.discard >= 0
          ? `${depot} → 替换预备区第 ${a.discard + 1} 槽的「${p.storage[a.discard].name}」`
          : `${depot} → 预备区第 ${p.storage.length + 1} 槽`
    }
  }
  let cost
  if (a.kind === 'buy') cost = (a.workers ? '知识 6 · ' : '') + '支付 ' + purchasePrice(a)
  else if (a.kind === 'skip') cost = effectNames[s.effect] + '效果 · 不消耗骰子'
  else if (a.die >= 0)
    cost = `使用第 ${a.die + 1} 枚骰子（${p.dice[a.die]} 点）`
  else if (s.effect === 8) cost = `白城堡奖励 · 白骰 ${s.white} 点`
  else cost = `${effectNames[s.effect]}奖励 · 免用骰子`
  if (a.workers && a.kind !== 'buy') cost += ` · 花费 ${a.workers} 名工人`

  return `<section class="action-confirmation table-choice" tabindex="-1" role="region" aria-label="行动确认" aria-describedby="confirmation-action confirmation-detail confirmation-cost${benefit ? ' confirmation-benefit' : ''}">
    <div class="confirmation-summary">
      <span class="confirmation-art" aria-hidden="true">${illustration}</span>
      <div><strong id="confirmation-action">${verb}${escape(subject)}</strong>
        <p id="confirmation-detail">${escape(detail)}</p><p id="confirmation-cost">${escape(cost)}</p>
        ${benefit ? `<div id="confirmation-benefit">${benefit.split(' · ').map(part => `<span>${escape(part)}</span>`).join('')}</div>` : ''}</div>
    </div>
    <div class="confirmation-controls">
      <button type="button" class="primary" data-cmd="confirm-action"${busy ? ' disabled' : ''}>确认${verb}</button>
      <button type="button" data-cmd="cancel-confirmation"${busy ? ' disabled' : ''}>取消</button>
    </div></section>`
}

function rollButtons(s, selected, human, busy, playback) {
  const p = s.players[s.active]
  const normal = s.effect === 0
  const nextDie = human && normal && !p.used[selected] ? selected : -1
  const dice = p.dice
    .map((v, i) => {
      const featured = playback?.stage !== 'plan' && playback?.next.log.at(-1)[5].die === i
      const chosen = i === nextDie || featured
      const locked = !human || !!p.used[i] || !normal || busy
      const label = featured ? (playback.stage === 'result' ? '刚使用' : playback.stage === 'moving' ? '使用中' : '将使用') : p.used[i]
        ? '已用'
        : chosen
          ? '已选中'
          : human && normal
            ? '可选'
            : '未用'
      return (
        '<button class="die-btn' +
        (chosen ? ' chosen' : '') +
        (p.used[i] ? ' spent' : '') +
        '" data-cmd="die:' +
        i +
        '" aria-pressed="' +
        chosen +
        '" aria-label="第 ' +
        (i + 1) +
        ' 枚骰子，' +
        v +
        ' 点，' +
        label +
        '" ' +
        (locked ? 'disabled' : '') +
        '>' +
        die(v) +
        '<span class="die-state">' +
        label +
        '</span></button>'
      )
    })
    .join('')
  return `<div class="dice-group" role="group" aria-label="本轮行动骰">${dice}</div>`
}

export function turn(s, g, selected, human, busy, prompt = '', canUndoRound = false, canUndoStep = false, playback = null, docked = false) {
  const p = s.players[s.active]
  const undoButton = `<div class="undo-tools">
    <button class="undo-round" data-cmd="undo-step" aria-label="撤销上一步" title="撤销上一步（Ctrl / ⌘ + Z）"${canUndoStep ? '' : ' disabled'}>${icon('undo', 16)}<span>撤销一步</span></button>
    <button class="undo-round" data-cmd="undo-round" aria-label="撤回本轮" title="撤回本轮所有玩家已执行的行动"${canUndoRound ? '' : ' disabled'}>${icon('history', 16)}<span>撤回本轮</span></button></div>`
  if (s.finished)
    return (
      '<section id="action-panel" class="panel turn" aria-label="回合行动栏">' +
      panelHeading('crown', '对局已结束') +
      '<div class="turn-inner"><div id="action-step">' +
      (prompt || `<h3>${seatName(s.ranking[0], g)}获胜</h3><button class="primary wide" data-cmd="result">查看终局计分</button>`) +
      '</div></div>' + undoButton + '</section>'
    )

  const normal = s.effect === 0
  const spent = p.used.every(Boolean)
  const nextDie = human && normal && !spent && !p.used[selected] ? selected : -1
  const legal = s.actions.filter((a) => a.die < 0 || a.die === nextDie)
  let kinds
  if (normal && !spent) {
    kinds = ['take', 'place', 'sell', 'workers']
    if (legal.some((a) => a.kind === 'buy')) kinds.push('buy')
    if (legal.some((a) => a.kind === 'hire')) kinds.push('hire')
  } else kinds = [...new Set(legal.map((a) => a.kind))]

  const purchase = purchaseOptions(legal)
  const buttons = kinds
    .map((kind) => {
      const available = legal.some((a) => a.kind === kind)
      const disabled = !human || busy || !available
      let reason = ''
      if (kind === 'place' && human && !available) {
        reason = p.storage.length === 0 ? '预备区为空' : '当前无可建格'
      }
      const glyph =
        { collect: 'ship', buy: purchase.icon, skip: 'arrow', end: 'arrow', copy: 'town', hire: 'workers' }[kind] ||
        kind
      return (
        '<button class="move" data-cmd="kind:' +
        kind +
        '" ' +
        (disabled ? 'disabled ' : '') +
        (reason ? 'title="' + reason + '"' : '') +
        '>' +
        icon(glyph, 18) +
        '<span>' +
        (kind === 'buy' ? purchase.name : actionNames[kind]) +
        (kind === 'hire' ? '<small class="move-reason">1 银币换 2 人</small>' : '') +
        (reason ? '<small class="move-reason">' + reason + '</small>' : '') +
        '</span></button>'
      )
    })
    .join('')
  let instruction
  if (!human) instruction = '对手正在选择行动。'
  else if (busy) instruction = '正在分析可选行动…'
  else if (s.effect === 8) instruction = `白城堡 · 白骰 ${s.white} 点`
  else if (s.effect === 9) instruction = '起重机 · 选效果'
  else if (s.effect) instruction = effectNames[s.effect] + ' · 额外行动'
  else if (spent) instruction = kinds.includes('buy') ? '可以购买地块，或结束回合。' : '可用银币换工人，或结束回合。'
  else if (nextDie < 0) instruction = '请选择可用骰子。'
  else {
    const face = p.dice[nextDie]
    const name = ord[face - 1] + '号仓'
    const capacity = p.storage.length === 3 ? '预备区已满，可替换' : `对应${name}`
    instruction = docked
      ? `<button class="roll-summary s${s.active}" data-cmd="locate:${face}" title="定位到${name}" aria-controls="depot-${face}">
          ${die(face)}<strong>已选 ${face} 点</strong><span>${capacity}</span></button>`
      : `<span class="roll-note">当前骰子 ${face} 点 · </span><button class="depot-link" data-cmd="locate:${face}"
          aria-label="定位到${name}" aria-controls="depot-${face}">对应${name} ${icon('arrow', 12)}</button>`
  }
  const normalStep = `<p class="instruction" role="status">${instruction}</p>
    <div class="moves" role="group" aria-label="回合行动">${buttons}</div>
    <button class="hint" data-cmd="hint" ${!human || busy ? 'disabled' : ''}>${icon(docked ? 'bulb' : 'spark', 15)} ${docked ? '行动建议' : '获取行动建议'}</button>`
  return `<section id="action-panel" class="panel turn" aria-label="回合行动栏">
    ${docked ? '' : `<div class="turn-dice s${s.active}">
      ${panelHeading('dice', seatName(s.active, g) + '的回合')}
      ${rollButtons(s, selected, human, busy, playback)}
    </div>`}
    <div class="turn-inner"><div id="action-step">${prompt || normalStep}</div></div>${undoButton}</section>`
}
export function shipTrack(s, g, compact = false) {
  const lastSpace = Math.max(...s.players.map(p =>
    s.boards[p.map - 1].filter(cell => cell[3] === 1).length))
  const spaces = Array.from({ length: lastSpace + 1 }, (_, i) => i)
  const lead = s.players[s.track[0]].ships
  const second = s.players[s.track[1]].ships
  const lanes = s.track.map((id, rank) => {
    const p = s.players[id]
    const name = seatName(id, g)
    const gap = lead - p.ships
    const standing = gap ? `落后 ${gap} 格` : rank ? '同格' : lead === second ? '同格先行' : `领先 ${lead - second} 格`
    return `<div class="ship-lane" aria-label="${name}，船轨第 ${p.ships} 格，顺位第 ${rank + 1}">
      <span class="track-name">${name}</span>
      ${spaces.map(i => i === p.ships
        ? `<span class="ship-marker s${id}" data-ship-seat="${id}" title="${name} · ${i} 艘船">${icon('ship', 14)}</span>`
        : '<span class="track-stop"></span>').join('')}<span class="track-gap">${standing}</span></div>`
  }).join('')
  return `<section class="${compact ? 'phase-ship' : 'market-ship'}" aria-label="船轨"><h3>${icon('ship', 15)}船轨 ${compact ? '' : '<small>同格按先后排列</small>'}</h3>
    <div class="ship-track" style="--spaces:${spaces.length}"><div class="ship-lane track-scale"><span></span>${spaces.map(i => '<span>' + i + '</span>').join('')}<span>顺位</span></div>${lanes}</div></section>`
}
function shipSummary(s, g) {
  const markers = s.track.map((id, rank) => {
    const ships = s.players[id].ships
    const label = `${seatName(id, g)}，船轨第 ${ships} 格，顺位第 ${rank + 1}`
    return `<span class="ship-marker s${id}" data-ship-seat="${id}" aria-label="${label}" title="${label}">${icon('ship', 14)}${ships}</span>`
  }).join('')
  return `<span class="ship-track ship-summary">船轨${markers}</span>`
}
function supplyStatus(s, g, compact) {
  return `<button class="text-button supply-status" data-cmd="supply" aria-haspopup="dialog" title="查看投货与顺位" aria-description="查看投货与顺位">
    ${s.white ? `<span class="white-die" aria-label="本轮白骰 ${s.white} 点">白骰${die(s.white, 'mini white-roll')}</span>` : ''}
    ${compact ? shipSummary(s, g) : '<span class="supply-label">投货与顺位</span>' + icon('arrow', 14)}</button>`
}
export function phaseSupply(s) {
  const supply = s.phaseGoods.map((good, i) => {
    const now = i + 1 === s.round
    const status = now ? '本轮' : i + 1 < s.round ? '已投' : '待投'
    return `<li class="${now ? 'supply-now' : i + 1 < s.round ? 'supply-past' : ''}"${now ? ' aria-current="step"' : ''}>
      <small>第 ${i + 1} 轮</small><img src="assets/goods/${good + 1}.webp" alt="${good + 1} 号货物">
      <span>${good + 1}号 ${status}</span></li>`
  }).join('')
  return `<ol class="round-supply">${supply}</ol>`
}
function publicTracks(s, g, trackView) {
  const preview = s.round < 5 ? '<button data-cmd="phase-dice" aria-haspopup="dialog">预看骰子 ›</button>' : '<strong>末轮</strong>'
  const goods = s.phaseGoods.map((good, i) =>
    `<span class="${i + 1 < s.round ? 'past' : ''}"${i + 1 === s.round ? ' aria-current="step"' : ''} aria-label="第 ${i + 1} 轮投 ${good + 1} 号货物">
      <img src="assets/goods/${good + 1}.webp" alt="">${good + 1}</span>`).join('')
  return `<div class="public-tracks">${g.count > 2 && trackView === 'full' ? shipTrack(s, g) : ''}
    <div class="phase-line"><button data-cmd="supply" aria-haspopup="dialog">${phases[s.phase - 1]} 投货${goods}</button>
      ${preview}</div>
    <section aria-label="本阶段投货"><h3>${icon('box', 15)}${phases[s.phase - 1]} 阶段投货 <small>本轮投入 ${s.white} 号仓</small>${preview}</h3>${phaseSupply(s)}</section></div>`
}
export function market(s, selected, human, method, g, trackView = 'full') {
  const hints = decisionHints(s, selected, human, -1, method === 'buy')
  const actions =
    human && !s.finished
      ? s.actions.filter((a) => a.die < 0 || a.die === selected)
      : []

  function tilesIn(depot) {
    const tiles = s.depots[depot]
    const pairedDepot = depot < 6 && s.players.length === 2
    if (!tiles.length && !pairedDepot) {
      return (
        '<span class="depot-empty">' +
        (depot === 6 ? '已售罄' : '地块已取空') +
        '</span>'
      )
    }
    const pieces = tiles
      .map((t, index) => {
        if (t.color === 6 && tiles[index - 1]?.color === 6) return ''
        const name = t.color === 6 ? t.name + ' ×' + (tiles.length - index) : t.name
        const choices = depotTileActions(s, selected, depot, index, method)
        const available = choices.length > 0
        const preview = human && available ? ` draggable="true" data-forecast="${choices[0]}"` : ''
        const quiet = human && !s.finished && !available
        const label =
          (depot === 6 ? '黑市' : depot + 1 + ' 号货仓') + ' · ' + name
        return `<button class="market-tile${quiet ? ' inspect-only' : ''}" data-cmd="depot:${depot}:${index}"
        ${tileHelp(t, label)}${preview}>
        <span class="tile">${art(t)}</span><small>${escape(name)}</small>
      </button>`
      })
      .join('')
    const vacant = '<span class="depot-vacant" role="img" aria-label="空地块槽"></span>'
    return pieces + (pairedDepot ? vacant.repeat(Math.max(0, 2 - tiles.length)) : '')
  }

  function cargoIn(depot) {
    const cargo = s.depotGoods[depot]
    const tags = cargo.map((n, i) => (n ? goodTag(i, n, true) : '')).join('')
    if (!tags) return ''
    const canLoad = actions.some((action) =>
      loadsFrom(action, depot, s.depotGoods),
    )
    if (!canLoad)
      return `<button class="depot-goods" data-cmd="explain-cargo:${depot}" data-total="${total(cargo)}"
        aria-label="查看 ${depot + 1} 号仓的货物，共 ${total(cargo)} 枚" aria-haspopup="dialog"><span class="cargo-label">货物</span>${tags}</button>`
    const stacks = cargo.map((count, good) => {
      if (!count) return ''
      const available = actions.some(action => loadsFrom(action, depot, s.depotGoods) && (action.mask & (1 << good)))
      return `<button data-cmd="cargo:${depot}:${good}"${available ? '' : ' disabled'}>${goodTag(good, count, true)}</button>`
    }).join('')
    return `<div class="depot-goods load-cargo"><button class="cargo-label" data-cmd="cargo:${depot}" aria-label="从 ${depot + 1} 号货仓装载货物">
      ${icon('ship', 14)} 装货</button>${stacks}</div>`
  }

  function depotLabel(depot, hint) {
    if (hint.sameFace) return '同点'
    if (hint.tone === 'adjust') return `耗 ${hint.workers} 工人`
    if (hint.tone === 'ready') {
      if (hints.mode === 'die') return '免工调点'
      if (hints.mode === 'purchase') return '可购买'
      if (s.effect === 7) return ''
      return '可领取'
    }
    if (
      method !== 'take' &&
      depot < 6 &&
      actions.some((a) => a.depot === depot && a.kind === 'buy')
    )
      return '可购买'
    return ''
  }

  const depots = s.depots
    .slice(0, 6)
    .map((tiles, depot) => {
      const hint = hints.depots[depot]
      const tone = hint.sameFace ? 'match' : hint.tone
      const label = depotLabel(depot, hint)
      const compact = label.replace(/耗 (\d+) 工人/, '−$1工').replace('免工调点', '免工')
      const status = label ? `<span class="depot-status" data-short="${compact}">${label}</span>` : ''
      const name = ord[depot] + '号仓'
      return `<section class="depot depot-${tone}" aria-label="${name}" id="depot-${depot + 1}" tabindex="-1">
      <div class="depot-id">${die(depot + 1, 'mini')}<strong data-number="${depot + 1}">${name}</strong>${status}</div>
      <div class="depot-tiles" data-stock="${tiles.length}">${tilesIn(depot)}</div>${cargoIn(depot)}
    </section>`
    })
  const rows = [depots.slice(0, 3), depots.slice(3)]
    .map((row) => `<div class="depot-row">${row.join('')}</div>`)
    .join('')
  const canBuyBlack =
    method !== 'take' && actions.some((a) => a.kind === 'buy' && a.depot === 6)
  const blackPrice = canBuyBlack ? '可购买 · 2 银币 / 块' : '2 银币 / 块'
  return (
    `<section class="panel market" data-decision="${hints.mode}" data-players="${s.players.length}">` +
    panelHeading(
      'sell',
      '公共货仓',
      `<div class="market-tools">
        <span class="lookup-help" role="status">点六角地块看效果</span>
        <button class="lookup" type="button" aria-pressed="false" aria-description="开启后点选地块查看效果，不会拿取或建造">
          ${icon('book', 16)}<span>查看地块效果</span></button>
        ${trackView === 'status' ? '<button class="text-button" data-cmd="supply" aria-haspopup="dialog">投货与顺位</button>' : supplyStatus(s, g, trackView === 'market')}
      </div>`,
    ) +
    '<div class="depot-area">' + (g ? publicTracks(s, g, trackView) : '') + '<div class="depots">' +
    rows +
    '</div></div>' +
    `<section class="black-market${s.depots[6].some(t => t.color === 6) ? ' with-inn' : ''}" aria-label="黑市">
      <div class="black-label">${icon('silver', 16)}<strong>黑市</strong><small>${blackPrice}</small></div>
      <div class="depot-tiles">${tilesIn(6)}</div>
    </section></section>`
  )
}
export { goodTag, total }
