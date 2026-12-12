import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import {
  installedUiModule, requireUi as require, root, stubModule, testFileModule, testModule,
} from '../tools/hud-node-test-loader.mjs'

const vueUrl = installedUiModule('vue')
const { compileScript, parse } = require('@vue/compiler-sfc')
const { createRenderer, h, ref } = require('vue')
const source = new URL('ui/src/composables/', root)
const toModule = (filename, dependencies) => testFileModule(new URL(filename, source), { vue: vueUrl, ...dependencies })
const inputDraftUrl = toModule('useInputDraft.ts', { './useInputGesture': toModule('useInputGesture.ts') })
const { useInputDraft } = await import(inputDraftUrl)
const { useObjectEditorClose } = await import(toModule('../features/editor/useObjectEditorClose.ts'))
globalThis.window = new EventTarget()

function deferred() {
  let resolve
  const promise = new Promise(done => { resolve = done })
  return { promise, resolve }
}
async function flushMicrotasks() {
  for (let count = 0; count < 8; count++) await Promise.resolve()
}
const receipts = []
const sent = []
const pending = new Set()
const targetEdits = new Set()
const fields = new Map()
let scope = { session: 'editor-a', targetVersion: '7' }
let close
function queueEdit(field, candidate) {
  const completion = deferred()
  pending.add(completion.promise)
  sent.push({ field, candidate, completion })
  void completion.promise.then(result => {
    pending.delete(completion.promise)
    if (!result.error && typeof result.value === 'string') fields.get(field).accepted.value = result.value
  })
  return completion.promise
}
function input(field, approved, validate = () => true) {
  const accepted = ref(approved)
  const draft = useInputDraft({
    value: accepted, ownerKey: () => scope.targetVersion, commit: candidate =>
      validate(candidate) ? queueEdit(field, candidate) : { restoreValue: true },
  })
  const flush = async () => {
    draft.inputProps.onBlur()
    await draft.waitForComposition()
    draft.commit()
    return ''
  }
  fields.set(field, { accepted, draft, flush })
}
const renderer = createRenderer({ createComment: () => ({}), insert(node, parent) { node.parent = parent },
  remove() {}, parentNode: node => node.parent, nextSibling: () => null })
const app = renderer.createApp({
  setup() {
    input('name', '기존 이름')
    input('size', '64', value => /^\d+$/.test(value))
    input('text', '기존 문장')
    close = useObjectEditorClose({
      scope: () => scope,
      flushes: () => [...fields.values()].map(field => field.flush),
      pending: () => pending,
      targetChanges: () => targetEdits,
      finish: (request, accepted, error, retryForTargetVersion) =>
        receipts.push({ ...request, accepted, error, ...(retryForTargetVersion ? { retryForTargetVersion } : {}) }),
      failureMessage: () => 'Could not finish the input.',
    })
    return () => null
  },
})
app.mount({})
const offer = closeToken => ({ kind: 'objectEditorCloseRequested', closeToken, ...scope })
const edit = (field, value) => fields.get(field).draft.inputProps.onInput({ target: { value } })
const acceptLast = (field, result) => sent.findLast(command => command.field === field).completion.resolve(result)

// A title close drains all displayed fields before allowing native to queue a save.
edit('name', '닫기에서 확정한 이름 🧪')
edit('size', '96')
const oldApproval = deferred()
pending.add(oldApproval.promise)
const first = offer('1')
const closing = close.request(first)
assert.equal(close.active.value, true)
await flushMicrotasks()
assert.deepEqual(sent.map(({ field, candidate }) => [field, candidate]), [
  ['name', '닫기에서 확정한 이름 🧪'], ['size', '96'],
])
await close.request(first)
assert.equal(sent.length, 2, 'a repeated title close cannot submit another draft')
assert.deepEqual(receipts, [])
acceptLast('name', { value: '닫기에서 확정한 이름 🧪' })
acceptLast('size', { value: '96' })
await flushMicrotasks()
assert.deepEqual(receipts, [], 'a request already in the native approval queue must settle too')
pending.delete(oldApproval.promise)
oldApproval.resolve({})
await closing
assert.deepEqual(receipts.at(-1), { closeToken: '1', ...scope, accepted: true, error: '' })
assert.equal(close.active.value, true, 'the native host still owns the window until hidden')
close.cancel(false)
assert.equal(close.active.value, false)

// Composition ends through the input's shared blur path. An invalid sibling
// restores its last approved value, and an explicitly canceled draft stays canceled.
edit('name', '취소한 초안')
fields.get('name').draft.inputProps.onKeydown({ key: 'Escape', preventDefault() {}, stopPropagation() {} })
edit('size', '-')
const text = fields.get('text')
text.draft.inputProps.onCompositionstart()
edit('text', '작성 중')
const composing = close.request(offer('2'))
await flushMicrotasks()
assert.equal(sent.length, 2, 'in-progress composition is never sent as a guessed value')
assert.equal(receipts.length, 1)
assert.equal(fields.get('size').draft.draft.value, '96')
text.draft.inputProps.onCompositionend({ target: { value: '한글 조합 완료 🧪' } })
await flushMicrotasks()
assert.deepEqual(sent.slice(2).map(({ field, candidate }) => [field, candidate]), [['text', '한글 조합 완료 🧪']])
assert.equal(receipts.length, 1)
acceptLast('text', { value: '한글 조합 완료 🧪' })
await composing
assert.equal(receipts.at(-1).accepted, true)
close.cancel(false)

// Native input rejection releases this close request and preserves the editing surface.
edit('name', 'native에서 거부되는 이름')
const rejected = close.request(offer('3'))
await flushMicrotasks()
acceptLast('name', { error: 'Name conflict' })
await rejected
assert.deepEqual(receipts.at(-1), { closeToken: '3', ...scope, accepted: false, error: 'Name conflict' })
close.settled(offer('2'))
assert.equal(close.active.value, true, 'an older cancel receipt cannot touch the active close')
close.settled({ kind: 'objectEditorCloseCanceled', closeToken: '3', ...scope })
assert.equal(close.active.value, false)
fields.get('name').draft.cancel()

// A late acknowledgement cannot close a new target, even in the same window session.
edit('name', '이전 대상 이름')
const oldScope = scope
const stale = close.request(offer('4'))
await flushMicrotasks()
scope = { ...scope, targetVersion: '8' }
acceptLast('name', {})
await stale
assert.deepEqual(receipts.at(-1), { closeToken: '4', ...oldScope, accepted: false, error: '' })
assert.equal(close.active.value, false)
fields.get('name').draft.cancel()
await close.request({ kind: 'objectEditorCloseRequested', closeToken: '5', ...oldScope })
assert.deepEqual(receipts.at(-1), { closeToken: '5', ...oldScope, accepted: false, error: '' })

// A target-changing edit waits for its own terminal reply and a new native token.
const structure = deferred()
targetEdits.add(structure.promise)
const structuralScope = scope
const structuralToken = offer('6')
const structuralClose = close.request(structuralToken)
await flushMicrotasks()
assert.equal(close.followTargetChange(), true)
scope = { ...scope, targetVersion: '9' }
assert.equal(receipts.at(-1).closeToken, '5', 'the pending mutation still owns its result')
targetEdits.delete(structure.promise)
structure.resolve({ applied: true })
await structuralClose
assert.deepEqual(receipts.at(-1), { closeToken: '6', ...structuralScope, accepted: false, error: '', retryForTargetVersion: '9' })
close.settled(structuralToken)
await close.request(offer('7'))
assert.deepEqual(receipts.at(-1), { closeToken: '7', ...scope, accepted: true, error: '' })
close.cancel(false)

const failedStructure = deferred()
targetEdits.add(failedStructure.promise)
const failedStructuralToken = offer('8')
const failedStructuralClose = close.request(failedStructuralToken)
await flushMicrotasks()
assert.equal(close.followTargetChange(), true)
scope = { ...scope, targetVersion: '10' }
targetEdits.delete(failedStructure.promise)
failedStructure.resolve({ error: 'Could not apply the structure.' })
await failedStructuralClose
assert.deepEqual(receipts.at(-1), { closeToken: '8', session: scope.session, targetVersion: '9',
  accepted: false, error: 'Could not apply the structure.' })
close.settled(failedStructuralToken)

const sameTargetMutation = deferred()
targetEdits.add(sameTargetMutation.promise)
const sameTargetClose = close.request(offer('9'))
await flushMicrotasks()
assert.equal(receipts.at(-1).closeToken, '8', 'an admitted mutation must settle even when it does not change targets')
targetEdits.delete(sameTargetMutation.promise)
sameTargetMutation.resolve({ applied: true })
await sameTargetClose
assert.deepEqual(receipts.at(-1), { closeToken: '9', ...scope, accepted: true, error: '' })
close.cancel(false)

// Moving focus before the composition-ending Enter is released leaves the old input without keyup.
text.draft.inputProps.onFocus()
text.draft.inputProps.onCompositionstart()
text.draft.inputProps.onKeydown({ key: 'Enter', isComposing: true })
text.draft.inputProps.onCompositionend({ target: { value: '한글' } })
text.draft.inputProps.onBlur()
assert.equal(sent.at(-1).candidate, '한글')
acceptLast('text', { value: '한글' })
await flushMicrotasks()
text.draft.inputProps.onFocus()
edit('text', '한글 and a new edit')
globalThis.HTMLTextAreaElement ??= class HTMLTextAreaElement {}
let enterConsumed = false
text.draft.inputProps.onKeydown({ key: 'Enter', target: new HTMLTextAreaElement(),
  preventDefault() { enterConsumed = true }, stopPropagation() {} })
assert.equal(enterConsumed, true)
assert.equal(sent.at(-1).candidate, '한글 and a new edit')
acceptLast('text', { value: '한글 and a new edit' })
await flushMicrotasks()
app.unmount()

// Run the actual numeric component's close-specific flush with a held counting step.
const draftInputFile = fileURLToPath(new URL('../features/editor/components/EditorDraftInput.vue', source))
const parsedInput = parse(readFileSync(draftInputFile, 'utf8'), { filename: draftInputFile })
assert.deepEqual(parsedInput.errors, [])
const draftInput = compileScript(parsedInput.descriptor, { id: 'close-editor-draft-input' })
const { default: numericEditor } = await import(testModule(draftInput.content, {
  vue: vueUrl,
  'ant-design-vue': stubModule('export const InputNumber = {}'),
  '../../../bridge': stubModule('let id = 0; export const requestId = () => String(++id)'),
  '../../../decimalInput': toModule('../decimalInput.ts'),
  '../../../composables/useInputDraft': inputDraftUrl,
}, draftInputFile))
const child = ref()
const numericCommands = []
const numberCommit = deferred()
let nextNumberCommit = numberCommit.promise
const numericApp = renderer.createApp({
  setup: () => () => h({ ...numericEditor, render: () => null }, {
    ref: child, ownerKey: 'count', label: 'Column count', value: 4, commitSteps: true,
    row: { kind: 'number', field: 'objectGroup.countX', step: 1, min: 1, integer: true,
      commitOnly: true, commitStepOnRelease: true, groupCountPreview: true },
    submit(value, interaction, phase) {
      numericCommands.push({ value, interaction, phase })
      return phase === 'commit' ? nextNumberCommit : Promise.resolve({})
    },
  }),
})
numericApp.mount({})
const steps = child.value.$.setupState
steps.beginKeyboardStep({ key: 'ArrowUp', preventDefault() {}, stopPropagation() {} })
steps.keyboardStep(5, { type: 'up' })
assert.deepEqual(numericCommands.map(command => command.phase), ['preview'])
let settledStep = false
const flushStep = child.value.flush(true, 'close').then(() => { settledStep = true })
await flushMicrotasks()
assert.deepEqual(numericCommands.map(({ phase, value }) => [phase, value]), [['preview', 5], ['commit', 5]])
assert.equal(numericCommands[0].interaction, numericCommands[1].interaction)
assert.equal(settledStep, false)
numberCommit.resolve({ value: '5' })
await flushStep
assert.equal(settledStep, true)

const rejectedNumber = deferred()
nextNumberCommit = rejectedNumber.promise
steps.beginKeyboardStep({ key: 'ArrowUp', preventDefault() {}, stopPropagation() {} })
steps.keyboardStep(6, { type: 'up' })
const rejectedStep = child.value.flush(true, 'close')
await flushMicrotasks()
rejectedNumber.resolve({ error: 'Could not apply the new count.' })
assert.equal(await rejectedStep, 'Could not apply the new count.')
assert.equal(steps.draft.draft.value, '6', 'the rejected close leaves the entered number available for correction')
numericApp.unmount()
console.log('ObjectEditor close waits for approved text, IME, numbers and native acknowledgements; stale and failed input stay open')
