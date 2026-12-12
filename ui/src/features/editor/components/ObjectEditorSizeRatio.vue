<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, onMounted, ref, shallowRef, useTemplateRef, watch } from 'vue'
import type { JsonObject } from '../../../bridge'
import { acceptsDecimalInput, formatEditableNumber } from '../../../decimalInput'
import EditorDraftInput from './EditorDraftInput.vue'
import { useObjectEditorControls } from './objectEditorControls'
import { editorFieldKey } from './objectEditorLayout'

const props = defineProps<{ row: JsonObject }>()
const { clientId, disabled, mixed, owner, rememberDraft, rowValue, submit, transformPreview, canvasBaseGeneration,
  settlePlacement, translate: tr } = useObjectEditorControls()
type RatioAxis = 'width' | 'height'
const inputs = [
  { key: 'width', ko: '너비 비율', en: 'Width ratio' },
  { key: 'height', ko: '높이 비율', en: 'Height ratio' },
] as const
const fieldKey = editorFieldKey(props.row.field, props.row.target)
const inputId = `${clientId}-${fieldKey}`
const ownerKey = computed(() => owner(props.row))
const isDisabled = computed(() => disabled.value || !!props.row.disabled)
const ratioInput = { kind: 'number', commitOnly: true, step: 0.01, min: 0.01, defaultValue: 1 }
const formatRatio = (value: unknown) => typeof value === 'number' && Number.isFinite(value) ? formatEditableNumber(value) : ''
function ratioStrings(value: unknown): Record<RatioAxis, string> {
  const ratio = value as Partial<Record<RatioAxis, unknown>> | null | undefined
  return { width: formatRatio(ratio?.width), height: formatRatio(ratio?.height) }
}
const accepted = computed(() => ratioStrings(props.row.value))
const current = computed(() => ratioStrings(rowValue(props.row)))
const root = ref<HTMLElement>()
const ratioInputs = useTemplateRef<InstanceType<typeof EditorDraftInput>[]>('ratioInputs')
const draft = shallowRef<{ ratio: Record<RatioAxis, string>, canvasBase: string }>()
const preview = computed(() => draft.value ? undefined : transformPreview(props.row))
let composing = false
let submission: Promise<string> | undefined

function change(axis: RatioAxis, value: string, canvasBase?: string) {
  draft.value = {
    ratio: { ...(draft.value?.ratio ?? accepted.value), [axis]: value },
    canvasBase: draft.value?.canvasBase ?? canvasBase ?? canvasBaseGeneration(),
  }
}
function positiveNumber(text: string) {
  const candidate = text.trim()
  if (!acceptsDecimalInput(candidate)) return undefined
  const value = Number(candidate)
  return value > 0 && Number.isFinite(value) ? value : undefined
}
function cancel() {
  draft.value = undefined
  ratioInputs.value?.forEach(input => input.cancel())
}
async function save(interactionId?: string, placementInProgress?: boolean): Promise<string> {
  if (composing) {
    root.value?.querySelector<HTMLInputElement>('input:focus')?.blur()
    if (composing) return ''
  }
  const pair = draft.value
  if (!pair) return ''
  while (submission) await submission
  if (isDisabled.value || pair !== draft.value) return ''
  const { ratio, canvasBase } = pair
  if (ratio.width === accepted.value.width && ratio.height === accepted.value.height) { draft.value = undefined; return '' }
  const width = positiveNumber(ratio.width)
  const height = positiveNumber(ratio.height)
  if (width === undefined || height === undefined) {
    cancel()
    return ''
  }
  submission = submit(props.row, { width, height }, interactionId, undefined, canvasBase, placementInProgress).then(result => {
    if (pair !== draft.value) return ''
    if (result.restoreValue || result.error) {
      cancel()
      return result.error || ''
    }
    draft.value = undefined
    return ''
  }).finally(() => { submission = undefined })
  return submission
}
async function submitStep(axis: RatioAxis, value: string | number, interactionId?: string, canvasBase?: string,
  placementInProgress?: boolean) {
  const formatted = formatRatio(value)
  change(axis, formatted, canvasBase)
  const error = await save(interactionId, placementInProgress)
  return error ? { error } : { value: formatted }
}
async function flush(releasePointer=false, reason?: 'close') {
  if (reason === 'close') {
    const errors = await Promise.all((ratioInputs.value ?? []).map(input => input.flush(releasePointer, reason)))
    const error = errors.find(Boolean)
    if (error) return error
    return save()
  }
  await Promise.all((ratioInputs.value ?? []).map(input => input.settleTransform()))
  return save()
}
function keydown(event: KeyboardEvent) {
  if (composing || event.isComposing || event.keyCode === 229 || (event.key !== 'Enter' && event.key !== 'Escape')) return
  event.preventDefault()
  event.stopPropagation()
  if (event.key === 'Escape') cancel()
  else if (!event.repeat) void flush()
}
function focusout(event: FocusEvent) {
  if (!composing && !(event.relatedTarget instanceof Node && root.value?.contains(event.relatedTarget))) void save()
}
function startComposition() { composing = true }
function endComposition() {
  composing = false
  if (!root.value?.contains(document.activeElement)) void nextTick(() => save())
}
const registration = {}
onMounted(() => rememberDraft(fieldKey, { flush, cancel, settleTransform: async () => { await flush() } }, registration))
onBeforeUnmount(() => { cancel(); rememberDraft(fieldKey, undefined, registration) })
watch(ownerKey, cancel)
</script>

<template>
  <div ref="root" class="object-editor-size-ratio" data-editor-step-control
    :data-editor-local-history="draft ? '' : undefined" @focusout="focusout" @keydown="keydown"
    @compositionstart="startComposition" @compositionend="endComposition">
    <template v-for="input in inputs" :key="input.key">
      <span v-if="input.key === 'height'" class="object-editor-size-ratio-separator" aria-hidden="true">:</span>
      <EditorDraftInput ref="ratioInputs" :input-id="`${inputId}-${input.key}`" :row="ratioInput"
        :value="draft?.ratio[input.key] ?? current[input.key]" :mixed="mixed(row) && !draft?.ratio[input.key]"
        :transform-preview="preview && { mixed: preview.mixed, value: typeof preview.value === 'object' ? preview.value?.[input.key] ?? null : null }"
        :canvas-base-generation="canvasBaseGeneration"
        :owner-key="ownerKey" :disabled="isDisabled" :label="tr(input.ko, input.en)"
        :placeholder="tr('여러 값', 'Multiple values')"
        commit-steps :stage-text="(value, canvasBase) => change(input.key, value, canvasBase)"
        :submit="(value, interaction, _gesture, canvasBase, placementInProgress) =>
          submitStep(input.key, value, interaction, canvasBase, placementInProgress)"
        :settle-placement="settlePlacement" />
    </template>
  </div>
</template>

<style scoped>
.object-editor-size-ratio { display:grid; grid-template-columns:var(--object-editor-transform-value-columns);
  align-items:start; gap:4px var(--object-editor-transform-pair-gap); min-width:0; }
.object-editor-size-ratio-separator { display:grid; place-items:center;
  block-size:var(--object-editor-transform-input-height); color:var(--ant-color-text-secondary); }
</style>
