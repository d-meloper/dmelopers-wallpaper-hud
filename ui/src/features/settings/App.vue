<script setup lang="ts">
import { Button as AButton, Input as AInput, Modal as AModal, Select as ASelect, Switch as ASwitch } from 'ant-design-vue'
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref, shallowRef, watch } from 'vue'

import type { JsonObject } from '../../bridge'
import type { PresetExportPlan, PresetExportSelection } from '../assets/presets/presetExport'
import type { PublicLibraryCommand } from './publicLibrary/publicLibraryModel'
import type { AssetDeleteCommand } from './scene/assetSettings'
import type { DetailSceneCommand, DetailScenesView } from './scene/detailScenes'
import type { ObjectLibraryCommand, ObjectLibraryResult } from './scene/objectLibrary'

import { listen, requestId, sceneRequestContext, send } from '../../bridge'
import AppAboutPage from './about/AppAboutPage.vue'
import AppUpdatePanel from './appUpdates/AppUpdatePanel.vue'
import ExploreAssets from './publicLibrary/ExploreAssets.vue'
import { providePublicThumbnails } from './publicLibrary/usePublicThumbnails'
import DetailScenesPanel from './scene/DetailScenesPanel.vue'
import ObjectLibraryPanel from './scene/ObjectLibraryPanel.vue'
import PresetApplyDialog from '../assets/presets/PresetApplyDialog.vue'
import PresetCatalogPage from '../assets/presets/PresetCatalogPage.vue'
import PresetExportDialog from '../assets/presets/PresetExportDialog.vue'
import SceneSettingsPage from './scene/SceneSettingsPage.vue'
import { displayAssetRevision, readInstalledAssets } from './scene/assetSettings'
import { detailSceneRequiresSave, readDetailScenes, sameDetailSceneContext } from './scene/detailScenes'
import { readObjectLibrary } from './scene/objectLibrary'
import { useSceneOptions } from './scene/useSceneOptions'
import DefaultSnapSlider from '../../components/default-snap-slider/index.vue'
import PreferenceSections from '../../components/preference-sections/index.vue'
import PreferenceSidebar from '../../components/PreferenceSidebar.vue'
import ProListItem from '../../components/pro-list-item/index.vue'
import ProList from '../../components/pro-list/index.vue'
import UiProvider from '../../components/UiProvider.vue'
import { useInputDraft } from '../../composables/useInputDraft'
import { useLibraryReorder } from '../assets/presets/useLibraryReorder'
import { useNativeFields } from '../../composables/useNativeFields'
import { useNativePresentation } from '../../composables/useNativePresentation'
import { usePresetFileImport } from '../assets/presets/usePresetFileImport'
import { animationFps } from '../../config/animationFps'
import { messages } from '../../locale'
import { presetCommandTarget, presetReference, usePresetApply } from '../assets/presets/usePresetApply'
import { readPublicPresetDependencies } from '../assets/presets/presetPlan'
import { presetExportPreference, presetExportSelection, readPresetExportPlan } from '../assets/presets/presetExport'
import { showPreferenceFeedback } from '@/components/preference-feedback'

type Page = 'object-library' | 'detail-scenes' | 'assets' | 'presets' | 'general' | 'about'
type PresetDialogAction = 'preset.apply' | 'preset.save' | 'preset.rename' | 'preset.delete' | 'preset.exportLocal'
interface PresetDialog {
  action: PresetDialogAction
  title: string
  text: string
  reference: ReturnType<typeof presetReference>
  trigger: HTMLElement | null
  targetName: string
  exactRevision?: boolean
  targetVersion?: string
}
interface PendingLibraryCommand {
  requestId: string
  action: string
  targetId: string
  complete?: (operation: JsonObject) => void
}
const model = shallowRef<JsonObject>({ assets: [], presets: [], settings: {}, selection: {} })
const connected = ref(false)
const presentNative = useNativePresentation()
const page = ref<Page>('object-library')
const visitedPages = reactive(new Set<Page>())
const content = ref<HTMLElement>()
const detailSceneActions = ref<HTMLElement | null>(null)
const assetOptionsOpen = ref(false)
const presetExploreOpen = ref(false)
const recommendationExplore = ref<{ group: string, complete: boolean }>()
const publishedPreviews = providePublicThumbnails(() => model.value.publicCatalog?.snapshot)
let requestedCatalog = false
watch(() => ({ page: page.value, catalog: model.value.publicCatalog }), ({ page, catalog }) => {
  if (requestedCatalog || (page !== 'assets' && page !== 'presets') || catalog?.enabled !== true) return
  requestedCatalog = true
  if (!catalog.snapshot && catalog.operation?.terminal !== false)
    send({ action: 'content.refresh', requestId: requestId() })
})
const nameInput = ref<{ focus: () => void, select: () => void }>()
const pendingLibrary = ref<PendingLibraryCommand | null>(null)
const presetDraftName = ref('')
const composingPresetName = ref(false)
const presetSaveIssues = ref<JsonObject[]>([])
const pendingTarget = computed(() => {
  const pending = pendingLibrary.value
  return pending?.action.startsWith('preset.') ? pending.targetId : ''
})
const presetWriting = computed(() => pendingLibrary.value?.action === 'preset.save')
const presetExportPlanning = computed(() => pendingLibrary.value?.action === 'preset.planExport')
const presetExporting = computed(() => pendingLibrary.value?.action === 'preset.exportLocal')
const presetExportPlan = shallowRef<PresetExportPlan | null>(null)
const selectedPresetExport = ref<PresetExportSelection>({ objectLibraryIds: [], detailSceneIds: [] })
const modal = ref<PresetDialog | null>(null)
const detailSceneModal = ref(false)
const objectLibraryModal = ref(false)
const assetModal = ref(false)
const appUpdateModal = ref(false)
const aboutModal = ref(false)
const modalError = ref('')
const scrolls = ref<Partial<Record<Page, number>>>({})
const locale = computed<keyof typeof messages>(() => {
  const selected = model.value.settings?.language || 'system'
  if (selected === 'ko-KR') return 'ko-KR'
  if (selected === 'en-US') return 'en-US'
  return model.value.settings?.resolvedLanguage === 'ko-KR' || (!model.value.settings?.resolvedLanguage && navigator.language.startsWith('ko')) ? 'ko-KR' : 'en-US'
})
const t = computed(() => messages[locale.value])
const settings = computed(() => model.value.settings || {})
const menus = computed<Array<{ id: Page, label: string, icon: string }>>(() => [
  { id: 'object-library', label: t.value.objectLibraryLabels.title, icon: 'i-solar:inbox-linear' },
  { id: 'detail-scenes', label: t.value.detailSceneLabels.title, icon: 'i-solar:menu-dots-circle-linear' },
  { id: 'assets', label: t.value.assetPageLabels.title, icon: 'i-solar:widget-plus-linear' },
  { id: 'presets', label: t.value.presets, icon: 'i-solar:layers-linear' },
  { id: 'general', label: t.value.general, icon: 'i-solar:settings-linear' },
  { id: 'about', label: t.value.about, icon: 'i-solar:info-circle-linear' },
])
const fileImport = usePresetFileImport()
const { active: importingPresets, results: importResults } = fileImport
const presetImportCompletion = ref(0)
function finishPresetImport() { ++presetImportCompletion.value }
watch(importingPresets, (active) => {
  if (active || !importResults.value.length) return
  const results = importResults.value
  const labels = t.value.presetImportStatuses
  const failed = results.filter(result => result.status === 'failed').length
  const lines = results.map((result) => {
    const detail = result.status === 'failed'
      ? presetFailure({ errorCode: result.errorCode }, 'import') : result.message
    return `${result.file} · ${labels[result.status]}${detail ? ` · ${detail}` : ''}`
  })
  const imported = results.some(result => result.status === 'imported')
  if (imported) finishPresetImport()
  const kind = failed === results.length ? 'error' : failed ? 'warning' : imported ? 'success' : 'info'
  showPreferenceFeedback(lines.join('\n'), kind, results.length > 1 ? { duration: 8 } : undefined)
})
const busy = computed(() => !connected.value || !!model.value.busy || !!pendingLibrary.value || importingPresets.value)
const environmentDisabled = computed(() => busy.value || model.value.environment?.writable === false)
const interactionDisabled = computed(() => busy.value || !!modal.value || detailSceneModal.value || objectLibraryModal.value
  || appUpdateModal.value)
const nativeScene = computed(() => model.value.scene)
const sceneIdentity = computed(() => {
  const scene = nativeScene.value
  if (scene?.sceneId && scene.epoch !== undefined) return JSON.stringify([scene.sceneId, String(scene.epoch)])
})
const nativeDetailScenes = computed(() => model.value.detailScenes)
const nativeObjectLibrary = computed(() => model.value.objectLibrary)
const nativeSceneAssets = computed(() => model.value.sceneAssets)
const installedAssets = computed(() => readInstalledAssets(model.value.assets))
const assetDeleteContext = computed(() => {
  const { sceneId, expectedGeneration } = sceneRequestContext(model.value)
  if (sceneId && expectedGeneration !== undefined && nativeScene.value?.writable !== false && model.value.writable !== false)
    return { sceneId, expectedGeneration }
})
const assetDeletionScope = computed(() => assetDeleteContext.value && JSON.stringify(assetDeleteContext.value))
const detailScenes = computed<DetailScenesView | undefined>((previous) => {
  const current = readDetailScenes({ scene: nativeScene.value, detailScenes: nativeDetailScenes.value })
  if (current) return current
  if (nativeDetailScenes.value?.ready === false && previous?.context && previous.context.sceneId === nativeScene.value?.sceneId)
    return { ...previous, canSwitch: false, canChange: false }
})
const objectLibrary = computed(() => readObjectLibrary({ objectLibrary: nativeObjectLibrary.value }))
const sceneAssetsLoading = computed(() => !Array.isArray(nativeSceneAssets.value))
const detailScenesLoading = computed(() => !connected.value || (sceneAssetsLoading.value && nativeDetailScenes.value === undefined))
const allItems = computed<(JsonObject & { id: string | number })[]>(() => model.value.presets || [])

function presetGroupId(item: JsonObject) {
  return item.imported === true ? 'imported' : item.favorite ? 'favorites' : 'user'
}

const groups = computed(() => [
  { id: 'favorites', label: t.value.favorites },
  { id: 'user', label: t.value.myPresets },
  { id: 'imported', label: t.value.importedPresets },
].map(group => ({ ...group, entries: allItems.value.filter(item => presetGroupId(item) === group.id) }))
  .filter(group => group.entries.length))
const catalogLabels = computed(() => ({
  title: t.value.presets,
  description: t.value.presetHelp,
  explore: t.value.explorePresets,
  backToPresets: t.value.backToPresets,
  importFile: t.value.installPreset,
  newPreset: t.value.saveNewPreset,
  dropping: t.value.presetDropping,
  invalidFiles: t.value.presetInvalidFiles,
  loading: t.value.connecting,
  exportFile: t.value.presetExport,
  changeThumbnail: t.value.presetChangeThumbnail,
  duplicate: t.value.presetDuplicate,
  rename: t.value.rename,
  delete: t.value.delete,
  apply: t.value.applyPreset,
  empty: t.value.emptyPresetsText,
  favorite: t.value.favorite,
  more: t.value.more,
  moveToEnd: t.value.moveToEnd,
  reorder: t.value.reorder,
  reorderHint: t.value.reorderHint,
  unfavorite: t.value.unfavorite,
  unnamed: t.value.unnamed,
  working: t.value.working,
}))
const assetNames = computed(() => Object.fromEntries((model.value.assets || [])
  .map((item: JsonObject) => [String(item.id), String(item.name || item.id)])))
const {
  sceneAssets, optionGroups, saving: sceneOptionSaving, error: sceneOptionError, retryable: sceneOptionRetryable,
  receive: receiveSceneOptions, change: changeSceneOption, retry: retrySceneOptions,
} = useSceneOptions(() => model.value)
const canSavePreset = computed(() => model.value.canSavePreset === true)
const modalIsPresetApply = computed(() => modal.value?.action === 'preset.apply')
const modalIsPresetExport = computed(() => modal.value?.action === 'preset.exportLocal')
const modalIsPresetWrite = computed(() => modal.value?.action === 'preset.save')
const presetExportTarget = computed(() => modalIsPresetExport.value
  ? allItems.value.find(item => item.id === modal.value?.reference.id) : undefined)
const presetExportStale = computed(() => !!presetExportTarget.value && (
  presetExportTarget.value.devRevision !== modal.value?.reference.devRevision
  || presetExportTarget.value.hash !== modal.value?.reference.hash))
const presetSceneChanged = computed(() => {
  const current = modal.value
  if (!current || (!modalIsPresetApply.value && !modalIsPresetWrite.value)) return false
  return current.reference.sceneId !== model.value.scene?.sceneId
    || current.reference.expectedGeneration !== model.value.scene?.generation
    || (modalIsPresetApply.value && current.reference.targetEpoch !== model.value.scene?.epoch)
})
const {
  presetPlan, presetTarget, presetPlanStale, presetApplying, presetPlanning, presetInstalling, needsPublicDependencies,
  publicApplyProgress, publicInstallCancelable,
  resetPresetPlan, requestPresetPlan, confirmPresetApply, refreshPresetPlan, installPresetAsset,
  receivePresetOperation, receivePresetAssetInstall, cancelPresetAssetInstall,
} = usePresetApply({
  model: () => model.value,
  dialog: () => modal.value,
  presets: () => allItems.value,
  busy: () => busy.value,
  sceneChanged: () => presetSceneChanged.value,
  pendingAction: () => pendingLibrary.value?.action,
  error: modalError,
  formatFailure: presetFailure,
  unavailablePlanMessage: () => t.value.presetPlanUnavailable,
  onApplied: (skipped) => {
    if (skipped > 0) showPreferenceFeedback(t.value.presetPartialDone.replace('{count}', String(skipped)), 'warning')
    else showPreferenceFeedback(t.value.presetApplied, 'success')
    dismiss()
  },
  sendCommand: sendLibraryCommand,
})
const modalSubmitting = computed(() => presetApplying.value || presetWriting.value || presetInstalling.value
  || presetExporting.value || pendingLibrary.value?.action === 'preset.delete')
const presetWriteBlocked = computed(() => modalIsPresetWrite.value && (!canSavePreset.value || presetPlanStale.value))
const presetDialogError = computed(() => {
  if (modalIsPresetWrite.value && !presetWriting.value) {
    if (presetPlanStale.value) return t.value.presetSaveStale
    if (!canSavePreset.value) return t.value.presetReadOnly
  }
  return modalError.value
})
const dialogSubmitDisabled = computed(() => busy.value || presetWriteBlocked.value)
const catalogReorder = useLibraryReorder({
  entries: allItems,
  groupId: presetGroupId,
  container: content,
  disabled: interactionDisabled,
  owner: page,
  commit: (id, beforeId) => {
    command('preset.reorder', { id, beforeId })
  },
})
const { draggedId } = catalogReorder
const nativeFields = useNativeFields((code) => {
  const errors: Readonly<Partial<Record<string, string>>> = t.value.settingsSaveErrors
  return Object.hasOwn(errors, code) ? errors[code] : undefined
})
const fpsField = useInputDraft({
  value: () => String(settings.value.fps ?? animationFps.defaultValue), disabled: environmentDisabled, ownerKey: () => 'environment:fps',
  commit: value => nativeFields.commit('fps', value.trim()),
  preview: value => nativeFields.preview('fps', value),
  cancel: () => nativeFields.cancelPreview('fps'),
})
const { draft: fpsDraft, error: fpsError, pending: fpsPending } = fpsField
const developmentLogging = computed(() => model.value.build?.channel === 'studio')
const canOpenLogs = computed(() => developmentLogging.value || model.value.supportLogsAvailable === true)
const debugLoggingField = useInputDraft({
  value: () => String(settings.value.debugLogging ?? true),
  disabled: () => !developmentLogging.value || busy.value, ownerKey: () => 'environment:debugLogging',
  commit: value => nativeFields.commit('debugLogging', value === 'true'),
})
const { draft: debugLoggingDraft, error: debugLoggingError, pending: debugLoggingPending } = debugLoggingField
const startupField = useInputDraft({
  value: () => String(settings.value.launchAtStartup === true),
  disabled: () => busy.value || settings.value.startupAvailable !== true,
  ownerKey: () => 'environment:launchAtStartup',
  commit: value => nativeFields.commit('launchAtStartup', value === 'true'),
})
const { draft: startupDraft, error: startupError, pending: startupPending } = startupField
const startupHint = computed(() => {
  if (settings.value.startupStatus === 'windowsDisabled') return t.value.startupWindowsDisabled
  if (settings.value.startupStatus === 'unknownApproval') return t.value.startupUnknown
  if (settings.value.startupStatus === 'ownershipConflict') return t.value.startupConflict
  if (connected.value && settings.value.startupAvailable === false) return t.value.startupUnavailable
  return ''
})
const appearanceField = useInputDraft({
  value: () => String(settings.value.appearance || 'system'), disabled: environmentDisabled, ownerKey: () => 'environment:appearance',
  commit: value => nativeFields.commit('appearance', value),
})
const { draft: appearanceDraft, error: appearanceError, pending: appearancePending } = appearanceField
const languageField = useInputDraft({
  value: () => String(settings.value.language || 'system'), disabled: environmentDisabled, ownerKey: () => 'environment:language',
  commit: value => nativeFields.commit('language', value),
})
const { draft: languageDraft, error: languageError, pending: languagePending } = languageField
const savedFullscreenPlayback = computed(() => String(settings.value.fullscreenPlayback || 'pause'))
const fullscreenPlaybackField = useInputDraft({
  value: savedFullscreenPlayback,
  disabled: environmentDisabled, ownerKey: () => 'environment:fullscreenPlayback',
  commit: value => nativeFields.commit('fullscreenPlayback', value),
})
const { error: fullscreenPlaybackError, pending: fullscreenPlaybackPending } = fullscreenPlaybackField
const displayedFullscreenPlayback = computed(() => fullscreenPlaybackPending.value ? fullscreenPlaybackField.draft.value : savedFullscreenPlayback.value)
for (const error of [fpsError, debugLoggingError, startupError, appearanceError, languageError, fullscreenPlaybackError]) {
  watch(error, message => showPreferenceFeedback(message, 'error'), { flush: 'sync' })
}
const modalIsRename = computed(() => modal.value?.action === 'preset.rename')
const renameField = useInputDraft({
  value: () => String(renameTarget(model.value)?.name || ''), disabled: busy,
  ownerKey: () => modalIsRename.value ? `${modal.value?.action}:${modal.value?.reference.id}` : undefined,
  commit: async (name) => {
    const current = modal.value
    if (!current || !modalIsRename.value) return { error: t.value.error }
    const properties = { ...current.reference, name: name.trim() }
    const id = requestId()
    const outcome = nativeFields.track(id, snapshot => String((snapshot.presets || []).find((item: JsonObject) => String(item.id) === String(properties.id))?.name || ''))
    sendLibraryCommand('preset.rename', properties, id)
    const result = await outcome
    // Closing the dialog releases its draft while the submitted rename still owns its result.
    if (result.error) showPreferenceFeedback(result.error, 'error')
    return result
  },
})
const { draft: renameDraft, pending: renamePending } = renameField
function renameTarget(snapshot: JsonObject) {
  if (!modalIsRename.value) return undefined
  return (snapshot.presets || []).find((item: JsonObject) => item.id === modal.value?.reference.id)
}
function setModalName(value: string) {
  if (!renamePending.value) renameField.set(value)
}
function handleRenameKeydown(event: KeyboardEvent) {
  if (!renamePending.value) renameField.inputProps.onKeydown(event)
}

function fieldEscape(event: Event, field: ReturnType<typeof useInputDraft>) {
  if (field === fpsField && fpsPending.value) return
  if (event instanceof KeyboardEvent && event.key === 'Escape') field.inputProps.onKeydown(event)
}
function cancelUncommittedFpsPreview() {
  if (fpsField.previewing.value && !fpsPending.value) fpsField.cancel()
}

function sendLibraryCommand(action: string, properties: JsonObject, id = requestId(), complete?: PendingLibraryCommand['complete']) {
  pendingLibrary.value = { requestId: id, action, targetId: String(properties.id || ''), complete }
  send({ action, ...properties, requestId: id })
}

function submitAssetDelete(command: AssetDeleteCommand): Promise<JsonObject> {
  const context = assetDeleteContext.value
  if (page.value !== 'assets' || !assetModal.value || busy.value || !context)
    return Promise.resolve({ hresult: -1, message: t.value.assetPageLabels.deleteFailed })
  const { action, ...properties } = command
  return new Promise(resolve => sendLibraryCommand(action, { ...context, ...properties }, requestId(), resolve))
}

function submitPublicUpdate(command: PublicLibraryCommand): Promise<JsonObject> {
  if (page.value !== 'assets' || busy.value || !assetModal.value || model.value.publicCatalog?.enabled !== true)
    return Promise.resolve({ hresult: -1, errorCode: 'REQUEST_BUSY' })
  const { action, ...properties } = command
  return new Promise(resolve => sendLibraryCommand(action, properties, requestId(), resolve))
}

function submitDetailScene(command: DetailSceneCommand): Promise<{ error?: string }> {
  const { action, ...properties } = command
  const view = detailScenes.value
  if (!view || !sameDetailSceneContext(view.context, command))
    return Promise.resolve({ error: t.value.detailSceneLabels.changed })
  const switches = action === 'detailScene.open' || action === 'detailScene.close'
  if (busy.value || modal.value || !(switches ? view.canSwitch : view.canChange))
    return Promise.resolve({ error: t.value.detailSceneLabels.failed })
  return new Promise(resolve => sendLibraryCommand(action, properties, requestId(), operation => {
    if (Number(operation.hresult ?? -1) >= 0 && (!detailSceneRequiresSave(action) || operation.durable === true)) {
      resolve({})
      return
    }
    const message = String(operation.message || t.value.detailSceneLabels.failed).replace(/\s+/g, ' ').trim()
    const code = typeof operation.errorCode === 'string' ? `[${operation.errorCode}]` : ''
    resolve({ error: code && !message.includes(code) ? `${message} ${code}` : message })
  }))
}

function submitObjectLibrary(command: ObjectLibraryCommand): Promise<ObjectLibraryResult> {
  const labels = t.value.objectLibraryLabels
  const view = objectLibrary.value
  const { action, ...properties } = command
  const adding = action === 'objectLibrary.add'
  const fallback = adding ? labels.addFailed : labels.failed
  if (busy.value || modal.value || detailSceneModal.value || !view || !(adding ? view.canAdd : view.canManage))
    return Promise.resolve({ error: fallback })
  if (command.action === 'objectLibrary.save' && command.token !== view.savePrompt?.token)
    return Promise.resolve({ error: labels.changed })
  if (command.action === 'objectLibrary.add' && !view.rows.some(item => item.id === command.id && !item.addDisabledReason))
    return Promise.resolve({ error: labels.changed })

  const scene = model.value.scene
  if (adding && (!scene?.sceneId || scene.epoch === undefined || scene.generation === undefined))
    return Promise.resolve({ error: labels.changed })
  const context = adding ? {
    sceneId: scene.sceneId,
    targetEpoch: scene.epoch,
    expectedGeneration: scene.generation,
    expectedDetailRevision: detailScenes.value?.context?.expectedDetailRevision,
  } : {}

  return new Promise(resolve => sendLibraryCommand(action, { ...properties, ...context }, requestId(), operation => {
    const message = typeof operation.message === 'string' ? operation.message.trim() : ''
    if (Number(operation.hresult ?? -1) < 0 || (!adding && operation.durable !== true)) {
      resolve({ error: message || fallback })
      return
    }
    const diagnostics: JsonObject[] = Array.isArray(operation.diagnostics) ? operation.diagnostics : []
    const warnings = diagnostics.filter(entry => entry?.kind === 'safe-skip' || entry?.warningCode
      || entry?.severity === 'warning' || (entry?.kind === 'object-library-placement' && entry.hasWarning === true))
    const notice = [...new Set([message, ...warnings.map(entry =>
      typeof entry.message === 'string' ? entry.message.trim() : '')].filter(Boolean))].join(' ')
    resolve({ notice, warning: warnings.length > 0 })
  }))
}

function cancelObjectLibrarySave(token: string) {
  send({ action: 'objectLibrary.cancelSave', token })
}

function command(action: string, properties: JsonObject = {}) {
  if (busy.value) return
  sendLibraryCommand(action, { ...sceneRequestContext(model.value), ...properties })
}
function presetPreviewKey(item: JsonObject) {
  if (item.customThumbnail) return undefined
  const revision = item.revisions?.find((row: JsonObject) => row.devRevision === item.devRevision)
  return publishedPreviews.packageKey('preset', String(item.id), revision?.contentContract?.origin ?? item.contentContract?.origin)
}
function thumbnail(item: JsonObject) {
  return item.customThumbnail || publishedPreviews.image(presetPreviewKey(item)) || item.thumbnail || item.previewDataUri
    || item.revisions?.at(-1)?.thumbnail || ''
}
function openApply(item: JsonObject) {
  if (interactionDisabled.value || draggedId.value) return
  const dialog = ask('preset.apply', t.value.applyTitle, '', item)
  if (!dialog) return
  const published = item.revisions?.find((version: JsonObject) => version.devRevision === item.devRevision && version.hash === item.hash)
  if (published?.publicationVerified === true && typeof published.publication?.packageVersion === 'string') {
    dialog.exactRevision = true
    dialog.targetVersion = displayAssetRevision(published.devRevision)
  }
  requestPresetPlan(dialog)
}
function toggleFavorite(item: JsonObject) {
  if (interactionDisabled.value) return
  command('preset.favorite', { id: item.id, value: !item.favorite })
}
function entryMenu(key: string | number, item: JsonObject) {
  if (interactionDisabled.value) return
  if (key === 'export' && ask('preset.exportLocal', t.value.presetExport, '', item)) refreshPresetExport()
  if (key === 'duplicate') command('preset.duplicate', { id: item.id, devRevision: item.devRevision })
  if (key === 'rename') ask('preset.rename', t.value.rename, '', item)
  if (key === 'thumbnail') sendLibraryCommand('preset.changeThumbnail', { id: item.id, devRevision: item.devRevision, hash: item.hash })
  if (key === 'delete') ask('preset.delete', t.value.deletePreset, t.value.deletePresetText, item)
}
function ask(action: PresetDialogAction, title: string, text = '', target?: JsonObject) {
  if (interactionDisabled.value) return
  modal.value = {
    action, title, text, reference: presetReference(model.value, target),
    trigger: document.activeElement as HTMLElement | null,
    targetName: String(target?.name || ''),
  }
  if (action === 'preset.rename') renameField.cancel()
  modalError.value = ''
  resetPresetPlan()
  presetDraftName.value = ''
  composingPresetName.value = false
  presetSaveIssues.value = []
  if (action === 'preset.rename' || action === 'preset.save') void focusName()
  return modal.value
}
function refreshPresetExport() {
  const dialog = modal.value
  const target = presetExportTarget.value
  if (dialog?.action !== 'preset.exportLocal' || !target || busy.value) return
  dialog.reference = presetReference(model.value, target)
  dialog.targetName = String(target.name || '')
  presetExportPlan.value = null
  modalError.value = ''
  const { id, devRevision } = dialog.reference
  sendLibraryCommand('preset.planExport', { id, devRevision }, requestId(), (operation) => {
    if (modal.value !== dialog) return
    const plan = readPresetExportPlan(operation)
    if (!plan) {
      modalError.value = Number(operation.hresult ?? -1) < 0 ? presetFailure(operation) : t.value.presetPlanUnavailable
      return
    }
    selectedPresetExport.value = presetExportSelection(plan, String(id), model.value.navigation?.presetExportSelections)
    presetExportPlan.value = plan
  })
}
function confirmPresetExport() {
  const plan = presetExportPlan.value
  const target = presetExportTarget.value
  if (!plan || !target || presetExportStale.value || busy.value) return
  modalError.value = ''
  sendLibraryCommand('preset.exportLocal', { id: target.id, devRevision: target.devRevision, hash: plan.hash, ...selectedPresetExport.value })
}
async function focusName() {
  await nextTick()
  if (!modalIsRename.value && !modalIsPresetWrite.value) return
  nameInput.value?.focus()
  nameInput.value?.select()
}
function dismiss() {
  if (!modal.value || modalSubmitting.value) return
  const { trigger, reference } = modal.value
  const targetId = String(reference.id || '')
  resetPresetPlan()
  presetExportPlan.value = null
  presetDraftName.value = ''
  presetSaveIssues.value = []
  modal.value = null
  nextTick(() => {
    if (modal.value) return
    if (trigger?.isConnected) trigger.focus()
    else Array.from(content.value?.querySelectorAll<HTMLElement>('[data-library-id]') || [])
      .find(card => card.dataset.libraryId === targetId)
      ?.querySelector<HTMLButtonElement>('.preset-select')
      ?.focus()
  })
}
function submit() {
  const current = modal.value
  if (!current || dialogSubmitDisabled.value) return
  if (current.action === 'preset.save') {
    const name = presetDraftName.value.trim()
    if (!name) {
      modalError.value = t.value.required
      nameInput.value?.focus()
      return
    }
    modalError.value = ''
    presetSaveIssues.value = []
    sendLibraryCommand('preset.save', { ...presetCommandTarget(current), name })
  } else if (current.action === 'preset.delete') {
    sendLibraryCommand('preset.delete', presetCommandTarget(current))
  }
}
function presetFailure(operation: JsonObject, kind?: 'import' | 'dependency') {
  const code = typeof operation.errorCode === 'string' && /^[A-Z][A-Z0-9_]{0,127}$/.test(operation.errorCode)
    ? operation.errorCode : 'UNKNOWN_ERROR'
  const labels = t.value
  const specificErrors = kind === 'import' ? labels.presetImportErrors
    : kind === 'dependency' ? labels.presetDependencyInstallErrors : undefined
  const translated = (errors?: Readonly<Partial<Record<string, string>>>) =>
    errors && Object.hasOwn(errors, code) ? errors[code] : undefined
  const fallback = kind === 'import' ? labels.presetImportFailed
    : kind === 'dependency' ? labels.presetDependencyInstallFailed : labels.error
  const message = translated(specificErrors) ?? translated(labels.presetErrors) ?? fallback
  const diagnosticVersion = code === 'PRESET_PUBLIC_DEPENDENCY_MISSING' && Array.isArray(operation.diagnostics)
    ? readPublicPresetDependencies(operation.diagnostics)
      .map(row => `${row.packageId} ${displayAssetRevision(row.devRevision)}`).join(', ')
    : ''
  const detail = diagnosticVersion ? `${message} (${diagnosticVersion})` : message
  return `${detail} [${code}]`
}
function receivePresetWrite(operation: JsonObject) {
  if (!modalIsPresetWrite.value) return
  if (Number(operation.hresult ?? -1) < 0 || operation.durable !== true) {
    showPreferenceFeedback(presetFailure(operation), 'error')
    const diagnostics: JsonObject[] = Array.isArray(operation.diagnostics) ? operation.diagnostics : []
    presetSaveIssues.value = diagnostics.filter(entry => entry?.kind === 'preset-save-unverified-origin'
      && (typeof entry.objectId === 'number' || typeof entry.objectId === 'string'))
    return
  }
  showPreferenceFeedback(t.value.presetSaved, 'success')
  dismiss()
}
function handlePresetNameKeydown(event: KeyboardEvent) {
  if (event.key !== 'Enter' && event.key !== 'Escape') return
  if (composingPresetName.value || event.isComposing || event.keyCode === 229) {
    event.stopPropagation()
    return
  }
  if (event.key !== 'Enter' || event.repeat) return
  event.preventDefault()
  submit()
}
function edit(field: string, value: unknown) {
  const input = field === 'debugLogging' ? debugLoggingField
    : field === 'launchAtStartup' ? startupField
      : field === 'appearance' ? appearanceField : field === 'language' ? languageField : fpsField
  input.set(String(value))
  input.commit()
}
function navigate(next: Page) {
  if (page.value === next) return
  if (page.value === 'general') cancelUncommittedFpsPreview()
  clearTimeout(scrollTimer)
  if (content.value && !libraryDetailOpen()) {
    scrolls.value[page.value] = content.value.scrollTop
  }
  page.value = next
  if (next !== 'presets') recommendationExplore.value = undefined
  nextTick(() => {
    if (page.value !== next) return
    if (content.value) content.value.scrollTop = scrolls.value[next] || 0
    saveNavigation(true)
  })
}

function setAssetOptionsOpen(open: boolean) {
  if (open) saveNavigation(true)
  assetOptionsOpen.value = open
}

function setPresetExploreOpen(open: boolean) {
  if (open) saveNavigation(true)
  else recommendationExplore.value = undefined
  presetExploreOpen.value = open
}

function libraryDetailOpen() {
  return page.value === 'assets' ? assetOptionsOpen.value : page.value === 'presets' && presetExploreOpen.value
}

function navigateFromSidebar(next: string) {
  if (modal.value || detailSceneModal.value || objectLibraryModal.value || assetModal.value || appUpdateModal.value || aboutModal.value) return
  const target = menus.value.find(item => item.id === next)
  if (target) navigate(target.id)
}
let scrollTimer: ReturnType<typeof setTimeout> | undefined
let lastNavigation: { page: Page, offset: number | undefined } | undefined
function saveNavigation(skipUnchanged = false, exportPreference?: ReturnType<typeof presetExportPreference>) {
  if (!connected.value) return
  const currentPage = page.value
  const offset = libraryDetailOpen() ? scrolls.value[currentPage]
    : content.value?.scrollTop ?? scrolls.value[currentPage]
  if (skipUnchanged && lastNavigation?.page === currentPage && lastNavigation.offset === offset) return
  if (offset !== undefined) scrolls.value[currentPage] = offset
  send({ action: 'ui.navigation', value: { page: currentPage, scroll: scrolls.value }, presetExportSelection: exportPreference })
  lastNavigation = { page: currentPage, offset }
}
function scrollChanged() {
  clearTimeout(scrollTimer)
  scrollTimer = setTimeout(() => saveNavigation(true), 180)
}
let stop: (() => void) | undefined
onMounted(() => {
  stop = listen((value) => {
    const first = !connected.value
    model.value = value
    connected.value = true
    nativeFields.receive(value)
    receiveSceneOptions(value)
    const operation = value.operation
    fileImport.receiveOperation(operation)
    const pendingCommand = pendingLibrary.value
    if (pendingCommand && operation?.requestId === pendingCommand.requestId && operation.terminal) {
      pendingLibrary.value = null
      if (pendingCommand.complete) {
        pendingCommand.complete(operation)
      } else if (pendingCommand.action === 'preset.planApply' || pendingCommand.action === 'preset.apply') {
        receivePresetOperation(pendingCommand.action, operation)
      } else if (pendingCommand.action === 'preset.save') {
        receivePresetWrite(operation)
      } else if (pendingCommand.action === 'asset.importLocal' && modal.value?.action === 'preset.apply') {
        receivePresetAssetInstall(modal.value, operation)
      } else if (pendingCommand.action === 'preset.delete' && modal.value?.action === 'preset.delete') {
        if (Number(operation.hresult ?? -1) >= 0 && operation.durable === true) {
          showPreferenceFeedback(t.value.presetDeleted, 'success')
          dismiss()
        } else if (operation.status !== 'canceled') showPreferenceFeedback(presetFailure(operation), 'error')
      } else if (operation.status !== 'canceled') {
        if (Number(operation.hresult ?? -1) < 0) {
          const reason = String(operation.message || t.value.error).replace(/\s+/g, ' ').trim()
          const code = String(operation.errorCode || 'OPERATION_FAILED')
          const error = reason.includes(`[${code}]`) ? reason : `${reason} [${code}]`
          if (modalIsPresetExport.value && pendingCommand.action === 'preset.exportLocal') {
            modalError.value = code === 'PRESET_EXPORT_RESOURCE_UNAVAILABLE' || code === 'PRESET_OBJECT_LIBRARY_UNAVAILABLE'
              ? presetFailure(operation) : error
            if (operation.status === 'stale') presetExportPlan.value = null
          } else if (pendingCommand.action === 'preset.changeThumbnail') showPreferenceFeedback(presetFailure(operation), 'error')
          else if (pendingCommand.action !== 'preset.rename') showPreferenceFeedback(error, 'error')
        } else {
          if (modalIsPresetExport.value && pendingCommand.action === 'preset.exportLocal' && operation.durable === true && presetExportPlan.value) {
            saveNavigation(false, presetExportPreference(presetExportPlan.value, selectedPresetExport.value, pendingCommand.targetId))
            dismiss()
          }
          const warnings = operation.durable && Array.isArray(operation.diagnostics)
            ? operation.diagnostics.filter((entry: JsonObject) => entry?.kind === 'safe-skip') : []
          const lossyThumbnail = operation.durable === true && pendingCommand.action === 'preset.changeThumbnail'
            && Array.isArray(operation.diagnostics)
            && operation.diagnostics.some((entry: JsonObject) => entry?.kind === 'preset-thumbnail' && entry.lossy === true)
          if (lossyThumbnail) showPreferenceFeedback(t.value.presetThumbnailLossy, 'warning')
          else if (operation.durable === true && pendingCommand.action === 'preset.changeThumbnail')
            showPreferenceFeedback(t.value.presetThumbnailChanged, 'success')
          else if (warnings.length) showPreferenceFeedback(warnings.map((entry: JsonObject) => {
            if (pendingCommand.action === 'preset.exportLocal' && entry.warningCode === 'PRESET_EXPORT_CATALOG_NAME_INVALID') {
              const name = typeof entry.name === 'string' && entry.name ? ` · ${entry.name}` : ''
              return `${t.value.presetExportCatalogNameInvalid}${name} [${entry.warningCode}]`
            }
            const reason = String(entry.message || t.value.error).replace(/\s+/g, ' ').trim()
            return entry.warningCode ? `${reason} [${entry.warningCode}]` : reason
          }).join('\n'), 'warning')
          else showPreferenceFeedback(String(operation.message || (operation.durable ? value.message : '') || ''), 'success')
        }
      }
    }
    if (first) {
      const storedPage = value.navigation?.page === 'scene' ? 'object-library' : value.navigation?.page
      page.value = menus.value.find(item => item.id === storedPage)?.id ?? 'object-library'
      const storedScrolls = value.navigation?.scroll
      let discardedScrolls = false
      if (storedScrolls && typeof storedScrolls === 'object') {
        for (const { id } of menus.value) {
          const offset = storedScrolls[id] ?? (id === 'object-library' ? storedScrolls.scene : undefined)
          if (typeof offset === 'number' && Number.isFinite(offset)) scrolls.value[id] = offset
        }
        discardedScrolls = Object.keys(storedScrolls).some(id => !Object.hasOwn(scrolls.value, id))
      }
      nextTick(() => {
        if (content.value) content.value.scrollTop = scrolls.value[page.value] || 0
        if (discardedScrolls || page.value === 'object-library' || page.value === 'detail-scenes' || page.value === 'assets') saveNavigation(true)
      })
    }
    presentNative(value)
  }, fileImport.receiveOperation)
  send({ action: 'ui.ready' })
})
onBeforeUnmount(() => {
  fileImport.dispose()
  pendingLibrary.value?.complete?.({ hresult: -1 })
  saveNavigation()
  stop?.()
  clearTimeout(scrollTimer)
})
// Ant's destroy-on-close input can mount after the open state's nextTick.
watch(nameInput, (input) => {
  if (input) void focusName()
}, { flush: 'post' })
watch(content, (element) => {
  if (element) element.scrollTop = scrolls.value[page.value] || 0
}, { flush: 'post' })
watch([page, connected], ([activePage, ready]) => {
  if (ready) visitedPages.add(activePage)
})
let revealedRecommended = ''
watch([() => model.value.publicCatalog?.operation, connected], ([operation, ready]) => {
  if (!ready || operation?.recommended !== true) return
  const group = operation.recommendationGroup || operation.requestId
  if (typeof group !== 'string' || !group) return
  if (group === revealedRecommended) {
    if (recommendationExplore.value?.group === group && operation.terminal === true
      && operation.action === 'preset.apply' && operation.status === 'completed' && operation.durable === true) {
      recommendationExplore.value = { group, complete: true }
    }
    return
  }
  if (operation.terminal === true && (operation.status === 'completed' || operation.status === 'canceled')) return
  revealedRecommended = group
  navigate('presets')
  recommendationExplore.value = { group, complete: false }
}, { immediate: true })
let announcedPresetOperation = ''
watch(() => model.value.publicCatalog?.operation, (operation) => {
  const id = operation?.presetOperationId
  if (operation?.terminal === false && operation.presetDependency === true
    && typeof id === 'string' && id && id !== announcedPresetOperation) {
    announcedPresetOperation = id
    showPreferenceFeedback(t.value.requiredAssetsDownloading, 'info')
  }
}, { immediate: true })
watch([() => objectLibrary.value?.savePrompt?.token, modal, detailSceneModal, assetModal, appUpdateModal, aboutModal],
  ([token, presetDialog, detailDialog, assetDialog, updateDialog, aboutDialog]) => {
    if (token && !presetDialog && !detailDialog && !assetDialog && !updateDialog && !aboutDialog) navigate('object-library')
})
watch(() => !!modal.value || detailSceneModal.value || objectLibraryModal.value || assetModal.value || appUpdateModal.value || aboutModal.value || !!draggedId.value,
  value => send({ action: 'ui.busy', value }))
watch(locale, (value) => {
  document.documentElement.lang = value
  document.title = messages[value].title
}, { immediate: true })
</script>

<template>
  <UiProvider :settings="{ ...settings, resolvedLanguage: locale }">
    <div
      :aria-busy="!connected"
      class="app"
    >
      <PreferenceSidebar
        :current="page"
        :items="menus"
        :label="t.generalTitle"
        @change="navigateFromSidebar"
      />
      <main
        ref="content"
        class="main"
        @scroll="scrollChanged"
      >
        <p v-if="typeof model.error === 'string' && model.error.trim()" class="settings-model-error preference-status-line error-text" role="alert">
          {{ model.error }}
        </p>
        <section v-if="page === 'object-library' || visitedPages.has('object-library')"
          v-show="page === 'object-library'" aria-labelledby="object-library-title">
          <h1 id="object-library-title" class="preference-page-title">{{ t.objectLibraryLabels.title }}</h1>
          <ObjectLibraryPanel :view="objectLibrary" :labels="t.objectLibraryLabels"
            :loading="!connected || (!objectLibrary && (sceneAssetsLoading || model.busy === true))"
            :disabled="page !== 'object-library' || busy || !!modal || detailSceneModal" :submit="submitObjectLibrary"
            @modal="objectLibraryModal = $event" @cancel-save="cancelObjectLibrarySave" />
        </section>
        <section v-if="page === 'detail-scenes' || visitedPages.has('detail-scenes')"
          v-show="page === 'detail-scenes'" aria-labelledby="detail-scenes-title">
          <header class="settings-list-header">
            <h1 id="detail-scenes-title" class="preference-page-title">{{ t.detailSceneLabels.title }}</h1>
            <div ref="detailSceneActions" />
          </header>
          <DetailScenesPanel :view="detailScenes" :labels="t.detailSceneLabels" :locale="locale"
            :actions-target="detailSceneActions" :active="page === 'detail-scenes'" :loading="detailScenesLoading"
            :disabled="page !== 'detail-scenes' || busy || !!modal || objectLibraryModal" :submit="submitDetailScene"
            @modal="detailSceneModal = $event" />
        </section>
        <SceneSettingsPage
          v-if="page === 'assets' || visitedPages.has('assets')"
          v-show="page === 'assets'"
          :locale="locale"
          :labels="t.assetPageLabels"
          :assets="sceneAssets"
          :installed-assets="installedAssets"
          :option-groups="optionGroups"
          :active="page === 'assets'"
          :scene-identity="sceneIdentity"
          :deletion-scope="assetDeletionScope"
          :submit-asset-delete="submitAssetDelete"
          :scroll-container="content"
          :loading="!connected || (model.busy === true && !model.userEdit)"
          :assets-loading="sceneAssetsLoading"
          :disabled="page !== 'assets' || interactionDisabled"
          :saving="sceneOptionSaving"
          :error="sceneOptionError"
          :retryable="sceneOptionRetryable"
          @change="changeSceneOption"
          @retry="retrySceneOptions"
          @options-open="setAssetOptionsOpen"
          @modal="assetModal = $event"
        >
          <template #explore="{ active }">
            <ExploreAssets :active="active" :connected="connected" :busy="busy" :model="model" :locale="locale"
              :submit="submitPublicUpdate" @modal="assetModal = $event" />
          </template>
        </SceneSettingsPage>
        <PresetCatalogPage
          v-if="page === 'presets'"
          :groups="groups"
          :connected="connected"
          :busy="busy"
          :importing="importingPresets"
          :import-completion="presetImportCompletion"
          :recommendation-explore="recommendationExplore"
          :disabled="interactionDisabled"
          :can-save="canSavePreset"
          :scroll-container="content"
          :save-disabled-reason="t.presetReadOnly"
          :pending-id="pendingTarget || undefined"
          :thumbnail="thumbnail"
          :preview-key="presetPreviewKey"
          :labels="catalogLabels"
          :reorder="catalogReorder"
          @create="ask('preset.save', t.saveNewPreset, t.presetSaveText)"
          @apply="openApply"
          @favorite="toggleFavorite"
          @menu-select="entryMenu"
          @import="fileImport.importFiles"
          @explore-open="setPresetExploreOpen"
        >
          <template #explore="{ active }">
            <ExploreAssets kind="preset" :active="active" :connected="connected" :busy="busy" :model="model" :locale="locale"
              :submit="submitPublicUpdate" @preset-imported="finishPresetImport" />
          </template>
        </PresetCatalogPage>
        <section
          v-else-if="page === 'general'"
          :aria-label="t.generalTitle"
        >
          <PreferenceSections>
            <ProList :title="t.programPreferences">
              <ProListItem :description="t.launchAtStartupText" :title="t.launchAtStartup">
                <div class="settings-control">
                  <p v-if="startupHint" id="startup-status" class="startup-status" role="status">{{ startupHint }}</p>
                  <span
                    class="inline-flex"
                    :aria-label="settings.startupAvailable !== true && startupHint ? `${t.launchAtStartup}: ${startupHint}` : undefined"
                    :tabindex="settings.startupAvailable !== true && startupHint ? 0 : undefined"
                  >
                    <ASwitch
                      :aria-label="t.launchAtStartup"
                      :checked="startupPending ? startupDraft === 'true' : settings.launchAtStartup === true"
                      :aria-busy="startupPending"
                      :aria-describedby="startupHint ? 'startup-status' : undefined"
                      :disabled="busy || startupPending || settings.startupAvailable !== true"
                      :loading="startupPending"
                      @keydown="fieldEscape($event, startupField)"
                      @change="edit('launchAtStartup', $event)"
                    />
                  </span>
                </div>
              </ProListItem>
              <ProListItem :title="t.theme">
                <div class="settings-control">
                  <ASelect
                    id="appearance"
                    :aria-label="t.theme"
                    :disabled="environmentDisabled"
                    :dropdown-match-select-width="false"
                    :options="[{ value: 'system', label: t.system }, { value: 'light', label: t.light }, { value: 'dark', label: t.dark }]"
                    :value="appearancePending ? appearanceDraft : (settings.appearance || 'system')"
                    :aria-busy="appearancePending"
                    @keydown="fieldEscape($event, appearanceField)"
                    @change="edit('appearance', $event)"
                  />
                </div>
              </ProListItem>
              <ProListItem :title="t.language">
                <div class="settings-control">
                  <ASelect
                    id="language"
                    :aria-label="t.language"
                    :disabled="environmentDisabled"
                    :dropdown-match-select-width="false"
                    :options="[{ value: 'system', label: t.system }, { value: 'ko-KR', label: '한국어' }, { value: 'en-US', label: 'English' }]"
                    :value="languagePending ? languageDraft : (settings.language || 'system')"
                    :aria-busy="languagePending"
                    @keydown="fieldEscape($event, languageField)"
                    @change="edit('language', $event)"
                  />
                </div>
              </ProListItem>
            </ProList>
            <ProList :title="t.performance">
              <ProListItem :title="t.fullscreenPlayback" :description="t.fullscreenPlaybackText">
                <div class="settings-control">
                  <ASelect
                    id="fullscreen-playback"
                    :aria-label="t.fullscreenPlayback"
                    :aria-busy="fullscreenPlaybackPending"
                    :disabled="environmentDisabled || fullscreenPlaybackPending"
                    :dropdown-match-select-width="false"
                    :options="[
                      { value: 'continue', label: t.fullscreenPlaybackContinue },
                      { value: 'pause', label: t.fullscreenPlaybackPause },
                      { value: 'stop', label: t.fullscreenPlaybackStop },
                    ]"
                    :value="displayedFullscreenPlayback"
                    @keydown="fieldEscape($event, fullscreenPlaybackField)"
                    @change="value => { fullscreenPlaybackField.set(String(value)); fullscreenPlaybackField.commit() }"
                  />
                </div>
              </ProListItem>
              <ProListItem :description="t.fpsText" :title="t.fps" vertical>
                <div @keydown.esc="fieldEscape($event, fpsField)">
                  <DefaultSnapSlider
                    id="fps"
                    exclusive-pointer
                    class="m-[0]!"
                    :aria-label="t.fps"
                    :aria-label-for-handle="t.fps"
                    :aria-busy="fpsPending"
                    :default-value="animationFps.defaultValue"
                    :disabled="environmentDisabled"
                    :input-locked="fpsPending"
                    :max="animationFps.max"
                    :min="animationFps.min"
                    :step="1"
                    :value="Number(fpsDraft)"
                    display-mode="raw"
                    @preview="fpsField.set(String($event))"
                    @after-change="fpsField.commit()"
                    @gesture-end="cancelUncommittedFpsPreview"
                    @cancel="fpsField.cancel()"
                  />
                </div>
              </ProListItem>
            </ProList>
            <ProList v-if="developmentLogging" :title="t.diagnostics">
              <ProListItem :description="t.debugLoggingText" :title="t.debugLogging">
                <div class="settings-control">
                  <ASwitch
                    :aria-label="t.debugLogging"
                    :checked="debugLoggingDraft === 'true'"
                    :aria-busy="debugLoggingPending"
                    :disabled="busy || debugLoggingPending"
                    :loading="debugLoggingPending"
                    @keydown="fieldEscape($event, debugLoggingField)"
                    @change="edit('debugLogging', $event)"
                  />
                </div>
              </ProListItem>
            </ProList>
          </PreferenceSections>
        </section>
        <AppAboutPage v-if="page === 'about' || visitedPages.has('about')" v-show="page === 'about'"
          :build="model.build" :operation="model.operation"
          :can-open-logs="canOpenLogs"
          :locale="locale" :disabled="!connected || !!modal" @modal="aboutModal = $event">
          <template v-if="model.appUpdate" #updates>
            <AppUpdatePanel :model="model.appUpdate" :reply="model.operation"
              :locale="locale" :busy="busy" @modal="appUpdateModal = $event" />
          </template>
        </AppAboutPage>
      </main>

      <PresetApplyDialog
        :open="modalIsPresetApply"
        :target-name="modal?.targetName || ''"
        :target-version="modal?.targetVersion"
        :locale="locale"
        :plan="presetPlan"
        :stale="presetPlanStale"
        :target-available="!!presetTarget"
        :error="modalError"
        :busy="busy"
        :planning="presetPlanning"
        :applying="presetApplying"
        :installing="presetInstalling"
        :asset-names="assetNames"
        :needs-public-dependencies="needsPublicDependencies"
        :public-apply-progress="publicApplyProgress"
        :public-install-cancelable="publicInstallCancelable"
        @close="dismiss"
        @confirm="confirmPresetApply"
        @refresh="refreshPresetPlan"
        @install="installPresetAsset"
        @cancel-install="cancelPresetAssetInstall"
      />
      <PresetExportDialog
        v-model:selection="selectedPresetExport"
        :open="modalIsPresetExport"
        :target-name="modal?.targetName || ''"
        :target-available="!!presetExportTarget"
        :locale="locale"
        :plan="presetExportPlan"
        :stale="presetExportStale"
        :busy="busy"
        :planning="presetExportPlanning"
        :exporting="presetExporting"
        :error="modalError"
        @close="dismiss"
        @confirm="confirmPresetExport"
        @refresh="refreshPresetExport"
      />
      <AModal
        centered
        class="hud-dialog"
        :closable="!modalSubmitting"
        :get-container="false"
        :mask-closable="false"
        :keyboard="!modalIsRename && !modalSubmitting"
        :open="!!modal && !modalIsPresetApply && !modalIsPresetExport"
        :title="modal?.title"
        @cancel="dismiss"
      >
        <template #closeIcon>
          <span aria-hidden="true" class="ui-icon i-lucide:x" />
        </template>
        <template v-if="modal && !modalIsPresetApply && !modalIsPresetExport">
          <p v-if="modal.text" class="dialog-description">{{ modal.text }}</p>
          <p v-if="modal.action === 'preset.delete'" class="dialog-target">{{ modal.targetName }}</p>
          <template v-if="modalIsPresetWrite">
            <label class="field-label" for="dialog-preset-name">{{ t.presetName }}</label>
            <AInput
              id="dialog-preset-name"
              ref="nameInput"
              v-model:value="presetDraftName"
              :aria-describedby="presetDialogError ? 'preset-write-error' : undefined"
              :disabled="busy || presetWriteBlocked"
              autocomplete="off"
              :maxlength="160"
              @compositionstart="composingPresetName = true"
              @compositionend="composingPresetName = false"
              @keydown="handlePresetNameKeydown"
            />
            <ul v-if="presetSaveIssues.length && !presetPlanStale" class="preset-save-issues">
              <li v-for="issue in presetSaveIssues" :key="String(issue.objectId)">
                <strong>{{ issue.name || t.unnamed }} · ID {{ issue.objectId }}</strong>
                <span v-if="issue.message">{{ issue.message }}</span>
              </li>
            </ul>
          </template>
          <p v-if="presetDialogError && modalIsPresetWrite" id="preset-write-error" class="error-text" role="alert">{{ presetDialogError }}</p>
          <template v-if="modalIsRename">
            <label class="field-label" for="dialog-name">{{ t.presetName }}</label>
            <AInput
              id="dialog-name"
              ref="nameInput"
              :value="renameDraft"
              :readonly="renamePending"
              :aria-busy="renamePending"
              autocomplete="off"
              :maxlength="160"
              @update:value="setModalName"
              @blur="renameField.inputProps.onBlur"
              @focus="renameField.inputProps.onFocus"
              @compositionend="renameField.inputProps.onCompositionend"
              @compositionstart="renameField.inputProps.onCompositionstart"
              @keydown="handleRenameKeydown"
              @keyup="renameField.inputProps.onKeyup"
            />
          </template>
        </template>
        <template #footer>
          <div class="preference-dialog-actions">
            <AButton v-if="modalIsRename" @click="dismiss">{{ t.close }}</AButton>
            <template v-else>
              <AButton :disabled="modalSubmitting" @click="dismiss">{{ t.cancel }}</AButton>
              <AButton
                :danger="modal?.action === 'preset.delete'"
                :disabled="dialogSubmitDisabled"
                :loading="modalSubmitting"
                type="primary"
                @click="submit"
              >{{ modal?.action === 'preset.delete' ? t.delete : t.save }}</AButton>
            </template>
          </div>
        </template>
      </AModal>
    </div>
  </UiProvider>
</template>

<style scoped>
.settings-model-error {
  position: sticky;
  inset-block-start: 0;
  z-index: 1;
  margin-block: 0 12px;
  padding-block: 4px;
  background: var(--layout);
}

.main :deep(.settings-list-header) {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  justify-content: space-between;
  gap: 8px 16px;
  margin-block-end: 12px;
}

.main :deep(.settings-list-header .preference-page-title) { margin: 0; }

.settings-control {
  display: flex;
  flex-direction: column;
  align-items: flex-end;
  gap: 4px;
  max-inline-size: 100%;
  margin-inline-start: auto;
}

.startup-status {
  max-inline-size: 28ch;
  margin: 0;
  color: var(--muted);
  font-size: 12px;
  text-align: end;
}

</style>
