import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import {
  installedUiModule, requireUi as require, root, stubModule, testFileModule, testModule, typescript as ts,
} from '../tools/hud-node-test-loader.mjs'

const patchUrl = testFileModule('ui/src/userEditPatch.ts')
const { applyUserEditPatch, retainNewerUserEdit, compareWireUnsigned, objectEditorAcknowledgements } = await import(patchUrl)
const interactiveStateUrl = testFileModule('ui/src/composables/interactiveUserEditState.ts', {
  '../userEditPatch': patchUrl,
})
const { InteractiveUserEditState } = await import(interactiveStateUrl)

const model = (generation = '10', durable = generation) => ({
  scene: { sceneId: 'scene', epoch: '2', generation },
  userEdit: { interactiveVersion: 1, bindingToken: 'binding', acceptedGeneration: generation, durableGeneration: durable,
    persistence: { phase: durable === generation ? 'saved' : 'saving' }, applied: [], instances: [
      { instanceId: 'a', controls: [{ id: 'active', value: false }, { id: 'scale', value: 1 }] },
      { instanceId: 'b', controls: [{ id: 'active', value: false }] },
    ] },
})
const control = (snapshot, instance, id) => snapshot.userEdit.instances.find(value => value.instanceId === instance).controls.find(value => value.id === id)
const patch = (generation, values = [], durable = '10', applied = []) => ({ sceneId: 'scene', epoch: '2', generation,
  userEdit: { acceptedGeneration: generation, durableGeneration: durable, persistence: { phase: 'saving' }, applied }, values })
let checks = 0
const check = callback => { callback(); ++checks }

check(() => assert.equal(compareWireUnsigned('18446744073709551615', '18446744073709551614'), 1))
const state = new InteractiveUserEditState('client')
const initial = model()
state.receive(initial)
let latest
for (let i = 0; i < 1000; ++i) latest = state.command(initial, 'a', control(initial, 'a', 'scale'), i + 2, `r${i}`, 'slider')
check(() => assert.equal(state.latest.size, 1))
check(() => assert.equal(latest.sequence, '1000'))
check(() => assert.equal(state.value('a', control(initial, 'a', 'scale')), 1001))
check(() => assert.equal(latest.interactionId, 'slider'))
const another = state.command(initial, 'b', control(initial, 'b', 'active'), true, 'other')
check(() => assert.equal(state.latest.size, 2))
let updated = applyUserEditPatch(initial, patch('11', [{ instanceId: 'a', controlId: 'scale', value: 1000.5 }], '10', [{
  clientId: 'client', instanceId: 'a', controlId: 'scale', sequence: '999', status: 'applied', value: 999, acceptedGeneration: '11',
}]))
state.receive(updated)
check(() => assert.equal(state.value('a', control(updated, 'a', 'scale')), 1001))
updated = applyUserEditPatch(updated, patch('12', [{ instanceId: 'a', controlId: 'scale', value: 1000.5 }], '10', [{
  clientId: 'client', instanceId: 'a', controlId: 'scale', sequence: '1000', status: 'applied', value: 1000.5, acceptedGeneration: '12',
}]))
state.receive(updated)
check(() => assert.equal(state.value('a', control(updated, 'a', 'scale')), 1000.5))
check(() => assert.equal(state.value('b', control(updated, 'b', 'active')), true))
check(() => assert.equal(state.latest.size, 1))
const oldSave = applyUserEditPatch(updated, patch('11', [{ instanceId: 'a', controlId: 'scale', value: 999 }], '11'))
check(() => assert.equal(control(oldSave, 'a', 'scale').value, 1000.5))
check(() => assert.equal(oldSave.userEdit.acceptedGeneration, '12'))
check(() => assert.equal(oldSave.userEdit.durableGeneration, '11'))
check(() => assert.equal(oldSave.scene.generation, '12'))
const lateFullModel = retainNewerUserEdit(updated, model('10'))
check(() => assert.equal(control(lateFullModel, 'a', 'scale').value, 1000.5))
check(() => assert.equal(lateFullModel.userEdit.persistence.phase, 'saving'))
check(() => assert.strictEqual(initial.userEdit.instances[1], updated.userEdit.instances[1]))
check(() => assert.notStrictEqual(initial.userEdit.instances[0], updated.userEdit.instances[0]))
check(() => assert.strictEqual(initial.userEdit.instances[0].controls[0], updated.userEdit.instances[0].controls[0]))
check(() => assert.equal(control(initial, 'a', 'scale').value, 1))
const galleryModel = { ...initial, objectEditor: {
  session: 'editor', targetVersion: '3', rows: [{ field: 'image.path', preview: 'data:image/png;base64,preview' }],
} }
const galleryAck = {
  session: 'editor', targetVersion: '3', clientId: 'client', field: 'image.offsetX', sequence: '1', status: 'applied', value: 12,
  acceptedGeneration: '11',
}
const galleryUpdated = applyUserEditPatch(galleryModel, patch('11', [], '10', [galleryAck]))
check(() => assert.strictEqual(galleryUpdated.objectEditor, galleryModel.objectEditor))
check(() => assert.deepEqual(objectEditorAcknowledgements(galleryUpdated, 'client'), [galleryAck]))
check(() => assert.equal(galleryUpdated.scene.generation, '11'))
const galleryFinished = applyUserEditPatch(galleryUpdated, patch('11', [], '10', [{ ...galleryAck, sequence: '2' }]))
check(() => assert.strictEqual(galleryFinished.objectEditor, galleryModel.objectEditor))
check(() => assert.equal(objectEditorAcknowledgements(galleryFinished, 'client')[0].sequence, '2'))
const staleGalleryReceipts = [
  { ...galleryAck, targetVersion: '2' }, { ...galleryAck, session: 'previous-session' },
  { ...galleryAck, clientId: 'other-client' }, { ...galleryAck, field: undefined },
]
const galleryReceiptModel = applyUserEditPatch(galleryFinished, patch('12', [], '10', [...staleGalleryReceipts, galleryAck]))
check(() => assert.deepEqual(objectEditorAcknowledgements(galleryReceiptModel, 'client'), [galleryAck]))
const rejected = { ...galleryAck, status: 'rejected', sequence: '3' }
check(() => assert.deepEqual(objectEditorAcknowledgements({ ...galleryModel,
  objectEditor: { ...galleryModel.objectEditor, acks: [rejected] } }, 'client'), [rejected]))
check(() => assert.strictEqual(applyUserEditPatch(updated, { ...patch('13'), sceneId: 'other' }), updated))
check(() => assert.strictEqual(applyUserEditPatch(updated, { ...patch('13'), epoch: '1' }), updated))
const wrongClient = applyUserEditPatch(updated, patch('13', [], '12', [{ ...another, status: 'rejected', clientId: 'other', error: 'bad' }]))
state.receive(wrongClient)
check(() => assert.equal(state.latest.size, 1))
state.receive(applyUserEditPatch(wrongClient, patch('13', [], '12', [{ ...another, status: 'rejected', error: 'Invalid value' }])))
check(() => assert.equal(state.latest.size, 0))
check(() => assert.equal(state.error, 'Invalid value'))
check(() => assert.equal(state.durableGeneration, '12'))
const failed = applyUserEditPatch(updated, { ...patch('12'), userEdit: { ...patch('12').userEdit, persistence: { phase: 'error', error: 'Disk full' } } })
check(() => assert.equal(control(failed, 'a', 'scale').value, 1000.5))
check(() => assert.equal(failed.userEdit.persistence.phase, 'error'))
const saved = applyUserEditPatch(failed, patch('12', [], '12'))
check(() => assert.equal(saved.userEdit.persistence.phase, 'saved'))
const huge = applyUserEditPatch(model('9007199254740992'), patch('9007199254740993', [{ instanceId: 'a', controlId: 'scale', value: 2 }], '9007199254740992'))
check(() => assert.equal(huge.userEdit.acceptedGeneration, '9007199254740993'))
check(() => assert.equal(control(applyUserEditPatch(huge, patch('9007199254740992', [{ instanceId: 'a', controlId: 'scale', value: 1 }])), 'a', 'scale').value, 2))
state.command(initial, 'a', control(initial, 'a', 'active'), true, 'last')
state.receive({ ...model(), userEdit: { ...model().userEdit, bindingToken: 'rebound' } })
check(() => assert.equal(state.latest.size, 0))
check(() => assert.equal(state.command({ ...initial, userEdit: {} }, 'a', control(initial, 'a', 'active'), true, 'legacy'), undefined))

const authorityState = new InteractiveUserEditState('authority-client')
const priorAuthority = model('14')
const priorIntent = authorityState.command(priorAuthority, 'a', control(priorAuthority, 'a', 'scale'), 2, 'old-authority')
const nextAuthority = applyUserEditPatch(priorAuthority, { ...patch('15'), userEdit: {
  ...patch('15').userEdit, bindingToken: 'retained-slot-origin', interactiveVersion: 1,
} })
authorityState.receive(nextAuthority)
check(() => assert.equal(authorityState.latest.size, 0))
check(() => assert.strictEqual(nextAuthority.userEdit.instances, priorAuthority.userEdit.instances))
const staleAuthorityModel = retainNewerUserEdit(nextAuthority, model('14'))
check(() => assert.equal(staleAuthorityModel.userEdit.bindingToken, 'retained-slot-origin'))
const nextIntent = authorityState.command(staleAuthorityModel, 'a', control(staleAuthorityModel, 'a', 'scale'), 3, 'new-authority')
check(() => assert.equal(nextIntent.bindingToken, 'retained-slot-origin'))
check(() => assert.equal(compareWireUnsigned(nextIntent.sequence, priorIntent.sequence), 1))

// Compile the scene option view and its shared interactive edit adapters.
const { parse, compileScript, compileTemplate } = require('@vue/compiler-sfc')
function compileView(path) {
  const filename = fileURLToPath(new URL(path, root))
  const { descriptor, errors } = parse(readFileSync(filename, 'utf8'), { filename })
  check(() => assert.deepEqual(errors, []))
  const script = compileScript(descriptor, { id: path })
  const template = compileTemplate({ source: descriptor.template.content, filename, id: path,
    compilerOptions: { bindingMetadata: script.bindings } })
  check(() => assert.deepEqual(template.errors, []))
  return script.content
}
const settingsView = compileView('ui/src/features/settings/App.vue')
const assetPageScript = compileView('ui/src/features/settings/scene/SceneSettingsPage.vue')
compileView('ui/src/features/settings/scene/ScenePreviewCard.vue')
const assetDialogScript = compileView('ui/src/features/settings/scene/AssetManagementDialog.vue')
const detailPanel = compileView('ui/src/features/settings/scene/DetailScenesPanel.vue')
const presetDialog = compileView('ui/src/features/assets/presets/PresetApplyDialog.vue')
const config = ts.getParsedCommandLineOfConfigFile(fileURLToPath(new URL('ui/tsconfig.json', root)), {}, {
  ...ts.sys, onUnRecoverableConfigFileDiagnostic: diagnostic => { throw new Error(ts.flattenDiagnosticMessageText(diagnostic.messageText, '\n')) },
})
const changedSources = ['ui/src/vite-env.d.ts', 'ui/src/bridge.ts', 'ui/src/userEditPatch.ts',
  'ui/src/composables/interactiveUserEditState.ts', 'ui/src/composables/useInteractiveUserEdit.ts',
  'ui/src/features/settings/scene/useSceneOptions.ts', 'ui/src/features/settings/scene/detailScenes.ts',
  'ui/src/features/settings/scene/assetSettings.ts',
  'ui/src/features/assets/presets/presetPlan.ts', 'ui/src/features/assets/presets/usePresetApply.ts']
  .map(file => fileURLToPath(new URL(file, root)))
const diagnostics = ts.getPreEmitDiagnostics(ts.createProgram(changedSources, config.options))
check(() => assert.equal(diagnostics.length, 0, ts.formatDiagnosticsWithColorAndContext(diagnostics, {
  getCurrentDirectory: () => fileURLToPath(root), getCanonicalFileName: file => path.normalize(file), getNewLine: () => '\n',
})))

const detailScenesUrl = testFileModule('ui/src/features/settings/scene/detailScenes.ts')
const { readDetailScenes, detailSceneRequiresSave } = await import(detailScenesUrl)
const details = { ...model('9007199254740999'), detailScenes: { canSwitch: true, canChange: true, revision: '7', items: [
  { id: '9007199254740995', name: '재료 (2)', open: false, objectCount: 2 },
  { id: '9007199254740994', name: 'Inventory', open: true, objectCount: 0, openEffectEnabled: false },
] } }
const initialDetailView = readDetailScenes(details)
const detailContext = { sceneId: 'scene', targetEpoch: '2', expectedGeneration: '9007199254740999', expectedDetailRevision: '7' }
check(() => assert.deepEqual(initialDetailView.items, [
  { ...details.detailScenes.items[0], openEffectEnabled: true }, details.detailScenes.items[1],
]))
check(() => assert.deepEqual(initialDetailView.context, detailContext))
check(() => assert.deepEqual(['create', 'rename', 'setOpenEffect', 'delete', 'open', 'close', 'edit']
  .map(action => detailSceneRequiresSave(`detailScene.${action}`)), [true, true, true, true, false, false, false]))

// Run the panel's actions against a controlled settings model on the existing Vue test renderer.
const { createRenderer, h, nextTick, ref } = require('vue')
const vueUrl = installedUiModule('vue')
const antUrl = stubModule('export const Button = {}, Dropdown = {}, Input = {}, InputNumber = {}, Menu = { Item: {} }, Modal = {}, Progress = {}, Select = {}, Switch = {}, Tabs = { TabPane: {} };')
const stubComponent = stubModule('export default {}')
const feedbackUrl = stubModule('export const feedback = []; export const showPreferenceFeedback = (...args) => feedback.push(args)')
const { feedback } = await import(feedbackUrl)
const { default: DetailScenesPanel } = await import(testModule(detailPanel, {
  vue: vueUrl,
  'ant-design-vue': antUrl,
  '@/components/preference-feedback': feedbackUrl,
  '../../../components/option-transition/index.vue': stubComponent,
  '../../../components/preference-option-group/index.vue': stubComponent,
  '../../../components/pro-list/index.vue': stubComponent,
  '../../../components/pro-list-item/index.vue': stubComponent,
  './detailScenes': detailScenesUrl,
  './ScenePreviewCard.vue': stubComponent,
  './useDetailScenePreviews': stubModule('export const useDetailScenePreviews = () => ({ observe: {}, rejectImage() {} });'),
}, 'DetailScenesPanel.vue'))
const animationFpsUrl = testFileModule('ui/src/config/animationFps.ts')
const localeUrl = testFileModule('ui/src/locale.ts', {
  './productName': testFileModule('ui/src/productName.ts'),
  './config/animationFps': animationFpsUrl,
})
const { messages } = await import(localeUrl)
const assetSettingsUrl = testFileModule('ui/src/features/settings/scene/assetSettings.ts')
const { assetVersion, displayAssetRevision, readAssetDeletePlan, readInstalledAssets } = await import(assetSettingsUrl)
check(() => assert.deepEqual(['r1.dev.500001', 'r2.dev.1000000', 'r1.dev.40'].map(displayAssetRevision),
  ['r1', 'r2', 'r1.dev.40']))
globalThis.HTMLElement ??= class HTMLElement {}
const detailCalls = []
const detailModals = []
const detailView = ref(initialDetailView)
const detailPanelRef = ref()
const detailRenderer = createRenderer({ createComment: () => ({}), insert() {}, remove() {}, parentNode() {}, nextSibling() {} })
const testDetailPanel = { ...DetailScenesPanel, render: () => null }
const detailApp = detailRenderer.createApp({ setup: () => () => h(testDetailPanel, {
  ref: detailPanelRef, view: detailView.value, locale: 'ko-KR', labels: messages['ko-KR'].detailSceneLabels,
  actionsTarget: null, active: true,
  submit: async command => { detailCalls.push(command); return {} }, onModal: open => { detailModals.push(open) },
}) })
detailApp.mount({})
const detailPanelState = detailPanelRef.value.$.setupState
const detailClick = { currentTarget: null }
const detailButton = {}
const settingsPress = { isTrusted: true, isPrimary: true, button: 0, currentTarget: detailButton }
const settingsClick = { isTrusted: true, detail: 1, currentTarget: detailButton }
const settingsKeyboardClick = { isTrusted: true, detail: 0, currentTarget: detailButton }
const nameKey = (key, isComposing = false) => Object.assign(new Event('keydown', { cancelable: true }), { key, isComposing })
const [closedDetail, openDetail] = initialDetailView.items
detailPanelState.addScene(detailClick)
detailPanelState.name = '새 세부 장면'
const detailEnter = nameKey('Enter', true)
const detailEscape = nameKey('Escape')
detailPanelState.handleNameKeydown(detailEnter)
detailPanelState.composingName = true
detailPanelState.handleNameKeydown(detailEscape)
check(() => assert.deepEqual([detailEnter.cancelBubble, detailEscape.cancelBubble, detailEscape.defaultPrevented, detailCalls],
  [true, true, false, []]))
detailPanelState.composingName = false
const ordinaryDetailEscape = nameKey('Escape')
detailPanelState.handleNameKeydown(ordinaryDetailEscape)
check(() => assert.equal(ordinaryDetailEscape.cancelBubble, false))
await detailPanelState.confirmDialog()
check(() => assert.deepEqual(detailCalls, [{ ...detailContext, action: 'detailScene.create', name: '새 세부 장면' }]))
check(() => assert.deepEqual(detailModals, [true, false]))

const beforeSwitch = detailCalls.length
detailPanelState.switchScene('detailScene.open', closedDetail, settingsClick)
detailPanelState.switchScene('detailScene.open', closedDetail, { ...settingsKeyboardClick, isTrusted: false })
detailPanelState.beginAction('detailScene.open', closedDetail, settingsPress)
detailView.value = { ...initialDetailView, context: { ...detailContext, expectedDetailRevision: '8' } }
await nextTick()
detailPanelState.switchScene('detailScene.open', closedDetail, settingsClick)
detailView.value = initialDetailView
await nextTick()
detailPanelState.beginAction('detailScene.open', closedDetail, settingsPress)
detailPanelState.cancelAction()
detailPanelState.switchScene('detailScene.open', closedDetail, settingsClick)
detailPanelState.beginAction('detailScene.open', closedDetail, settingsPress)
detailPanelState.switchScene('detailScene.close', openDetail, settingsClick)
check(() => assert.equal(detailCalls.length, beforeSwitch))

detailPanelState.beginAction('detailScene.open', closedDetail, settingsPress)
detailPanelState.switchScene('detailScene.open', closedDetail, settingsClick)
await nextTick()
detailPanelState.switchScene('detailScene.close', openDetail, settingsKeyboardClick)
await nextTick()
detailPanelState.switchScene('detailScene.edit', closedDetail, settingsKeyboardClick)
await nextTick()
check(() => assert.deepEqual(detailCalls.slice(-3), [
  { ...detailContext, action: 'detailScene.open', name: closedDetail.name },
  { ...detailContext, action: 'detailScene.close', name: openDetail.name },
  { ...detailContext, action: 'detailScene.edit', name: closedDetail.name },
]))

detailPanelState.manageScene('detailScene.rename', closedDetail, detailClick)
detailPanelState.name = '이름 수정'
await detailPanelState.confirmDialog()
check(() => assert.deepEqual(detailCalls.at(-1), { ...detailContext, action: 'detailScene.rename', id: closedDetail.id, name: '이름 수정' }))

const beforeEffects = detailCalls.length
detailPanelState.beginAction('detailScene.setOpenEffect', closedDetail, settingsPress)
const refreshedDetail = { ...closedDetail, openEffectEnabled: false }
detailView.value = { ...initialDetailView, items: [refreshedDetail, openDetail],
  context: { ...detailContext, expectedGeneration: '9007199254741000' } }
await nextTick()
await detailPanelState.toggleOpenEffect(refreshedDetail, settingsClick)
check(() => assert.equal(detailCalls.length, beforeEffects))
detailView.value = initialDetailView
await nextTick()
detailPanelState.beginAction('detailScene.setOpenEffect', closedDetail, settingsPress)
const disableDetailEffect = detailPanelState.toggleOpenEffect(closedDetail, settingsClick)
await detailPanelState.toggleOpenEffect(closedDetail, settingsKeyboardClick)
await disableDetailEffect
await detailPanelState.toggleOpenEffect(openDetail, { ...settingsKeyboardClick, type: 'keydown' })
check(() => assert.deepEqual(detailCalls.slice(beforeEffects), [
  { ...detailContext, action: 'detailScene.setOpenEffect', id: closedDetail.id, enabled: false },
  { ...detailContext, action: 'detailScene.setOpenEffect', id: openDetail.id, enabled: true },
]))

detailPanelState.manageScene('detailScene.delete', closedDetail, detailClick)
check(() => assert.equal(detailPanelState.deleteTarget.objectCount, 2))
const beforeDelete = detailCalls.length
detailView.value = { ...initialDetailView, context: { ...detailContext, expectedGeneration: '9007199254741000' } }
await nextTick()
await detailPanelState.confirmDialog()
check(() => assert.equal(detailCalls.length, beforeDelete))
detailPanelState.closeDialog()
detailView.value = { ...initialDetailView, canSwitch: false }
await nextTick()
detailPanelState.switchScene('detailScene.open', closedDetail, settingsKeyboardClick)
check(() => assert.equal(detailCalls.length, beforeDelete))
detailPanelState.manageScene('detailScene.delete', closedDetail, detailClick)
check(() => assert.equal(detailCalls.length, beforeDelete))
await detailPanelState.confirmDialog()
check(() => assert.deepEqual(detailCalls.at(-1), { ...detailContext, action: 'detailScene.delete', id: closedDetail.id, confirmed: true }))
detailApp.unmount()

const presetPlanUrl = testFileModule('ui/src/features/assets/presets/presetPlan.ts')
const { readPresetApplyPlan, presetPlanCanApply } = await import(presetPlanUrl)
const presetSummary = { kind: 'preset-plan', planToken: 'preset', applicablePlacements: 0, skippedPlacements: 0 }
const legacyPresetPlan = readPresetApplyPlan([{ ...presetSummary, intentionalEmpty: true }])
check(() => assert.deepEqual([legacyPresetPlan.applicableDetailScenes, legacyPresetPlan.skippedDetailReferences], [0, 0]))
check(() => assert.equal(presetPlanCanApply(legacyPresetPlan), true))
check(() => assert.equal(presetPlanCanApply(readPresetApplyPlan([presetSummary])), false))
for (const invalid of [{ applicableDetailScenes: null }, { skippedDetailReferences: -1 },
  { applicableDetailScenes: 1, intentionalEmpty: true }, { applicableObjectLibraryItems: -1 },
  { applicableLocalObjects: 1, intentionalEmpty: true }, { applicablePlacements: 35, applicableObjectLibraryItems: 5 }])
  check(() => assert.equal(readPresetApplyPlan([{ ...presetSummary, ...invalid }]), null))

const localPresetDiagnostics = [{ ...presetSummary, applicableLocalObjects: 35, applicableObjectLibraryItems: 5 }]
const localPreset = readPresetApplyPlan(localPresetDiagnostics)
check(() => assert.equal(presetPlanCanApply(localPreset), true))
check(() => assert.deepEqual([localPreset.applicableLocalObjects, localPreset.applicableObjectLibraryItems], [35, 5]))

const detailOnlyPreset = readPresetApplyPlan([{ ...presetSummary, applicableDetailScenes: 2, intentionalEmpty: false }])
const partialDetailPreset = readPresetApplyPlan([{ ...presetSummary, applicableDetailScenes: 2, skippedDetailReferences: 3,
  intentionalEmpty: false, requiresConfirmation: true }])
check(() => assert.equal(presetPlanCanApply(detailOnlyPreset), true))
const exactPlacement = {
  kind: 'preset-placement', assetId: 'fixture-asset', requiredRevision: 'r1.dev.500001',
  selectedRevision: 'r1.dev.500001', status: 'applicable',
}
const damagedPlacement = {
  ...exactPlacement, placementId: 'missing', name: 'Missing object', status: 'skipped', selectedRevision: null,
  warningCode: 'PRESET_DEFINITION_UNAVAILABLE',
}
const affectedResource = {
  kind: 'preset-resource', placementId: 'font', assetId: exactPlacement.assetId, resourceType: 'font',
  resourceName: 'Fixture font', status: 'fallback', warningCode: 'FIXTURE_FONT_WARNING', message: 'The original font is unavailable.',
}
const sceneResource = { ...affectedResource, placementId: undefined, resourceName: 'Scene font' }
const mixedPreset = readPresetApplyPlan([{ ...presetSummary, applicablePlacements: 5, skippedPlacements: 1, requiresConfirmation: true },
  { ...exactPlacement, placementId: 'ok', name: 'Exact object' },
  { ...exactPlacement, placementId: 'revision', name: 'Different version', selectedRevision: 'r1.dev.500002' },
  { ...exactPlacement, placementId: 'prefab', name: 'Substituted prefab', resolvedPrefabId: 'current-prefab' },
  { ...exactPlacement, placementId: 'notice', name: 'Warned object', warningCode: 'PRESET_REQUIRED_RESOURCE_UNAVAILABLE' },
  { ...exactPlacement, placementId: 'font', name: 'Font fallback' },
  damagedPlacement, affectedResource, sceneResource,
])
const { default: PresetApplyDialog } = await import(testModule(presetDialog, {
  vue: vueUrl,
  'ant-design-vue': antUrl,
  '../../../locale': localeUrl,
  './presetPlan': presetPlanUrl,
  '../../settings/scene/assetSettings': assetSettingsUrl,
}, 'PresetApplyDialog.vue'))
const testPresetDialog = { ...PresetApplyDialog, render: () => null }
const presetDialogRef = ref()
const presetDialogPlan = ref(detailOnlyPreset)
let presetConfirmed = 0
const detailPresetApp = detailRenderer.createApp({ setup: () => () => h(testPresetDialog, {
  ref: presetDialogRef, open: true, targetName: 'Details', locale: 'en-US', plan: presetDialogPlan.value,
  stale: false, targetAvailable: true, error: '', busy: false, planning: false, applying: false, installing: false,
  onConfirm: () => { ++presetConfirmed },
}) })
detailPresetApp.mount({})
const detailPresetState = presetDialogRef.value.$.setupState
check(() => assert.equal(detailPresetState.buttonMode, 'apply'))
detailPresetState.confirm()
check(() => assert.equal(presetConfirmed, 1))
presetDialogPlan.value = partialDetailPreset
await nextTick()
check(() => assert.equal(detailPresetState.buttonMode, 'changes'))
check(() => assert.deepEqual(detailPresetState.detailSceneMessages, [
  'Subscenes to merge (2)', 'Unavailable objects or opening links to skip (3)',
]))
presetDialogPlan.value = mixedPreset
await nextTick()
check(() => assert.equal(mixedPreset.placements.length, 6))
check(() => assert.deepEqual(detailPresetState.affectedPlacements.map(entry => entry.placementId),
  ['revision', 'prefab', 'notice', 'font', 'missing']))
check(() => assert.deepEqual(detailPresetState.affectedPlacements.find(entry => entry.placementId === 'font').resources,
  [affectedResource]))
check(() => assert.deepEqual(detailPresetState.remainingResources, [sceneResource]))
check(() => assert.deepEqual(detailPresetState.installAssetIds, [exactPlacement.assetId]))
check(() => assert.equal(detailPresetState.buttonMode, 'partial'))
detailPresetApp.unmount()

// Exercise the real settings window's request admission and preset dialog lifecycle.
const bridgeUrl = testModule(readFileSync(new URL('ui/src/bridge.ts', root), 'utf8').replace(/import\.meta\.env\.DEV/g, 'false'), {
  './userEditPatch': patchUrl,
  './dev/preview': stubComponent,
}, 'bridge.ts')
const settingsModule = (file, dependencies) => testFileModule('ui/src/' + file, {
  vue: vueUrl, '@/components/preference-feedback': feedbackUrl, ...dependencies,
})
const interactiveUrl = settingsModule('composables/useInteractiveUserEdit.ts', {
  '../bridge': bridgeUrl, './interactiveUserEditState': interactiveStateUrl,
})
const publicLibraryModelUrl = settingsModule('features/settings/publicLibrary/publicLibraryModel.ts')
const publicThumbsUrl = settingsModule('features/settings/publicLibrary/usePublicThumbnails.ts', {
  '../../../bridge': bridgeUrl, './publicLibraryModel': publicLibraryModelUrl,
})
const { providePublicThumbnails } = await import(publicThumbsUrl)
const { default: SettingsApp } = await import(testModule(settingsView, {
  vue: vueUrl,
  'ant-design-vue': antUrl,
  '@/components/preference-feedback': feedbackUrl,
  '../../bridge': bridgeUrl,
  '../../locale': localeUrl,
  '../../config/animationFps': animationFpsUrl,
  './about/AppAboutPage.vue': stubComponent,
  './appUpdates/AppUpdatePanel.vue': stubComponent,
  './publicLibrary/ExploreAssets.vue': stubComponent,
  './scene/assetSettings': assetSettingsUrl,
  './scene/detailScenes': detailScenesUrl,
  './scene/objectLibrary': settingsModule('features/settings/scene/objectLibrary.ts'),
  './scene/useSceneOptions': settingsModule('features/settings/scene/useSceneOptions.ts', {
    '../../../composables/useInteractiveUserEdit': interactiveUrl,
  }),
  '../../composables/useInputDraft': settingsModule('composables/useInputDraft.ts', {
    './useInputGesture': settingsModule('composables/useInputGesture.ts'),
  }),
  '../../composables/useNativeFields': settingsModule('composables/useNativeFields.ts', { '../bridge': bridgeUrl }),
  '../../composables/useNativePresentation': settingsModule('composables/useNativePresentation.ts', { '../bridge': bridgeUrl }),
  '../assets/presets/useLibraryReorder': settingsModule('features/assets/presets/useLibraryReorder.ts'),
  '../assets/presets/presetPlan': presetPlanUrl,
  '../assets/presets/presetExport': settingsModule('features/assets/presets/presetExport.ts'),
  '../assets/presets/usePresetFileImport': settingsModule('features/assets/presets/usePresetFileImport.ts', {
    '../../../bridge': bridgeUrl, '../../../fileTransfer': testFileModule('ui/src/fileTransfer.ts'),
  }),
  '../assets/presets/usePresetApply': settingsModule('features/assets/presets/usePresetApply.ts', {
    '../../../bridge': bridgeUrl, './presetPlan': presetPlanUrl,
  }),
  './publicLibrary/usePublicThumbnails': publicThumbsUrl,
  './scene/DetailScenesPanel.vue': stubComponent,
  './scene/ObjectLibraryPanel.vue': stubComponent,
  './scene/SceneSettingsPage.vue': stubComponent,
  '../assets/presets/PresetApplyDialog.vue': stubComponent,
  '../assets/presets/PresetExportDialog.vue': stubComponent,
  '../assets/presets/PresetCatalogPage.vue': stubComponent,
  '../../components/default-snap-slider/index.vue': stubComponent,
  '../../components/option-transition/index.vue': stubComponent,
  '../../components/preference-sections/index.vue': stubComponent,
  '../../components/PreferenceSidebar.vue': stubComponent,
  '../../components/pro-list-item/index.vue': stubComponent,
  '../../components/pro-list/index.vue': stubComponent,
  '../../components/UiProvider.vue': stubComponent,
}, 'App.vue'))

const settingsSent = []
const settingsWebview = Object.assign(new EventTarget(), { postMessage: value => settingsSent.push(value) })
let presetFocuses = 0
const presetTrigger = { isConnected: true, focus: () => ++presetFocuses }
globalThis.window = Object.assign(new EventTarget(), { chrome: { webview: settingsWebview } })
globalThis.document = { documentElement: {}, activeElement: presetTrigger }
globalThis.navigator ??= { language: 'en-US' }
const settingsRef = ref()
const testSettings = { ...SettingsApp, render: () => null }
const settingsApp = detailRenderer.createApp({ setup: () => () => h(testSettings, { ref: settingsRef }) })
settingsApp.mount({})
const settings = settingsRef.value.$.setupState
let card = { id: 'preset-one', name: 'Fixture', devRevision: 'r1.dev.40', hash: 'first' }
let generation = '9007199254740999'
const selection = ['9007199254740997']
const publishSettings = async (operation, overrides) => {
  const snapshot = {
    scene: { sceneId: 'scene', generation }, selection: { ids: selection }, presets: [card], assets: [],
    settings: { language: 'en-US' }, navigation: { page: 'presets' }, canSavePreset: true, operation, ...overrides,
  }
  settingsWebview.dispatchEvent(new MessageEvent('message', { data: { kind: 'model', model: snapshot } }))
  await nextTick()
}
const presetCommands = () => settingsSent.filter(({ action }) => action.startsWith('preset.') || action === 'asset.importLocal')
const lastPresetCommand = () => presetCommands().at(-1)
const finishPreset = (command, override) => publishSettings({
  requestId: command.requestId, terminal: true, hresult: 0, durable: true, ...override,
})
const plan = [{ ...presetSummary, applicableDetailScenes: 1 }]
const missingPlan = [{ ...plan[0], skippedPlacements: 1 }, {
  kind: 'preset-placement', placementId: 'missing', name: 'Missing', assetId: 'missing-asset', requiredRevision: 'r1.dev.40',
  selectedRevision: null, status: 'skipped', warningCode: 'PRESET_DEFINITION_UNAVAILABLE',
}]

const environment = { language: 'system', resolvedLanguage: 'en-US', fps: 60, fullscreenPlayback: 'continue' }
const patchSettings = async (fields, removed = []) => {
  settingsWebview.dispatchEvent(new MessageEvent('message', { data: { kind: 'modelPatch', fields, removed } }))
  await nextTick()
}
const presentations = () => settingsSent.filter(({ action }) => action === 'ui.presented')
await publishSettings(undefined, { settings: environment, presentationToken: '18446744073709551615' })
check(() => assert.deepEqual([settings.connected, settings.locale, settings.displayedFullscreenPlayback], [true, 'en-US', 'continue']))
check(() => assert.deepEqual(presentations().map(({ presentationToken }) => presentationToken), ['18446744073709551615']))
await patchSettings({ busy: true })
check(() => assert.deepEqual([settings.busy, presentations().length], [true, 1]))
await patchSettings({ presentationToken: 'next-document' }, ['busy'])
check(() => assert.deepEqual([settings.busy, settings.settings.fps, presentations().at(-1)?.presentationToken, presentations().length],
  [false, 60, 'next-document', 2]))

settings.fpsField.set('83')
const preview = settingsSent.at(-1)
check(() => assert.deepEqual([preview.action, preview.field, preview.intent, preview.value, settings.settings.fps],
  ['settings.edit', 'fps', 'preview', '83', 60]))
settings.cancelUncommittedFpsPreview()
const cancelPreview = settingsSent.at(-1)
check(() => assert.deepEqual([cancelPreview.intent, cancelPreview.previewOwner, settings.fpsDraft],
  ['cancelPreview', preview.previewOwner, '60']))

const originalKeyboardEvent = globalThis.KeyboardEvent
globalThis.KeyboardEvent ??= class extends Event {
  constructor(type, options) { super(type, options); this.key = options.key }
}
settings.fpsField.set('83')
settings.fpsField.commit()
const submittedFps = settingsSent.at(-1)
settings.fieldEscape(new KeyboardEvent('keydown', { key: 'Escape' }), settings.fpsField)
check(() => assert.deepEqual([settings.fpsPending, settingsSent.at(-1)], [true, submittedFps]))
await patchSettings({ fieldOperations: [{ requestId: submittedFps.requestId, terminal: true, hresult: -1,
  durable: false, errorCode: 'SETTINGS_SAVE_FAILED' }] })
check(() => assert.deepEqual([settings.fpsPending, feedback.at(-1)],
  [false, [`${messages['en-US'].settingsSaveErrors.SETTINGS_SAVE_FAILED} [SETTINGS_SAVE_FAILED]`, 'error']]))
settings.fieldEscape(new KeyboardEvent('keydown', { key: 'Escape' }), settings.fpsField)
check(() => assert.equal(settings.fpsDraft, '60'))
if (!originalKeyboardEvent) delete globalThis.KeyboardEvent

const playback = settings.fullscreenPlaybackField
playback.set('stop')
playback.commit()
const playbackSave = settingsSent.at(-1)
check(() => assert.deepEqual([playbackSave.action, playbackSave.field, playbackSave.value,
  settings.displayedFullscreenPlayback, settings.fullscreenPlaybackPending], ['settings.edit', 'fullscreenPlayback', 'stop', 'stop', true]))
await patchSettings({ fieldOperations: [{ requestId: 'old-playback-save', terminal: true, hresult: 0, durable: true }] })
check(() => assert.equal(settings.fullscreenPlaybackPending, true))
await patchSettings({ environment: { writable: false, available: false }, fieldOperations: [{ requestId: playbackSave.requestId, terminal: true,
  hresult: -1, durable: false, message: 'Save failed.' }] })
check(() => assert.deepEqual([settings.environmentDisabled, settings.fullscreenPlaybackPending,
  settings.displayedFullscreenPlayback, feedback.at(-1)], [true, false, 'continue', ['Save failed.', 'error']]))
const beforeBlockedEdits = settingsSent.length
for (const [field, value] of [[settings.fpsField, '96'], [settings.appearanceField, 'dark'], [settings.languageField, 'ko-KR'], [playback, 'pause']]) {
  field.set(value)
  field.commit()
}
check(() => assert.equal(settingsSent.length, beforeBlockedEdits, 'read-only environment sends no preview or edit'))
await patchSettings({ environment: { writable: true, available: true } })
check(() => assert.equal(settings.environmentDisabled, false))
playback.set('stop')
playback.commit()
const playbackRetry = settingsSent.at(-1)
check(() => assert.notEqual(playbackRetry.requestId, playbackSave.requestId))
await patchSettings({ settings: { ...environment, fullscreenPlayback: 'stop' },
  fieldOperations: [{ requestId: playbackRetry.requestId, terminal: true, hresult: 0, durable: true }] })
check(() => assert.deepEqual([settings.displayedFullscreenPlayback, settings.fullscreenPlaybackPending], ['stop', false]))

for (const [language, resolvedLanguage, displayedLocale] of [['system', 'en-US', 'en-US'], ['ko-KR', 'en-US', 'ko-KR']]) {
  await patchSettings({ settings: { ...environment, language, resolvedLanguage, fullscreenPlayback: 'stop' } })
  check(() => assert.equal(settings.locale, displayedLocale))
  for (const [code, expected] of Object.entries(messages[displayedLocale].settingsSaveErrors)) {
    playback.set('pause')
    playback.commit()
    const failed = settingsSent.at(-1)
    await patchSettings({ fieldOperations: [{ requestId: failed.requestId, terminal: true, hresult: -1,
      durable: false, errorCode: code, message: '네이티브 오류 문구' }] })
    check(() => assert.deepEqual(feedback.at(-1), [`${expected} [${code}]`, 'error']))
  }
}
playback.set('pause')
playback.commit()
await patchSettings({ fieldOperations: [{ requestId: settingsSent.at(-1).requestId, terminal: true, hresult: -1,
  durable: false, errorCode: 'UNKNOWN_ENVIRONMENT_FAILURE', message: 'Native detail' }] })
check(() => assert.deepEqual(feedback.at(-1), ['Native detail [UNKNOWN_ENVIRONMENT_FAILURE]', 'error']))

await publishSettings()
check(() => assert.equal(settings.displayedFullscreenPlayback, 'pause', 'missing fullscreen setting displays the default'))
await publishSettings(undefined, { presets: [card, { ...card, id: 'file-preset', imported: true },
  { ...card, id: 'public-preset', imported: true, favorite: true }] })
check(() => assert.deepEqual(settings.groups.map(group => [group.label, group.entries.map(entry => entry.id)]),
  [['User presets', ['preset-one']], ['Imported presets', ['file-preset', 'public-preset']]]))
await publishSettings()
settings.openApply(card)
const beforeDismiss = lastPresetCommand()
const { requestId: firstPlanId, ...planCommand } = beforeDismiss
check(() => assert.deepEqual(planCommand, {
  action: 'preset.planApply', id: card.id, devRevision: card.devRevision, sceneId: 'scene', expectedGeneration: generation, selection: [],
}))
await finishPreset(beforeDismiss, { requestId: 'foreign', diagnostics: plan })
await finishPreset(beforeDismiss, { terminal: false, diagnostics: plan })
check(() => assert.deepEqual([settings.presetPlanning, settings.presetPlan], [true, null]))
settings.dismiss()
await finishPreset(beforeDismiss, { diagnostics: plan })
check(() => assert.deepEqual([settings.modal, settings.presetPlan, presetFocuses], [null, null, 1]))

settings.openApply(card)
check(() => assert.notEqual(lastPresetCommand().requestId, firstPlanId))
await finishPreset(lastPresetCommand(), { durable: false, diagnostics: plan })
check(() => assert.equal(settings.presetPlan.planToken, 'preset'))
card = { ...card, hash: 'replacement' }
await publishSettings()
settings.confirmPresetApply()
check(() => assert.deepEqual([settings.presetPlanStale, presetCommands().length], [true, 2]))
settings.refreshPresetPlan()
await finishPreset(lastPresetCommand(), { diagnostics: missingPlan })
settings.installPresetAsset()
const { requestId: installId, ...installCommand } = lastPresetCommand()
check(() => assert.deepEqual(installCommand, {
  action: 'asset.importLocal', sceneId: 'scene', expectedGeneration: generation, selection, catalogOnly: true,
}))
generation = '9007199254741000'
await finishPreset({ requestId: installId })
const refreshed = lastPresetCommand()
check(() => assert.deepEqual([refreshed.action, refreshed.expectedGeneration, refreshed.selection, settings.presetPlanStale],
  ['preset.planApply', generation, [], false]))
await finishPreset(refreshed, { diagnostics: localPresetDiagnostics })
settings.confirmPresetApply()
const applying = lastPresetCommand()
settings.dismiss()
check(() => assert.deepEqual([applying.action, applying.planToken, applying.selection, settings.modal.action],
  ['preset.apply', 'preset', [], 'preset.apply']))
await finishPreset(applying, { durable: false })
check(() => assert.deepEqual([settings.modal.action, settings.presetPlan.planToken], ['preset.apply', 'preset']))
settings.confirmPresetApply()
await finishPreset(lastPresetCommand())
check(() => assert.deepEqual([settings.modal, feedback.at(-1)?.[0], presetFocuses],
  [null, messages['en-US'].presetApplied, 2]))

settings.ask('preset.save', 'Save')
settings.presetDraftName = 'Example preset'
const commandsBeforeComposition = presetCommands().length
const presetEnter = nameKey('Enter', true)
settings.handlePresetNameKeydown(presetEnter)
settings.composingPresetName = true
const presetEscape = nameKey('Escape')
settings.handlePresetNameKeydown(presetEscape)
check(() => assert.deepEqual([presetEnter.cancelBubble, presetEscape.cancelBubble, presetEscape.defaultPrevented,
  settings.presetDraftName, presetCommands().length], [true, true, false, 'Example preset', commandsBeforeComposition]))
settings.composingPresetName = false
const ordinaryPresetEscape = nameKey('Escape')
settings.handlePresetNameKeydown(ordinaryPresetEscape)
check(() => assert.equal(ordinaryPresetEscape.cancelBubble, false))
settings.handlePresetNameKeydown(nameKey('Enter'))
check(() => assert.deepEqual([lastPresetCommand().action, lastPresetCommand().name], ['preset.save', 'Example preset']))
await finishPreset(lastPresetCommand())
check(() => assert.equal(settings.modal, null))

const transferPreset = async (file) => {
  const importing = settings.fileImport.importFiles([file])
  const upload = phase => settingsSent.findLast(value => value.action === 'preset.upload' && value.phase === phase)
  const acknowledge = command => settingsWebview.dispatchEvent(new MessageEvent('message', { data: {
    type: 'presetUploadAck', operation: { requestId: command.requestId, terminal: true, hresult: 0 },
  } }))
  const awaitUpload = async (phase, transferId) => {
    for (let attempt = 0; attempt < 12; ++attempt) {
      const command = upload(phase)
      if (command?.transferId === transferId) return command
      await new Promise(resolve => setImmediate(resolve))
    }
    assert.fail(`preset upload did not send ${phase}`)
  }
  const begin = upload('begin')
  acknowledge(begin)
  acknowledge(await awaitUpload('chunk', begin.transferId))
  return { importing, finish: await awaitUpload('finish', begin.transferId) }
}
const corruptPreset = new File(['invalid package'], '손상된 프리셋.hudpreset')
for (const { language, errorCode, localized } of [
  { language: 'en-US', errorCode: 'INVALID_REQUEST_OR_CONTENT', localized: messages['en-US'].presetImportErrors.INVALID_REQUEST_OR_CONTENT },
  { language: 'ko-KR', errorCode: 'FUTURE_IMPORT_ERROR', localized: messages['ko-KR'].presetImportFailed },
]) {
  await publishSettings(undefined, { settings: { language } })
  const { importing, finish } = await transferPreset(corruptPreset)
  const message = language === 'en-US' ? '한국어 원문' : 'English native diagnostic'
  await publishSettings({ requestId: finish.requestId, terminal: true, hresult: -1, errorCode, message }, { settings: { language } })
  await importing
  await nextTick()
  check(() => assert.deepEqual(settings.importResults, [{ file: corruptPreset.name, status: 'failed', errorCode }]))
  check(() => assert.ok(feedback.at(-1)?.[0].includes(`${localized} [${errorCode}]`) && !feedback.at(-1)[0].includes(message)))
  check(() => assert.equal(settings.presetImportCompletion, 0))
}
const importedFile = new File(['preset package'], '새 프리셋.hudpreset')
const successfulImport = await transferPreset(importedFile)
await publishSettings({ requestId: successfulImport.finish.requestId, terminal: true, hresult: 0, durable: true,
  diagnostics: [{ kind: 'preset-import', status: 'imported', name: '새 프리셋' }] })
await successfulImport.importing
await nextTick()
check(() => assert.equal(settings.presetImportCompletion, 1))
const duplicateImport = await transferPreset(importedFile)
await publishSettings({ requestId: duplicateImport.finish.requestId, terminal: true, hresult: 0, durable: true,
  diagnostics: [{ kind: 'preset-import', status: 'duplicate' }] })
await duplicateImport.importing
await nextTick()
check(() => assert.deepEqual(settings.importResults, [{ file: importedFile.name, status: 'duplicate' }]))
check(() => assert.equal(settings.presetImportCompletion, 1))
await publishSettings()
settings.openApply(card)
await finishPreset(lastPresetCommand(), { diagnostics: missingPlan })
settings.installPresetAsset()
await finishPreset(lastPresetCommand(), {
  hresult: -1, durable: false, status: 'failed', errorCode: 'FUTURE_INSTALL_ERROR', message: '한국어 원문',
})
check(() => assert.deepEqual(feedback.at(-1), [`${messages['en-US'].presetDependencyInstallFailed} [FUTURE_INSTALL_ERROR]`, 'error']))
settings.dismiss()
const publicDependency = {
  kind: 'preset-public-dependency', status: 'missing', publisherId: 'd-meloper', packageId: 'sponge-hud', packageVersion: '1.0.0',
  assetId: 'sponge', revision: 500001, devRevision: 'r1.dev.500001', hash: 'exact',
}
const publishPublicCatalog = (operation, contentOperation) => publishSettings(operation, {
  publicCatalog: { enabled: true, operation: contentOperation },
})
const localPresetCard = card
const verifiedRevision = { devRevision: 'r1.dev.500003', hash: 'signed-preset',
  publicationVerified: true, publication: { packageVersion: '1.0.2' } }
card = { ...card, devRevision: verifiedRevision.devRevision, hash: verifiedRevision.hash, revisions: [verifiedRevision] }
await publishSettings(undefined, { publicCatalog: { enabled: false } })
settings.openApply(card)
await publishSettings({ requestId: lastPresetCommand().requestId, terminal: true, hresult: -1,
  errorCode: 'PRESET_PUBLIC_DEPENDENCY_MISSING', diagnostics: [publicDependency] }, { publicCatalog: { enabled: false } })
check(() => assert.equal(settings.modalError,
  `${messages['en-US'].presetErrors.PRESET_PUBLIC_DEPENDENCY_MISSING} (sponge-hud r1) [PRESET_PUBLIC_DEPENDENCY_MISSING]`))
settings.dismiss()
await publishPublicCatalog()
settings.openApply(card)
check(() => assert.deepEqual([settings.modal.targetVersion, settings.modal.exactRevision, lastPresetCommand().devRevision],
  ['r1', true, verifiedRevision.devRevision]))
await publishPublicCatalog({ requestId: lastPresetCommand().requestId, terminal: true, hresult: -1,
  errorCode: 'PRESET_PUBLIC_DEPENDENCY_MISSING', diagnostics: [publicDependency] })
check(() => assert.deepEqual([settings.needsPublicDependencies, settings.modalError], [true, '']))
settings.confirmPresetApply()
let dependentApply = settingsSent.at(-1)
check(() => assert.deepEqual([dependentApply.action, dependentApply.devRevision, dependentApply.hash],
  ['preset.applyWithDependencies', card.devRevision, card.hash]))
const dependencyStep = { ...dependentApply, terminal: false, cancelable: true, presetDependency: true,
  presetOperationId: dependentApply.requestId, presetStepId: 'dependency-a', overall: 35 }
await publishPublicCatalog(undefined, dependencyStep)
check(() => assert.equal(settings.publicInstallCancelable, true))
check(() => assert.deepEqual(feedback.at(-1), [messages['en-US'].requiredAssetsDownloading, 'info']))
const dependencyFeedback = feedback.length
settingsWebview.dispatchEvent(new MessageEvent('message', {
  data: { kind: 'publicContentProgress', operation: { ...dependencyStep, overall: 52 } },
}))
await nextTick()
check(() => assert.equal(settings.publicApplyProgress, 52))
await publishPublicCatalog(undefined, { ...dependencyStep, overall: 45 })
check(() => assert.deepEqual([settings.publicApplyProgress, feedback.length], [52, dependencyFeedback]))
settings.cancelPresetAssetInstall()
check(() => assert.deepEqual([settingsSent.at(-1).action, settingsSent.at(-1).targetRequestId],
  ['content.cancel', dependentApply.requestId]))
const firstCancel = settingsSent.at(-1)
settings.cancelPresetAssetInstall()
check(() => assert.deepEqual([settings.publicInstallCancelable, settingsSent.at(-1)], [false, firstCancel]))
await publishPublicCatalog(undefined, { ...dependencyStep, cancelable: false, cancelRequested: false,
  phase: 'installing', overall: 53 })
await publishPublicCatalog(undefined, { ...dependencyStep, presetStepId: 'replan', cancelable: false,
  presetDependency: false, phase: 'checking', overall: 54 })
const nextDependency = { ...dependencyStep, presetStepId: 'dependency-b', phase: 'downloading', overall: 55 }
await publishPublicCatalog({ action: 'asset.installPublished', requestId: dependencyStep.presetStepId,
  terminal: true, status: 'completed', durable: true }, nextDependency)
settingsWebview.dispatchEvent(new MessageEvent('message', {
  data: { kind: 'publicContentProgress', operation: { ...dependencyStep, overall: 54 } },
}))
await nextTick()
check(() => assert.deepEqual([settings.presetApplying, settings.publicInstallCancelable, settings.publicApplyProgress], [true, true, 55]))
settings.cancelPresetAssetInstall()
const secondCancel = settingsSent.at(-1)
check(() => assert.notEqual(secondCancel.requestId, firstCancel.requestId))
check(() => assert.deepEqual([secondCancel.action, secondCancel.targetRequestId], ['content.cancel', dependentApply.requestId]))
await publishPublicCatalog(undefined, { ...nextDependency, cancelable: false, cancelRequested: true })
settings.cancelPresetAssetInstall()
check(() => assert.deepEqual([settings.publicInstallCancelable, settingsSent.at(-1)], [false, secondCancel]))
await publishPublicCatalog(undefined, { ...dependentApply, presetStepId: nextDependency.presetStepId,
  terminal: true, status: 'canceled', durable: false })
check(() => assert.deepEqual([settings.presetApplying, settings.publicApplyProgress, settings.modalError], [false, undefined, '']))

settings.confirmPresetApply()
dependentApply = settingsSent.at(-1)
await publishPublicCatalog({ ...dependentApply, terminal: true, status: 'unsupported', durable: false, errorCode: 'REQUEST_UNSUPPORTED' })
check(() => assert.deepEqual([settings.presetApplying, settings.publicApplyProgress, settings.needsPublicDependencies, settings.modalError],
  [false, undefined, true, `${messages['en-US'].presetDependencyInstallFailed} [REQUEST_UNSUPPORTED]`]))

settings.confirmPresetApply()
dependentApply = settingsSent.at(-1)
await publishPublicCatalog(undefined, { ...dependentApply, requestId: 'old-preset-operation', terminal: true,
  status: 'completed', durable: true })
check(() => assert.equal(settings.presetApplying, true))
await publishPublicCatalog(undefined, { ...dependentApply, terminal: true, status: 'completed', durable: true, overall: 100 })
check(() => assert.deepEqual([settings.presetApplying, settings.modal, feedback.at(-1)],
  [false, null, [messages['en-US'].presetApplied, 'success']]))

card = localPresetCard
await publishSettings()
settings.openApply(card)
const mergePlan = [{ ...presetSummary, planToken: 'merge', applicableLocalObjects: 5,
  applicableObjectLibraryItems: 2, applicableDetailScenes: 1 }]
await finishPreset(lastPresetCommand(), { durable: false, diagnostics: mergePlan })
check(() => assert.deepEqual([settings.presetPlan.applicableLocalObjects,
  settings.presetPlan.applicableObjectLibraryItems, settings.presetPlan.applicableDetailScenes], [5, 2, 1]))
settings.confirmPresetApply()
const merge = lastPresetCommand()
check(() => assert.deepEqual([merge.action, merge.planToken], ['preset.apply', 'merge']))
await finishPreset(merge, { requestId: 'late-preset-merge', diagnostics: mergePlan })
check(() => assert.deepEqual([settings.modal.action, settings.presetApplying], ['preset.apply', true]))
await finishPreset(merge, { diagnostics: [...mergePlan, { kind: 'preset-object-library-merge', reused: 1, added: 1 }] })
check(() => assert.deepEqual([settings.modal, feedback.at(-1)], [null, [messages['en-US'].presetApplied, 'success']]))

const exportObject = { id: 'article', name: '보관 항목' }
const exportScene = { id: '9007199254740999', name: '도구', openers: [{ name: '도구 열기' }] }
const exportPlan = { kind: 'preset-export-plan', hash: card.hash, objectLibrary: [exportObject], detailScenes: [exportScene] }
const exportPreferencePosts = () => settingsSent.filter(entry => entry.action === 'ui.navigation' && entry.presetExportSelection)
settings.entryMenu('export', card)
const abandonedExportPlan = lastPresetCommand()
check(() => assert.deepEqual([abandonedExportPlan.action, abandonedExportPlan.id, abandonedExportPlan.devRevision],
  ['preset.planExport', card.id, card.devRevision]))
settings.dismiss()
await finishPreset(abandonedExportPlan, { durable: false, diagnostics: [exportPlan] })
check(() => assert.deepEqual([settings.modal, settings.presetExportPlan], [null, null]))

settings.entryMenu('export', card)
const requestedExportPlan = lastPresetCommand()
await finishPreset(abandonedExportPlan, { durable: false, diagnostics: [exportPlan] })
check(() => assert.deepEqual([settings.presetExportPlanning, settings.presetExportPlan], [true, null]))
await finishPreset(requestedExportPlan, { durable: false, diagnostics: [exportPlan] })
check(() => assert.deepEqual(settings.selectedPresetExport, { objectLibraryIds: [exportObject.id], detailSceneIds: [exportScene.id] }))
settings.selectedPresetExport = { objectLibraryIds: [exportObject.id], detailSceneIds: [] }
settings.confirmPresetExport()
const canceledExport = lastPresetCommand()
check(() => assert.deepEqual({ ...canceledExport, requestId: undefined }, {
  action: 'preset.exportLocal', id: card.id, devRevision: card.devRevision, hash: card.hash,
  objectLibraryIds: [exportObject.id], detailSceneIds: [], requestId: undefined,
}))
await finishPreset(canceledExport, { hresult: -1, durable: false, status: 'canceled' })
check(() => assert.deepEqual([settings.modal.action, settings.presetExporting, settings.selectedPresetExport.detailSceneIds,
  exportPreferencePosts().length], ['preset.exportLocal', false, [], 0]))

for (const [errorCode, diagnostic, message, english] of [
  ['PRESET_EXPORT_RESOURCE_UNAVAILABLE', { kind: 'preset-resource' },
    '내보낼 리소스를 복원할 수 없습니다. 필요한 에셋을 설치한 뒤 다시 시도하세요.',
    'Could not restore a resource for export. Install the required asset and try again.'],
  ['PRESET_OBJECT_LIBRARY_UNAVAILABLE', { kind: 'preset-object-library', name: exportObject.name },
    '프리셋에 포함된 객체 보관함의 정확한 구성을 확인할 수 없습니다.',
    'Could not verify the exact configuration of the object library included in the preset.'],
]) {
  for (const [language, expected] of [['system', english], ['ko-KR', message]]) {
    settings.confirmPresetExport()
    await publishSettings({ requestId: lastPresetCommand().requestId, terminal: true, hresult: -1, durable: false,
      status: 'incompatible', errorCode, message, diagnostics: [diagnostic] },
    { settings: { language, resolvedLanguage: 'en-US' } })
    check(() => assert.deepEqual([settings.modalError, settings.presetExporting, settings.selectedPresetExport.detailSceneIds,
      exportPreferencePosts().length], [`${expected} [${errorCode}]`, false, [], 0]))
  }
}

settings.confirmPresetExport()
await finishPreset(lastPresetCommand(), { hresult: -1, durable: false, status: 'stale',
  errorCode: 'PRESET_EXPORT_CHANGED', message: 'Package changed' })
check(() => assert.deepEqual([settings.modal.action, settings.presetExportPlan, settings.modalError],
  ['preset.exportLocal', null, 'Package changed [PRESET_EXPORT_CHANGED]']))
settings.refreshPresetExport()
await finishPreset(lastPresetCommand(), { durable: false, diagnostics: [exportPlan] })
settings.selectedPresetExport = { objectLibraryIds: [exportObject.id], detailSceneIds: [] }
settings.confirmPresetExport()
await finishPreset(lastPresetCommand(), { diagnostics: [{ kind: 'preset-export' }] })
check(() => assert.equal(settings.modal, null))
check(() => assert.deepEqual(exportPreferencePosts().map(entry => entry.presetExportSelection), [{
  id: card.id, excludedObjectLibraryIds: [], excludedDetailSceneIds: [exportScene.id],
}]))

settings.entryMenu('thumbnail', card)
const thumbnailAction = lastPresetCommand()
check(() => assert.deepEqual([thumbnailAction.action, thumbnailAction.devRevision, thumbnailAction.hash],
  ['preset.changeThumbnail', card.devRevision, card.hash]))
const feedbackBeforeThumbnail = feedback.length
await finishPreset(thumbnailAction, { hresult: -1, durable: false, status: 'canceled' })
check(() => assert.equal(feedback.length, feedbackBeforeThumbnail))
settings.entryMenu('thumbnail', card)
await finishPreset(lastPresetCommand(), { diagnostics: [{ kind: 'preset-thumbnail', lossy: true }] })
check(() => assert.deepEqual(feedback.at(-1), [messages['en-US'].presetThumbnailLossy, 'warning']))
settings.entryMenu('rename', card)
await nextTick()
settings.setModalName('Submitted name')
settings.renameField.inputProps.onBlur()
const submittedRename = lastPresetCommand()
check(() => assert.deepEqual([submittedRename.action, submittedRename.name], ['preset.rename', 'Submitted name']))
settings.setModalName('Ignored while saving')
settings.handleRenameKeydown(nameKey('Escape'))
check(() => assert.deepEqual([settings.renamePending, settings.renameDraft], [true, 'Submitted name']))
settings.dismiss()
await nextTick()
const beforeRenameFailure = feedback.length
const renameFailure = { hresult: -1, durable: false, status: 'failed', errorCode: 'LIBRARY_OPERATION_FAILED', message: 'Save failed' }
await finishPreset(submittedRename, { ...renameFailure, requestId: 'other-rename' })
check(() => assert.equal(feedback.length, beforeRenameFailure))
await finishPreset(submittedRename, renameFailure)
await finishPreset(submittedRename, renameFailure)
check(() => assert.deepEqual(feedback.slice(beforeRenameFailure), [['Save failed [LIBRARY_OPERATION_FAILED]', 'error']]))
settings.entryMenu('rename', card)
await nextTick()
settings.setModalName('Retry name')
settings.renameField.commit()
await finishPreset(lastPresetCommand(), renameFailure)
await nextTick()
check(() => assert.deepEqual([settings.renamePending, settings.renameDraft, feedback.length],
  [false, 'Retry name', beforeRenameFailure + 2]))
settings.renameField.commit()
const retriedRename = lastPresetCommand()
card = { ...card, name: 'Retry name' }
await finishPreset(retriedRename, { message: 'Renamed' })
await nextTick()
check(() => assert.deepEqual([settings.renamePending, settings.renameField.dirty.value, feedback.slice(beforeRenameFailure + 2)],
  [false, false, [['Renamed', 'success']]]))
settings.dismiss()
settingsApp.unmount()

const earlyFailureApp = detailRenderer.createApp({ setup: () => () => h(testSettings, { ref: settingsRef }) })
earlyFailureApp.mount({})
const earlyFailure = { action: 'asset.installPublished', requestId: 'early-recommended-failure', recommended: true,
  terminal: true, status: 'failed' }
await publishSettings(undefined, { publicCatalog: { enabled: true, operation: earlyFailure } })
const recommendationSettings = settingsRef.value.$.setupState
check(() => assert.equal(recommendationSettings.page, 'presets'))
check(() => assert.deepEqual(recommendationSettings.recommendationExplore,
  { group: earlyFailure.requestId, complete: false }))
const activeRecommendation = { recommended: true, recommendationGroup: 'starter', terminal: false,
  action: 'preset.installPublished', requestId: 'install-starter' }
const publishRecommendation = operation => publishSettings(undefined, { publicCatalog: { enabled: true, operation } })
await publishRecommendation(activeRecommendation)
await publishRecommendation({ ...activeRecommendation, action: 'asset.installPublished', requestId: 'install-dependency' })
check(() => assert.deepEqual(recommendationSettings.recommendationExplore, { group: 'starter', complete: false }))
const appliedRecommendation = { ...activeRecommendation, action: 'preset.apply', requestId: 'apply-starter',
  terminal: true, status: 'completed' }
await publishRecommendation(appliedRecommendation)
check(() => assert.equal(recommendationSettings.recommendationExplore.complete, false))
await publishRecommendation({ ...appliedRecommendation, durable: true })
check(() => assert.deepEqual(recommendationSettings.recommendationExplore, { group: 'starter', complete: true }))
await publishRecommendation({ ...activeRecommendation, recommendationGroup: 'another-starter' })
recommendationSettings.navigate('assets')
await publishRecommendation({ ...appliedRecommendation, recommendationGroup: 'another-starter', durable: true })
check(() => assert.deepEqual([recommendationSettings.page, recommendationSettings.recommendationExplore], ['assets', undefined]))
earlyFailureApp.unmount()

const availablePages = ['object-library', 'detail-scenes', 'assets', 'presets', 'general', 'about']
const retainedScroll = { 'object-library': 36, assets: 44, presets: 72 }
for (const [storedPage, expectedPage, storedScroll] of [
  ['public-library', 'object-library', { ...retainedScroll, 'public-library': 520 }],
  ['presets', 'presets', { ...retainedScroll, 'public-library': 520 }],
  ['invalid-tab', 'object-library', retainedScroll],
  ['scene', 'object-library', { assets: 44, presets: 72, scene: 36 }],
]) {
  settingsSent.length = 0
  const app = detailRenderer.createApp({ setup: () => () => h(testSettings, { ref: settingsRef }) })
  app.mount({})
  const restored = settingsRef.value.$.setupState
  restored.content = { scrollTop: 0 }
  await publishSettings(undefined, {
    navigation: { page: storedPage, scroll: storedScroll },
    publicCatalog: { active: true, enabled: true },
  })
  check(() => assert.deepEqual(restored.menus.map(({ id }) => id), availablePages))
  check(() => assert.equal(restored.page, expectedPage))
  check(() => assert.equal(restored.content.scrollTop, retainedScroll[expectedPage]))
  check(() => assert.deepEqual(settingsSent.filter(({ action }) => action === 'ui.navigation').map(({ value }) => value),
    [{ page: expectedPage, scroll: retainedScroll }]))
  check(() => assert.equal(settingsSent.some(({ action }) => action === 'content.refresh'), expectedPage === 'presets'))
  restored.navigateFromSidebar('public-library')
  check(() => assert.equal(restored.page, expectedPage))
  app.unmount()
}

const installedFixture = [
  { id: 'used', name: 'Clock', latestRevision: 2, devRevision: 'r1.dev.2', revisions: [
    { revision: 2, devRevision: 'r1.dev.2' }, { revision: 1, devRevision: 'r1.dev.1' },
  ] },
  { id: 'unused', name: 'Slideshow', latestRevision: 5, devRevision: 'r1.dev.5' },
  { id: 'builtin', name: 'Built-in assets', latestRevision: 4, devRevision: 'r1.dev.4', revisions: [
    { revision: 3, builtinAppVersion: '1.0.0' }, { revision: 4, builtinAppVersion: '1.1.0' },
  ] },
]
const installed = readInstalledAssets(installedFixture)
const usedAsset = { ...installed[0], devRevision: 'r1.dev.1' }
const usedBuiltin = { ...installed[2], builtinAppVersion: '1.0.0' }
const usedAssets = [usedAsset, usedBuiltin]
check(() => assert.deepEqual(installed.map(assetVersion), ['r1.dev.2', 'r1.dev.5', '1.1.0']))
check(() => assert.deepEqual(usedAssets.map(assetVersion), ['r1.dev.1', '1.0.0']))

const assetApp = detailRenderer.createApp({ setup: () => () => h(testSettings, { ref: settingsRef }) })
assetApp.mount({})
const assetAppState = settingsRef.value.$.setupState
await publishSettings(undefined, { assets: installedFixture, sceneAssets: usedAssets, navigation: { page: 'assets' } })
check(() => assert.deepEqual(assetAppState.installedAssets.map(asset => asset.assetId), ['used', 'unused', 'builtin']))
const planAction = { action: 'asset.planDeletePermanently', id: 'used' }
const unopenedAssetPlan = await assetAppState.submitAssetDelete(planAction)
check(() => assert.equal(unopenedAssetPlan.hresult, -1))
check(() => assert.equal(settingsSent.some(entry => entry.action === planAction.action), false))
assetAppState.assetModal = true
const appPlanPromise = assetAppState.submitAssetDelete(planAction)
const postedPlan = settingsSent.findLast(entry => entry.action === planAction.action)
check(() => assert.deepEqual({ ...postedPlan, requestId: undefined },
  { ...planAction, sceneId: 'scene', expectedGeneration: generation, requestId: undefined }))
assetAppState.navigateFromSidebar('general')
check(() => assert.equal(assetAppState.page, 'assets'))
await publishSettings({ requestId: 'unrelated', terminal: true, hresult: 0 })
check(() => assert.equal(assetAppState.pendingLibrary.requestId, postedPlan.requestId))
await publishSettings({ requestId: postedPlan.requestId, terminal: true, hresult: 0 })
const appPlan = await appPlanPromise
check(() => assert.equal(appPlan.hresult, 0))
assetApp.unmount()

const builtinAssetPreviewUrl = stubModule('export default "data:image/png;base64,"')
const { default: SceneSettingsPage } = await import(testModule(assetPageScript, {
  vue: vueUrl, 'ant-design-vue': antUrl,
  '@/components/preference-feedback': feedbackUrl,
  '../../../components/option-transition/index.vue': stubComponent,
  '../../../components/preference-option-group/index.vue': stubComponent,
  '../../../components/pro-list-item/index.vue': stubComponent,
  './AssetManagementDialog.vue': stubComponent,
  './ScenePreviewCard.vue': stubComponent,
  './built-in-asset.png?inline': builtinAssetPreviewUrl,
  '../publicLibrary/usePublicThumbnails': publicThumbsUrl,
}, 'SceneSettingsPage.vue'))
const assetPageRef = ref()
const activeSceneAssets = ref(usedAssets)
const scroll = { scrollTop: 90, scrollTo({ top }) { this.scrollTop = top } }
const assetTriggerEvents = []
const assetTrigger = { isConnected: true, matches: () => false, focus: value => assetTriggerEvents.push(value) }
document.getElementById = () => assetTrigger
const assetDetails = []
const assetModals = []
const testAssetPage = { ...SceneSettingsPage, render: () => null }
const assetPage = detailRenderer.createApp({ setup: () => () => h(testAssetPage, {
  ref: assetPageRef, assets: activeSceneAssets.value, installedAssets: installed, optionGroups: [],
  locale: 'ko-KR', labels: messages['ko-KR'].assetPageLabels, active: true, scrollContainer: scroll,
  deletionScope: 'scene/1', submitAssetDelete: async () => ({}),
  onOptionsOpen: open => assetDetails.push(open), onModal: open => assetModals.push(open),
}) })
assetPage.mount({})
const assetPageState = assetPageRef.value.$.setupState
check(() => assert.deepEqual(assetPageState.sortedAssets.map(asset => asset.assetId).sort(), ['builtin', 'unused', 'used']))
check(() => assert.deepEqual(['builtin', 'unused', 'used'].map(id => assetPageState.usedAssetIds.has(id)),
  [true, false, true]))
check(() => assert.deepEqual(Object.values(messages).map(locale => locale.assetPageLabels.currentlyInUse),
  ['(사용 중)', '(In use)']))
activeSceneAssets.value = [usedBuiltin]
await nextTick()
check(() => assert.equal(assetPageState.usedAssetIds.has('used'), false))
activeSceneAssets.value = usedAssets
await nextTick()
check(() => assert.equal(assetPageState.usedAssetIds.has('used'), true))
scroll.scrollTop = 155
assetPageState.openExplore({ currentTarget: assetTrigger })
await nextTick()
check(() => assert.equal(assetPageState.detailTitle, messages['ko-KR'].assetPageLabels.exploreAssets))
check(() => assert.equal(scroll.scrollTop, 0))
await assetPageState.backToAssets()
check(() => assert.deepEqual([scroll.scrollTop, ...assetDetails], [155, true, false]))
check(() => assert.deepEqual(assetTriggerEvents, [{ preventScroll: true }]))
assetPageState.setAssetMenu('builtin', true)
assetPageState.chooseAssetAction('delete', installed[2])
check(() => assert.equal(assetPageState.dialog, undefined))
assetPageState.chooseAssetAction('info', installed[2])
check(() => assert.equal(assetVersion(assetPageState.dialog.asset), '1.1.0'))
assetPageState.closeDialog()
assetPageState.restoreDialogFocus()
check(() => assert.deepEqual(assetModals, [true, false]))
assetPageState.setAssetMenu('used', true)
assetPageState.chooseAssetAction('info', installed[0])
check(() => assert.equal(assetVersion(assetPageState.dialog.asset), 'r1.dev.2'))
assetPageState.closeDialog()
assetPage.unmount()

const { default: PresetCatalogPage } = await import(testModule(compileView('ui/src/features/assets/presets/PresetCatalogPage.vue'), {
  vue: vueUrl, 'ant-design-vue': antUrl, '@/components/preference-feedback': feedbackUrl,
  '../../../bridge': bridgeUrl,
  '../../../components/file-drop-surface/index.vue': stubComponent,
  '../../../components/preference-sections/index.vue': stubComponent,
  './LibraryCatalogGrid.vue': stubComponent,
}, 'PresetCatalogPage.vue'))
const presetPageRef = ref()
const importCompletion = ref(0)
const presetPageConnected = ref(true)
const presetPageBusy = ref(false)
const presetRecommendation = ref()
const presetPageDragged = ref()
const presetExplorerEvents = []
const importedFiles = []
const presetExplorerTrigger = Object.assign(new HTMLElement(), { isConnected: true, focus: () => presetExplorerEvents.push('focus') })
const testPresetPage = { ...PresetCatalogPage, render: () => null }
const presetScroller = Object.assign(scroll, { getBoundingClientRect: () => ({ left: 160, top: 0, right: 850, bottom: 570 }) })
Object.assign(window, { innerWidth: 900, innerHeight: 600 })
const presetPage = detailRenderer.createApp({ setup: () => () => h(testPresetPage, {
  ref: presetPageRef, connected: presetPageConnected.value, scrollContainer: presetScroller, labels: settings.catalogLabels,
  groups: [], busy: presetPageBusy.value, importing: false, disabled: false, canSave: true, thumbnail: () => '',
  recommendationExplore: presetRecommendation.value,
  importCompletion: importCompletion.value,
  reorder: { draggedId: presetPageDragged }, onImport: files => importedFiles.push(files),
  onExploreOpen: open => presetExplorerEvents.push(open),
}) })
presetPage.mount({})
const presetPageState = presetPageRef.value.$.setupState
presetPageState.dropSurface = { getBoundingClientRect: () => ({ left: 176, top: 16, right: 834, bottom: 580 }) }
const presetFile = { name: 'preset.HUDPRESET' }
const secondPresetFile = { name: 'another.hudpreset' }
const otherFile = { name: 'readme.md' }
const picker = { files: [presetFile, otherFile], value: 'selected file' }
function presetDragEvent(type, files = [], types = ['Files']) {
  return Object.assign(new Event(type, { cancelable: true }), { dataTransfer: { types, files, dropEffect: 'none' } })
}
check(() => assert.equal(settings.catalogLabels.importFile, 'Import from file'))
presetPageState.onFileInput({ currentTarget: picker })
check(() => assert.deepEqual(importedFiles, []))
const listDragOver = presetDragEvent('dragover')
presetPageState.onDragEnter(presetDragEvent('dragenter'))
presetPageState.onDragOver(listDragOver)
check(() => assert.deepEqual([listDragOver.defaultPrevented, listDragOver.dataTransfer.dropEffect, presetPageState.dropRegion],
  [true, 'copy', { left: '176px', top: '16px', width: '658px', height: '554px' }]))
const presetDrop = presetDragEvent('drop', [presetFile, otherFile, secondPresetFile])
presetPageState.onDrop(presetDrop)
check(() => assert.deepEqual([presetDrop.defaultPrevented, presetPageState.dropRegion, importedFiles.splice(0)],
  [true, undefined, [[presetFile, secondPresetFile]]]))
check(() => assert.deepEqual(feedback.at(-1), [settings.catalogLabels.invalidFiles, 'warning']))
presetPageState.onDrop(presetDragEvent('drop', [otherFile]))
check(() => assert.deepEqual(importedFiles, []))
const nonFileDrop = presetDragEvent('drop', [], ['text/plain'])
presetPageState.onDrop(nonFileDrop)
check(() => assert.equal(nonFileDrop.defaultPrevented, false))

for (const [state, blockedValue, availableValue] of [
  [presetPageConnected, false, true], [presetPageBusy, true, false], [presetPageDragged, 'existing-card', undefined],
]) {
  presetPageState.onDragEnter(presetDragEvent('dragenter'))
  state.value = blockedValue
  await nextTick()
  const blockedDragOver = presetDragEvent('dragover', [presetFile])
  presetPageState.onDragOver(blockedDragOver)
  presetPageState.onDrop(presetDragEvent('drop', [presetFile]))
  check(() => assert.deepEqual([blockedDragOver.defaultPrevented, blockedDragOver.dataTransfer.dropEffect,
    presetPageState.dropRegion, importedFiles], [true, 'none', undefined, []]))
  state.value = availableValue
  await nextTick()
}
const outsideDrop = presetDragEvent('drop', [presetFile])
presetPageState.onDragEnter(presetDragEvent('dragenter'))
window.dispatchEvent(outsideDrop)
check(() => assert.deepEqual([outsideDrop.defaultPrevented, presetPageState.dropRegion, importedFiles], [true, undefined, []]))
presetPageState.onDragEnter(presetDragEvent('dragenter'))
settingsWebview.dispatchEvent(new MessageEvent('message', { data: { kind: 'appSettingsHidden' } }))
check(() => assert.equal(presetPageState.dropRegion, undefined))
presetPageState.onDragEnter(presetDragEvent('dragenter'))
presetPageState.onDragLeave()
check(() => assert.equal(presetPageState.dropRegion, undefined))

scroll.scrollTop = 155
presetPageState.onDragEnter(presetDragEvent('dragenter'))
await presetPageState.openExplore(presetExplorerTrigger)
check(() => assert.deepEqual([scroll.scrollTop, presetPageState.pickerDisabled, presetPageState.dropRegion], [0, false, undefined]))
presetPageState.onFileInput({ currentTarget: picker })
check(() => assert.deepEqual([picker.value, ...importedFiles], ['', [presetFile]]))
presetPageState.onDragEnter(presetDragEvent('dragenter'))
check(() => assert.ok(presetPageState.dropRegion))
presetPageState.onDrop(presetDragEvent('drop', [presetFile]))
check(() => assert.deepEqual(importedFiles, [[presetFile], [presetFile]]))
await presetPageState.backToPresets()
check(() => assert.deepEqual([scroll.scrollTop, ...presetExplorerEvents], [155, true, false, 'focus']))
++importCompletion.value
await nextTick()
check(() => assert.deepEqual(presetExplorerEvents, [true, false, 'focus']))
await presetPageState.openExplore(presetExplorerTrigger)
++importCompletion.value
await nextTick()
await nextTick()
check(() => assert.deepEqual([scroll.scrollTop, presetPageState.pickerDisabled, ...presetExplorerEvents.slice(-3)],
  [155, true, true, false, 'focus']))
await presetPageState.openExplore(presetExplorerTrigger)
presetRecommendation.value = { group: 'manual', complete: false }
await nextTick()
presetRecommendation.value = { group: 'manual', complete: true }
await nextTick()
check(() => assert.equal(presetPageState.exploreOrigin.trigger, presetExplorerTrigger))
await presetPageState.backToPresets()
presetRecommendation.value = { group: 'automatic', complete: false }
await nextTick()
check(() => assert.equal(presetPageState.exploreOrigin.recommendationGroup, 'automatic'))
presetRecommendation.value = { group: 'other', complete: true }
await nextTick()
check(() => assert.equal(presetPageState.exploreOrigin.recommendationGroup, 'automatic'))
presetRecommendation.value = { group: 'automatic', complete: true }
await nextTick()
check(() => assert.equal(presetPageState.exploreOrigin, undefined))
presetPage.unmount()
const afterPresetPageDrop = presetDragEvent('drop', [presetFile])
window.dispatchEvent(afterPresetPageDrop)
check(() => assert.equal(afterPresetPageDrop.defaultPrevented, false))

const { readPublicAssetCards } = await import(publicLibraryModelUrl)
const { default: ExploreAssets } = await import(testModule(compileView('ui/src/features/settings/publicLibrary/ExploreAssets.vue'), {
  vue: vueUrl, 'ant-design-vue': antUrl, '../../../bridge': bridgeUrl, '../../../locale': localeUrl,
  '@/components/preference-feedback': feedbackUrl,
  '../scene/ScenePreviewCard.vue': stubComponent,
  '../scene/assetSettings': assetSettingsUrl,
  './publicLibraryModel': publicLibraryModelUrl,
  './usePublicThumbnails': publicThumbsUrl,
}, 'ExploreAssets.vue'))
let reportPreviewVisibility
globalThis.IntersectionObserver = class {
  constructor(report) { reportPreviewVisibility = report }
  observe() {}
  unobserve() {}
  disconnect() {}
}
Object.assign(window, { setTimeout, clearTimeout })
const exploreRef = ref()
const exploreActive = ref(false)
const exploreKind = ref('asset')
const exploreModel = ref({ publicCatalog: { enabled: true } })
const sceneUpdateCommands = []
const oldPin = { assetId: 'fixture', revision: 500001, devRevision: 'r1.dev.500001', hash: 'old' }
const newPin = { assetId: 'fixture', revision: 500002, devRevision: 'r1.dev.500002', hash: 'new' }
const publisher = { publisherId: 'dmeloper', packageId: 'fixture' }
const release = (pin, packageVersion) => ({
  pin: { ...pin, id: pin.assetId }, packageVersion, status: 'active', compatibility: { compatible: true },
})
const newVersion = release(newPin, '2.0.0')
const oldVersion = release(oldPin, '1.0.0')
const row = {
  kind: 'asset', displayName: { 'en-US': 'Fixture' }, ...publisher,
  latestCompatibleVersion: '2.0.0', versions: [newVersion, oldVersion],
}
const durableAsset = (pin, version) => ({ ...pin, ...publisher, packageVersion: version.packageVersion, retained: false })
const testExplore = { ...ExploreAssets, render: () => null }
let publiclyImportedPresets = 0
const exploreMounted = ref(true)
const exploreApp = detailRenderer.createApp({ setup: () => {
  providePublicThumbnails(() => exploreModel.value.publicCatalog.snapshot)
  return () => !exploreMounted.value ? null : h(testExplore, {
  ref: exploreRef, active: exploreActive.value, connected: true, busy: false, model: exploreModel.value, locale: 'en-US',
  kind: exploreKind.value,
  onPresetImported: () => { ++publiclyImportedPresets },
  submit: async (command) => {
    sceneUpdateCommands.push(command)
    return command.action === 'asset.planUpdateAll'
      ? { hresult: 0, diagnostics: [{ ...command, kind: 'asset-update-all-plan', planToken: 'reviewed' }] }
      : { hresult: 0, durable: true }
  },
  })
} })
exploreApp.mount({})
let explore = exploreRef.value.$.setupState
const setExploreModel = async (operation, installed = false, generation = '9', catalogItem = row, catalogGeneration = 2) => {
  const [currentVersion, previousVersion] = catalogItem.versions
  exploreModel.value = {
    scene: { sceneId: 'active', epoch: '4', generation, writable: true },
    publicCatalog: { enabled: true, operation, snapshot: { generation: catalogGeneration, status: 'ready', items: [catalogItem] },
      activeInstances: [{ ...oldPin, instanceId: 'older-instance' }] },
    publishedAssetInstalls: [durableAsset(oldPin, previousVersion), ...(installed ? [durableAsset(newPin, currentVersion)] : [])],
    assets: [{ id: oldPin.assetId, revisions: [oldPin, ...(installed ? [newPin] : [])] }],
  }
  await nextTick()
}
exploreActive.value = true
await nextTick()
const refresh = settingsSent.at(-1)
check(() => assert.equal(refresh.action, 'content.refresh'))
await setExploreModel({ ...refresh, terminal: true, status: 'completed' })
const selectPublicCard = () => explore.select(explore.cards[0])
check(() => assert.equal(explore.cards[0].installed, true))
check(() => assert.equal(explore.actionLabel(explore.cards[0]), 'Update'))
selectPublicCard()
const request = settingsSent.at(-1)
check(() => assert.deepEqual([request.action, request.packageVersion, request.packageRevision], ['asset.installPublished', '2.0.0', 500002]))
const transfer = { ...request, terminal: false, sceneId: 'active', sceneEpoch: '4', cancelable: true, phase: 'checking', overall: 2 }
await setExploreModel(transfer)
settingsWebview.dispatchEvent(new MessageEvent('message', { data: {
  kind: 'publicContentProgress', operation: { ...transfer, phase: 'downloading', percent: 38, overall: 11 },
} }))
check(() => assert.equal(explore.forCard(explore.cards[0]).percent, 38))
exploreActive.value = false
await setExploreModel({ ...transfer, phase: 'installing', overall: 30 })
check(() => assert.equal(explore.forCard(explore.cards[0]).phase, 'installing'))
await setExploreModel({ ...transfer, terminal: true, status: 'completed', durable: true }, true)
check(() => assert.equal(sceneUpdateCommands.length, 0))
exploreActive.value = true
await nextTick()
await nextTick()
check(() => assert.deepEqual(sceneUpdateCommands.map(entry => entry.action), ['asset.planUpdateAll']))
await setExploreModel({ ...transfer, terminal: true, status: 'completed', durable: true }, true, '10')
await explore.applyUpdate()
check(() => assert.equal(sceneUpdateCommands.length, 1))
explore.reviewChanges()
await nextTick()
await explore.applyUpdate()
check(() => assert.deepEqual(sceneUpdateCommands.map(entry => [entry.action, entry.expectedGeneration]),
  [['asset.planUpdateAll', '9'], ['asset.planUpdateAll', '10'], ['asset.updateAll', '10']]))
check(() => assert.equal(sceneUpdateCommands.at(-1).planToken, 'reviewed'))

const sameVersionCatalog = {
  ...row, latestCompatibleVersion: '1.0.0', latestCompatibleRevision: newPin.revision,
  versions: [release(newPin, '1.0.0'), oldVersion],
}
const refreshAfterReopen = settingsSent.at(-1)
check(() => assert.equal(refreshAfterReopen.action, 'content.refresh'))
await setExploreModel({ ...refreshAfterReopen, terminal: true, status: 'completed' }, false, '11', sameVersionCatalog)
const sameVersionOperation = { ...transfer, requestId: 'same-version-revision', terminal: true, packageVersion: '1.0.0' }
const wrongRevision = { ...sameVersionOperation, status: 'failed', packageRevision: oldPin.revision, errorCode: 'OLD_REVISION' }
await setExploreModel(wrongRevision, false, '11', sameVersionCatalog)
const sameVersionCard = explore.cards[0]
check(() => assert.deepEqual(sameVersionCard.versions.map(version =>
  [version.identity.packageVersion, version.identity.packageRevision, version.installed, version.conflict]),
[['1.0.0', 500002, false, false], ['1.0.0', 500001, true, false]]))
check(() => assert.equal(new Set(sameVersionCard.versions.map(version => version.key)).size, 2))
check(() => assert.equal(explore.actionLabel(sameVersionCard), 'Update'))
check(() => assert.equal(explore.failedCard(sameVersionCard), undefined))

const recommendation = { ...sameVersionOperation, packageRevision: newPin.revision, recommended: true }
await setExploreModel({ ...recommendation, requestId: 'automatic-failure', status: 'failed' }, false, '11', sameVersionCatalog)
check(() => assert.equal(explore.failedCard(explore.cards[0]), undefined))
await setExploreModel({ ...recommendation, requestId: 'automatic-success', status: 'completed', durable: true }, true, '11', sameVersionCatalog)
await nextTick()
check(() => assert.equal(sceneUpdateCommands.length, 3))

await setExploreModel(wrongRevision, false, '11', sameVersionCatalog)
selectPublicCard()
const exactRequest = settingsSent.at(-1)
check(() => assert.deepEqual([exactRequest.packageVersion, exactRequest.packageRevision], ['1.0.0', 500002]))
await setExploreModel({ ...wrongRevision, requestId: exactRequest.requestId }, false, '11', sameVersionCatalog)
check(() => assert.equal(explore.submitted.requestId, exactRequest.requestId))
await setExploreModel({ ...sameVersionOperation, ...exactRequest, status: 'completed', durable: true }, true, '11', sameVersionCatalog)
await nextTick()
check(() => assert.equal(sceneUpdateCommands.length, 4))
check(() => assert.deepEqual(sceneUpdateCommands.at(-1).targetPin,
  { assetId: newPin.assetId, devRevision: newPin.devRevision, hash: newPin.hash }))

const previewKey = explore.cards[0].key
const previewRequests = () => settingsSent.filter(({ action }) => action === 'content.preview')
const finishPreview = (request, source, busyRequestId) => settingsWebview.dispatchEvent(new MessageEvent('message', { data: {
  kind: 'publicAssetPreview', requestId: request.requestId, source, busyRequestId,
} }))
const thumbnailNode = {}
explore.publishedPreviews.observe.mounted(thumbnailNode, { value: previewKey })
const reopenExplore = async () => {
  reportPreviewVisibility([{ isIntersecting: false, target: thumbnailNode }])
  exploreActive.value = false
  await nextTick()
  exploreActive.value = true
  await nextTick()
  reportPreviewVisibility([{ isIntersecting: true, target: thumbnailNode }])
}
reportPreviewVisibility([{ isIntersecting: true, target: thumbnailNode }])
check(() => assert.equal(explore.publishedPreviews.image(previewKey), undefined))
check(() => assert.equal(previewRequests().length, 0))

const withPreview = { ...sameVersionCatalog, hasPreview: true }
await setExploreModel(undefined, true, '11', withPreview, 3)
const failedPreviewRequest = previewRequests().at(-1)
check(() => assert.deepEqual([failedPreviewRequest.packageId, failedPreviewRequest.generation], [publisher.packageId, 3]))
finishPreview(failedPreviewRequest, 'https://example.invalid/remote.png')
check(() => assert.equal(explore.publishedPreviews.image(previewKey), undefined))
check(() => assert.equal(previewRequests().length, 1))

await reopenExplore()
const olderPreviewRequest = previewRequests().at(-1)
check(() => assert.equal(previewRequests().length, 2))
check(() => assert.equal(olderPreviewRequest.generation, 3))
await setExploreModel(undefined, true, '11', withPreview, 4)
const approvedPreview = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+/XuoAAAAASUVORK5CYII='
finishPreview(olderPreviewRequest, approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), undefined))
const approvedPreviewRequest = previewRequests().at(-1)
check(() => assert.equal(approvedPreviewRequest.generation, 4))
finishPreview(approvedPreviewRequest, approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), approvedPreview))
explore.publishedPreviews.reject(previewKey, 'data:image/png;base64,stale')
check(() => assert.equal(explore.publishedPreviews.image(previewKey), approvedPreview))
explore.publishedPreviews.reject(previewKey, approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), undefined))
await reopenExplore()
check(() => assert.equal(previewRequests().length, 4))
finishPreview(previewRequests().at(-1), approvedPreview)
const resumePreview = (requestId, generation) => settingsWebview.dispatchEvent(new MessageEvent('message', {
  data: { kind: 'publicAssetPreviewResume', requestId, generation },
}))
const hideSettings = () => settingsWebview.dispatchEvent(new MessageEvent('message', {
  data: { kind: 'appSettingsHidden' },
}))
await setExploreModel(undefined, true, '11', withPreview, 5)
const interruptedPreview = previewRequests().at(-1)
const requestsBeforeResume = previewRequests().length
hideSettings()
resumePreview(null, 4)
resumePreview(interruptedPreview.requestId, 5)
check(() => assert.equal(previewRequests().length, requestsBeforeResume))
hideSettings()
resumePreview(null, 5)
const resumedPreview = previewRequests().at(-1)
check(() => assert.notEqual(resumedPreview.requestId, interruptedPreview.requestId))
check(() => assert.equal(previewRequests().length, requestsBeforeResume + 1))
resumePreview(null, 5)
check(() => assert.equal(previewRequests().length, requestsBeforeResume + 1))
finishPreview(interruptedPreview, approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), approvedPreview))
finishPreview(resumedPreview, approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), approvedPreview))

const originalPreviewTimer = window.setTimeout
let triggerPreviewTimeout
window.setTimeout = (callback, delay) => {
  if (delay === 14000) triggerPreviewTimeout = callback
  return originalPreviewTimer(callback, delay)
}
await setExploreModel(undefined, true, '11', withPreview, 6)
const timedOutPreview = previewRequests().at(-1)
const requestsBeforeTimeout = previewRequests().length
hideSettings()
triggerPreviewTimeout()
check(() => assert.equal(previewRequests().length, requestsBeforeTimeout))
resumePreview(timedOutPreview.requestId, 6)
check(() => assert.equal(previewRequests().length, requestsBeforeTimeout))
finishPreview(timedOutPreview, approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), approvedPreview))
window.setTimeout = originalPreviewTimer
hideSettings()
await setExploreModel(undefined, true, '11', withPreview, 7)
const requestsBeforeForeign = previewRequests().length
resumePreview('previous-document', 7)
check(() => assert.equal(previewRequests().length, requestsBeforeForeign))
finishPreview({ requestId: 'previous-document' })
check(() => assert.equal(previewRequests().length, requestsBeforeForeign + 1))
finishPreview(previewRequests().at(-1), approvedPreview)
await setExploreModel(undefined, true, '11', withPreview, 8)
const beforeBusyReply = previewRequests().length
const requestWithBusyReply = previewRequests().at(-1)
finishPreview(requestWithBusyReply, undefined, 'native-worker-from-before-reload')
check(() => assert.equal(previewRequests().length, beforeBusyReply))
finishPreview({ requestId: 'native-worker-from-before-reload' })
check(() => assert.equal(previewRequests().length, beforeBusyReply + 1))
check(() => assert.equal(previewRequests().at(-1).packageId, requestWithBusyReply.packageId))
finishPreview(previewRequests().at(-1), approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), approvedPreview))

// Remounting the card on the same signed generation makes a previously failed preview eligible again.
explore.publishedPreviews.reject(previewKey, approvedPreview)
await reopenExplore()
const failedOnScreen = previewRequests().at(-1)
finishPreview(failedOnScreen)
const beforeRemount = previewRequests().length
explore.publishedPreviews.observe.unmounted(thumbnailNode, {})
explore.publishedPreviews.observe.mounted(thumbnailNode, { value: previewKey })
reportPreviewVisibility([{ isIntersecting: true, target: thumbnailNode }])
check(() => assert.equal(previewRequests().length, beforeRemount + 1))
const failedAfterUnmount = previewRequests().at(-1)
explore.publishedPreviews.observe.unmounted(thumbnailNode, {})
finishPreview(failedAfterUnmount)
check(() => assert.equal(previewRequests().length, beforeRemount + 1))
explore.publishedPreviews.observe.mounted(thumbnailNode, { value: previewKey })
reportPreviewVisibility([{ isIntersecting: true, target: thumbnailNode }])
check(() => assert.equal(previewRequests().length, beforeRemount + 2))
finishPreview(previewRequests().at(-1), approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(previewKey), approvedPreview))
for (const [error, notice, damaged] of [
  ['PUBLIC_CATALOG_FETCH_FAILED', 'Check the connection', false],
  ['PUBLIC_CATALOG_CACHE_UNREADABLE', 'is in use', false],
  ['PUBLIC_CATALOG_CACHE_INVALID', 'is damaged', true],
]) {
  exploreModel.value = { ...exploreModel.value, publicCatalog: { ...exploreModel.value.publicCatalog,
    snapshot: { status: 'stale', error, generation: 8, items: [row] },
  } }
  await nextTick()
  check(() => assert.deepEqual([explore.catalogCode, explore.catalogGeneration, explore.catalogDamaged], [error, 8, damaged]))
  check(() => assert.match(explore.catalogNotice, new RegExp(notice)))
}
const publicPresetRow = {
  kind: 'preset', displayName: { 'en-US': 'Public preset' }, publisherId: 'dmeloper', packageId: 'public-preset', latestCompatibleVersion: '1.0.0',
  hasPreview: true,
  versions: [{ packageVersion: '1.0.0', status: 'active', compatibility: { compatible: true },
    pin: { id: 'preset-public', revision: 500001, devRevision: 'r1.dev.500001', hash: 'preset-file' } }],
}
exploreModel.value = { publicCatalog: { enabled: true, snapshot: { status: 'ready', generation: 9, items: [publicPresetRow] } } }
await nextTick()
check(() => assert.equal(explore.cards.length, 0))
exploreKind.value = 'preset'
await nextTick()
for (let i = 0; i < 2 && explore.submitted; ++i) {
  const outstanding = settingsSent.find(({ requestId }) => requestId === explore.submitted.requestId)
  check(() => assert.equal(outstanding.action, 'content.refresh'))
  exploreModel.value = { publicCatalog: { ...exploreModel.value.publicCatalog,
    operation: { ...outstanding, terminal: true, status: 'completed' } } }
  await nextTick()
}
check(() => assert.equal(explore.submitted, undefined))
const presetCard = () => explore.cards[0]
check(() => assert.deepEqual([presetCard().hasPreview, explore.actionLabel(presetCard())], [true, 'Import']))
explore.publishedPreviews.observe.updated(thumbnailNode, { value: presetCard().key, oldValue: previewKey })
const presetPreview = previewRequests().at(-1)
check(() => assert.equal(presetPreview.packageId, publicPresetRow.packageId))
finishPreview(presetPreview, approvedPreview)
check(() => assert.equal(explore.publishedPreviews.image(presetCard().key), approvedPreview))
explore.select(presetCard())
const firstPresetInstall = settingsSent.at(-1)
// Changing sidebar pages unmounts the explorer. The preset list mounts it hidden on return.
const resumePreset = async (command, overall) => {
  const operation = { ...command, phase: 'downloading', terminal: false, cancelable: true, overall }
  exploreModel.value = { ...exploreModel.value, publicCatalog: { ...exploreModel.value.publicCatalog, operation } }
  await nextTick()
  exploreMounted.value = false
  await nextTick()
  exploreActive.value = false
  exploreMounted.value = true
  await nextTick()
  explore = exploreRef.value.$.setupState
  exploreActive.value = true
  await nextTick()
  check(() => assert.deepEqual([explore.submitted?.requestId, explore.forCard(presetCard()).overall,
    settingsSent.at(-1).requestId], [command.requestId, overall, command.requestId]))
}
const finishEntryRefresh = async () => {
  const refresh = settingsSent.at(-1)
  check(() => assert.equal(refresh.action, 'content.refresh'))
  exploreModel.value = { ...exploreModel.value, publicCatalog: { ...exploreModel.value.publicCatalog,
    operation: { ...refresh, terminal: true, status: 'completed' } } }
  await nextTick()
}
check(() => assert.deepEqual([firstPresetInstall.action, firstPresetInstall.packageVersion, firstPresetInstall.packageRevision],
  ['preset.installPublished', '1.0.0', 500001]))
await resumePreset(firstPresetInstall, 12)
check(() => assert.deepEqual([explore.actionLabel(presetCard()), explore.forCard(presetCard()).overall], ['Cancel', 12]))
explore.select(presetCard())
check(() => assert.deepEqual([settingsSent.at(-1).action, settingsSent.at(-1).targetRequestId],
  ['content.cancel', firstPresetInstall.requestId]))
exploreModel.value = { ...exploreModel.value, publicCatalog: { ...exploreModel.value.publicCatalog,
  operation: { ...firstPresetInstall, terminal: true, status: 'canceled' } } }
await nextTick()
await finishEntryRefresh()
check(() => assert.equal(explore.actionLabel(presetCard()), 'Import'))
explore.select(presetCard())
const failedPresetInstall = settingsSent.at(-1)
await resumePreset(failedPresetInstall, 27)
exploreModel.value = { ...exploreModel.value, publicCatalog: { ...exploreModel.value.publicCatalog,
  operation: { ...failedPresetInstall, terminal: true, status: 'failed', errorCode: 'PUBLIC_CONTENT_INSTALL_FAILED' } } }
await nextTick()
await finishEntryRefresh()
check(() => assert.equal(explore.actionLabel(presetCard()), 'Retry'))
check(() => assert.equal(publiclyImportedPresets, 0))
explore.select(presetCard())
const publicPresetInstall = settingsSent.at(-1)
await resumePreset(publicPresetInstall, 35)
for (const mismatch of [{ requestId: 'another-import' }, { packageRevision: publicPresetInstall.packageRevision + 1 }]) {
  exploreModel.value = { ...exploreModel.value, publicCatalog: { ...exploreModel.value.publicCatalog,
    rejection: { ...publicPresetInstall, ...mismatch, terminal: true, status: 'completed', durable: true } } }
  await nextTick()
  check(() => assert.deepEqual([explore.submitted?.requestId, publiclyImportedPresets], [publicPresetInstall.requestId, 0]))
}
exploreModel.value = { ...exploreModel.value, publicCatalog: { ...exploreModel.value.publicCatalog,
  operation: { ...publicPresetInstall, terminal: true, durable: true, status: 'completed' } },
  publishedPresetInstalls: [{ presetId: 'preset-public', ...publicPresetInstall, ...publicPresetRow.versions[0].pin }],
  presets: [{ id: 'preset-public', revisions: [publicPresetRow.versions[0].pin] }],
}
await nextTick()
check(() => assert.deepEqual(presetCard().target.pin,
  { id: 'preset-public', revision: 500001, devRevision: 'r1.dev.500001', hash: 'preset-file' }))
check(() => assert.deepEqual([explore.actionLabel(presetCard()), explore.actionDisabled(presetCard())], ['Imported', true]))
check(() => assert.equal(publiclyImportedPresets, 1))
const commandsAfterPresetImport = settingsSent.length
explore.select(presetCard())
check(() => assert.equal(settingsSent.length, commandsAfterPresetImport))
exploreApp.unmount()

const latestPin = { ...newPin, revision: 500003, devRevision: 'r1.dev.500003', hash: 'latest' }
const highestInternalRevision = release(latestPin, '1.0.0')
const middleInternalRevision = release(newPin, '1.1.0')
const spongeCardModel = {
  publicCatalog: {
    snapshot: { items: [{ ...row, packageId: 'sponge-hud', latestCompatibleVersion: '1.0.0',
      latestCompatibleRevision: 500003, versions: [highestInternalRevision, middleInternalRevision, oldVersion] }] },
    activeInstances: [{ ...newPin, instanceId: 'middle-instance' }],
  },
  publishedAssetInstalls: [{ ...durableAsset(latestPin, highestInternalRevision), packageId: 'sponge-hud' },
    { ...durableAsset(newPin, middleInternalRevision), packageId: 'sponge-hud' }],
  assets: [{ id: oldPin.assetId, revisions: [oldPin, newPin, latestPin] }],
}
const [spongeCard] = readPublicAssetCards(spongeCardModel, 'en-US')
check(() => assert.equal(spongeCard.recommendedRevision, 500003))
check(() => assert.deepEqual(spongeCard.versions.map(version => [version.pin.revision, version.updateAvailable]),
  [[500003, true], [500002, false], [500001, false]]))

const firstUseRef = ref()
const firstUseKind = ref('preset')
const firstUseLocale = ref('en-US')
const automaticInstall = { action: 'asset.installPublished', requestId: 'recommended', recommended: true, recommendationGroup: 'recommended',
  terminal: false, phase: 'checking', presetStepId: 'starter' }
const firstUseModel = ref({ publicCatalog: { enabled: true, operation: automaticInstall,
  snapshot: { generation: 0, status: 'idle', items: [] } } })
const firstUseApp = detailRenderer.createApp({ setup: () => () => h(testExplore, {
  ref: firstUseRef, active: true, connected: true, busy: false, model: firstUseModel.value, locale: firstUseLocale.value,
  kind: firstUseKind.value,
  submit: async () => ({}),
}) })
const refreshRequests = () => settingsSent.filter(({ action }) => action === 'content.refresh')
const beforeFirstUse = refreshRequests().length
firstUseApp.mount({})
const firstUse = firstUseRef.value.$.setupState
async function publishFirstUse(operation, snapshot = firstUseModel.value.publicCatalog.snapshot) {
  firstUseModel.value = { publicCatalog: { enabled: true, operation, snapshot } }
  await nextTick()
}
check(() => assert.equal(refreshRequests().length, beforeFirstUse))
settingsWebview.dispatchEvent(new MessageEvent('message', { data: { kind: 'publicContentProgress',
  operation: { ...automaticInstall, phase: 'downloading', recommendationStage: 'preset', percent: 41, overall: 12 },
} }))
await nextTick()
check(() => assert.deepEqual([firstUse.recommendedLabel, firstUse.recommendedPercent],
  ['Starter preset · Downloading', 12]))
await publishFirstUse({ ...automaticInstall, presetStepId: 'dependency', recommendationStage: 'asset',
  phase: 'downloading', percent: 63, overall: 16 })
check(() => assert.deepEqual([firstUse.recommendedLabel, firstUse.recommendedPercent],
  ['Sponge Pack asset · Downloading', 16]))
await publishFirstUse({ ...automaticInstall, presetStepId: 'dependency', recommendationStage: 'asset',
  phase: 'installing', presetDependency: true, cancelable: true, overall: 70 })
for (const language of ['ko-KR', 'en-US']) {
  firstUseLocale.value = language
  const labels = messages[language].assetExploreLabels
  await nextTick()
  check(() => assert.equal(firstUse.recommendedLabel, `${labels.recommendedAsset} · ${labels.installing}`))
}
const recommendedCancels = () => settingsSent.filter(command => command.action === 'content.cancel'
  && command.targetRequestId === automaticInstall.requestId).length
firstUse.cancelInstall(firstUse.recommended)
firstUse.cancelInstall(firstUse.recommended)
check(() => assert.equal(recommendedCancels(), 1))
// The first step can finish committing while hidden, without publishing the intermediate refusal.
settingsWebview.dispatchEvent(new MessageEvent('message', { data: { kind: 'appSettingsHidden' } }))
await publishFirstUse({ ...automaticInstall, presetStepId: 'register', recommendationStage: 'preset',
  action: 'preset.installPublished', phase: 'installing', cancelable: true, overall: 92 })
check(() => assert.equal(firstUse.cancellation, ''))
firstUse.cancelInstall(firstUse.recommended)
firstUse.cancelInstall(firstUse.recommended)
check(() => assert.equal(recommendedCancels(), 2))
for (const language of ['ko-KR', 'en-US']) {
  firstUseLocale.value = language
  const labels = messages[language].assetExploreLabels
  await nextTick()
  check(() => assert.equal(firstUse.recommendedLabel, `${labels.recommendedPreset} · ${messages[language].presetExploreLabels.installing}`))
}
await publishFirstUse({ ...automaticInstall, presetStepId: 'apply', phase: 'applying', action: 'preset.apply', overall: 95 })
check(() => assert.deepEqual([firstUse.recommendedLabel, firstUse.recommendedPercent],
  [messages['en-US'].assetExploreLabels.recommendedApplying, 95]))
await publishFirstUse({ ...automaticInstall, terminal: true, status: 'failed' })
check(() => assert.equal(refreshRequests().length, beforeFirstUse + 1))
const firstUseRefresh = refreshRequests().at(-1)
await publishFirstUse({ ...firstUseRefresh, terminal: true, status: 'failed' })
check(() => assert.equal(firstUse.recommended.requestId, automaticInstall.requestId))
check(() => assert.deepEqual([firstUse.catalogFailed, firstUse.catalogLoading], [true, false]))
check(() => assert.equal(refreshRequests().length, beforeFirstUse + 1))
firstUse.submitContent('content.refresh')
const firstRetry = refreshRequests().at(-1)
await publishFirstUse({ ...firstRetry, terminal: true, status: 'canceled' })
check(() => assert.deepEqual([firstUse.catalogFailed, firstUse.catalogLoading], [true, false]))
check(() => assert.equal(refreshRequests().length, beforeFirstUse + 2))

firstUse.submitContent('content.refresh')
firstUseKind.value = 'asset'
const oldRecommendation = { ...sameVersionCatalog, latestCompatibleRevision: oldPin.revision, versions: [oldVersion] }
await publishFirstUse({ ...refreshRequests().at(-1), terminal: true, status: 'completed' },
  { generation: 1, status: 'ready', items: [oldRecommendation] })
firstUse.select(firstUse.cards[0])
const oldRequest = settingsSent.at(-1)
check(() => assert.equal(oldRequest.packageRevision, oldPin.revision))
const oldTransfer = { ...oldRequest, terminal: false, phase: 'downloading', percent: 21, cancelable: true }
await publishFirstUse(oldTransfer, { generation: 2, status: 'ready', items: [sameVersionCatalog] })
check(() => assert.equal(firstUse.submitted.requestId, oldRequest.requestId))
check(() => assert.equal(firstUse.forCard(firstUse.cards[0]).percent, 21))
check(() => assert.equal(firstUse.actionLabel(firstUse.cards[0]), 'Cancel'))
const beforeExactCancel = settingsSent.length
firstUse.select(firstUse.cards[0])
firstUse.select(firstUse.cards[0])
check(() => assert.deepEqual(settingsSent.slice(beforeExactCancel).map(({ action, targetRequestId }) => [action, targetRequestId]), [
  ['content.cancel', oldRequest.requestId],
]))
await publishFirstUse({ ...oldTransfer, phase: 'installing', overall: 94, cancelable: false, cancelRequested: false })
check(() => assert.equal(firstUse.cancellation, ''))
check(() => assert.equal(firstUse.actionDisabled(firstUse.cards[0]), true))
await publishFirstUse({ ...oldTransfer, terminal: true, status: 'failed', errorCode: 'OLD_DOWNLOAD_FAILED' })
firstUse.submitContent('content.refresh')
await publishFirstUse({ ...refreshRequests().at(-1), terminal: true, status: 'completed' })
check(() => assert.equal(firstUse.failedCard(firstUse.cards[0]).identity.packageRevision, oldPin.revision))
check(() => assert.equal(firstUse.failedCard(firstUse.cards[0]).code, 'OLD_DOWNLOAD_FAILED'))
check(() => assert.equal(firstUse.actionLabel(firstUse.cards[0]), messages['en-US'].assetExploreLabels.install))
firstUse.select(firstUse.cards[0])
check(() => assert.equal(settingsSent.at(-1).packageRevision, newPin.revision))
firstUseApp.unmount()

const { default: AssetManagementDialog } = await import(testModule(assetDialogScript, {
  vue: vueUrl, 'ant-design-vue': antUrl, './assetSettings': assetSettingsUrl,
  '@/components/preference-feedback': feedbackUrl,
}, 'AssetManagementDialog.vue'))
const assetDialogRef = ref()
const assetDialogTarget = ref()
const deletionScope = ref('scene/1')
const deleteRequests = []
const closedAssetDialogs = []
const testAssetDialog = { ...AssetManagementDialog, render: () => null }
const assetDialog = detailRenderer.createApp({ setup: () => () => h(testAssetDialog, {
  ref: assetDialogRef, labels: messages['en-US'].assetPageLabels, name: 'Clock',
  scope: deletionScope.value, target: assetDialogTarget.value,
  submit: command => new Promise(resolve => deleteRequests.push({ command, resolve })),
  onClose: deleted => closedAssetDialogs.push(deleted),
}) })
assetDialog.mount({})
const assetDialogState = assetDialogRef.value.$.setupState
const deletePlan = (planToken, extra = {}) => ({ kind: 'asset-permanent-delete-plan', id: usedAsset.assetId,
  name: usedAsset.name, planToken, canApply: true, blockers: [],
  resources: [{ kind: 'installed-revision', name: 'r1.dev.1' }], objects: [{ id: '9007199254740999', name: 'Clock hands' }], ...extra })
const settle = async (request, operation) => { request.resolve(operation); await Promise.resolve(); await nextTick() }
check(() => assert.equal(readAssetDeletePlan([deletePlan('wrong', { id: 'different' })], 'used'), undefined))
assetDialogTarget.value = { action: 'delete', asset: usedAsset }
await nextTick()
check(() => assert.deepEqual(deleteRequests[0].command, planAction))
await assetDialogState.confirmDelete()
assetDialogState.closeDialog()
check(() => assert.deepEqual([deleteRequests.length, ...closedAssetDialogs], [1]))
const blocker = { kind: 'current-object', id: '9007199254740999', name: 'Clock hands' }
await settle(deleteRequests[0], { hresult: 0, diagnostics: [deletePlan('', {
  canApply: false, blockers: [blocker], objects: [], resources: [],
})] })
check(() => assert.deepEqual(assetDialogState.settledPlan.blockers, [blocker]))
check(() => assert.equal(assetDialogState.canConfirm, false))
void assetDialogState.requestPlan()
await settle(deleteRequests[1], { hresult: 0, diagnostics: [deletePlan('plan-1')] })
check(() => assert.equal(assetDialogState.canConfirm, true))
void assetDialogState.confirmDelete()
await assetDialogState.confirmDelete()
check(() => assert.deepEqual(deleteRequests[2].command, { action: 'asset.deletePermanently', id: 'used', planToken: 'plan-1' }))
check(() => assert.equal(deleteRequests.length, 3))
await settle(deleteRequests[2], { hresult: -1, errorCode: 'ASSET_PERMANENT_DELETE_PLAN_CHANGED', diagnostics: [deletePlan('plan-2')] })
check(() => assert.deepEqual([assetDialogState.settledPlan.token, deleteRequests.length, closedAssetDialogs.length], ['plan-2', 3, 0]))
deletionScope.value = 'scene/2'
await nextTick()
check(() => assert.equal(assetDialogState.canConfirm, false))
await assetDialogState.confirmDelete()
check(() => assert.equal(deleteRequests.length, 3))
void assetDialogState.requestPlan()
await settle(deleteRequests[3], { hresult: 0, diagnostics: [deletePlan('plan-3')] })
void assetDialogState.confirmDelete()
await settle(deleteRequests[4], { hresult: 0, durable: false })
check(() => assert.equal(closedAssetDialogs.length, 0))

// A late plan for a dismissed/replaced target must not be shown in the reopened dialog.
void assetDialogState.requestPlan()
const oldDeletePlanRequest = deleteRequests.at(-1)
assetDialogTarget.value = undefined
await nextTick()
assetDialogTarget.value = { action: 'delete', asset: usedAsset }
await nextTick()
const reopenedDeletePlanRequest = deleteRequests.at(-1)
check(() => assert.notEqual(reopenedDeletePlanRequest, oldDeletePlanRequest))
await settle(oldDeletePlanRequest, { hresult: 0, diagnostics: [deletePlan('late-plan')] })
check(() => assert.deepEqual([assetDialogState.pending, assetDialogState.settledPlan], ['asset.planDeletePermanently', undefined]))
await settle(reopenedDeletePlanRequest, { hresult: 0, diagnostics: [deletePlan('plan-4')] })
void assetDialogState.confirmDelete()
await settle(deleteRequests.at(-1), { hresult: -1, durable: false, errorCode: 'ASSET_PERMANENT_DELETE_RESOURCE_IN_USE' })
check(() => assert.deepEqual(feedback.at(-1), [
  `${messages['en-US'].assetPageLabels.deleteResourceInUse} [ASSET_PERMANENT_DELETE_RESOURCE_IN_USE]`, 'error',
]))
check(() => assert.deepEqual([assetDialogState.settledPlan, closedAssetDialogs.length], [undefined, 0]))
void assetDialogState.requestPlan()
await settle(deleteRequests.at(-1), { hresult: 0, diagnostics: [deletePlan('plan-5')] })
void assetDialogState.confirmDelete()
await settle(deleteRequests.at(-1), { hresult: 0, durable: true })
check(() => assert.deepEqual(closedAssetDialogs, [true]))
assetDialog.unmount()

// A hidden native host can consume a thumbnail receipt without forwarding it to Vue.
globalThis.document = Object.assign(new EventTarget(), { hidden: false })
const { useObjectLibraryPreviews } = await import(settingsModule('features/settings/scene/useObjectLibraryPreviews.ts', {
  '../../../bridge': bridgeUrl,
}))
const objectPreviewIds = new Set(['stored-object'])
let objectPreviews
const objectPreviewApp = detailRenderer.createApp({ setup() {
  objectPreviews = useObjectLibraryPreviews(() => objectPreviewIds, () => true)
  return () => null
} })
objectPreviewApp.mount({})
const hostEvent = data => settingsWebview.dispatchEvent(new MessageEvent('message', { data }))
const objectImage = { removeAttribute(name) { delete this[name] } }
const objectPreview = { querySelector: () => objectImage }
const objectPreviewRequests = () => settingsSent.filter(({ action }) => action === 'objectLibrary.thumbnail')
hostEvent({ kind: 'appSettingsHidden' })
objectPreviews.observe.mounted(objectPreview, { value: 'stored-object' })
reportPreviewVisibility([{ target: objectPreview, isIntersecting: true }])
check(() => assert.equal(objectPreviewRequests().length, 0))
hostEvent({ kind: 'appSettingsShown' })
const interruptedObjectPreview = objectPreviewRequests().at(-1)
check(() => assert.equal(interruptedObjectPreview.id, 'stored-object'))
hostEvent({ kind: 'appSettingsHidden' })
hostEvent({ kind: 'appSettingsShown' })
const resumedObjectPreview = objectPreviewRequests().at(-1)
hostEvent({ kind: 'appSettingsShown' })
check(() => assert.deepEqual([objectPreviewRequests().length, resumedObjectPreview.id], [2, 'stored-object']))
check(() => assert.notEqual(resumedObjectPreview.requestId, interruptedObjectPreview.requestId))
hostEvent({ kind: 'objectLibraryThumbnail', ...interruptedObjectPreview, status: 'completed', source: approvedPreview })
check(() => assert.equal(objectImage.hidden, true))
hostEvent({ kind: 'objectLibraryThumbnail', ...resumedObjectPreview, status: 'completed', source: approvedPreview })
check(() => assert.deepEqual([objectImage.hidden, objectImage.src], [false, approvedPreview]))
objectPreviewApp.unmount()

delete globalThis.window
delete globalThis.document

const { composeObjectEditorSections, projectObjectEditorFormSections } =
  await import(testFileModule('ui/src/features/editor/components/objectEditorLayout.ts'))
const nativeLayoutFields = [
  { field: 'object.x', kind: 'number' },
  { field: 'object.width', kind: 'number' },
  { field: 'object.height', kind: 'number', disabled: true },
  { field: 'image.path', kind: 'imageFile', group: 'image', canResetSize: true },
  { field: 'item.name', kind: 'text', group: 'item' },
  { field: 'image.offsetX', kind: 'number', group: 'image' },
]
const sectionTitle = { 'ko-KR': '혼합 설정', 'en-US': 'Mixed settings' }
const customSections = composeObjectEditorSections([
  { id: 'mixed', title: sectionTitle, icon: 'package', items: [
    { divider: true },
    { row: [{ field: 'object.x' }, { action: 'image.preview' }] },
    { divider: true },
    { field: 'item.name', label: { 'ko-KR': '이름', 'en-US': 'Name' } },
    { field: 'image.offsetX', hidden: true },
    { field: 'click.target' },
    { action: 'slot.createItem' },
    { group: 'transform.size' },
    { divider: true },
  ] },
  { id: 'empty', title: sectionTitle, items: [{ field: 'text.fontSize' }, { divider: true }] },
], { fields: nativeLayoutFields, korean: false, actionAvailable: action => action === 'image.preview' })
const [custom] = customSections
check(() => assert.deepEqual(customSections.map(section => section.id), ['mixed']))
check(() => assert.equal(custom.label, 'Mixed settings'))
check(() => assert.deepEqual(custom.items.map(item => item.kind), ['row', 'divider', 'field', 'transform-stack']))
check(() => assert.deepEqual(custom.items[0].items.map(item => item.key), ['object.x', 'image.preview']))
check(() => assert.equal(custom.items[2].label, 'Name'))
check(() => assert.equal(custom.items[3].items[0].group, 'transform.size'))
check(() => assert.deepEqual(custom.items[3].items[0].fields.map(item => [item.key, item.row.disabled === true]),
  [['object.width', false], ['object.height', true]]))
const scopedImageRows = ['item', 'slot'].map(target => ({
  field: 'image.path', kind: 'imageFile', group: 'image', target, canResetSize: true,
}))
const scopedTransformRows = ['slot', 'item'].flatMap(target => ['object.x', 'object.width', 'object.height', 'object.rotation']
  .map(field => ({ field, kind: 'number', target, commitOnly: true })))
const declaration = (id, items) => ({ editor: [{ id, title: sectionTitle, items }] })
const representative = declaration('representative', [
  { group: 'item.launch' }, { action: 'image.preview' }, { group: 'transform.size' },
  { field: 'image.path', target: 'item' }, { field: 'object.height' },
])
const peer = declaration('peer', [
  { field: 'object.width' }, { field: 'image.path' }, { field: 'item.name' },
  { field: 'image.path', target: 'slot' }, { field: 'click.target', hidden: true },
])
const form = {
  fields: [...nativeLayoutFields.slice(3), ...scopedImageRows, { field: 'click.target', kind: 'launchTarget' }],
  transformRows: nativeLayoutFields.slice(0, 3), groupTarget: false, emptySlot: false, korean: false, common: true,
  actionAvailable: action => action === 'image.preview',
}
const flatten = items => items.flatMap(item => item.fields ? flatten(item.fields) : item.items ? flatten(item.items) : [item])
const commonItems = (primary, peers) => flatten(projectObjectEditorFormSections(primary, { ...form, layoutPeers: peers })
  .flatMap(section => section.items))
check(() => assert.deepEqual(commonItems(representative, [peer]).map(item => item.key),
  ['item.name', 'image.preview', 'object.width']))
check(() => assert.deepEqual(commonItems(peer, [representative]).map(item => item.key),
  ['object.width', 'image.path', 'item.name']))
check(() => assert.deepEqual(commonItems(representative, [{ editor: [] }]), []))
check(() => assert.deepEqual(commonItems(undefined, []), []))
check(() => assert.deepEqual(commonItems(representative, [declaration('disjoint', [
  { field: 'image.path', target: 'slot' }, { group: 'image.basic', hidden: true },
])]), []))

const imageAndSizeForm = { ...form, transformRows: scopedTransformRows,
  actionAvailable: action => ['image.preview', 'image.openAdjustment', 'image.resetSize'].includes(action) }
const projectedItems = (primary, peers) => flatten(projectObjectEditorFormSections(primary, {
  ...imageAndSizeForm, layoutPeers: peers,
}).flatMap(section => section.items))
const basicImage = declaration('basic-image', [{ group: 'image.basic', target: 'item' }])
const customImage = hidden => declaration('custom-image', [
  { field: 'image.path', target: 'item' }, { action: 'image.openAdjustment', target: 'item', label: sectionTitle, hidden },
])
for (const [primary, other] of [[basicImage, customImage(true)], [customImage(true), basicImage]]) {
  check(() => assert.deepEqual(projectedItems(primary, [other]).map(item => [item.kind, item.detailsAction]),
    [['image-preview', undefined]]))
}
check(() => assert.equal(projectedItems(customImage(false), [basicImage])[0].detailsAction?.label, sectionTitle['en-US']))
check(() => assert.equal(projectedItems(basicImage, [customImage(false)])[0].detailsAction?.action, 'image.openAdjustment'))
check(() => assert.deepEqual(projectedItems(basicImage, [declaration('details-only', [
  { action: 'image.openAdjustment', target: 'item' },
])]).map(item => item.action), ['image.openAdjustment']))

const groupedSize = declaration('size-group', [{ group: 'transform.size', target: 'item' }])
const explicitSize = declaration('explicit-size', [
  { field: 'object.width', target: 'item' }, { field: 'object.height', target: 'item' },
  { action: 'image.resetSize', target: 'item' },
])
for (const [primary, other] of [[groupedSize, explicitSize], [explicitSize, groupedSize]]) {
  check(() => assert.deepEqual(projectedItems(primary, [other]).map(item => item.key),
    ['item/object.width', 'item/object.height', 'item/image.resetSize']))
}
check(() => assert.deepEqual(projectedItems(groupedSize, [declaration('reset-only', [
  { action: 'image.resetSize', target: 'item' },
])]).map(item => item.action), ['image.resetSize']))

const [sharedImage] = composeObjectEditorSections([
  { id: 'slot', title: sectionTitle, items: [{ group: 'image.basic', target: 'slot' }, { group: 'transform.size', target: 'slot' }] },
], {
  fields: [...scopedImageRows, ...scopedTransformRows,
    { field: 'image.nineSlice.borderDensity', kind: 'number', target: 'slot' },
    { field: 'image.offsetX', kind: 'number', target: 'slot', mixed: true }],
  korean: false,
  actionAvailable: action => ['image.openAdjustment', 'image.resetSize'].includes(action),
})
check(() => assert.deepEqual(sharedImage.items[0].items.map(item => item.key), [
  'slot/image.path',
]))
check(() => assert.equal(sharedImage.items[1].items[0].group, 'transform.size'))
const explicitActions = composeObjectEditorSections([
  { id: 'button', title: sectionTitle, items: [{ action: 'image.openAdjustment', label: sectionTitle }] },
  { id: 'preview', title: sectionTitle, items: [{ action: 'image.preview' }] },
], { fields: nativeLayoutFields, korean: false, actionAvailable: action => action.startsWith('image.') })
check(() => assert.deepEqual(explicitActions.map(section => section.id), ['preview']))
check(() => assert.equal(explicitActions[0].items[0].kind, 'image-preview'))
const [hiddenAdjustment] = composeObjectEditorSections([
  { id: 'preview', title: sectionTitle, items: [{ field: 'image.path' }, { action: 'image.openAdjustment', hidden: true }] },
], { fields: nativeLayoutFields, korean: false, actionAvailable: () => true })
check(() => assert.equal(hiddenAdjustment.items[0].kind, 'image-preview'))
check(() => assert.equal(hiddenAdjustment.items[0].detailsAction, undefined))
const [explicitHide, hiddenTransform] = composeObjectEditorSections([
  { id: 'image', title: sectionTitle, items: [{ action: 'image.preview' }] },
  { id: 'transform', title: sectionTitle, items: [
    { group: 'transform.size' }, { action: 'image.resetSize', hidden: true },
  ] },
], { fields: nativeLayoutFields.map(row => ({ ...row, disabled: false })), korean: false, actionAvailable: () => true })
check(() => assert.equal(explicitHide.items[0].kind, 'image-preview'))
check(() => assert.equal(hiddenTransform.items[0].items[0].hideSizeReset, true))

console.log(`interactive user edit UI: ${checks} focused checks passed`)
