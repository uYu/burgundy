import { icon } from './icons.js'
import { escape, phases, seatName, total } from './view.js'

const sources = ['区域面积', '阶段奖励', '颜色奖励', '牲畜', '瞭望塔', '出售货物']

function actionPoints(state, [seat, , , gain, , info]) {
  const { area, phase, color, cell, kind } = info
  const extra = gain - area - phase - color
  const animal = kind === 'place' && state.players[seat].estate[cell]?.color === 3
  return [area, phase, color, animal ? extra : 0,
    (kind === 'place' && !animal) || kind === 'copy' ? extra : 0, kind === 'sell' ? extra : 0]
}

export function scoreDetail(state, entry) {
  if (!entry[3] || !entry[5]) return ''
  return actionPoints(state, entry)
    .map((amount, index) => amount && `${sources[index]} +${amount}`)
    .filter(Boolean).join(' · ')
}

export function scoreSheet(state, game) {
  const { finished, players, ranking, track, log } = state
  const seats = finished ? ranking : players.map((_, seat) => seat)
  const names = seats.map(seat => seatName(seat, game))
  const records = seats.map(seat => {
    const player = players[seat]
    const moves = log.filter(entry => entry[0] === seat && entry[3])
    const bySource = sources.map(() => 0)
    for (const move of moves)
      actionPoints(state, move).forEach((points, index) => { bySource[index] += points })
    const bonus = finished ? player.finalPoints : player.projectedPoints
    const earned = finished ? player.score - total(bonus) : player.score
    return { player, moves, bySource, bonus, earned, seat }
  })
  const row = (name, rule, value, style = '') =>
    `<tr class="${style}"><th scope="row">${name}${rule ? `<small>${rule}</small>` : ''}</th>${
      records.map(record => `<td${style === 'score-total' ? ` data-result-seat="${record.seat}"` : ''}>${value(record)}</td>`).join('')
    }</tr>`
  const { inns, tiles } = state.expansions || {}
  const rules = ['填满 N 格区域得 1 + 2 + … + N 分' + (inns ? '，有客栈且不足 8 格时多算 1 格' : ''),
    '每完成一区，A 至 E 依次加 10、8、6、4、2 分',
    `同色全满，首位 +${players.length + 3}，第二位 +${players.length}`,
    '同牧场同种每只 1 分，知识 7 每块另加 1 分' + (tiles ? '。鹅可配任一种，放鹅时取最高分' : ''),
    tiles ? '每次建造或复制效果得 4 分' : '每座 4 分', `每枚 ${players.length} 分`]
  const header = finished
    ? `<div class="score-winner">${icon('crown', 24)} ${names[0]}获胜 · ${records[0].player.score} 分</div>`
    : '<p class="score-note">当前得分只含已完成的行动。下方试算按现有库存和知识计算，不含未来矿山收入。</p>'
  const knowledge = records.map(({ player }, index) => player.estate
    .filter(tile => tile?.color === 5 && ((tile.kind >= 15 && tile.kind <= 26) || tile.kind === 29))
    .sort((left, right) => left.kind - right.kind)
    .map(tile => `<li><strong>${names[index]} · 知识 ${tile.kind}</strong>
      <span>${escape(tile.desc)}</span><b>+${player.knowledgeScores[tile.kind]} 分</b></li>`).join('')).join('')
  const receipts = records.map(({ moves, earned }, index) => {
    if (!moves.length) return ''
    return `<details class="score-receipts"><summary>${names[index]}的得分记录 · ${moves.length} 次，共 ${earned} 分</summary>
      <ol>${moves.reverse().map(entry => `<li><strong>${phases[entry[1] - 1]} · 第 ${entry[2]} 轮</strong>
        <span>${escape(entry[4])}<small>${scoreDetail(state, entry)}</small></span><b>+${entry[3]} 分</b></li>`).join('')}</ol></details>`
  }).join('')
  const tiebreak = finished && records.some(({ player }, index) => player.score === records[index-1]?.player.score)
  return `${header}<table class="score-table"><thead><tr><th>计分项目</th>${names.map((name, index) =>
    `<th scope="col">${finished ? `<small>第 ${index + 1} 名</small>` : ''}${name}</th>`).join('')}</tr></thead>
    <tbody>${sources.map((name, index) => row(name, rules[index], record => record.bySource[index])).join('')}
    ${row(finished ? '对局得分' : '当前得分', '', record => record.earned, 'score-subtotal')}
    <tr><th class="score-section" colspan="${seats.length + 1}">${finished ? '终局加分 · 已含最后一次矿山收入' : '终局试算 · 尚未计入当前得分'}</th></tr>
    ${row('余货', '每枚 1 分', record => record.bonus[0])}
    ${row('银币', '每枚 1 分', record => record.bonus[1])}
    ${row('工人', '每 2 人 1 分，余下 1 人不计分', record => `${record.bonus[2]}<small>（${record.player.workers} 人）</small>`)}
    ${row('知识', '按已建的计分知识逐块结算' + (tiles ? '。每座起重机仅计一次，归入编号最小的适用建筑知识' : ''), record => record.bonus[3])}
    ${row(finished ? '终局加分合计' : '试算加分', '', record => '+' + total(record.bonus), 'score-subtotal')}
    ${row(finished ? '最终得分' : '按现状合计', '', record => record.earned + total(record.bonus), 'score-total')}
    ${tiebreak ? row('领地空格', '', record => record.player.estate.filter(tile => !tile).length) +
      row('船轨顺位', '', record => track.indexOf(record.seat) + 1) : ''}
    </tbody></table>
    ${finished ? '<p class="score-note">同分时，领地空格较多者胜。空格数也相同时，船轨顺位较晚者胜。</p>' : ''}
    ${knowledge ? `<h3>知识逐块计分</h3><ul class="score-knowledge">${knowledge}</ul>` : ''}
    ${receipts || '<p class="score-note">获得第一笔分数后，这里会列出逐步得分记录。</p>'}
    ${finished ? '<button class="primary wide" data-cmd="new">开始新对局</button>' : ''}`
}
