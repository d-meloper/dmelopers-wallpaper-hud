<script setup lang="ts">
import { computed, onBeforeUnmount, ref, watch } from 'vue'
import type { JsonObject } from '../../../bridge'
import { requestId } from '../../../bridge'
import { editableNumberStep, formatEditableNumber } from '../../../decimalInput'
import type { InputCommitResult } from '../../../composables/useInputDraft'
import DefaultSnapSlider from '../../../components/default-snap-slider/index.vue'
import { createObjectEditorGestureQueue } from './objectEditorGesture'
import type { CanvasTransformPreview } from './objectEditorControls'

const props = defineProps<{
  row: JsonObject, value: unknown, mixed: boolean, label: string, ownerKey: string,
  inputId: string, disabled: boolean, defaultSuffix: string,
  range: { min: number, max: number, step?: number, defaultValue: number },
  projectValue?: (value: number) => number, unit?: string, fractionDigits?: number,
  tooltipWhileChanging?: boolean, historyPending?: boolean,
  adaptiveMaximum?: boolean, commitAtMax?: boolean, restoreOnCancel?: boolean, equivalentEndpoints?: boolean,
  transformPreview?: CanvasTransformPreview,
  canvasBaseGeneration?: () => string,
  submit: (value: number, interactionId: string, finished: boolean, canceled?: boolean, canvasBase?: string) => Promise<InputCommitResult>,
}>()
const emit = defineEmits<{ draftChange: [value: number | undefined] }>()

const minimum = computed(() => Math.max(props.range.min, typeof props.row.min === 'number' ? props.row.min : -Infinity))
const absoluteMaximum = computed(() => Math.min(props.range.max, typeof props.row.max === 'number' ? props.row.max : Infinity))
const step = computed(() => editableNumberStep(props.row.step ?? props.range.step, props.row.integer === true))
const fallback = computed(() => props.range.defaultValue)
const numericValue = computed(() => typeof props.value === 'number' && Number.isFinite(props.value) ? props.value : fallback.value)
const acceptedValue = computed(() => props.mixed ? fallback.value : props.projectValue?.(numericValue.value) ?? numericValue.value)
const draft = ref<number>()
const acceptedEndpoint = ref<number>()
const rangeStep = 100
const heldMaximum = ref<number>()
const expandedAt = ref<number>()
const commitPending = ref(false)
const active = ref(false)
const canvasValue = computed(() => {
  const preview = props.transformPreview
  if (!preview || active.value || draft.value !== undefined || commitPending.value || props.historyPending) return undefined
  if (preview.mixed) return fallback.value
  return typeof preview.value === 'number' ? props.projectValue?.(preview.value) ?? preview.value : undefined
})
const maximum = computed(() => {
  const limit = absoluteMaximum.value
  if (!props.adaptiveMaximum) return limit
  if (heldMaximum.value !== undefined) return Math.min(heldMaximum.value, limit)
  const value = canvasValue.value ?? acceptedValue.value
  const ceiling = canvasValue.value === undefined && value === expandedAt.value
    ? value + rangeStep : Math.ceil(value / rangeStep) * rangeStep
  return Math.min(limit, Math.max(2 * rangeStep, ceiling))
})
const allowsCurrentMaxCommit = computed(() => !props.historyPending &&
  (props.commitAtMax || (props.adaptiveMaximum && maximum.value < absoluteMaximum.value)))
const hasEquivalentEndpoint = (value: number) => props.equivalentEndpoints && (value === minimum.value || value === maximum.value)
const shownValue = computed(() => canvasValue.value ?? draft.value ??
  (!props.mixed && hasEquivalentEndpoint(acceptedValue.value) ? acceptedEndpoint.value : undefined) ?? acceptedValue.value)
const fixed = computed(() => minimum.value === maximum.value)
const unavailable = computed(() => props.disabled || minimum.value >= maximum.value)
const slider = ref<{ finish: (releasePointer?: boolean) => void, discard: () => void, releaseFocus: () => void }>()
const tipFormatter = computed(() => {
  const { fractionDigits, unit } = props
  if (fractionDigits === undefined && !unit) return undefined
  return (value?: number) => value === undefined ? '' :
    `${formatEditableNumber(value, fractionDigits === 1)}${unit ?? ''}`
})

let interactionId = requestId()
let gestureCanvasBase: string | undefined
let interactionCanvasBase: string | undefined
let initialValue = 0
let initialMixed = false
let flushing = false
let revision = 0
let sentRevision = 0
let observed: Promise<InputCommitResult> | undefined
const queue = createObjectEditorGestureQueue<number>(async ({ value, interactionId, phase, owner, canvasBase }) =>
  owner === props.ownerKey ? props.submit(value, interactionId, phase !== 'preview', phase === 'cancel' || undefined, canvasBase) : {})

function send(value: number, finished = false, canceled?: boolean) {
  sentRevision = ++revision
  const sent = queue.send({ value, interactionId, phase: canceled ? 'cancel' : finished ? 'commit' : 'preview',
    owner: props.ownerKey, canvasBase: interactionCanvasBase ?? gestureCanvasBase ?? props.canvasBaseGeneration?.() })
  if (observed !== sent) {
    observed = sent
    void sent.then(result => {
      if (result.error && observed === sent && sentRevision === revision) draft.value = undefined
    })
  }
  return sent
}
function startGesture() {
  gestureCanvasBase = props.canvasBaseGeneration?.()
  interactionCanvasBase = undefined
}
function endGesture() { gestureCanvasBase = undefined }
function releaseInteraction() {
  active.value = false
  interactionId = requestId()
  interactionCanvasBase = undefined
}
function preview(value: number) {
  if (props.historyPending || commitPending.value || canvasValue.value !== undefined) return
  if (active.value && draft.value === value) return
  if (!active.value) {
    if (props.restoreOnCancel && value === shownValue.value) return
    active.value = true
    interactionCanvasBase = gestureCanvasBase ?? props.canvasBaseGeneration?.()
    initialValue = shownValue.value
    initialMixed = props.mixed
    if (props.adaptiveMaximum) heldMaximum.value = maximum.value
  }
  draft.value = value
  // Only a native restore can return a mixed row to its per-object values.
  if (!initialMixed || props.restoreOnCancel) send(value)
}
function finish(value: number) {
  if (commitPending.value || canvasValue.value !== undefined || (props.historyPending && !flushing)) return
  const ceiling = maximum.value
  const mayExpand = props.adaptiveMaximum && !flushing && value === ceiling && ceiling < absoluteMaximum.value
  if (props.adaptiveMaximum) heldMaximum.value = ceiling
  if (props.adaptiveMaximum || props.row.rotationPreview === true) commitPending.value = true
  const owner = props.ownerKey
  draft.value = value
  const completed = send(value, true)
  const finished = revision
  releaseInteraction()
  void completed.then(result => {
    if (finished !== revision || owner !== props.ownerKey) return
    if ('applied' in result && result.applied === true && props.equivalentEndpoints)
      acceptedEndpoint.value = hasEquivalentEndpoint(value) ? value : undefined
    if (props.adaptiveMaximum && 'applied' in result && result.applied === true) {
      expandedAt.value = mayExpand ? value : undefined
      if (mayExpand) slider.value?.releaseFocus()
    }
    heldMaximum.value = undefined
    draft.value = undefined
    commitPending.value = false
  })
}
function cancelGesture() {
  if (props.historyPending || commitPending.value) return
  if (active.value && (!initialMixed || props.restoreOnCancel)) {
    draft.value = initialValue
    const completed = send(initialValue, true, props.restoreOnCancel || undefined)
    const canceled = revision
    const owner = props.ownerKey
    void completed.then(() => {
      if (canceled !== revision || owner !== props.ownerKey) return
      heldMaximum.value = undefined
      draft.value = undefined
    })
  } else { ++revision; heldMaximum.value = undefined; draft.value = undefined }
  releaseInteraction()
}
async function flush(releasePointer = false): Promise<string> {
  flushing = true
  try {
    slider.value?.finish(releasePointer)
    if (active.value && draft.value !== undefined) finish(draft.value)
  } finally { flushing = false }
  releaseInteraction()
  endGesture()
  const flushed = revision
  const error = await queue.takeError()
  if (flushed === revision) {
    heldMaximum.value = undefined
    draft.value = undefined
  }
  return error
}
async function settleTransform() { await flush(true) }
function cancel() {
  ++revision
  queue.discard()
  releaseInteraction()
  endGesture()
  draft.value = undefined
  acceptedEndpoint.value = undefined
  heldMaximum.value = undefined
  expandedAt.value = undefined
  commitPending.value = false
}
watch(() => props.ownerKey, cancel)
watch(acceptedValue, value => {
  if (heldMaximum.value === undefined && value !== expandedAt.value) expandedAt.value = undefined
  if (!hasEquivalentEndpoint(value)) acceptedEndpoint.value = undefined
})
watch(draft, value => emit('draftChange', value))
onBeforeUnmount(cancel)
async function discardTransform() {
  if (active.value) {
    cancel()
    slider.value?.discard()
  }
  await queue.takeError()
}
defineExpose({ flush, cancel, settleTransform, discardTransform })
</script>

<template>
  <div class="object-editor-slider">
    <DefaultSnapSlider
      ref="slider" :id="inputId" class="object-editor-slider-control" display-mode="raw"
      :value="shownValue" :default-value="fallback" :min="minimum" :max="fixed ? maximum + step : maximum" :step="step"
      :default-suffix="defaultSuffix" :owner-key="ownerKey" :disabled="unavailable"
      :snap-to-default="!equivalentEndpoints"
      :tip-formatter="tipFormatter" :tooltip-while-changing="tooltipWhileChanging"
      :commit-at-max="allowsCurrentMaxCommit" :exclusive-pointer="restoreOnCancel || equivalentEndpoints"
      :input-locked="commitPending || canvasValue !== undefined"
      :aria-label="label" :aria-label-for-handle="label"
      @gesture-start="startGesture" @gesture-end="endGesture"
      @preview="preview" @after-change="finish" @cancel="cancelGesture" />
  </div>
</template>

<style scoped>
.object-editor-slider { width:100%; min-width:0; }
.object-editor-slider-control { width:100%; }
</style>
