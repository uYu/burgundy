import { availableParallelism } from 'node:os'
import { mkdir, readFile, rename, writeFile } from 'node:fs/promises'
import { join, resolve } from 'node:path'
import { parseArgs } from 'node:util'
import { build } from './build.mjs'
import { engineSnapshot, openingFor, scoreboardPosition, seatsFor } from './duel-utils.mjs'

const { values } = parseArgs({ options: {
  dir: { type: 'string' },
  match: { type: 'string', default: 'v0.4-budgets' },
  games: { type: 'string', default: '50' },
  'first-seed': { type: 'string', default: '140001' },
  jobs: { type: 'string', default: String(availableParallelism()) },
} })
if (!values.dir) throw Error('请指定 --dir 保存换座赛棋谱与实时比分。')
const dir = resolve(values.dir)
const totalGames = Number(values.games), firstSeed = Number(values['first-seed']), jobs = Number(values.jobs)
if (!Number.isSafeInteger(totalGames) || totalGames < 2 || totalGames % 2 !== 0 ||
    !Number.isSafeInteger(firstSeed) || firstSeed < 0 || firstSeed + totalGames / 2 - 1 > 0xffffffff ||
    !Number.isInteger(jobs) || jobs < 1 || jobs > availableParallelism()) throw Error('局数、种子或并发数无效。')
if (!['v0.4-budgets', 'v0.5-vs-v0.4'].includes(values.match)) throw Error('对赛类型无效。')
const binary = build()
const compareVersions = values.match === 'v0.5-vs-v0.4'
const versions = [compareVersions ? 'v0.5' : 'v0.4', 'v0.4']
const budgets = [compareVersions ? 1000 : 2000, 1000]
const players = versions.map((version, i) => `${version} · ${budgets[i] / 1000} 秒`)
const engines = versions.map((version, i) => ({ level: 2, args: ['--duel-search', version, '--budget-ms', String(budgets[i])] }))
const settings = {
  version: versions[0], ...(compareVersions && { opponentVersion: versions[1] }),
  firstSeed, totalGames, budgetMs: budgets[0], opponentBudgetMs: budgets[1], mapMode: 'random',
}
const manifest = { ...settings, players, jobs }
await mkdir(dir, { recursive: true })

async function load(name) {
  try {
    return JSON.parse(await readFile(join(dir, name), 'utf8'))
  } catch (err) {
    if (err.code === 'ENOENT') return null
    throw err
  }
}
async function persist(name, data) {
  const file = join(dir, name)
  const temp = file + '.' + process.pid + '.tmp'
  await writeFile(temp, JSON.stringify(data))
  await rename(temp, file)
}
const previous = await load('match.json')
if (previous && Object.keys(settings).some(k => previous[k] !== settings[k]))
  throw Error('目录中已有其他赛制的比赛。')
const { boards } = await engineSnapshot(binary, firstSeed, [], {}, engines[0], false)
const wins = [0, 0]
let nextGame = 1, failure
async function play(game) {
  const seed = firstSeed + Math.floor((game - 1) / 2)
  const seats = seatsFor(game)
  const opening = openingFor(seed, boards, firstSeed)
  const file = `game-${String(game).padStart(3, '0')}.json`
  const saved = await load(file)
  if (saved && (!previous || saved.game !== game || saved.seed !== seed ||
      saved.map !== opening.map || saved.castle !== opening.castle || !Array.isArray(saved.history) ||
      saved.history.length !== saved.steps)) throw Error(`第 ${game} 局存档不匹配。`)
  const history = saved?.history ?? []
  const times = saved?.times ?? []
  let state = await engineSnapshot(binary, seed, history, opening, engines[0], false)
  while (true) {
    const position = scoreboardPosition(state, game, seed, seats, players)
    const winner = state.finished ? seats.indexOf(state.ranking[0]) : undefined
    await persist(file, { ...position, ...opening, winner, history, times })
    if (state.finished) {
      wins[winner]++
      console.log(`第 ${game} 局 ${position.scores.join(' ∶ ')}　大局 ${wins.join(' ∶ ')}`)
      return
    }
    if (failure) return
    const start = performance.now()
    state = await engineSnapshot(binary, seed, history, opening, engines[position.active], true)
    if (state.choice < 0 || state.log.length !== history.length + 1) throw Error(`第 ${game} 局未返回合法行动。`)
    history.push(state.choice)
    times.push(Math.round(performance.now() - start))
  }
}
async function worker() {
  try {
    while (!failure && nextGame <= totalGames) await play(nextGame++)
  } catch (error) {
    failure ??= error
  }
}
await persist('match.json', { ...manifest, status: 'running' })
console.log(`${players.join(' vs ')}，共 ${totalGames} 局，${jobs} 路并发。进度保存在 ${dir}`)
await Promise.all(Array.from({ length: Math.min(jobs, totalGames) }, worker))
await persist('match.json', { ...manifest, status: failure ? 'error' : 'finished', error: failure?.message })
if (failure) throw failure
