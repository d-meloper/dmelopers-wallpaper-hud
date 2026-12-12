<script setup lang="ts">
import { Button as AButton, Checkbox as ACheckbox, Dropdown as ADropdown, Input as AInput, Menu as AMenu, Modal as AModal } from 'ant-design-vue'
import { computed, nextTick, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'
import type { CSSProperties, ObjectDirective } from 'vue'
import type { JsonObject } from '../../../bridge'
import { listenNativeMessages, requestId, send } from '../../../bridge'
import FileDropSurface from '../../../components/file-drop-surface/index.vue'
import { hasDroppedFiles } from '../../../fileTransfer'
import ObjectEditorGalleryFolderActions from './ObjectEditorGalleryFolderActions.vue'
import ObjectEditorSection from '../../editor/components/ObjectEditorSection.vue'
import ObjectEditorSectionBar from '../../editor/components/ObjectEditorSectionBar.vue'
import type { GalleryThumbnail } from './galleryThumbnailCache'
import type { GalleryEntry as Entry, GalleryFolder as Folder, ObjectEditorGalleryCache } from './objectEditorGalleryCache'
import { createGalleryCatalogRequests } from './objectEditorGalleryCatalogRequests'
import type { GallerySourceFilter } from './objectEditorGalleryFilter'
import { gallerySources, matchesGallerySource, setGallerySourceChecked } from './objectEditorGalleryFilter'
import type { GalleryImportResult } from './useGalleryFileImport'
import { galleryImportResults, useGalleryFileImport } from './useGalleryFileImport'

const props = defineProps<{
  context: JsonObject, galleryId: string, korean: boolean, disabled: boolean, applying: boolean,
  revealCurrent: boolean, canAdjustImages: boolean, pendingEntryId?: string,
  slotOnly?: boolean, galleryCache: ObjectEditorGalleryCache,
}>()
const collapsedFolders = defineModel<ReadonlySet<string>>('collapsedFolders', { required: true })
const managing = defineModel<boolean>('managing', { required: true })
const sourceFilter = defineModel<GallerySourceFilter>('sourceFilter', { required: true })
const emit = defineEmits<{ apply: [entryId: string], chooseFile: [], retryCatalog: [galleryId: string, interrupted: boolean],
  adjust: [entryId: string, preparePreview: () => Promise<GalleryThumbnail | undefined>, restoreFocus: () => void] }>()
const tr = (ko: string, en: string) => props.korean ? ko : en
const AMenuItem = AMenu.Item
const ASubMenu = AMenu.SubMenu
const favoritesFolderId = 'favorites'
const importedImagesFolderId = 'custom'
const unfiledFolderId = '@unfiled'
type MutationAction = 'objectEditor.galleryFavorite' | 'objectEditor.galleryMove' | 'objectEditor.galleryDelete' |
  'objectEditor.galleryCreateFolder' | 'objectEditor.galleryRenameFolder' | 'objectEditor.galleryDeleteFolder' |
  'objectEditor.galleryReorderFolder' | 'objectEditor.galleryReorderImage'
type MutationTarget = Entry | Entry[]
type Mutation = { id: string, action: MutationAction, target?: MutationTarget, focus?: HTMLElement, revealAfterMove: boolean }
type DeletePrompt = { target: MutationTarget, affectedCount: number, token: string, focus?: HTMLElement }
type DragSource = { kind: 'image', folderId: string, entry: Entry } | { kind: 'folder', folderId: string }
type DropPosition = 'before' | 'after' | 'swap' | 'append'
type DropTarget = { id: string, side: DropPosition }
type ThumbnailRequest = { id: string, entryId: string, thumbnailKey: string }
const folders = shallowRef<Folder[]>([])
const revealedEntryId = ref('')
const entriesById = computed(() => {
  const entries = new Map<string, Entry>()
  for (const folder of folders.value)
    for (const entry of folder.entries) entries.set(entry.id, entry)
  return entries
})
const sourceMenuOpen = ref(false)
const assetSources = computed(() => [...gallerySources(folders.value.flatMap(folder => folder.entries), props.korean ? '기본' : undefined)]
  .sort(([leftId, left], [rightId, right]) => left.localeCompare(right, props.korean ? 'ko-KR' : 'en-US') || leftId.localeCompare(rightId)))
const importedSourceLabel = computed(() => tr('불러온 이미지', 'Imported images'))
const checkedAssets = computed(() => {
  const filter = sourceFilter.value
  return filter.kind === 'all' ? assetSources.value : assetSources.value.filter(([id]) => filter.assetIds.has(id))
})
const importedChecked = computed(() => sourceFilter.value.kind === 'all' || sourceFilter.value.imported)
const checkedSourceCount = computed(() => checkedAssets.value.length + Number(importedChecked.value))
const allSourcesChecked = computed(() => checkedSourceCount.value === assetSources.value.length + 1)
const someSourcesChecked = computed(() => !allSourcesChecked.value && checkedSourceCount.value > 0)
const filterLabel = computed(() => {
  if (allSourcesChecked.value) return tr('필터', 'Filter')
  const count = checkedSourceCount.value
  if (count === 0) return tr('선택 없음', 'None selected')
  if (count === 1) return importedChecked.value ? importedSourceLabel.value : checkedAssets.value[0]![1]
  return tr(`${count}개 선택`, `${count} selected`)
})
const filterName = computed(() => {
  const name = tr('이미지 출처 필터', 'Image source filter')
  return allSourcesChecked.value ? name : `${name}, ${filterLabel.value}`
})
const visibleFolders = computed<(Folder & { filteredEmpty?: boolean })[]>(() => {
  const filter = sourceFilter.value
  if (props.slotOnly || filter.kind === 'all')
    return folders.value.filter(folder => folder.id !== favoritesFolderId || folder.entries.length > 0)
  return folders.value.flatMap(folder => {
    const entries = folder.entries.filter(entry => entry.id === revealedEntryId.value || matchesGallerySource(entry, filter))
    if (entries.length) return [{ ...folder, entries }]
    return folder.userCreated ? [{ ...folder, entries, filteredEmpty: folder.entries.length > 0 }] : []
  })
})
const hasImages = computed(() => visibleFolders.value.some(folder => folder.entries.length > 0))
const moveFolders = computed(() => folders.value.filter(folder => folder.acceptsImages))
const moveFolderIds = computed(() => new Set(moveFolders.value.map(folder => folder.id)))
const selectedIds = shallowRef<ReadonlySet<string>>(new Set())
const selectedEntries = computed(() => {
  const entries: Entry[] = []
  for (const id of selectedIds.value) {
    const entry = entriesById.value.get(id)
    if (entry) entries.push(entry)
  }
  return entries
})
const selecting = computed(() => selectedEntries.value.length !== 0)
const selectionMoveFolders = computed(() => moveFolders.value.filter(folder =>
  selectedEntries.value.some(entry => entry.folderId !== folder.id)))
const selectionCanDelete = computed(() => selecting.value && selectedEntries.value.every(entry => entry.canDelete))
const selectionMoveMenuOpen = ref(false)
let selectionOrigin: HTMLElement | undefined
let selectionAnchor: { folderId: string, entryId: string } | undefined
const folderLabel = (folder: Folder) => folder.label[props.korean ? 'ko-KR' : 'en-US']
const imageName = (entry: Entry) => entry.label?.[props.korean ? 'ko-KR' : 'en-US'] || entry.name
const imageLabel = (entry: Entry) => entry.sourceAssetName ? `${imageName(entry)} · ${entry.sourceAssetName}` : imageName(entry)
const folderPanels = computed(() => visibleFolders.value.map(folder => ({ ...folder,
  panelId: `image-gallery-${folder.id}`, label: folderLabel(folder), expanded: props.slotOnly || !collapsedFolders.value.has(folder.id),
})))
const openingFolderIds = shallowRef<ReadonlySet<string>>()
const presentedFolders = computed(() => {
  const ids = openingFolderIds.value
  return ids ? folderPanels.value.filter(folder => ids.has(folder.id)) : folderPanels.value
})
const allFoldersExpanded = computed(() => folderPanels.value.every(folder => folder.expanded))
const movableFolderIds = computed(() => visibleFolders.value.filter(folder => folder.canReorder).map(folder => folder.id))
const lastMovableFolder = computed(() => movableFolderIds.value.at(-1))
const currentEntryId = ref('')
const loading = ref(true)
const failed = ref(false)
const showToolbar = computed(() => !props.slotOnly && !failed.value)
const mutationError = ref('')
const deleteError = ref('')
const mutationSyncLost = ref(false)
const mutation = shallowRef<Mutation>()
const deletePrompt = shallowRef<DeletePrompt>()
const deleteCount = computed(() => Array.isArray(deletePrompt.value?.target) ? deletePrompt.value.target.length : 1)
const deleteName = computed(() => {
  const target = deletePrompt.value?.target
  return Array.isArray(target) ? (target.length === 1 ? target[0]?.name : undefined) : target?.name
})
const folderDialog = shallowRef<{ folderId?: string }>()
const folderName = ref('')
const folderError = ref('')
const importedDropRejected = ref(false)
const fileImport = useGalleryFileImport()
const { active: droppingFiles, results: fileImportResults } = fileImport
const droppedFileOverlay = shallowRef<CSSProperties>()
const importedReveal = ref('')
const addedFileCount = computed(() => fileImportResults.value.filter(result => result.status === 'added').length)
const skippedFiles = computed(() => fileImportResults.value.filter(result =>
  result.status === 'duplicate' || result.status === 'failed'))
const importSummary = computed(() => {
  const added = addedFileCount.value
  const skipped = skippedFiles.value.length
  return tr(`${added}개 추가 · ${skipped}개 제외`, `${added} added · ${skipped} skipped`)
})
let fileDragDepth = 0
const choosingFile = computed(() => props.applying && props.pendingEntryId === undefined)
const footerStatus = computed(() => {
  if (choosingFile.value) return { message: tr('이미지를 불러오는 중…', 'Loading image…'), error: false }
  if (droppingFiles.value) return { message: tr('이미지를 보관함에 추가하는 중…', 'Adding images to the library…'), error: false }
  if (mutation.value) return { message: tr('보관함 변경을 적용하는 중…', 'Applying library changes…'), error: false }
  if (importedDropRejected.value) return {
    message: tr('불러온 이미지 폴더로는 옮길 수 없습니다.', 'Images cannot be moved into the Imported images folder.'), error: true,
  }
  if (mutationError.value) return { message: mutationError.value, error: true }
})
const drag = shallowRef<DragSource>()
const dropTarget = shallowRef<DropTarget>()
const folderHeadingDrop = computed(() => {
  const target = dropTarget.value
  return target?.side === 'append' || target?.side === 'swap' ? target.id : undefined
})
const gridColumns = ref(1)
const openMenuKey = ref('')
const tileSubmenuOpen = ref(false)
const targetUnavailable = computed(() => props.disabled || loading.value)
const tileActionDisabled = computed(() => choosingFile.value || droppingFiles.value ||
  mutation.value?.action === 'objectEditor.galleryDelete' || mutationSyncLost.value)
const tileDisabled = computed(() => targetUnavailable.value || tileActionDisabled.value)
const blocked = computed(() => tileDisabled.value || props.applying || !!mutation.value)
const tileSelectionDisabled = computed(() => tileActionDisabled.value || (selecting.value && !!mutation.value))
const selectionDisabled = computed(() => targetUnavailable.value || tileSelectionDisabled.value)
const scrollArea = ref<HTMLElement>()
const displayed = new Map<string, string>()
const thumbnailTiles = new Map<string, Set<HTMLSpanElement>>()
const galleryCache = props.galleryCache
const cache = galleryCache.thumbnails
const registeredTiles = new Set<HTMLElement>()
const nearViewport = new Map<string, Set<HTMLElement>>()
const attempted = new Set<string>()
const overscan = 82
const replyTimeoutMs = 8000
const catalogRequests = createGalleryCatalogRequests(replyTimeoutMs)
const thumbnailRetryDelays = [150, 500, 1500]
const mutationTimeoutMs = 15000
let observedTiles: IntersectionObserver | undefined
let initialScrollObserver: ResizeObserver | undefined
let nextFolderFrame: number | undefined
let openingEntryId = ''
let priorityEntryId = ''
let stopNativeMessages: (() => void) | undefined
let thumbnailDeadline: ReturnType<typeof setTimeout> | undefined
let thumbnailRetryDeadline: ReturnType<typeof setTimeout> | undefined
let thumbnailRetries = 0
let thumbnailRetryEntryId: string | undefined
let mutationDeadline: ReturnType<typeof setTimeout> | undefined
let inFlight: ThumbnailRequest | undefined
let timedOutThumbnail: ThumbnailRequest | undefined
let adjustmentPreview: { entryId: string, resolve: (image?: GalleryThumbnail) => void } | undefined
let focusAfterDelete: HTMLElement | undefined
let dragScrollFrame: number | undefined
let dragScrollStep = 0
let disposed = false

function renderThumbnail(tile: HTMLSpanElement, source?: string) {
  const existing = tile.querySelector('img')
  if (source === undefined) { existing?.remove(); return }
  if (existing) { existing.src = source; return }
  const image = tile.ownerDocument.createElement('img')
  image.alt = ''
  image.decoding = 'async'
  image.draggable = false
  image.src = source
  tile.prepend(image)
}

function setDisplayedThumbnail(id: string, source?: string) {
  if (displayed.get(id) === source) return false
  if (source === undefined) displayed.delete(id)
  else displayed.set(id, source)
  for (const tile of thumbnailTiles.get(id) ?? []) renderThumbnail(tile, source)
  return true
}

// Thumbnail replies update the decorative image for each mounted copy of an entry.
const vGalleryThumbnail: ObjectDirective<HTMLSpanElement, string> = {
  mounted(tile, { value: id }) {
    const copies = thumbnailTiles.get(id)
    if (copies) copies.add(tile)
    else thumbnailTiles.set(id, new Set([tile]))
    const source = displayed.get(id)
    if (source !== undefined) renderThumbnail(tile, source)
  },
  beforeUnmount(tile, { value: id }) {
    const copies = thumbnailTiles.get(id)
    if (copies?.delete(tile) && !copies.size) thumbnailTiles.delete(id)
  },
}

function restoreFocus(target?: HTMLElement) {
  if (disposed) return
  if (target?.isConnected && target.getClientRects().length) target.focus({ preventScroll: true })
  else scrollArea.value?.focus({ preventScroll: true })
}
function beginMutation(action: MutationAction, target: MutationTarget | undefined, fields: JsonObject = {}, focus?: HTMLElement) {
  if (blocked.value || props.slotOnly) return
  openMenuKey.value = ''
  selectionMoveMenuOpen.value = false
  mutationError.value = ''
  importedDropRejected.value = false
  deleteError.value = ''
  folderError.value = ''
  const id = requestId()
  const batch = Array.isArray(target)
  mutation.value = { id, action, target, focus, revealAfterMove: action === 'objectEditor.galleryMove' && !batch && fields.append !== true }
  mutationDeadline = setTimeout(() => {
    if (mutation.value?.id !== id) return
    mutation.value = undefined
    mutationSyncLost.value = true
    dismissDelete()
    folderDialog.value = undefined
    mutationError.value = tr('저장 결과를 확인하지 못했습니다. 이미지 보관함을 다시 열어 확인하세요.',
      'Could not verify the change. Reopen the image library to check the result.')
    if (focus) void nextTick(() => restoreFocus(focus))
  }, mutationTimeoutMs)
  const entries = batch ? { entryIds: target.map(entry => entry.id) } : target ? { entryId: target.id } : {}
  send({ ...props.context, action, galleryId: props.galleryId, ...entries, ...fields, requestId: id })
}
function clearSelection(restore = false) {
  const origin = selectionOrigin
  selectedIds.value = new Set()
  selectionMoveMenuOpen.value = false
  selectionOrigin = undefined
  selectionAnchor = undefined
  if (restore) void nextTick(() => restoreFocus(origin))
}
function addSelectionRange(ids: Set<string>, folderId: string, entryId: string) {
  const anchor = selectionAnchor
  if (anchor?.folderId !== folderId) return false
  const folder = folderPanels.value.find(folder => folder.id === folderId && folder.expanded)
  if (!folder) return false
  const start = folder.entries.findIndex(entry => entry.id === anchor.entryId)
  const end = folder.entries.findIndex(entry => entry.id === entryId)
  if (start < 0 || end < 0) return false
  const last = Math.max(start, end)
  for (let index = Math.min(start, end); index <= last; index++) ids.add(folder.entries[index]!.id)
  return true
}
function toggleEntry(entry: Entry, origin: HTMLElement, folderId = entry.folderId, extend = false) {
  if (selectionDisabled.value || props.slotOnly) return
  const ids = new Set(selectedIds.value)
  const inSelectionMode = selecting.value
  const extending = extend && inSelectionMode
  if (extending && addSelectionRange(ids, folderId, entry.id)) {
    if (ids.size !== selectedIds.value.size) selectedIds.value = ids
    return
  }
  if (!extending && ids.has(entry.id)) ids.delete(entry.id)
  else ids.add(entry.id)
  if (!ids.size) { clearSelection(); return }
  if (!inSelectionMode) {
    selectionOrigin = origin
    sourceMenuOpen.value = false
    openMenuKey.value = ''
    endDrag()
  }
  selectionAnchor = { folderId, entryId: entry.id }
  if (ids.size !== selectedIds.value.size) selectedIds.value = ids
}
function activateEntry(entry: Entry, origin: HTMLElement, folderId = entry.folderId, extend = false) {
  if (selecting.value) toggleEntry(entry, origin, folderId, extend)
  else if (!tileDisabled.value && !mutation.value) emit('apply', entry.id)
}
function selectAllExpanded(event: KeyboardEvent) {
  if (!selecting.value || selectionDisabled.value || props.slotOnly || event.defaultPrevented || event.isComposing) return
  const target = event.target as HTMLElement | null
  if (target?.isContentEditable || target?.matches?.('input, textarea')) return
  event.preventDefault()
  event.stopPropagation()
  if (event.repeat) return
  const ids = new Set(selectedIds.value)
  for (const folder of folderPanels.value) {
    if (folder.expanded) for (const entry of folder.entries) ids.add(entry.id)
  }
  if (ids.size !== selectedIds.value.size) selectedIds.value = ids
}
function cancelSelectionOnEscape(event: KeyboardEvent) {
  if (!selecting.value || mutation.value || !galleryEscape(event)) return
  event.preventDefault()
  event.stopPropagation()
  if (event.repeat) return
  if (selectionMoveMenuOpen.value) {
    selectionMoveMenuOpen.value = false
    focusGalleryMenuButton('[data-gallery-selection-move]')
  }
  else clearSelection(true)
}
function galleryEscape(event: KeyboardEvent) {
  return event.key === 'Escape' && !event.defaultPrevented && !event.isComposing && event.keyCode !== 229 &&
    !event.altKey && !event.ctrlKey && !event.metaKey && !event.shiftKey
}
function focusGalleryMenuButton(selector: string) {
  const button = scrollArea.value?.querySelector<HTMLElement>(selector)
  void nextTick(() => restoreFocus(button ?? undefined))
}
function closeGalleryMenuOnEscape(event: KeyboardEvent) {
  if (!galleryEscape(event) || props.disabled || folderDialog.value || deletePrompt.value) return
  if (!sourceMenuOpen.value && !openMenuKey.value && !selectionMoveMenuOpen.value) return
  event.preventDefault()
  event.stopPropagation()
  if (event.repeat) return
  if (selectionMoveMenuOpen.value) {
    selectionMoveMenuOpen.value = false
    focusGalleryMenuButton('[data-gallery-selection-move]')
  } else if (openMenuKey.value && tileSubmenuOpen.value) {
    tileSubmenuOpen.value = false
    void nextTick(() => document.querySelector<HTMLElement>(
      '.image-gallery-tile-menu .ant-dropdown-menu-submenu-title')?.focus({ preventScroll: true }))
  } else if (openMenuKey.value) {
    const key = openMenuKey.value
    openMenuKey.value = ''
    focusGalleryMenuButton(`[data-gallery-more="${CSS.escape(key)}"]`)
  } else {
    sourceMenuOpen.value = false
    focusGalleryMenuButton('.image-gallery-filter-button')
  }
}
function moveSelection(folderId: string) {
  if (selectionMoveFolders.value.some(folder => folder.id === folderId)) {
    const origin = scrollArea.value?.querySelector<HTMLElement>('[data-gallery-selection-move]') ?? undefined
    beginMutation('objectEditor.galleryMove', selectedEntries.value, { folderId }, origin)
  }
}
function deleteSelection(origin: HTMLElement) {
  if (selectionCanDelete.value) beginMutation('objectEditor.galleryDelete', selectedEntries.value, {}, origin)
}
function openFolderDialog(folderId?: string, label = '') {
  if (blocked.value) return
  folderName.value = label
  folderError.value = ''
  folderDialog.value = { folderId }
}
function saveFolderName() {
  const name = folderName.value.trim()
  const dialog = folderDialog.value
  if (!name || !dialog) return
  if (dialog.folderId) beginMutation('objectEditor.galleryRenameFolder', undefined, { name, folderId: dialog.folderId })
  else beginMutation('objectEditor.galleryCreateFolder', undefined, { name })
}
const canEditFolder = (id: string) => folders.value.some(folder => folder.id === id && folder.canRename)
function deleteFolder(id: string, event: MouseEvent) {
  if (!canEditFolder(id)) return
  const focus = event.currentTarget instanceof HTMLElement ? event.currentTarget : undefined
  beginMutation('objectEditor.galleryDeleteFolder', undefined, { folderId: id }, focus)
}
function endDrag() {
  drag.value = undefined
  dropTarget.value = undefined
  setDragScroll(0)
}
function changeSourceFilter(filter: GallerySourceFilter) {
  if (blocked.value || props.slotOnly) return
  completeFolderPresentation()
  revealedEntryId.value = ''
  sourceFilter.value = filter
  endDrag()
  openMenuKey.value = ''
  if (scrollArea.value) scrollArea.value.scrollTop = 0
}
function setAllSources(checked: boolean) {
  changeSourceFilter(checked ? { kind: 'all' } : { kind: 'selected', assetIds: new Set(), imported: false })
}
function setSource(source: string | null, checked: boolean) {
  changeSourceFilter(setGallerySourceChecked(sourceFilter.value, assetSources.value.map(([id]) => id), source, checked))
}
function setDragScroll(step: number) {
  if (step === dragScrollStep) return
  dragScrollStep = step
  if (dragScrollFrame !== undefined) cancelAnimationFrame(dragScrollFrame)
  dragScrollFrame = step ? requestAnimationFrame(scrollDragFrame) : undefined
}
function scrollDragFrame() {
  dragScrollFrame = undefined
  const root = scrollArea.value
  if (!root || !drag.value || !dragScrollStep) return
  const before = root.scrollTop
  root.scrollTop += dragScrollStep
  if (root.scrollTop !== before) dragScrollFrame = requestAnimationFrame(scrollDragFrame)
  else dragScrollStep = 0
}
function dragNearEdge(event: DragEvent) {
  if (!drag.value || !scrollArea.value) return
  if (event.defaultPrevented && event.target instanceof Element && event.target.closest('.object-editor-section-bar-title')) {
    setDragScroll(0)
    return
  }
  const { top, bottom } = scrollArea.value.getBoundingClientRect()
  setDragScroll(event.clientY < top + 44 ? -12 : event.clientY > bottom - 44 ? 12 : 0)
}
function leaveScrollArea(event: DragEvent) {
  if (!(event.relatedTarget instanceof Node) || !scrollArea.value?.contains(event.relatedTarget)) setDragScroll(0)
}
function canDropFiles(event: DragEvent) {
  return !props.slotOnly && !blocked.value && !failed.value && !deletePrompt.value && !folderDialog.value &&
    !drag.value && !(event.target instanceof Element && event.target.closest('.object-editor-section-bar'))
}
function showFileDropOverlay() {
  const area = scrollArea.value
  if (!area) return
  const bounds = area.getBoundingClientRect()
  const bar = area.querySelector('.object-editor-section-bar')?.getBoundingClientRect()
  const top = Math.max(bounds.top + 12, (bar?.bottom ?? bounds.top) + 8)
  const height = Math.min(220, bounds.bottom - top - 12)
  const width = bounds.width - 24
  if (height > 0 && width > 0)
    droppedFileOverlay.value = { top: `${top}px`, left: `${bounds.left + 12}px`, width: `${width}px`, height: `${height}px` }
}
function clearFileDropOverlay() {
  fileDragDepth = 0
  droppedFileOverlay.value = undefined
}
function enterGallery(event: DragEvent) {
  if (!hasDroppedFiles(event) || props.slotOnly) return
  event.preventDefault()
  ++fileDragDepth
  if (canDropFiles(event)) showFileDropOverlay()
}
function overGallery(event: DragEvent) {
  if (!hasDroppedFiles(event)) { dragNearEdge(event); return }
  event.preventDefault()
  const allowed = canDropFiles(event)
  if (event.dataTransfer) event.dataTransfer.dropEffect = allowed ? 'copy' : 'none'
  if (allowed) showFileDropOverlay()
  else droppedFileOverlay.value = undefined
}
function leaveGallery(event: DragEvent) {
  if (fileDragDepth || droppedFileOverlay.value) {
    fileDragDepth = Math.max(0, fileDragDepth - 1)
    if (!fileDragDepth && (!(event.relatedTarget instanceof Node) || !scrollArea.value?.contains(event.relatedTarget)))
      droppedFileOverlay.value = undefined
  }
  leaveScrollArea(event)
}
function protectGalleryDocumentFromFileDrop(event: DragEvent) {
  if (!hasDroppedFiles(event)) return
  event.preventDefault()
  if (event.type === 'drop') clearFileDropOverlay()
}
function rememberImportedFiles(files: GalleryImportResult[]) {
  const first = files.find(file => file.status === 'added' && file.thumbnailKey)
  if (!first?.thumbnailKey) return false
  importedReveal.value = first.thumbnailKey
  if (!importedChecked.value) {
    sourceFilter.value = setGallerySourceChecked(sourceFilter.value,
      assetSources.value.map(([id]) => id), null, true)
  }
  return true
}
async function dropOnGallery(event: DragEvent) {
  if (!hasDroppedFiles(event)) return
  event.preventDefault()
  clearFileDropOverlay()
  if (!canDropFiles(event)) return
  const id = props.galleryId
  const files = Array.from(event.dataTransfer?.files ?? [])
  importedReveal.value = ''
  const imported = await fileImport.importFiles(files, props.context, id)
  if (!disposed && props.galleryId === id && rememberImportedFiles(imported))
    emit('retryCatalog', id, true)
}
function chooseGalleryFile() {
  fileImportResults.value = []
  importedReveal.value = ''
  emit('chooseFile')
}
function skippedFileReason(file: GalleryImportResult) {
  if (file.status === 'duplicate') return tr('이미 보관함에 있습니다.', 'Already in the library.')
  switch (file.reason) {
    case 'unsupported-format': return tr('지원하지 않는 이미지 형식입니다.', 'Unsupported image format.')
    case 'unreadable': return tr('이미지 파일을 읽을 수 없습니다.', 'The image file could not be read.')
    case 'invalid-name': return tr('사용할 수 없는 파일 이름입니다.', 'The file name is invalid.')
    case 'too-large': return tr('이미지 파일이 너무 큽니다.', 'The image file is too large.')
    case 'too-many-files': return tr('한 번에 가져올 수 있는 파일 개수를 초과했습니다.', 'Too many files were dropped at once.')
    case 'library-full': return tr('보관함에 더 추가할 수 없습니다.', 'The image library is full.')
    case 'timed-out': return tr('보관함의 응답을 확인하지 못했습니다.', 'The library did not respond in time.')
    case 'save-failed': return tr('이미지를 보관함에 저장하지 못했습니다.', 'The image could not be saved to the library.')
    default: return tr('파일 전송을 완료하지 못했습니다.', 'The file transfer did not finish.')
  }
}
function startDrag(event: DragEvent, source: DragSource) {
  if (!event.dataTransfer || blocked.value || selecting.value || (source.kind === 'folder' && !movableFolderIds.value.includes(source.folderId))) {
    event.preventDefault()
    return
  }
  if (source.kind === 'image') {
    const grid = (event.currentTarget as HTMLElement).closest('.image-gallery-grid')
    if (grid) {
      const tracks = getComputedStyle(grid).gridTemplateColumns
      gridColumns.value = tracks === 'none' ? 1 : Math.max(1, tracks.trim().split(/\s+/).length)
    }
  }
  dropTarget.value = undefined
  importedDropRejected.value = false
  drag.value = source
  openMenuKey.value = ''
  event.dataTransfer.effectAllowed = 'move'
  event.dataTransfer.setData('application/x-wallpaper-hud-gallery', source.kind)
}
function canDropTile(folderId: string, entryId: string, side?: DropPosition) {
  const source = drag.value
  if (source?.kind !== 'image' || tileDisabled.value || source.entry.id === entryId) return false
  if (source.folderId === favoritesFolderId) return folderId === favoritesFolderId
  return moveFolderIds.value.has(folderId) && (side !== 'swap' || moveFolderIds.value.has(source.folderId))
}
function markDrop(event: DragEvent, id: string, side: DropPosition) {
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = 'move'
  importedDropRejected.value = false
  const current = dropTarget.value
  if (current?.id !== id || current.side !== side) dropTarget.value = { id, side }
}
function leaveDrop(event: DragEvent, id: string, side: DropPosition) {
  if (event.relatedTarget instanceof Node && (event.currentTarget as HTMLElement).contains(event.relatedTarget)) return
  if (dropTarget.value?.id === id && dropTarget.value.side === side) dropTarget.value = undefined
}
function overTile(event: DragEvent, folderId: string, entryId: string, side: DropPosition) {
  if (!event.defaultPrevented && canDropTile(folderId, entryId, side)) markDrop(event, tileMenuKey(folderId, entryId), side)
}
function dropTile(event: DragEvent, folderId: string, entryId: string, side: DropPosition) {
  const source = drag.value
  if (event.defaultPrevented || source?.kind !== 'image' || blocked.value || !canDropTile(folderId, entryId, side)) return
  event.preventDefault()
  endDrag()
  beginMutation('objectEditor.galleryReorderImage', source.entry, {
    sourceFolderId: source.folderId, folderId, targetEntryId: entryId, after: side === 'after', swap: side === 'swap',
  })
}
function canDropFolder(id: string, side: DropPosition) {
  const source = drag.value
  if (source?.kind !== 'folder' || blocked.value) return false
  const sourceIndex = movableFolderIds.value.indexOf(source.folderId)
  const anchorIndex = movableFolderIds.value.indexOf(id)
  if (sourceIndex < 0 || anchorIndex < 0) return false
  if (side === 'swap') return anchorIndex !== sourceIndex
  const gap = anchorIndex + (side === 'after' ? 1 : 0)
  return gap !== sourceIndex && gap !== sourceIndex + 1
}
function isFolderSurface(target: EventTarget | null) {
  return target instanceof Element && !!target.closest('.object-editor-section-card')
}
function folderDropAllowed(event: DragEvent, id: string, side: DropPosition) {
  return !event.defaultPrevented && canDropFolder(id, side) && (side !== 'swap' || isFolderSurface(event.target))
}
function overFolder(event: DragEvent, id: string, side: DropPosition) {
  if (event.defaultPrevented) return
  if (folderDropAllowed(event, id, side)) markDrop(event, id, side)
  else if (dropTarget.value?.id === id && dropTarget.value.side === side) dropTarget.value = undefined
}
function dropFolder(event: DragEvent, id: string, side: DropPosition) {
  if (!folderDropAllowed(event, id, side) || !drag.value) return
  event.preventDefault()
  const folderId = drag.value.folderId
  endDrag()
  beginMutation('objectEditor.galleryReorderFolder', undefined,
    { folderId, targetFolderId: id, after: side === 'after', swap: side === 'swap' })
}
function canAppendImage(event: DragEvent, id: string, source: Extract<DragSource, { kind: 'image' }>) {
  const target = event.target
  if (event.defaultPrevented || blocked.value || source.folderId === favoritesFolderId || !moveFolderIds.value.has(id) ||
    !(target instanceof Element) || target.closest('.image-gallery-grid > li') ||
    !isFolderSurface(target)) return false
  const folder = folders.value.find(item => item.id === id)
  return !!folder && folder.entries.at(-1)?.id !== source.entry.id
}
function rejectImportedDrop(event: DragEvent, id: string) {
  if (id !== importedImagesFolderId || event.defaultPrevented || blocked.value) return false
  if (drag.value?.kind !== 'image' && !event.dataTransfer?.types.includes('Files')) return false
  if (!isFolderSurface(event.target)) return false
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = 'none'
  dropTarget.value = undefined
  importedDropRejected.value = true
  return true
}
function overFolderSurface(event: DragEvent, id: string) {
  if (rejectImportedDrop(event, id)) return
  const source = drag.value
  if (source?.kind !== 'image') {
    overFolder(event, id, 'swap')
    return
  }
  if (canAppendImage(event, id, source)) markDrop(event, id, 'append')
  else if (dropTarget.value?.id === id && dropTarget.value.side === 'append') dropTarget.value = undefined
}
function leaveFolderSurface(event: DragEvent, id: string) {
  leaveDrop(event, id, drag.value?.kind === 'image' ? 'append' : 'swap')
}
function dropFolderSurface(event: DragEvent, id: string) {
  if (rejectImportedDrop(event, id)) return
  const source = drag.value
  if (source?.kind !== 'image') {
    dropFolder(event, id, 'swap')
    return
  }
  if (!canAppendImage(event, id, source)) return
  event.preventDefault()
  endDrag()
  beginMutation('objectEditor.galleryMove', source.entry, { folderId: id, append: true })
}
function tileMenuKey(folderId: string, entryId: string) {
  return `${folderId}/${entryId}`
}
function setMenuOpen(key: string, open: boolean) {
  if (open && !blocked.value && !deletePrompt.value) openMenuKey.value = key
  else if (openMenuKey.value === key) openMenuKey.value = ''
}
function chooseMenuAction(entry: Entry, folderId: string, key: string, event: MouseEvent | KeyboardEvent) {
  if (blocked.value) return
  const menuKey = tileMenuKey(folderId, entry.id)
  const origin = scrollArea.value?.querySelector<HTMLElement>(`[data-gallery-more="${CSS.escape(menuKey)}"]`) ?? undefined
  if (key === 'adjust') {
    openMenuKey.value = ''
    const scrollTop = scrollArea.value?.scrollTop ?? 0
    emit('adjust', entry.id, () => prepareAdjustmentPreview(entry.id), () => {
      if (!scrollArea.value) return
      scrollArea.value.scrollTop = scrollTop
      if (origin?.isConnected) origin.focus({ preventScroll: true })
      else scrollArea.value.focus({ preventScroll: true })
    })
  } else if (key === 'delete' && entry.canDelete) {
    beginMutation('objectEditor.galleryDelete', entry, {}, origin)
  } else if (key.startsWith('move:')) {
    const destination = key.slice('move:'.length)
    if (destination !== entry.folderId && moveFolderIds.value.has(destination))
      beginMutation('objectEditor.galleryMove', entry, { folderId: destination }, event.type === 'keydown' ? origin : undefined)
  }
}
function dismissDelete() {
  if (!deletePrompt.value || mutation.value?.action === 'objectEditor.galleryDelete') return
  focusAfterDelete = deletePrompt.value.focus
  deletePrompt.value = undefined
  deleteError.value = ''
}
function confirmDelete() {
  const prompt = deletePrompt.value
  if (prompt) beginMutation('objectEditor.galleryDelete', prompt.target, { confirmationToken: prompt.token })
}
function restoreDeleteFocus() {
  restoreFocus(focusAfterDelete)
  focusAfterDelete = undefined
}

function preventRepeatedActivation(event: KeyboardEvent) {
  if (event.repeat && (event.key === 'Enter' || event.key === ' ')) event.preventDefault()
}
function finishAdjustmentPreview(entryId: string, image?: GalleryThumbnail) {
  if (adjustmentPreview?.entryId !== entryId) return
  const { resolve } = adjustmentPreview
  adjustmentPreview = undefined
  resolve(image)
}
function prepareAdjustmentPreview(entryId: string) {
  const key = entriesById.value.get(entryId)?.thumbnailKey
  const existing = key ? cache.get(key) : undefined
  if (existing || disposed) return Promise.resolve(existing)
  adjustmentPreview?.resolve(undefined)
  return new Promise<GalleryThumbnail | undefined>(resolve => {
    adjustmentPreview = { entryId, resolve }
    resumeThumbnails()
  })
}
function clearThumbnailRetry() {
  clearTimeout(thumbnailRetryDeadline)
  thumbnailRetryDeadline = undefined
  thumbnailRetries = 0
  thumbnailRetryEntryId = undefined
}
function retryThumbnail(entryId: string) {
  attempted.delete(entryId)
  thumbnailRetryEntryId = entryId
  const delay = thumbnailRetryDelays[thumbnailRetries++]
  if (delay === undefined) {
    if (adjustmentPreview && adjustmentPreview.entryId !== entryId) {
      clearThumbnailRetry()
      nextThumbnail()
    } else finishAdjustmentPreview(entryId)
    return
  }
  thumbnailRetryDeadline = setTimeout(() => {
    thumbnailRetryDeadline = undefined
    nextThumbnail()
  }, delay)
}
function resumeThumbnails() {
  if (document.hidden) return
  if (thumbnailRetries > thumbnailRetryDelays.length) clearThumbnailRetry()
  nextThumbnail()
}
function requestThumbnail(entryId: string) {
  const thumbnailKey = entriesById.value.get(entryId)?.thumbnailKey
  if (!thumbnailKey) { finishAdjustmentPreview(entryId); return }
  const id = requestId()
  inFlight = { id, entryId, thumbnailKey }
  thumbnailDeadline = setTimeout(() => {
    if (inFlight?.id !== id) return
    timedOutThumbnail = inFlight
    inFlight = undefined
    retryThumbnail(entryId)
  }, replyTimeoutMs)
  send({ ...props.context, action: 'objectEditor.galleryThumbnail', galleryId: props.galleryId, entryId, requestId: id })
}
function displayCachedThumbnail(entryId: string) {
  const key = entriesById.value.get(entryId)?.thumbnailKey
  if (!key) return false
  const thumbnail = cache.get(key)
  if (!thumbnail) return false
  setDisplayedThumbnail(entryId, thumbnail.source)
  return true
}
function nextThumbnail() {
  if (disposed || inFlight || document.hidden || thumbnailRetryDeadline !== undefined) return
  if (adjustmentPreview && thumbnailRetryEntryId !== adjustmentPreview.entryId) clearThumbnailRetry()
  if (thumbnailRetries > thumbnailRetryDelays.length) return
  // Native owns one gallery job. The adjustment preview takes the next slot even while this view is hidden.
  if (adjustmentPreview) { requestThumbnail(adjustmentPreview.entryId); return }
  if (tileDisabled.value || props.applying) return
  const load = (entryId: string) => {
    if (displayed.has(entryId) || attempted.has(entryId)) return false
    attempted.add(entryId)
    if (displayCachedThumbnail(entryId) || !entriesById.value.has(entryId)) return false
    requestThumbnail(entryId)
    return true
  }
  // Retargeting can leave the observer on the old viewport until the next paint.
  const priority = priorityEntryId
  priorityEntryId = ''
  if (priority && load(priority)) return
  for (const entryId of nearViewport.keys()) if (load(entryId)) break
}
function forgetVisibleTile(tile: HTMLElement) {
  const id = tile.dataset.entryId!
  const copies = nearViewport.get(id)
  if (!copies?.delete(tile) || copies.size) return
  nearViewport.delete(id)
  attempted.delete(id)
  setDisplayedThumbnail(id)
}
function setFoldersExpanded(ids: Iterable<string>, expanded: boolean) {
  const updated = new Set(collapsedFolders.value)
  for (const id of ids) {
    if (expanded) updated.delete(id)
    else updated.add(id)
  }
  collapsedFolders.value = updated
  if (!expanded) openMenuKey.value = ''
}
function setFolderExpanded(id: string, expanded: boolean) {
  setFoldersExpanded([id], expanded)
}
function toggleAllFolders() {
  setFoldersExpanded(folderPanels.value.map(folder => folder.id), !allFoldersExpanded.value)
}
function visibleTilesChanged(entries: IntersectionObserverEntry[]) {
  let newlyVisible = false
  for (const event of entries) {
    const tile = event.target as HTMLElement
    if (!registeredTiles.has(tile)) continue
    const id = tile.dataset.entryId!
    if (event.isIntersecting) {
      let copies = nearViewport.get(id)
      if (!copies) {
        nearViewport.set(id, copies = new Set())
        newlyVisible = true
      }
      copies.add(tile)
      displayCachedThumbnail(id)
    } else forgetVisibleTile(tile)
  }
  if (newlyVisible) resumeThumbnails()
  else nextThumbnail()
}
function observeTiles(addedFolder?: string) {
  const root = scrollArea.value
  if (disposed || !root || !folders.value.length || failed.value) return
  const region = addedFolder ? root.querySelector(`[data-gallery-folder="${CSS.escape(addedFolder)}"]`) : root
  if (!region) return
  const observer = observedTiles ??= new IntersectionObserver(visibleTilesChanged, { root, rootMargin: `${overscan}px 0px` })
  const tiles = new Set([...region.querySelectorAll<HTMLElement>('[data-entry-id]')]
    .filter(tile => props.slotOnly || !collapsedFolders.value.has(tile.dataset.folderId!)))
  if (!addedFolder) for (const tile of registeredTiles) if (!tiles.has(tile)) {
    observer.unobserve(tile)
    registeredTiles.delete(tile)
    forgetVisibleTile(tile)
  }
  for (const tile of tiles) if (!registeredTiles.has(tile)) {
    registeredTiles.add(tile)
    observer.observe(tile)
  }
  nextThumbnail()
}
function stopScrollAlignment() {
  openingEntryId = ''
  initialScrollObserver?.disconnect()
  initialScrollObserver = undefined
}
function cancelOpeningReveal() {
  priorityEntryId = ''
  stopScrollAlignment()
}
function completeFolderPresentation() {
  if (nextFolderFrame !== undefined) cancelAnimationFrame(nextFolderFrame)
  nextFolderFrame = undefined
  openingFolderIds.value = undefined
  stopScrollAlignment()
}
function presentFolders(entryId: string) {
  const selected = entryId ? folderForCurrentEntry(entryId) : undefined
  const ids = folderPanels.value.map(folder => folder.id)
  if (ids.length < 2) {
    if (selected) {
      openingEntryId = entryId
      revealCurrentEntry(entryId)
    }
    return
  }
  const selectedIndex = selected ? ids.indexOf(selected.id) : -1
  // Start near the selected image and keep every mounted folder in its saved order.
  const order = selectedIndex > 0 ? [...ids.slice(selectedIndex), ...ids.slice(0, selectedIndex).reverse()] : ids
  const galleryId = props.galleryId
  const mounted = new Set([order[0]!])
  openingFolderIds.value = new Set(mounted)
  openingEntryId = selected ? entryId : ''
  if (selected && collapsedFolders.value.has(selected.id)) setFolderExpanded(selected.id, true)
  const align = () => {
    if (!disposed && props.galleryId === galleryId && selected && openingEntryId === entryId && currentEntryId.value === entryId)
      showCurrentTile(selected.id, entryId)
  }
  void nextTick(align)
  let index = 1
  const advance = () => {
    nextFolderFrame = undefined
    if (!openingFolderIds.value || disposed) return
    const folder = order[index++]!
    mounted.add(folder)
    openingFolderIds.value = new Set(mounted)
    void nextTick(() => { align(); observeTiles(folder) })
    if (index < order.length) {
      nextFolderFrame = requestAnimationFrame(advance)
      return
    }
    const reveal = openingEntryId
    completeFolderPresentation()
    if (props.galleryId === galleryId && reveal && currentEntryId.value === reveal) revealCurrentEntry(reveal)
  }
  // Paint the first folder before mounting the remaining folders in order.
  nextFolderFrame = requestAnimationFrame(() => {
    nextFolderFrame = requestAnimationFrame(advance)
  })
}
function showCurrentTile(folderId: string, entryId: string, requireCurrent = true) {
  const root = scrollArea.value
  if (disposed || !root) return
  initialScrollObserver?.disconnect()
  const galleryId = props.galleryId
  const align = () => {
    if (props.galleryId !== galleryId || (requireCurrent && currentEntryId.value !== entryId)) return
    if (collapsedFolders.value.has(folderId)) { initialScrollObserver?.disconnect(); return }
    const tile = root.querySelector(`[data-folder-id="${CSS.escape(folderId)}"][data-entry-id="${CSS.escape(entryId)}"]`)
    if (!root.clientHeight || !tile?.getClientRects().length) return
    initialScrollObserver?.disconnect()
    const { top, height } = tile.getBoundingClientRect()
    root.scrollTop += top - root.getBoundingClientRect().top + (height - root.clientHeight) / 2
  }
  if (root.clientHeight) align()
  else {
    initialScrollObserver = new ResizeObserver(align)
    initialScrollObserver.observe(root)
  }
}
function catalogUnavailable() {
  releaseCatalog()
  loading.value = false
  failed.value = true
}
function readFolders(value: unknown): Folder[] | undefined {
  if (!Array.isArray(value)) return undefined
  const knownFolders = new Set<string>()
  return value.flatMap((folder: JsonObject): Folder[] => {
    const id = folder?.id
    if (typeof id !== 'string' || !id || id.length > 64 || (id !== unfiledFolderId && /[^a-z0-9_-]/.test(id)) || knownFolders.has(id)) return []
    knownFolders.add(id)
    const ko = folder.label?.['ko-KR']
    const en = folder.label?.['en-US']
    const entries: Entry[] = []
    const entryIds = new Set<string>()
    if (Array.isArray(folder.entries)) for (const item of folder.entries) {
      if (typeof item?.id !== 'string' || !item.id || item.id.length > 128 || entryIds.has(item.id) ||
        typeof item.thumbnailKey !== 'string' || !/^[a-f0-9]{64}$/.test(item.thumbnailKey) ||
        typeof item.name !== 'string' || !item.name || typeof item.folderId !== 'string' ||
        (id === favoritesFolderId ? item.favorite !== true : item.folderId !== id)) continue
      entryIds.add(item.id)
      const labels = item.label
      entries.push({ id: item.id, thumbnailKey: item.thumbnailKey, name: item.name, folderId: item.folderId,
        favorite: item.favorite === true, canDelete: item.canDelete === true, imported: item.imported === true || item.canDelete === true,
        label: typeof labels?.['ko-KR'] === 'string' && labels['ko-KR'] &&
          typeof labels?.['en-US'] === 'string' && labels['en-US'] ? { 'ko-KR': labels['ko-KR'], 'en-US': labels['en-US'] } : undefined,
        sourceAssetId: typeof item.sourceAssetId === 'string' && item.sourceAssetId ? item.sourceAssetId : undefined,
        sourceAssetName: typeof item.sourceAssetName === 'string' && item.sourceAssetName ? item.sourceAssetName : undefined,
        sourceAssetBuiltin: item.sourceAssetBuiltin === true })
    }
    return [{ id, label: { 'ko-KR': typeof ko === 'string' && ko ? ko : id, 'en-US': typeof en === 'string' && en ? en : id },
      entries, canRename: folder.canRename === true, canReorder: folder.canReorder === true,
      acceptsImages: folder.acceptsImages === true, userCreated: folder.userCreated === true }]
  })
}
function folderForCurrentEntry(entryId: string) {
  const includesEntry = (folder: Folder) => folder.entries.some(entry => entry.id === entryId)
  return visibleFolders.value.find(folder => folder.id !== favoritesFolderId && includesEntry(folder)) ??
    visibleFolders.value.find(includesEntry)
}
function containsEntry(entryId: string) {
  return entriesById.value.has(entryId)
}
function revealCurrentEntry(entryId: string) {
  const folder = folderForCurrentEntry(entryId)
  if (!folder) return
  if (collapsedFolders.value.has(folder.id)) setFolderExpanded(folder.id, true)
  void nextTick(() => showCurrentTile(folder.id, entryId))
}
function revealImportedFile() {
  const folder = folders.value.find(folder => folder.id === importedImagesFolderId)
  const entry = folder?.entries.find(entry => entry.imported && entry.thumbnailKey === importedReveal.value)
  if (!entry) return false
  importedReveal.value = ''
  completeFolderPresentation()
  if (collapsedFolders.value.has(importedImagesFolderId)) setFolderExpanded(importedImagesFolderId, true)
  priorityEntryId = entry.id
  void nextTick(() => showCurrentTile(importedImagesFolderId, entry.id, false))
  return true
}
function readCatalogKey(message: JsonObject) {
  return typeof message.catalogKey === 'string' && message.catalogKey ? message.catalogKey : undefined
}
function updateFolderLayout(updated: Folder[], message: JsonObject) {
  completeFolderPresentation()
  const catalogKey = readCatalogKey(message)
  if (catalogKey) galleryCache.remember(!!props.slotOnly, catalogKey, updated)
  catalogRequests.updateAcknowledgedKey(props.galleryId, catalogKey)
  const previousEntries = entriesById.value
  folders.value = updated
  for (const [id, entry] of previousEntries) if (entriesById.value.get(id)?.thumbnailKey !== entry.thumbnailKey) {
    attempted.delete(id)
    setDisplayedThumbnail(id)
  }
  for (const id of nearViewport.keys()) displayCachedThumbnail(id)
}
function receiveMutation(message: JsonObject) {
  const pending = mutation.value
  if (!pending || message.requestId !== pending.id) return
  clearTimeout(mutationDeadline)
  mutation.value = undefined
  const entry = Array.isArray(pending.target) ? undefined : pending.target
  const batch = Array.isArray(pending.target)
  if (pending.action === 'objectEditor.galleryDelete' && pending.target && message.status === 'confirmation-required' &&
    typeof message.affectedCount === 'number' && Number.isSafeInteger(message.affectedCount) && message.affectedCount >= 0 &&
    typeof message.confirmationToken === 'string' && message.confirmationToken) {
    deletePrompt.value = { target: pending.target, affectedCount: message.affectedCount, token: message.confirmationToken,
      focus: pending.focus ?? deletePrompt.value?.focus }
    return
  }
  const updated = message.status === 'ok' ? readFolders(message.folders) : undefined
  if (!updated) {
    if (pending.action === 'objectEditor.galleryDelete') {
      const error = tr('이미지를 삭제하지 못했습니다.', 'Could not delete the image.')
      if (deletePrompt.value) deleteError.value = error
      else mutationError.value = error
    } else if (pending.action === 'objectEditor.galleryCreateFolder')
      folderError.value = tr('폴더를 만들지 못했습니다.', 'Could not create the folder.')
    else if (pending.action === 'objectEditor.galleryRenameFolder')
      folderError.value = tr('폴더 이름을 변경하지 못했습니다.', 'Could not rename the folder.')
    else if (pending.action === 'objectEditor.galleryDeleteFolder')
      mutationError.value = tr('폴더를 삭제하지 못했습니다.', 'Could not delete the folder.')
    else if (pending.action === 'objectEditor.galleryReorderFolder')
      mutationError.value = tr('폴더 순서를 저장하지 못했습니다.', 'Could not save the folder order.')
    else if (pending.action === 'objectEditor.galleryMove' || pending.action === 'objectEditor.galleryReorderImage')
      mutationError.value = tr('이미지를 이동하지 못했습니다.', 'Could not move the image.')
    else mutationError.value = tr('즐겨찾기를 저장하지 못했습니다.', 'Could not save the favorite.')
  } else {
    const createdFolder = pending.action === 'objectEditor.galleryCreateFolder'
      ? updated.find(folder => folder.userCreated && !folders.value.some(previous => previous.id === folder.id))
      : undefined
    updateFolderLayout(updated, message)
    const selected = typeof message.currentEntryId === 'string' ? message.currentEntryId : currentEntryId.value
    currentEntryId.value = selected && containsEntry(selected) ? selected : ''
    if (batch) clearSelection(pending.action !== 'objectEditor.galleryDelete')
    if (pending.action === 'objectEditor.galleryDelete') {
      dismissDelete()
    } else if (pending.revealAfterMove && entry && currentEntryId.value === entry.id) {
      revealCurrentEntry(entry.id)
    } else if (pending.action === 'objectEditor.galleryCreateFolder') {
      folderDialog.value = undefined
      if (createdFolder) {
        setFolderExpanded(createdFolder.id, true)
        const galleryId = props.galleryId
        void nextTick(() => {
          if (disposed || props.galleryId !== galleryId) return
          scrollArea.value?.querySelector<HTMLElement>(`[data-gallery-folder="${CSS.escape(createdFolder.id)}"]`)
            ?.scrollIntoView({ block: 'nearest' })
        })
      }
    } else if (pending.action === 'objectEditor.galleryRenameFolder') {
      folderDialog.value = undefined
    }
  }
  if (pending.focus && (!updated || !batch)) void nextTick(() => restoreFocus(pending.focus))
}
function receive(event: MessageEvent) {
  const message = event.data
  if (disposed || message?.galleryId !== props.galleryId) return
  if (fileImport.receive(message)) return
  if (message.kind === 'objectEditorGalleryFileImport' && message.source === 'picker') {
    const imported = galleryImportResults(message)
    fileImportResults.value = imported
    rememberImportedFiles(imported)
    return
  }
  if (message.kind === 'objectEditorGalleryMutation') { receiveMutation(message); return }
  if (message.kind === 'objectEditorGallerySelection') {
    if (typeof message.currentEntryId === 'string') {
      currentEntryId.value = containsEntry(message.currentEntryId) ? message.currentEntryId : ''
    } else if (loading.value || failed.value) emit('retryCatalog', props.galleryId, true)
    return
  }
  if (message.kind === 'objectEditorGalleryLayoutChanged') {
    const updated = readFolders(message.folders)
    if (updated) {
      updateFolderLayout(updated, message)
      if (!containsEntry(currentEntryId.value)) currentEntryId.value = ''
    }
    return
  }
  if (message.kind === 'objectEditorGalleryCatalog' && message.requestId === props.galleryId && loading.value) {
    const request = catalogRequests.finishOpen(props.galleryId)
    if (message.status !== 'ok' || !request) { catalogUnavailable(); return }
    const key = readCatalogKey(message)
    const opening = folders.value.length === 0
    if (message.catalogReused === true) {
      const remembered = galleryCache.catalog(!!props.slotOnly)
      if (!key || remembered?.key !== key || message.folders !== undefined) {
        catalogUnavailable(); return
      }
      folders.value = remembered.folders
    } else {
      const initial = readFolders(message.folders)
      if (!initial) { catalogUnavailable(); return }
      updateFolderLayout(initial, message)
    }
    catalogRequests.acknowledge(request, key)
    const current = message.currentEntryId
    currentEntryId.value = typeof current === 'string' && containsEntry(current) ? current : ''
    const reveal = props.revealCurrent ? currentEntryId.value : ''
    if (props.revealCurrent || revealedEntryId.value !== currentEntryId.value) revealedEntryId.value = reveal
    loading.value = false
    priorityEntryId = reveal
    if (revealImportedFile()) return
    if (opening) presentFolders(reveal)
    else if (reveal) {
      completeFolderPresentation()
      revealCurrentEntry(reveal)
    }
    return
  }
  if (message.kind !== 'objectEditorGalleryThumbnail') return
  if (timedOutThumbnail && message.requestId === timedOutThumbnail.id && message.entryId === timedOutThumbnail.entryId) {
    timedOutThumbnail = undefined
    // A late completion frees the native slot. Its payload has been superseded.
    if (message.status !== 'busy') {
      clearThumbnailRetry()
      nextThumbnail()
    }
    return
  }
  if (!inFlight || message.requestId !== inFlight.id || message.entryId !== inFlight.entryId) return
  const { entryId, thumbnailKey } = inFlight
  clearTimeout(thumbnailDeadline)
  inFlight = undefined
  if (message.status === 'paused') {
    clearThumbnailRetry()
    attempted.delete(entryId)
    nextThumbnail()
    return
  }
  if (message.status === 'busy') { retryThumbnail(entryId); return }
  clearThumbnailRetry()
  const visible = nearViewport.has(entryId)
  if (visible) attempted.add(entryId)
  let image: GalleryThumbnail | undefined
  if (entriesById.value.get(entryId)?.thumbnailKey === thumbnailKey && message.status === 'ok' && typeof message.source === 'string') {
    const { source, sourceWidth, sourceHeight } = message
    const size = Number.isSafeInteger(sourceWidth) && sourceWidth > 0 && Number.isSafeInteger(sourceHeight) &&
      sourceHeight > 0 ? { width: sourceWidth, height: sourceHeight } : undefined
    const thumbnail = { source, size }
    if (cache.put(thumbnailKey, thumbnail)) {
      if (visible) setDisplayedThumbnail(entryId, source)
      image = thumbnail
    }
  }
  finishAdjustmentPreview(entryId, image)
  nextThumbnail()
}
watch(openMenuKey, () => { tileSubmenuOpen.value = false })
watch([mutation, deletePrompt, droppingFiles], ([pending, prompt, importing]) => { managing.value = !!(pending || prompt || importing) })
watch(blocked, value => {
  if (value) {
    clearFileDropOverlay()
    openMenuKey.value = ''
    sourceMenuOpen.value = false
    selectionMoveMenuOpen.value = false
  }
  else resumeThumbnails()
})
watch([visibleFolders, collapsedFolders], () => observeTiles(), { flush: 'post' })
watch(folders, () => {
  if (selectedIds.value.size === selectedEntries.value.length) return
  if (selectedEntries.value.length) selectedIds.value = new Set(selectedEntries.value.map(entry => entry.id))
  else clearSelection()
})
function openCatalog() {
  loading.value = true
  failed.value = false
  const { galleryId, context } = props
  const catalogKey = galleryCache.catalog(!!props.slotOnly)?.key
  catalogRequests.open({ id: galleryId, context }, catalogKey, () => {
    catalogUnavailable()
    emit('retryCatalog', galleryId, false)
  })
}
function stopTargetRequests() {
  cancelOpeningReveal()
  catalogRequests.cancelOpen()
  clearTimeout(thumbnailDeadline)
  // An old target can reject a completed thumbnail during selection handoff.
  for (const id of attempted) if (!displayed.has(id)) attempted.delete(id)
  clearThumbnailRetry()
  clearTimeout(mutationDeadline)
  inFlight = undefined
  timedOutThumbnail = undefined
  adjustmentPreview?.resolve(undefined)
  adjustmentPreview = undefined
}
function releaseCatalog() {
  folders.value = []
  currentEntryId.value = ''
  revealedEntryId.value = ''
  releaseViewport()
}
function releaseViewport() {
  priorityEntryId = ''
  completeFolderPresentation()
  observedTiles?.disconnect()
  observedTiles = undefined
  registeredTiles.clear()
  nearViewport.clear()
  attempted.clear()
  for (const id of displayed.keys()) setDisplayedThumbnail(id)
}
watch([() => props.galleryId, () => props.slotOnly === true], ([id, slotOnly], [previousId, previousSlotOnly]) => {
  if (id === previousId || disposed) return
  fileImport.cancel()
  clearFileDropOverlay()
  stopTargetRequests()
  if (mutation.value || mutationSyncLost.value) galleryCache.invalidate(previousSlotOnly)
  if (slotOnly !== previousSlotOnly) {
    fileImportResults.value = []
    importedReveal.value = ''
    releaseCatalog()
  }
  mutation.value = undefined
  mutationSyncLost.value = false
  mutationError.value = ''
  importedDropRejected.value = false
  deletePrompt.value = undefined
  folderDialog.value = undefined
  deleteError.value = ''
  clearSelection()
  endDrag()
  focusAfterDelete = undefined
  openMenuKey.value = ''
  openCatalog()
})
onMounted(() => {
  stopNativeMessages = listenNativeMessages(receive)
  if (!stopNativeMessages) { catalogUnavailable(); return }
  document.addEventListener('visibilitychange', resumeThumbnails)
  document.addEventListener('keydown', closeGalleryMenuOnEscape)
  window.addEventListener('dragover', protectGalleryDocumentFromFileDrop)
  window.addEventListener('drop', protectGalleryDocumentFromFileDrop)
  openCatalog()
})
onBeforeUnmount(() => {
  disposed = true
  fileImport.cancel()
  endDrag()
  stopTargetRequests()
  document.removeEventListener('visibilitychange', resumeThumbnails)
  document.removeEventListener('keydown', closeGalleryMenuOnEscape)
  window.removeEventListener('dragover', protectGalleryDocumentFromFileDrop)
  window.removeEventListener('drop', protectGalleryDocumentFromFileDrop)
  stopNativeMessages?.()
  if (window.chrome?.webview) catalogRequests.close()
  if (mutation.value || mutationSyncLost.value) galleryCache.invalidate(!!props.slotOnly)
  managing.value = false
  releaseViewport()
})
</script>

<template>
  <main class="image-gallery" aria-labelledby="object-editor-view-title">
    <div ref="scrollArea" class="image-gallery-scroll" :class="{ 'image-gallery-scroll--with-toolbar': showToolbar }"
      tabindex="-1" :aria-busy="loading || droppingFiles"
      @pointerdown.capture="cancelOpeningReveal" @keydown.capture="cancelOpeningReveal" @wheel.passive="cancelOpeningReveal"
      @keydown.esc="cancelSelectionOnEscape" @keydown.ctrl.a.exact="selectAllExpanded"
      @dragenter="enterGallery" @dragover="overGallery" @dragleave="leaveGallery" @drop="dropOnGallery">
      <ObjectEditorSectionBar
        v-if="!slotOnly"
        :collapse-label="tr('접기', 'Collapse')"
        :drop-heading="folderHeadingDrop"
        :expand-label="tr('펼치기', 'Expand')"
        :scroll-area="scrollArea"
        :sections="failed ? [] : presentedFolders"
        @heading-drag-leave="(id, event) => leaveFolderSurface(event, id)"
        @heading-drag-over="(id, event) => overFolderSurface(event, id)"
        @heading-drop="(id, event) => dropFolderSurface(event, id)"
        @toggle="setFolderExpanded"
      >
        <template v-if="showToolbar" #toolbar>
          <div v-if="selecting" class="image-gallery-toolbar image-gallery-selection-toolbar">
            <AButton class="image-gallery-toolbar-button image-gallery-clear-selection" :disabled="!!mutation"
              :aria-label="tr('선택 취소', 'Clear selection')" @click="clearSelection(true)">
              <span class="image-gallery-toolbar-icon i-lucide:x" aria-hidden="true" />
            </AButton>
            <span class="image-gallery-selection-count" role="status">
              {{ tr(`${selectedEntries.length}개 선택`, `${selectedEntries.length} selected`) }}
            </span>
            <div class="image-gallery-selection-actions">
              <ADropdown v-model:open="selectionMoveMenuOpen" :trigger="['click']" placement="bottomRight" autofocus
                destroy-popup-on-hide overlay-class-name="image-gallery-move-menu" :disabled="blocked || !selectionMoveFolders.length">
                <AButton class="image-gallery-toolbar-button" :disabled="blocked || !selectionMoveFolders.length"
                  data-gallery-selection-move aria-haspopup="menu" :aria-expanded="selectionMoveMenuOpen">
                  {{ tr('폴더 이동', 'Move to folder') }}
                </AButton>
                <template #overlay>
                  <AMenu :selectable="false" @click="({ key }) => moveSelection(String(key))">
                    <AMenuItem v-for="destination in selectionMoveFolders" :key="destination.id">{{ folderLabel(destination) }}</AMenuItem>
                  </AMenu>
                </template>
              </ADropdown>
              <AButton v-if="selectionCanDelete" class="image-gallery-toolbar-button" danger :disabled="blocked"
                @click="deleteSelection($event.currentTarget as HTMLElement)">{{ tr('삭제', 'Delete') }}</AButton>
            </div>
          </div>
          <div v-else class="image-gallery-toolbar">
            <ADropdown v-model:open="sourceMenuOpen" :trigger="['click']" placement="bottomLeft" :disabled="blocked">
              <AButton class="image-gallery-toolbar-button image-gallery-filter-button" :disabled="blocked"
                :aria-label="filterName" :title="filterLabel" :aria-expanded="sourceMenuOpen">
                <span class="image-gallery-toolbar-icon i-lucide:filter" aria-hidden="true" />
                <span class="image-gallery-toolbar-label image-gallery-filter-label">{{ filterLabel }}</span>
              </AButton>
              <template #overlay>
                <div class="image-gallery-filter" :aria-label="tr('이미지 출처', 'Image sources')" role="group" @click.stop>
                  <div class="image-gallery-filter-master">
                    <ACheckbox :checked="allSourcesChecked" :indeterminate="someSourcesChecked" :disabled="blocked"
                      @change="setAllSources(!allSourcesChecked)">
                      {{ tr('전체 선택', 'Select all') }}
                    </ACheckbox>
                  </div>
                  <div class="image-gallery-filter-options">
                    <ACheckbox :checked="importedChecked" :disabled="blocked" @change="setSource(null, !importedChecked)">
                      {{ importedSourceLabel }}
                    </ACheckbox>
                    <ACheckbox v-for="[assetId, name] in assetSources" :key="assetId" :title="assetId"
                      :checked="sourceFilter.kind === 'all' || sourceFilter.assetIds.has(assetId)" :disabled="blocked"
                      @change="setSource(assetId, sourceFilter.kind !== 'all' && !sourceFilter.assetIds.has(assetId))">
                      {{ name }}
                    </ACheckbox>
                  </div>
                </div>
              </template>
            </ADropdown>
            <AButton class="image-gallery-toolbar-button image-gallery-toolbar-secondary" :disabled="blocked || !folderPanels.length"
              :aria-label="allFoldersExpanded ? tr('모두 접기', 'Collapse all') : tr('모두 펼치기', 'Expand all')"
              :title="allFoldersExpanded ? tr('모두 접기', 'Collapse all') : tr('모두 펼치기', 'Expand all')"
              @click="toggleAllFolders" @keydown="preventRepeatedActivation">
              <span class="image-gallery-toolbar-icon" aria-hidden="true"
                :class="allFoldersExpanded ? 'i-lucide:fold-vertical' : 'i-lucide:unfold-vertical'" />
              <span class="image-gallery-toolbar-label">{{ allFoldersExpanded ? tr('모두 접기', 'Collapse all') : tr('모두 펼치기', 'Expand all') }}</span>
            </AButton>
            <AButton class="image-gallery-toolbar-button image-gallery-toolbar-secondary image-gallery-new-folder" :disabled="blocked"
              :aria-label="tr('새 폴더', 'New folder')" :title="tr('새 폴더', 'New folder')" @click="openFolderDialog()">
              <span class="image-gallery-toolbar-icon i-lucide:plus" aria-hidden="true" />
              <span class="image-gallery-toolbar-label">{{ tr('새 폴더', 'New folder') }}</span>
            </AButton>
          </div>
        </template>
        <template #headingActions="{ id, label }">
          <ObjectEditorGalleryFolderActions v-if="!selecting && canEditFolder(id)" :key="id" :label="label" :korean="korean" :disabled="blocked"
            @rename="openFolderDialog(id, label)" @delete="deleteFolder(id, $event)" />
        </template>
      </ObjectEditorSectionBar>
      <p v-if="failed" class="image-gallery-notice" role="status">{{ tr('이미지 목록을 불러오지 못했습니다.', 'Could not load the image library.') }}</p>
      <template v-else>
        <p v-if="!loading && !hasImages" class="image-gallery-notice" role="status">
          {{ slotOnly ? tr('사용할 수 있는 슬롯 이미지가 없습니다.', 'No slot images are available.') :
            !checkedSourceCount ? tr('필터에서 이미지 출처를 선택하세요.', 'Select an image source in the filter.') :
            sourceFilter.kind !== 'all' ? tr('선택한 출처에 표시할 이미지가 없습니다.', 'No images match the selected sources.') :
              tr('아래의 ‘파일에서 불러오기’로 이미지를 추가하세요.', 'Select “Choose from file” below to add an image.') }}
        </p>
        <ObjectEditorSection v-for="folder in presentedFolders" :key="folder.id" class="image-gallery-folder" :data-gallery-folder="folder.id"
          :data-drop-target="!folder.expanded && folderHeadingDrop === folder.id"
          :panel-id="folder.panelId" :label="folder.label" :expanded="folder.expanded" :collapsible="!slotOnly"
          :heading-draggable="folder.canReorder && !selecting"
          @toggle="setFolderExpanded(folder.id, !folder.expanded)"
          @heading-drag-start="startDrag($event, { kind: 'folder', folderId: folder.id })"
          @heading-drag-end="endDrag" @dragover="overFolderSurface($event, folder.id)"
          @dragleave="leaveFolderSurface($event, folder.id)" @drop="dropFolderSurface($event, folder.id)">
          <template v-if="canDropFolder(folder.id, 'before')" #beforeHeading>
            <span aria-hidden="true" class="image-gallery-folder-gap image-gallery-folder-gap--before"
              :data-drop-active="dropTarget?.id === folder.id && dropTarget.side === 'before'"
              @dragover="overFolder($event, folder.id, 'before')" @dragleave="leaveDrop($event, folder.id, 'before')"
              @drop="dropFolder($event, folder.id, 'before')" />
          </template>
          <template v-if="folder.canRename && !selecting" #headingActions>
            <ObjectEditorGalleryFolderActions :label="folder.label" :korean="korean" :disabled="blocked"
              @rename="openFolderDialog(folder.id, folder.label)" @delete="deleteFolder(folder.id, $event)" />
          </template>
          <template v-if="folder.id === lastMovableFolder && canDropFolder(folder.id, 'after')" #afterPanel>
            <span aria-hidden="true" class="image-gallery-folder-gap image-gallery-folder-gap--after"
              :data-drop-active="dropTarget?.id === folder.id && dropTarget.side === 'after'"
              @dragover="overFolder($event, folder.id, 'after')" @dragleave="leaveDrop($event, folder.id, 'after')"
              @drop="dropFolder($event, folder.id, 'after')" />
          </template>
          <ul v-if="folder.entries.length || !folder.userCreated" class="image-gallery-grid" :inert="targetUnavailable || undefined"
            :class="{ 'image-gallery-grid--empty': !folder.entries.length, 'image-gallery-grid--selecting': selecting }">
            <li v-for="(entry, index) in folder.entries" :key="entry.id"
              v-memo="[slotOnly, tileActionDisabled, korean, canAdjustImages, imageName(entry), entry.favorite, entry.canDelete, entry.folderId,
                selecting, tileSelectionDisabled, selectedIds.has(entry.id),
                canDropTile(folder.id, entry.id), index, gridColumns, folder.entries.length,
                dropTarget?.id === tileMenuKey(folder.id, entry.id) ? dropTarget.side : undefined,
                currentEntryId === entry.id, pendingEntryId === entry.id, openMenuKey === tileMenuKey(folder.id, entry.id)]"
              :data-swap-target="dropTarget?.id === tileMenuKey(folder.id, entry.id) && dropTarget.side === 'swap'"
              @dragover="overTile($event, folder.id, entry.id, 'swap')"
              @dragleave="leaveDrop($event, tileMenuKey(folder.id, entry.id), 'swap')"
              @drop="dropTile($event, folder.id, entry.id, 'swap')">
              <template v-if="canDropTile(folder.id, entry.id)">
                <span aria-hidden="true" class="image-gallery-drop-gap image-gallery-drop-gap--before"
                  :class="{ 'image-gallery-drop-gap--between': index % gridColumns !== 0 }"
                  :data-drop-active="dropTarget?.id === tileMenuKey(folder.id, entry.id) && dropTarget.side === 'before'"
                  @dragover="overTile($event, folder.id, entry.id, 'before')"
                  @dragleave="leaveDrop($event, tileMenuKey(folder.id, entry.id), 'before')"
                  @drop="dropTile($event, folder.id, entry.id, 'before')" />
                <span v-if="(index + 1) % gridColumns === 0 || index + 1 === folder.entries.length"
                  aria-hidden="true" class="image-gallery-drop-gap image-gallery-drop-gap--after"
                  :data-drop-active="dropTarget?.id === tileMenuKey(folder.id, entry.id) && dropTarget.side === 'after'"
                  @dragover="overTile($event, folder.id, entry.id, 'after')"
                  @dragleave="leaveDrop($event, tileMenuKey(folder.id, entry.id), 'after')"
                  @drop="dropTile($event, folder.id, entry.id, 'after')" />
              </template>
              <button type="button" class="image-gallery-tile" :data-entry-id="entry.id" :data-folder-id="folder.id"
                :aria-label="imageLabel(entry)" :title="entry.label ? imageLabel(entry) : undefined"
                :aria-current="!selecting && currentEntryId === entry.id ? 'true' : undefined"
                :aria-pressed="selecting ? selectedIds.has(entry.id) : undefined"
                :aria-busy="pendingEntryId === entry.id || undefined" :disabled="tileSelectionDisabled"
                :draggable="!slotOnly && !tileActionDisabled && !selecting" @dragstart="startDrag($event, { kind: 'image', folderId: folder.id, entry })"
                @dragend="endDrag" @click="activateEntry(entry, $event.currentTarget as HTMLElement, folder.id, $event.shiftKey)"
                @keydown="preventRepeatedActivation">
                <span v-gallery-thumbnail="entry.id" class="image-gallery-thumbnail" aria-hidden="true">
                  <span class="image-gallery-placeholder i-lucide:image" />
                </span>
              </button>
              <button v-if="!slotOnly" type="button" class="image-gallery-quick-action image-gallery-select" :disabled="tileSelectionDisabled"
                :aria-pressed="selectedIds.has(entry.id)" :aria-label="`${tr('선택', 'Select')} ${imageLabel(entry)}`"
                @click="toggleEntry(entry, $event.currentTarget as HTMLElement, folder.id, $event.shiftKey)" @keydown="preventRepeatedActivation">
                <span class="image-gallery-action-glyph" aria-hidden="true">
                  <span class="image-gallery-action-icon" :class="selectedIds.has(entry.id) ? 'i-lucide:check' : 'i-lucide:circle'" />
                </span>
              </button>
              <button v-if="!slotOnly && !selecting" type="button" class="image-gallery-quick-action image-gallery-favorite" :disabled="tileActionDisabled"
                :aria-pressed="entry.favorite" :aria-label="`${tr('즐겨찾기', 'Favorite')}: ${imageName(entry)}`"
                @click="beginMutation('objectEditor.galleryFavorite', entry, { favorite: !entry.favorite }, $event.currentTarget as HTMLElement)"
                @keydown="preventRepeatedActivation">
                <span class="image-gallery-action-glyph" aria-hidden="true">
                  <span class="image-gallery-action-icon" :class="entry.favorite ? 'i-solar:star-bold' : 'i-lucide:star'" />
                </span>
              </button>
              <ADropdown v-if="!slotOnly && !selecting" :open="openMenuKey === tileMenuKey(folder.id, entry.id)" :trigger="['click']" placement="bottomRight"
                :disabled="tileActionDisabled" autofocus destroy-popup-on-hide overlay-class-name="image-gallery-tile-menu"
                @update:open="setMenuOpen(tileMenuKey(folder.id, entry.id), $event)">
                <button type="button" class="image-gallery-quick-action image-gallery-more" :disabled="tileActionDisabled"
                  :data-gallery-more="tileMenuKey(folder.id, entry.id)" aria-haspopup="menu"
                  :aria-expanded="openMenuKey === tileMenuKey(folder.id, entry.id)"
                  :aria-label="`${tr('더보기', 'More options')}: ${imageName(entry)}`" @keydown="preventRepeatedActivation">
                  <span class="image-gallery-action-glyph" aria-hidden="true">
                    <span class="image-gallery-action-icon i-lucide:ellipsis" />
                  </span>
                </button>
                <template #overlay>
                  <AMenu :selectable="false" trigger-sub-menu-action="click" :open-keys="tileSubmenuOpen ? ['move'] : []"
                    @open-change="keys => { tileSubmenuOpen = keys.includes('move') }"
                    @click="({ key, domEvent }) => chooseMenuAction(entry, folder.id, String(key), domEvent)">
                    <AMenuItem v-if="canAdjustImages" key="adjust">{{ tr('세부 조정', 'Fine adjustment') }}</AMenuItem>
                    <ASubMenu key="move" :disabled="!moveFolders.some(destination => destination.id !== entry.folderId)"
                      popup-class-name="image-gallery-move-menu">
                      <template #title>{{ tr('폴더 이동', 'Move to folder') }}</template>
                      <template v-for="destination in moveFolders" :key="destination.id">
                        <AMenuItem v-if="destination.id !== entry.folderId" :key="`move:${destination.id}`">
                          {{ folderLabel(destination) }}
                        </AMenuItem>
                      </template>
                    </ASubMenu>
                    <AMenuItem v-if="entry.canDelete" key="delete" danger>{{ tr('삭제', 'Delete') }}</AMenuItem>
                  </AMenu>
                </template>
              </ADropdown>
            </li>
          </ul>
          <p v-else class="image-gallery-notice image-gallery-empty-folder">
            {{ folder.filteredEmpty
              ? tr('선택한 출처에 표시할 이미지가 없습니다.', 'No images match the selected sources.')
              : tr('이 폴더는 비어 있습니다.', 'This folder is empty.') }}
          </p>
        </ObjectEditorSection>
      </template>
    </div>
    <FileDropSurface v-if="droppedFileOverlay" class="image-gallery-file-drop" :style="droppedFileOverlay"
      :title="tr('이미지 파일을 여기에 놓으세요', 'Drop image files here')" role="status" />
    <div v-if="!slotOnly || footerStatus" class="image-gallery-actions">
      <AButton v-if="!slotOnly" class="image-gallery-file-button" :disabled="blocked" @click="chooseGalleryFile">
        <span class="image-gallery-file-icon i-lucide:folder-open" aria-hidden="true" />
        <span>{{ tr('파일에서 불러오기..', 'Choose from file…') }}</span>
      </AButton>
      <span v-if="footerStatus" class="image-gallery-footer-status" :class="{ 'image-gallery-error': footerStatus.error }"
        :role="footerStatus.error ? 'alert' : 'status'">{{ footerStatus.message }}</span>
    </div>
    <div v-if="!slotOnly && !droppingFiles && fileImportResults.length" class="image-gallery-import-results" role="status">
      <details v-if="skippedFiles.length" open>
        <summary>{{ importSummary }}</summary>
        <ul>
          <li v-for="file in skippedFiles" :key="file.index"><strong>{{ file.name }}</strong> · {{ skippedFileReason(file) }}</li>
        </ul>
      </details>
      <span v-else>{{ importSummary }}</span>
    </div>
    <AModal class="hud-dialog" :open="!!folderDialog"
      :title="folderDialog?.folderId ? tr('폴더 이름 변경', 'Rename folder') : tr('새 폴더', 'New folder')"
      centered :get-container="false" :closable="!mutation" :keyboard="!mutation" :mask-closable="false"
      :wrap-props="{ 'aria-modal': 'true' }"
      @cancel="folderDialog = undefined">
      <template #closeIcon><span class="ui-icon i-lucide:x" aria-hidden="true" /></template>
      <AInput v-if="folderDialog" v-model:value="folderName" :maxlength="80" autofocus
        :aria-label="tr('폴더 이름', 'Folder name')" :placeholder="tr('폴더 이름', 'Folder name')"
        :disabled="!!mutation" @press-enter="!$event.isComposing && saveFolderName()" />
      <p v-if="folderError" class="image-gallery-error" role="alert">{{ folderError }}</p>
      <template #footer>
        <div class="preference-dialog-actions">
          <AButton :disabled="!!mutation" @click="folderDialog = undefined">{{ tr('취소', 'Cancel') }}</AButton>
          <AButton type="primary" :disabled="blocked || !folderName.trim()"
            :loading="mutation?.action === 'objectEditor.galleryCreateFolder' || mutation?.action === 'objectEditor.galleryRenameFolder'"
            @click="saveFolderName">{{ folderDialog?.folderId ? tr('저장', 'Save') : tr('생성', 'Create') }}</AButton>
        </div>
      </template>
    </AModal>
    <AModal class="hud-dialog" :open="!!deletePrompt" :title="deleteCount === 1 ? tr('이미지를 삭제할까요?', 'Delete image?') :
      tr(`이미지 ${deleteCount}개를 삭제할까요?`, `Delete ${deleteCount} images?`)"
      centered :get-container="false" :mask-closable="false" :closable="!mutation" :keyboard="!mutation"
      :wrap-props="{ 'aria-modal': 'true' }"
      :focus-trigger-after-close="false" :after-close="restoreDeleteFocus" @cancel="dismissDelete">
      <template #closeIcon><span class="ui-icon i-lucide:x" aria-hidden="true" /></template>
      <template v-if="deletePrompt">
        <p v-if="deleteName" class="dialog-target text-color-1">{{ deleteName }}</p>
        <p v-if="deletePrompt.affectedCount">{{ tr(`선택한 이미지를 사용하는 객체 ${deletePrompt.affectedCount}개에서 이미지가 제거됩니다.`,
          deletePrompt.affectedCount === 1
            ? 'This will remove the selected image from 1 object.'
            : `This will remove selected images from ${deletePrompt.affectedCount} objects.`) }}</p>
        <p>{{ tr('삭제한 이미지는 되돌릴 수 없습니다.', 'Deleting images cannot be undone.') }}</p>
        <p v-if="deleteError" class="image-gallery-error" role="alert">{{ deleteError }}</p>
      </template>
      <template #footer>
        <div class="preference-dialog-actions">
          <AButton :disabled="!!mutation" @click="dismissDelete">{{ tr('취소', 'Cancel') }}</AButton>
          <AButton danger type="primary" :loading="mutation?.action === 'objectEditor.galleryDelete'" :disabled="blocked"
            @click="confirmDelete">{{ tr('삭제', 'Delete') }}</AButton>
        </div>
      </template>
    </AModal>
  </main>
</template>

<style scoped>
.image-gallery { display:flex; flex:1; flex-direction:column; min-height:0; }
.image-gallery-scroll { --object-editor-section-top-inset:14px; flex:1; min-height:0;
  overflow:auto; scrollbar-gutter:stable;
  padding:var(--object-editor-section-top-inset) var(--object-editor-content-inset) 20px;
  scroll-padding-top:var(--object-editor-section-bar-height); }
.image-gallery-scroll--with-toolbar {
  scroll-padding-top:calc(var(--object-editor-section-bar-height) + var(--object-editor-image-action-height) + 10px); }
.image-gallery-toolbar { display:flex; align-items:center; gap:var(--preference-action-gap, 8px); }
.image-gallery-selection-toolbar { flex-wrap:wrap; }
.image-gallery-clear-selection { padding-inline:7px; }
.image-gallery-selection-count { white-space:nowrap; }
.image-gallery-selection-actions { display:flex; align-items:center; gap:6px; margin-inline-start:auto; }
.image-gallery-new-folder { margin-inline-start:auto; }
.image-gallery-toolbar-button { display:inline-flex; align-items:center; justify-content:center; gap:8px;
  block-size:var(--object-editor-image-action-height); padding-inline:10.4px; border-color:var(--ant-color-border); }
.image-gallery-toolbar-label { line-height:1.25; }
.image-gallery-filter-button { min-width:42px; max-width:148px; }
.image-gallery-filter-label { overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }
.image-gallery-filter { min-width:178px; max-width:min(280px,calc(100vw - 24px));
  max-height:min(320px,60vh); overflow:auto; border-radius:var(--ant-border-radius-lg);
  background:var(--ant-color-bg-elevated); box-shadow:var(--ant-box-shadow-secondary); }
.image-gallery-filter-master { position:sticky; top:0; z-index:1; padding:9px 12px; font-weight:600;
  background:inherit; border-bottom:1px solid var(--ant-color-border-secondary); }
.image-gallery-filter-options { display:grid; gap:8px; padding:9px 12px; overflow-wrap:anywhere; }
.image-gallery-filter-options :deep(.ant-checkbox-wrapper + .ant-checkbox-wrapper) { margin-inline-start:0; }
.image-gallery-toolbar-icon, .image-gallery-action-icon { display:inline-block; width:14px; height:14px; flex:none; }
.image-gallery-toolbar-icon { width:16px; height:16px; }
@media (max-width:350px) {
  .image-gallery-toolbar-secondary .image-gallery-toolbar-label { display:none; }
}
.image-gallery-notice { margin:0; font-size:12px; line-height:1.5; color:var(--ant-color-text-secondary); }
.image-gallery-folder { position:relative; }
.image-gallery-scroll :deep(.object-editor-section-title--with-actions .object-editor-section-toggle) { flex:1; }
.image-gallery-folder[data-drop-target="true"] :deep(.object-editor-section-card) {
  outline:2px solid var(--ant-color-primary); outline-offset:-2px; }
.image-gallery-folder-gap { position:absolute; z-index:1; inset-inline:0; height:18px; }
.image-gallery-folder-gap--before { top:calc(-9px - var(--object-editor-section-gap) / 2); }
.image-gallery-folder-gap--after { bottom:calc(-9px - var(--object-editor-section-gap) / 2); }
.image-gallery-folder-gap[data-drop-active="true"]::after { content:''; position:absolute; inset-inline:0; top:calc(50% - 1px);
  height:2px; border-radius:2px; background:var(--ant-color-primary); }
.image-gallery-scroll :deep(.object-editor-section-title:hover .image-gallery-folder-action) { opacity:1; pointer-events:auto; }
.image-gallery-grid { --image-drop-gap:7px; display:grid; grid-template-columns:repeat(auto-fill,minmax(min(100px,100%),1fr));
  gap:8px calc(2 * var(--image-drop-gap)); margin:0; padding-inline:var(--image-drop-gap); list-style:none; }
.image-gallery-grid--empty { min-height:40px; }
.image-gallery-empty-folder { display:grid; align-content:center; min-height:40px; padding-inline:7px; }
.image-gallery-grid li { position:relative; min-width:0; }
.image-gallery-drop-gap { position:absolute; inset-block:0; width:var(--image-drop-gap); z-index:1; }
.image-gallery-drop-gap--before { inset-inline-end:100%; }
.image-gallery-drop-gap--between { width:calc(2 * var(--image-drop-gap)); }
.image-gallery-drop-gap--after { inset-inline-start:100%; }
.image-gallery-drop-gap[data-drop-active="true"]::after { content:''; position:absolute; inset-block:0; width:2px;
  border-radius:2px; background:var(--ant-color-primary); }
.image-gallery-drop-gap--before::after { inset-inline-end:0; }
.image-gallery-drop-gap--between::after { inset-inline-end:calc(50% - 1px); }
.image-gallery-drop-gap--after::after { inset-inline-start:0; }
.image-gallery-tile { display:block; width:100%; min-width:0; padding:4px; border:1px solid var(--ant-color-border-secondary); border-radius:6px; background:var(--ant-color-bg-container); color:inherit; font:inherit; cursor:pointer; }
.image-gallery-tile:hover:not(:disabled) { border-color:var(--ant-color-primary-hover); }
.image-gallery-tile[aria-current="true"], .image-gallery-tile[aria-pressed="true"] { border-color:var(--ant-color-primary);
  background:var(--ant-color-primary-bg); outline:2px solid var(--ant-color-primary); outline-offset:-2px; }
.image-gallery-tile:focus-visible { outline:2px solid var(--preference-focus-color); outline-offset:1px; }
.image-gallery-grid li[data-swap-target="true"] .image-gallery-tile { background:var(--ant-color-primary-bg);
  outline:2px solid var(--ant-color-primary); outline-offset:-2px; }
.image-gallery-tile:disabled { cursor:default; opacity:.65; }
.image-gallery-thumbnail { position:relative; display:grid; height:64px; min-width:0; place-items:center; border-radius:4px; background:var(--ant-color-fill-quaternary); }
.image-gallery-thumbnail > :deep(img) { position:absolute; inset:0; width:100%; height:100%; object-fit:contain; }
.image-gallery-thumbnail > :deep(img + .image-gallery-placeholder) { display:none; }
.image-gallery-placeholder { width:16px; height:16px; color:var(--ant-color-text-tertiary); }
.image-gallery-quick-action { position:absolute; z-index:1; right:3px; display:grid; box-sizing:border-box; width:28px; height:28px;
  padding:0; place-items:center; border:0; border-radius:6px; background:none; color:var(--ant-color-text-secondary);
  cursor:pointer; opacity:0; pointer-events:none; }
.image-gallery-favorite { top:3px; }
.image-gallery-select { top:5px; inset-inline:5px auto; width:24px; height:24px; border-radius:50%; }
.image-gallery-more { bottom:3px; }
.image-gallery-grid li:hover .image-gallery-quick-action,
.image-gallery-grid li:focus-within .image-gallery-quick-action,
.image-gallery-grid--selecting .image-gallery-select,
.image-gallery-favorite[aria-pressed="true"], .image-gallery-more[aria-expanded="true"] { opacity:1; pointer-events:auto; }
.image-gallery-quick-action:focus-visible { outline:2px solid var(--preference-focus-color); outline-offset:-1px; }
.image-gallery-quick-action:disabled { cursor:default; }
.image-gallery-quick-action:not(:disabled):hover { color:var(--ant-color-primary-text); }
.image-gallery-quick-action:not(:disabled):hover .image-gallery-action-glyph,
.image-gallery-more[aria-expanded="true"] .image-gallery-action-glyph { background:var(--ant-color-primary-bg-hover); }
.image-gallery-action-glyph { display:grid; width:24px; height:24px; place-items:center; border-radius:50%; background:var(--ant-color-bg-elevated); }
.image-gallery-select[aria-pressed="true"] .image-gallery-action-glyph,
.image-gallery-select[aria-pressed="true"]:hover .image-gallery-action-glyph { background:var(--ant-color-primary); color:var(--ant-color-text-light-solid); }
.image-gallery-favorite .image-gallery-action-icon { width:16px; height:16px; }
.image-gallery-favorite[aria-pressed="true"] .image-gallery-action-icon { color:#eab308; }
.image-gallery-error { color:var(--ant-color-error); }
.image-gallery-actions { display:flex; align-items:center; gap:12px; padding:8px 16px; border-top:1px solid var(--ant-color-border-secondary); color:var(--ant-color-text-secondary); font-size:12px; }
.image-gallery-file-button { display:inline-flex; flex:none; align-items:center; justify-content:center; gap:var(--preference-action-gap, 8px); }
.image-gallery-file-icon { flex:none; width:16px; height:16px; }
.image-gallery-file-drop { position:fixed; z-index:10; pointer-events:none; }
.image-gallery-import-results { padding:0 var(--object-editor-content-inset) 10px;
  color:var(--ant-color-text-secondary); font-size:12px; line-height:1.5; }
.image-gallery-import-results summary { cursor:pointer; }
.image-gallery-import-results ul { max-height:84px; margin:4px 0 0; overflow:auto;
  padding-inline-start:18px; overflow-wrap:anywhere; }
@media (hover:none) {
  .image-gallery-quick-action { opacity:1; pointer-events:auto; }
}
:global(.image-gallery-move-menu .ant-dropdown-menu) { max-height:min(260px,60vh); overflow-y:auto; }
</style>
