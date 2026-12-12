import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import {
  installedUiModule, requireUi as require, root, stubModule, testFileModule, testModule,
} from '../tools/hud-node-test-loader.mjs'

const { parse, compileScript, compileTemplate } = require('@vue/compiler-sfc')
const { createRenderer, h, nextTick, ref } = require('vue')
const components = 'ui/src/features/editor/components/'
const layoutUrl = testFileModule(`${components}objectEditorLayout.ts`)
const groupPrefabUrl = testFileModule(`${components}objectEditorGroupPrefab.ts`, { './objectEditorLayout': layoutUrl })
const sectionClipboardUrl = testFileModule(`${components}objectEditorSectionClipboard.ts`, { './objectEditorLayout': layoutUrl })
const { isObjectEditorItemSection, sectionClipboardFields } = await import(sectionClipboardUrl)
const shadowUrl = testFileModule(`${components}objectEditorImageStyle.ts`)
const shadowFields = await import(shadowUrl)
const { readObjectEditorGroupPrefab, projectObjectEditorGroupPrefabSections,
  withGroupPrefabCommitBehavior } = await import(groupPrefabUrl)

const choices = [
  { id: 'image-object', label: 'Image' },
  { id: 'general-object', label: 'Launch object' },
  { id: 'bubble-slot', label: 'Slot' },
]
const group = prefabId => readObjectEditorGroupPrefab({ prefabId, options: choices })
assert.equal(group('missing-prefab'), undefined)
assert.deepEqual(readObjectEditorGroupPrefab({ prefabId: 'image-object', options: [null, ...choices, ...choices] }).options, choices)
assert.equal(readObjectEditorGroupPrefab({ prefabId: null, options: choices }), undefined)
assert.deepEqual(readObjectEditorGroupPrefab({ prefabId: null, options: choices }, true), { prefabId: null, options: choices })
assert.deepEqual(readObjectEditorGroupPrefab({ prefabId: null, options: [] }, true), { prefabId: null, options: [] })

const image = target => ({ field: 'image.path', group: 'image', kind: 'imageFile', target })
const row = (field, kind = 'number', target) => ({ field, kind, target })
const transforms = ['object.x', 'object.y', 'object.rotation', 'object.scale']
  .map(field => ({ ...row(field), commitOnly: true }))
const size = target => ['object.width', 'object.height'].map(field => ({ ...row(field, 'number', target), commitOnly: true }))
const options = [row('objectGroup.countX'), row('objectGroup.countY'), row('objectGroup.spaceY'),
  { ...row('objectGroup.hoverLayout.enabled', 'boolean'), value: false },
  row('objectGroup.hoverLayout.radius'), row('objectGroup.hoverLayout.extraSpacing')]
const scopedRows = [image('slot'), row('image.nineSlice.borderDensity', 'number', 'slot'),
  image('item'), row('slot.itemSizeLinked', 'boolean', 'item'), row('item.name', 'text', 'item')]
const itemTree = items => items.flatMap(item => [item, ...itemTree(item.fields ?? item.items ?? [])])
const actionAvailable = (action, target) => action === 'image.preview' || (action === 'image.openAdjustment' && target !== 'slot')

const { composeObjectEditorSections, displayRotation, editorRowKey, fieldLabel, projectObjectEditorFormSections, rotationRange } = await import(layoutUrl)
const commonForm = { korean: false, common: true, emptySlot: false, groupTarget: false, actionAvailable: () => false }
const fieldKeys = section => itemTree(section.items).filter(item => item.kind === 'field' || item.kind === 'image-preview').map(item => item.key)
const groupAndImage = projectObjectEditorFormSections(undefined, { ...commonForm, fields: [], layoutByTarget: {},
  transformRows: transforms.map(transform => ({ ...transform, disabled: transform.field === 'object.scale' })) })
assert.deepEqual(groupAndImage.map(section => [section.id, fieldKeys(section)]),
  [['transform', ['object.x', 'object.y', 'object.rotation']]])
const declaration = (id, items) => ({ editor: [{ id, title: { 'en-US': id }, items }] })
const liveSlots = projectObjectEditorFormSections(undefined, {
  ...commonForm, emptySlot: true, slotItemMissing: true,
  fields: [image('slot'), image('item'), row('item.name', 'text', 'item'), row('click.target', 'launchTarget', 'item')],
  transformRows: [row('object.x', 'number', 'slot'), row('object.x', 'number', 'item'), ...size('item')],
  layoutByTarget: {
    item: { primary: { editor: [
      ...declaration('slot-item', [
        { field: 'item.name', target: 'item' }, { field: 'object.rotation', target: 'item', hidden: true },
        { transform: [{ field: 'object.x', target: 'item' }] },
      ]).editor,
      ...declaration('item-action', [{ field: 'click.target', target: 'item' }]).editor,
    ] } },
    slot: { primary: declaration('slot-image', [{ field: 'image.path', target: 'slot' }]) },
  },
})
assert.deepEqual(liveSlots.map(section => [section.id, fieldKeys(section)]), [
  ['slot-item', ['item/item.name', 'item/object.x', 'item/object.width', 'item/object.height', 'item/image.path']],
  ['item-action', ['item/click.target']],
  ['slot-image', ['slot/image.path']],
  ['slot-transform', ['slot/object.x']],
])
assert.equal(liveSlots[0].items.filter(item => item.kind === 'transform-disclosure').length, 1)
assert.deepEqual(rotationRange, { min: 0, max: 360, step: 1, defaultValue: 0 })
assert.deepEqual([-720, -180, -10, 0, 90, 180, 270, 360, 450, 720].map(displayRotation),
  [0, 180, 350, 0, 90, 180, 270, 360, 90, 0])
assert.equal(fieldLabel(row('slot.itemSizeLinked'), true), '슬롯 크기 함께 조절')
assert.equal(fieldLabel({ ...row('object.x', 'number', 'item'), positionPercent: true }, true), 'X')
const resetLabels = { 'ko-KR': '슬롯 비율 복원', 'en-US': 'Restore slot proportions' }
const resetSlot = { action: 'image.resetSize', target: 'slot', label: resetLabels }
const ratioLayout = (resetEntry, korean, showRatio = true) => itemTree(composeObjectEditorSections([
  { id: 'ratio', title: resetLabels, items: [
    ...(showRatio ? [{ group: 'transform.size', target: 'slot' }] : []),
    { group: 'transform.size', target: 'item' }, resetEntry,
  ] },
  { id: 'image', title: resetLabels, items: [
    { group: 'image.basic', target: 'slot' }, { group: 'image.basic', target: 'item' },
  ] },
], { fields: [image('slot'), image('item'), ...size('slot'), ...size('item')], korean, actionAvailable: () => true })
  .flatMap(section => section.items))
const sizeGroup = (items, target) => items.find(item => item.group === 'transform.size' && item.target === target)
const hiddenReset = ratioLayout({ row: [resetSlot], hidden: true }, false)
assert.equal(sizeGroup(hiddenReset, 'slot').hideSizeReset, true)
assert.equal(sizeGroup(hiddenReset, 'item').hideSizeReset, undefined)
for (const korean of [false, true]) {
  const visibleReset = ratioLayout({ row: [resetSlot] }, korean)
  assert.equal(sizeGroup(visibleReset, 'slot').sizeResetLabel, resetLabels[korean ? 'ko-KR' : 'en-US'])
  assert.ok(!visibleReset.some(item => item.action === 'image.resetSize'))
  const explicitOnly = ratioLayout({ row: [resetSlot] }, korean, false)
  assert.equal(explicitOnly.find(item => item.action === 'image.resetSize').label, resetLabels[korean ? 'ko-KR' : 'en-US'])
}

const allRows = [...options, ...scopedRows]
const allTransforms = [...transforms, ...size('slot'), ...size('item')]
const sections = projectObjectEditorGroupPrefabSections(allRows, allTransforms, false)
assert.deepEqual(sections.map(section => [section.id, section.label]), [
  ['properties', 'Group properties'], ['transform', 'Transform'],
])
assert.equal(sections[0].iconClass, 'i-solar:widget-bold')
const [properties, transform] = sections.map(section => itemTree(section.items))
assert.deepEqual(properties.filter(item => item.kind === 'row').map(item => item.items.map(field => field.row.field)), [
  ['objectGroup.countX', 'objectGroup.countY'], ['objectGroup.spaceY'],
])
const prefabLayouts = JSON.parse(readFileSync(new URL('content/assets/sponge-hud/revisions/r1.dev.40/object-editor-layouts.json', root), 'utf8')).prefabs
const slotLayout = prefabLayouts['bubble-slot']
const scopedTransforms = ['slot', 'item'].flatMap(target => [
  ...size(target), ...['object.x', 'object.y', 'object.rotation'].map(field => ({
    ...row(field, 'number', target), commitOnly: true, positionPercent: target === 'item' && field !== 'object.rotation',
  })),
])
const slotForm = { fields: allRows, transformRows: scopedTransforms, emptySlot: false, korean: false, actionAvailable }
const targetSections = projectObjectEditorFormSections(slotLayout, { ...slotForm, groupTarget: true })
const directSections = projectObjectEditorFormSections(slotLayout, { ...slotForm, groupTarget: false })
const target = itemTree(targetSections.flatMap(section => section.items))
const direct = itemTree(directSections.flatMap(section => section.items))
assert.deepEqual(targetSections.map(section => [section.id, section.label, section.iconClass]),
  directSections.map(section => [section.id, section.label, section.iconClass]))
assert.deepEqual(targetSections.map(section => section.label), ['Slot launch object', 'Slot', 'Transform'])
assert.deepEqual(target.filter(item => item.kind === 'image-preview').map(item => item.target), ['item', 'slot'])
const fallback = projectObjectEditorFormSections(undefined, { ...slotForm, groupTarget: false })
assert.deepEqual(fallback, [])
for (const projected of [targetSections, directSections]) {
  assert.deepEqual(projected.map(section => section.id), ['slot-item', 'slot-image', 'slot-transform'])
  assert.deepEqual(projected.map(section => isObjectEditorItemSection(section.items)), [true, false, false])
  assert.deepEqual(projected.map(section => !!section.defaultCollapsed), [false, true, true])
  const item = itemTree(projected[0].items)
  const disclosure = item.find(entry => entry.kind === 'transform-disclosure')
  assert.equal(disclosure.label, 'Launch object transform')
  assert.equal(disclosure.target, 'item')
  const size = item.find(entry => entry.kind === 'group' && entry.group === 'transform.size')
  assert.equal(size.sizeLink.row.field, 'slot.itemSizeLinked')
  assert.equal(size.sizeLink.row.target, 'item')
  const slotSize = itemTree(projected[2].items).find(entry => entry.kind === 'group' && entry.group === 'transform.size')
  assert.equal(slotSize.target, 'slot')
  assert.equal(slotSize.sizeLink.row, size.sizeLink.row)
  assert.ok(!item.some(entry => entry.row?.field === 'slot.itemSizeLinked'))
  assert.ok(!projected.slice(1).some(section => itemTree(section.items).some(entry => entry.kind === 'transform-disclosure')))
  assert.ok(!projected.some(section => itemTree(section.items).some(entry => entry.row?.field === 'image.nineSlice.borderDensity')))
}
const slotTransformFields = sectionClipboardFields(directSections[2].items, [], () => undefined,
  (field, target) => row(field, 'number', target))
assert.deepEqual(slotTransformFields.filter(field => field.target === 'item'), [{ field: 'slot.itemSizeLinked', target: 'item' }])
assert.ok(slotTransformFields.some(field => field.field === 'object.sizeRatio' && field.target === 'slot'))
assert.ok(!slotTransformFields.some(field => field.field === 'object.width'))
assert.ok(![...target, ...direct].some(item => ['image.offsetX', 'image.offsetY', 'image.scale'].includes(item.row?.field)))
assert.ok(direct.some(item => item.group === 'transform.position'))
assert.deepEqual(target.filter(item => item.group === 'transform.position').map(item => item.target), ['item'])
assert.deepEqual(properties.filter(item => item.row).map(item => item.row.field),
  ['objectGroup.countX', 'objectGroup.countY', 'objectGroup.spaceY'])
assert.deepEqual(transform.filter(item => item.row).map(item => item.row.field), ['object.x', 'object.y', 'object.rotation'])
assert.deepEqual(target.filter(item => item.group === 'transform.size').map(item => item.target), ['item', 'slot'])
assert.deepEqual(target.filter(item => item.row?.field === 'object.rotation').map(item => item.row.target), ['item', 'slot'])
assert.notEqual(editorRowKey(row('object.rotation')), editorRowKey({ ...row('object.rotation'), groupTargetTransform: true }))

const empty = projectObjectEditorFormSections(slotLayout, { ...slotForm, groupTarget: true, korean: true, emptySlot: true,
  fields: [image('slot'), { ...row('slot.itemSizeLinked', 'boolean', 'item'), disabled: true }],
  transformRows: scopedTransforms,
  actionAvailable: (action, target) => actionAvailable(action, target) || (target === 'item' && ['slot.empty', 'slot.createItem'].includes(action)),
})
const emptyItems = itemTree(empty.flatMap(section => section.items))
assert.deepEqual(emptyItems.filter(item => item.action).map(item => item.action), ['slot.empty', 'slot.createItem'])
assert.deepEqual(emptyItems.filter(item => item.group === 'transform.size').map(item => item.target), ['slot'])
assert.equal(emptyItems.find(item => item.group === 'transform.size').sizeLink.row.disabled, true)
assert.ok(!emptyItems.some(item => item.row?.field === 'slot.itemSizeLinked'))
assert.ok(!itemTree(empty[0].items).some(item => item.kind === 'transform-disclosure'))
assert.ok(!empty.some(section => isObjectEditorItemSection(section.items)))
assert.deepEqual(empty.map(section => section.label), ['슬롯 실행 객체', '슬롯', '트랜스폼'])
const launch = projectObjectEditorFormSections(prefabLayouts['general-object'], { ...slotForm, groupTarget: true,
  fields: [image(), row('click.target', 'launchTarget')], transformRows: [...size(), ...transforms],
})
const launchItems = itemTree(launch.flatMap(section => section.items))
assert.ok(launchItems.some(item => item.group === 'item.launch'))
assert.equal(launchItems.filter(item => item.group === 'transform.size').length, 1)
assert.equal(launchItems.filter(item => item.row?.field === 'object.rotation').length, 1)
const standaloneLaunch = projectObjectEditorFormSections(undefined, { ...slotForm, groupTarget: false, fields: [image(), row('item.name', 'text'), row('click.target', 'launchTarget'),
    { ...row('text.content', 'text'), group: 'text' }], transformRows: [...size(), ...transforms],
})
assert.deepEqual(standaloneLaunch, [])
const noRows = projectObjectEditorGroupPrefabSections([], [], false)
assert.equal(noRows[0].label, 'Group properties')

const count = row('objectGroup.countX')
assert.deepEqual(withGroupPrefabCommitBehavior(count), { ...count, commitOnly: true, commitSteps: true, commitStepOnRelease: true })
for (const field of ['objectGroup.countY', 'objectGroup.spaceX', 'objectGroup.spaceY']) {
  const option = withGroupPrefabCommitBehavior(row(field))
  assert.equal(option.commitSteps, true)
  assert.equal(option.commitStepOnRelease === true, field.endsWith('countY'))
}
assert.equal(count.commitOnly, undefined)
assert.equal(withGroupPrefabCommitBehavior(options[3]), options[3])
assert.equal(withGroupPrefabCommitBehavior(transforms[0]), transforms[0])

for (const file of ['ui/src/features/editor/ObjectEditorApp.vue', `${components}ObjectEditorGroupPrefabTarget.vue`, `${components}ObjectEditorGroupProperties.vue`,
  `${components}ObjectEditorField.vue`, `${components}EditorDraftInput.vue`, `${components}ObjectEditorSlider.vue`,
  `${components}ObjectEditorSizeRatio.vue`, `${components}LaunchTargetInput.vue`,
  `${components}ObjectEditorAppPicker.vue`,
  `${components}ObjectEditorImagePreview.vue`, `${components}ObjectEditorImageDetails.vue`, `${components}ObjectEditorPreview.vue`,
  `${components}ObjectEditorGroup.vue`, `${components}ObjectEditorLayoutItems.vue`, `${components}ObjectEditorColorGesture.vue`,
  `${components}ObjectEditorLayoutSections.vue`, `${components}ObjectEditorSectionClipboardMenu.vue`,
  'ui/src/components/color-picker/index.vue']) {
  const filename = fileURLToPath(new URL(file, root))
  const { descriptor, errors } = parse(readFileSync(filename, 'utf8'), { filename })
  assert.deepEqual(errors, [])
  const script = compileScript(descriptor, { id: filename })
  const template = compileTemplate({ source: descriptor.template.content, filename, id: filename,
    compilerOptions: { bindingMetadata: script.bindings } })
  assert.deepEqual(template.errors, [])
}

const sectionMenuTemplate = parse(readFileSync(new URL(`${components}ObjectEditorSectionClipboardMenu.vue`, root), 'utf8'))
  .descriptor.template.ast
const dropdown = sectionMenuTemplate.children.find(node => node.tag === 'ADropdown')
const overlay = dropdown.children.find(node => node.props?.some(prop => prop.name === 'slot' && prop.arg?.content === 'overlay'))
const [itemActions, ...menuItems] = overlay.children.find(node => node.tag === 'AMenu').children.filter(node => node.tag)
const itemName = node => node.props.find(prop => prop.name === 'key')?.value?.content ?? node.tag
assert.equal(itemActions.props.find(prop => prop.name === 'if').exp.content,
  'availability?.showEjectItem || availability?.showDeleteItem')
const itemMenuItems = itemActions.children.filter(node => node.tag)
assert.deepEqual(itemMenuItems.map(itemName), ['ejectItem', 'deleteItem', 'AMenuDivider'])
assert.equal(itemMenuItems[0].props.find(prop => prop.name === 'if').exp.content, 'availability?.showEjectItem')
assert.equal(itemMenuItems[1].props.find(prop => prop.name === 'if').exp.content, 'availability?.showDeleteItem')
assert.deepEqual(menuItems.map(itemName), ['copy', 'paste', 'AMenuDivider', 'reset'])
for (const item of [...itemMenuItems, ...menuItems].filter(node => node.tag === 'AMenuItem')) {
  assert.ok(item.props.some(prop => prop.name === 'bind' && prop.arg?.content === 'disabled'))
  assert.ok(item.children.every(node => !node.tag))
}

// Exercise the mounted component against a controlled bridge without a browser or Studio.
const vueUrl = installedUiModule('vue')
const decimalInputUrl = testFileModule('ui/src/decimalInput.ts')
function sfcModule(file, dependencies) {
  const filename = fileURLToPath(new URL(file, root))
  const { descriptor } = parse(readFileSync(filename, 'utf8'), { filename })
  return testModule(compileScript(descriptor, { id: filename }).content, { vue: vueUrl, ...dependencies }, filename)
}
const gestureUrl = testFileModule('ui/src/composables/useInputGesture.ts', { vue: vueUrl })
const draftUrl = testFileModule('ui/src/composables/useInputDraft.ts', { vue: vueUrl, './useInputGesture': gestureUrl })
const bridgeUrl = stubModule('let id = 0; export const requestId = () => String(++id); export const send = () => {};')
const numberUrl = stubModule('export const InputNumber = {};')
const { default: EditorDraftInput } = await import(sfcModule(`${components}EditorDraftInput.vue`, {
  'ant-design-vue': numberUrl,
  '../../../bridge': bridgeUrl,
  '../../../decimalInput': decimalInputUrl,
  '../../../composables/useInputDraft': draftUrl,
}))

class ArrowHandle {
  classList = { contains: name => name === 'ant-input-number-handler-up' }
  capture
  closest() { return this }
  setPointerCapture(id) { this.capture = id }
  hasPointerCapture(id) { return this.capture === id }
  releasePointerCapture() { this.capture = undefined }
}
globalThis.window = new EventTarget()
globalThis.document = { hasFocus: () => true }
globalThis.Element = ArrowHandle
globalThis.HTMLTextAreaElement = class {}
const renderer = createRenderer({ createComment: () => ({}), insert(node, parent) { node.parent = parent },
  remove() {}, parentNode: node => node.parent, nextSibling: () => null })
const draftComponent = { ...EditorDraftInput, render: () => null }
const turn = () => new Promise(resolve => setImmediate(resolve))
const pointer = (x = 0, type = 'pointermove', target = new ArrowHandle()) => ({
  isPrimary: true, button: 0, pointerId: 1, clientX: x, clientY: 0, type, target, preventDefault() {},
})
const key = value => ({ key: value, preventDefault() {}, stopPropagation() {} })
const input = value => ({ target: { value } })
function mountCount(send, preview = true, previewField = false, canvasBaseGeneration) {
  const calls = []
  const owner = ref('one')
  const child = ref()
  const app = renderer.createApp({ setup: () => () => h(draftComponent, {
    ref: child, row: withGroupPrefabCommitBehavior({ ...count, min: 1, max: 32, integer: true,
      ...(preview ? { groupCountPreview: true } : {}) }),
    value: 3, label: 'Columns', ownerKey: owner.value, commitSteps: true, previewField, canvasBaseGeneration,
    submit: (value, interaction, phase, canvasBase) => {
      const intent = { value, interaction, phase, canvasBase }
      calls.push(intent)
      return send?.(intent) ?? Promise.resolve({})
    },
  }) })
  app.mount({})
  return { control: child.value.$.setupState, calls, owner, unmount: () => app.unmount() }
}
const phases = fixture => fixture.calls.map(({ phase, value }) => [phase, value])
const assertOneGesture = fixture => assert.equal(new Set(fixture.calls.map(call => call.interaction)).size, 1)

for (const [type, rejected] of [['pointerup', false], ['pointercancel', false], ['pointerup', true]]) {
  const calls = []
  let accept
  const app = renderer.createApp(draftComponent, {
    row: { field: 'object.width', kind: 'number', integer: true, commitOnly: true },
    value: 3, label: 'Width', ownerKey: 'width', commitSteps: true,
    submit: (value, interaction, _phase, _canvasBase, inProgress) => {
      calls.push(['sample', interaction, value, inProgress])
      return new Promise(resolve => { accept = resolve })
    },
    settlePlacement: (interaction, canceled) => calls.push(['settled', interaction, canceled]),
  })
  const control = app.mount({}).$.setupState
  control.startStepDrag(pointer())
  control.endStepDrag(pointer(0, type))
  await turn()
  const interaction = calls[0][1]
  assert.deepEqual(calls, [['sample', interaction, 4, true]], 'a held step waits for native acceptance before settling')
  accept(rejected ? { error: 'rejected' } : { value: '4' })
  await turn()
  assert.deepEqual(calls.at(-1), ['settled', interaction, rejected || type === 'pointercancel'])
  app.unmount()
}

for (const start of ['typing', 'IME', 'step drag', 'commit-only typing']) {
  let canvasGeneration = '10'
  const hasPreview = start !== 'commit-only typing'
  const terminalPhase = hasPreview ? 'commit' : undefined
  const fenced = mountCount(({ phase }) => Promise.resolve(phase === terminalPhase ? { restoreValue: true } : {}),
    hasPreview, false, () => canvasGeneration)
  const { control, calls } = fenced
  if (start === 'IME') control.startComposition()
  else if (start === 'step drag') control.startStepDrag(pointer())
  else control.stepInput(input('8'))
  await turn()
  canvasGeneration = '11'
  if (start === 'IME') control.draft.inputProps.onCompositionend(input('8'))
  if (start === 'step drag') {
    control.moveStepDrag(pointer(16))
    control.endStepDrag(pointer(16, 'pointerup'))
  } else control.blur()
  await turn()
  assert.equal(calls.at(-1).phase, terminalPhase)
  assert.ok(calls.every(call => call.canvasBase === '10'), `${start} keeps the generation held before the canvas commit`)
  control.stepInput(input('9'))
  control.blur()
  await turn()
  assert.equal(calls.at(-1).canvasBase, '11', 'a new draft uses the latest displayed generation')
  fenced.unmount()
}

for (const [field, direction, controlValue, expected] of [
  ['objectGroup.spaceX', 'up', '-2.25', -3],
  ['objectGroup.spaceY', 'down', '-4.25', -4],
]) {
  const calls = []
  const app = renderer.createApp(draftComponent, {
    row: withGroupPrefabCommitBehavior({ ...row(field), integer: true, step: 1 }),
    value: -3.25, label: 'Spacing', ownerKey: field, commitSteps: true,
    submit: async value => { calls.push(value); return {} },
  })
  const control = app.mount({}).$.setupState
  const fraction = { target: { value: '7.5', selectionStart: null } }
  control.stepInput(fraction)
  control.stepKeydown(key('Enter'))
  await turn()
  assert.equal(fraction.target.value, '-3.25')
  assert.deepEqual(calls, [], 'typing a fraction and entering an unchanged saved value do not submit')

  const arrow = direction === 'up' ? 'ArrowUp' : 'ArrowDown'
  control.stepKeydown(key(arrow))
  control.keyboardStep(controlValue, { type: direction })
  control.stepKeyup(key(arrow))
  await turn()
  assert.deepEqual(calls, [expected], 'the first keyboard step from a saved fraction submits a whole value')

  control.cancel()
  control.startStepDrag(pointer())
  control.endStepDrag(pointer(0, 'pointerup'))
  await turn()
  assert.deepEqual(calls, [expected, -3], 'the step button also starts with a whole value')

  control.stepInput(input('-7'))
  control.stepKeydown(key('Enter'))
  await turn()
  assert.deepEqual(calls, [expected, -3, -7], 'negative whole spacing remains editable')
  app.unmount()
}

for (const close of ['cancel', 'unmount']) {
  const interrupted = mountCount()
  interrupted.control.draft.inputProps.onCompositionstart()
  let settled = 0
  const first = interrupted.control.flush().then(() => { ++settled })
  const second = interrupted.control.flush().then(() => { ++settled })
  await turn()
  assert.equal(settled, 0, 'both edit consumers wait for the active composition')
  if (close === 'unmount') interrupted.unmount()
  else interrupted.control.cancel()
  await turn()
  assert.equal(settled, 2, `each consumer settles when composition is interrupted by ${close}`)
  await Promise.all([first, second])
  assert.deepEqual(interrupted.calls, [])
  if (close === 'cancel') {
    const afterCancel = interrupted.control.flush().then(() => { ++settled })
    await turn()
    assert.equal(settled, 3, 'a consumer arriving after cancel does not wait for the discarded IME input')
    await afterCancel
    interrupted.unmount()
  }
}

const returning = mountCount()
returning.control.startStepDrag(pointer())
for (const x of [24, 44, 16, -4]) {
  await turn()
  returning.control.moveStepDrag(pointer(x))
}
await turn()
assert.deepEqual(phases(returning), [4, 10, 15, 8, 3].map(value => ['preview', value]))
returning.control.endStepDrag(pointer(-4, 'pointerup'))
await turn()
assert.deepEqual(phases(returning).slice(-1), [['cancel', 3]])
assertOneGesture(returning)
returning.unmount()

let release
const blocked = new Promise(resolve => { release = resolve })
const coalesced = mountCount(intent => intent.phase === 'preview' && intent.value === 4 ? blocked : undefined)
coalesced.control.startStepDrag(pointer())
for (const x of [24, 44, 20]) coalesced.control.moveStepDrag(pointer(x))
coalesced.control.endStepDrag(pointer(20, 'pointerup'))
assert.deepEqual(phases(coalesced), [['preview', 4]])
release({})
await turn()
assert.deepEqual(phases(coalesced), [['preview', 4], ['commit', 9]])
assertOneGesture(coalesced)
coalesced.unmount()

const typed = mountCount()
typed.control.stepInput(input('3'))
assert.deepEqual(typed.calls, [])
typed.control.stepInput(input('8'))
await turn()
typed.control.stepKeydown(key('Enter'))
await turn()
assert.deepEqual(phases(typed), [['preview', 8], ['commit', 8]])
assertOneGesture(typed)
typed.control.stepInput(input('9'))
await turn()
typed.control.stepKeydown(key('Escape'))
await turn()
assert.deepEqual(phases(typed).slice(-2), [['preview', 9], ['cancel', 9]])
assert.notEqual(typed.calls[0].interaction, typed.calls[2].interaction)
typed.unmount()

const invalidCount = mountCount()
invalidCount.control.stepInput(input('8'))
await turn()
invalidCount.control.stepInput(input('33'))
invalidCount.control.stepKeydown(key('Enter'))
await turn()
assert.deepEqual(phases(invalidCount), [['preview', 8], ['cancel', 8]])
assert.equal(invalidCount.control.draft.draft.value, '3')
assert.equal(invalidCount.control.draft.error.value, '')
invalidCount.unmount()

const rejectedCount = mountCount(({ phase }) => Promise.resolve(phase === 'commit' ? { restoreValue: true } : {}))
rejectedCount.control.stepInput(input('12'))
rejectedCount.control.stepKeydown(key('Enter'))
await turn()
assert.equal(rejectedCount.control.draft.draft.value, '3')
assert.equal(await rejectedCount.control.flush(), '')
rejectedCount.unmount()

let resolveOldCount
const oldCountAck = new Promise(resolve => { resolveOldCount = resolve })
const newerCount = mountCount(({ phase }) => phase === 'commit' ? oldCountAck : Promise.resolve({}))
newerCount.control.stepInput(input('8'))
newerCount.control.stepKeydown(key('Enter'))
await turn()
newerCount.control.stepInput(input('9'))
resolveOldCount({ restoreValue: true })
await turn()
assert.equal(newerCount.control.draft.draft.value, '9')
newerCount.unmount()

const keyboard = mountCount()
keyboard.control.stepKeydown(key('ArrowUp'))
keyboard.control.keyboardStep('4', { type: 'up' })
await turn()
keyboard.control.keyboardStep('5', { type: 'up' })
await turn()
assert.deepEqual(phases(keyboard), [['preview', 4], ['preview', 5]])
keyboard.control.stepKeyup(key('ArrowUp'))
await turn()
assert.deepEqual(phases(keyboard).slice(-1), [['commit', 5]])
assertOneGesture(keyboard)
keyboard.unmount()

const lostFocus = mountCount()
lostFocus.control.stepInput(input('8'))
await turn()
window.dispatchEvent(new Event('blur'))
await turn()
lostFocus.control.blur()
assert.deepEqual(phases(lostFocus), [['preview', 8], ['cancel', 8]])
assertOneGesture(lostFocus)
lostFocus.unmount()

const interrupted = mountCount()
interrupted.control.startStepDrag(pointer())
await turn()
await interrupted.control.settleTransform()
assert.deepEqual(phases(interrupted), [['preview', 4], ['cancel', 4]])
assertOneGesture(interrupted)
interrupted.control.endStepDrag(pointer(0, 'pointerup'))
assert.equal(interrupted.calls.length, 2)
interrupted.unmount()

const stale = mountCount()
stale.control.stepInput(input('8'))
await turn()
stale.owner.value = 'two'
await nextTick()
stale.control.stepKeydown(key('Enter'))
await turn()
assert.deepEqual(phases(stale), [['preview', 8]])
stale.unmount()

const legacy = mountCount(undefined, false)
legacy.control.startStepDrag(pointer())
legacy.control.moveStepDrag(pointer(24))
assert.deepEqual(legacy.calls, [])
legacy.control.endStepDrag(pointer(24, 'pointerup'))
await turn()
assert.deepEqual(phases(legacy), [[undefined, 10]])
legacy.unmount()

const shadowNumber = mountCount(undefined, false, true)
shadowNumber.control.startStepDrag(pointer())
shadowNumber.control.moveStepDrag(pointer(12))
await shadowNumber.control.flush()
assert.deepEqual(phases(shadowNumber), [['preview', 4], ['commit', 7]])
assertOneGesture(shadowNumber)
shadowNumber.unmount()

// Retiring a mounted slider runs the same cancel path as a native selection change.
const componentUrl = stubModule('export default {};')
const editorQueueUrl = testFileModule(`${components}objectEditorGesture.ts`)
const { default: ObjectEditorSlider } = await import(sfcModule(`${components}ObjectEditorSlider.vue`, {
  '../../../bridge': bridgeUrl,
  '../../../decimalInput': decimalInputUrl,
  './objectEditorGesture': editorQueueUrl,
  '../../../components/default-snap-slider/index.vue': componentUrl,
}))
const slider = renderer.createApp({ ...ObjectEditorSlider, render: () => null }, {
  row: row('object.rotation'), value: 20, mixed: false, label: 'Rotation', ownerKey: 'old-object',
  inputId: 'rotation', disabled: false, defaultSuffix: '', range: { min: 0, max: 360, step: 1, defaultValue: 0 },
  submit: async () => ({}),
})
const mountedSlider = slider.mount({})
assert.doesNotThrow(() => mountedSlider.cancel())
slider.unmount()

const angleValue = ref(-10)
const angleOwner = ref('angle-owner')
const angleField = ref()
const angleSubmissions = []
const angleComponent = { ...ObjectEditorSlider, render: () => null }
const angleEditor = renderer.createApp({ setup: () => () => h(angleComponent, {
  ref: angleField, row: row('object.rotation'), value: angleValue.value, mixed: false, label: 'Rotation', ownerKey: angleOwner.value,
  inputId: 'angle-rotation', disabled: false, defaultSuffix: '', range: rotationRange, projectValue: displayRotation,
  equivalentEndpoints: true,
  submit: async (value, _gesture, finished) => {
    angleSubmissions.push([value, finished])
    if (finished) angleValue.value = value % 360
    return { applied: true }
  },
}) })
angleEditor.mount({})
const angleControl = angleField.value.$.setupState
assert.equal(angleControl.shownValue, 350)
angleControl.preview(340)
angleControl.cancelGesture()
await turn()
assert.deepEqual(angleSubmissions, [[340, false], [350, true]])
angleControl.finish(360)
await turn()
assert.equal(angleControl.shownValue, 360)
angleOwner.value = 'next-angle-owner'
await nextTick()
assert.equal(angleField.value.$.setupState.shownValue, 0)
angleEditor.unmount()

const samples = []
let acceptSample
const sampleInFlight = new Promise(resolve => { acceptSample = resolve })
const shadowOpacity = 'image.shadow.opacity'
const shadowSlider = renderer.createApp({ ...ObjectEditorSlider, render: () => null }, {
  row: row(shadowOpacity), value: null, mixed: true, label: 'Opacity', ownerKey: 'shadow-scope',
  inputId: 'opacity', disabled: false, restoreOnCancel: true, defaultSuffix: '',
  range: { min: 0, max: 100, step: 1, defaultValue: 50 },
  submit: (value, gesture, finished, canceled) => {
    samples.push({ value, gesture, finished, canceled })
    return samples.length === 1 ? sampleInFlight : Promise.resolve({})
  },
})
const shadowControl = shadowSlider.mount({}).$.setupState
shadowControl.preview(25)
shadowControl.preview(30)
shadowControl.preview(35)
shadowControl.finish(40)
assert.deepEqual(samples.map(sample => sample.value), [25])
acceptSample({ error: 'Preview was rejected' })
await turn()
assert.deepEqual(samples.map(sample => [sample.value, sample.finished]), [[25, false], [40, true]])
assert.equal(samples[0].gesture, samples[1].gesture)
shadowControl.preview(80)
shadowControl.cancelGesture()
await turn()
assert.deepEqual(samples.slice(2).map(sample => [sample.value, sample.canceled]), [[80, undefined], [50, true]])
assert.equal(samples[2].gesture, samples[3].gesture)
shadowSlider.unmount()

function mountAdaptiveSize(initialValue = 100, submit = async () => ({ applied: true })) {
  const value = ref(initialValue)
  const owner = ref('size-owner')
  const child = ref()
  const calls = []
  const component = { ...ObjectEditorSlider, render: () => null }
  let releases = 0
  const app = renderer.createApp({ setup: () => () => h(component, {
    ref: child, row: row('object.imageSizePercent'), value: value.value, mixed: false, label: 'Size',
    ownerKey: owner.value, inputId: 'adaptive-size', disabled: false, defaultSuffix: '',
    adaptiveMaximum: true, restoreOnCancel: true, range: { min: 0, max: 1000, step: 1, defaultValue: 100 },
    submit: async (next, gesture, finished, canceled) => {
      const currentOwner = owner.value
      calls.push({ value: next, gesture, finished, canceled })
      const result = await submit(next, finished, canceled)
      if (result.applied && currentOwner === owner.value) value.value = next
      return result
    },
  }) })
  app.mount({})
  const control = child.value.$.setupState
  control.slider = { finish() {}, releaseFocus() { ++releases } }
  return { value, owner, calls, control, releases: () => releases, unmount: () => app.unmount() }
}

const adaptive = mountAdaptiveSize()
assert.equal(adaptive.control.maximum, 200)
async function placeSize(slider, value, maximum) {
  slider.control.preview(value)
  await turn()
  assert.equal(slider.control.maximum, maximum)
  slider.control.finish(value)
  await turn()
}
await placeSize(adaptive, 200, 200)
assert.equal(adaptive.control.maximum, 300)
await placeSize(adaptive, 300, 300)
assert.equal(adaptive.control.maximum, 400)
assert.equal(adaptive.releases(), 2)
await placeSize(adaptive, 300, 400)
assert.equal(adaptive.control.maximum, 300)
adaptive.control.finish(300)
await turn()
assert.equal(adaptive.control.maximum, 400)
await placeSize(adaptive, 162, 400)
assert.equal(adaptive.control.maximum, 200)
assert.equal(adaptive.releases(), 3)
assert.deepEqual(adaptive.calls.filter(call => call.finished).map(call => call.value), [200, 300, 300, 300, 162])

adaptive.control.finish(200)
await turn()
adaptive.control.preview(280)
await turn()
adaptive.control.cancelGesture()
await turn()
assert.equal(adaptive.calls.at(-1).canceled, true)
assert.equal(adaptive.value.value, 200)
assert.equal(adaptive.control.maximum, 300)
const sent = adaptive.calls.length
adaptive.value.value = 410
await nextTick()
assert.equal(adaptive.control.maximum, 500)
adaptive.value.value = 162
await nextTick()
assert.equal(adaptive.control.maximum, 200)
assert.equal(adaptive.calls.length, sent)
adaptive.unmount()

const capped = mountAdaptiveSize(900)
capped.control.finish(900)
await turn()
assert.equal(capped.control.maximum, 1000)
await placeSize(capped, 1000, 1000)
assert.equal(capped.control.maximum, 1000)
assert.equal(capped.releases(), 1)
capped.unmount()

const rejectedSize = mountAdaptiveSize(100, async (_value, finished) => finished ? { error: 'Rejected' } : { applied: true })
await placeSize(rejectedSize, 200, 200)
assert.equal(rejectedSize.control.maximum, 200)
assert.equal(rejectedSize.releases(), 0)
assert.equal(rejectedSize.control.commitPending, false)
rejectedSize.unmount()

let applyRetiredSize
const retiredSize = mountAdaptiveSize(200, () => new Promise(resolve => { applyRetiredSize = resolve }))
retiredSize.control.finish(200)
retiredSize.owner.value = 'new-size-owner'
retiredSize.value.value = 410
await nextTick()
applyRetiredSize({ applied: true })
await turn()
assert.equal(retiredSize.control.maximum, 500)
assert.equal(retiredSize.releases(), 0)
retiredSize.unmount()

const snapSliderPath = 'ui/src/components/default-snap-slider/'
const antSliderUrl = stubModule('export const Slider = {};')
const { default: DefaultSnapSlider } = await import(sfcModule(`${snapSliderPath}index.vue`, {
  'ant-design-vue': antSliderUrl,
  './displayValue': testFileModule(`${snapSliderPath}displayValue.ts`, { '../../decimalInput': decimalInputUrl }),
  './snapValue': testFileModule(`${snapSliderPath}snapValue.ts`),
  '../../composables/useInputGesture': gestureUrl,
}))
const snapComponent = { ...DefaultSnapSlider, render: () => null }
const focusApp = renderer.createApp(snapComponent, { value: 200, defaultValue: 100 })
const focusSlider = focusApp.mount({}).$.setupState
globalThis.HTMLElement = class {
  blur() { document.activeElement = null }
}
const handle = new HTMLElement()
const otherHandle = new HTMLElement()
focusSlider.root = { contains: element => element === handle }
document.activeElement = handle
focusSlider.releaseFocus()
assert.equal(document.activeElement, null)
document.activeElement = otherHandle
focusSlider.releaseFocus()
assert.equal(document.activeElement, otherHandle)
focusApp.unmount()

// A second input can arrive before the first terminal native acknowledgement.
const linkedValue = ref(100)
const linkedHandle = ref()
const linkedOuter = ref()
let linkedCanvasGeneration = '41'
const linkedCanvasBases = []
let acknowledgeSize
const terminalSize = new Promise(resolve => { acknowledgeSize = resolve })
const linkedComponent = { ...ObjectEditorSlider, render(_context, _cache, _props, control) {
  return h(snapComponent, {
    ref: linkedHandle, value: control.shownValue, max: control.maximum, defaultValue: 100,
    displayMode: 'raw', commitAtMax: control.allowsCurrentMaxCommit, inputLocked: control.commitPending,
    onGestureStart: control.startGesture, onGestureEnd: control.endGesture,
    onPreview: control.preview, onAfterChange: control.finish, onCancel: control.cancelGesture,
  })
} }
const linkedApp = renderer.createApp({ setup: () => () => h(linkedComponent, {
  ref: linkedOuter, row: row('object.imageSizePercent'), value: linkedValue.value, ownerKey: 'linked-size', mixed: false,
  label: 'Size', inputId: 'linked-size', disabled: false, defaultSuffix: '', adaptiveMaximum: true,
  restoreOnCancel: true, range: { min: 0, max: 1000, step: 1, defaultValue: 100 },
  canvasBaseGeneration: () => linkedCanvasGeneration,
  submit: async (value, _gesture, finished, _canceled, canvasBase) => {
    linkedCanvasBases.push(canvasBase)
    if (finished) await terminalSize
    linkedValue.value = value
    return { applied: true }
  },
}) })
linkedApp.mount({})
const linkedEditor = linkedOuter.value.$
const linkedSlider = linkedHandle.value.$.setupState
linkedEditor.setupState.slider = linkedHandle.value
linkedSlider.root = { contains: element => element === handle }
linkedSlider.slider = { focus() { document.activeElement = handle } }
const mousePress = () => Object.assign(new Event('mousedown', { cancelable: true }), { button: 0 })
linkedSlider.startMouseInput(mousePress())
linkedCanvasGeneration = '42'
linkedSlider.updateValue(200)
linkedCanvasGeneration = '43'
window.dispatchEvent(new Event('mouseup'))
await turn()
assert.deepEqual(linkedCanvasBases, ['41', '41'], 'press, preview and release share the initial canvas generation')
assert.equal(linkedEditor.setupState.maximum, 200)
const secondPress = mousePress()
linkedSlider.startMouseInput(secondPress)
assert.equal(linkedSlider.gesture.active.value, false, 'a pending size commit must block a second press')
assert.equal(secondPress.defaultPrevented, true)
const endWhilePending = new Event('keydown', { cancelable: true })
Object.defineProperty(endWhilePending, 'key', { value: 'End' })
linkedSlider.keydown(endWhilePending)
assert.equal(endWhilePending.defaultPrevented, true)
assert.equal(document.activeElement, handle)
acknowledgeSize()
await turn()
assert.equal(linkedEditor.setupState.maximum, 300)
assert.equal(document.activeElement, null)
linkedSlider.startMouseInput(mousePress())
assert.equal(linkedSlider.gesture.active.value, true)
linkedSlider.updateValue(210)
window.dispatchEvent(new Event('mouseup'))
await turn()
assert.deepEqual(linkedCanvasBases.slice(-2), ['43', '43'], 'a new slider gesture takes a fresh generation')
linkedApp.unmount()

const cappedKeyboardBases = []
const cappedKeyboardApp = renderer.createApp(linkedComponent, {
  row: row('object.imageSizePercent'), value: 200, ownerKey: 'capped-keyboard', mixed: false,
  label: 'Size', inputId: 'capped-keyboard', disabled: false, defaultSuffix: '', adaptiveMaximum: true,
  restoreOnCancel: true, range: { min: 0, max: 1000, step: 1, defaultValue: 100 },
  canvasBaseGeneration: () => linkedCanvasGeneration,
  submit: async (_value, _gesture, finished, _canceled, canvasBase) => {
    cappedKeyboardBases.push([finished, canvasBase])
    return {}
  },
})
cappedKeyboardApp.mount({})
const cappedKeyboardSlider = linkedHandle.value.$.setupState
cappedKeyboardSlider.keydown(key('End'))
linkedCanvasGeneration = '44'
cappedKeyboardSlider.gesture.keyup(key('End'))
await turn()
assert.deepEqual(cappedKeyboardBases, [[true, '43']], 'a cap-only keyboard commit keeps its keydown generation')
cappedKeyboardApp.unmount()
delete document.activeElement
delete globalThis.HTMLElement

const colorPickerStub = stubModule('export default {}')
const colorHostStub = stubModule('export function provideSettingsUiHost(host) { return host }')
const { default: ObjectEditorColorGesture } = await import(sfcModule(`${components}ObjectEditorColorGesture.vue`, {
  '../../../bridge': bridgeUrl,
  '../../../composables/settingsUiHost': colorHostStub,
  '../../../components/color-picker/index.vue': colorPickerStub,
  './objectEditorGesture': editorQueueUrl,
}))
const colors = []
let acceptColor
const colorInFlight = new Promise(resolve => { acceptColor = resolve })
const colorApp = renderer.createApp({ ...ObjectEditorColorGesture, render: () => null }, {
  id: 'shadowColor', label: 'Shadow color', value: null, mixed: true, ownerKey: 'shadow-scope', disabled: false,
  submit: (value, gesture, phase) => {
    colors.push([value, gesture, phase])
    return colors.length === 1 ? colorInFlight : Promise.resolve({})
  },
})
const colorControl = colorApp.mount({}).$.setupState
await colorControl.setPopupOpen(true)
colorControl.editColor('#FF0000')
colorControl.editColor('#00FF00')
colorControl.editColor('#0000FF')
await colorControl.setPopupOpen(false)
assert.equal(colors.length, 1)
acceptColor({})
await turn()
assert.deepEqual(colors.map(([value,, phase]) => [value, phase]), [['#FF0000', 'preview'], ['#0000FF', 'commit']])
assert.equal(colors[0][1], colors[1][1])
colorControl.editColor('#AABBCC')
await turn()
assert.equal(colors.at(-1)[0], '#AABBCC')
assert.equal(colors.at(-1)[2], 'commit')
assert.notEqual(colors[1][1], colors[2][1])
colorApp.unmount()

const { createObjectEditorGestureQueue } = await import(editorQueueUrl)
let rejectPrevious
const previousGesture = new Promise(resolve => { rejectPrevious = resolve })
const rejectedQueue = createObjectEditorGestureQueue(({ owner }) => owner === 'old'
  ? previousGesture : Promise.resolve({ error: 'Current intent rejected' }))
const gesture = owner => ({ value: 1, phase: 'commit', interactionId: owner, owner })
const oldRequest = rejectedQueue.send(gesture('old'))
const oldError = rejectedQueue.takeError()
rejectedQueue.discard()
assert.strictEqual(rejectedQueue.send(gesture('new')), oldRequest)
let errorSettled = false
const newError = rejectedQueue.takeError().then(error => { errorSettled = true; return error })
await turn()
assert.equal(errorSettled, false)
rejectPrevious({ error: 'Old intent rejected' })
assert.equal(await oldError, '')
assert.equal(await newError, 'Current intent rejected')
assert.equal(await rejectedQueue.takeError(), '')

// Drive the real web message listener and ObjectEditor model receiver in memory.
const commands = []
const errors = []
const webview = new EventTarget()
webview.postMessage = command => commands.push(command)
window.chrome = { webview }
window.reportError = error => errors.push(error)
const userEditPatchUrl = testFileModule('ui/src/userEditPatch.ts')
const previewStub = stubModule('export function createPreviewBridge() { throw new Error("Unexpected preview bridge in the native fixture") }')
const nativeBridgeUrl = testModule(readFileSync(new URL('ui/src/bridge.ts', root), 'utf8').replace(/import\.meta\.env\.DEV/g, 'false'), {
  './userEditPatch': userEditPatchUrl,
  './dev/preview': previewStub,
}, 'ui/src/bridge.ts')
const presentationUrl = testFileModule('ui/src/composables/useNativePresentation.ts', { vue: vueUrl, '../bridge': nativeBridgeUrl })
const closeUrl = testFileModule('ui/src/features/editor/useObjectEditorClose.ts', { vue: vueUrl })
const editorControlsUrl = testFileModule(`${components}objectEditorControls.ts`, { vue: vueUrl })
const thumbnailCacheUrl = testFileModule('ui/src/features/assets/gallery/galleryThumbnailCache.ts')
const editorGalleryCacheUrl = testFileModule('ui/src/features/assets/gallery/objectEditorGalleryCache.ts', { './galleryThumbnailCache': thumbnailCacheUrl })
const buttonUrl = stubModule('export const Button = {}; export const Dropdown = {}; export const Menu = { Item: {} };')
const { default: ObjectEditorApp } = await import(sfcModule('ui/src/features/editor/ObjectEditorApp.vue', {
  'ant-design-vue': buttonUrl,
  '../../bridge': nativeBridgeUrl,
  '../../userEditPatch': userEditPatchUrl,
  '../../composables/useNativePresentation': presentationUrl,
  './useObjectEditorClose': closeUrl,
  '../../components/UiProvider.vue': componentUrl,
  './components/ObjectEditorAppPicker.vue': componentUrl,
  './components/ObjectEditorGroupPrefabTarget.vue': componentUrl,
  '../assets/gallery/ObjectEditorImageGallery.vue': componentUrl,
  './components/ObjectEditorImageDetails.vue': componentUrl,
  './components/ObjectEditorLayoutItems.vue': componentUrl,
  './components/ObjectEditorLayoutSections.vue': componentUrl,
  './components/ObjectEditorSectionBar.vue': componentUrl,
  './components/ObjectEditorSectionClipboardMenu.vue': componentUrl,
  './components/objectEditorControls': editorControlsUrl,
  '../assets/gallery/objectEditorGalleryCache': editorGalleryCacheUrl,
  './components/objectEditorGroupPrefab': groupPrefabUrl,
  './components/objectEditorImageStyle': shadowUrl,
  './components/objectEditorSectionClipboard': sectionClipboardUrl,
  './components/objectEditorLayout': layoutUrl,
}))
const editorApp = renderer.createApp({ ...ObjectEditorApp, render: () => null })
const editorState = editorApp.mount({}).$.setupState
const receiveEditor = (version, selection, extra = {}, userEdit) => webview.dispatchEvent(new MessageEvent('message', { data: {
  kind: 'model', model: {
    scene: { sceneId: 'test-scene', epoch: '1', generation: '1' },
    userEdit,
    objectEditor: { session: 'editor', targetVersion: version, selectionIds: [selection], ready: true,
      rows: [{ ...row('item.name', 'text'), value: 'Old name' }], ...extra },
  },
} }))
receiveEditor('1', '101')
let cancelHealthy = 0
let submitOldDraft = true
let throwFlush = true
editorState.rememberDraft('rotation', {
  cancel: () => { throw new Error('Retired slider') },
  flush() {
    if (throwFlush) { throwFlush = false; throw new Error('Retired control flush') }
    return Promise.resolve('')
  },
}, {})
editorState.rememberDraft('item.name', {
  cancel: () => { cancelHealthy++ },
  flush() {
    if (!submitOldDraft) return Promise.resolve('')
    submitOldDraft = false
    return editorState.submit(editorState.editorRows[0], 'Settled name').then(result => result.error || '')
  },
}, {})
receiveEditor('1', '101', { pendingSelection: { version: '7' } })
await turn()
const mutation = commands.find(command => command.action === 'objectEditor.set')
assert.deepEqual(mutation.selectionIds, ['101'])
assert.equal(mutation.value, 'Settled name')
assert.ok(!commands.some(command => command.action === 'objectEditor.selectionReady'))
receiveEditor('1', '101', { pendingSelection: { version: '8' } })
receiveEditor('1', '101', { pendingSelection: { version: '8' }, acks: [{ ...mutation, status: 'applied' }] })
await turn()
const ready = commands.filter(command => command.action === 'objectEditor.selectionReady')
assert.deepEqual(ready.map(command => [command.targetVersion, command.pendingVersion]), [['1', '8']])
receiveEditor('2', '303')
assert.deepEqual(editorState.model.objectEditor.selectionIds, ['303'])
assert.equal(cancelHealthy, 1)
assert.deepEqual(errors.map(error => error.message), ['Retired control flush', 'Retired slider'])

const gridOptions = {
  objectGroupPrefab: { prefabId: 'image-object', options: choices },
  rows: [{ ...row('objectGroup.spaceX'), value: 0 }],
}
receiveEditor('2', '303', gridOptions)
const rejectedSpacing = editorState.submit(editorState.editorRows[0], 1e308)
await turn()
const spacingCommand = commands.at(-1)
assert.equal(spacingCommand.field, 'objectGroup.spaceX')
receiveEditor('2', '303', { ...gridOptions, acks: [{ ...spacingCommand, status: 'rejected', restoreValue: true }] })
assert.deepEqual(await rejectedSpacing, { restoreValue: true })
assert.equal(editorState.rowValue(editorState.editorRows[0]), 0)
assert.equal(editorState.footerError, '')
const failedSpacing = editorState.submit(editorState.editorRows[0], 2)
await turn()
receiveEditor('2', '303', { ...gridOptions,
  acks: [{ ...commands.at(-1), status: 'rejected', error: 'Grid transaction failed' }],
})
assert.deepEqual(await failedSpacing, { error: 'Grid transaction failed' })
assert.equal(editorState.footerError, 'Grid transaction failed')

const floorAlpha = 'image.shadow.floor.alphaThreshold'
const outlineWidth = 'image.outline.width'
const fillStrength = 'image.colorFill.strength'
const imageSettings = [
  { ...row(shadowOpacity), value: null, mixed: true, min: 0, max: 1, step: 0.01, defaultValue: 0.5 },
  { ...row('image.shadow.type', 'select'), value: null, mixed: true },
  { ...row(floorAlpha), min: 0, step: 0.01, defaultValue: 0, value: 0.25 },
  { ...row(outlineWidth), min: 0, max: 10, step: 0.1, defaultValue: 2, value: 24 },
  { ...row('image.shadow.distance'), min: 0, max: 30, step: 1, defaultValue: 8, value: 60 },
  { ...row('image.shadow.blur'), min: 0, max: 50, step: 1, defaultValue: 6, value: 12 },
  { ...row('image.shadow.spread'), min: 0, max: 30, step: 1, defaultValue: 0, value: 0 },
  { ...row('image.colorFill.enabled', 'bool'), value: false },
  { ...row('image.colorFill.color', 'color'), value: '#0055ff' },
  { ...row(fillStrength), min: 0, max: 100, step: 1, defaultValue: 100, value: 100 },
]
const scopedImage = { ...image(), mixed: true, imageStyleToken: 'image-selection', imageStyleRows: imageSettings }
const [typeField, opacityField, distanceField, blurField, spreadField, outlineField, fillEnabled, fillColor, fillStrengthField] =
  shadowFields.projectImageStyleFields(imageSettings, undefined, 'fixture', true)
assert.deepEqual(typeField.row.options, [
  { value: 'original', label: '원본 복제' },
  { value: 'floor', label: '바닥 인식' },
])
assert.equal(opacityField.row.max, 100)
assert.equal(opacityField.row.mixed, true)
assert.deepEqual([distanceField, blurField, spreadField].map(({ row }) => [row.min, row.max, row.defaultValue, row.unit]),
  [[0, 30, 8, ''], [0, 50, 6, ''], [0, 30, 0, '']])
assert.deepEqual(shadowFields.projectImageStyleFields([
  { ...imageSettings[1], value: 'floor', mixed: false },
  imageSettings[2],
  imageSettings[0],
  row('image.shadow.spread'),
  row('image.shadow.blur'),
  row('image.shadow.distance'),
  row('image.shadow.angle'),
  row('image.shadow.color', 'color'),
], undefined, 'fixture', true).map(field => field.label), ['그림자 유형', '색상', '각도', '불투명도', '거리', '흐림', '확장'])
assert.equal(outlineField.row.unit, '%')
assert.deepEqual([outlineField.row.min, outlineField.row.max, outlineField.row.value, distanceField.row.value], [0, 10, 24, 60])
assert.equal(outlineField.label, '두께')
assert.deepEqual([fillEnabled.row.value, fillColor.row.value, fillStrengthField.label, fillStrengthField.row.unit,
  fillStrengthField.row.min, fillStrengthField.row.max, fillStrengthField.row.step, fillStrengthField.row.defaultValue],
  [false, '#0055ff', '강도', '%', 0, 100, 1, 100])
assert.equal(shadowFields.imageStyleWireValue(fillStrength, 35), 35)
const commonImageLayout = { editor: [{ id: 'image', title: resetLabels, items: [{ group: 'image.basic' }] }] }
const commonImageModel = { mode: 'common', selectionIds: ['303', '304'], layout: commonImageLayout }
receiveEditor('2', '303', { ...commonImageModel, rows: [{ ...image(), mixed: true }] })
let commonImageItem = itemTree(editorState.viewSections[0].items).find(item => item.kind === 'image-preview')
assert.equal(commonImageItem.detailsAction, undefined, 'a common image without a native style token can still be replaced')
receiveEditor('2', '303', { ...commonImageModel, rows: [scopedImage] })
commonImageItem = itemTree(editorState.viewSections[0].items).find(item => item.kind === 'image-preview')
assert.equal(commonImageItem.detailsAction.action, 'image.openAdjustment')
receiveEditor('2', '303', { rows: [scopedImage], selectionIds: ['303', '304'] })
const focusCalls = []
const panel = { scrollTop: 110, querySelector: selector => ({ focus: () => focusCalls.push(selector) }) }
editorState.defaultPanel = panel
await editorState.openImage(editorState.editorRows[0], 'details')
assert.equal(editorState.activeView.kind, 'image-details')
const shadowRow = { ...opacityField.row, imageStyleViewKey: editorState.activeView.key }
const preview = editorState.submitImageStyle(shadowRow, 65, 'gesture', 'preview')
const sample = commands.at(-1)
assert.deepEqual([sample.imageStyleToken, sample.imageStyleGesture, sample.value, sample.selectionIds], ['image-selection', 'preview', 0.65, ['303', '304']])
const publishEditorReceipt = (command, generation, fields = {}) => webview.dispatchEvent(new MessageEvent('message', { data: {
  kind: 'userEditPatch', patch: {
    sceneId: 'test-scene', epoch: '1', generation,
    userEdit: { acceptedGeneration: generation, durableGeneration: '1', applied: [{ ...command, status: 'applied', ...fields }] },
    ...(command.imageStyleGesture && command.imageStyleGesture !== 'preview' && fields.status !== 'rejected' ? { objectEditorImageStyle: {
      session: command.session, targetVersion: command.targetVersion, imageStyleToken: command.imageStyleToken,
      target: command.target, field: command.field, value: fields.value, mixed: fields.mixed,
    } } : {}),
  },
} }))
publishEditorReceipt(sample, '1', { value: 0.65, mixed: false })
assert.equal((await preview).applied, true)
assert.equal(editorState.imageStyleRows[0].mixed, true)
const commit = editorState.submitImageStyle(shadowRow, 80, 'gesture', 'commit')
const terminal = commands.at(-1)
publishEditorReceipt(terminal, '2', { value: 0.8, mixed: false })
assert.equal((await commit).value, '80')
assert.equal(editorState.imageStyleRows[0].value, 0.8)
assert.equal(editorState.imageStyleRows[0].mixed, false)
const outlineRow = { ...outlineField.row, imageStyleViewKey: editorState.activeView.key }
const outlinePreview = editorState.submitImageStyle(outlineRow, 0, 'outline-gesture', 'preview')
assert.equal(commands.at(-1).value, 0)
publishEditorReceipt(commands.at(-1), '2', { value: 0, mixed: false })
await outlinePreview
assert.equal(editorState.imageStyleRows.find(row => row.field === outlineWidth).value, 24)
const outlineCommit = editorState.submitImageStyle(outlineRow, 0, 'outline-gesture', 'commit')
publishEditorReceipt(commands.at(-1), '3', { value: 0, mixed: false })
assert.equal((await outlineCommit).value, '0')
assert.equal(editorState.imageStyleRows.find(row => row.field === outlineWidth).value, 0)
assert.equal(editorState.imageStyleRows.find(row => row.field === 'image.shadow.distance').value, 60)
const failedOutline = editorState.submitImageStyle(outlineRow, 4.5, 'failed-outline', 'commit')
const failedOutlineCommand = commands.at(-1)
const historyBefore = commands.filter(command => command.action === 'objectEditor.history').length
const interruptedUndo = editorState.runHistory(false)
publishEditorReceipt(failedOutlineCommand, '3', { status: 'rejected', error: 'Outline change failed' })
assert.equal((await failedOutline).error, 'Outline change failed')
await turn()
assert.equal(editorState.footerError, 'Outline change failed')
assert.equal(commands.filter(command => command.action === 'objectEditor.history').length, historyBefore)
await interruptedUndo
const retriedUndo = editorState.runHistory(false)
await turn()
const undoCommand = commands.at(-1)
assert.deepEqual([undoCommand.action, undoCommand.direction], ['objectEditor.history', 'undo'])
publishEditorReceipt(undoCommand, '4')
await retriedUndo
const rejectedPreview = editorState.submitImageStyle(outlineRow, 5, 'settled-outline', 'preview')
const rejectedPreviewCommand = commands.at(-1)
const outlineRegistration = {}
editorState.rememberDraft(outlineWidth, {
  cancel() {},
  async flush() {
    await rejectedPreview
    return (await editorState.submitImageStyle(outlineRow, 5, 'settled-outline', 'commit')).error || ''
  },
}, outlineRegistration)
const undoAfterPreviewFailure = editorState.runHistory(false)
publishEditorReceipt(rejectedPreviewCommand, '4', { status: 'rejected', error: 'Outline preview failed' })
await turn()
assert.equal(commands.at(-1).imageStyleGesture, 'commit')
publishEditorReceipt(commands.at(-1), '5', { value: 5, mixed: false })
await turn()
assert.equal(commands.at(-1).action, 'objectEditor.history')
assert.equal(editorState.footerError, '')
publishEditorReceipt(commands.at(-1), '6')
await undoAfterPreviewFailure
editorState.rememberDraft(outlineWidth, undefined, outlineRegistration)
panel.scrollTop = 0
await editorState.leaveEditorView()
await nextTick()
assert.equal(editorState.activeView.kind, 'default')
assert.equal(panel.scrollTop, 110)
assert.deepEqual(focusCalls, ['[data-image-details-shortcut=""]:enabled'])
await editorState.openImage(editorState.editorRows[0], 'details')
receiveEditor('3', '305', { rows: [{ ...scopedImage, imageStyleToken: 'replacement' }] })
assert.equal(editorState.activeView.kind, 'default')
const commandCount = commands.length
await editorState.submitImageStyle(shadowRow, 60, 'retired', 'commit')
assert.equal(commands.length, commandCount)

const densityField = 'image.nineSlice.borderDensity'
receiveEditor('3', '305', { slotEditor: true, rows: [
  { ...image('slot'), imageStyleToken: 'slot-details', imageStyleRows: imageSettings },
  { ...row(densityField, 'number', 'slot'), value: 1, imageStyleToken: 'slot-details' },
  { ...image('item'), imageStyleToken: 'item-details', imageStyleRows: imageSettings },
] })
await editorState.openImage(editorState.editorRows[0], 'details')
assert.equal(editorState.imageDetailsDensityRow.field, densityField)
assert.equal(editorState.imageDetailsDensityRow.target, 'slot')
const densityPreview = editorState.submitImageStyle(editorState.imageDetailsDensityRow, 0.6, 'density-draft', 'preview')
const densityPreviewCommand = commands.at(-1)
assert.deepEqual([densityPreviewCommand.imageStyleGesture, densityPreviewCommand.imageStyleToken, densityPreviewCommand.value],
  ['preview', 'slot-details', 0.6])
publishEditorReceipt(densityPreviewCommand, '6', { value: 0.6 })
await densityPreview
assert.equal(editorState.imageDetailsDensityRow.value, 1)
const densityCancel = editorState.submitImageStyle(editorState.imageDetailsDensityRow, 1, 'density-draft', 'cancel')
const densityCancelCommand = commands.at(-1)
assert.equal(densityCancelCommand.imageStyleGesture, 'cancel')
publishEditorReceipt(densityCancelCommand, '6', { value: 1 })
await densityCancel
assert.equal(editorState.imageDetailsDensityRow.value, 1)
const densityEdit = editorState.submitImageStyle(editorState.imageDetailsDensityRow, 1.4, 'density-gesture')
const densityCommand = commands.at(-1)
assert.deepEqual([densityCommand.action, densityCommand.target, densityCommand.field, densityCommand.value],
  ['objectEditor.set', 'slot', densityField, 1.4])
assert.equal(densityCommand.imageStyleGesture, 'commit')
const leavingSlotDetails = editorState.leaveEditorView()
await turn()
assert.equal(editorState.activeView.kind, 'image-details')
publishEditorReceipt(densityCommand, '6', { value: 1.4 })
assert.equal((await densityEdit).applied, true)
assert.equal(editorState.editorRows.find(entry => entry.field === densityField).value, 1.4)
await leavingSlotDetails
assert.equal(editorState.activeView.kind, 'default')
await editorState.openImage(editorState.editorRows[2], 'details')
assert.equal(editorState.activeView.editorTarget, 'item')
assert.equal(editorState.imageDetailsDensityRow, undefined)
assert.equal(editorState.imageStyleRows.length, imageSettings.length)
await editorState.leaveEditorView()

const closeDraft = {}
receiveEditor('3', '305', { layout: prefabLayouts['general-object'] })
const closeEvents = (kind, closeToken, targetVersion = '3') => webview.dispatchEvent(new MessageEvent('message', { data: {
  kind, closeToken, session: 'editor', targetVersion,
} }))
let closeName = '저장할 이름 🧪'
editorState.rememberDraft('item.name', {
  cancel() {},
  async flush(releasePointer, reason) {
    assert.deepEqual([releasePointer, reason], [true, 'close'])
    return (await editorState.submit(editorState.editorRows[0], closeName)).error || ''
  },
}, closeDraft)
closeEvents('objectEditorCloseRequested', 'close-1')
const nameCommand = commands.at(-1)
assert.deepEqual([nameCommand.action, nameCommand.value, nameCommand.selectionIds],
  ['objectEditor.set', closeName, ['305']])
assert.equal(editorState.closingEditor, true)
await turn()
assert.equal(commands.at(-1), nameCommand, 'the close waits for the native acceptance')
publishEditorReceipt(nameCommand, '7')
await turn()
const approvedClose = commands.at(-1)
assert.deepEqual([approvedClose.action, approvedClose.closeToken, approvedClose.session,
  approvedClose.targetVersion, approvedClose.sceneId, approvedClose.targetEpoch],
  ['objectEditor.closeReady', 'close-1', 'editor', '3', 'test-scene', '1'])
closeEvents('objectEditorCloseCanceled', 'stale')
assert.equal(editorState.closingEditor, true)
webview.dispatchEvent(new MessageEvent('message', { data: { kind: 'hidden' } }))
assert.equal(editorState.closingEditor, false)

closeName = 'stale name'
receiveEditor('4', '306', { layout: prefabLayouts['general-object'] })
closeEvents('objectEditorCloseRequested', 'close-2', '4')
const staleNameCommand = commands.at(-1)
assert.equal(staleNameCommand.value, closeName)
receiveEditor('5', '307', { layout: prefabLayouts['general-object'] })
await turn()
const canceledClose = commands.findLast(command => command.closeToken === 'close-2')
assert.deepEqual([canceledClose.action, canceledClose.targetVersion, canceledClose.selectionIds],
  ['objectEditor.closeCanceled', '4', ['306']])
publishEditorReceipt(staleNameCommand, '8')
await turn()
assert.ok(!commands.some(command => command.action === 'objectEditor.closeReady' && command.closeToken === 'close-2'))
editorState.rememberDraft('item.name', undefined, closeDraft)

receiveEditor('5', '306', gridOptions)
const changedGroupType = editorState.submitPrefabTypeChange('bubble-slot')
await turn()
const groupTypeCommand = commands.at(-1)
assert.deepEqual([groupTypeCommand.action, groupTypeCommand.field, groupTypeCommand.value, groupTypeCommand.selectionIds],
  ['objectEditor.set', 'objectGroup.prefabType', 'bubble-slot', ['306']])
receiveEditor('5', '306', { ...gridOptions, acks: [{ ...groupTypeCommand, status: 'rejected', error: 'Conversion rejected' }] })
await changedGroupType
assert.equal(editorState.groupPrefab.prefabId, 'image-object')
assert.equal(editorState.footerError, 'Conversion rejected')

webview.dispatchEvent(new MessageEvent('message', { data: { kind: 'objectEditorVisibility', visible: true } }))
receiveEditor('6', '307', { slotEditor: true, layout: slotLayout, rows: scopedRows, itemId: '308', customEditor: 'slot-item' })
await nextTick()
assert.deepEqual([...editorState.slotItemSections], ['custom/slot-item'])
const publishSectionReceipt = (command, receipt) => webview.dispatchEvent(new MessageEvent('message', { data: {
  kind: 'objectEditorSectionClipboard', clientId: command.clientId, sequence: command.sequence, ...receipt,
} }))
const canChangeItem = editorState.querySectionClipboard('editor', [], true)
const itemQuery = commands.at(-1)
assert.deepEqual([itemQuery.action, itemQuery.itemSection, itemQuery.fields], ['objectEditor.sectionClipboard.query', true, []])
publishSectionReceipt(itemQuery, { status: 'ready', canReset: true,
  showEjectItem: true, canEjectItem: true, showDeleteItem: true, canDeleteItem: true })
assert.deepEqual(await canChangeItem,
  { canCopy: false, canPaste: false, canReset: true, showEjectItem: true, canEjectItem: true,
    showDeleteItem: true, canDeleteItem: true, clipboardRevision: undefined })

await editorState.submitSectionClipboard('ejectItem', 'editor', () => [{ field: 'object.rotation', target: 'slot' }])
assert.equal(commands.at(-1), itemQuery)

for (const [action, fields, itemSection] of [
  ['reset', [{ field: 'object.rotation', target: 'slot' }], undefined],
  ['ejectItem', [], true],
  ['deleteItem', [], true],
]) {
  const submit = editorState.submitSectionClipboard(action, 'editor', () => fields, undefined, itemSection)
  await turn()
  const sent = commands.at(-1)
  assert.deepEqual([sent.action, sent.fields, sent.itemSection, sent.selectionIds, sent.expectedGeneration],
    [`objectEditor.sectionClipboard.${action}`, fields, itemSection, ['307'], '1'])
  publishSectionReceipt(sent, { status: 'applied', applied: 1 })
  await submit
}

const imageEditor = { rows: [{ ...row('image.path', 'imageFile'), value: 'Before', imageGalleryAvailable: true }] }
receiveEditor('7', '309', imageEditor)
await editorState.openImage(editorState.editorRows[0])
const galleryId = editorState.galleryView.galleryId
const galleryApplies = () => commands.filter(command => command.action === 'objectEditor.galleryApply')
const previousImage = editorState.applyGalleryImage('first')
const nextImage = editorState.applyGalleryImage('second')
await previousImage
const [firstImageCommand, secondImageCommand] = galleryApplies().slice(-2)
assert.deepEqual([firstImageCommand.entryId, secondImageCommand.entryId], ['first', 'second'])
assert.equal(editorState.galleryApply.entryId, 'second', 'superseding a Promise cannot release the latest attempt')
await editorState.applyGalleryImage('second')
await editorState.applyGalleryImage()
assert.equal(commands.at(-1), secondImageCommand, 'do not repeat the pending image or start the file picker during it')
receiveEditor('7', '309', { ...imageEditor, acks: [{ ...firstImageCommand, status: 'applied' }] })
await turn()
assert.equal(editorState.galleryApply.entryId, 'second', 'an older approval does not clear the active attempt')
receiveEditor('7', '309', { ...imageEditor, acks: [{ ...secondImageCommand, status: 'rejected', error: 'Current image rejected' }] })
await nextImage
assert.equal(editorState.applyingGallery, false)
assert.equal(editorState.galleryView.galleryId, galleryId)
assert.equal(editorState.footerError, 'Current image rejected')

const importingImages = editorState.applyGalleryImage()
const importCommand = commands.at(-1)
assert.equal(importCommand.action, 'objectEditor.pickFile')
webview.dispatchEvent(new MessageEvent('message', { data: { kind: 'objectEditorVisibility', visible: false } }))
assert.equal(editorState.galleryView, undefined)
assert.equal(editorState.historyUnavailable, true, 'hiding the gallery cannot release the file import guard')
webview.dispatchEvent(new MessageEvent('message', { data: { kind: 'objectEditorVisibility', visible: true } }))
const reopenGallery = editorState.openImage(editorState.editorRows[0])
await turn()
assert.equal(editorState.galleryView, undefined, 'wait for the file receipt before opening its catalog again')
receiveEditor('7', '309', { ...imageEditor, acks: [{ ...importCommand, status: 'applied' }] })
await Promise.all([importingImages, reopenGallery])
assert.notEqual(editorState.galleryView.galleryId, galleryId)
assert.equal(editorState.historyUnavailable, false)

const commonGroupModel = { mode: 'common', selectionIds: ['310', '311'], editScope: 'selection',
  objectGroupPrefab: { prefabId: null, options: [] }, groupMembersAvailable: true,
  rows: options.filter(option => option.field === 'objectGroup.countX' || option.field === 'objectGroup.spaceY'),
  transformRows: transforms.filter(transform => transform.field !== 'object.scale') }
receiveEditor('8', '310', commonGroupModel)
assert.equal(editorState.canEditGroupTarget, true, 'a shared type choice is not required to edit the live members')
assert.deepEqual(editorState.viewSections.map(section => section.id), ['group-prefab/properties', 'group-prefab/transform'])
const openingMembers = editorState.switchGroupTarget()
await turn()
const openMembersCommand = commands.findLast(command => command.action === 'objectEditor.openGroupMembers')
assert.deepEqual([openMembersCommand.field, openMembersCommand.targetVersion, openMembersCommand.selectionIds],
  ['@openGroupMembers', '8', ['310', '311']])
receiveEditor('8', '310', { ...commonGroupModel, acks: [{ ...openMembersCommand, status: 'applied' }] })
await turn()
assert.equal(editorState.groupMembersEdit, false)
assert.equal(editorState.switchingGroupTarget, true, 'an acknowledgement cannot publish the member view')
const commonMemberModel = { mode: 'common', selectionIds: ['310', '311'], editScope: 'groupMembers',
  layoutByTarget: {}, rows: [...scopedRows, row('click.target', 'launchTarget', 'item')], transformRows: size('slot'), slotEditor: true }
receiveEditor('9', '310', commonMemberModel)
await openingMembers
assert.equal(editorState.groupMembersEdit, true)
assert.equal(editorState.switchingGroupTarget, false)
assert.ok(editorState.viewSections.some(section => section.id === 'custom/slot-item' &&
  itemTree(section.items).some(item => item.key === 'item/click.target')))
const closingMembers = editorState.leaveEditorView()
await turn()
const closeMembersCommand = commands.findLast(command => command.action === 'objectEditor.closeGroupMembers')
assert.deepEqual([closeMembersCommand.field, closeMembersCommand.targetVersion, closeMembersCommand.selectionIds],
  ['@closeGroupMembers', '9', ['310', '311']])
receiveEditor('10', '310', { ...commonGroupModel, acks: [{ ...closeMembersCommand, status: 'applied' }] })
await closingMembers
assert.equal(editorState.groupMembersEdit, false)
assert.deepEqual(editorState.viewSections.map(section => section.id), ['group-prefab/properties', 'group-prefab/transform'])

const imageClipboardFields = [{ field: 'image.path' }]
const clipboardImageDetails = (value, imageStyleToken) => ({ rows: [
  { ...image(), value, imageStyleToken, imageStyleRows: imageSettings },
] })
receiveEditor('11', '312', clipboardImageDetails('Source', 'source-details'))
await editorState.openImage(editorState.editorRows[0], 'details')
const queryImageClipboard = editorState.querySectionClipboard('imagePreview', imageClipboardFields)
const imageClipboardQuery = commands.at(-1)
assert.deepEqual([imageClipboardQuery.surface, imageClipboardQuery.imageStyleToken, imageClipboardQuery.fields,
  imageClipboardQuery.target], ['imagePreview', 'source-details', imageClipboardFields, undefined])
publishSectionReceipt(imageClipboardQuery, { status: 'ready', canCopy: true })
assert.equal((await queryImageClipboard).canCopy, true)
const copyImageProperties = editorState.submitSectionClipboard('copy', 'imagePreview', () => imageClipboardFields)
await turn()
const copyImageCommand = commands.at(-1)
assert.deepEqual([copyImageCommand.action, copyImageCommand.imageStyleToken, copyImageCommand.selectionIds],
  ['objectEditor.sectionClipboard.copy', 'source-details', ['312']])
assert.equal(copyImageCommand.value, undefined)
publishSectionReceipt(copyImageCommand, { status: 'copied', clipboardRevision: 'copied-image' })
await copyImageProperties
await editorState.leaveEditorView()

receiveEditor('12', '313', clipboardImageDetails('Destination', 'destination-details'))
await editorState.openImage(editorState.editorRows[0], 'details')
const pasteImageProperties = editorState.submitSectionClipboard('paste', 'imagePreview', () => imageClipboardFields, 'copied-image')
await turn()
const pasteImageCommand = commands.at(-1)
assert.deepEqual([pasteImageCommand.action, pasteImageCommand.imageStyleToken, pasteImageCommand.selectionIds,
  pasteImageCommand.fields, pasteImageCommand.clipboardRevision],
  ['objectEditor.sectionClipboard.paste', 'destination-details', ['313'], imageClipboardFields, 'copied-image'])
assert.equal(pasteImageCommand.value, undefined)
publishSectionReceipt(pasteImageCommand, { status: 'applied', applied: 1 })
await pasteImageProperties
editorApp.unmount()

const launchControlsUrl = stubModule('export const Button = {}; export const Select = {};')
const { default: LaunchTargetInput } = await import(sfcModule(`${components}LaunchTargetInput.vue`, {
  'ant-design-vue': launchControlsUrl,
  '../../../composables/useInputDraft': draftUrl,
}))
const launchApp = renderer.createApp({ ...LaunchTargetInput, render: () => null }, {
  value: { type: 'detailScene', name: 'Current' }, ownerKey: 'slot', korean: false, label: 'Launch target',
  portableLaunchOnly: true, detailSceneNames: ['Current', 'Next'],
  submit: async () => ({ error: 'Launch rejected' }), pick: async () => ({}),
})
const launchState = launchApp.mount({}).$.setupState
await launchState.chooseDetailScene('Next')
assert.equal(launchState.actionError, 'Launch rejected')
assert.equal(await launchState.flush(), 'Launch rejected')
assert.equal(await launchState.flush(), '')
launchApp.unmount()

const detailLaunchRequests = []
const detailLaunchValue = ref(null)
const detailLaunchNames = ref(['더보기 (2)', 'Inventory'])
const detailLaunchField = ref()
const testLaunchTarget = { ...LaunchTargetInput, render: () => null }
const detailLaunchApp = renderer.createApp({ setup: () => () => h(testLaunchTarget, {
  ref: detailLaunchField, value: detailLaunchValue.value, ownerKey: 'slot', korean: true, label: '실행 대상',
  portableLaunchOnly: true, detailSceneNames: detailLaunchNames.value,
  submit: async value => { detailLaunchRequests.push(value); detailLaunchValue.value = value; return {} },
  pick: async () => { assert.fail('A detail scene does not open the external target picker') },
}) })
detailLaunchApp.mount({})
const detailLaunchState = detailLaunchField.value.$.setupState
assert.deepEqual(detailLaunchState.choices.map(choice => choice.value), ['none', 'detailScene'])
assert.equal(detailLaunchState.choices[0].label, '없음')
assert.deepEqual(detailLaunchState.detailSceneChoices.map(choice => choice.value), ['더보기 (2)', 'Inventory'])
detailLaunchState.choose('detailScene')
await detailLaunchState.chooseDetailScene('더보기')
await detailLaunchState.chooseDetailScene('더보기 (2) ')
assert.deepEqual(detailLaunchRequests, [])
await detailLaunchState.chooseDetailScene('더보기 (2)')
await nextTick()
assert.equal(detailLaunchState.selectedDetailScene, '더보기 (2)')
detailLaunchNames.value = []
await nextTick()
await detailLaunchState.choose('none')
await nextTick()
assert.deepEqual(detailLaunchRequests, [{ type: 'detailScene', name: '더보기 (2)' }, null])
assert.equal(detailLaunchState.selectedChoice, 'none')
detailLaunchApp.unmount()

const launchRequests = []
const invalidLaunch = renderer.createApp({ ...LaunchTargetInput, render: () => null }, {
  value: { type: 'url', path: 'https://example.test' }, ownerKey: 'slot', korean: false, label: 'Launch target',
  detailSceneNames: ['Inventory'],
  submit: async value => { launchRequests.push(value); return {} }, pick: async () => ({}),
})
const invalidLaunchState = invalidLaunch.mount({}).$.setupState
assert.deepEqual(invalidLaunchState.choices.map(choice => choice.value), ['none', 'application', 'file', 'folder', 'url', 'detailScene'])
invalidLaunchState.pathDraft.inputProps.onCompositionstart()
let settledLaunchFlushes = 0
const launchFlushes = [invalidLaunchState.flush(), invalidLaunchState.flush()]
  .map(flush => flush.then(() => { ++settledLaunchFlushes }))
await turn()
assert.equal(settledLaunchFlushes, 0)
invalidLaunchState.cancel()
await turn()
assert.equal(settledLaunchFlushes, 2, 'cancel releases both launch-path consumers')
await Promise.all(launchFlushes)
invalidLaunchState.pathDraft.inputProps.onCompositionend(input('https://example.test'))
for (const invalid of ['htp://local', 'https:example.test', 'https:///example.test',
  'https://example.test/a b', 'https://exam\tple.test']) {
  invalidLaunchState.pathDraft.inputProps.onInput(input(invalid))
  assert.equal(await invalidLaunchState.flush(), '')
  assert.equal(invalidLaunchState.pathDraft.draft.value, 'https://example.test')
}
assert.deepEqual(launchRequests, [])
invalidLaunchState.pathDraft.inputProps.onInput(input('HTTPS://example.test/a%20b'))
assert.equal(await invalidLaunchState.flush(), '')
assert.deepEqual(launchRequests, [{ type: 'url', path: 'HTTPS://example.test/a%20b' }])
invalidLaunch.unmount()

const ratioSubmissions = []
let ratioCanvasGeneration = '10'
window.ratioControls = {
  clientId: 'test', disabled: ref(false), owner: () => 'ratio', rememberDraft() {},
  mixed: row => row.mixed, rowValue: row => row.value, transformPreview: () => undefined,
  canvasBaseGeneration: () => ratioCanvasGeneration,
  submit: async (_row, value, _interaction, _gesture, canvasBase) => {
    ratioSubmissions.push({ value, canvasBase })
    return { restoreValue: true }
  },
  translate: (_ko, en) => en,
}
const ratioControlsUrl = stubModule('export const useObjectEditorControls = () => window.ratioControls;')
const editorDraftStub = stubModule('export default {};')
const { default: ObjectEditorSizeRatio } = await import(sfcModule(`${components}ObjectEditorSizeRatio.vue`, {
  '../../../decimalInput': decimalInputUrl,
  './EditorDraftInput.vue': editorDraftStub,
  './objectEditorControls': ratioControlsUrl,
  './objectEditorLayout': layoutUrl,
}))
const ratioApp = renderer.createApp({ ...ObjectEditorSizeRatio, render: () => null }, {
  row: { ...row('object.sizeRatio', 'ratio'), value: { width: 2, height: 1 } },
})
const ratioState = ratioApp.mount({}).$.setupState
ratioState.change('width', '3')
ratioState.change('height', '0')
assert.equal(await ratioState.save(), '')
assert.deepEqual(ratioSubmissions, [])
assert.equal(ratioState.draft, undefined)
ratioState.change('width', '3', '9')
ratioCanvasGeneration = '11'
assert.equal(await ratioState.save(), '')
assert.deepEqual(ratioSubmissions, [{ value: { width: 3, height: 1 }, canvasBase: '9' }])
assert.equal(ratioState.draft, undefined)
ratioState.change('height', '2')
assert.equal(await ratioState.save(), '')
assert.deepEqual(ratioSubmissions.at(-1), { value: { width: 2, height: 2 }, canvasBase: '11' })
assert.equal(ratioState.draft, undefined)
ratioApp.unmount()
delete window.ratioControls

console.log('ObjectEditor prefab conversion and projection, section property actions, adaptive size, count and shadow gestures, selection handoff, and launch recovery passed.')
