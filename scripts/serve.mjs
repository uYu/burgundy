import { createServer } from 'node:http'
import { execFile } from 'node:child_process'
import { access, constants, readFile } from 'node:fs/promises'
import { extname, resolve, sep } from 'node:path'
import { build, root } from './build.mjs'

const binary = process.env.BURGUNDY_ENGINE || build()
const duelProfiles = [
  ['--wide-5s', '束宽 8 逐条开放', ['--duel-layered', '--duel-last-roll', '--duel-turn-beam', '8', '--duel-turn-pace', '64']],
  ['--pure-5s', '纯 MCTS', ['--duel-pure']],
  ['--adaptive-5s', '动态整回合搜索', ['--duel-adaptive', '--duel-last-roll']],
  ['--deep-5s', '分层深搜', ['--duel-layered', '--duel-last-roll']],
].filter(([flag]) => process.argv.includes(flag))
if (duelProfiles.length > 1) throw Error('只能指定一种双人 5 秒搜索配置。')
const [duelProfile] = duelProfiles
await access(binary, constants.X_OK)
const web = resolve(root, 'web')
const types = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css',
  '.js': 'text/javascript',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.webp': 'image/webp',
  '.svg': 'image/svg+xml',
}
const integer = (n, min, max) => Number.isInteger(n) && n >= min && n <= max

function queryEngine(body) {
  const {
    count,
    seed,
    history,
    classicSteps = 0,
    phaseDice = false,
    mode = 0,
    level = 1,
    maps,
    castles,
    expansions = {},
  } = JSON.parse(body)
  if (
    !integer(count, 2, 4) ||
    !integer(seed, 0, 4294967295) ||
    !integer(mode, 0, 2) ||
    phaseDice !== false ||
    !integer(level, 0, 2) ||
    !Array.isArray(history) ||
    !integer(classicSteps, 0, history.length) ||
    history.length > 2000 ||
    !history.every((n) => integer(n, 0, 100000))
  )
    throw Error('对局参数有误。')
  const modules = ['tiles', 'whiteCastles', 'inns']
  if (!expansions || typeof expansions !== 'object' || Array.isArray(expansions) ||
      Object.entries(expansions).some(([key, on]) => !modules.includes(key) || typeof on !== 'boolean'))
    throw Error('扩展设置无效。')
  const mask = modules.reduce((n, key, i) => n | (expansions[key] ? 1 << i : 0), 0)
  if (maps !== undefined || castles !== undefined) {
    if (
      !Array.isArray(maps) ||
      !Array.isArray(castles) ||
      maps.length !== count ||
      castles.length !== count ||
      !maps.every((n) => integer(n, 1, 18)) ||
      !castles.every((n) => integer(n, count === 2 ? -2 : -1, 36))
    )
      throw Error('版图或起始城堡参数错误。')
  }
  const config = [2, mask, ...(maps ?? Array(count).fill(1)), ...(castles ?? Array(count).fill(-1))]
  const input =
    [count, seed, mode, level, history.length, ...history, ...config].join(
      ' ',
    ) + '\n'
  return new Promise((resolve, reject) => {
    const args = []
    if (mode && level === 2) {
      if (duelProfile && count === 2) args.push('--budget-ms', '5000', ...duelProfile[2])
      else {
        args.push('--budget-ms', '2000')
        if (count === 2) args.push('--duel-shared')
      }
    }
    if (classicSteps) args.push('--classic-steps', String(classicSteps))
    const child = execFile(
      binary, args,
      { timeout: 20000, maxBuffer: 8 * 1024 * 1024 },
      (error, stdout) => {
        if (error) {
          try {
            reject(Error(JSON.parse(stdout).error || '规则引擎执行失败。'))
          } catch {
            reject(Error('规则引擎执行失败。'))
          }
        } else resolve(stdout)
      },
    )
    child.stdin.on('error', () => {})
    child.stdin.end(input)
  })
}
const server = createServer(async (req, res) => {
  try {
    const path = decodeURIComponent(
      new URL(req.url, 'http://localhost').pathname,
    )
    if (path === '/api/game' && req.method === 'POST') {
      if (!req.headers['content-type']?.startsWith('application/json'))
        throw Error('请求格式错误。')
      let body = ''
      for await (const chunk of req) {
        body += chunk
        if (body.length > 20000) throw Error('对局记录过长。')
      }
      const result = await queryEngine(body)
      res.writeHead(200, {
        'Content-Type': 'application/json; charset=utf-8',
        'Cache-Control': 'no-store',
      })
      res.end(result)
      return
    }
    if (req.method !== 'GET' && req.method !== 'HEAD') {
      res.writeHead(405).end()
      return
    }
    const file = resolve(web, '.' + (path === '/' ? '/index.html' : path))
    if (!file.startsWith(web + sep) || !types[extname(file)]) {
      res.writeHead(404).end()
      return
    }
    const buffer = await readFile(file)
    res.writeHead(200, {
      'Content-Type': types[extname(file)],
      'X-Content-Type-Options': 'nosniff',
    })
    res.end(req.method === 'HEAD' ? undefined : buffer)
  } catch (e) {
    const status = e.code === 'ENOENT' ? 404 : 400
    res
      .writeHead(status, { 'Content-Type': 'application/json; charset=utf-8' })
      .end(JSON.stringify({ error: e.message }))
  }
})
const idx = process.argv.indexOf('--port')
const port = Number(idx >= 0 ? process.argv[idx + 1] : process.env.PORT || 5173)
const host = process.env.HOST || '127.0.0.1'
if (!integer(port, 1, 65535)) throw Error('端口无效。')
server.on('error', (e) => {
  console.error(e.message)
  process.exitCode = 1
})
server.listen(port, host, () => {
  const search = duelProfile ? '  双人高级与行动建议 · 每步 5 秒' + duelProfile[1] : ''
  console.log(`勃艮第城堡  http://${host}:${port}${search}`)
})
