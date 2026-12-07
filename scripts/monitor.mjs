import { execFile } from 'node:child_process'
import { randomUUID } from 'node:crypto'
import { readFile, rename, writeFile } from 'node:fs/promises'
import { createServer } from 'node:http'
import { extname, resolve, sep } from 'node:path'
import { parseArgs } from 'node:util'
import { build, root } from './build.mjs'

const { values } = parseArgs({ options: {
  port: { type: 'string', default: '5174' },
  games: { type: 'string' },
  match: { type: 'string' },
  'first-seed': { type: 'string' },
  resume: { type: 'string' },
  'view-only': { type: 'boolean', default: false },
} })
const viewOnly = values['view-only']
if (viewOnly && !values.resume) throw Error('只读记分牌需要指定 --resume 进度文件。')
const checkpoint = values.resume
  ? resolve(values.resume) : resolve(root, 'build', 'monitor-' + randomUUID() + '.json')
async function readCheckpoint() {
  if (!values.resume) return null
  try {
    const data = JSON.parse(await readFile(checkpoint, 'utf8'))
    if (!data || typeof data !== 'object' || Array.isArray(data)) throw Error('进度文件格式无效。')
    return data
  } catch (error) {
    if (error.code === 'ENOENT' && !viewOnly) return null
    throw error
  }
}
const saved = await readCheckpoint()
// Older checkpoints record the original 1-second / 96-simulation match starting at seed 1.
const savedMatch = saved?.match ?? 'mcts-budgets'
const savedFirstSeed = saved?.firstSeed ?? 1
const match = values.match ?? savedMatch
const firstSeed = values['first-seed'] === undefined ? savedFirstSeed : Number(values['first-seed'])
if (saved && (match !== savedMatch || firstSeed !== savedFirstSeed))
  throw Error('对赛类型或首个种子与进度文件不一致。')
const matches = {
  'mcts-budgets': [
    { label: '1 秒 MCTS', level: 2, args: [] },
    { label: '96 次 MCTS', level: 2, args: ['--mcts-simulations', '96'] },
  ],
  'value-vs-mcts': [
    { label: '快速价值模型 L3', level: 3, args: [] },
    { label: '1 秒 MCTS L2', level: 2, args: [] },
  ],
}
if (!Object.hasOwn(matches, match)) throw Error('对赛类型无效。')
const engines = matches[match]
const port = Number(values.port)
const totalGames = values.games === undefined ? (saved?.totalGames ?? 20) : Number(values.games)
if (!Number.isInteger(port) || port < 1 || port > 65535) throw Error('端口无效。')
if (!Number.isSafeInteger(totalGames) || totalGames < 2 || totalGames % 2 !== 0)
  throw Error('换座赛的总局数须为正偶数。')
if (!Number.isSafeInteger(firstSeed) || firstSeed < 0 || firstSeed + totalGames / 2 - 1 > 0xffffffff)
  throw Error('比赛种子须在 0 到 4294967295 之间。')
const binary = viewOnly ? resolve(root, 'build', 'burgundy') : build()
const web = resolve(root, 'web')
const board = {
  status: 'waiting',
  totalGames,
  players: engines.map(engine => engine.label),
  wins: [0, 0],
  completed: [],
  current: null,
}

function snapshot(seed, history, move = false, engine = 0) {
  const args = move ? engines[engine].args : []
  const input = [2, seed, move ? 2 : 0, engines[engine].level, history.length, ...history, 0]
  return new Promise((accept, reject) => {
    const child = execFile(
      binary, args, { timeout: 20000, maxBuffer: 8 * 1024 * 1024 },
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

const seatsFor = game => game % 2 === 1 ? [0, 1] : [1, 0]
const seedFor = game => firstSeed + Math.floor((game - 1) / 2)

function scoreboardPosition(state, game, seed, seats) {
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
    lastMove: last ? board.players[seats.indexOf(last[0])] + ' · ' + last[4] : '',
    finished: state.finished,
  }
}

const isScore = value => Number.isSafeInteger(value) && value >= 0
const isPair = pair => Array.isArray(pair) && pair.length === 2 && pair.every(isScore)

function roundsOf(record) {
  const rounds = record.roundScores ?? Array(25).fill(null)
  if (!Array.isArray(rounds) || rounds.length !== 25 || !rounds.every(pair => pair === null || isPair(pair)))
    throw Error('进度文件中的轮次比分无效。')
  return rounds.slice()
}

function restoreCheckpoint() {
  if (!saved) return null
  if (!Array.isArray(saved.completed) || saved.completed.length > totalGames)
    throw Error('进度文件中的已赛局数无效。')
  for (const result of saved.completed) {
    const game = board.completed.length + 1
    if (result.game !== game || result.seed !== seedFor(game) || !isPair(result.scores) ||
        (result.winner !== 0 && result.winner !== 1))
      throw Error(`进度文件中第 ${game} 局的结果无效。`)
    const roundScores = roundsOf(result)
    roundScores[24] = result.scores
    board.completed.push({ ...result, roundScores })
    board.wins[result.winner]++
  }
  const current = saved.current
  if (current) {
    const game = board.completed.length + 1
    if (current.game !== game || game > totalGames || current.seed !== seedFor(game) ||
        !Array.isArray(current.history) || !current.history.every(isScore) || current.history.length > 2000)
      throw Error('进度文件中的当前对局无效。')
  }
  if (board.completed.length === totalGames || (viewOnly && !current && board.completed.length)) {
    const last = board.completed.at(-1)
    board.current = {
      ...last, seats: seatsFor(last.game), phase: 5, round: 5, finished: true,
      active: last.active ?? null, steps: last.steps ?? null, lastMove: last.lastMove ?? '',
    }
  }
  return current
}

async function saveCheckpoint(completed, current) {
  const temporary = checkpoint + '.' + process.pid + '.tmp'
  await writeFile(temporary, JSON.stringify({ match, firstSeed, totalGames, completed, current }), 'utf8')
  await rename(temporary, checkpoint)
}

async function runMatch() {
  let resumed = restoreCheckpoint()
  if (viewOnly) {
    if (resumed) {
      const { game, seed, history } = resumed
      const state = await snapshot(seed, history)
      board.current = scoreboardPosition(state, game, seed, seatsFor(game))
    }
    board.status = 'stopped'
    return
  }
  board.status = 'running'
  for (let game = board.completed.length + 1; game <= board.totalGames; game++) {
    const seed = seedFor(game), seats = seatsFor(game)
    const history = resumed?.history ?? []
    resumed = null
    let state = await snapshot(seed, history)
    for (;;) {
      const position = scoreboardPosition(state, game, seed, seats)
      const { roundScores } = position
      if (state.finished) {
        const { scores, active, steps, lastMove } = position
        const winner = seats.indexOf(state.ranking[0])
        const completed = [...board.completed, { game, seed, scores, winner, roundScores, active, steps, lastMove }]
        // Commit result and clear the active history in the same rename. A
        // restart sees either the previous move or this win, never both.
        await saveCheckpoint(completed, null)
        board.completed = completed
        board.current = position
        board.wins[winner]++
        console.log(`第 ${game} 局 ${scores.join(' : ')}，大局 ${board.wins.join(' : ')}`)
        break
      }
      await saveCheckpoint(board.completed, { game, seed, seats, history, roundScores })
      board.current = position
      state = await snapshot(seed, history, true, seats.indexOf(state.active))
      if (state.choice < 0 || state.log.length !== history.length + 1)
        throw Error('引擎未返回有效的行动。')
      history.push(state.choice)
    }
  }
  board.status = 'finished'
}

const types = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.png': 'image/png',
  '.webp': 'image/webp',
  '.svg': 'image/svg+xml',
}
const server = createServer(async (req, res) => {
  if (req.method !== 'GET' && req.method !== 'HEAD')
    return res.writeHead(405, { Allow: 'GET, HEAD' }).end()
  try {
    const path = decodeURIComponent(new URL(req.url, 'http://localhost').pathname)
    if (path === '/api/scoreboard') {
      res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' })
      return res.end(req.method === 'HEAD' ? undefined : JSON.stringify(board))
    }
    const file = resolve(web, '.' + (path === '/' ? '/monitor.html' : path))
    const type = types[extname(file)]
    if (!file.startsWith(web + sep) || !type) return res.writeHead(404).end()
    const contents = await readFile(file)
    res.writeHead(200, { 'Content-Type': type, 'X-Content-Type-Options': 'nosniff' })
    res.end(req.method === 'HEAD' ? undefined : contents)
  } catch (error) {
    res.writeHead(error.code === 'ENOENT' ? 404 : 400).end()
  }
})
server.on('error', error => {
  console.error(error.message)
  process.exitCode = 1
})
server.listen(port, '127.0.0.1', () => {
  console.log('双人换座对测记分牌  http://127.0.0.1:' + port)
  console.log('对赛进度文件  ' + checkpoint)
  runMatch().catch(error => {
    board.status = 'error'
    board.error = error.message
    console.error(error.message)
  })
})
