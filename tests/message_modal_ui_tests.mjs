import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { installedUiModule, requireUi, root, stubModule, testFileModule, testModule } from '../tools/hud-node-test-loader.mjs'

const { compileScript, parse } = requireUi('@vue/compiler-sfc')
const { createRenderer, markRaw, nextTick } = requireUi('vue')
const vue = installedUiModule('vue')
const bridge = stubModule(`
  export const send = value => globalThis.messageModalFixture.sent.push(value)
  export function listen(handler) {
    globalThis.messageModalFixture.receive = handler
    return () => { globalThis.messageModalFixture.receive = undefined }
  }
`)
const presentation = testFileModule('ui/src/composables/useNativePresentation.ts', { vue, '../bridge': bridge })
const filename = new URL('ui/src/features/messages/MessageApp.vue', root)
const { descriptor } = parse(readFileSync(filename, 'utf8'), { filename: filename.pathname })
const script = compileScript(descriptor, { id: 'message-modal', inlineTemplate: true }).content
const { default: MessageApp } = await import(testModule(script, {
  vue,
  'ant-design-vue': stubModule('export const Button = "button"'),
  '@/bridge': bridge,
  '@/components/UiProvider.vue': stubModule('export default "ui-provider"'),
  '@/composables/useNativePresentation': presentation,
  '@/locale': stubModule(`export const messages = {
    'ko-KR': { cancel: '취소', confirm: '확인' }, 'en-US': { cancel: 'Cancel', confirm: 'OK' }
  }`),
}))

const session = { sent: [] }
globalThis.messageModalFixture = session
globalThis.document = { activeElement: null }

function find(node, predicate) {
  if (predicate(node)) return node
  for (const child of node.children) {
    const found = find(child, predicate)
    if (found) return found
  }
}
function descendants(node, predicate) {
  return [...(predicate(node) ? [node] : []), ...node.children.flatMap(child => descendants(child, predicate))]
}
function makeNode(type, text = '') {
  return markRaw({
    type, text, children: [], props: {},
    focus() { document.activeElement = this },
    querySelector(selector) {
      return find(this, child => Object.hasOwn(child.props, 'data-default')
        && (!selector.includes(':not([disabled])') || !child.props.disabled))
    },
    querySelectorAll() {
      return descendants(this, child => child.type === 'button' && !child.props.disabled || child.props.tabindex === '0')
    },
  })
}
const renderer = createRenderer({
  createElement: makeNode,
  createText: value => makeNode('#text', value),
  createComment: value => makeNode('#comment', value),
  setText(node, text) { node.text = text },
  setElementText(node, text) { node.text = text; node.children.length = 0 },
  patchProp(node, key, _previous, value) { node.props[key] = value },
  insert(node, parent, anchor) {
    node.parent = parent
    const index = anchor ? parent.children.indexOf(anchor) : -1
    if (index < 0) parent.children.push(node)
    else parent.children.splice(index, 0, node)
  },
  remove(node) { node.parent.children.splice(node.parent.children.indexOf(node), 1) },
  parentNode: node => node.parent,
  nextSibling: node => node.parent?.children[node.parent.children.indexOf(node) + 1] ?? null,
})
const container = makeNode('root')
const app = renderer.createApp(MessageApp)
app.mount(container)
assert.deepEqual(session.sent, [{ action: 'ui.ready' }])

const show = async (presentationToken, resolvedLanguage, title, body, confirmLabel, destructive = !!confirmLabel) => {
  session.receive({ presentationToken, settings: { resolvedLanguage, appearance: 'dark' },
    message: { title, body, confirmLabel, destructive } })
  await nextTick()
  await nextTick()
  return find(container, node => node.props.role === 'dialog')
}
const dialog = await show('13', 'ko-KR', '객체 삭제', '<삭제 후보> 🧪\n화면 밖', '삭제')
assert.equal(dialog.props['aria-modal'], 'true')
assert.equal(dialog.props['aria-label'], '객체 삭제')
const body = find(dialog, node => node.props.id === 'message-body')
assert.equal(body.text, '<삭제 후보> 🧪\n화면 밖')
const [cancel, remove] = descendants(dialog, node => node.type === 'button')
assert.equal(document.activeElement, dialog, 'opening the delete warning leaves both buttons unhighlighted')
assert.match(JSON.stringify(cancel.children.map(child => child.text)), /취소/)
assert.match(JSON.stringify(remove.children.map(child => child.text)), /삭제/)
assert.deepEqual(session.sent.at(-1), { action: 'ui.presented', presentationToken: '13' })

dialog.props.onKeydown({ key: 'Enter', preventDefault() {} })
assert.equal(session.sent.some(entry => entry.action === 'ui.messageResult'), false)
function tab(shiftKey = false) {
  let prevented = false
  dialog.props.onKeydown({ key: 'Tab', shiftKey, preventDefault() { prevented = true } })
  assert.equal(prevented, true)
}
tab(true)
assert.ok(document.activeElement === cancel, 'the first reverse Tab reaches the safe action')
dialog.focus()
tab()
assert.equal(document.activeElement, body)
tab(true)
assert.equal(document.activeElement, remove, 'reverse Tab wraps after the user has entered the focus cycle')
remove.focus()
tab()
assert.equal(document.activeElement, body)
await show('13', 'ko-KR', '객체 삭제', '<삭제 후보> 🧪\n화면 밖', '삭제')
assert.equal(document.activeElement, body, 'updates to the same prompt keep the user’s focus')
const escape = { key: 'Escape', preventDefault() {} }
dialog.props.onKeydown(escape)
remove.props.onClick()
assert.deepEqual(session.sent.filter(entry => entry.action === 'ui.messageResult'), [
  { action: 'ui.messageResult', accepted: false, presentationToken: '13' },
])

const information = await show('14', 'en-US', 'Object library', 'Could not place the object.', '')
const buttons = descendants(information, node => node.type === 'button')
assert.equal(buttons.length, 1)
assert.match(JSON.stringify(buttons[0].children.map(child => child.text)), /OK/)
assert.equal(document.activeElement, buttons[0])
buttons[0].props.onClick()
assert.deepEqual(session.sent.at(-1), { action: 'ui.messageResult', accepted: false, presentationToken: '14' })

const confirmation = await show('15', 'en-US', 'Delete objects', 'Delete this object?', 'Delete')
const confirm = descendants(confirmation, node => node.type === 'button')[1]
confirm.props.onClick()
confirm.props.onClick()
assert.equal(session.sent.filter(entry => entry.action === 'ui.messageResult' && entry.presentationToken === '15').length, 1)
assert.deepEqual(session.sent.at(-1), { action: 'ui.messageResult', accepted: true, presentationToken: '15' })

const ordinary = await show('16', 'en-US', 'Proceed?', 'Continue with the current settings?', 'Continue', false)
const [ordinaryCancel] = descendants(ordinary, node => node.type === 'button')
assert.equal(document.activeElement, ordinaryCancel)
app.unmount()
assert.equal(session.receive, undefined)
console.log('message modal UI: presentation, safe focus, tab, cancellation and single result passed')
