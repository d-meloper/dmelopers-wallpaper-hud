import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import { mkdir, readFile, writeFile } from 'node:fs/promises'
import { join } from 'node:path'

const repository = 'd-meloper/dmelopers-wallpaper-hud'
const repositoryId = 1488742530
const names = ['downloads.svg', 'release.svg', 'stars.svg']
const stableTag = /^v(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)$/
const isStable = release => release.draft === false && release.prerelease === false && stableTag.test(release.tag_name)

function compareVersions(a, b) {
  const aParts = a.slice(1).split('.').map(BigInt)
  const bParts = b.slice(1).split('.').map(BigInt)
  for (let i = 0; i < 3; i++) {
    if (aParts[i] !== bParts[i]) return aParts[i] < bParts[i] ? -1 : 1
  }
  return 0
}

function count(value) {
  return value >= 1e6 ? `${+(value / 1e6).toFixed(1)}M` : value >= 1000 ? `${+(value / 1000).toFixed(1)}K` : `${value}`
}

// The typography, dimensions and palette match Block Pet's public badges.
function svg(label, message, left, right) {
  assert(/^[A-Z0-9 _-]+$/.test(label) && /^[A-Za-z0-9 ._+-]+$/.test(message))
  const lw = Math.max(54, label.length * 8.4 + 18)
  const rw = Math.max(40.5, message.length * 8.4 + 18)
  const n = x => +x.toFixed(2)
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${n(lw + rw)}" height="28" role="img" aria-label="${label}: ${message}">
<title>${label}: ${message}</title>
<g shape-rendering="crispEdges"><rect width="${n(lw)}" height="28" fill="#${left}"/><rect x="${n(lw)}" width="${n(rw)}" height="28" fill="#${right}"/></g>
<g fill="#fff" text-anchor="middle" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" text-rendering="geometricPrecision" font-size="100">
<text transform="scale(.1)" x="${n(lw * 5)}" y="175" textLength="${label.length * 70}">${label}</text>
<text transform="scale(.1)" x="${n((lw + rw / 2) * 10)}" y="175" textLength="${message.length * 70}" font-weight="bold" fill="#333">${message}</text>
</g></svg>\n`
}

function render(repo, releases) {
  assert.equal(repo.full_name, repository)
  assert.equal(repo.id, repositoryId)
  assert.equal(repo.private, false)
  assert.equal(repo.visibility, 'public')
  assert(Number.isSafeInteger(repo.stargazers_count) && repo.stargazers_count >= 0)
  const stable = releases.filter(isStable)
  let downloads = 0
  let latest
  for (const release of stable) {
    const name = `WallpaperHUD-${release.tag_name.slice(1)}-win-x64-setup.exe`
    const matching = release.assets.filter(asset => asset.name === name && asset.state === 'uploaded')
    assert(matching.length <= 1, 'duplicate release installer')
    const [installer] = matching
    if (!installer) continue
    assert(Number.isSafeInteger(installer.download_count) && installer.download_count >= 0)
    downloads += installer.download_count
    assert(Number.isSafeInteger(downloads))
    if (!latest || compareVersions(release.tag_name, latest) > 0) latest = release.tag_name
  }
  return {
    'release.svg': svg('RELEASE', latest ?? 'not released', '2F334D', '9FE870'),
    'downloads.svg': svg('DOWNLOADS', count(downloads), '4A4F63', 'FFB07C'),
    'stars.svg': svg('STARS', count(repo.stargazers_count), '2F334D', 'C6C4FF'),
  }
}

async function api(path, method = 'GET', body) {
  const response = await fetch(`https://api.github.com/repos/${repository}${path}`, {
    method, redirect: 'error', signal: AbortSignal.timeout(30000),
    headers: {
      Accept: 'application/vnd.github+json',
      'X-GitHub-Api-Version': '2022-11-28',
      ...(process.env.GH_TOKEN ? { Authorization: `Bearer ${process.env.GH_TOKEN}` } : {}),
      ...(body ? { 'Content-Type': 'application/json' } : {}),
    },
    ...(body ? { body: JSON.stringify(body) } : {}),
  })
  assert(response.ok, `GitHub ${method} ${path.split('?')[0]}: ${response.status}`)
  return response.json()
}

async function allPages(path) {
  const rows = []
  for (let page = 1; ; page++) {
    const batch = await api(`${path}?per_page=100&page=${page}`)
    assert(Array.isArray(batch) && batch.length <= 100)
    rows.push(...batch)
    if (batch.length < 100) break
  }
  assert.equal(new Set(rows.map(row => row.id)).size, rows.length, 'repeated GitHub object')
  return rows
}

function entry(path, content) {
  const bytes = Buffer.from(content, 'utf8')
  const sha = createHash('sha1').update(`blob ${bytes.length}\0`).update(bytes).digest('hex')
  return { path, mode: '100644', type: 'blob', sha }
}

async function publish(files) {
  const refName = process.env.GITHUB_REF ?? ''
  const published = process.env.GITHUB_EVENT_NAME === 'release' &&
    refName.startsWith('refs/tags/') && stableTag.test(refName.slice('refs/tags/'.length))
  assert(process.env.GITHUB_REPOSITORY === repository && (refName === 'refs/heads/main' || published))
  assert(process.env.GH_TOKEN, 'GitHub Actions token required')
  const ref = await api('/git/ref/heads/badges')
  assert(ref.ref === 'refs/heads/badges' && ref.object.type === 'commit')
  const parent = ref.object.sha
  const base = await api(`/git/commits/${parent}`)
  const oldTree = await api(`/git/trees/${base.tree.sha}?recursive=1`)
  assert(!oldTree.truncated && oldTree.tree.length === names.length &&
    names.every(path => oldTree.tree.some(row => row.path === path && row.mode === '100644' && row.type === 'blob')),
  'unexpected badges branch contents')
  const entries = Object.entries(files).map(([path, content]) => entry(path, content))
  if (entries.every(row => oldTree.tree.some(old => old.path === row.path && old.sha === row.sha))) return
  for (const { path, sha } of entries) {
    const blob = await api('/git/blobs', 'POST', { content: files[path], encoding: 'utf-8' })
    assert.equal(blob.sha, sha)
  }
  const tree = await api('/git/trees', 'POST', { tree: entries })
  const commit = await api('/git/commits', 'POST', { message: 'Update public badges', tree: tree.sha, parents: [parent] })
  await api('/git/refs/heads/badges', 'PATCH', { sha: commit.sha, force: false })
  assert.equal((await api('/git/ref/heads/badges')).object.sha, commit.sha)
}

const args = process.argv.slice(2)
if (args.length === 1 && args[0] === '--publish') {
  const [repo, releases] = await Promise.all([api(''), allPages('/releases')])
  const stable = releases.filter(isStable)
  for (const release of stable) release.assets = await allPages(`/releases/${release.id}/assets`)
  await publish(render(repo, stable))
} else {
  assert(args.length === 4 && args[0] === '--fixture' && args[2] === '--output',
    'use --publish in GitHub Actions or --fixture PATH --output DIRECTORY for local rendering')
  const { repo, releases } = JSON.parse(await readFile(args[1], 'utf8'))
  await mkdir(args[3], { recursive: true })
  for (const [name, content] of Object.entries(render(repo, releases))) {
    await writeFile(join(args[3], name), content)
  }
}
