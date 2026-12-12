<script setup lang="ts">
import { Button as AButton, Dropdown as ADropdown, Menu as AMenu } from 'ant-design-vue'
import { computed, nextTick, onBeforeUnmount, onMounted, provide, reactive, ref, shallowReactive, shallowRef, toRaw, watch } from 'vue'
import type { JsonObject } from '../../bridge'
import { listen, listenNativeMessages, requestId, send } from '../../bridge'
import { compareWireUnsigned, objectEditorAcknowledgements } from '../../userEditPatch'
import type { InputCommitResult } from '../../composables/useInputDraft'
import { useNativePresentation } from '../../composables/useNativePresentation'
import { useObjectEditorClose } from './useObjectEditorClose'
import UiProvider from '../../components/UiProvider.vue'
import ObjectEditorAppPicker from './components/ObjectEditorAppPicker.vue'
import ObjectEditorGroupPrefabTarget from './components/ObjectEditorGroupPrefabTarget.vue'
import ObjectEditorImageGallery from '../assets/gallery/ObjectEditorImageGallery.vue'
import ObjectEditorImageDetails from './components/ObjectEditorImageDetails.vue'
import ObjectEditorLayoutItems from './components/ObjectEditorLayoutItems.vue'
import ObjectEditorLayoutSections from './components/ObjectEditorLayoutSections.vue'
import ObjectEditorSectionBar from './components/ObjectEditorSectionBar.vue'
import ObjectEditorSectionClipboardMenu from './components/ObjectEditorSectionClipboardMenu.vue'
import { objectEditorControls } from './components/objectEditorControls'
import type { CanvasTransformPreview, GroupCountGesture } from './components/objectEditorControls'
import { isObjectEditorItemSection } from './components/objectEditorSectionClipboard'
import type { SectionClipboardAction, SectionClipboardAvailability, SectionClipboardField, SectionClipboardSurface }
  from './components/objectEditorSectionClipboard'
import type { EditorGesturePhase } from './components/objectEditorGesture'
import {
  groupPrefabTypeField, projectObjectEditorGroupPrefabSections,
  readObjectEditorGroupPrefab, withGroupPrefabCommitBehavior,
} from './components/objectEditorGroupPrefab'
import {
  composeObjectEditorSections, defaultEditorActions, editorFieldKey, editorRowKey as rowKey,
  imageOffsetFields, imageSliderRanges, isImageAdjustmentField, isSizeModeField, projectImageAdjustmentItems,
  projectObjectEditorFormSections, sizeRatioField, slotBorderDensityField, transformDisclosureId, transformResizeFields,
} from './components/objectEditorLayout'
import type { EditorAction, EditorTarget, ImageAdjustmentField, ObjectEditorLayout, ResolvedEditorSection,
  SizeModeField } from './components/objectEditorLayout'
import type { GalleryThumbnail } from '../assets/gallery/galleryThumbnailCache'
import { createObjectEditorGalleryCache } from '../assets/gallery/objectEditorGalleryCache'
import type { GallerySourceFilter } from '../assets/gallery/objectEditorGalleryFilter'
import { imageStyleAcknowledgedValue, imageStyleWireValue } from './components/objectEditorImageStyle'

type DraftHandle = { flush: (releasePointer?: boolean, reason?: 'close') => Promise<string>, cancel: () => void,
  settleTransform?: () => Promise<void>, discardTransform?: () => Promise<void> }
type EditorCommitResult = InputCommitResult & { applied?: boolean, adjustmentValues?: ImageAdjustmentValues, galleryImportAdded?: boolean }
type Pending = { field: string, target?: EditorTarget, sequence: string, promise: Promise<EditorCommitResult>,
  resolve: (result: EditorCommitResult) => void, transient?: boolean, groupTargetTransform?: boolean,
  imageStyle?: { key: string, phase: EditorGesturePhase }, appPicker?: true }
type AppPicker = { id: string, row: JsonObject, context: JsonObject, view: EditorView, target: string,
  restoreFocus?: () => void, resolve: (result: EditorCommitResult) => void }
type GalleryView = {
  kind: 'image-gallery', id: string, galleryId: string, target: string, selection: string,
  context: JsonObject, editorTarget?: EditorTarget, scrollTop: number, revealCurrent: boolean, slotOnly: boolean,
  catalogRetried?: boolean,
}
type GalleryApply = { galleryId: string, entryId?: string }
type ImageAdjustmentView = {
  kind: 'image-adjustment', key: string, target: string, editorTarget?: EditorTarget,
  input: { galleryId: string, entryId: string },
  preview: Promise<GalleryThumbnail | undefined>, restoreFocus: () => void,
}
type ImageDetailsView = {
  kind: 'image-details', key: string, target: string, editorTarget?: EditorTarget,
  imageStyleToken: string, scrollTop: number,
}
type ImageAdjustmentRow = JsonObject & { field: ImageAdjustmentField }
type ImageAdjustmentValues = Partial<Record<ImageAdjustmentField, number>>
type GroupTargetView = { kind: 'group-target', scope: string, rootScrollTop: number }
type EditorFormView = { kind: 'default' } | GroupTargetView
type EditorView = EditorFormView | GalleryView | ImageAdjustmentView | ImageDetailsView
type ClipboardCommand = 'query' | SectionClipboardAction | 'resetObject'
type ClipboardWaiter = { complete: (reply?: JsonObject) => void, deadline: ReturnType<typeof setTimeout> }
const defaultView = { kind: 'default' } as const
const AMenuItem = AMenu.Item
const views = shallowRef<EditorView[]>([defaultView])
const collapsedGalleryFolders = shallowRef<ReadonlySet<string>>(new Set())
const gallerySourceFilter = shallowRef<GallerySourceFilter>({ kind: 'all' })
const galleryCache = createObjectEditorGalleryCache()
const activeView = computed(() => views.value[views.value.length - 1]!)
const groupTargetView = computed(() => views.value.find((view): view is GroupTargetView => view.kind === 'group-target'))
const galleryView = computed(() => views.value.find((view): view is GalleryView => view.kind === 'image-gallery'))
const isEditorFormView = (view: EditorView): view is EditorFormView => view.kind === 'default' || view.kind === 'group-target'
const editorFormViews = () => views.value.filter(isEditorFormView)
const adjustmentRows = shallowRef<ImageAdjustmentRow[]>([])
const adjustmentValues = shallowRef<ImageAdjustmentValues>()
const adjustmentDrafts = shallowRef<ImageAdjustmentValues>({})
const adjustmentFrame = shallowRef<{ width: number, height: number, rotation: number }>()
const adjustmentLoadFailed = ref(false)
const resettingImageAdjustment = ref(false)
const returningToGallery = ref(false)
const leavingDetails = ref(false)
const defaultPanel = ref<HTMLElement>()
const viewTitle = ref<HTMLElement>()
const openingImageView = ref(false)
const galleryApply = shallowRef<GalleryApply>()
const importingGalleryFiles = computed(() => !!galleryApply.value && galleryApply.value.entryId === undefined)
const applyingGallery = computed(() => !!galleryApply.value && (importingGalleryFiles.value ||
  galleryApply.value.galleryId === galleryView.value?.galleryId))
const managingGallery = ref(false)
const resettingImage = ref(false)
const model = ref<JsonObject>({})
const appPicker = shallowRef<AppPicker>()
let appPickerFocus: AppPicker | undefined
const connected = ref(false)
const hostVisible = ref(!window.chrome?.webview)
const presentNative = useNativePresentation()
const notice = ref('')
const noticeError = ref(false)
const sectionClipboardNotice = ref('')
const sectionClipboardBusy = ref(false)
const sectionClipboardSubmitting = ref(false)
const objectResetMenuOpen = ref(false)
const sectionClipboardRequests = new Map<string, ClipboardWaiter>()
let sectionClipboardMutation: Promise<EditorCommitResult> | undefined
let sectionClipboardQuery: string | undefined
const transitioning = ref(false)
const componentMenuOpen = ref(false)
const addingComponent = ref(false)
const editingPrefabType = ref(false)
const switchingGroupTarget = ref(false)
const returningToParent = ref(false)
const latest = reactive(new Map<string, { sequence: string, value: unknown, acceptedGeneration?: string }>())
const pending = reactive(new Map<string, Pending>())
const canvasTransformPreview = shallowReactive(new Map<string, CanvasTransformPreview>())
const pendingFieldKeys = computed(() => new Set([...pending.values()].map(request =>
  editorFieldKey(request.field, request.target, request.groupTargetTransform))))
let transformPreviewSerial = '0'
let transformModelGeneration = '0'
const drafts = new Map<string, DraftHandle>()
const draftRegistrations = new Map<string, object>()
const previewRequestWindow = { nextAt: 0 }
const clientId = requestId()
let sequence = 0n
let lastScope = ''
let disposed = false
let handoff: Promise<void> | undefined
let groupPropertySubmission: Promise<InputCommitResult> | undefined
let handoffEpoch = 0
const modelHandoffEpoch = ref(0)
const historyShortcutActive = ref(false)
let galleryVisibilityEpoch = 0
let galleryReconnectRequired = false
let adjustmentRequestId: string | undefined
let adjustmentDeadline: ReturnType<typeof setTimeout> | undefined
let stop: (() => void) | undefined
let stopHostMessages: (() => void) | undefined
const editor = computed<JsonObject>(() => model.value.objectEditor || {})
const settings = computed(() => model.value.settings || {})
const korean = computed(() => (settings.value.language === 'system' ? settings.value.resolvedLanguage : settings.value.language) !== 'en-US')
const tr = (ko: string, en: string) => korean.value ? ko : en
let closeContext: { token: string, command: JsonObject } | undefined
const closeHandshake = useObjectEditorClose({
  scope: () => typeof editor.value.session === 'string' && typeof editor.value.targetVersion === 'string'
    ? { session: editor.value.session, targetVersion: editor.value.targetVersion } : undefined,
  flushes: () => [
    ...Array.from(drafts.values(), draft => () => draft.flush(true, 'close')),
    async () => (await groupPropertySubmission)?.error || '',
  ],
  pending: () => [...pending.values()].map(request => request.promise),
  targetChanges: () => [
    ...[...pending.values()].filter(request => !request.transient &&
      (request.field.startsWith('objectGroup.') || ['@createItem', '@addComponent', '@history'].includes(request.field)))
      .map(request => request.promise),
    ...(sectionClipboardMutation ? [sectionClipboardMutation] : []),
  ],
  async waitForTarget() {
    if (editor.value.waitingForBindings) await new Promise<void>(resolve => {
      const stopWaiting = watch([closingEditor, () => editor.value.waitingForBindings], ([closing, waiting]) => {
        if (closing && waiting) return
        stopWaiting()
        resolve()
      })
    })
    return editor.value.bindingsUnavailable
      ? tr('편집 대상의 변경 결과를 확인하지 못했습니다.', 'The updated edit target could not be verified.') : ''
  },
  finish(request, accepted, error, retryForTargetVersion) {
    if (error) { notice.value = error; noticeError.value = true }
    const action = accepted ? 'objectEditor.closeReady' : 'objectEditor.closeCanceled'
    const captured = closeContext?.token === request.closeToken ? closeContext.command : context(action)
    send({ ...captured, ...request, action, ...(retryForTargetVersion ? { retryForTargetVersion } : {}) })
  },
  failureMessage: () => tr('편집 중인 값을 적용하지 못했습니다.', 'The pending edit could not be applied.'),
})
const closingEditor = closeHandshake.active
const commonEdit = computed(() => editor.value.mode === 'common')
const groupMembersEdit = computed(() => editor.value.editScope === 'groupMembers')
const groupPrefab = computed(() => readObjectEditorGroupPrefab(editor.value.objectGroupPrefab, commonEdit.value))
const canEditGroupTarget = computed(() => commonEdit.value ? editor.value.groupMembersAvailable === true : !!groupPrefab.value)
let groupMembersRootScrollTop = 0
const slotImageGallery = computed(() => galleryView.value?.slotOnly === true)
const viewTitles = computed(() => ({
  default: groupMembersEdit.value ? tr('대상 객체 편집', 'Edit target object')
    : typeof editor.value.title === 'string' && editor.value.title ? editor.value.title : tr('객체 편집', 'Object editor'),
  'group-target': tr('대상 객체 편집', 'Edit target object'),
  'image-gallery': slotImageGallery.value ? tr('슬롯 이미지 보관함', 'Slot image library') : tr('이미지 보관함', 'Image library'),
  'image-adjustment': tr('이미지 세부 조정', 'Image fine adjustment'),
  'image-details': tr('이미지 상세 설정', 'Image details'),
}))
const editorRows = computed<JsonObject[]>(() => {
  const view = editor.value
  if (!Array.isArray(view.rows)) return []
  const targetScope = scope({ objectEditor: view })
  const selectionScope = displaySelectionScope({ objectEditor: view })
  const prefab = groupPrefab.value
  return view.rows.map((row: JsonObject) => ({
    ...(prefab ? withGroupPrefabCommitBehavior(row) : row), targetScope, visibilityEpoch: modelHandoffEpoch.value,
    selectionScope: row.target === 'slot' ? selectionScope : undefined, templatePrefabId: prefab?.prefabId,
  }))
})
function imageRow(target?: EditorTarget) {
  return editorRows.value.find(row => row.field === 'image.path' && row.kind === 'imageFile' && row.target === target)
}
const imageStyleRows = computed<JsonObject[]>(() => {
  const view = activeView.value
  if (view.kind !== 'image-details') return []
  const source = imageRow(view.editorTarget)
  return source?.imageStyleToken === view.imageStyleToken && Array.isArray(source.imageStyleRows) ? source.imageStyleRows : []
})
const imageDetailsDensityRow = computed(() => {
  const view = activeView.value
  if (view.kind !== 'image-details' || view.editorTarget !== 'slot' || !imageDetailsIsCurrent(view)) return
  const row = editorRows.value.find(row => row.target === 'slot' && row.field === slotBorderDensityField)
  if (row) return { ...row, imageStyleViewKey: view.key }
})
async function flushSizeDrafts(target?: EditorTarget) {
  for (const field of transformResizeFields) {
    const draft = drafts.get(editorFieldKey(field, target))
    if (!draft) continue
    const error = await draft.flush()
    if (error) return error
  }
}
function transformRowsFor(view: JsonObject, source: unknown): JsonObject[] {
  if (!Array.isArray(source)) return []
  const snapshot = { objectEditor: view }
  const targetScope = scope(snapshot)
  const selectionScope = displaySelectionScope(snapshot)
  const prefab = commonEdit.value ? undefined : groupPrefab.value
  const templateSizeScope = prefab ? gallerySelection(snapshot) : undefined
  return source.map((row: JsonObject) => {
    const templateSize = prefab && transformResizeFields.includes(row.field)
    const templateTransform = templateSize || row.groupTargetTransform === true
    return {
      ...row, targetScope, selectionScope: row.target === 'item' && !templateTransform ? undefined : selectionScope,
      visibilityEpoch: modelHandoffEpoch.value, commitOnly: true,
      liveTemplateSize: !!templateSize, templatePrefabId: templateTransform ? prefab?.prefabId : undefined,
      templateSizeScope: templateSize ? templateSizeScope : undefined,
    }
  })
}
const transformRows = computed(() => transformRowsFor(editor.value, editor.value.transformRows))
const groupTargetTransformRows = computed(() => transformRowsFor(editor.value, editor.value.groupTargetTransformRows))
const publishedTransformRows = computed(() => new Map<string, JsonObject>(
  [...(editor.value.transformRows || []), ...(editor.value.groupTargetTransformRows || [])].map(row => [rowKey(row), row] as const)))
const formTransformRows = computed(() => {
  if (!groupTargetView.value) return transformRows.value
  if (!Array.isArray(editor.value.groupTargetTransformRows)) return transformRows.value.filter(row => row.liveTemplateSize)
  return [...groupTargetTransformRows.value, ...transformRows.value.filter(row => isSizeModeField(row.field))]
})
function sizeModeRow(field: SizeModeField, target?: EditorTarget) {
  return transformRows.value.find(row => row.field === field && row.target === target &&
    !row.disabled && typeof row.sizeBasisToken === 'string' && row.sizeBasisToken.length > 0)
}
const resetImageAdjustmentField = '@resetImageAdjustment'
const canAdjustGalleryImages = computed(() => !slotImageGallery.value && editorRows.value.some(row =>
  row.target === galleryView.value?.editorTarget && row.kind === 'number' && !row.disabled && isImageAdjustmentField(row.field)))
const adjustmentPreviewValue = (field: ImageAdjustmentField) => adjustmentDrafts.value[field] ??
  adjustmentValues.value?.[field] ?? imageSliderRanges[field].defaultValue
function updateAdjustmentDraft(field: ImageAdjustmentField, value: number | undefined) {
  adjustmentDrafts.value = { ...adjustmentDrafts.value, [field]: value }
}
const selectionCount = computed(() => Number(editor.value.selectionCount || 0))
const sectionExpansion = reactive(new Map<string, boolean>())
function setComponentExpanded(id: string, expanded: boolean) {
  sectionExpansion.set(id, expanded)
}
const readOnly = computed(() => editor.value.emptyView === 'readOnly')
const returnSelectionTarget = computed(() => readOnly.value ? undefined : editor.value.returnTarget)
const disabled = computed(() => !connected.value || editor.value.ready === false || !editor.value.session || readOnly.value)
const historyUnavailable = computed(() => disabled.value || transitioning.value ||
  managingGallery.value || importingGalleryFiles.value ||
  resettingImage.value || resettingImageAdjustment.value || editingPrefabType.value || switchingGroupTarget.value ||
  returningToParent.value || openingImageView.value || leavingDetails.value || sectionClipboardBusy.value || !!editor.value.pendingSelection)
const history = computed(() => model.value.userEdit?.history)
const emptySlot = computed(() => editor.value.emptyView === 'slot' || editor.value.slotEmpty === true)
const commonTitle = computed(() => tr('공통 수정', 'Common edit'))
const layout = computed(() => {
  if (groupTargetView.value) return editor.value.groupTargetLayout as ObjectEditorLayout | undefined
  const view = activeView.value
  if (view.kind === 'image-adjustment') {
    return (editor.value.layoutByTarget?.[view.editorTarget ?? 'object']?.primary ?? editor.value.layout) as ObjectEditorLayout | undefined
  }
  return editor.value.layout as ObjectEditorLayout | undefined
})
const creating = computed(() => [...pending.values()].some(request => request.field === '@createItem'))
const componentOptions = computed<JsonObject[]>(() =>
  Array.isArray(editor.value.componentOptions) ? editor.value.componentOptions : [])
const structuralEditUnavailable = computed(() => disabled.value || transitioning.value || openingImageView.value || creating.value ||
  addingComponent.value || editingPrefabType.value || switchingGroupTarget.value || returningToParent.value || !!editor.value.pendingSelection)
const parentNavigationUnavailable = computed(() => structuralEditUnavailable.value || historyShortcutActive.value || resettingImage.value)
const groupMembersNavigationUnavailable = computed(() => !connected.value || editor.value.ready === false ||
  !!editor.value.pendingSelection || historyShortcutActive.value || transitioning.value || resettingImage.value ||
  editingPrefabType.value || sectionClipboardBusy.value)
const prefabControlsUnavailable = computed(() => structuralEditUnavailable.value || historyShortcutActive.value ||
  resettingImage.value || activeView.value.kind !== 'default')
const canResetImageAdjustment = computed(() =>
  !structuralEditUnavailable.value && !historyShortcutActive.value && !returningToGallery.value &&
  !resettingImageAdjustment.value && adjustmentRows.value.some(row =>
    row.canReset === true && adjustmentPreviewValue(row.field) !== imageSliderRanges[row.field].defaultValue))
function componentLabel(component: JsonObject) {
  if (korean.value) return String(component.name)
  const key = String(component.key)
  return key.charAt(0).toUpperCase() + key.slice(1).replaceAll('-', ' ')
}
const persistence = computed<JsonObject>(() => model.value.userEdit?.persistence || {})
const saveError = computed(() => ['error', 'conflict'].includes(persistence.value.phase))
const footerError = computed(() => (noticeError.value ? notice.value : '') ||
  (saveError.value ? tr('변경은 적용됐지만 저장하지 못했습니다.', 'Changes are applied, but could not be saved.') : ''))
function editorActionAvailable(action: EditorAction, target?: EditorTarget) {
  if (action === 'slot.empty') return emptySlot.value
  if (action === 'slot.createItem') return emptySlot.value && editor.value.canCreateItem === true
  if (action === 'component.add') return editor.value.canAddComponents === true &&
    componentOptions.value.some(component => !component.disabled)
  if (action === 'image.resetSize') return !!sizeModeRow(sizeRatioField, target)
  const row = imageRow(target)
  if (!row) return false
  if (action === 'image.preview') return true
  if (action === 'image.openAdjustment') return !commonEdit.value || canEditImageStyle(model.value, row.imageStyleToken, target)
  if (action === 'image.resetOverride') return row.canResetResourceOverride === true
  return false
}
const scopedSlotEditor = computed(() => editor.value.slotEditor === true)
const customAdjustmentSections = computed(() => Array.isArray(layout.value?.imageAdjustment) ?
  composeObjectEditorSections(layout.value.imageAdjustment, {
    fields: adjustmentRows.value, korean: korean.value,
    target: activeView.value.kind === 'image-adjustment' ? activeView.value.editorTarget : undefined,
    actionAvailable: action => action === 'image.adjustment.preview' ||
      (action === 'image.adjustment.reset' && adjustmentRows.value.some(row => row.canReset === true)),
  }) : undefined)
function layoutPanels(sections: readonly Omit<ResolvedEditorSection, 'panelId' | 'expanded' | 'transformExpanded'>[], prefix = '') {
  return sections.map(section => {
    const id = `${prefix}${section.id}`
    return { ...section, id, panelId: `${clientId}-section-panel-${id}`, expanded: sectionExpansion.get(id) ?? !section.defaultCollapsed,
      transformExpanded: sectionExpansion.get(transformDisclosureId(id)) ?? false }
  })
}
const viewSections = computed(() => {
  if (readOnly.value) return []
  const groupTarget = !!groupTargetView.value
  if (groupPrefab.value && !groupTarget) {
    return layoutPanels(projectObjectEditorGroupPrefabSections(editorRows.value, transformRows.value,
      korean.value), 'group-prefab/')
  }
  return layoutPanels(projectObjectEditorFormSections(layout.value, {
    fields: editorRows.value, transformRows: formTransformRows.value, groupTarget, korean: korean.value,
    emptySlot: emptySlot.value, slotItemMissing: editor.value.itemId === null, common: commonEdit.value,
    layoutPeers: !groupTarget && Array.isArray(editor.value.layoutPeers) ? editor.value.layoutPeers : undefined,
    layoutByTarget: !groupTarget ? editor.value.layoutByTarget : undefined,
    actionAvailable: editorActionAvailable,
  }), groupTarget ? 'group-target/' : 'custom/')
})
const groupClipboardRows = computed(() => groupPrefab.value?.options.length ? [{ field: groupPrefabTypeField }] : [])
const viewSectionsById = computed(() => new Map(viewSections.value.map(section => [section.id, section])))
const slotItemSections = computed(() => new Set(scopedSlotEditor.value && activeView.value.kind === 'default'
  ? viewSections.value.filter(section => isObjectEditorItemSection(section.items)).map(section => section.id) : []))
const sectionClipboardScope = computed(() => {
  const view = activeView.value
  return JSON.stringify([hostVisible.value, galleryTarget(model.value), view.kind, 'key' in view ? view.key : undefined])
})
const sectionClipboardBlocked = computed(() => structuralEditUnavailable.value || historyShortcutActive.value ||
  resettingImage.value || resettingImageAdjustment.value || returningToGallery.value || leavingDetails.value ||
  !hostVisible.value || !!editor.value.waitingForBindings || activeView.value.kind === 'image-gallery')
const sectionClipboardUnavailable = computed(() => sectionClipboardBlocked.value || sectionClipboardBusy.value)
const showObjectReset = computed(() => activeView.value.kind === 'default' && viewSections.value.length > 0 &&
  editor.value.canResetObject === true)
watch(sectionClipboardScope, () => { sectionClipboardNotice.value = '' })
watch([sectionClipboardScope, sectionClipboardUnavailable, showObjectReset], () => { objectResetMenuOpen.value = false })
watch(() => editorSelectionScope(model.value), cancelClipboardRequests)
const adjustmentSections = computed(() => layoutPanels(customAdjustmentSections.value ?? [], 'adjustment/'))
const defaultAdjustmentItems = computed(() => projectImageAdjustmentItems(adjustmentRows.value))
const previewContext = computed(() => ({ session: editor.value.session, targetVersion: editor.value.targetVersion,
  sceneId: model.value.scene?.sceneId, targetEpoch: model.value.scene?.epoch,
  selectionIds: editor.value.selectionIds,
  bindingToken: editor.value.bindingToken || model.value.userEdit?.bindingToken }))
function scope(snapshot: JsonObject) {
  return JSON.stringify([snapshot.objectEditor?.session, snapshot.objectEditor?.targetVersion, snapshot.objectEditor?.editScope])
}
function displaySelectionScope(snapshot: JsonObject) {
  return JSON.stringify(snapshot.objectEditor?.selectionIds || [])
}
function editorSelectionScope(snapshot: JsonObject) {
  return JSON.stringify([snapshot.objectEditor?.session, displaySelectionScope(snapshot), snapshot.scene?.sceneId, snapshot.scene?.epoch])
}
function prefabTypeScope(snapshot: JsonObject) {
  const choices = readObjectEditorGroupPrefab(snapshot.objectEditor?.objectGroupPrefab, snapshot.objectEditor?.mode === 'common')
  return choices ? JSON.stringify([editorSelectionScope(snapshot), snapshot.objectEditor?.targetVersion, choices.prefabId]) : ''
}
function groupTargetScope(snapshot: JsonObject) {
  if (snapshot.objectEditor?.mode === 'common' || !readObjectEditorGroupPrefab(snapshot.objectEditor?.objectGroupPrefab)) return ''
  return editorSelectionScope(snapshot)
}
function owner(row: JsonObject) {
  const scope = [row.targetScope, rowKey(row), row.selectionScope, row.templatePrefabId, row.templateSizeScope]
  if (isSizeModeField(row.field)) scope.push(row.sizeBasisToken)
  return JSON.stringify(scope)
}
function rowIsCurrent(row: JsonObject) {
  return row.targetScope === scope(model.value) && row.visibilityEpoch === handoffEpoch &&
    (row.groupTargetTransform !== true || !!groupTargetView.value) &&
    (row.templatePrefabId === undefined || row.templatePrefabId === groupPrefab.value?.prefabId) &&
    (row.templateSizeScope === undefined || row.templateSizeScope === gallerySelection(model.value)) &&
    (row.selectionScope === undefined || row.selectionScope === displaySelectionScope(model.value)) &&
    (!isSizeModeField(row.field) || sizeModeRow(row.field, row.target)?.sizeBasisToken === row.sizeBasisToken)
}
function transformPreview(row: JsonObject) {
  const key = rowKey(row)
  const proposed = canvasTransformPreview.get(key)
  return proposed && !pendingFieldKeys.value.has(key) ? proposed : undefined
}
function rowValue(row: JsonObject) {
  const intent = latest.get(rowKey(row))
  return intent ? intent.value : row.value
}
function mixed(row: JsonObject) { return !!row.mixed && !latest.has(rowKey(row)) }
function acceptedGeneration(snapshot: JsonObject) {
  return String(snapshot.userEdit?.acceptedGeneration ?? snapshot.scene?.generation ?? '0')
}
function canvasBaseGeneration() {
  // A status receipt can advance before the native transform rows are displayed.
  return publishedTransformRows.value.size ? transformModelGeneration : acceptedGeneration(model.value)
}
function rememberDraft(field: string, handle: unknown, registration: object) {
  if (handle) {
    draftRegistrations.set(field, registration)
    drafts.set(field, handle as DraftHandle)
  } else if (draftRegistrations.get(field) === registration) {
    draftRegistrations.delete(field)
    drafts.delete(field)
  }
}
function cancelDraft(draft: DraftHandle | undefined) {
  // A retired input cannot prevent the new native model from being installed.
  try { draft?.cancel() } catch (error) { window.reportError(error) }
}
function supersede(field: string, target?: EditorTarget, groupTargetTransform = false) {
  for (const [key, request] of pending) if (request.field === field && request.target === target &&
    (request.groupTargetTransform === true) === groupTargetTransform) {
    request.resolve({}); pending.delete(key)
  }
}
function track(field: string, sequence: string, target?: EditorTarget,
  options?: Pick<Pending, 'transient' | 'imageStyle' | 'groupTargetTransform' | 'appPicker'>) {
  supersede(field, target, options?.groupTargetTransform)
  let resolve!: (result: EditorCommitResult) => void
  const promise = new Promise<EditorCommitResult>(complete => { resolve = complete })
  pending.set(sequence, { field, target, sequence, promise, resolve, ...options })
  return promise
}
function context(action: string, field?: string, snapshot = model.value, target?: EditorTarget): JsonObject {
  // Capture native's displayed target; scene.selection may already be moving.
  const view = snapshot.objectEditor || {}
  return { action, session: view.session, targetVersion: view.targetVersion,
    sceneId: snapshot.scene?.sceneId, targetEpoch: snapshot.scene?.epoch,
    bindingToken: view.bindingToken || snapshot.userEdit?.bindingToken,
    selectionIds: [...(view.selectionIds || [])], clientId, sequence: String(++sequence),
    ...(field ? { field } : {}), ...(target ? { target } : {}) }
}
function clipboardCommand(action: ClipboardCommand, surface: SectionClipboardSurface, fields: readonly SectionClipboardField[],
  clipboardRevision?: string, itemSection?: boolean): JsonObject | undefined {
  const view = activeView.value
  const expectedGeneration = model.value.scene?.generation
  const itemMenu = surface === 'editor' && itemSection === true
  const itemAction = action === 'ejectItem' || action === 'deleteItem'
  if (expectedGeneration === undefined || (itemAction && !itemMenu)) return
  if (action === 'resetObject') {
    if (surface !== 'editor' || !showObjectReset.value) return
  } else if (!fields.length && !itemMenu) return
  let input: JsonObject = {}
  let target: EditorTarget | undefined
  if (surface === 'imageStyle' || surface === 'imagePreview') {
    if (view.kind !== 'image-details' || !imageDetailsIsCurrent(view)) return
    input = { imageStyleToken: view.imageStyleToken }
    target = view.editorTarget
  } else if (surface === 'imageAdjustment') {
    if (view.kind !== 'image-adjustment' || !adjustmentIsCurrent(view)) return
    input = view.input
    target = view.editorTarget
  } else if (!isEditorFormView(view)) return
  return {
    ...context(`objectEditor.sectionClipboard.${action}`, undefined, model.value, target),
    ...input, expectedGeneration, surface, fields,
    ...(itemMenu ? { itemSection: true } : {}),
    ...(action === 'paste' && clipboardRevision !== undefined ? { clipboardRevision } : {}),
  }
}
function finishClipboardRequest(sequence: string, reply?: JsonObject) {
  const request = sectionClipboardRequests.get(sequence)
  if (!request) return
  clearTimeout(request.deadline)
  sectionClipboardRequests.delete(sequence)
  if (sectionClipboardQuery === sequence) sectionClipboardQuery = undefined
  request.complete(reply)
}
function cancelClipboardRequests() {
  for (const sequence of sectionClipboardRequests.keys()) finishClipboardRequest(sequence)
}
function requestSectionClipboard(command: JsonObject, action: ClipboardCommand): Promise<JsonObject | undefined> {
  const sequence = command.sequence as string
  if (action === 'query') {
    if (sectionClipboardQuery) finishClipboardRequest(sectionClipboardQuery)
    sectionClipboardQuery = sequence
  }
  const reply = new Promise<JsonObject | undefined>(complete => {
    const deadline = setTimeout(() => finishClipboardRequest(sequence), 8000)
    sectionClipboardRequests.set(sequence, { complete, deadline })
    try { send(command) }
    catch (error) {
      window.reportError(error)
      finishClipboardRequest(sequence)
    }
  })
  if (action !== 'query' && action !== 'copy') {
    const completion = reply.then(result => result?.status === 'applied' ? { applied: true } : {
      error: String(result?.error || tr('속성 명령을 완료하지 못했습니다.', 'The property command could not be completed.')),
    })
    sectionClipboardMutation = completion
    void completion.then(() => { if (sectionClipboardMutation === completion) sectionClipboardMutation = undefined })
  }
  return reply
}
async function querySectionClipboard(surface: SectionClipboardSurface,
  fields: readonly SectionClipboardField[], itemSection?: boolean): Promise<SectionClipboardAvailability | undefined> {
  if (sectionClipboardUnavailable.value) return
  const generation = model.value.scene?.generation
  const target = sectionClipboardScope.value
  const command = clipboardCommand('query', surface, fields, undefined, itemSection)
  if (!command) return
  const reply = await requestSectionClipboard(command, 'query')
  if (reply?.status !== 'ready' || target !== sectionClipboardScope.value || generation !== model.value.scene?.generation) return
  return {
    canCopy: reply.canCopy === true,
    canPaste: reply.canPaste === true,
    canReset: reply.canReset === true,
    showEjectItem: reply.showEjectItem === true,
    canEjectItem: reply.canEjectItem === true,
    showDeleteItem: reply.showDeleteItem === true,
    canDeleteItem: reply.canDeleteItem === true,
    clipboardRevision: typeof reply.clipboardRevision === 'string' ? reply.clipboardRevision : undefined,
  }
}
async function submitSectionClipboard(action: Exclude<ClipboardCommand, 'query'>, surface: SectionClipboardSurface,
  readFields: () => readonly SectionClipboardField[] | undefined, clipboardRevision?: string, itemSection?: boolean) {
  if (sectionClipboardUnavailable.value) return
  const view = activeView.value
  const owner = sectionClipboardScope.value
  const selection = editorSelectionScope(model.value)
  const visibility = galleryVisibilityEpoch
  const sameSelection = () => !disposed && activeView.value === view && visibility === galleryVisibilityEpoch &&
    selection === editorSelectionScope(model.value) && !editor.value.pendingSelection
  sectionClipboardBusy.value = true
  sectionClipboardNotice.value = ''
  try {
    const before = [...pending.values()].map(request => request.promise)
    if (view.kind === 'image-details') {
      if (await flushImageDetails(view)) return
    } else {
      const errors = await Promise.all([...drafts.values()].map(draft => draft.flush(true)))
      if (owner !== sectionClipboardScope.value || !sameSelection()) return
      const error = errors.find(Boolean)
      if (error) { notice.value = error; noticeError.value = true; return }
    }
    if ((await groupPropertySubmission)?.error) return
    const settled = await Promise.all(new Set([...before, ...[...pending.values()].map(request => request.promise)]))
    if (settled.some(result => result.error) || owner !== sectionClipboardScope.value || !sameSelection() ||
      sectionClipboardBlocked.value) return
    await nextTick()
    if (owner !== sectionClipboardScope.value || !sameSelection() || sectionClipboardBlocked.value) return
    const fields = readFields()
    if (!fields) return
    const command = clipboardCommand(action, surface, fields, clipboardRevision, itemSection)
    if (!command) return
    notice.value = ''; noticeError.value = false
    sectionClipboardSubmitting.value = true
    const reply = await requestSectionClipboard(command, action)
    if (!sameSelection() || reply?.status === 'canceled') return
    if (reply?.status === 'copied' && action === 'copy') {
      sectionClipboardNotice.value = tr('속성을 복사했습니다.', 'Properties copied.')
    } else if (reply?.status === 'applied' && action !== 'copy') {
      if (action === 'reset' || action === 'resetObject') latest.clear()
      else for (const field of fields) latest.delete(editorFieldKey(field.field, field.target, field.groupTargetTransform))
      if (view.kind === 'image-adjustment') loadImageAdjustment(view)
      if (action === 'ejectItem') sectionClipboardNotice.value = tr('실행 객체를 꺼냈습니다.', 'Launch object ejected.')
      else if (action === 'deleteItem') sectionClipboardNotice.value = tr('실행 객체를 삭제했습니다.', 'Launch object deleted.')
      else if (action === 'reset') sectionClipboardNotice.value = tr('속성을 초기화했습니다.', 'Properties reset.')
      else if (action === 'resetObject') sectionClipboardNotice.value = tr('객체를 초기화했습니다.', 'Object reset.')
      else sectionClipboardNotice.value = reply.skipped > 0
        ? tr(`속성 ${reply.applied}개를 적용하고 ${reply.skipped}개를 건너뛰었습니다.`,
          `Applied ${reply.applied} and skipped ${reply.skipped} properties.`)
        : tr('속성을 붙여넣었습니다.', 'Properties pasted.')
    } else {
      const failure = action === 'resetObject' ? tr('객체를 초기화하지 못했습니다.', 'The object could not be reset.') :
        tr('속성 명령을 완료하지 못했습니다.', 'The property command could not be completed.')
      notice.value = String(reply?.error || failure)
      noticeError.value = true
    }
  } catch (error) {
    window.reportError(error)
    if (sameSelection()) {
      notice.value = tr('편집 중인 값을 적용하지 못했습니다.', 'The pending edit could not be applied.')
      noticeError.value = true
    }
  } finally {
    sectionClipboardSubmitting.value = false
    sectionClipboardBusy.value = false
  }
}
function resetObject() {
  objectResetMenuOpen.value = false
  if (showObjectReset.value) void submitSectionClipboard('resetObject', 'editor', () => [])
}
function settlePlacement(interaction: string, canceled = false) {
  if (editor.value.offscreenPlacementConfirm !== true || disposed) return
  send({ ...context('objectEditor.placementSettled'), interactionId: interaction, canceled })
}
function submit(row: JsonObject, value: unknown, interactionId?: string, groupCountGesture?: GroupCountGesture,
  canvasBase?: string, placementInProgress?: boolean): Promise<InputCommitResult> {
  const groupProperty = groupPrefab.value && String(row.field).startsWith('objectGroup.')
  // A WebView served through HMR can still have an older Studio host.
  if (groupCountGesture && (!groupProperty || row.groupCountPreview !== true)) return Promise.resolve({})
  if (!groupProperty) return submitValue(row, value, interactionId, { canvasBase, placementInProgress })
  const sendProperty = async () => {
    await Promise.all([...pending.values()].map(request => request.promise))
    return submitValue(row, value, interactionId, { groupProperty, groupCountGesture, placementInProgress })
  }
  // Grid commands require the generation accepted by the preceding command.
  const submission = groupPropertySubmission ? groupPropertySubmission.then(sendProperty) : sendProperty()
  groupPropertySubmission = submission
  const finish = () => { if (groupPropertySubmission === submission) groupPropertySubmission = undefined }
  void submission.then(finish, finish)
  return submission
}
function submitSizePercent(row: JsonObject, value: number, interaction: string, finished: boolean, canceled = false, canvasBase?: string) {
  const result = submitValue(row, value, interaction, { sizeGesture: canceled ? 'cancel' : finished ? 'commit' : 'preview', canvasBase })
  if (finished || canceled) void result.then(
    reply => settlePlacement(interaction, canceled || !!(reply.error || reply.restoreValue)),
    () => settlePlacement(interaction, true),
  )
  return result
}
function submitRotation(row: JsonObject, value: number, interaction: string, phase: EditorGesturePhase, canvasBase?: string) {
  return submitValue(row, value, interaction, { rotationGesture: phase, canvasBase })
}
function submitValue(row: JsonObject, value: unknown, interactionId?: string, options: {
  groupProperty?: boolean, sizeGesture?: EditorGesturePhase, groupCountGesture?: GroupCountGesture,
  rotationGesture?: EditorGesturePhase, canvasBase?: string, placementInProgress?: boolean,
} = {}): Promise<InputCommitResult> {
  const { groupProperty, sizeGesture, groupCountGesture, rotationGesture, canvasBase, placementInProgress } = options
  if (!rowIsCurrent(row)) return Promise.resolve({})
  if (disposed || disabled.value || row.disabled) return Promise.resolve({ restoreValue: true })
  const transient = groupCountGesture === 'preview' || groupCountGesture === 'cancel' ||
    rotationGesture === 'preview' || rotationGesture === 'cancel'
  const command = context('objectEditor.set', row.field, model.value, row.target)
  if (publishedTransformRows.value.has(rowKey(row))) command.canvasBaseGeneration = canvasBase ?? canvasBaseGeneration()
  const groupTargetTransform = row.groupTargetTransform === true
  if (groupTargetTransform) command.groupTargetTransform = true
  command.value = structuredClone(value)
  command.interactionId = interactionId || requestId()
  if (groupProperty) command.expectedGeneration = model.value.scene?.generation
  if (groupCountGesture) command.groupCountGesture = groupCountGesture
  if (rotationGesture) command.rotationGesture = rotationGesture
  if (placementInProgress && editor.value.offscreenPlacementConfirm === true) command.placementGesture = 'continue'
  if (isSizeModeField(row.field)) {
    if (sizeGesture) command.sizeGesture = sizeGesture
    command.sizeBasisToken = row.sizeBasisToken
  } else if (!transient) latest.set(rowKey(row), { sequence: command.sequence, value: command.value })
  if (!transient) { notice.value = ''; noticeError.value = false }
  const result = track(row.field, command.sequence, row.target, { transient, groupTargetTransform })
  send(command)
  return result
}
async function resetSize(row: JsonObject) {
  const form = activeView.value
  const isCurrent = () => !disposed && !structuralEditUnavailable.value && !historyShortcutActive.value &&
    isEditorFormView(form) && activeView.value === form && rowIsCurrent(row)
  if (resettingImage.value || !isCurrent()) return
  const canvasBase = canvasBaseGeneration()
  resettingImage.value = true
  try {
    const error = await flushSizeDrafts(row.target)
    if (!isCurrent()) return
    if (error) { notice.value = error; noticeError.value = true; return }
    const command: JsonObject = { ...context('objectEditor.resetSize', '@resetSize', model.value, row.target), sizeBasisToken: row.sizeBasisToken,
      interactionId: requestId(), canvasBaseGeneration: canvasBase }
    const result = track('@resetSize', command.sequence, row.target)
    notice.value = ''; noticeError.value = false
    send(command)
    await result
  } finally { resettingImage.value = false }
}
async function resetImageOverride(row: JsonObject) {
  const form = activeView.value
  const isCurrent = () => !disposed && !structuralEditUnavailable.value && !historyShortcutActive.value &&
    isEditorFormView(form) && activeView.value === form && rowIsCurrent(row) && imageRow(row.target)?.canResetResourceOverride === true
  if (resettingImage.value || !isCurrent()) return
  resettingImage.value = true
  try {
    const errors = (await Promise.all([...drafts.values()].map(draft => draft.flush()))).filter(Boolean)
    if (!isCurrent()) return
    if (errors.length) { notice.value = errors[0]!; noticeError.value = true; return }
    const results = await Promise.all([...pending.values()].map(request => request.promise))
    if (!isCurrent() || results.some(result => result.error)) return
    const command: JsonObject = { ...context('objectEditor.set', row.field, model.value, row.target), resetResourceOverride: true,
      value: '', interactionId: requestId() }
    const result = track(row.field, command.sequence, row.target)
    latest.delete(rowKey(row))
    notice.value = ''; noticeError.value = false
    send(command)
    await result
  } finally { resettingImage.value = false }
}
function pick(row: JsonObject, action: 'objectEditor.pickFile' | 'objectEditor.pickTarget', launchType?: string, galleryId?: string,
  app?: { pickerId: string, entryId: string }): Promise<EditorCommitResult> {
  if (disposed || disabled.value || row.disabled || transitioning.value || !rowIsCurrent(row)) return Promise.resolve({})
  const command = context(action, row.field, model.value, row.target)
  command.interactionId = requestId()
  if (launchType) command.launchType = launchType
  if (galleryId) {
    command.galleryId = galleryId
    command.requestId = requestId()
  }
  if (app) Object.assign(command, app)
  const result = track(row.field, command.sequence, row.target, app ? { appPicker: true } : undefined)
  latest.delete(rowKey(row))
  notice.value = ''; noticeError.value = false
  try { send(command) }
  catch (error) {
    if (!app) throw error
    const request = pending.get(command.sequence)
    pending.delete(command.sequence)
    request?.resolve({ error: tr('실행할 앱을 지정하지 못했습니다.', 'Could not set the launch app.') })
  }
  return result
}
function appPickerIsCurrent(picker: AppPicker) {
  if (disposed || !hostVisible.value || disabled.value || transitioning.value || closingEditor.value ||
    editor.value.pendingSelection || editor.value.waitingForBindings || picker.view !== activeView.value ||
    picker.target !== galleryTarget(model.value) || !rowIsCurrent(picker.row)) return false
  const current = editorRows.value.find(row => rowKey(row) === rowKey(picker.row))
  return !!current && !current.disabled && !current.portableLaunchOnly
}
function openAppPicker(row: JsonObject, restoreFocus?: () => void): Promise<EditorCommitResult> {
  if (appPicker.value || disposed || !hostVisible.value || disabled.value || transitioning.value ||
    closingEditor.value || editor.value.pendingSelection || editor.value.waitingForBindings ||
    !isEditorFormView(activeView.value) || row.field !== 'click.target' || row.disabled ||
    row.portableLaunchOnly || !rowIsCurrent(row)) return Promise.resolve({})
  appPickerFocus = undefined
  return new Promise(resolve => {
    appPicker.value = { id: requestId(), row, view: activeView.value, target: galleryTarget(model.value),
      context: context('objectEditor.appPickerOpen', row.field, model.value, row.target), restoreFocus, resolve }
  })
}
function sendAppPickerCommand(action: 'objectEditor.appPickerOpen' | 'objectEditor.appPickerIcons', entryIds?: string[]) {
  const picker = appPicker.value
  if (!picker || !appPickerIsCurrent(picker)) return
  send({ ...picker.context, action, pickerId: picker.id, ...(entryIds ? { entryIds } : {}) })
}
function closeAppPicker(focus = true, result: EditorCommitResult = {}) {
  const picker = appPicker.value
  if (!picker) return
  appPicker.value = undefined
  appPickerFocus = focus ? picker : undefined
  picker.resolve(result)
  try { send({ ...picker.context, action: 'objectEditor.appPickerClose', pickerId: picker.id }) }
  catch (error) { window.reportError(error) }
}
function restoreAppPickerFocus() {
  const picker = appPickerFocus
  appPickerFocus = undefined
  if (!appPicker.value && picker && appPickerIsCurrent(picker)) picker.restoreFocus?.()
}
async function selectAppPicker(entryId: string) {
  const picker = appPicker.value
  if (!picker || !appPickerIsCurrent(picker)) return {}
  const result = await pick(picker.row, 'objectEditor.pickTarget', 'application', undefined, { entryId, pickerId: picker.id })
  if (appPicker.value === picker && result.applied) closeAppPicker(true, result)
  return result
}
watch(() => appPicker.value && !appPickerIsCurrent(appPicker.value), stale => {
  if (stale) closeAppPicker(false)
})
function gallerySelection(snapshot: JsonObject) {
  const view = snapshot.objectEditor
  return JSON.stringify([view?.selectionIds, view?.itemIds, view?.contentSlotId])
}
function galleryTarget(snapshot: JsonObject) {
  return JSON.stringify([scope(snapshot), snapshot.scene?.sceneId, snapshot.scene?.epoch,
    snapshot.objectEditor?.bindingToken || snapshot.userEdit?.bindingToken, gallerySelection(snapshot),
    snapshot.objectEditor?.objectGroupPrefab?.prefabId])
}
function canOpenGallery(snapshot: JsonObject, target?: EditorTarget) {
  const fields = snapshot.objectEditor?.rows
  return Array.isArray(fields) && fields.some((row: JsonObject) =>
    row.target === target && row.field === 'image.path' && row.imageGalleryAvailable && !row.disabled)
}
function canEditImageStyle(snapshot: JsonObject, token: unknown, target?: EditorTarget) {
  const fields = snapshot.objectEditor?.rows
  return typeof token === 'string' && !!token && Array.isArray(fields) && fields.some((row: JsonObject) =>
    row.target === target && row.field === 'image.path' && row.imageStyleToken === token && Array.isArray(row.imageStyleRows))
}
function imageDetailsIsCurrent(view: ImageDetailsView, snapshot = model.value) {
  return !disposed && activeView.value === view && snapshot.objectEditor?.emptyView !== 'readOnly' &&
    view.target === galleryTarget(snapshot) && canEditImageStyle(snapshot, view.imageStyleToken, view.editorTarget)
}
function clearAdjustmentRequest() {
  clearTimeout(adjustmentDeadline)
  adjustmentRequestId = undefined
}
function closeAdjustment() {
  clearAdjustmentRequest()
  adjustmentRows.value = []
  adjustmentValues.value = undefined
  adjustmentDrafts.value = {}
  adjustmentFrame.value = undefined
  adjustmentLoadFailed.value = false
}
function replaceGalleryView(view: GalleryView) {
  closeAdjustment()
  views.value = [...editorFormViews(), view]
}
function reconnectGallery(view: GalleryView, snapshot: JsonObject, revealCurrent: boolean, catalogRetried = false) {
  galleryReconnectRequired = false
  const fields = snapshot.objectEditor?.rows
  const slotOnly = Array.isArray(fields) && fields.some((row: JsonObject) =>
    row.target === view.editorTarget && row.field === 'image.path' && row.slotImageGallery === true)
  replaceGalleryView({ ...view, galleryId: requestId(), target: galleryTarget(snapshot), selection: gallerySelection(snapshot),
    context: context('objectEditor.galleryOpen', 'image.path', snapshot, view.editorTarget),
    revealCurrent, slotOnly, catalogRetried })
}
function retryGalleryCatalog(galleryId: string, interrupted: boolean) {
  const view = activeView.value
  if (disposed || disabled.value || transitioning.value || editor.value.pendingSelection || galleryReconnectRequired ||
    view.kind !== 'image-gallery' || view.galleryId !== galleryId || view.target !== galleryTarget(model.value) ||
    (!interrupted && view.catalogRetried) || !canOpenGallery(model.value, view.editorTarget)) return
  reconnectGallery(view, model.value, view.revealCurrent, !interrupted)
}
function leaveImageView(restoreFocus = false) {
  const view = galleryView.value
  if (!view) return
  closeAdjustment()
  const forms = editorFormViews()
  const form = forms.at(-1)
  views.value = forms
  if (!importingGalleryFiles.value) galleryApply.value = undefined
  managingGallery.value = false
  galleryReconnectRequired = false
  if (restoreFocus && view) void nextTick(() => {
    if (disposed || activeView.value !== form || galleryTarget(model.value) !== view.target) return
    if (defaultPanel.value) {
      defaultPanel.value.scrollTop = view.scrollTop
      defaultPanel.value.querySelector<HTMLElement>(`[data-image-preview="${view.editorTarget ?? ''}"]`)?.focus({ preventScroll: true })
    }
  })
}
function adjustmentIsCurrent(view: ImageAdjustmentView) {
  return !disposed && !disabled.value && activeView.value === view && view.target === galleryTarget(model.value) &&
    galleryView.value?.galleryId === view.input.galleryId
}
function closeImageDetails(view: ImageDetailsView, restoreFocus = false) {
  if (activeView.value !== view) return
  views.value = views.value.slice(0, -1)
  const form = activeView.value
  if (restoreFocus) void nextTick(() => {
    const panel = defaultPanel.value
    if (!panel || activeView.value !== form || view.target !== galleryTarget(model.value)) return
    panel.scrollTop = view.scrollTop
    const button = panel.querySelector<HTMLElement>(`[data-image-details-shortcut="${view.editorTarget ?? ''}"]:enabled`) ?? panel
    button.focus({ preventScroll: true })
  })
}
function imageDetailsFields(view: ImageDetailsView) {
  const fields = imageStyleRows.value.map(row => String(row.field))
  if (view.editorTarget === 'slot') fields.push(slotBorderDensityField)
  return fields
}
function retireImageDetails(view: ImageDetailsView) {
  const fields = imageDetailsFields(view)
  closeImageDetails(view)
  for (const field of fields) {
    const key = editorFieldKey(field, view.editorTarget)
    cancelDraft(drafts.get(key))
    supersede(field, view.editorTarget)
    latest.delete(key)
  }
}
async function flushImageDetails(view: ImageDetailsView): Promise<string> {
  const pendingCommits = () => [...pending.values()]
    .filter(request => request.imageStyle?.key === view.key && request.imageStyle.phase === 'commit')
    .map(request => request.promise)
  // Receipts can remove pending commands while drafts are settling.
  const inFlight = pendingCommits()
  const settled = await Promise.allSettled(imageDetailsFields(view).map(field =>
    drafts.get(editorFieldKey(field, view.editorTarget))?.flush(true)))
  const results = await Promise.all(new Set([...inFlight, ...pendingCommits()]))
  if (activeView.value !== view) return ''
  const error = settled.flatMap(outcome => outcome.status === 'fulfilled' ? [outcome.value] : [String(outcome.reason)])
    .find(Boolean) || results.find(result => result.error)?.error
  if (error) { notice.value = error; noticeError.value = true }
  return error || ''
}
function submitImageStyle(row: JsonObject, value: unknown, interaction = requestId(), phase: EditorGesturePhase = 'commit') {
  const view = activeView.value
  if (view.kind !== 'image-details' || view.key !== row.imageStyleViewKey || row.target !== view.editorTarget ||
    !imageDetailsIsCurrent(view) || disabled.value ||
    (phase !== 'cancel' && (row.disabled || (row.field === slotBorderDensityField
      ? !imageDetailsDensityRow.value || !rowIsCurrent(row)
      : !imageStyleRows.value.some(field => field.field === row.field))))) return Promise.resolve({})
  const command: JsonObject = { ...context('objectEditor.set', row.field, model.value, view.editorTarget), imageStyleToken: view.imageStyleToken,
    imageStyleGesture: phase, value: imageStyleWireValue(row.field, value), interactionId: interaction }
  if (phase === 'commit') { notice.value = ''; noticeError.value = false }
  const result = track(row.field, command.sequence, view.editorTarget, { imageStyle: { key: view.key, phase } })
  send(command)
  return result
}
function loadImageAdjustment(view: ImageAdjustmentView) {
  if (!adjustmentIsCurrent(view)) return
  clearAdjustmentRequest()
  adjustmentLoadFailed.value = false
  const request = requestId()
  adjustmentRequestId = request
  adjustmentDeadline = setTimeout(() => {
    if (adjustmentRequestId !== request) return
    clearAdjustmentRequest()
    adjustmentRows.value = []
    adjustmentValues.value = undefined
    adjustmentFrame.value = undefined
    adjustmentLoadFailed.value = true
  }, 8000)
  send({ ...context('objectEditor.galleryOffsetGet', 'image.path', model.value, view.editorTarget), requestId: request,
    ...view.input })
}
function showImageAdjustment(view: ImageAdjustmentView) {
  views.value = [...views.value, view]
  loadImageAdjustment(view)
  void nextTick(() => {
    if (activeView.value === view) viewTitle.value?.focus({ preventScroll: true })
  })
}
function openImageAdjustment(entryId: string, preparePreview: () => Promise<GalleryThumbnail | undefined>,
  restoreFocus: () => void) {
  const gallery = activeView.value
  if (gallery.kind !== 'image-gallery' || !canAdjustGalleryImages.value || structuralEditUnavailable.value || applyingGallery.value ||
    managingGallery.value || gallery.target !== galleryTarget(model.value)) return
  showImageAdjustment({ kind: 'image-adjustment', key: `${gallery.galleryId}/${entryId}`, target: gallery.target, editorTarget: gallery.editorTarget,
    input: { galleryId: gallery.galleryId, entryId }, preview: preparePreview(), restoreFocus })
}
async function returnToParentSelection() {
  const target = returnSelectionTarget.value
  if (!target || parentNavigationUnavailable.value) return
  const childScope = scope(model.value)
  const epoch = handoffEpoch
  const visibility = galleryVisibilityEpoch
  const isCurrent = () => !disposed && activeView.value.kind === 'default' && epoch === handoffEpoch &&
    visibility === galleryVisibilityEpoch && !disabled.value && !editor.value.pendingSelection &&
    scope(model.value) === childScope && returnSelectionTarget.value?.kind === target.kind && returnSelectionTarget.value?.id === target.id
  returningToParent.value = true
  try {
    const errors = await Promise.all([...drafts.values()].map(draft => draft.flush()))
    if (!isCurrent()) return
    const error = errors.find(Boolean)
    if (error) { notice.value = error; noticeError.value = true }
    await groupPropertySubmission
    await Promise.all([...pending.values()].map(request => request.promise))
    if (!isCurrent()) return
    const command: JsonObject = { ...context('objectEditor.goBack', '@goBack'), returnTarget: { kind: target.kind, id: target.id } }
    const result = track('@goBack', command.sequence)
    send(command)
    if ((await result).applied) void nextTick(() => {
      if (!disposed && command.session === editor.value.session && activeView.value.kind === 'default' &&
        (scope(model.value) === childScope || (target.kind === 'group' ? editor.value.editGroupId : editor.value.selectionIds?.[0]) === target.id))
        viewTitle.value?.focus({ preventScroll: true })
    })
  } finally { returningToParent.value = false }
}
async function leaveEditorView() {
  const view = activeView.value
  if (view.kind === 'default') {
    if (groupMembersEdit.value) await switchGroupTarget()
    else await returnToParentSelection()
    return
  }
  if (view.kind === 'group-target') { await switchGroupTarget(); return }
  if (view.kind === 'image-gallery') { leaveImageView(true); return }
  if (view.kind === 'image-details') {
    if (leavingDetails.value || transitioning.value || editor.value.pendingSelection) return
    leavingDetails.value = true
    try {
      await flushImageDetails(view)
      closeImageDetails(view, true)
    } finally { leavingDetails.value = false }
    return
  }
  if (view.kind !== 'image-adjustment' || returningToGallery.value || resettingImageAdjustment.value) return
  returningToGallery.value = true
  try {
    await Promise.all(imageOffsetFields.map(field => drafts.get(editorFieldKey(field, view.editorTarget))?.flush()))
    if (activeView.value !== view) return
    closeAdjustment()
    views.value = views.value.slice(0, -1)
    const parent = activeView.value
    void nextTick(() => {
      if (activeView.value === parent && view.target === galleryTarget(model.value)) view.restoreFocus()
    })
  } finally { returningToGallery.value = false }
}
async function submitImageAdjustment(view: ImageAdjustmentView, field: ImageAdjustmentField,
  value: number, interactionId: string, interactionFinished: boolean): Promise<InputCommitResult> {
  if (!adjustmentIsCurrent(view)) return {}
  const command: JsonObject = { ...context('objectEditor.galleryOffsetSet', field, model.value, view.editorTarget), ...view.input,
    value, interactionId, interactionFinished }
  const pendingResult = track(field, command.sequence, view.editorTarget)
  notice.value = ''; noticeError.value = false
  send(command)
  const result = await pendingResult
  if (result.applied && result.value !== undefined && adjustmentIsCurrent(view)) {
    const applied = Number(result.value)
    if (Number.isFinite(applied)) adjustmentValues.value = { ...adjustmentValues.value, [field]: applied }
  }
  return result
}
async function submitActiveImageAdjustment(field: ImageAdjustmentField, value: number, interactionId: string, finished: boolean): Promise<InputCommitResult> {
  const view = activeView.value
  return view.kind === 'image-adjustment' ? submitImageAdjustment(view, field, value, interactionId, finished) : {}
}
async function resetImageAdjustment() {
  const view = activeView.value
  if (view.kind !== 'image-adjustment' || !canResetImageAdjustment.value || !adjustmentIsCurrent(view)) return
  resettingImageAdjustment.value = true
  try {
    const errors = (await Promise.all(imageOffsetFields.map(field => drafts.get(editorFieldKey(field, view.editorTarget))?.flush()))).filter(Boolean)
    if (!adjustmentIsCurrent(view) || structuralEditUnavailable.value) return
    if (errors.length) { notice.value = errors[0]!; noticeError.value = true; return }
    const command: JsonObject = { ...context('objectEditor.galleryOffsetReset', resetImageAdjustmentField, model.value, view.editorTarget),
      ...view.input }
    const outcome = track(resetImageAdjustmentField, command.sequence, view.editorTarget)
    notice.value = ''; noticeError.value = false
    send(command)
    const result = await outcome
    if (result.applied && adjustmentIsCurrent(view) &&
      imageOffsetFields.every(field => Number.isFinite(result.adjustmentValues?.[field])))
      adjustmentValues.value = result.adjustmentValues
  } finally { resettingImageAdjustment.value = false }
}
async function openImage(row: JsonObject, destination: 'gallery' | 'details' = 'gallery') {
  const form = activeView.value
  if (!isEditorFormView(form) || disposed || structuralEditUnavailable.value || resettingImage.value ||
    !rowIsCurrent(row) || (destination === 'gallery' && row.disabled)) return
  if (destination === 'gallery' && !row.imageGalleryAvailable) {
    await pick(row, 'objectEditor.pickFile')
    return
  }
  const target = galleryTarget(model.value)
  const visibilityEpoch = galleryVisibilityEpoch
  const scrollTop = defaultPanel.value?.scrollTop ?? 0
  const imageStyleToken = row.imageStyleToken
  const isCurrent = () => !disposed && galleryTarget(model.value) === target && rowIsCurrent(row) &&
    visibilityEpoch === galleryVisibilityEpoch &&
    activeView.value === form && !disabled.value && !transitioning.value && !historyShortcutActive.value &&
    !editor.value.pendingSelection &&
    (destination === 'details' ? canEditImageStyle(model.value, imageStyleToken, row.target) :
      canOpenGallery(model.value, row.target))
  if (!isCurrent()) return
  componentMenuOpen.value = false
  openingImageView.value = true
  try {
    const errors = (await Promise.all([...drafts.values()].map(draft => draft.flush()))).filter(Boolean)
    if (!isCurrent()) return
    if (errors.length) { notice.value = errors[0]!; noticeError.value = true; return }
    const results = await Promise.all([...pending.values()].map(request => request.promise))
    if (!isCurrent() || results.some(result => result.error)) return
    notice.value = ''; noticeError.value = false
    if (destination === 'details') {
      const view: ImageDetailsView = { kind: 'image-details', key: requestId(), target, editorTarget: row.target, imageStyleToken, scrollTop }
      views.value = [...views.value, view]
      void nextTick(() => { if (imageDetailsIsCurrent(view)) viewTitle.value?.focus({ preventScroll: true }) })
      return
    }
    const id = requestId()
    views.value = [...views.value, { kind: 'image-gallery', id, galleryId: id, target, editorTarget: row.target, scrollTop,
      selection: gallerySelection(model.value), revealCurrent: true, slotOnly: row.slotImageGallery === true,
      context: context('objectEditor.galleryOpen', row.field, model.value, row.target) }]
    void nextTick(() => viewTitle.value?.focus({ preventScroll: true }))
  } finally { openingImageView.value = false }
}
async function applyGalleryImage(entryId?: string) {
  const view = activeView.value
  if (view.kind !== 'image-gallery' || disabled.value || transitioning.value || historyShortcutActive.value || managingGallery.value ||
    importingGalleryFiles.value || editor.value.pendingSelection || view.target !== galleryTarget(model.value)) return
  const previous = galleryApply.value
  if (previous?.galleryId === view.galleryId && (entryId === undefined || previous.entryId === entryId)) return
  const row = imageRow(view.editorTarget)
  if (!row?.imageGalleryAvailable || row.disabled || !rowIsCurrent(row) || (view.slotOnly && entryId === undefined)) return
  const attempt = { galleryId: view.galleryId, entryId }
  galleryApply.value = attempt
  try {
    if (entryId !== undefined) {
      const command: JsonObject = { ...context('objectEditor.galleryApply', row.field, model.value, row.target),
        galleryId: view.galleryId, entryId, interactionId: requestId() }
      notice.value = ''; noticeError.value = false
      latest.delete(rowKey(row))
      const committed = track(row.field, command.sequence, row.target)
      send(command)
      await committed
      return
    }
    const result = await pick(row, 'objectEditor.pickFile', undefined, view.galleryId)
    const current = activeView.value
    if (result.applied && result.galleryImportAdded !== false && current.kind === 'image-gallery' && !current.slotOnly &&
      !galleryReconnectRequired && !disabled.value && current.target === galleryTarget(model.value))
      reconnectGallery(current, model.value, false)
  } finally {
    if (galleryApply.value === attempt) galleryApply.value = undefined
  }
}
function createItem() {
  if (disposed || structuralEditUnavailable.value ||
    !emptySlot.value || editor.value.canCreateItem !== true) return
  const generation = model.value.scene?.generation
  if (generation === undefined || modelHandoffEpoch.value !== handoffEpoch) return
  const target = editor.value.slotEditor === true ? 'item' : undefined
  const command: JsonObject = { ...context('objectEditor.createItem', '@createItem', model.value, target), expectedGeneration: generation }
  track('@createItem', command.sequence, target)
  notice.value = ''; noticeError.value = false
  send(command)
}
async function addComponent(type: string) {
  const canAdd = () => editor.value.canAddComponents === true &&
    componentOptions.value.some(component => component.key === type && component.disabled === false)
  if (disposed || structuralEditUnavailable.value || !canAdd()) return
  componentMenuOpen.value = false
  const target = scope(model.value)
  const epoch = handoffEpoch
  const isCurrent = () => !disposed && target === scope(model.value) && epoch === handoffEpoch
  addingComponent.value = true
  try {
    const errors = (await Promise.all([...drafts.values()].map(draft => draft.flush()))).filter(Boolean)
    if (!isCurrent()) return
    if (errors.length) { notice.value = errors[0]!; noticeError.value = true; return }
    await Promise.all([...pending.values()].map(request => request.promise))
    if (!isCurrent() || disabled.value || transitioning.value || editor.value.pendingSelection || !canAdd()) return
    const generation = model.value.scene?.generation
    if (generation === undefined || modelHandoffEpoch.value !== handoffEpoch) return
    const command: JsonObject = { ...context('objectEditor.addComponent', '@addComponent'),
      expectedGeneration: generation, component: type }
    const result = track('@addComponent', command.sequence)
    notice.value = ''; noticeError.value = false
    send(command)
    await result
  } finally { addingComponent.value = false }
}

async function switchGroupTarget() {
  const form = activeView.value
  const nativeMembers = commonEdit.value || groupMembersEdit.value
  const membersOpen = groupMembersEdit.value
  const currentScope = () => nativeMembers ? scope(model.value) : groupTargetScope(model.value)
  const target = currentScope()
  if (!isEditorFormView(form) || !target || disposed || switchingGroupTarget.value ||
    (nativeMembers ? form.kind !== 'default' || groupMembersNavigationUnavailable.value ||
      (!membersOpen && (!canEditGroupTarget.value || disabled.value)) : structuralEditUnavailable.value) ||
    historyShortcutActive.value || resettingImage.value) return
  const epoch = handoffEpoch
  const visibility = galleryVisibilityEpoch
  const scrollTop = defaultPanel.value?.scrollTop ?? 0
  const isCurrent = () => !disposed && activeView.value === form && target === currentScope() &&
    epoch === handoffEpoch && visibility === galleryVisibilityEpoch && (membersOpen || !disabled.value) &&
    !transitioning.value && !editor.value.pendingSelection
  switchingGroupTarget.value = true
  try {
    const errors = await Promise.all([...drafts.values()].map(draft => draft.flush()))
    if (!isCurrent()) return
    const error = errors.find(Boolean)
    if (error) { notice.value = error; noticeError.value = true; return }
    const propertyResult = await groupPropertySubmission
    if (!isCurrent() || propertyResult?.error) return
    const results = await Promise.all([...pending.values()].map(request => request.promise))
    if (!isCurrent() || results.some(result => result.error)) return
    if (nativeMembers) {
      if (!membersOpen) groupMembersRootScrollTop = scrollTop
      const field = membersOpen ? '@closeGroupMembers' : '@openGroupMembers'
      const command = context(membersOpen ? 'objectEditor.closeGroupMembers' : 'objectEditor.openGroupMembers', field)
      const result = track(field, command.sequence)
      notice.value = ''; noticeError.value = false
      send(command)
      await result
      return
    }
    if (form.kind === 'group-target') {
      views.value = [defaultView]
      void nextTick(() => {
        if (activeView.value !== defaultView || target !== groupTargetScope(model.value) || !defaultPanel.value) return
        defaultPanel.value.scrollTop = form.rootScrollTop
        defaultPanel.value.querySelector<HTMLElement>('[data-group-target-button]')?.focus({ preventScroll: true })
      })
    } else {
      const view: GroupTargetView = { kind: 'group-target', scope: target, rootScrollTop: scrollTop }
      views.value = [defaultView, view]
      void nextTick(() => {
        if (activeView.value === view) viewTitle.value?.focus({ preventScroll: true })
      })
    }
  } finally { switchingGroupTarget.value = false }
}
async function submitPrefabTypeChange(nextPrefab: string) {
  const targetScope = prefabTypeScope(model.value)
  if (prefabControlsUnavailable.value || !targetScope) return
  const epoch = handoffEpoch
  const visibility = galleryVisibilityEpoch
  const isCurrent = () => {
    if (disposed || disabled.value || transitioning.value || editor.value.pendingSelection || epoch !== handoffEpoch ||
      visibility !== galleryVisibilityEpoch || activeView.value.kind !== 'default' ||
      targetScope !== prefabTypeScope(model.value)) return false
    const choices = groupPrefab.value
    return choices?.prefabId !== nextPrefab && choices?.options.some(option => option.id === nextPrefab)
  }
  if (!isCurrent()) return
  editingPrefabType.value = true
  try {
    const draftsSettled = await Promise.allSettled([...drafts.values()].map(async draft => draft.flush()))
    if (!isCurrent()) return
    const error = draftsSettled.map(result => {
      if (result.status === 'fulfilled') return result.value
      window.reportError(result.reason)
      return tr('편집 중인 값을 적용하지 못했습니다.', 'The pending edit could not be applied.')
    }).find(Boolean)
    if (error) { notice.value = error; noticeError.value = true; return }
    const groupResult = await groupPropertySubmission
    if (groupResult?.error || !isCurrent()) return
    const results = await Promise.all([...pending.values()].map(request => request.promise))
    if (!isCurrent() || results.some(result => result.error)) return
    const expectedGeneration = model.value.scene?.generation
    if (expectedGeneration === undefined || modelHandoffEpoch.value !== epoch) return
    const command: JsonObject = { ...context('objectEditor.set', groupPrefabTypeField), value: nextPrefab,
      expectedGeneration, interactionId: requestId() }
    const result = track(groupPrefabTypeField, command.sequence)
    notice.value = ''; noticeError.value = false
    send(command)
    await result
  } catch (error) {
    supersede(groupPrefabTypeField)
    if (isCurrent()) {
      notice.value = tr('객체 유형을 변경하지 못했습니다.', 'The object type could not be changed.')
      noticeError.value = true
    }
    window.reportError(error)
  } finally { editingPrefabType.value = false }
}

provide(objectEditorControls, {
  clientId, korean, translate: tr, disabled, structuralEditUnavailable, transitioning,
  selectionPending: computed(() => !!editor.value.pendingSelection), historyPending: historyShortcutActive,
  sectionClipboard: {
    unavailable: sectionClipboardUnavailable,
    scope: sectionClipboardScope, generation: computed(() => model.value.scene?.generation),
    query: querySectionClipboard, submit: submitSectionClipboard,
  },
  sizeModeRow,
  owner, rowValue, mixed, transformPreview, canvasBaseGeneration, rememberDraft, submit, submitSizePercent, submitRotation,
  settlePlacement,
  pickLaunchTarget: (row, type, restoreFocus) => type === 'application'
    ? openAppPicker(row, restoreFocus) : pick(row, 'objectEditor.pickTarget', type),
  imageRow, previewContext, previewRequestWindow, hostVisible, resettingImage, openImage, submitImageStyle, resetSize, resetImageOverride,
  emptySlot, createInAsset: computed(() => editor.value.createInAsset === true),
  canCreateItem: computed(() => editor.value.canCreateItem === true), createItem,
  componentMenuOpen, componentOptions, canAddComponents: computed(() => editor.value.canAddComponents === true),
  componentLabel, addComponent,
  adjustmentPreview: computed(() => {
    const view = activeView.value
    return view.kind === 'image-adjustment' ? { key: view.key, thumbnail: view.preview } : undefined
  }),
  adjustmentFrame, adjustmentValue: field => adjustmentValues.value?.[field], adjustmentPreviewValue, updateAdjustmentDraft,
  adjustmentDisabled: computed(() => disabled.value || transitioning.value || !!editor.value.pendingSelection ||
    returningToGallery.value || resettingImageAdjustment.value),
  submitAdjustment: submitActiveImageAdjustment, canResetAdjustment: canResetImageAdjustment,
  resettingAdjustment: resettingImageAdjustment, resetAdjustment: resetImageAdjustment,
})

function applyAcks(snapshot: JsonObject, previousScope?: JsonObject) {
  if (!pending.size && !latest.size) return
  const view = snapshot.objectEditor || {}
  // A structural edit can publish its receipt with the model that retires its input scope.
  const receiptScope = previousScope ? { ...snapshot, objectEditor: { ...view,
    session: previousScope.session, targetVersion: previousScope.targetVersion } } : snapshot
  const acknowledgements = pending.size ? objectEditorAcknowledgements(receiptScope, clientId) : []
  for (const ack of acknowledgements) {
    const key = String(ack.sequence)
    const request = pending.get(key)
    if (!request || request.field !== ack.field || request.target !== ack.target) continue
    if (!['applied', 'rejected', 'canceled', 'superseded'].includes(ack.status)) continue
    if (ack.status === 'applied' &&
      ((request.field === '@openGroupMembers' && view.editScope !== 'groupMembers') ||
        (request.field === '@closeGroupMembers' && view.editScope === 'groupMembers'))) continue
    pending.delete(key)
    if (request.imageStyle) {
      if (ack.status === 'rejected') {
        const error = String(ack.error || tr('이미지 상세 설정을 적용하지 못했습니다.', 'The image setting could not be applied.'))
        if (request.imageStyle.phase !== 'preview') { notice.value = error; noticeError.value = true }
        request.resolve({ error })
      } else request.resolve({ applied: ack.status === 'applied', value: imageStyleAcknowledgedValue(request.field, ack.value) })
      continue
    }
    if (request.transient) {
      request.resolve(ack.status === 'rejected' && ack.restoreValue !== true
        ? { error: String(ack.error || tr('미리보기를 적용하지 못했습니다.', 'The preview could not be applied.')) }
        : { applied: ack.status === 'applied' })
      continue
    }
    const fieldKey = editorFieldKey(request.field, request.target, request.groupTargetTransform)
    const current = latest.get(fieldKey)
    const latestRequest = !current || compareWireUnsigned(key, current.sequence) >= 0
    if (ack.status === 'rejected') {
      if (latestRequest) latest.delete(fieldKey)
      if (ack.restoreValue === true) { request.resolve({ restoreValue: true }); continue }
      const error = String(ack.error || tr('값을 적용하지 못했습니다.', 'The value could not be applied.'))
      if (latestRequest && !request.appPicker) { notice.value = error; noticeError.value = true }
      request.resolve({ error })
    } else if (ack.status === 'applied') {
      if (request.field === resetImageAdjustmentField) {
        request.resolve({ applied: true, adjustmentValues: ack.value })
        continue
      }
      if (request.field === groupPrefabTypeField || isSizeModeField(request.field)) {
        request.resolve({ applied: true })
        continue
      }
      const transformRows = request.groupTargetTransform ? view.groupTargetTransformRows : view.transformRows
      const transformRow = transformRows?.find((row: JsonObject) => rowKey(row) === fieldKey)
      const newerTransform = transformRow && ack.acceptedGeneration !== undefined &&
        compareWireUnsigned(transformModelGeneration, ack.acceptedGeneration) > 0
      const value = newerTransform ? transformRow.value : ack.value
      const mixedTransform = value === null && transformRow?.mixed
      if (latestRequest && (newerTransform || mixedTransform)) latest.delete(fieldKey)
      else if (latestRequest && ack.value !== undefined && request.field !== '@resetSize' &&
        (!isImageAdjustmentField(request.field) || current))
        latest.set(fieldKey, { sequence: key, value: ack.value,
          acceptedGeneration: ack.acceptedGeneration === undefined ? undefined : String(ack.acceptedGeneration) })
      const formatted = mixedTransform ? '' : typeof value === 'string' || typeof value === 'number' ? String(value) : undefined
      request.resolve({ applied: true, value: formatted, galleryImportAdded: ack.galleryImportAdded })
    } else {
      if (current?.sequence === key) latest.delete(fieldKey)
      request.resolve({})
    }
  }
  if (!latest.size) return
  for (const row of [...(view.rows || []), ...(view.transformRows || []), ...(view.groupTargetTransformRows || [])]) {
    const fieldKey = rowKey(row)
    const intent = latest.get(fieldKey)
    if (!intent || pending.has(intent.sequence)) continue
    const newerTransform = publishedTransformRows.value.has(fieldKey) && intent.acceptedGeneration !== undefined &&
      compareWireUnsigned(transformModelGeneration, intent.acceptedGeneration) > 0
    if (newerTransform || (!row.mixed && JSON.stringify(row.value) === JSON.stringify(intent.value))) latest.delete(fieldKey)
  }
}
function finishPending(error = '') {
  for (const request of pending.values()) request.resolve(error ? { error } : {})
  pending.clear(); latest.clear()
}
function editsLocalText(target: EventTarget | null) {
  if (!(target instanceof HTMLElement)) return false
  if (target.isContentEditable) return true
  if (target instanceof HTMLTextAreaElement) return !target.readOnly && !target.disabled
  if (!(target instanceof HTMLInputElement) || target.readOnly || target.disabled) return false
  if (target.closest('[data-editor-step-control]')) return !!target.closest('[data-editor-local-history]')
  return ['text', 'search', 'url', 'tel', 'email', 'password', 'number'].includes(target.type)
}
const historyInputs: boolean[] = []
function drainHistoryInputs() {
  if (disposed || historyShortcutActive.value || historyUnavailable.value) return
  const redo = historyInputs.shift()
  if (redo !== undefined) void applyHistory(redo)
}
function runHistory(redo: boolean) {
  if (historyUnavailable.value && !historyShortcutActive.value) return
  historyInputs.push(redo)
  drainHistoryInputs()
}
watch(historyUnavailable, blocked => { if (!blocked) drainHistoryInputs() })
async function applyHistory(redo: boolean) {
  const target = scope(model.value)
  const selection = displaySelectionScope(model.value)
  const epoch = handoffEpoch
  historyShortcutActive.value = true
  try {
    // The last drag value may still be waiting to cross the bridge.
    const view = activeView.value
    const fields = view.kind === 'image-adjustment'
      ? imageOffsetFields.map(field => editorFieldKey(field, view.editorTarget))
      : [...formTransformRows.value.map(rowKey), ...editorRows.value
        .filter(row => row.commitSteps === true || isImageAdjustmentField(row.field)).map(rowKey)]
    if (view.kind === 'image-details') {
      if (await flushImageDetails(view)) return
    } else {
      const rotationFields = new Set(formTransformRows.value.filter(row => row.rotationPreview === true).map(rowKey))
      await Promise.all(fields.map(field => rotationFields.has(field) ?
        drafts.get(field)?.discardTransform?.() : drafts.get(field)?.settleTransform?.()))
    }
    if (groupPrefab.value) await groupPropertySubmission
    if (disposed || disabled.value || editor.value.pendingSelection || epoch !== handoffEpoch ||
      target !== scope(model.value) || selection !== displaySelectionScope(model.value)) return
    const command = context('objectEditor.history', '@history')
    command.direction = redo ? 'redo' : 'undo'
    const outcome = track('@history', command.sequence)
    notice.value = ''; noticeError.value = false
    send(command)
    const result = await outcome
    const current = activeView.value
    if (result.applied && current.kind === 'image-adjustment') loadImageAdjustment(current)
  } finally {
    historyShortcutActive.value = false
    drainHistoryInputs()
  }
}
function isHistoryShortcut(event: KeyboardEvent) {
  return !event.isComposing && event.keyCode !== 229 && event.ctrlKey && !event.altKey && !event.metaKey &&
    event.key.toLowerCase() === 'z' && !editsLocalText(event.target) &&
    !(event.target instanceof Element && event.target.closest('[role="dialog"][aria-modal="true"]'))
}
function holdHistoryInput(event: Event) {
  const detailsBusy = activeView.value.kind === 'image-details' &&
    (transitioning.value || leavingDetails.value || !!editor.value.pendingSelection)
  if ((!historyShortcutActive.value && !detailsBusy) ||
    (event instanceof KeyboardEvent && (event.key === 'Tab' || event.key === 'Escape' || isHistoryShortcut(event))) ||
    !(event.target instanceof Element) || !event.target.closest('[data-editor-history-controls]')) return
  event.preventDefault()
  event.stopPropagation()
}
function onEditorKeydown(event: KeyboardEvent) {
  if (event.defaultPrevented || closingEditor.value || appPicker.value) return
  if (isHistoryShortcut(event)) {
    event.preventDefault()
    if (!event.repeat) void runHistory(event.shiftKey)
    return
  }
  if (event.key !== 'Escape' || event.repeat || event.isComposing || event.keyCode === 229 ||
    event.altKey || event.ctrlKey || event.metaKey || event.shiftKey || !hostVisible.value || !editor.value.session ||
    (event.target instanceof Element && event.target.closest('[role="dialog"], [aria-modal="true"]'))) return
  event.preventDefault()
  if (componentMenuOpen.value || objectResetMenuOpen.value) {
    componentMenuOpen.value = false
    objectResetMenuOpen.value = false
    return
  }
  send(context('objectEditor.escape'))
}
function requestHandoff() {
  if (handoff || !editor.value.pendingSelection?.version || disposed || closingEditor.value) return
  const epoch = handoffEpoch
  let attemptedScope = scope(model.value)
  let attemptedVersion = ''
  let deferredForClose = false
  handoff = (async () => {
    while (!disposed && editor.value.pendingSelection?.version) {
      const target = scope(model.value)
      attemptedScope = target
      const version = String(editor.value.pendingSelection.version)
      attemptedVersion = version
      const captured = context('objectEditor.selectionReady')
      const countFields = new Set(editorRows.value.filter(row => row.groupCountPreview === true).map(rowKey))
      const rotationFields = new Set(formTransformRows.value.filter(row => row.rotationPreview === true).map(rowKey))
      const view = activeView.value
      const detailFields = view.kind === 'image-details'
        ? new Set(imageDetailsFields(view).map(field => editorFieldKey(field, view.editorTarget))) : undefined
      const flushing = [...drafts].map(async ([field, draft]) => {
        if (rotationFields.has(field) && draft.discardTransform) {
          await draft.discardTransform()
          return ''
        }
        if (!countFields.has(field) || !draft.settleTransform) return draft.flush(detailFields?.has(field))
        await draft.settleTransform()
        return ''
      })
      transitioning.value = true
      const settled = await Promise.allSettled(flushing)
      if (disposed || epoch !== handoffEpoch || target !== scope(model.value)) break
      let error = ''
      for (const result of settled) {
        if (result.status === 'fulfilled') error ||= result.value
        else {
          window.reportError(result.reason)
          error ||= tr('이전 객체의 편집 입력을 적용하지 못했습니다.', 'An edit for the previous object could not be applied.')
        }
      }
      if (error) { notice.value = error; noticeError.value = true }
      // File/image preparation may still be applying after its dialog closes.
      // Wait for application acks only; background persistence stays independent.
      await Promise.all([...pending.values()].map(request => request.promise))
      if (disposed || epoch !== handoffEpoch || target !== scope(model.value)) break
      if (closingEditor.value) { deferredForClose = true; break }
      if (version !== String(editor.value.pendingSelection?.version)) continue
      send({ ...captured, pendingVersion: version })
      break
    }
  })().finally(() => {
    handoff = undefined; transitioning.value = false
    if (!disposed && modelHandoffEpoch.value === handoffEpoch && editor.value.pendingSelection?.version &&
      (deferredForClose || epoch !== handoffEpoch || attemptedScope !== scope(model.value) ||
        attemptedVersion !== String(editor.value.pendingSelection.version))) requestHandoff()
  })
}
function applyCanvasTransformPreview(message: JsonObject) {
  const { scene, objectEditor: view } = model.value
  if (typeof message.serial !== 'string' || !/^\d+$/.test(message.serial) ||
    compareWireUnsigned(message.serial, transformPreviewSerial) <= 0) return
  transformPreviewSerial = message.serial
  if (!hostVisible.value || !view?.session || message.sceneId !== scene?.sceneId ||
    message.epoch !== String(scene?.epoch) || message.session !== view.session ||
    message.targetVersion !== String(view.targetVersion) || message.generation !== acceptedGeneration(model.value) ||
    !Array.isArray(message.selectionIds) || !Array.isArray(view.selectionIds) ||
    message.selectionIds.length !== view.selectionIds.length ||
    !view.selectionIds.every((id: unknown, index: number) => String(id) === message.selectionIds[index])) return
  if (message.rows === null) { canvasTransformPreview.clear(); return }
  if (!Array.isArray(message.rows) || view.pendingSelection || view.waitingForBindings ||
    view.ready === false || view.emptyView === 'readOnly') return
  const next = new Map<string, CanvasTransformPreview>()
  for (const row of message.rows) {
    if (typeof row?.field !== 'string' || typeof row.mixed !== 'boolean') continue
    const key = rowKey(row)
    const field = publishedTransformRows.value.get(key)
    if (!field) continue
    const value = row.value
    const valid = row.mixed ? value === null : field.kind === 'ratio'
      ? Number.isFinite(value?.width) && Number.isFinite(value?.height) : Number.isFinite(value)
    if (valid) next.set(key, { value, mixed: row.mixed })
  }
  for (const key of canvasTransformPreview.keys()) if (!next.has(key)) canvasTransformPreview.delete(key)
  for (const [key, row] of next) {
    const previous = canvasTransformPreview.get(key)
    const before = previous?.value
    const after = row.value
    const sameValue = before === after || (before && after && typeof before === 'object' && typeof after === 'object' &&
      before.width === after.width && before.height === after.height)
    if (previous?.mixed !== row.mixed || !sameValue)
      canvasTransformPreview.set(key, row)
  }
}
function hostMessage(event: MessageEvent) {
  if (event.data?.kind === 'objectEditorCloseRequested') {
    closeAppPicker(false)
    if (!closingEditor.value) closeContext = { token: event.data.closeToken, command: context('objectEditor.closeReady') }
    void closeHandshake.request(event.data)
    return
  }
  if (event.data?.kind === 'objectEditorCloseCanceled') {
    closeHandshake.settled(event.data)
    if (!closingEditor.value) { closeContext = undefined; requestHandoff() }
    return
  }
  if (event.data?.kind === 'objectEditorTransformPreview') { applyCanvasTransformPreview(event.data); return }
  if (event.data?.kind === 'objectEditorSectionClipboard') {
    const reply = event.data
    if (typeof reply.sequence !== 'string' || (reply.clientId !== undefined && reply.clientId !== clientId)) return
    const request = sectionClipboardRequests.get(reply.sequence)
    if (!request) return
    if (reply.status === 'processing') clearTimeout(request.deadline)
    else finishClipboardRequest(reply.sequence, reply)
    return
  }
  if (event.data?.kind === 'objectEditorGalleryOffset') {
    const view = activeView.value
    const reply = event.data
    if (view.kind !== 'image-adjustment' || !adjustmentIsCurrent(view) ||
      !adjustmentRequestId || reply.requestId !== adjustmentRequestId) return
    const input = view.input
    if (reply.galleryId !== input.galleryId || reply.entryId !== input.entryId) return
    clearAdjustmentRequest()
    const values = reply.values
    const fields: ImageAdjustmentRow[] = reply.status === 'ok' && Array.isArray(reply.fields) ? imageOffsetFields.flatMap(field => {
      const row = reply.fields.find((item: JsonObject) => item?.field === field)
      return row && Number.isFinite(values?.[field]) ? [{ ...row, field, target: view.editorTarget }] : []
    }) : []
    adjustmentRows.value = fields
    const frame = reply.previewFrame
    adjustmentFrame.value = fields.length && Number.isFinite(frame?.width) && frame.width > 0 &&
      Number.isFinite(frame.height) && frame.height > 0 && Number.isFinite(frame.rotation) ? frame : undefined
    if (!fields.length) {
      adjustmentValues.value = undefined
      adjustmentLoadFailed.value = true
    } else adjustmentValues.value = values
    return
  }
  if (event.data?.kind === 'objectEditorVisibility') {
    hostVisible.value = event.data.visible === true
    if (!hostVisible.value) {
      closeAppPicker(false)
      canvasTransformPreview.clear()
      cancelClipboardRequests()
      historyInputs.length = 0
      ++galleryVisibilityEpoch
      leaveImageView()
      const active = activeView.value
      if (active.kind === 'image-details') retireImageDetails(active)
    }
    return
  }
  if (event.data?.kind !== 'hidden') return
  closeHandshake.cancel(false)
  closeContext = undefined
  canvasTransformPreview.clear()
  cancelClipboardRequests()
  historyInputs.length = 0
  hostVisible.value = false
  closeAppPicker(false)
  ++galleryVisibilityEpoch
  leaveImageView()
  if (event.data.clearGalleryCache === true) galleryCache.clear()
  views.value = [defaultView]
  componentMenuOpen.value = false
  ++handoffEpoch
  for (const draft of drafts.values()) cancelDraft(draft)
  finishPending(); transitioning.value = false
}
function retry() { send(context('objectEditor.retrySave')) }
onMounted(() => {
  window.addEventListener('keydown', onEditorKeydown)
  stopHostMessages = listenNativeMessages(hostMessage)
  stop = listen(snapshot => {
    const sceneChanged = snapshot.scene?.sceneId !== model.value.scene?.sceneId ||
      String(snapshot.scene?.epoch) !== String(model.value.scene?.epoch)
    if (sceneChanged) historyInputs.length = 0
    const nextScope = scope(snapshot)
    const incoming = snapshot.objectEditor
    const previousEditor = toRaw(model.value).objectEditor
    const sameSelection = editorSelectionScope(snapshot) === editorSelectionScope(model.value)
    const membersChanged = sameSelection && groupMembersEdit.value !== (incoming?.editScope === 'groupMembers')
    const closeScopeChanged = lastScope !== nextScope || displaySelectionScope(snapshot) !== displaySelectionScope(model.value)
    const continueClose = closingEditor.value && closeScopeChanged && !sceneChanged && !incoming?.pendingSelection &&
      incoming?.session === previousEditor?.session && closeHandshake.followTargetChange()
    if (closingEditor.value && (sceneChanged || (closeScopeChanged && !continueClose)))
      closeHandshake.cancel()
    if (incoming?.transformRows !== previousEditor?.transformRows ||
      incoming?.groupTargetTransformRows !== previousEditor?.groupTargetTransformRows)
      transformModelGeneration = acceptedGeneration(snapshot)
    if (canvasTransformPreview.size && (sceneChanged || lastScope !== nextScope || incoming?.pendingSelection ||
      incoming?.waitingForBindings || incoming?.ready === false || incoming?.emptyView === 'readOnly' ||
      acceptedGeneration(snapshot) !== acceptedGeneration(model.value) ||
      displaySelectionScope(snapshot) !== displaySelectionScope(model.value))) canvasTransformPreview.clear()
    if (sceneChanged) galleryCache.clear()
    const pendingSelectionChanged = incoming?.pendingSelection !== previousEditor?.pendingSelection
    const active = activeView.value
    if (active.kind === 'image-details' && (incoming?.emptyView === 'readOnly' ||
      (!incoming?.pendingSelection && !incoming?.waitingForBindings && incoming?.ready !== false &&
        !imageDetailsIsCurrent(active, snapshot)))) retireImageDetails(active)
    const groupTarget = groupTargetView.value
    if (groupTarget && (incoming?.emptyView === 'readOnly' ||
      (!incoming?.pendingSelection && !incoming?.waitingForBindings && incoming?.ready !== false &&
        groupTarget.scope !== groupTargetScope(snapshot)))) {
      leaveImageView()
      views.value = [defaultView]
    } else if (groupTarget && groupPrefab.value && incoming?.objectGroupPrefab &&
      groupPrefab.value.prefabId !== incoming.objectGroupPrefab.prefabId) leaveImageView()
    const view = galleryView.value
    if (incoming?.emptyView === 'readOnly') leaveImageView()
    else if (view) {
      if (view.context.session !== incoming?.session || view.context.sceneId !== snapshot.scene?.sceneId ||
        String(view.context.targetEpoch) !== String(snapshot.scene?.epoch))
        leaveImageView()
      else if (incoming?.pendingSelection || incoming?.waitingForBindings) galleryReconnectRequired = true
      else if (incoming?.ready !== false && (galleryReconnectRequired || view.target !== galleryTarget(snapshot))) {
        if (canOpenGallery(snapshot, view.editorTarget)) reconnectGallery(view, snapshot, view.selection !== gallerySelection(snapshot))
        else leaveImageView()
      }
    }
    if (lastScope !== nextScope || snapshot.objectEditor?.pendingSelection) componentMenuOpen.value = false
    if (lastScope && lastScope !== nextScope) {
      if (continueClose) applyAcks(snapshot, previousEditor)
      for (const draft of drafts.values()) cancelDraft(draft)
      finishPending(continueClose ? tr('편집 중인 값을 적용하지 못했습니다.', 'The pending edit could not be applied.') : '')
      notice.value = ''; noticeError.value = false
    } else if (incoming !== previousEditor && displaySelectionScope(model.value) !== displaySelectionScope(snapshot)) {
      // A moved Item retains its edits when only the selected Slot changes.
      const previousRows = [...transformRows.value, ...groupTargetTransformRows.value, ...editorRows.value]
      for (const row of previousRows.filter(row => row.selectionScope !== undefined)) {
        cancelDraft(drafts.get(rowKey(row)))
        supersede(row.field, row.target, row.groupTargetTransform)
        latest.delete(rowKey(row))
      }
      for (const request of pending.values()) if (request.target === 'slot')
        supersede(request.field, request.target, request.groupTargetTransform)
    } else if (incoming !== previousEditor && groupPrefab.value && (groupPrefab.value.prefabId !== incoming?.objectGroupPrefab?.prefabId ||
      gallerySelection(model.value) !== gallerySelection(snapshot))) {
      const templateRows = [...editorRows.value.filter(row => !String(row.field).startsWith('objectGroup.')),
        ...transformRows.value.filter(row => row.liveTemplateSize), ...groupTargetTransformRows.value.filter(row => row.groupTargetTransform)]
      for (const row of templateRows) {
        cancelDraft(drafts.get(rowKey(row)))
        supersede(row.field, row.target, row.groupTargetTransform)
        latest.delete(rowKey(row))
      }
    }
    for (const row of transformRows.value) {
      if (!isSizeModeField(row.field) || incoming?.transformRows?.some((next: JsonObject) =>
        rowKey(next) === rowKey(row) && !next.disabled && next.sizeBasisToken === row.sizeBasisToken)) continue
      cancelDraft(drafts.get(rowKey(row)))
      supersede(row.field, row.target)
    }
    lastScope = nextScope
    modelHandoffEpoch.value = handoffEpoch
    model.value = snapshot
    connected.value = true
    applyAcks(snapshot)
    if (membersChanged) void nextTick(() => {
      if (disposed || nextScope !== scope(model.value) || activeView.value !== defaultView) return
      if (groupMembersEdit.value) viewTitle.value?.focus({ preventScroll: true })
      else if (defaultPanel.value) {
        defaultPanel.value.scrollTop = groupMembersRootScrollTop
        defaultPanel.value.querySelector<HTMLElement>('[data-group-target-button]')?.focus({ preventScroll: true })
      }
    })
    // A status patch retains the last selection. A new native model can reassert it.
    if (pendingSelectionChanged) requestHandoff()
    presentNative(snapshot)
  })
  send({ action: 'ui.ready' })
})
onBeforeUnmount(() => {
  disposed = true
  closeAppPicker(false)
  closeHandshake.cancel(false)
  cancelClipboardRequests()
  galleryCache.clear()
  clearAdjustmentRequest()
  stop?.(); finishPending()
  window.removeEventListener('keydown', onEditorKeydown)
  stopHostMessages?.()
})
</script>

<template>
  <UiProvider :settings="settings">
    <div class="object-editor" :inert="closingEditor || !!appPicker || undefined"
      @keydown.capture="holdHistoryInput" @pointerdown.capture="holdHistoryInput"
      @mousedown.capture="holdHistoryInput" @touchstart.capture="holdHistoryInput" @wheel.capture="holdHistoryInput">
      <header class="object-editor-view-header" :class="{ 'object-editor-view-header--with-reset': showObjectReset }">
        <AButton v-if="activeView.kind !== 'default' || groupMembersEdit || returnSelectionTarget" type="text" shape="circle"
          class="object-editor-header-button preference-icon-action"
          :aria-label="tr('뒤로가기', 'Back')"
          :disabled="sectionClipboardBusy || applyingGallery || managingGallery || returningToGallery || resettingImageAdjustment || switchingGroupTarget ||
            leavingDetails || (activeView.kind === 'image-details' && (transitioning || !!editor.pendingSelection || historyShortcutActive)) ||
            (activeView.kind === 'default' && (groupMembersEdit ? groupMembersNavigationUnavailable : parentNavigationUnavailable))"
          @click="leaveEditorView">
          <template #icon><span class="object-editor-back-icon i-lucide:arrow-left" aria-hidden="true" /></template>
        </AButton>
        <h1 id="object-editor-view-title" ref="viewTitle" tabindex="-1">{{ viewTitles[activeView.kind] }}</h1>
        <div v-if="!readOnly" class="object-editor-header-actions">
          <ADropdown v-if="showObjectReset" v-model:open="objectResetMenuOpen" :trigger="['click']"
            :disabled="sectionClipboardUnavailable" placement="bottomRight" autofocus>
            <AButton type="text" class="object-editor-header-more object-editor-header-button preference-icon-action"
              :aria-label="tr('객체 더보기', 'More object options')"
              :title="tr('객체 더보기', 'More object options')" aria-haspopup="menu" :aria-expanded="objectResetMenuOpen"
              :disabled="sectionClipboardUnavailable">
              <template #icon><span class="object-editor-header-more-icon i-lucide:ellipsis" aria-hidden="true" /></template>
            </AButton>
            <template #overlay>
              <AMenu @click="resetObject">
                <AMenuItem key="resetObject">{{ tr('객체 초기화', 'Reset object') }}</AMenuItem>
              </AMenu>
            </template>
          </ADropdown>
          <div class="object-editor-history-actions" role="group" :aria-label="tr('편집 이력', 'Edit history')">
            <AButton type="text" class="object-editor-history-button" :aria-label="tr('실행 취소', 'Undo')"
              :title="tr('실행 취소 (Ctrl+Z)', 'Undo (Ctrl+Z)')"
              aria-keyshortcuts="Control+Z" :disabled="historyUnavailable || history?.canUndo !== true" @click="runHistory(false)">
              <template #icon><span class="object-editor-history-icon i-lucide:undo-2" aria-hidden="true" /></template>
            </AButton>
            <AButton type="text" class="object-editor-history-button" :aria-label="tr('다시 실행', 'Redo')"
              :title="tr('다시 실행 (Ctrl+Shift+Z)', 'Redo (Ctrl+Shift+Z)')"
              aria-keyshortcuts="Control+Shift+Z" :disabled="historyUnavailable || history?.canRedo !== true" @click="runHistory(true)">
              <template #icon><span class="object-editor-history-icon i-lucide:redo-2" aria-hidden="true" /></template>
            </AButton>
          </div>
        </div>
      </header>
      <main v-if="isEditorFormView(activeView)" class="object-editor-content"
        :inert="sectionClipboardSubmitting || transitioning || openingImageView || editingPrefabType || switchingGroupTarget || returningToParent || undefined"
        :aria-busy="sectionClipboardSubmitting || editingPrefabType || switchingGroupTarget || returningToParent || undefined"
        :aria-label="commonEdit ? commonTitle : undefined"
        :aria-labelledby="commonEdit ? undefined : 'object-editor-view-title'">
        <div :key="`${editor.session}-${activeView.kind}-${editor.editScope ?? ''}`" ref="defaultPanel" class="object-editor-panels" tabindex="-1"
          :class="{ 'object-editor-panels-empty': connected && !viewSections.length }">
          <ObjectEditorSectionBar :scroll-area="defaultPanel" :sections="connected ? viewSections : []"
            :collapse-label="tr('접기', 'Collapse')" :expand-label="tr('펼치기', 'Expand')"
            @toggle="setComponentExpanded">
            <template #headingActions="{ id, label }">
              <ObjectEditorSectionClipboardMenu v-if="!commonEdit || id !== 'group-prefab/properties'"
                :key="id" :label="label" :items="viewSectionsById.get(id)?.items"
                :rows="id === 'group-prefab/properties' ? groupClipboardRows : undefined"
                :item-section="slotItemSections.has(id)" surface="editor" />
            </template>
          </ObjectEditorSectionBar>
          <p v-if="!connected" class="object-editor-empty">{{ tr('연결 중…', 'Connecting…') }}</p>
          <template v-else-if="viewSections.length">
            <ObjectEditorLayoutSections :sections="viewSections" :group-clipboard-rows="groupClipboardRows"
              :hide-group-properties-clipboard="commonEdit"
              :slot-item-sections="slotItemSections" @toggle="setComponentExpanded">
              <template #group-properties-start="{ panelId }">
                <ObjectEditorGroupPrefabTarget v-if="groupPrefab" :key="editorSelectionScope(model)" :group="groupPrefab"
                  :panel-id="panelId" :disabled="prefabControlsUnavailable" :can-edit="canEditGroupTarget"
                  @choose="submitPrefabTypeChange" @edit="switchGroupTarget" />
              </template>
            </ObjectEditorLayoutSections>

          </template>
          <p v-else class="object-editor-empty object-editor-empty-state">
            {{ tr('편집할 수 없는 객체입니다.', 'This object cannot be edited.') }}
          </p>
        </div>
      </main>
      <div v-if="galleryView" v-show="activeView.kind === 'image-gallery'" class="object-editor-gallery-view">
        <ObjectEditorImageGallery
          v-model:collapsed-folders="collapsedGalleryFolders" v-model:managing="managingGallery"
          v-model:source-filter="gallerySourceFilter"
          :key="galleryView.id" :context="galleryView.context" :gallery-id="galleryView.galleryId" :korean="korean" :gallery-cache="galleryCache"
          :slot-only="slotImageGallery"
          :reveal-current="galleryView.revealCurrent"
          :can-adjust-images="canAdjustGalleryImages"
          :disabled="disabled || transitioning || historyShortcutActive || !!editor.pendingSelection || galleryView.target !== galleryTarget(model) ||
            activeView.kind !== 'image-gallery'"
          :applying="applyingGallery" :pending-entry-id="applyingGallery ? galleryApply?.entryId : undefined"
          @apply="applyGalleryImage" @choose-file="applyGalleryImage()" @adjust="openImageAdjustment"
          @retry-catalog="retryGalleryCatalog" />
      </div>
      <main v-if="activeView.kind === 'image-adjustment'" class="object-editor-content"
        :inert="sectionClipboardSubmitting || undefined" aria-labelledby="object-editor-view-title"
        :aria-busy="sectionClipboardSubmitting || resettingImageAdjustment || (!adjustmentValues && !adjustmentLoadFailed)">
        <div class="object-editor-panels">
          <ObjectEditorLayoutItems v-if="!customAdjustmentSections" :items="defaultEditorActions.adjustmentPreview" adjustment />
          <p v-if="adjustmentLoadFailed" class="object-editor-empty" role="status">
            {{ tr('이미지 세부 조정을 불러올 수 없습니다.', 'Image fine adjustment is unavailable.') }}
          </p>
          <p v-else-if="!adjustmentValues" class="object-editor-empty" role="status">
            {{ tr('불러오는 중…', 'Loading…') }}
          </p>
          <template v-else-if="customAdjustmentSections">
            <ObjectEditorLayoutSections :sections="adjustmentSections" adjustment @toggle="setComponentExpanded" />
            <p v-if="!adjustmentSections.length" class="object-editor-empty">
              {{ tr('공개된 편집 항목이 없습니다.', 'There are no public options to edit.') }}
            </p>
          </template>
          <div v-else class="object-editor-default-adjustment" data-editor-history-controls>
            <div class="object-editor-default-adjustment-menu">
              <ObjectEditorSectionClipboardMenu :label="tr('이미지 세부 조정', 'Image fine adjustment')"
                :items="defaultAdjustmentItems" surface="imageAdjustment" />
            </div>
            <ObjectEditorLayoutItems :items="defaultAdjustmentItems" adjustment />
          </div>
        </div>
      </main>
      <main v-if="activeView.kind === 'image-details'" class="object-editor-content" data-editor-history-controls
        :inert="sectionClipboardSubmitting || undefined" aria-labelledby="object-editor-view-title"
        :aria-busy="sectionClipboardSubmitting || transitioning || leavingDetails || !!editor.pendingSelection">
        <div class="object-editor-panels">
          <ObjectEditorImageDetails :key="activeView.key" :view-key="activeView.key"
            :rows="imageStyleRows" :target="activeView.editorTarget" :leaving="leavingDetails"
            :source-row="imageRow(activeView.editorTarget)" :slot-density-row="imageDetailsDensityRow" />
        </div>
      </main>
      <footer v-if="!readOnly && (selectionCount > 1 || footerError || sectionClipboardNotice)" class="object-editor-footer" role="status">
        <span v-if="editor.editGroupId && selectionCount > 1">{{ tr(`구성원 ${selectionCount}개`, `${selectionCount} group members`) }}</span>
        <span v-else-if="selectionCount > 1">{{ tr(`${selectionCount}개 선택됨.`, `${selectionCount} selected.`) }}</span>
        <div v-if="footerError" class="object-editor-footer-error object-editor-error preference-status-line">
          <span>{{ footerError }}</span>
          <AButton v-if="persistence.phase === 'error'" type="link" size="small" @click="retry">{{ tr('다시 저장', 'Retry save') }}</AButton>
        </div>
        <span v-else-if="sectionClipboardNotice">{{ sectionClipboardNotice }}</span>
      </footer>
    </div>
    <ObjectEditorAppPicker :picker-id="appPicker?.id" :korean="korean"
      :send-command="sendAppPickerCommand" :select="selectAppPicker"
      @close="closeAppPicker()" @after-close="restoreAppPickerFocus" />
  </UiProvider>
</template>

<style scoped>
.object-editor-default-adjustment-menu { display:flex; }
.object-editor { --object-editor-section-heading-height:44px; --object-editor-section-bar-height:calc(var(--object-editor-section-heading-height) + 10px);
  --object-editor-content-inset:var(--preference-content-inset); --object-editor-action-column-gap:14px;
  --object-editor-image-action-height:var(--preference-control-height);
  display:flex; flex-direction:column; width:100%; height:100%; min-height:0; color:var(--ant-color-text); background:var(--ant-color-bg-layout); }
.object-editor-header-button { --preference-icon-action-size:var(--preference-icon-action-toolbar); }
.object-editor-content { display:flex; flex:1; flex-direction:column; min-height:0; overflow:hidden; padding:0 var(--object-editor-content-inset); }
.object-editor-gallery-view { display:flex; flex:1; flex-direction:column; min-height:0; }
.object-editor-view-header { --object-editor-header-actions-width:68px;
  display:grid; flex:none; grid-template-columns:var(--object-editor-header-actions-width) minmax(0,1fr) var(--object-editor-header-actions-width);
  align-items:center; min-height:46px; padding:0 var(--object-editor-content-inset); border-bottom:1px solid var(--ant-color-border-secondary); }
.object-editor-view-header--with-reset { --object-editor-header-actions-width:104px; }
.object-editor-view-header h1 { grid-area:1 / 2; margin:0; overflow:hidden; text-overflow:ellipsis; white-space:nowrap;
  text-align:center; font-size:var(--preference-toolbar-title-size); font-weight:600; }
.object-editor-view-header h1:focus { outline:none; }
.object-editor-back-icon { display:inline-block; width:16px; height:16px; vertical-align:middle; }
.object-editor-header-actions { grid-area:1 / 3; display:flex; gap:4px; justify-content:flex-end; }
.object-editor-header-more-icon { display:block; width:16px; height:16px; }
.object-editor-history-actions { display:flex; gap:4px; }
.object-editor-history-actions > button {
  display:grid; width:var(--preference-icon-action-toolbar); height:var(--preference-icon-action-toolbar); padding:0; place-items:center;
  border:1px solid var(--ant-color-text-quaternary); border-radius:6px;
  background:var(--ant-color-fill-secondary); color:var(--ant-color-text); box-shadow:none;
}
.object-editor-history-actions > button:enabled:hover {
  border-color:var(--ant-color-text-tertiary); background:var(--ant-color-fill);
  color:var(--ant-color-text);
}
.object-editor-history-actions > button:enabled:active {
  --preference-button-shadow:inset 0 1px 2px var(--ant-color-fill-secondary);
  border-color:var(--ant-color-text-secondary); box-shadow:var(--preference-button-shadow);
}
.object-editor-history-actions > button:enabled:focus-visible {
  outline:2px solid var(--ant-color-text-secondary); outline-offset:2px;
}
.object-editor-history-actions > button:disabled {
  border-color:var(--ant-color-border);
  background:transparent; color:var(--ant-color-text-tertiary);
}
.object-editor-history-icon { display:inline-block; width:16px; height:16px; vertical-align:middle; }
.object-editor-panels { --object-editor-section-top-inset:17px; flex:1; min-height:0; overflow-x:hidden; overflow-y:auto; scrollbar-gutter:stable;
  padding:var(--object-editor-section-top-inset) 0 19px; scroll-padding-top:var(--object-editor-section-bar-height); }
.object-editor-panels-empty { display:flex; flex-direction:column; }
.object-editor-panels-empty > :deep(.object-editor-section) { flex:none; }
.object-editor-empty-state { display:flex; flex:1; align-items:center; justify-content:center; text-align:center; }
.object-editor-default-adjustment { display:grid; gap:8px; }
.object-editor-empty { margin:0; color:var(--ant-color-text-secondary); font-size:12px; line-height:1.6; }
.object-editor-footer { display:flex; flex:none; flex-direction:column; align-items:stretch; gap:6px;
  padding:10px var(--object-editor-content-inset); border-top:1px solid var(--ant-color-border-secondary);
  background:var(--ant-color-bg-container); color:var(--ant-color-text-tertiary); font-size:11px; }
.object-editor-footer-error > span { flex:1 1 12rem; min-inline-size:0; }
.object-editor-footer-error > button { flex:none; margin-inline-start:auto; }
.object-editor-error { color:var(--ant-color-error); }
</style>
