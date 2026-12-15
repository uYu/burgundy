import { createServer } from 'node:http'
import { execFile } from 'node:child_process'
import { readFile } from 'node:fs/promises'
import { extname, resolve, sep } from 'node:path'
import { build, root } from './build.mjs'

const binary = build()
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
    mode = 0,
    level = 1,
    duelSearch,
    maps,
    castles,
  } = JSON.parse(body)
  if (
    !integer(count, 2, 4) ||
    !integer(seed, 0, 4294967295) ||
    !integer(mode, 0, 2) ||
    !integer(level, 0, count === 2 ? 4 : 2) ||
    (duelSearch !== undefined && (count !== 2 || !['v1', 'v2', 'v3', 'v0.4', 'v0.4-deeper', 'v0.5', 'v0.6', 'v0.7', 'v4'].includes(duelSearch))) ||
    (duelSearch === 'v0.4-deeper' && level !== 2) ||
    !Array.isArray(history) ||
    history.length > 2000 ||
    !history.every((n) => integer(n, 0, 100000))
  )
    throw Error('对局参数有误。')
  let config = [0]
  if (maps !== undefined || castles !== undefined) {
    if (
      !Array.isArray(maps) ||
      !Array.isArray(castles) ||
      maps.length !== count ||
      castles.length !== count ||
      !maps.every((n) => integer(n, 1, 9)) ||
      !castles.every((n) => integer(n, count === 2 ? -2 : -1, 36))
    )
      throw Error('版图或起始城堡参数错误。')
    config = [1, ...maps, ...castles]
  }
  const input =
    [count, seed, mode, level, history.length, ...history, ...config].join(
      ' ',
    ) + '\n'
  const searchArgs = duelSearch === 'v0.4-deeper'
    ? ['--duel-search', 'v0.4', '--duel-deeper']
    : duelSearch ? ['--duel-search', duelSearch] : []
  return new Promise((resolve, reject) => {
    const child = execFile(
      binary,
      searchArgs,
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
if (!integer(port, 1, 65535)) throw Error('端口无效。')
server.on('error', (e) => {
  console.error(e.message)
  process.exitCode = 1
})
server.listen(port, '127.0.0.1', () =>
  console.log('勃艮第城堡  http://127.0.0.1:' + port),
)
