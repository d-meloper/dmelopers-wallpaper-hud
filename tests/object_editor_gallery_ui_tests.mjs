import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import {
  installedUiModule, requireUi as require, root, stubModule, testFileModule, testModule,
} from '../tools/hud-node-test-loader.mjs'

const { parse, compileScript, compileTemplate } = require('@vue/compiler-sfc')
const { createRenderer, h, markRaw, nextTick, ref, shallowRef } = require('vue')
const componentDir = new URL('ui/src/features/assets/gallery/', root)
const filename = fileURLToPath(new URL('ObjectEditorImageGallery.vue', componentDir))
const { descriptor, errors } = parse(readFileSync(filename, 'utf8'), { filename })
assert.deepEqual(errors, [])
const script = compileScript(descriptor, { id: 'gallery-rebind' })
assert.deepEqual(compileTemplate({ source: descriptor.template.content, filename, id: 'gallery-rebind',
  compilerOptions: { bindingMetadata: script.bindings } }).errors, [])
const utility = (file, dependencies) => testFileModule(new URL(file, componentDir), dependencies)
const thumbnailCacheUrl = utility('galleryThumbnailCache.ts')
const galleryCacheUrl = utility('objectEditorGalleryCache.ts', { './galleryThumbnailCache': thumbnailCacheUrl })
const { createObjectEditorGalleryCache } = await import(galleryCacheUrl)
const galleryFilterUrl = utility('objectEditorGalleryFilter.ts')
const { gallerySources } = await import(galleryFilterUrl)
const sourceEntries = [
  { imported: false, sourceAssetId: 'builtin', sourceAssetName: 'Built-in Assets', sourceAssetBuiltin: true },
  { imported: false, sourceAssetId: 'installed', sourceAssetName: 'Built-in Assets' },
  { imported: true },
]
assert.deepEqual([...gallerySources(sourceEntries, '기본')], [['builtin', '기본'], ['installed', 'Built-in Assets']])
assert.deepEqual([...gallerySources(sourceEntries)], [['builtin', 'Built-in Assets'], ['installed', 'Built-in Assets']])
const bridgeUrl = stubModule(`let request = 0;
  export const sent = [];
  export const requestId = () => String(++request);
  export function listenNativeMessages(callback) {
    const webview = window.chrome?.webview;
    if (!webview) return;
    webview.addEventListener('message', callback);
    return () => webview.removeEventListener('message', callback);
  }
  export const send = command => sent.push(command);`)
const vueUrl = installedUiModule('vue')
const fileTransferUrl = utility('../../../fileTransfer.ts')
const galleryImportUrl = utility('useGalleryFileImport.ts', {
  vue: vueUrl,
  '../../../bridge': bridgeUrl,
  '../../../fileTransfer': fileTransferUrl,
})
const galleryCatalogRequestsUrl = utility('objectEditorGalleryCatalogRequests.ts', { '../../../bridge': bridgeUrl })
const placeholder = stubModule('export default {};')
const { default: gallery } = await import(testModule(script.content, {
  vue: vueUrl,
  'ant-design-vue': stubModule('export const Button = {}, Checkbox = {}, Dropdown = {}, Input = {}, Menu = {}, Modal = {};'),
  '../../../bridge': bridgeUrl,
  '../../../components/file-drop-surface/index.vue': placeholder,
  './ObjectEditorGalleryFolderActions.vue': placeholder,
  '../../editor/components/ObjectEditorSection.vue': placeholder,
  '../../editor/components/ObjectEditorSectionBar.vue': placeholder,
  './galleryThumbnailCache': thumbnailCacheUrl,
  './objectEditorGalleryCatalogRequests': galleryCatalogRequestsUrl,
  './objectEditorGalleryFilter': galleryFilterUrl,
  '../../../fileTransfer': fileTransferUrl,
  './useGalleryFileImport': galleryImportUrl,
}, filename))
const { sent } = await import(bridgeUrl)

// Run the real bridge consumers, watchers and directives with a controlled scroll viewport.
const webview = new EventTarget()
globalThis.window = Object.assign(new EventTarget(), { chrome: { webview } })
globalThis.document = Object.assign(new EventTarget(), { hidden: false })
globalThis.CSS = { escape: value => value }
const frames = new Map()
let frameSequence = 0
globalThis.requestAnimationFrame = callback => { frames.set(++frameSequence, callback); return frameSequence }
globalThis.cancelAnimationFrame = id => frames.delete(id)
async function paintFrame() {
  const pending = [...frames.values()]
  frames.clear()
  for (const callback of pending) callback()
  await nextTick()
}
const observers = []
globalThis.IntersectionObserver = class {
  observed = new Set()
  disconnected = false
  constructor(callback) { this.callback = callback; observers.push(this) }
  observe(node) { this.observed.add(node) }
  unobserve(node) { this.observed.delete(node) }
  disconnect() { this.disconnected = true; this.observed.clear() }
  visible(nodes) { this.callback(nodes.map(target => ({ target, isIntersecting: true }))) }
}
const renderer = createRenderer({ createComment: () => ({}), insert(node, parent) { node.parent = parent },
  remove() {}, parentNode: node => node.parent, nextSibling: () => null })
const fixture = { ...gallery, render: () => null }
const target = shallowRef({ galleryId: 'a', context: { session: 'editor', target: 'item', targetVersion: '1' } })
const galleryCache = createObjectEditorGalleryCache()
const galleryMounted = ref(true)
const child = ref()
const managing = ref(false)
const appliedEntries = []
const reopenedCatalogs = []
const app = renderer.createApp({ setup: () => () => galleryMounted.value ? h(fixture, { ...target.value, ref: child, galleryCache,
  korean: false, disabled: target.value.disabled === true, applying: target.value.applying === true,
  revealCurrent: target.value.galleryId !== 'a', canAdjustImages: true,
  collapsedFolders: new Set(), managing: managing.value, 'onUpdate:managing': value => { managing.value = value },
  sourceFilter: target.value.sourceFilter ?? { kind: 'all' },
  'onUpdate:sourceFilter': value => { target.value = { ...target.value, sourceFilter: value } },
  onApply: id => appliedEntries.push(id),
  onRetryCatalog: (...args) => reopenedCatalogs.push(args),
}) : null })
app.mount({})
let view = child.value.$.setupState
const tile = (entryId, folderId) => ({ dataset: { entryId, folderId },
  getClientRects: () => [{}], getBoundingClientRect: () => ({ top: 50, height: 50 }),
})
const aliases = [tile('first', 'favorites'), tile('first', 'icons')]
const second = tile('second', 'icons')
const third = tile('third', 'icons')
const observedFolders = []
const revealedTiles = []
const revealedFolders = []
const scroll = markRaw({
  scrollTop: 72, clientHeight: 300, tiles: [...aliases, second],
  focus() {},
  getBoundingClientRect: () => ({ top: 0 }),
  querySelectorAll() {
    const mounted = new Set(view.presentedFolders.map(panel => panel.id))
    return this.tiles.filter(node => mounted.has(node.dataset.folderId))
  },
  querySelector(selector) {
    const match = /^\[data-folder-id="([^"]+)"\]\[data-entry-id="([^"]+)"\]$/.exec(selector)
    if (match) {
      revealedTiles.push(match.slice(1))
      return this.querySelectorAll().find(node => node.dataset.folderId === match[1] && node.dataset.entryId === match[2])
    }
    const id = /^\[data-gallery-folder="([^"]+)"\]$/.exec(selector)?.[1]
    if (!id || !view.presentedFolders.some(panel => panel.id === id)) return null
    observedFolders.push(id)
    return { querySelectorAll: () => this.tiles.filter(node => node.dataset.folderId === id),
      scrollIntoView: () => revealedFolders.push(id) }
  },
})
view.scrollArea = scroll
function targetThumb(node) {
  const span = { image: undefined, updates: 0, ownerDocument: { createElement: () => ({
    remove: () => { span.image = undefined; ++span.updates },
  }) }, querySelector: () => span.image, prepend(image) { this.image = image; ++this.updates } }
  view.vGalleryThumbnail.mounted(span, { value: node.dataset.entryId })
  return span
}
const [favoriteThumb, iconThumb] = aliases.map(targetThumb)
const secondThumb = targetThumb(second)
const thirdThumb = targetThumb(third)
const action = name => sent.filter(command => command.action === `objectEditor.${name}`)
const receive = async data => { webview.dispatchEvent(new MessageEvent('message', { data })); await nextTick() }
const thumbnailKey = name => createHash('sha256').update(name).digest('hex')
const entry = (id, favorite = false) => ({ id, thumbnailKey: thumbnailKey(id), name: id, folderId: 'icons', favorite })
const folder = (id, entries) => ({ id, label: { 'en-US': id }, entries })
const catalog = [folder('favorites', [entry('first', true)]), folder('icons', [entry('first', true), entry('second'), entry('third')]),
  folder('tools', [])]
const ready = (id, fields) => receive({ kind: 'objectEditorGalleryCatalog', galleryId: id, requestId: id, status: 'ok', ...fields })
const thumb = (request, source) => receive({ kind: 'objectEditorGalleryThumbnail', galleryId: request.galleryId,
  requestId: request.requestId, entryId: request.entryId, status: 'ok', source: `data:image/png;base64,${source}` })
const switchTo = async (galleryId, targetVersion, slotOnly = false) => {
  target.value = { galleryId, slotOnly, context: { session: 'editor', target: slotOnly ? 'slot' : 'item', targetVersion } }
  await nextTick()
}

assert.equal(action('galleryOpen')[0].catalogKey, undefined)
assert.equal(view.showToolbar, true)
await ready('a', { catalogKey: 'edition-1', folders: catalog, currentEntryId: 'first' })
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['favorites'])
assert.equal(observers.length, 1)
assert.deepEqual([...observers[0].observed], [aliases[0]])
observers[0].visible(scroll.tiles)
assert.equal(action('galleryThumbnail').at(-1).entryId, 'first')
await paintFrame()
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['favorites'])
await paintFrame()
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['favorites', 'icons'])
await paintFrame()
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['favorites', 'icons', 'tools'])
assert.deepEqual(observedFolders, ['icons', 'tools'])
observers[0].visible(scroll.tiles)
await thumb(action('galleryThumbnail').at(-1), 'first-bytes')
const pendingBeforeSwitch = action('galleryThumbnail').at(-1)
assert.equal(pendingBeforeSwitch.entryId, 'second')
assert.equal(favoriteThumb.image.src, iconThumb.image.src)
const originalFolders = view.folders
const originalImage = iconThumb.image

await switchTo('b', '2')
assert.equal(action('galleryOpen').at(-1).catalogKey, 'edition-1')
assert.equal(action('galleryClose').length, 0)
assert.strictEqual(view.folders, originalFolders)
assert.strictEqual(iconThumb.image, originalImage)
assert.equal(view.tileDisabled, true)
await ready('a', { catalogKey: 'stale', folders: [] })
await ready('b', { requestId: 'foreign', catalogKey: 'stale', folders: [] })
assert.equal(view.loading, true, 'only the current gallery and request can finish opening')
assert.strictEqual(view.folders, originalFolders)
await thumb(pendingBeforeSwitch, 'stale-second')
assert.equal(secondThumb.image, undefined)
scroll.tiles.push(third)
view.observeTiles()
observers[0].callback([{ target: second, isIntersecting: false }, { target: third, isIntersecting: true }])
await ready('b', { catalogKey: 'edition-1', catalogReused: true, currentEntryId: 'second' })
assert.equal(view.currentEntryId, 'second')
assert.deepEqual(revealedTiles.at(-1), ['icons', 'second'], 'a reused catalog still reveals the new canvas selection')
const selectedBeforeScroll = action('galleryThumbnail').at(-1)
assert.deepEqual([selectedBeforeScroll?.galleryId, selectedBeforeScroll?.entryId], ['b', 'second'],
  'request the selected image before the previous viewport catches up')
observers[0].callback([{ target: third, isIntersecting: false }, { target: second, isIntersecting: true }])
scroll.tiles.pop()
const selectionScroll = scroll.scrollTop
const receiveApplied = (id, galleryId = 'b') => receive({ kind: 'objectEditorGallerySelection', galleryId, currentEntryId: id })
target.value = { ...target.value, applying: true, pendingEntryId: 'third' }
await nextTick()
assert.equal(view.tileDisabled, false, 'other tiles remain available while an image is being applied')
assert.equal(view.footerStatus, undefined, 'applying a catalog entry leaves the gallery footer in place')
assert.equal(view.currentEntryId, 'second', 'pending requests do not replace the accepted selection')
await receiveApplied('first', 'a')
assert.equal(view.currentEntryId, 'second', 'a receipt from a detached gallery cannot replace the selection')
await receiveApplied('first')
assert.equal(view.currentEntryId, 'first')
target.value = { ...target.value, applying: false, pendingEntryId: undefined }
await nextTick()
assert.equal(view.currentEntryId, 'first', 'finishing a rejected newer request keeps the last approved image')
await receiveApplied('second')
assert.equal(view.currentEntryId, 'second')
await receiveApplied('first')
assert.equal(view.currentEntryId, 'first', 'reapplying the same entry after Undo highlights the newly applied image')
await receiveApplied('second')
assert.equal(view.currentEntryId, 'second')
assert.equal(view.tileDisabled, false)
assert.strictEqual(view.folders, originalFolders)
assert.strictEqual(iconThumb.image, originalImage)
assert.deepEqual([favoriteThumb.updates, iconThumb.updates, scroll.scrollTop], [1, 1, selectionScroll])
assert.equal(observers.length, 1)
assert.equal(observers[0].disconnected, false)
assert.deepEqual(action('galleryThumbnail').map(({ galleryId, entryId }) => [galleryId, entryId]),
  [['a', 'first'], ['a', 'second'], ['b', 'second']])
await thumb(action('galleryThumbnail').at(-1), 'second-bytes')
assert.equal(secondThumb.image.src, 'data:image/png;base64,second-bytes')

target.value = { ...target.value, applying: true, pendingEntryId: undefined }
await nextTick()
assert.equal(view.tileDisabled, true, 'the file picker still serializes input while it is open')
assert.deepEqual(view.footerStatus, { message: 'Loading image…', error: false })
target.value = { ...target.value, applying: false }
await nextTick()

// The native pending selection model disables input before its old thumbnail receipt arrives.
scroll.tiles.push(third)
view.observeTiles()
observers[0].visible([third])
const pausedThumbnail = action('galleryThumbnail').at(-1)
target.value = { ...target.value, applying: true, pendingEntryId: 'first' }
await nextTick()
await receive({ kind: 'objectEditorGalleryThumbnail', galleryId: 'b', requestId: pausedThumbnail.requestId,
  entryId: 'third', status: 'paused' })
assert.equal(action('galleryThumbnail').at(-1), pausedThumbnail, 'keep background work paused while applying an image')
target.value = { ...target.value, applying: false, pendingEntryId: undefined }
await nextTick()
assert.notEqual(action('galleryThumbnail').at(-1), pausedThumbnail, 'resume a preempted thumbnail without a transport retry delay')
const rejectedDuringHandoff = action('galleryThumbnail').at(-1)
assert.deepEqual([rejectedDuringHandoff.galleryId, rejectedDuringHandoff.entryId], ['b', 'third'])
target.value = { ...target.value, disabled: true }
await nextTick()
assert.equal(view.tileDisabled, true)
await receive({ kind: 'objectEditorGalleryThumbnail', galleryId: 'b', requestId: rejectedDuringHandoff.requestId,
  entryId: 'third', status: 'unavailable' })
assert.equal(thirdThumb.image, undefined)
assert.equal(action('galleryThumbnail').at(-1), rejectedDuringHandoff)
await switchTo('handoff', '3')
await ready('handoff', { catalogKey: 'edition-1', catalogReused: true, currentEntryId: 'second' })
const retriedAfterHandoff = action('galleryThumbnail').at(-1)
assert.deepEqual([retriedAfterHandoff.galleryId, retriedAfterHandoff.entryId], ['handoff', 'third'],
  'retry a visible tile rejected during old selection handoff after reusing its catalog')
assert.equal(observers.length, 1)
assert.strictEqual(iconThumb.image, originalImage)
await thumb(retriedAfterHandoff, 'third-bytes')
assert.equal(thirdThumb.image.src, 'data:image/png;base64,third-bytes')

scroll.tiles = [...aliases]
const layout = [catalog[0], folder('icons', [entry('first', true)])]
await receive({ kind: 'objectEditorGalleryLayoutChanged', galleryId: 'handoff', catalogKey: 'edition-2', folders: layout, status: 'ok' })
assert.equal(view.currentEntryId, '')
assert.equal(secondThumb.image, undefined)
assert.strictEqual(iconThumb.image, originalImage)
const layoutFolders = view.folders
await switchTo('c', '3')
assert.equal(action('galleryOpen').at(-1).catalogKey, 'edition-2')
await ready('c', { catalogKey: 'edition-2', catalogReused: true, currentEntryId: '' })
assert.strictEqual(view.folders, layoutFolders)
assert.strictEqual(iconThumb.image, originalImage)

// Leaving the gallery releases its DOM and tasks and keeps the validated catalog and PNGs.
galleryMounted.value = false
await nextTick()
assert.equal(observers[0].disconnected, true)
assert.equal(iconThumb.image, undefined)
assert.strictEqual(galleryCache.catalog(false).folders, layoutFolders)
assert.equal(galleryCache.thumbnails.get(thumbnailKey('first')).source, originalImage.src)
assert.deepEqual(action('galleryClose').map(({ galleryId, catalogKey }) => [galleryId, catalogKey]), [['c', 'edition-2']])

await switchTo('reopen', '3')
galleryMounted.value = true
await nextTick()
view = child.value.$.setupState
view.scrollArea = scroll
assert.equal(action('galleryOpen').at(-1).catalogKey, 'edition-2')
assert.deepEqual(view.folders, [], 'do not display a catalog before validating the new attachment')
const requestsBeforeReopen = action('galleryThumbnail').length
await ready('reopen', { catalogKey: 'edition-2', catalogReused: true, currentEntryId: 'first' })
assert.strictEqual(view.folders, layoutFolders)
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['icons'], 'start with the real folder instead of its favorite alias')
assert.deepEqual(revealedTiles.at(-1), ['icons', 'first'])
const reopenedThumb = targetThumb(aliases[1])
assert.deepEqual([...observers[1].observed], [aliases[1]])
observers[1].visible([aliases[1]])
assert.equal(reopenedThumb.image.src, originalImage.src)
assert.equal(action('galleryThumbnail').length, requestsBeforeReopen)
await paintFrame()
await paintFrame()
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['favorites', 'icons'], 'keep the saved order after presentation')

// Loading a new catalog preserves unchanged thumbnails and fetches the new selection first.
await switchTo('changed', '4')
scroll.tiles = [...aliases, second, third]
const requestsBeforeRefresh = action('galleryThumbnail').length
await ready('changed', { catalogKey: 'edition-3', folders: catalog, currentEntryId: 'second' })
assert.notStrictEqual(view.folders, layoutFolders)
assert.equal(reopenedThumb.image.src, originalImage.src)
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['favorites', 'icons', 'tools'])
assert.deepEqual(revealedTiles.at(-1), ['icons', 'second'])
observers[1].visible([aliases[1], second, third])
assert.equal(action('galleryThumbnail').length, requestsBeforeRefresh + 1)
assert.deepEqual([action('galleryThumbnail').at(-1).galleryId, action('galleryThumbnail').at(-1).entryId], ['changed', 'second'])

await switchTo('slot', '4', true)
assert.equal(action('galleryOpen').at(-1).catalogKey, undefined)
assert.deepEqual(view.folders, [])
assert.equal(observers[1].disconnected, true)
assert.equal(reopenedThumb.image, undefined)
assert.equal(action('galleryClose').length, 1)
scroll.tiles = [tile('slot-first', 'drop'), tile('slot-current', 'drop')]
await ready('slot', { catalogKey: 'slot-edition', folders: [folder('drop', scroll.tiles.map(({ dataset }) =>
  ({ ...entry(dataset.entryId), folderId: 'drop' })))], currentEntryId: 'slot-current' })
assert.deepEqual(view.presentedFolders.map(panel => panel.id), ['drop'])
observers[2].visible(scroll.tiles)
assert.equal(action('galleryThumbnail').at(-1).entryId, 'slot-current', 'single-folder opens also prioritize the current image')
await switchTo('after-slot', '5')
assert.equal(action('galleryOpen').at(-1).catalogKey, 'edition-3')
const filter = { kind: 'selected', assetIds: new Set(), imported: false }
target.value = { ...target.value, sourceFilter: filter }
await nextTick()
scroll.tiles = [...aliases]
await ready('after-slot', { catalogKey: 'edition-3', catalogReused: true, currentEntryId: 'first' })
assert.deepEqual(revealedTiles.at(-1), ['icons', 'first'])
assert.deepEqual(view.visibleFolders.flatMap(folder => folder.entries.map(entry => entry.id)), ['first', 'first'],
  'a hidden selection is revealed without expanding the saved source filter')
assert.strictEqual(target.value.sourceFilter, filter)
const requestsAfterSlot = action('galleryThumbnail').length
observers[3].visible([aliases[1]])
assert.equal(reopenedThumb.image.src, originalImage.src)
assert.equal(action('galleryThumbnail').length, requestsAfterSlot)

// One selection spans folders and favorite aliases, while native replies are tied to each request.
await switchTo('batch', '6')
const imported = (id, favorite = false) => ({ ...entry(id, favorite), folderId: 'custom', imported: true, canDelete: true })
const moveFolder = (id, entries) => ({ ...folder(id, entries), acceptsImages: true })
const personalOne = imported('personal-a', true)
const personalTwo = imported('personal-b')
let batchFolders = [folder('favorites', [personalOne]), moveFolder('icons', [entry('first')]),
  moveFolder('tools', []), folder('custom', [personalOne, personalTwo])]
await ready('batch', { catalogKey: 'batch-start', folders: batchFolders, currentEntryId: 'first' })
const row = (id, folderId) => view.folders.find(folder => folder.id === folderId).entries.find(entry => entry.id === id)
const replyTo = (request, fields) => receive({ kind: 'objectEditorGalleryMutation', galleryId: request.galleryId,
  requestId: request.requestId, ...fields })
let focusCount = 0
const focus = { getClientRects: () => [{}], isConnected: true, focus: () => { ++focusCount } }
view.toggleEntry(row('personal-a', 'custom'), focus)
assert.deepEqual(view.selectedEntries.map(entry => entry.id), ['personal-a'])
assert.equal(view.selectionCanDelete, true)
view.toggleEntry(row('personal-a', 'favorites'), focus)
assert.equal(view.selecting, false, 'favorite and actual folder share selection')
view.activateEntry(row('first', 'icons'), focus)
assert.deepEqual(appliedEntries, ['first'])
view.toggleEntry(row('personal-a', 'custom'), focus)
view.activateEntry(row('first', 'icons'), focus)
assert.deepEqual(appliedEntries, ['first'], 'clicking the thumbnail in selection mode does not apply it')
assert.deepEqual(view.selectedEntries.map(entry => entry.id), ['personal-a', 'first'])
assert.equal(view.selectionCanDelete, false, 'an asset image in the selection hides batch delete')
view.deleteSelection(focus)
assert.equal(action('galleryDelete').length, 0, 'no delete request with an asset image in the selection')
view.moveSelection('tools')
const moving = action('galleryMove').at(-1)
assert.deepEqual(moving.entryIds, ['personal-a', 'first'])
assert.equal(moving.folderId, 'tools')
assert.equal(moving.entryId, undefined)
const movedOne = { ...personalOne, folderId: 'tools' }
const movedAsset = { ...entry('first'), folderId: 'tools' }
batchFolders = [folder('favorites', [movedOne]), moveFolder('icons', []), moveFolder('tools', [movedOne, movedAsset]),
  folder('custom', [personalTwo])]
await replyTo(moving, { status: 'ok', folders: batchFolders, catalogKey: 'batch-moved' })
assert.equal(view.selecting, false)
assert.equal(view.currentEntryId, 'first')
assert.equal(focusCount, 1, 'completed move restores focus to the selection origin')

view.chooseMenuAction(row('personal-b', 'custom'), 'custom', 'delete', new Event('click'))
const singleDelete = action('galleryDelete').at(-1)
assert.equal(singleDelete.entryId, 'personal-b')
assert.equal(singleDelete.confirmationToken, undefined)
await replyTo(singleDelete, { status: 'confirmation-required', affectedCount: 0, confirmationToken: 'single-ticket' })
assert.equal(view.deletePrompt.affectedCount, 0, 'unused personal images also require confirmation')
assert.equal(view.deleteName, 'personal-b')
assert.equal(managing.value, true, 'history stays locked while waiting for confirmation')
view.dismissDelete()
await nextTick()
assert.equal(managing.value, false)
assert.equal(action('galleryDelete').length, 1, 'cancel sends no deletion')

view.toggleEntry(row('personal-a', 'tools'), focus)
view.toggleEntry(row('personal-b', 'custom'), focus)
view.deleteSelection(focus)
const deleting = action('galleryDelete').at(-1)
assert.deepEqual(deleting.entryIds, ['personal-a', 'personal-b'])
await replyTo(deleting, { status: 'confirmation-required', affectedCount: 2, confirmationToken: 'batch-ticket' })
assert.equal(view.deleteCount, 2)
view.confirmDelete()
const confirming = action('galleryDelete').at(-1)
assert.deepEqual(confirming.entryIds, deleting.entryIds)
assert.equal(confirming.confirmationToken, 'batch-ticket')
const afterDelete = [moveFolder('icons', []), moveFolder('tools', [movedAsset]), folder('custom', [])]
await replyTo(confirming, { status: 'ok', folders: afterDelete, catalogKey: 'batch-deleted' })
assert.equal(view.deletePrompt, undefined)
assert.equal(managing.value, false)
assert.equal(view.selecting, false)
assert.equal(view.currentEntryId, 'first')
view.toggleEntry(row('first', 'tools'), focus)
let escaped = false
view.cancelSelectionOnEscape({ key: 'Escape', preventDefault() {}, stopPropagation: () => { escaped = true } })
assert.equal(escaped, true)
assert.equal(view.selecting, false)
view.toggleEntry(row('first', 'tools'), focus)
await switchTo('batch-next', '7')
assert.equal(view.selecting, false, 'an editor target change drops the old selection')
await ready('batch-next', { catalogKey: 'batch-deleted', catalogReused: true, currentEntryId: 'first' })

// The gallery claims menus' Escape before the root handles edit-mode exit.
const escape = (fields = {}) => Object.assign(new Event('keydown', { cancelable: true }), { key: 'Escape', ...fields })
view.sourceMenuOpen = true
const composedEscape = escape({ isComposing: true })
document.dispatchEvent(composedEscape)
assert.equal(composedEscape.defaultPrevented, false)
assert.equal(view.sourceMenuOpen, true)
const repeatedEscape = escape({ repeat: true })
document.dispatchEvent(repeatedEscape)
assert.equal(repeatedEscape.defaultPrevented, true)
assert.equal(view.sourceMenuOpen, true)
const menuEscape = escape()
document.dispatchEvent(menuEscape)
assert.equal(menuEscape.defaultPrevented, true)
assert.equal(view.sourceMenuOpen, false)
const unclaimedEscape = escape()
document.dispatchEvent(unclaimedEscape)
assert.equal(unclaimedEscape.defaultPrevented, false)

globalThis.Element = class {
  constructor(toolbar = false) { this.toolbar = toolbar }
  closest(selector) { return this.toolbar && selector === '.object-editor-section-bar' ? this : null }
}
scroll.getBoundingClientRect = () => ({ top: 0, left: 0, width: 320, bottom: 300 })
const dropEvent = (files, isToolbar = false) => ({
  target: new Element(isToolbar), dataTransfer: { types: ['Files'], files, dropEffect: 'none' },
  defaultPrevented: false, preventDefault() { this.defaultPrevented = true },
})
const small = new File([Uint8Array.of(1, 2, 3)], '보관 그림 🧪.png')
const toolbarDrop = dropEvent([small], true)
view.overGallery(toolbarDrop)
await view.dropOnGallery(toolbarDrop)
assert.equal(toolbarDrop.dataTransfer.dropEffect, 'none')
assert.equal(action('galleryUpload').length, 0)
const outsideDrop = Object.assign(new Event('drop', { cancelable: true }), { dataTransfer: toolbarDrop.dataTransfer })
window.dispatchEvent(outsideDrop)
assert.equal(outsideDrop.defaultPrevented, true, 'external file drops outside the list cannot navigate the WebView')

target.value = { ...target.value, sourceFilter: { kind: 'selected', assetIds: new Set(), imported: false } }
await nextTick()
const large = new File([new Uint8Array(128 * 1024 + 1)], 'second.png')
const externalDrop = dropEvent([large, new File(['unsupported'], 'wrong.txt'), small, new File(['damaged'], 'broken.png')])
view.enterGallery(externalDrop)
view.overGallery(externalDrop)
assert.equal(externalDrop.dataTransfer.dropEffect, 'copy')
assert.equal(view.droppedFileOverlay.height, '220px')
const importing = view.dropOnGallery(externalDrop)
assert.equal(view.droppedFileOverlay, undefined)
await nextTick()
assert.equal(managing.value, true)

let uploadIndex = 0
async function nextUpload(phase, fields = {}, failure) {
  let turns = 0
  while (!action('galleryUpload')[uploadIndex]) {
    assert.ok(view.droppingFiles, 'the drop remains active until its receipt')
    assert.ok(++turns <= 50, `expected upload phase ${phase}`)
    await new Promise(resolve => setImmediate(resolve))
  }
  const request = action('galleryUpload')[uploadIndex++]
  assert.equal(request.phase, phase)
  assert.equal(request.galleryId, 'batch-next')
  for (const [key, value] of Object.entries(fields)) assert.equal(request[key], value)
  if (phase !== 'commit') await receive({ kind: 'objectEditorGalleryUpload', galleryId: request.galleryId,
    requestId: request.requestId, status: failure ? 'unavailable' : 'ok', reason: failure })
  return request
}
const begin = await nextUpload('begin', { count: 4 })
await nextUpload('fileBegin', { fileIndex: 0, size: large.size, batchId: begin.batchId })
const firstChunk = await nextUpload('chunk', { fileIndex: 0, offset: 0 })
assert.equal(Buffer.from(firstChunk.data, 'base64').byteLength, 128 * 1024)
await nextUpload('chunk', { fileIndex: 0, offset: 128 * 1024, data: 'AA==' })
await nextUpload('fileFinish', { fileIndex: 0 })
await nextUpload('fileBegin', { fileIndex: 1, name: 'wrong.txt' }, 'unsupported-format')
await nextUpload('fileAbort', { fileIndex: 1 })
await nextUpload('fileBegin', { fileIndex: 2, name: small.name })
await nextUpload('chunk', { fileIndex: 2, data: 'AQID' })
await nextUpload('fileFinish', { fileIndex: 2 })
await nextUpload('fileBegin', { fileIndex: 3 })
await nextUpload('chunk', { fileIndex: 3 })
await nextUpload('fileFinish', { fileIndex: 3 })
const commitDrop = await nextUpload('commit')
const added = imported('dropped-image')
await receive({ kind: 'objectEditorGalleryFileImport', galleryId: 'batch-next', requestId: commitDrop.requestId,
  source: 'drop', status: 'ok', files: [
    { index: 0, name: large.name, status: 'added', thumbnailKey: added.thumbnailKey },
    { index: 2, name: small.name, status: 'duplicate', thumbnailKey: added.thumbnailKey },
    { index: 3, name: 'broken.png', status: 'failed', reason: 'unreadable' },
  ] })
await importing
await nextTick()
assert.equal(managing.value, false)
assert.deepEqual(view.skippedFiles.map(file => [file.name, view.skippedFileReason(file)]), [
  ['wrong.txt', 'Unsupported image format.'], [small.name, 'Already in the library.'],
  ['broken.png', 'The image file could not be read.'],
])
assert.deepEqual(reopenedCatalogs.at(-1), ['batch-next', true])
assert.deepEqual(appliedEntries, ['first'], 'the drop never applies an entry to the object')
assert.equal(view.importedChecked, true, 'an added image enables the imported source')
await switchTo('drop-saved', '7')
scroll.tiles.push(tile(added.id, 'custom'))
await ready('drop-saved', { catalogKey: 'with-drop', folders: [...afterDelete.slice(0, -1), folder('custom', [added])],
  currentEntryId: 'first' })
assert.deepEqual(revealedTiles.at(-1), ['custom', added.id])
assert.equal(view.currentEntryId, 'first', 'the newly added image is revealed without changing the current selection')
assert.equal(view.addedFileCount, 1, 'the results survive native catalog reattachment')
await receive({ kind: 'objectEditorGalleryFileImport', galleryId: 'drop-saved', source: 'picker', status: 'ok',
  files: [{ index: 0, name: 'repeat.png', status: 'duplicate', thumbnailKey: added.thumbnailKey }] })
assert.deepEqual(reopenedCatalogs, [['batch-next', true]], 'duplicates alone do not reload the catalog')

target.value = { ...target.value, sourceFilter: { kind: 'selected', assetIds: new Set(), imported: false } }
await nextTick()
view.openFolderDialog()
view.folderName = 'Empty folder'
view.saveFolderName()
const createFolder = action('galleryCreateFolder').at(-1)
assert.equal(createFolder.name, 'Empty folder')
const emptyFolder = { ...moveFolder('folder-personal', []), userCreated: true, canRename: true }
const withEmptyFolder = [...afterDelete.slice(0, -1), emptyFolder, folder('custom', [added])]
await replyTo(createFolder, { status: 'ok', folders: withEmptyFolder, catalogKey: 'with-empty-folder' })
const displayedFolder = () => view.folderPanels.find(folder => folder.id === emptyFolder.id)
assert.equal(displayedFolder().expanded, true, 'a new empty folder expands under the current source filter')
assert.deepEqual(displayedFolder().entries, [])
assert.equal(displayedFolder().filteredEmpty, false)
assert.deepEqual(revealedFolders, [emptyFolder.id])
assert.ok(view.moveFolders.some(folder => folder.id === emptyFolder.id))

const filterHiddenImage = { ...added, folderId: emptyFolder.id }
await receive({ kind: 'objectEditorGalleryLayoutChanged', galleryId: 'drop-saved', status: 'ok',
  catalogKey: 'with-filtered-folder', folders: [...afterDelete.slice(0, -1), { ...emptyFolder, entries: [filterHiddenImage] }, folder('custom', [])] })
assert.equal(displayedFolder().filteredEmpty, true, 'a filtered folder remains available without implying it is empty')
await receive({ kind: 'objectEditorGalleryLayoutChanged', galleryId: 'drop-saved', status: 'ok',
  catalogKey: 'with-empty-folder', folders: withEmptyFolder })
assert.equal(displayedFolder().filteredEmpty, false, 'the last image moving out leaves an empty folder')

await switchTo('reopen-empty-folder', '8')
await ready('reopen-empty-folder', { catalogKey: 'with-empty-folder', catalogReused: true })
assert.deepEqual(displayedFolder().entries, [], 'the empty folder survives reopening')

await switchTo('unacknowledged', '9')
assert.equal(action('galleryClose').length, 1, 'a rebind leaves the acknowledged native catalog available')
app.unmount()
assert.deepEqual(action('galleryClose').map(({ galleryId, targetVersion, catalogKey }) => [galleryId, targetVersion, catalogKey]),
  [['c', '3', 'edition-2'], ['unacknowledged', '9', 'with-empty-folder'], ['reopen-empty-folder', '8', 'with-empty-folder']])
await ready('unacknowledged', { catalogKey: 'late', folders: [] })
assert.equal(galleryCache.catalog(false).key, 'with-empty-folder', 'a detached gallery cannot accept its late catalog')

console.log('ObjectEditor gallery progress, focus, cache identity, empty folders, selection, file staging, results and Escape checks passed')
