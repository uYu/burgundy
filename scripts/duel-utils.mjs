import { execFile } from 'node:child_process'
import { createHash } from 'node:crypto'
import { readdir, readFile } from 'node:fs/promises'
import { join } from 'node:path'

// Explicit versions keep paired experiments independent of the web default.
const focused = ['--duel-width-pct', '60', '--duel-exploration-pct', '80',
  '--duel-reveal-min', '4', '--duel-fresh-every', '6']
export const duelPresets = new Map([
  ['v0.4-deeper', { version: 'v0.4', label: 'v0.4 逐动作加深', flags: ['--duel-deeper'] }],
  ['v0.4-focused', { version: 'v0.4', label: 'v0.4 适度深搜', flags: ['--duel-deeper', ...focused] }],
  ['v0.8', { version: 'v0.8', label: 'v0.8 知识估值', flags: [] }],
  ['catboost', { version: 'catboost', label: 'CatBoost 树模型', flags: [] }],
  ['catboost-pure', { version: 'catboost', label: '纯 MCTS', flags: ['--duel-pure'] }],
  ['catboost-focused', { version: 'catboost', label: 'CatBoost 适度深搜', flags: focused }],
  ['catboost-turns', { version: 'catboost', label: 'CatBoost 跨轮整回合', flags: ['--duel-future-turns'] }],
  ['catboost-combined', { version: 'catboost', label: 'CatBoost 跨轮整回合＋适度深搜',
    flags: ['--duel-future-turns', ...focused] }],
  ['catboost-layered', { version: 'catboost', label: 'CatBoost 分层深搜', flags: ['--duel-layered'] }],
  ['catboost-layered-review', { version: 'catboost', label: 'CatBoost 分层深搜＋末轮骰局复核',
    flags: ['--duel-layered', '--duel-last-roll'] }],
  ['catboost-double8', { version: 'catboost', label: '分层版 · 下一轮双方 8 条全开',
    flags: ['--duel-layered', '--duel-last-roll', '--duel-turn-beam', '8', '--duel-turn-pace', 'all', '--duel-next-round-only'] }],
  ...[4, 8].map(width => [`catboost-all${width}`, {
    version: 'catboost', label: `分层版 · 束宽 ${width} 全开放`,
    flags: ['--duel-layered', '--duel-last-roll', '--duel-turn-beam', String(width), '--duel-turn-pace', 'all'],
  }]),
  ...[8, 16].flatMap(width => {
    const flags = ['--duel-layered', '--duel-last-roll', '--duel-turn-beam', String(width)]
    return [
      [`catboost-wide${width}`, { version: 'catboost', label: `分层版 · 束宽 ${width}`, flags }],
      [`catboost-first${width}`, { version: 'catboost', label: `分层版 · 首个整回合 ${width} 条全开`,
        flags: [...flags, '--duel-turn-pace', 'all', '--duel-first-turn-only'] }],
      [`catboost-gradual${width}`, { version: 'catboost', label: `分层版 · 束宽 ${width} 逐条开放`,
        flags: [...flags, '--duel-turn-pace', 'fast'] }],
    ]
  }),
  ...[32, 64].map(n => [`catboost-wide8-step${n}`, {
    version: 'catboost', label: `分层版 · 束宽 8 · 每 ${n} 次开放一条`,
    flags: ['--duel-layered', '--duel-last-roll', '--duel-turn-beam', '8', '--duel-turn-pace', String(n)],
  }]),
  ['catboost-adaptive', { version: 'catboost', label: 'CatBoost 动态整回合', flags: ['--duel-adaptive'] }],
  ['catboost-adaptive-review', { version: 'catboost', label: 'CatBoost 动态整回合＋末轮骰局复核',
    flags: ['--duel-adaptive', '--duel-last-roll'] }],
  ['catboost-endgame', { version: 'catboost', label: 'CatBoost 末轮补算', flags: ['--duel-endgame'] }],
  ['catboost-five', { version: 'catboost', label: 'CatBoost 五轮分差', flags: ['--duel-finale', 'margin'] }],
  ['catboost-wins', { version: 'catboost', label: 'CatBoost 五轮胜率复核', flags: ['--duel-finale', 'wins'] }],
  ['v0.9', { version: 'v0.9', label: 'v0.9 长线规划', flags: [] }],
  ['v0.9-focused', { version: 'v0.9', label: 'v0.9 长线规划＋适度深搜', flags: focused }],
])

// Every nine pairs cover every map. Cycle through each map's shuffled
// starting sites before reusing one. Derive each pair independently of
// game length, skipped games on resume, and which engine takes seat zero.
export function openingFor(seed, boards, firstSeed) {
  if (!boards) return {}
  function shuffled(items, group) {
    const key = item => createHash('sha256').update(`${firstSeed}/${group}/${item}`).digest('hex')
    return items.map(item => [key(item), item]).sort().map(([, item]) => item)
  }
  const pair = seed - firstSeed
  const block = Math.floor(pair / boards.length)
  const map = shuffled(boards.map((_, i) => i + 1), `boards/${block}`)[pair % boards.length]
  const starts = boards[map - 1].flatMap((cell, i) => cell[3] === 0 ? [i] : [])
  const castle = shuffled(starts, `starts/${map}/${Math.floor(block / starts.length)}`)[block % starts.length]
  return { map, castle }
}

export function engineSnapshot(binary, seed, history, opening, engine, move, timeout = 20000) {
  const args = move ? engine.args : []
  const { map, castle, castles = [castle, castle] } = opening
  const config = map ? [1, map, map, ...castles] : [0]
  const input = [2, seed, move ? 2 : 0, engine.level, history.length, ...history, ...config]
  return new Promise((accept, reject) => {
    const child = execFile(
      binary, args, { timeout, maxBuffer: 8 * 1024 * 1024 },
      (err, stdout) => {
        try {
          if (err && !stdout) throw err
          const state = JSON.parse(stdout)
          if (state.error || err) throw Error(state.error || err.message)
          accept(state)
        } catch (error) {
          reject(error)
        }
      },
    )
    child.stdin.on('error', reject)
    child.stdin.end(input.join(' ') + '\n')
  })
}

// Pick one completed game per seed without consulting the winner. Replay
// recorded indices only. Each pair starts before either seat acts in phase 5.
export async function phaseFiveStarts(binary, dir, count) {
  const bySeed = new Map()
  for (const name of await readdir(dir)) {
    if (!/^game-\d+\.json$/.test(name)) continue
    const record = JSON.parse(await readFile(join(dir, name), 'utf8'))
    if (!record.finished) continue
    const { seed, game } = record
    if (!Number.isInteger(seed) || seed < 0 || seed > 0xffffffff || game !== Number(name.slice(5, -5)))
      throw Error(`来源棋谱 ${name} 的种子或局号无效。`)
    if (!bySeed.has(seed) || game < bySeed.get(seed).game) bySeed.set(seed, record)
  }
  if (bySeed.size < count) throw Error(`来源棋谱只有 ${bySeed.size} 个已完赛种子，需要 ${count} 个。`)
  const starts = []
  for (const seed of [...bySeed.keys()].sort((a, b) => a - b).slice(0, count)) {
    const { game, map, castle, castles = [castle, castle], history, seats, scores, roundScores } = bySeed.get(seed)
    if (!Number.isInteger(map) || map < 1 || map > 9 || !Array.isArray(castles) || castles.length !== 2 ||
        !castles.every(c => Number.isInteger(c) && c >= 0 && c < 37) ||
        !Array.isArray(history) || !history.every(i => Number.isSafeInteger(i) && i >= 0) ||
        !Array.isArray(seats) || seats.length !== 2 || !seats.includes(0) || !seats.includes(1))
      throw Error(`来源第 ${game} 局的地图、座位或行动记录无效。`)
    const replay = moves => engineSnapshot(binary, seed, moves, { map, castles }, { level: 2 }, false)
    const full = await replay(history)
    const step = full.log.findIndex(([, phase]) => phase === 5)
    if (!full.finished || step < 1 || seats.some((s, i) => full.players[s].score !== scores?.[i]))
      throw Error(`来源第 ${game} 局复盘结果不匹配。`)
    const prefix = history.slice(0, step)
    const state = await replay(prefix)
    if (state.phase !== 5 || state.round !== 1 || state.active !== state.order[0] ||
        state.effect || state.bought || state.usedKnowledge6 || state.players.some(p => p.used.some(Boolean)) ||
        (roundScores?.[19] && seats.some((s, i) => state.players[s].score !== roundScores[19][i])))
      throw Error(`来源第 ${game} 局未还原到第五阶段开头。`)
    starts.push({ seed, opening: { map, castles, firstSeat: full.log[0][0] }, prefix })
  }
  return starts
}

// Pick the random side's site outside the game RNG. Resolve the engine's
// expert preset by initial turn order, then persist actual sites by seat.
export async function castleOpening(binary, seed, { map, castle }, expertSeat) {
  const castles = [0, 1].map(seat => expertSeat === 'both' || seat === expertSeat ? -2 : castle)
  const initial = await engineSnapshot(binary, seed, [], { map, castles }, { level: 2 }, false)
  for (const [seat, player] of initial.players.entries()) {
    const expected = castles[seat] === -2 ? initial.expertStarts[map - 1][initial.order.indexOf(seat)] : castle
    castles[seat] = player.estate.findIndex(Boolean)
    if (castles[seat] !== expected) throw Error('起始城堡与选址策略不匹配。')
  }
  return { map, castles, firstSeat: initial.active }
}

export const seatsFor = game => game % 2 === 1 ? [0, 1] : [1, 0]
export function scoreboardPosition(state, game, seed, seats, players) {
  const last = state.log.at(-1)
  const scores = seats.map(seat => state.players[seat].score)
  const roundScores = Array(25).fill(null)
  const running = [0, 0]
  let lastRound = 0
  for (const [seat, phase, round, gain] of state.log) {
    // The log names the round before the move, including the move that
    // advances the calendar. This also rebuilds the series after a restart.
    lastRound = (phase - 1) * 5 + round - 1
    running[seats.indexOf(seat)] += gain
    roundScores[lastRound] = [...running]
  }
  // Final scoring pays both players at once; the log records the actor's gain.
  roundScores[lastRound] = scores
  return {
    game, seed, seats, scores, roundScores,
    knowledgeScores: state.finished ? seats.map(seat => state.players[seat].finalPoints[3]) : undefined,
    phase: state.phase,
    round: state.round,
    active: seats.indexOf(state.active),
    steps: state.log.length,
    lastMove: last ? players[seats.indexOf(last[0])] + ' · ' + last[4] : '',
    finished: state.finished,
  }
}
