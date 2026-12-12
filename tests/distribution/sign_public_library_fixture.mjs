// Disposable native fixture authentication. No key is imported or retained.
import { createHash, generateKeyPairSync, randomBytes, sign } from 'node:crypto'
import { existsSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { TextDecoder } from 'node:util'

const [fixtureRoot, ...extra] = process.argv.slice(2)
if (!fixtureRoot || extra.length) throw new Error('Supply one isolated fixture directory.')

const { privateKey, publicKey } = generateKeyPairSync('ed25519')
const keyId = randomBytes(8)
const publicBody = Buffer.concat([
  Buffer.from('Ed'), keyId, publicKey.export({ format: 'der', type: 'spki' }).subarray(-32),
]).toString('base64')
const comment = 'isolated Wallpaper HUD acceptance fixture'

function signedCatalog(stem) {
  const bytes = readFileSync(join(fixtureRoot, `${stem}.payload.json`))
  if (bytes.length === 0 || bytes.length > 4 * 1024 * 1024) throw new Error('Invalid fixture payload size.')
  const payload = new TextDecoder('utf-8', { fatal: true }).decode(bytes)
  if (!Buffer.from(payload, 'utf8').equals(bytes)) throw new Error('Fixture payload must be exact UTF-8.')

  const primary = sign(null, createHash('blake2b512').update(bytes).digest(), privateKey)
  const global = sign(null, Buffer.concat([primary, Buffer.from(comment)]), privateKey)
  const signature = [
    'untrusted comment: test-only signing key',
    Buffer.concat([Buffer.from('ED'), keyId, primary]).toString('base64'),
    'trusted comment: ' + comment,
    global.toString('base64'),
    '',
  ].join('\n')
  return [join(fixtureRoot, `${stem}.signed.json`), JSON.stringify({ payload, signature })]
}

const catalogs = [signedCatalog('catalog')]
if (existsSync(join(fixtureRoot, 'catalog-initial.payload.json'))) catalogs.push(signedCatalog('catalog-initial'))
writeFileSync(join(fixtureRoot, 'catalog.fixture.pub'), publicBody, { flag: 'wx' })
for (const [path, envelope] of catalogs) writeFileSync(path, envelope, { flag: 'wx' })
