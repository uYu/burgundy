import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, renameSync, rmSync, statSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { join } from 'node:path'
import { spawnSync } from 'node:child_process'

export const root = fileURLToPath(new URL('../', import.meta.url))
const base = ['cpp/data.cpp', 'cpp/game.cpp', 'cpp/search.cpp', 'cpp/value_features.cpp', 'cpp/value_model.cpp']
function run(command, args) {
  const result = spawnSync(command, args, { cwd: root, stdio: 'inherit' })
  if (result.error) throw result.error
  if (result.status !== 0) throw Error(command + ' 执行失败')
}

function standardLibraryFlags(compiler) {
  if (process.platform !== 'darwin') return []
  const probe = spawnSync(compiler, ['-std=c++17', '-x', 'c++', '-E', '-'], {
    input: '#include <array>\n',
    stdio: ['pipe', 'ignore', 'ignore'],
  })
  if (probe.status === 0) return []
  // Some Command Line Tools installations keep libc++ only in the SDK.
  const sdk = spawnSync('xcrun', ['--show-sdk-path'], { encoding: 'utf8' })
  if (sdk.status !== 0) return []
  const headers = join(sdk.stdout.trim(), 'usr/include/c++/v1')
  return existsSync(join(headers, 'array')) ? ['-isystem', headers] : []
}

// Profile only the engine on this machine. Keep normal builds independent of LLVM.
function buildProfiled(file) {
  const compiler = process.env.CXX || 'clang++'
  const inputs = readFileSync(file, 'utf8').split(/\r?\n/).filter(line => line.trim())
  if (!inputs.length) throw Error('PGO 需要双人高级回放输入，每行一个局面。')
  mkdirSync(join(root, 'build'), { recursive: true })
  const tmp = mkdtempSync(join(root, 'build', 'profile-'))
  const engine = join(tmp, 'burgundy')
  const profile = join(tmp, 'search.profdata')
  const args = ['-std=c++17', '-O3', '-pthread', ...standardLibraryFlags(compiler),
    '-Icpp', ...base, 'cpp/bridge.cpp', '-o', engine]
  try {
    run(compiler, [...args, '-fprofile-generate', '-fprofile-update=atomic'])
    for (const input of inputs) {
      const sample = spawnSync(engine, ['--duel-shared', '--fixed-simulations', '768', '--search-stats'], {
        cwd: root, input: input + '\n', encoding: 'utf8', maxBuffer: 8 * 1024 * 1024,
        env: { ...process.env, LLVM_PROFILE_FILE: join(tmp, '%m.profraw') },
      })
      if (sample.error) throw sample.error
      if (sample.status !== 0 || !JSON.parse(sample.stdout).searchStats) throw Error('PGO 回放输入无效。')
    }
    const raw = readdirSync(tmp).filter(name => name.endsWith('.profraw')).map(name => join(tmp, name))
    const merge = ['merge', '-o', profile, ...raw]
    if (process.platform === 'darwin') run('xcrun', ['llvm-profdata', ...merge])
    else run('llvm-profdata', merge)
    run(compiler, [...args, '-fprofile-use=' + profile])
    renameSync(engine, join(root, 'build', 'burgundy'))
  } finally {
    rmSync(tmp, { recursive: true, force: true })
  }
}

export function build(test = false) {
  const entry = test ? 'tests/native.cpp' : 'cpp/bridge.cpp'
  const binary = join(root, 'build', test ? 'test-game' : 'burgundy')
  const dependencies = [
    ...base,
    entry,
    'cpp/data.hpp',
    'cpp/game.hpp',
    'cpp/search.hpp',
    'cpp/duel_tree.hpp',
    'cpp/region_weights.hpp',
    'cpp/region_features.hpp',
    'cpp/ability_weights.hpp',
    'cpp/ability_features.hpp',
    'cpp/value_model.hpp',
    'cpp/value_weights.hpp',
    'scripts/build.mjs',
    ...(test ? ['scripts/graph-effects.hpp', 'scripts/graph-plans.hpp', 'scripts/graph-branches.hpp', 'scripts/graph-mobility.hpp'] : []),
  ]
  mkdirSync(join(root, 'build'), { recursive: true })
  const lastBuild = statSync(binary, { throwIfNoEntry: false })?.mtimeMs || 0
  if (
    dependencies.some((path) => statSync(join(root, path)).mtimeMs > lastBuild)
  ) {
    const compiler = process.env.CXX || 'c++'
    run(compiler, [
      '-std=c++17',
      '-O3',
      '-pthread',
      '-Wall',
      '-Wextra',
      ...standardLibraryFlags(compiler),
      '-Icpp',
      ...base,
      entry,
      '-o',
      binary,
    ])
  }
  if (test) run(binary, [])
  return binary
}
if (process.argv[1] === fileURLToPath(import.meta.url)) {
  if (process.argv[2] === '--pgo') buildProfiled(process.argv[3])
  else build(process.argv.includes('--test'))
}
