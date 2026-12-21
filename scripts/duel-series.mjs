import { availableParallelism } from 'node:os'
import { createHash } from 'node:crypto'
import { access, constants, mkdir, readFile, rename, writeFile } from 'node:fs/promises'
import { join, resolve } from 'node:path'
import { isDeepStrictEqual, parseArgs } from 'node:util'
import { build } from './build.mjs'
import { castleOpening, duelPresets, engineSnapshot, openingFor, phaseFiveStarts, scoreboardPosition, seatsFor } from './duel-utils.mjs'

const { values } = parseArgs({ options: {
  dir: { type: 'string' },
  match: { type: 'string', default: 'v0.4-budgets' },
  games: { type: 'string', default: '50' },
  'first-seed': { type: 'string' },
  'phase-five-from': { type: 'string' },
  'left-engine': { type: 'string' },
  'right-engine': { type: 'string' },
  'left-label': { type: 'string' },
  'right-label': { type: 'string' },
  jobs: { type: 'string', default: String(availableParallelism()) },
  simulations: { type: 'string' },
  'budget-ms': { type: 'string' },
} })
if (!values.dir) throw Error('请指定 --dir 保存换座赛棋谱与实时比分。')
const dir = resolve(values.dir)
const totalGames = Number(values.games), firstSeed = Number(values['first-seed'] ?? '140001'), jobs = Number(values.jobs)
if (!Number.isSafeInteger(totalGames) || totalGames < 2 || totalGames % 2 !== 0 ||
    !Number.isSafeInteger(firstSeed) || firstSeed < 0 || firstSeed + totalGames / 2 - 1 > 0xffffffff ||
    !Number.isInteger(jobs) || jobs < 1 || jobs > availableParallelism()) throw Error('局数、种子或并发数无效。')
const compareTurns = values.match === 'v0.4-turns-vs-v0.4'
const compareCastles = values.match === 'v0.4-deeper-castles'
const expertBudgets = values.match === 'v0.4-deeper-expert-budgets'
const knowledgeBudgets = values.match === 'v0.8-2s-vs-v0.4-deeper-1s'
const pair = (knowledgeBudgets ? 'v0.8-vs-v0.4-deeper' : values.match).split('-vs-')
const presets = pair.length === 2 && pair.every(name => duelPresets.has(name))
  ? pair.map(name => duelPresets.get(name)) : null
const source = values['phase-five-from'] === undefined ? undefined : resolve(values['phase-five-from'])
if (source && (!presets || knowledgeBudgets || source === dir || values['first-seed'] !== undefined))
  throw Error('--phase-five-from 仅适用于预设对赛，须使用独立输出目录且不能指定 --first-seed。')
const bothExperts = expertBudgets || Boolean(presets)
const bothDeeper = compareCastles || bothExperts
const deepMatch = /^v0\.4-(deep|deeper)-([12])s-vs-v0\.4$/.exec(values.match)
if (!compareTurns && !bothDeeper && !deepMatch && !['v0.4-budgets', 'v0.5-vs-v0.4', 'v0.6-vs-v0.4', 'v0.7-vs-v0.4'].includes(values.match)) throw Error('对赛类型无效。')
const compareVersions = values.match !== 'v0.4-budgets' && !expertBudgets
const simulations = values.simulations === undefined ? undefined : Number(values.simulations)
const equalMs = values['budget-ms'] === undefined ? undefined : Number(values['budget-ms'])
if (equalMs !== undefined && (!presets || knowledgeBudgets || simulations !== undefined ||
    !Number.isInteger(equalMs) || equalMs < 1 || equalMs > 30000))
  throw Error('等时预算只适用于两种预设之间的对赛，范围为 1–30000 毫秒，不能同时指定模拟次数。')
if ((deepMatch || knowledgeBudgets) && simulations !== undefined) throw Error('逐动作加深对赛按时间分组，不能同时指定固定次数。')
if (simulations !== undefined && (!compareVersions || !Number.isInteger(simulations) || simulations < 1 || simulations > 2147483647))
  throw Error('固定模拟次数只适用于版本对赛，须为正整数。')
const paths = [values['left-engine'], values['right-engine']]
const names = [values['left-label']?.trim(), values['right-label']?.trim()]
const external = [...paths, ...names].some(v => v !== undefined)
if (external && (![...paths, ...names].every(Boolean) || names[0] === names[1]))
  throw Error('双引擎对赛须指定 --left-engine、--right-engine 和不同的 --left-label、--right-label。')
const sha256 = bytes => createHash('sha256').update(bytes).digest('hex')
const binaries = external ? await Promise.all(paths.map(async path => {
  await access(path, constants.X_OK)
  return readFile(path)
})) : null
const binary = external ? resolve(paths[0]) : build()
const versions = presets ? presets.map(p => p.version) : [values.match.split('-')[0], 'v0.4']
const budgets = equalMs ? [equalMs, equalMs] :
  [deepMatch ? Number(deepMatch[2]) * 1000 : compareVersions && !knowledgeBudgets ? 1000 : 2000, 1000]
const depthLabel = deepMatch?.[1] === 'deeper' ? '逐动作加深（复用骰局）' : '逐动作加深'
const labels = external ? names : presets ? presets.map(p => p.label) :
  expertBudgets ? ['高手选址', '高手选址'] : compareCastles ? ['高手选址', '随机选址'] :
  compareTurns ? ['整回合', '逐动作'] : deepMatch ? [depthLabel, 'v0.4 基线'] : versions
const players = labels.map((label, i) => `${label} · ${simulations ? simulations + ' 次' : budgets[i] / 1000 + ' 秒'}`)
const recordSearch = Boolean(compareTurns || deepMatch || bothDeeper)
// Each real action gets its own clock, including follow-up decisions.
const engines = versions.map((version, i) => ({
  level: 2,
  args: [
    '--duel-search', version,
    ...(compareTurns ? ['--duel-horizon', 'tree4', '--search-stats'] : []),
    ...(compareTurns && i === 0 ? ['--duel-turns'] : []),
    ...(presets ? presets[i].flags : bothDeeper ? ['--duel-deeper'] : []),
    ...(bothDeeper || deepMatch ? ['--search-stats'] : []),
    ...(deepMatch && i === 0 ? [`--duel-${deepMatch[1]}`] : []),
    ...(simulations ? ['--fixed-simulations', String(simulations)] : ['--budget-ms', String(budgets[i])]),
  ],
}))
const starts = source && await phaseFiveStarts(binary, source, totalGames / 2)
const finale = presets?.some(p => p.flags.includes('--duel-finale'))
const pure = presets?.some(p => p.flags.includes('--duel-pure'))
const futureTurns = presets?.some(p => p.flags.some(flag =>
  ['--duel-future-turns', '--duel-layered', '--duel-adaptive'].includes(flag)))
const settings = {
  version: versions[0], ...(compareVersions && { opponentVersion: versions[1] }),
  leftSha256: external ? sha256(binaries[0]) : undefined,
  rightSha256: external ? sha256(binaries[1]) : undefined,
  leftLabel: names[0], rightLabel: names[1],
  tuning: presets && (futureTurns || pure || finale || pair.some(name => name.endsWith('-focused') || name.endsWith('-endgame')))
    ? presets.map(p => p.flags.join(' ')).join(' / ') : undefined,
  searchUnit: futureTurns ? 'future-turns' : pure ? 'action' : bothDeeper ? 'deeper-action' :
    compareTurns ? 'turn' : deepMatch ? `${deepMatch[1]}-action` : undefined,
  horizon: finale ? 'phase-five' : recordSearch ? 'tree4' : undefined,
  castleMatch: starts ? 'recorded' : bothExperts ? 'expert-vs-expert' : compareCastles ? 'expert-vs-random' : undefined,
  firstSeed: starts?.[0].seed ?? firstSeed, totalGames, simulations, mapMode: starts ? 'recorded' : 'random',
  phaseFiveFrom: source,
  prefixHash: starts && createHash('sha256').update(JSON.stringify(starts)).digest('hex'),
  ...(!simulations && { budgetMs: budgets[0], opponentBudgetMs: budgets[1] }),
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
  throw Error('目录中已有其他赛制、引擎或标签的比赛。')
// A long series must keep its two builds even when model training or the
// default web build writes a new executable to one of the input paths.
async function freeze(side, bytes) {
  const file = join(dir, side + '-engine')
  try {
    await writeFile(file, bytes, { flag: 'wx', mode: 0o755 })
  } catch (err) {
    if (err.code !== 'EEXIST') throw err
    if (sha256(await readFile(file)) !== settings[side + 'Sha256'])
      throw Error(`比赛目录中的 ${side}-engine 与指定引擎不匹配。`)
  }
  return file
}
const programs = external ? [await freeze('left', binaries[0]), await freeze('right', binaries[1])] : [binary, binary]
const boards = starts ? null : (await engineSnapshot(programs[0], firstSeed, [], {}, engines[0], false)).boards
const wins = [0, 0]
let nextGame = 1, failure
async function play(game) {
  const index = Math.floor((game - 1) / 2)
  const recorded = starts?.[index]
  const seed = recorded?.seed ?? firstSeed + index
  const prefix = recorded?.prefix ?? []
  const seats = seatsFor(game)
  const shared = openingFor(seed, boards, firstSeed)
  const opening = recorded?.opening ?? (bothDeeper ? await castleOpening(programs[0], seed, shared, bothExperts ? 'both' : seats[0]) : shared)
  const file = `game-${String(game).padStart(3, '0')}.json`
  const saved = await load(file)
  if (saved && (!previous || saved.game !== game || saved.seed !== seed ||
      saved.map !== opening.map || saved.castle !== opening.castle ||
      saved.firstSeat !== opening.firstSeat || JSON.stringify(saved.castles) !== JSON.stringify(opening.castles) ||
      !Array.isArray(saved.history) || prefix.some((move, i) => saved.history[i] !== move) ||
      saved.history.length !== saved.steps)) throw Error(`第 ${game} 局存档不匹配。`)
  const history = saved?.history ?? prefix.slice()
  // Keep step indices aligned. Replayed history did not use either engine's budget.
  const times = saved?.times ?? Array(prefix.length).fill(null)
  const searches = recordSearch ? saved?.searches ?? Array(prefix.length).fill(null) : undefined
  if (times.length !== history.length || (searches && searches.length !== history.length))
    throw Error(`第 ${game} 局的搜索统计与棋谱不匹配。`)
  let state = await engineSnapshot(programs[0], seed, history, opening, engines[0], false)
  let side = 0
  while (true) {
    if (external && state.finished) {
      const replay = await engineSnapshot(programs[1 - side], seed, history, opening, engines[1 - side], false)
      if (!replay.finished || !isDeepStrictEqual(replay.ranking, state.ranking) ||
          !isDeepStrictEqual(replay.players, state.players) || !isDeepStrictEqual(replay.log, state.log))
        throw Error(`第 ${game} 局两引擎复盘结果不一致。`)
    }
    const position = scoreboardPosition(state, game, seed, seats, players)
    const winner = state.finished ? seats.indexOf(state.ranking[0]) : undefined
    if (recorded && history.length === prefix.length) position.lastMove = ''
    await persist(file, { ...position, ...opening, winner, prefixLength: recorded?.prefix.length, history, times, searches })
    if (state.finished) {
      wins[winner]++
      console.log(`第 ${game} 局 ${position.scores.join(' ∶ ')}　大局 ${wins.join(' ∶ ')}`)
      return
    }
    if (failure) return
    const start = performance.now()
    side = position.active
    state = await engineSnapshot(programs[side], seed, history, opening, engines[side], true,
      simulations ? 35000 : Math.max(20000, budgets[side] + 5000))
    if (state.choice < 0 || state.log.length !== history.length + 1) throw Error(`第 ${game} 局未返回合法行动。`)
    if (searches) {
      const { elapsedUs, simulations, turnPlan, treeActions, branchingDecisions, turnDepthCounts, opponentTurnPaths,
        nextRoundPaths, nextRoundTurnDepthCounts, thirdRoundPaths, rootMoves, rootVisited,
        thirdRoundCompared, fourthRoundPaths, fourthRoundCompared, fifthRoundPaths, sixthRoundPaths,
        firstReplays, nextRoundCompared, lastTurnChecks, lastTurnImprovements,
        shortChoice, challenger, pairedWorlds, winsGained, winsLost, reusedProjections,
        turnBeamNodes, turnBeamAdded, turnBeamTried, turnBeamLeaders,
        turnExtraNodes, turnExtraTried, turnExtraLeaders,
        lastRollCases, lastRollWeight, lastRollChoices, lastRollWins } = state.searchStats
      if (simulations && (compareTurns && position.active === 0 ? turnPlan[0] !== state.choice : turnPlan.length > 0))
        throw Error(`第 ${game} 局搜索单位与座位不匹配。`)
      searches.push({ side: position.active, elapsedUs, simulations, treeActions, branchingDecisions, turnDepthCounts,
        opponentTurnPaths, nextRoundPaths, nextRoundTurnDepthCounts, thirdRoundPaths,
        thirdRoundCompared, fourthRoundPaths, fourthRoundCompared, fifthRoundPaths, sixthRoundPaths,
        rootMoves, rootVisited, firstReplays, nextRoundCompared, lastTurnChecks, lastTurnImprovements,
        shortChoice, challenger, pairedWorlds, winsGained, winsLost, reusedProjections,
        ...(turnBeamNodes?.[0] && { turnBeamNodes, turnBeamAdded, turnBeamTried, turnBeamLeaders }),
        ...(turnExtraNodes?.[0] && { turnExtraNodes, turnExtraTried, turnExtraLeaders }),
        ...(lastRollCases && { lastRollCases, lastRollWeight, lastRollChoices, lastRollWins }) })
    }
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
