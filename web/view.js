import { decisionHints, depotTileActions, loadsFrom } from './decision.js'
import { icon } from './icons.js'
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
  ][t.color]
  const base =
    '<img class="tile-art" src="assets/tiles/' + key + '.webp" alt="">'
  if (t.color !== 5 || ![6, 15, 26].includes(t.kind)) return base
  // Three icons changed between the original rules and the Special Edition.
  const symbols =
    t.kind === 6
      ? '<rect x="15" y="87" width="111" height="38" rx="9" fill="#efc736"/><circle cx="39" cy="105" r="13" fill="#d2cbc0" stroke="#574e47" stroke-width="2"/><text x="39" y="111">2</text><text x="72" y="112">→</text><path d="m102 90 13 7v15l-13 8-13-8V97z" fill="#b78d51" stroke="#503c25" stroke-width="2"/>'
      : '<rect x="39" y="97" width="17" height="18" rx="2" fill="#791e17"/><text x="47.5" y="112.5" fill="#fff2d3">' +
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
  ' 点">' +
  Array.from(
    { length: 9 },
    (_, i) => '<i class="' + (pips[v].includes(i) ? 'pip' : '') + '"></i>',
  ).join('') +
  '</span>'
const total = (a) => a.reduce((x, y) => x + y, 0)
function goodTag(i, n) {
  const face = i + 1
  const label = `${face} 号货物，共 ${n} 枚`
  return `<span class="good-tag" data-good="${i}" role="img" aria-label="${label}" title="${label}">
    <img class="good-face" src="assets/goods/${face}.webp" width="96" height="96" alt="">
    <span class="good-type" aria-hidden="true">${face}号</span><b aria-hidden="true">×${n}</b>
  </span>`
}
export function hero(s, g) {
  return (
    '<section class="hero"><div class="hero-copy"><div class="phase-kicker"><i></i>PHASE ' +
    phases[s.phase - 1] +
    '<i></i></div><h1>' +
    (s.finished ? '公国终局' : '第' + ord[s.phase - 1] + '阶段') +
    '</h1><div class="hero-meta">' +
    icon('flag', 15) +
    ' ' +
    g.count +
    ' 人对局 <span>·</span> 第 ' +
    s.round +
    ' / 5 轮</div></div><div class="phase-track" aria-label="阶段进度">' +
    phases
      .map(
        (p, i) =>
          '<b class="' +
          (i === s.phase - 1 ? 'current' : i < s.phase - 1 ? 'past' : '') +
          (i === s.phase - 1 ? '" aria-current="step">' : '">') +
          p +
          '</b>',
      )
      .join('') +
    '</div></section>'
  )
}
export function seats(s, g, viewedSeat) {
  const shields = ['castle', 'wheat', 'ship', 'crown']
  const buttons = s.players.map((p, i) => {
    const viewing = i === viewedSeat
    const name = seatName(i, g)
    const subtitle = viewing
      ? icon('check', 12) + '正在查看'
      : '查看领地' + icon('arrow', 13)
    const dice = p.dice
      .map((v, j) => die(v, 'mini' + (p.used[j] ? ' used' : '')))
      .join('')
    return `<button class="seat${viewing ? ' watch' : ''}" data-cmd="seat:${i}"
      aria-pressed="${viewing}" aria-controls="estate-panel"${i === s.active && !s.finished ? ' aria-current="true"' : ''}
      title="查看${name}的领地、地块与货物">
      <span class="seat-shield s${i}">${icon(shields[i], 22)}</span>
      <span class="seat-name"><strong>${name}</strong> <small>${i < g.humans ? '玩家' : 'AI'}</small>
        <em class="seat-link">${subtitle}</em></span>
      <span class="seat-dice" title="本轮骰子">${dice}</span>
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
  return `aria-label="${name}" data-tile-name="${escape(tile.name)}" aria-description="${escape(tile.desc)}"`
}
export function board(
  s,
  seat,
  activeDie,
  human,
  readOnly = false,
  selectedStorage = -1,
  placement = null,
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
    ['match', '同骰点'],
    ['ready', '可直接建造'],
    ['adjust', '调点所需工人数'],
  ].filter(([tone]) =>
    cells.some((hint) =>
      tone === 'match' ? hint.sameFace : hint.tone === tone,
    ),
  )
  const help = keys.length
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
      const action =
        hint.tone === 'adjust'
          ? '花费 ' + hint.workers + ' 名工人可建造'
          : descriptions[hint.tone]
      const title = [
        preview
          ? `待确认建造「${preview.name}」`
          : t
            ? t.name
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
        'data-cmd="cell:' +
        i +
        '" ' +
        tileHelp(readOnly ? null : t, title) +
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
  const resources = readOnly
    ? ''
    : `<div class="map-resources" aria-label="领地资源">
    <div class="map-resource workforce">${icon('workers', 22)}<span>工人</span><b>${p.workers}</b></div>
    <div class="map-resource treasury">${icon('silver', 22)}<span>银币</span><b>${p.silver}</b></div>
  </div>`
  return (
    '<div class="map"' +
    (readOnly ? '' : ' id="estate-map"') +
    '>' +
    resources +
    '<span class="map-number">Nº ' +
    String(p.map).padStart(2, '0') +
    `</span><span class="compass" aria-hidden="true">N<span>✧</span></span><div class="hexmap${selectedTile ? ' placing' : ''}">` +
    hexes +
    '</div></div>' +
    help
  )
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
) {
  const p = s.players[view],
    num = p.estate.filter(Boolean).length
  const acting = human && view === s.active && !s.finished
  const held = Array.from({ length: 3 }, (_, i) => {
    const t = p.storage[i]
    if (!t)
      return '<div class="reserve-space vacant"><span class="reserve-socket" aria-hidden="true"></span><span>空位</span></div>'
    const selected = acting && selectedStorage === i
    const toggle = acting
      ? `aria-pressed="${selected}" aria-controls="estate-map"`
      : ''
    const target = acting && reserveTargets.includes(i)
    return `<button class="reserve-space stored${target ? ' available-slot' : ''}" data-cmd="storage:${i}" ${tileHelp(t, t.name)} ${toggle}>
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
  const legend = colors
    .map(
      (name, i) =>
        `<span><i class="c${i}">${icon(terrainIcons[i], 14)}</i>${name}</span>`,
    )
    .join('')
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
  return `<section id="estate-panel" data-view-seat="${view}" class="panel estate" tabindex="-1" aria-label="${title}">
    ${panelHeading('castle', title, meta)}
    <div class="estate-board">
      <div class="legend" aria-label="领地地形">${legend}</div>
      ${board(s, view, activeDie, human, false, selectedStorage, placement)}
    </div>
    <div class="estate-stock"><div class="estate-trays">
      <section id="reserve-tray" tabindex="-1" aria-label="地块预备区">
        <h3>${icon('take', 17)}地块预备区 <small>${p.storage.length} / 3</small></h3>
        <div class="reserve-spaces">${held}</div>
      </section>
      <section class="goods-tray" aria-label="持有货物">
        <h3>${icon('box', 17)}持有货物</h3>
        <div class="goods-stacks">${goodsOnHand || '<span class="no-goods">暂无货物</span>'}</div>
        <p class="trade-totals">已售 ${total(p.sold)} 枚 · 船只 ${p.ships} 艘</p>
      </section>
    </div></div></section>`
}
export const actionNames = {
  take: '拿取地块',
  place: '建造地块',
  sell: '出售货物',
  workers: '招募工人',
  buy: '银币购买',
  collect: '装载货物',
  skip: '放弃奖励',
  end: '结束回合',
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
  const verbs = { take: '拿取', buy: '购买', place: '建造', sell: '出售' }
  const verb = a && verbs[a.kind]
  if (!verb) return ''

  const p = s.players[s.active]
  let subject, illustration, detail
  if (a.kind === 'sell') {
    const quantity = p.goods[a.good]
    subject = `${a.good + 1} 号货物（${quantity} 枚）`
    illustration = goodTag(a.good, quantity)
    const hasKnowledge = (id) =>
      p.estate.some((t) => t?.color === 5 && t.kind === id)
    const gains = [
      `${quantity * s.players.length} 分`,
      `${hasKnowledge(3) ? 2 : 1} 枚银币`,
    ]
    if (hasKnowledge(4)) gains.push('1 名工人')
    detail = '整叠售出可得 ' + gains.join('、')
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
  if (a.kind === 'buy') cost = '支付 2 枚银币'
  else if (a.die >= 0)
    cost = `使用第 ${a.die + 1} 枚骰子（${p.dice[a.die]} 点）`
  else cost = `${effectNames[s.effect]}奖励 · 免用骰子`
  if (a.workers) cost += ` · 花费 ${a.workers} 名工人`

  return `<section class="action-confirmation table-choice" tabindex="-1" role="region" aria-label="行动确认" aria-describedby="confirmation-action confirmation-detail confirmation-cost">
    <div class="confirmation-summary">
      <span class="confirmation-art" aria-hidden="true">${illustration}</span>
      <div><strong id="confirmation-action">${verb}${escape(subject)}</strong>
        <p id="confirmation-detail">${escape(detail)}</p><p id="confirmation-cost">${escape(cost)}</p></div>
    </div>
    <div class="confirmation-controls">
      <button type="button" class="primary" data-cmd="confirm-action"${busy ? ' disabled' : ''}>确认${verb}</button>
      <button type="button" data-cmd="cancel-confirmation"${busy ? ' disabled' : ''}>取消</button>
    </div></section>`
}

export function turn(s, g, selected, human, busy, prompt = '', canUndoRound = false) {
  const p = s.players[s.active]
  const undoButton = `<button class="undo-round" data-cmd="undo-round" aria-label="撤回本轮" title="撤回本轮所有玩家已执行的行动"${canUndoRound ? '' : ' disabled'}>${icon('history', 16)}<span>撤回本轮</span></button>`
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
  } else kinds = [...new Set(legal.map((a) => a.kind))]

  const buttons = kinds
    .map((kind) => {
      const available = legal.some((a) => a.kind === kind)
      const disabled = !human || busy || !available
      let reason = ''
      if (kind === 'place' && human && !available) {
        reason = p.storage.length === 0 ? '预备区为空' : '当前无可建格'
      }
      const glyph =
        { collect: 'ship', buy: 'silver', skip: 'arrow', end: 'arrow' }[kind] ||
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
        actionNames[kind] +
        (reason ? '<small class="move-reason">' + reason + '</small>' : '') +
        '</span></button>'
      )
    })
    .join('')
  const dice = p.dice
    .map((v, i) => {
      const chosen = i === nextDie
      const locked = !human || !!p.used[i] || !normal || busy
      const label = p.used[i]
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
  let instruction
  if (!human) instruction = '对手正在选择行动。'
  else if (s.effect) instruction = effectNames[s.effect] + '效果 · 选择额外行动'
  else if (spent) instruction = '可以购买地块，或结束回合。'
  else if (nextDie < 0) instruction = '请选择可用骰子。'
  else {
    const face = p.dice[nextDie]
    const name = ord[face - 1] + '号仓'
    instruction = `当前骰子 ${face} 点 · <button class="depot-link" data-cmd="locate:${face}"
      aria-label="定位到${name}" aria-controls="depot-${face}">对应${name} ${icon('arrow', 12)}</button>`
  }
  const normalStep = `<p class="instruction" role="status">${instruction}</p>
    <div class="moves" role="group" aria-label="回合行动">${buttons}</div>
    <button class="hint" data-cmd="hint" ${!human || busy ? 'disabled' : ''}>${icon('spark', 15)} 获取行动建议</button>`
  return `<section id="action-panel" class="panel turn" aria-label="回合行动栏">
    <div class="turn-dice">
      ${panelHeading('dice', seatName(s.active, g) + '的回合')}
      <div class="dice-group" role="group" aria-label="本轮行动骰">${dice}</div>
    </div>
    <div class="turn-inner"><div id="action-step">${prompt || normalStep}</div></div>${undoButton}</section>`
}
export function market(s, selected, human, method) {
  const hints = decisionHints(s, selected, human, -1, method === 'buy')
  const actions =
    human && !s.finished
      ? s.actions.filter((a) => a.die < 0 || a.die === selected)
      : []

  function tilesIn(depot) {
    const tiles = s.depots[depot]
    if (!tiles.length) {
      return (
        '<span class="depot-empty">' +
        (depot === 6 ? '已售罄' : '地块已取空') +
        '</span>'
      )
    }
    return tiles
      .map((t, index) => {
        const available =
          depotTileActions(s, selected, depot, index, method).length > 0
        const quiet = human && !s.finished && !available
        const label =
          (depot === 6 ? '黑市' : depot + 1 + ' 号货仓') + ' · ' + t.name
        return `<button class="market-tile${quiet ? ' inspect-only' : ''}" data-cmd="depot:${depot}:${index}"
        ${tileHelp(t, label)}>
        <span class="tile">${art(t)}</span><small>${escape(t.name)}</small>
      </button>`
      })
      .join('')
  }

  function cargoIn(depot) {
    const cargo = s.depotGoods[depot]
    const tags = cargo.map((n, i) => (n ? goodTag(i, n) : '')).join('')
    if (!tags) return ''
    const canLoad = actions.some((action) =>
      loadsFrom(action, depot, s.depotGoods),
    )
    return canLoad
      ? `<button class="depot-goods load-cargo" data-cmd="cargo:${depot}" aria-label="从 ${depot + 1} 号货仓装载货物">
          <span class="cargo-label">${icon('ship', 14)} 装货</span>${tags}
        </button>`
      : `<button class="depot-goods" data-cmd="explain-cargo:${depot}" aria-label="${depot + 1} 号仓的货物，建造船只后可装载"><span class="cargo-label">货物</span>${tags}</button>`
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
      const status = label ? `<span class="depot-status">${label}</span>` : ''
      const name = ord[depot] + '号仓'
      return `<section class="depot depot-${tone}" aria-label="${name}" id="depot-${depot + 1}" tabindex="-1">
      <div class="depot-id">${die(depot + 1, 'mini')}<strong>${name}</strong>${status}</div>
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
      '<button class="text-button" data-cmd="supply" aria-haspopup="dialog">查看投货与顺位 ' +
        icon('arrow', 14) +
        '</button>',
    ) +
    '<div class="depot-area"><div class="depots">' +
    rows +
    '</div></div>' +
    `<section class="black-market" aria-label="黑市">
      <div class="black-label">${icon('silver', 16)}<strong>黑市</strong><small>${blackPrice}</small></div>
      <div class="depot-tiles">${tilesIn(6)}</div>
    </section></section>`
  )
}
export { goodTag, total }
