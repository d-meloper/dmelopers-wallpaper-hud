<script setup lang="ts">
import { InputNumber as AInputNumber } from 'ant-design-vue'
import { computed, onBeforeUnmount, ref, watch } from 'vue'
import type { JsonObject } from '../../../bridge'
import { requestId } from '../../../bridge'
import { acceptsDecimalInput, editableNumberStep, formatEditableNumber } from '../../../decimalInput'
import type { InputCommitResult } from '../../../composables/useInputDraft'
import { useInputDraft } from '../../../composables/useInputDraft'
import type { EditorGesturePhase } from './objectEditorGesture'
import type { CanvasTransformPreview } from './objectEditorControls'

const props = defineProps<{
  row: JsonObject, value: unknown, mixed?: boolean, label: string, ownerKey: string,
  disabled?: boolean, placeholder?: string, inputId?: string, commitSteps?: boolean,
  previewField?: boolean,
  transformPreview?: CanvasTransformPreview,
  canvasBaseGeneration?: () => string,
  stageText?: (candidate: string, canvasBase?: string) => void,
  submit: (value: string | number, interactionId?: string, gesture?: EditorGesturePhase, canvasBase?: string,
    placementInProgress?: boolean) => Promise<InputCommitResult>,
  settlePlacement?: (interactionId: string, canceled?: boolean) => void,
}>()
const input = ref<{ blur: () => void, focus: () => void }>()
const numeric = computed(() => props.row.kind === 'number')
const integer = computed(() => props.row.integer === true)
const inputStep = computed(() => editableNumberStep(props.row.step, integer.value))
const liveTemplateSize = computed(() => props.row.liveTemplateSize === true)
const deferStepCommit = computed(() => props.row.commitStepOnRelease === true)
const previewGroupCount = computed(() => props.row.groupCountPreview === true)
const previewGesture = computed(() => previewGroupCount.value || props.previewField === true)
const outlineWidth = computed(() => numeric.value && (props.row.field === 'outline.width' || props.row.field === 'hoverFeedback.outlineWidth'))
const minimum = computed(() => outlineWidth.value ? Math.max(0.1, props.row.min ?? 0.1) : props.row.min)
const maximum = computed(() => outlineWidth.value ? Math.min(32, props.row.max ?? 32) : props.row.max)
const multiline = computed(() => props.row.field === 'text.content')
const typedStepDraft = ref(false)
const dragAxis = ref<'x' | 'y'>()
let interactionId = requestId()
let draftCanvasBase: string | undefined
interface StepInteraction { id: string, canvasBase?: string }
let stepInteraction: StepInteraction | undefined
let keyboardInteraction: StepInteraction | undefined
let previewDraft: { value: number, interaction: StepInteraction, owner: string } | undefined
const heldStepKeys = new Set<string>()
let latest: Promise<InputCommitResult> = Promise.resolve({})
let disposed = false
let revision = 0
const stepDragPixels = 4
interface StepDrag {
  pointerId: number
  interaction: StepInteraction
  handle: Element
  startX: number
  startY: number
  value: number
  axis?: 'x' | 'y'
  offset: number
  repeat?: ReturnType<typeof setTimeout>
}
let stepDrag: StepDrag | undefined
interface TransformRequest {
  owner: string
  interactionId: string
  gesture?: EditorGesturePhase
  send: () => Promise<InputCommitResult>
  resolve: (result: InputCommitResult) => void
  reject: (error: unknown) => void
}
let transformInFlight: Promise<void> | undefined
const queuedTransforms: TransformRequest[] = []
function clampToBounds(value: number) {
  return Math.min(maximum.value ?? Infinity, Math.max(minimum.value ?? -Infinity, value))
}
const checked = (candidate: string): string | number | undefined => {
  if (!numeric.value) return candidate
  if (!acceptsDecimalInput(candidate, integer.value)) return undefined
  const value = Number(candidate)
  if (!candidate.trim() || !Number.isFinite(value)) return undefined
  if ((props.row.exclusiveMin !== undefined && value <= props.row.exclusiveMin) ||
    value !== clampToBounds(value)) return undefined
  return value
}
function displayValue(value: unknown) {
  return numeric.value && typeof value === 'number' && Number.isFinite(value)
    ? formatEditableNumber(value)
    : String(value ?? '')
}
function displayResult(result: InputCommitResult) {
  if (!numeric.value || !result.value?.trim() || !Number.isFinite(Number(result.value))) return result
  return { ...result, value: displayValue(Number(result.value)) }
}
function discardQueuedTransforms() {
  for (const request of queuedTransforms.splice(0)) {
    if (request.gesture === 'cancel') queuedTransforms.push(request)
    else request.resolve({})
  }
}
function sendQueuedTransforms() {
  if (transformInFlight || !queuedTransforms.length) return
  transformInFlight = processTransforms().finally(() => {
    transformInFlight = undefined
    sendQueuedTransforms()
  })
}
async function processTransforms() {
  while (queuedTransforms.length) {
    const request = queuedTransforms.shift()!
    if ((request.gesture !== 'cancel' && (disposed || props.disabled)) || request.owner !== props.ownerKey) {
      request.resolve({})
      continue
    }
    try { request.resolve(await request.send()) }
    catch (error) { request.reject(error) }
  }
}
function newStepInteraction(): StepInteraction {
  return { id: requestId(), canvasBase: draftCanvasBase ?? props.canvasBaseGeneration?.() }
}
function queueStep(value: string | number, { id, canvasBase }: StepInteraction, gesture?: EditorGesturePhase, owner = props.ownerKey) {
  const submit = props.submit
  const placementInProgress = !gesture && (stepDrag?.interaction.id === id || keyboardInteraction?.id === id ||
    (liveTemplateSize.value && id === interactionId))
  // Only the latest unsent value within one gesture matters, including its completion.
  latest = new Promise((resolve, reject) => {
    if (queuedTransforms.at(-1)?.interactionId === id) queuedTransforms.pop()?.resolve({})
    queuedTransforms.push({ owner, interactionId: id, gesture,
      send: async () => displayResult(await submit(value, id, gesture, canvasBase, placementInProgress)), resolve, reject })
    sendQueuedTransforms()
  })
  return latest
}
function releasePreviewDraft() {
  const preview = previewDraft
  previewDraft = undefined
  if (!stepDrag && !heldStepKeys.size) window.removeEventListener('blur', onStepWindowBlur)
  return preview
}
function cancelPreviewDraft() {
  const preview = releasePreviewDraft()
  if (preview) void queueStep(preview.value, preview.interaction, 'cancel', preview.owner).catch(() => {})
}
function stagePreviewDraft(value: number) {
  const interaction = stepInteraction ?? previewDraft?.interaction ?? newStepInteraction()
  if (previewDraft?.interaction === interaction && previewDraft.value === value) return
  if (!previewDraft && !transformInFlight && !props.mixed && String(value) === String(props.value ?? '')) return
  previewDraft = { value, interaction, owner: props.ownerKey }
  window.addEventListener('blur', onStepWindowBlur)
  void queueStep(value, interaction, 'preview').catch(() => {})
}
function apply(candidate: string) {
  if (props.stageText && !stepInteraction) return
  const value = checked(candidate)
  typedStepDraft.value = false
  if (value === undefined) {
    if (previewGesture.value) cancelPreviewDraft()
    return { restoreValue: true } as const
  }
  if (props.commitSteps) {
    const preview = previewGesture.value ? releasePreviewDraft() : undefined
    const interaction = stepInteraction ?? preview?.interaction ?? {
      id: liveTemplateSize.value ? interactionId : requestId(), canvasBase: draftCanvasBase,
    }
    return queueStep(value, interaction, previewGesture.value ? 'commit' : undefined)
  } else {
    latest = props.submit(value, interactionId, undefined, draftCanvasBase).then(displayResult)
    settlePlacement(interactionId)
  }
  return latest
}

function settlePlacement(id: string, canceled = false) {
  const settle = props.settlePlacement
  const owner = props.ownerKey
  if (!settle) return
  const finish = (discard: boolean) => {
    if (!disposed && owner === props.ownerKey) settle(id, discard)
  }
  void latest.then(reply => finish(canceled || !!(reply.error || reply.restoreValue)), () => finish(true))
}
const draft = useInputDraft({
  value: () => props.mixed ? '' : displayValue(props.value),
  disabled: () => !!props.disabled || disposed,
  ownerKey: () => props.ownerKey,
  acceptInput: numeric.value ? candidate => acceptsDecimalInput(candidate, integer.value) : undefined,
  commit: apply,
  change: candidate => {
    props.stageText?.(candidate, draftCanvasBase)
    if (liveTemplateSize.value && typeof checked(candidate) === 'number') draft.commit()
  },
  preview: props.row.kind === 'number' && (!props.row.commitOnly || previewGesture.value) ? candidate => {
    if (props.disabled) return
    const value = checked(candidate)
    if (typeof value !== 'number') return
    if (previewGesture.value) stagePreviewDraft(value)
    else latest = props.submit(value, interactionId, undefined, draftCanvasBase, true)
  } : undefined,
  cancel: () => {
    settlePlacement(interactionId, true)
    draftCanvasBase = undefined
    if (previewGesture.value) cancelPreviewDraft()
  },
})
function releaseCleanDraftBase() {
  if (!draft.dirty.value && !draft.composing.value && !draft.pending.value &&
      !draft.previewing.value && !draft.gesture.active.value) draftCanvasBase = undefined
}
watch([draft.dirty, draft.composing, draft.pending, draft.previewing, draft.gesture.active], releaseCleanDraftBase)
function editInput(event: Event) {
  draftCanvasBase ??= props.canvasBaseGeneration?.()
  draft.inputProps.onInput(event)
  releaseCleanDraftBase()
}
function startComposition() {
  draftCanvasBase ??= props.canvasBaseGeneration?.()
  draft.inputProps.onCompositionstart()
}
const inputProps = { ...draft.inputProps, onInput: editInput, onCompositionstart: startComposition }
// The canvas can change a field's display without becoming its editing baseline.
const visiblePreview = computed(() => !draft.focused.value && !draft.composing.value && !draft.pending.value &&
  !draft.previewing.value && !draft.gesture.active.value && !draft.dirty.value ? props.transformPreview : undefined)
const shownValue = computed(() => visiblePreview.value
  ? visiblePreview.value.mixed ? '' : displayValue(visiblePreview.value.value)
  : draft.draft.value)
const shownMixed = computed(() => visiblePreview.value?.mixed ?? props.mixed)
function commitStepDraft(interaction: StepInteraction) {
  stepInteraction = interaction
  try { draft.commit() }
  finally { stepInteraction = undefined }
}
function commitStep(value: string | number, interaction: StepInteraction) {
  if (typeof value === 'string' && !value.trim()) return false
  const candidate = displayValue(Number(value))
  if (typeof checked(candidate) !== 'number') return false
  typedStepDraft.value = false
  stepInteraction = interaction
  try { draft.set(candidate) }
  finally { stepInteraction = undefined }
  if (!deferStepCommit.value || (!stepDrag && !heldStepKeys.size)) commitStepDraft(interaction)
  return true
}
function stepInput(event: Event) {
  if (!props.commitSteps) return
  typedStepDraft.value = true
  editInput(event)
}
function decimalPlaces(value: number) {
  const [significand = '', exponent = '0'] = String(value).split('e')
  return Math.max(0, (significand.split('.')[1]?.length ?? 0) - Number(exponent))
}
function stepValue(base: number, steps: number) {
  const step = inputStep.value
  if (Number.isInteger(step)) {
    // A saved fraction can remain visible in a field that now takes whole numbers.
    const start = integer.value && steps ? (steps > 0 ? Math.floor(base) : Math.ceil(base)) : base
    return start + steps * step
  }
  // Work in exact decimal units when stepping ordinary fractions.
  const units = 10 ** Math.max(decimalPlaces(base), decimalPlaces(step))
  const from = Math.round(base * units)
  const offset = steps * Math.round(step * units)
  const result = from + offset
  return Number.isSafeInteger(from) && Number.isSafeInteger(offset) && Number.isSafeInteger(result)
    ? result / units : base + steps * step
}
function keyboardStep(value: string | number, { type }: { type: 'up' | 'down' }) {
  if (deferStepCommit.value && stepDrag) return
  const fallback = props.row.defaultValue
  const text = draft.draft.value.trim()
  const current = Number(text)
  const steps = type === 'up' ? 1 : -1
  const savedFraction = integer.value && Number.isFinite(current) && !Number.isInteger(current)
  const candidate = savedFraction ? clampToBounds(stepValue(current, steps)) :
    fallback !== undefined && !text ? stepValue(fallback, steps) : value
  commitStep(candidate, keyboardInteraction ?? newStepInteraction())
}
function stepDecimalDraft(event: KeyboardEvent) {
  if (props.disabled || props.commitSteps || !numeric.value || integer.value || event.defaultPrevented ||
      event.isComposing || event.keyCode === 229 || draft.composing.value || event.altKey || event.ctrlKey ||
      event.metaKey || event.shiftKey || (event.key !== 'ArrowUp' && event.key !== 'ArrowDown')) return
  event.preventDefault()
  event.stopPropagation()
  const current = checked(draft.draft.value)
  if (typeof current !== 'number' && draft.draft.value.trim()) return
  const base = typeof current === 'number' ? current : props.row.defaultValue ?? minimum.value ?? 0
  const candidate = displayValue(clampToBounds(stepValue(base, event.key === 'ArrowUp' ? 1 : -1)))
  if (candidate === draft.draft.value || typeof checked(candidate) !== 'number') return
  draftCanvasBase ??= props.canvasBaseGeneration?.()
  draft.gesture.keydown(event)
  draft.set(candidate)
}
function shiftStep(drag: StepDrag, steps: number) {
  const value = clampToBounds(stepValue(drag.value, steps))
  if (value !== drag.value && commitStep(value, drag.interaction)) drag.value = value
}
function startStepDrag(event: PointerEvent) {
  if (!props.commitSteps || !event.isPrimary || event.button !== 0 || !(event.target instanceof Element)) return
  const handle = event.target.closest('.ant-input-number-handler')
  if (!handle) return
  // Prevent the compatibility mousedown so Ant and pointer capture don't both step.
  event.preventDefault()
  if (stepDrag || props.disabled || draft.composing.value || (deferStepCommit.value && heldStepKeys.size)) return
  const typed = checked(draft.draft.value)
  const fallback = props.row.defaultValue ?? 0
  const accepted = props.mixed ? fallback : Number(props.value ?? fallback)
  const value = typeof typed === 'number' ? typed : Number.isFinite(accepted) ? accepted : fallback
  const direction = handle.classList.contains('ant-input-number-handler-up') ? 1 : -1
  const drag: StepDrag = { pointerId: event.pointerId, interaction: previewDraft?.interaction ?? newStepInteraction(), handle, startX: event.clientX,
    startY: event.clientY, value, offset: 0 }
  handle.setPointerCapture(event.pointerId)
  stepDrag = drag
  window.addEventListener('blur', onStepWindowBlur)
  input.value?.focus()
  shiftStep(drag, direction)
  function repeat() {
    shiftStep(drag, direction)
    drag.repeat = setTimeout(repeat, 200)
  }
  drag.repeat = setTimeout(repeat, 600)
}
function moveStepDrag(event: PointerEvent) {
  const drag = stepDrag
  if (!drag || drag.pointerId !== event.pointerId) return
  const x = event.clientX - drag.startX
  const y = drag.startY - event.clientY
  if (!drag.axis) {
    if (Math.max(Math.abs(x), Math.abs(y)) < stepDragPixels) return
    dragAxis.value = drag.axis = Math.abs(x) >= Math.abs(y) ? 'x' : 'y'
    clearTimeout(drag.repeat)
  }
  const offset = Math.trunc((drag.axis === 'x' ? x : y) / stepDragPixels)
  if (offset === drag.offset) return
  const steps = offset - drag.offset
  drag.offset = offset
  shiftStep(drag, steps)
}
function stopStepDrag() {
  const drag = stepDrag
  if (!drag) return
  stepDrag = undefined
  dragAxis.value = undefined
  clearTimeout(drag.repeat)
  if ((!deferStepCommit.value || !heldStepKeys.size) && !previewDraft) window.removeEventListener('blur', onStepWindowBlur)
  if (drag.handle.hasPointerCapture(drag.pointerId)) drag.handle.releasePointerCapture(drag.pointerId)
}
function endStepDrag(event: PointerEvent) {
  const drag = stepDrag
  if (!drag || event.pointerId !== drag.pointerId) return
  stopStepDrag()
  if (deferStepCommit.value) {
    if (event.type === 'pointerup') commitStepDraft(drag.interaction)
    else draft.cancel()
  }
  settlePlacement(drag.interaction.id, event.type !== 'pointerup')
}
function endKeyboardSteps() {
  heldStepKeys.clear()
  keyboardInteraction = undefined
  if (deferStepCommit.value && !stepDrag && !previewDraft) window.removeEventListener('blur', onStepWindowBlur)
}
function cancelUnfinishedSteps() {
  const interaction = stepDrag?.interaction ?? keyboardInteraction
  stopStepDrag()
  endKeyboardSteps()
  if (interaction) {
    if (deferStepCommit.value) draft.cancel()
    settlePlacement(interaction.id, true)
  }
}
function finishUnfinishedSteps() {
  const interaction = stepDrag?.interaction ?? keyboardInteraction
  stopStepDrag()
  endKeyboardSteps()
  if (interaction) {
    commitStepDraft(interaction)
    settlePlacement(interaction.id)
  }
}
function onStepWindowBlur() {
  if (deferStepCommit.value) cancelUnfinishedSteps()
  else finishUnfinishedSteps()
  if (previewDraft) {
    draft.cancel()
    typedStepDraft.value = false
  }
}
function beginKeyboardStep(event: KeyboardEvent) {
  if (event.isComposing || event.keyCode === 229 || draft.composing.value ||
    (event.key !== 'ArrowUp' && event.key !== 'ArrowDown')) return
  if (deferStepCommit.value && stepDrag) {
    event.preventDefault()
    event.stopPropagation()
    return
  }
  if (deferStepCommit.value && !heldStepKeys.size) window.addEventListener('blur', onStepWindowBlur)
  keyboardInteraction ??= previewDraft?.interaction ?? newStepInteraction()
  heldStepKeys.add(event.key)
}
function stepKeydown(event: KeyboardEvent) {
  if (!event.isComposing && event.keyCode !== 229 && !draft.composing.value) {
    if (event.key === 'ArrowUp' || event.key === 'ArrowDown') {
      beginKeyboardStep(event)
    } else if (event.key === 'Enter' && deferStepCommit.value && (stepDrag || heldStepKeys.size)) {
      event.preventDefault()
      event.stopPropagation()
      return
    } else if (event.key === 'Escape') {
      cancelUnfinishedSteps()
      if (!previewGesture.value) discardQueuedTransforms()
      typedStepDraft.value = false
    }
  }
  if (props.stageText && (event.key === 'Enter' || event.key === 'Escape')) return
  draft.inputProps.onKeydown(event)
  if (liveTemplateSize.value && event.key === 'Enter' && !event.repeat && !event.isComposing && !draft.composing.value) {
    settlePlacement(interactionId)
    interactionId = requestId()
  }
}
function stepKeyup(event: KeyboardEvent) {
  if (heldStepKeys.delete(event.key) && !heldStepKeys.size) {
    const interaction = keyboardInteraction
    endKeyboardSteps()
    if (interaction) {
      if (deferStepCommit.value) commitStepDraft(interaction)
      settlePlacement(interaction.id)
    }
  }
  draft.inputProps.onKeyup(event)
}
watch([() => props.ownerKey, () => props.disabled], () => {
  discardQueuedTransforms()
  cancelUnfinishedSteps()
  if (previewDraft) draft.cancel()
  typedStepDraft.value = false
})
async function settleTransform() {
  if (liveTemplateSize.value || props.previewField) { await flush(); return }
  cancelUnfinishedSteps()
  if (previewGroupCount.value) {
    if (previewDraft) {
      draft.cancel()
      typedStepDraft.value = false
    }
    await latest.catch(() => {})
  } else if (transformInFlight) await transformInFlight
}
async function flush(_releasePointer=false, reason?: 'close'): Promise<string> {
  const started = revision
  const owner = props.ownerKey
  if (props.previewField || (reason === 'close' && deferStepCommit.value)) finishUnfinishedSteps()
  else if (deferStepCommit.value) cancelUnfinishedSteps()
  else finishUnfinishedSteps()
  input.value?.blur()
  const composition = draft.waitForComposition()
  if (composition) await composition
  if (disposed || started !== revision || owner !== props.ownerKey) return ''
  draft.commit()
  await latest
  await Promise.resolve()
  const error = draft.error.value
  if (error && reason !== 'close') draft.cancel()
  return error
}
function cancel() { ++revision; cancelUnfinishedSteps(); discardQueuedTransforms(); typedStepDraft.value = false; draft.cancel() }
function blur() {
  if (!props.commitSteps) draft.gesture.finish()
  if ((props.previewField || !deferStepCommit.value) && document.hasFocus()) finishUnfinishedSteps()
  else cancelUnfinishedSteps()
  if (previewDraft && !document.hasFocus()) draft.cancel()
  typedStepDraft.value = false
  draft.inputProps.onBlur()
  if (liveTemplateSize.value) settlePlacement(interactionId)
  interactionId = requestId()
}
defineExpose({ flush, cancel, settleTransform })
onBeforeUnmount(() => {
  disposed = true; ++revision; stopStepDrag(); endKeyboardSteps(); discardQueuedTransforms()
  if (previewDraft) cancelPreviewDraft()
})
</script>

<template>
  <div class="editor-draft"
    :data-editor-step-control="commitSteps ? '' : undefined"
    :data-editor-local-history="typedStepDraft ? '' : undefined"
    @pointerdown.capture="startStepDrag"
    @pointermove="moveStepDrag"
    @pointerup="endStepDrag"
    @pointercancel="endStepDrag"
    @lostpointercapture="endStepDrag"
    @keydown.capture="(liveTemplateSize || deferStepCommit) && beginKeyboardStep($event)"
    @input.capture="stepInput"
    @compositionstart="commitSteps && startComposition()"
    @compositionend="commitSteps && draft.inputProps.onCompositionend($event)">
    <AInputNumber
      v-if="commitSteps"
      ref="input"
      class="editor-step-input locale-ltr-input"
      :class="{ 'editor-step-dragging': dragAxis, 'editor-step-drag-horizontal': dragAxis === 'x' }"
      :id="inputId"
      :value="shownValue"
      :disabled="disabled"
      :placeholder="shownMixed ? placeholder : undefined"
      :aria-label="label"
      :aria-invalid="!!draft.error.value"
      :inputmode="integer ? 'numeric' : 'decimal'"
      :min="minimum"
      :max="maximum"
      :step="inputStep"
      string-mode
      @focus="draft.inputProps.onFocus"
      @keydown="stepKeydown"
      @keyup="stepKeyup"
      @blur="blur"
      @step="keyboardStep"
    >
      <template v-if="dragAxis" #upIcon>
        <span class="editor-step-grip i-lucide:grip-vertical" aria-hidden="true" />
      </template>
    </AInputNumber>
    <component
      v-else
      :is="multiline ? 'textarea' : 'input'"
      ref="input"
      v-bind="inputProps"
      class="object-editor-input preference-native-input"
      :class="{ 'locale-ltr-input': numeric }"
      :id="inputId"
      :type="numeric && integer ? 'number' : 'text'"
      :value="shownValue"
      :disabled="disabled"
      :placeholder="shownMixed ? placeholder : undefined"
      :aria-label="label"
      :aria-invalid="!!draft.error.value"
      :min="numeric && integer ? minimum : undefined"
      :max="numeric && integer ? maximum : undefined"
      :step="numeric && integer ? inputStep : undefined"
      :inputmode="numeric ? integer ? 'numeric' : 'decimal' : undefined"
      :maxlength="numeric ? undefined : row.maxLength"
      :rows="multiline ? 3 : undefined"
      @keydown="stepDecimalDraft"
      @blur="blur"
    />
  </div>
</template>

<style scoped>
.editor-draft { width:100%; min-width:0; }
textarea.object-editor-input { resize:vertical; }
.editor-step-input { width:100%; min-width:0; font:inherit; }
.editor-step-input :deep(.ant-input-number-input) { height:auto; padding:6px 9px; font:inherit; }
.editor-step-input :deep(.ant-input-number-handler) { touch-action:none; }
.editor-step-dragging { --editor-step-cursor:ns-resize; }
.editor-step-drag-horizontal { --editor-step-cursor:ew-resize; }
.editor-step-dragging :deep(.ant-input-number-handler-wrap) { opacity:1; background:var(--ant-color-primary-bg); }
.editor-step-dragging :deep(.ant-input-number-handler) { cursor:var(--editor-step-cursor); }
.editor-step-dragging :deep(.ant-input-number-handler-up) { overflow:visible; }
.editor-step-dragging :deep(.ant-input-number-handler-down) { border-block-start-color:transparent; }
.editor-step-dragging :deep(.ant-input-number-handler-down-inner) { visibility:hidden; }
.editor-step-dragging :deep(.ant-input-number-handler-up-inner) {
  position:absolute; inset:0; display:grid; place-items:center; pointer-events:none;
}
.editor-step-grip { display:block; width:14px; height:14px; color:var(--ant-color-primary-text); }
.editor-step-drag-horizontal .editor-step-grip { transform:rotate(90deg); }
</style>
