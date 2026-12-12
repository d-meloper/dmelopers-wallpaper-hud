<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import type { JsonObject, WireUnsigned } from '../../../bridge'
import { requestId, send } from '../../../bridge'
import { compareWireUnsigned } from '../../../userEditPatch'

const props = defineProps<{
  context: JsonObject, source?: string, token?: string, animated?: boolean,
  requestWindow?: { nextAt: number },
  mixed?: boolean, active: boolean, disabled: boolean, actionLabel: string, hoverLabel: string, mixedLabel: string, emptyLabel: string,
  readOnly?: boolean, composed?: boolean, loadingLabel?: string, unavailableLabel?: string,
}>()
const emit = defineEmits<{ activate: [] }>()
const element = ref<HTMLElement>()
const source = ref(props.source || '')
const documentVisible = ref(!document.hidden)
const inViewport = ref(false)
const failed = ref(false)
const finished = ref(false)
const empty = ref(false)
const identity = computed(() => JSON.stringify([
  props.composed, props.context.session, props.context.targetVersion, props.context.sceneId,
  props.context.targetEpoch, props.context.bindingToken, props.context.target, props.token, props.source, props.mixed,
  props.context.target === 'slot' ? props.context.selectionIds : undefined,
]))
const playing = computed(() => props.active && !!props.token && !props.mixed && documentVisible.value && inViewport.value &&
  (props.composed || !props.readOnly && props.animated && !failed.value && !finished.value))
let observer: IntersectionObserver | undefined
let timer: ReturnType<typeof setTimeout> | undefined
let requestDeadline: ReturnType<typeof setTimeout> | undefined
let pending: { id: string, identity: string, notifiedRevision?: WireUnsigned } | undefined
let composedView: { id: string, token: string, context: JsonObject } | undefined
let paintRevision: WireUnsigned | undefined
let notifiedRevision: WireUnsigned | undefined
let elapsedMs = 0
let activeSince: number | undefined
let nextRequestAt = 0
let lastFrame: number | undefined = props.source ? 0 : undefined
let decodingSource: string | undefined
let lastGoodSource = props.source || ''
let disposed = false
const nextAllowedRequest = () => Math.max(nextRequestAt, props.requestWindow?.nextAt ?? 0)
const newerPaint = (known: WireUnsigned | undefined) => compareWireUnsigned(notifiedRevision, known) > 0
const wantsFrame = () => !props.composed || !failed.value &&
  (paintRevision === undefined || newerPaint(paintRevision) || props.animated && !finished.value)

function isPaintRevision(value: unknown): value is WireUnsigned {
  return typeof value === 'string' ? /^\d+$/.test(value) :
    typeof value === 'number' && Number.isSafeInteger(value) && value >= 0
}

function endRequest() {
  pending = undefined
  clearTimeout(requestDeadline); requestDeadline = undefined
}
function detachComposedView() {
  const view = composedView
  if (!view) return
  composedView = undefined
  paintRevision = undefined; notifiedRevision = undefined
  try {
    send({ ...view.context, action: 'objectEditor.previewClose', previewToken: view.token,
      imageStyleToken: view.token, detailPreviewId: view.id })
  } catch { /* The WebView may already be closing. */ }
}

function pause() {
  if (activeSince !== undefined) elapsedMs += Math.max(0, performance.now() - activeSince)
  activeSince = undefined
  clearTimeout(timer); timer = undefined
  endRequest(); detachComposedView()
}
function schedule() {
  if (disposed || !playing.value || !wantsFrame() || timer !== undefined || pending || decodingSource) return
  timer = setTimeout(requestFrame, Math.max(0, Math.ceil(nextAllowedRequest() - performance.now())))
}
function requestFrame() {
  timer = undefined
  if (disposed || !playing.value || !wantsFrame() || pending || activeSince === undefined) return
  const now = performance.now()
  if (now < nextAllowedRequest()) { schedule(); return }
  nextRequestAt = now + 50
  if (props.requestWindow) props.requestWindow.nextAt = nextRequestAt
  const id = requestId()
  pending = { id, identity: identity.value, notifiedRevision }
  try {
    if (props.composed && props.token && !composedView)
      composedView = { id: requestId(), token: props.token, context: props.context }
    const composed = composedView
    if (composed) {
      requestDeadline = setTimeout(() => {
        if (pending?.id !== id) return
        const retry = newerPaint(pending.notifiedRevision)
        endRequest(); failed.value = !retry
        if (retry) schedule()
      }, 5000)
    }
    send({ ...props.context, action: 'objectEditor.previewFrame', requestId: id,
      previewToken: props.token, elapsedMs: elapsedMs + Math.max(0, now - activeSince),
      ...(lastFrame === undefined ? {} : { previousFrame: lastFrame }),
      ...(composed ? { imageStyleToken: composed.token, detailPreviewId: composed.id, previousPaintRevision: paintRevision } : {}) })
  } catch {
    failed.value = true
    pause()
  }
}
function receive(event: MessageEvent) {
  const message = event.data
  const revision = message?.paintRevision
  if (message?.kind === 'objectEditorComposedPreviewChanged' && composedView &&
    message.detailPreviewId === composedView.id && message.imageStyleToken === composedView.token &&
    isPaintRevision(revision) && compareWireUnsigned(revision, notifiedRevision) > 0) {
    notifiedRevision = revision
    if (newerPaint(paintRevision)) { failed.value = false; schedule() }
    return
  }
  if (message?.kind !== 'objectEditorPreviewFrame' || !pending ||
    message.requestId !== pending.id || pending.identity !== identity.value ||
    message.session !== props.context.session || String(message.targetVersion) !== String(props.context.targetVersion) ||
    message.target !== props.context.target || message.previewToken !== props.token ||
    (props.composed && (!composedView || message.detailPreviewId !== composedView.id ||
      message.imageStyleToken !== composedView.token))) return
  const notifiedAtRequest = pending.notifiedRevision
  endRequest()
  if (message.status !== 'ok') {
    failed.value = !props.composed || !newerPaint(notifiedAtRequest)
    if (!props.composed) pause()
    else if (!failed.value) schedule()
    return
  }
  if (props.composed) {
    paintRevision = isPaintRevision(revision) ? revision : 0
    empty.value = message.empty === true
    if (empty.value) lastGoodSource = source.value = ''
  }
  if (typeof message.source === 'string' && message.source && message.source !== source.value) {
    decodingSource = message.source; source.value = message.source
  }
  if (Number.isSafeInteger(message.frame) && message.frame >= 0) lastFrame = message.frame
  finished.value = message.finished === true
  schedule()
}
function visibilityChanged() { documentVisible.value = !document.hidden }
function imageLoaded() {
  lastGoodSource = source.value; decodingSource = undefined; schedule()
}
function imageFailed() {
  failed.value = true; decodingSource = undefined
  if (!props.composed) pause()
  source.value = source.value === lastGoodSource ? '' : lastGoodSource
}
function resume() {
  if (activeSince === undefined) activeSince = performance.now()
  if (props.composed && !composedView) { failed.value = false; empty.value = false }
  schedule()
}
watch(identity, () => {
  pause(); elapsedMs = 0; lastFrame = props.source ? 0 : undefined
  decodingSource = undefined; lastGoodSource = props.source || ''
  source.value = props.source || ''; failed.value = false; finished.value = false; empty.value = false
  if (playing.value) resume()
}, { flush: 'sync' })
watch(playing, value => {
  if (value) resume()
  else pause()
}, { flush: 'sync' })
onMounted(() => {
  if (props.readOnly && !props.composed) return
  window.chrome?.webview?.addEventListener('message', receive)
  document.addEventListener('visibilitychange', visibilityChanged)
  observer = new IntersectionObserver(entries => { inViewport.value = entries.some(entry => entry.isIntersecting && entry.intersectionRatio > 0) })
  if (element.value) observer.observe(element.value)
})
onBeforeUnmount(() => {
  disposed = true; pause(); observer?.disconnect()
  document.removeEventListener('visibilitychange', visibilityChanged)
  window.chrome?.webview?.removeEventListener('message', receive)
})
</script>

<template>
  <component :is="readOnly ? 'div' : 'button'" ref="element" class="object-editor-preview"
    :class="{ 'preview-action-target': !readOnly, 'object-editor-preview-with-details': readOnly && $slots.details, 'object-editor-preview-composed': composed }"
    :type="readOnly ? undefined : 'button'" :disabled="readOnly ? undefined : disabled"
    :aria-label="readOnly ? undefined : actionLabel" v-on="readOnly ? {} : { click: () => emit('activate') }">
    <span class="object-editor-preview-content" :aria-busy="composed && !source && !failed && !empty && !mixed || undefined">
      <img v-if="!mixed && source" :src="source" :alt="readOnly ? actionLabel : ''" draggable="false" @load="imageLoaded" @error="imageFailed" />
      <span v-else>{{ mixed ? mixedLabel : composed && !empty ? failed ? (unavailableLabel ?? emptyLabel) : loadingLabel : emptyLabel }}</span>
    </span>
    <span v-if="!readOnly" class="preview-action-hint" aria-hidden="true">
      <span class="preview-action-hint-icon i-lucide:square-pen" />
      <span>{{ hoverLabel }}</span>
    </span>
    <div v-if="readOnly && $slots.details" class="object-editor-preview-details"><slot name="details" /></div>
  </component>
</template>

<style scoped>
.object-editor-preview { --object-editor-preview-height:132px; position:relative; box-sizing:border-box; width:100%; height:var(--object-editor-preview-height); display:flex; align-items:center; justify-content:center; padding:0; overflow:hidden; border:1px solid var(--ant-color-border-secondary); border-radius:6px; background:var(--ant-color-fill-quaternary); color:var(--ant-color-text-secondary); font:inherit; font-size:12px; }
.object-editor-preview-content { display:flex; align-items:center; justify-content:center; width:100%; height:100%; }
.object-editor-preview-with-details { display:grid; grid-template-columns:minmax(0,1fr); justify-content:stretch; height:auto; }
.object-editor-preview-with-details .object-editor-preview-content { height:calc(var(--object-editor-preview-height) - 2px); }
.object-editor-preview-details { min-width:0; padding:8px 12px; border-block-start:1px solid var(--ant-color-border-secondary); color:var(--ant-color-text); }
.object-editor-preview:enabled:hover { border-color:var(--ant-color-primary-hover); }
.object-editor-preview img { max-width:100%; max-height:100%; object-fit:contain; }
.object-editor-preview-composed .object-editor-preview-content {
  background-color:var(--ant-color-bg-container);
  background-image:conic-gradient(var(--ant-color-fill-quaternary) 25%, transparent 0 50%,
    var(--ant-color-fill-quaternary) 0 75%, transparent 0);
  background-size:16px 16px;
}
</style>
