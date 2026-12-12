import assert from 'node:assert/strict'
import { stubModule, testFileModule } from '../tools/hud-node-test-loader.mjs'

const vueUrl = stubModule('export const nextTick = callback => Promise.resolve().then(callback); export const onBeforeUnmount = () => {};')
const bridgeUrl = stubModule('export const send = () => { throw new Error("The pure test must inject its sender"); };')
const { createNativePresentation } = await import(testFileModule('ui/src/composables/useNativePresentation.ts', {
  vue: vueUrl,
  '../bridge': bridgeUrl,
}))

let checks = 0
const check = callback => { callback(); ++checks }
const fixture = () => {
  const queued = []
  const sent = []
  const state = createNativePresentation(callback => queued.push(callback), message => sent.push(message))
  return { ...state, queued, sent, flush() { for (const callback of queued.splice(0)) callback() } }
}

const initial = fixture()
initial.receive({})
initial.receive({ presentationToken: 1 })
check(() => assert.equal(initial.queued.length, 0, 'browser/no-token models must not acknowledge readiness'))
const largeToken = '18446744073709551615'
initial.receive({ presentationToken: largeToken })
check(() => assert.equal(initial.sent.length, 0, 'receiving the model is not the DOM presentation boundary'))
initial.receive({ presentationToken: largeToken, settings: { appearance: 'dark' } })
check(() => assert.equal(initial.queued.length, 1, 'one token schedules only one acknowledgement'))
initial.flush()
check(() => assert.deepEqual(initial.sent, [{ action: 'ui.presented', presentationToken: largeToken }],
  'the exact decimal token must survive without Number conversion'))
initial.receive({ presentationToken: largeToken })
initial.flush()
check(() => assert.equal(initial.sent.length, 1, 'ordinary model updates must not send readiness repeatedly'))

const replacement = fixture()
replacement.receive({ presentationToken: '100' })
replacement.receive({ presentationToken: '101' })
replacement.flush()
check(() => assert.deepEqual(replacement.sent, [{ action: 'ui.presented', presentationToken: '101' }],
  'a newer native document invalidates the older queued callback'))
replacement.receive({ presentationToken: '102' })
replacement.flush()
check(() => assert.equal(replacement.sent.at(-1).presentationToken, '102',
  'an already connected Vue document must acknowledge a new native token'))

const cleared = fixture()
cleared.receive({ presentationToken: '200' })
cleared.receive({})
cleared.flush()
check(() => assert.equal(cleared.sent.length, 0, 'removing the token invalidates the pending presentation'))
cleared.receive({ presentationToken: '201' })
cleared.flush()
check(() => assert.equal(cleared.sent[0].presentationToken, '201', 'a valid later token can resume presentation'))

const unmounted = fixture()
unmounted.receive({ presentationToken: '300' })
unmounted.dispose()
unmounted.flush()
check(() => assert.equal(unmounted.sent.length, 0, 'unmount cancels the pending acknowledgement'))
unmounted.receive({ presentationToken: '301' })
check(() => assert.equal(unmounted.queued.length, 0, 'a disposed presentation owner cannot enqueue more work'))
unmounted.dispose()
check(() => assert.equal(unmounted.sent.length, 0, 'repeated disposal remains inert'))

console.log(`native presentation UI: ${checks} focused checks passed`)
