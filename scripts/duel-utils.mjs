import { execFile } from 'node:child_process'
import { createHash } from 'node:crypto'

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
  const { map, castle } = opening
  const config = map ? [1, map, map, castle, castle] : [0]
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
    phase: state.phase,
    round: state.round,
    active: seats.indexOf(state.active),
    steps: state.log.length,
    lastMove: last ? players[seats.indexOf(last[0])] + ' · ' + last[4] : '',
    finished: state.finished,
  }
}
