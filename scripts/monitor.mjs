import { engineSnapshot, openingFor, scoreboardPosition, seatsFor } from './duel-utils.mjs'
import { randomUUID } from 'node:crypto'
import { readdir, readFile, rename, writeFile } from 'node:fs/promises'
import { createServer } from 'node:http'
import { extname, resolve, sep } from 'node:path'
import { parseArgs } from 'node:util'
import { build, root } from './build.mjs'

const { values } = parseArgs({ options: {
  port: { type: 'string', default: '5174' },
  games: { type: 'string' },
  match: { type: 'string' },
  maps: { type: 'string' },
  simulations: { type: 'string' },
  'first-seed': { type: 'string' },
  resume: { type: 'string' },
  'view-only': { type: 'boolean', default: false },
  'live-dir': { type: 'string' },
} })
const liveDir = values['live-dir'] && resolve(values['live-dir'])
if (liveDir && (values.resume || values['view-only'])) throw Error('--live-dir 使用独立的实时目录。')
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
const normalizeMatch = name => name.replace(/^v4-/, 'v0.4-')
const savedMatch = normalizeMatch(saved?.match ?? 'mcts-budgets')
const savedFirstSeed = saved?.firstSeed ?? 1
const match = normalizeMatch(values.match ?? (saved ? savedMatch : 'v0.4-vs-v3'))
const mapMode = values.maps ?? (saved ? saved.mapMode ?? 'standard' : match.startsWith('v0.') ? 'random' : 'standard')
if (!['random', 'standard'].includes(mapMode)) throw Error('--maps 可选 random 或 standard。')
if (saved && mapMode !== (saved.mapMode ?? 'standard')) throw Error('地图模式与进度文件不一致。')
const simulations = values.simulations === undefined ? saved?.simulations : Number(values.simulations)
if (simulations !== undefined && (!Number.isInteger(simulations) || simulations < 1 || simulations > 2147483647))
  throw Error('每步模拟次数必须是正整数。')
if (saved && simulations !== saved.simulations) throw Error('每步模拟次数与进度文件不一致。')
const firstSeed = values['first-seed'] === undefined ? savedFirstSeed : Number(values['first-seed'])
if (saved && (match !== savedMatch || firstSeed !== savedFirstSeed))
  throw Error('对赛类型或首个种子与进度文件不一致。')
const duel = (version) => ({
  label: `${version.startsWith('v0.') ? version : version.toUpperCase()} · ${simulations ? simulations + ' 次' : '1 秒'}`,
  level: 2,
  args: ['--duel-search', version, ...(simulations ? ['--fixed-simulations', String(simulations)] : [])],
})
const matches = {
  'v2-vs-v1': [duel('v2'), duel('v1')],
  'v3-vs-v1': [duel('v3'), duel('v1')],
  'v3-vs-v2': [duel('v3'), duel('v2')],
  'v0.4-vs-v1': [duel('v0.4'), duel('v1')],
  'v0.4-vs-v2': [duel('v0.4'), duel('v2')],
  'v0.4-vs-v3': [duel('v0.4'), duel('v3')],
  'v0.5-vs-v0.4': [duel('v0.5'), duel('v0.4')],
  'v0.6-vs-v0.4': [duel('v0.6'), duel('v0.4')],
  'v0.7-vs-v0.4': [duel('v0.7'), duel('v0.4')],
  'mcts-budgets': [
    { label: '1 秒 MCTS', level: 2, args: ['--duel-search', 'v1'] },
    { label: '96 次 MCTS', level: 2, args: ['--duel-search', 'v1', '--mcts-simulations', '96'] },
  ],
  'value-vs-mcts': [
    { label: '快速价值模型 L3', level: 3, args: [] },
    { label: '1 秒 MCTS L2', level: 2, args: ['--duel-search', 'v1'] },
  ],
}
if (!Object.hasOwn(matches, match)) throw Error('对赛类型无效。')
if (simulations && (liveDir || !/^v[\d.]+-vs-v[\d.]+$/.test(match)))
  throw Error('--simulations 仅用于本地双人搜索版本对测。')
const engines = matches[match]
const port = Number(values.port)
const totalGames = values.games === undefined ? (saved?.totalGames ?? (mapMode === 'random' ? 36 : 20)) : Number(values.games)
if (!Number.isInteger(port) || port < 1 || port > 65535) throw Error('端口无效。')
if (!Number.isSafeInteger(totalGames) || totalGames < 2 || totalGames % 2 !== 0)
  throw Error('换座赛的总局数须为正偶数。')
if (!Number.isSafeInteger(firstSeed) || firstSeed < 0 || firstSeed + totalGames / 2 - 1 > 0xffffffff)
  throw Error('比赛种子须在 0 到 4294967295 之间。')
const binary = liveDir ? null : viewOnly ? resolve(root, 'build', 'burgundy') : build()
const web = resolve(root, 'web')
const board = {
  status: 'waiting',
  totalGames,
  players: engines.map(engine => engine.label),
  wins: [0, 0],
  completed: [],
  current: null,
}

let lastProgress, progressAt = Date.now()
async function liveBoard() {
  const manifest = JSON.parse(await readFile(resolve(liveDir, 'match.json'), 'utf8'))
  const files = (await readdir(liveDir)).filter(name => /^game-\d+\.json$/.test(name))
  const games = await Promise.all(files.map(async name => JSON.parse(await readFile(resolve(liveDir, name), 'utf8'))))
  // The per-game files double as checkpoints. The public board only needs the position.
  for (const game of games) {
    delete game.history
    delete game.times
    delete game.searches
  }
  games.sort((a, b) => a.game - b.game)
  const completed = games.filter(game => game.finished)
  const playing = games.filter(game => !game.finished)
  const wins = [0, 0]
  for (const game of completed) ++wins[game.winner]
  const progress = games.reduce((n, game) => n + game.steps, 0) + completed.length
  if (lastProgress !== progress) { lastProgress = progress; progressAt = Date.now() }
  // A mirror can briefly receive the final manifest before its last game file.
  let status = manifest.status === 'finished' && completed.length !== manifest.totalGames ? 'running' : manifest.status
  if (status === 'running' && Date.now() - progressAt > 30000) status = 'delayed'
  return { ...manifest, status, wins, playing, completed, current: playing[0] ?? completed.at(-1) ?? null }
}

function snapshot(seed, history, opening = {}, move = false, engine = 0) {
  return engineSnapshot(binary, seed, history, opening, engines[engine], move, simulations ? 35000 : 20000)
}

const seedFor = game => firstSeed + Math.floor((game - 1) / 2)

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
  await writeFile(temporary, JSON.stringify({ match, mapMode, simulations, firstSeed, totalGames, completed, current }), 'utf8')
  await rename(temporary, checkpoint)
}

async function runMatch() {
  let resumed = restoreCheckpoint()
  const boards = mapMode === 'random' && (!viewOnly || resumed) ? (await snapshot(firstSeed, [])).boards : null
  if (viewOnly) {
    if (resumed) {
      const { game, seed, history } = resumed
      const opening = openingFor(seed, boards, firstSeed)
      const state = await snapshot(seed, history, opening)
      board.current = { ...scoreboardPosition(state, game, seed, seatsFor(game), board.players), ...opening }
    }
    board.status = 'stopped'
    return
  }
  board.status = 'running'
  for (let game = board.completed.length + 1; game <= board.totalGames; game++) {
    const seed = seedFor(game), seats = seatsFor(game)
    const opening = openingFor(seed, boards, firstSeed)
    const history = resumed?.history ?? []
    resumed = null
    let state = await snapshot(seed, history, opening)
    for (;;) {
      const position = { ...scoreboardPosition(state, game, seed, seats, board.players), ...opening }
      const { roundScores } = position
      if (state.finished) {
        const { scores, active, steps, lastMove } = position
        const winner = seats.indexOf(state.ranking[0])
        const completed = [...board.completed, { game, seed, ...opening, scores, winner, roundScores, active, steps, lastMove }]
        // Commit result and clear the active history in the same rename. A
        // restart sees either the previous move or this win, never both.
        await saveCheckpoint(completed, null)
        board.completed = completed
        board.current = position
        board.wins[winner]++
        console.log(`第 ${game} 局 ${scores.join(' : ')}，大局 ${board.wins.join(' : ')}`)
        break
      }
      await saveCheckpoint(board.completed, { game, seed, ...opening, seats, history, roundScores })
      board.current = position
      state = await snapshot(seed, history, opening, true, seats.indexOf(state.active))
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
      const data = liveDir ? await liveBoard() : board
      res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' })
      return res.end(req.method === 'HEAD' ? undefined : JSON.stringify(data))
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
  if (liveDir) { console.log('实时比分目录  ' + liveDir); return }
  console.log('对赛进度文件  ' + checkpoint)
  runMatch().catch(error => {
    board.status = 'error'
    board.error = error.message
    console.error(error.message)
  })
})
