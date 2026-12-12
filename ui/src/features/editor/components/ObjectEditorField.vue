<script setup lang="ts">
import { computed, shallowRef } from 'vue'
import { Select as ASelect } from 'ant-design-vue'
import type { JsonObject } from '../../../bridge'
import EditorDraftInput from './EditorDraftInput.vue'
import LaunchTargetInput from './LaunchTargetInput.vue'
import ObjectEditorColorGesture from './ObjectEditorColorGesture.vue'
import ObjectEditorSlider from './ObjectEditorSlider.vue'
import { useObjectEditorControls } from './objectEditorControls'
import type { EditorGesturePhase } from './objectEditorGesture'
import { displayRotation, editorRowKey, fieldLabel, imageSizePercentField,
  imageSliderRanges, isImageAdjustmentField, rotationRange,
  slotBorderDensityField, slotBorderDensityRange } from './objectEditorLayout'
import type { FieldItem } from './objectEditorLayout'

const props = defineProps<{ item: FieldItem, expanded?: boolean, adjustment?: boolean, imageStyle?: boolean,
  transformCell?: boolean, second?: boolean, ariaLabel?: string, adjustmentGroup?: boolean, labelColumn?: boolean }>()
const controls = useObjectEditorControls()
const { clientId, korean, translate: tr, disabled, historyPending, adjustmentDisabled, rememberDraft, owner, mixed,
  pickLaunchTarget } = controls
const row = computed(() => props.item.row)
const fieldKey = computed(() => editorRowKey(row.value))
const inputId = computed(() => `${clientId}-${fieldKey.value}`)
const label = computed(() => props.item.label ?? fieldLabel(row.value, korean.value))
const controlLabel = computed(() => props.ariaLabel ?? (props.adjustment ? `${tr('세부 조정', 'Fine adjustment')} ${label.value}` : label.value))
const rotation = computed(() => row.value.field === 'object.rotation' && row.value.commitOnly === true)
const angle = computed(() => rotation.value || row.value.field === 'image.shadow.angle')
const imageSizePercent = computed(() => row.value.field === imageSizePercentField)
const imageField = computed(() => isImageAdjustmentField(row.value.field) ? row.value.field : undefined)
const slotDensity = computed(() => row.value.field === slotBorderDensityField)
const hasMixedValue = computed(() => props.imageStyle ? !!row.value.mixed : mixed(row.value))
const range = computed(() => {
  if (angle.value) return rotation.value ? rotationRange : { ...rotationRange, defaultValue: row.value.defaultValue ?? 45 }
  if (imageSizePercent.value || (props.imageStyle && row.value.kind === 'number' && !row.value.commitSteps)) {
    const { min, max, step, defaultValue } = row.value
    return { min, max, step, defaultValue }
  }
  if (slotDensity.value) return slotBorderDensityRange
  if (imageField.value && (props.adjustment || row.value.kind === 'number')) return imageSliderRanges[imageField.value]
})
const value = computed(() => props.imageStyle ? row.value.value :
  props.adjustment && imageField.value ? controls.adjustmentValue(imageField.value) : controls.rowValue(row.value))
const transformPreview = computed(() => props.imageStyle || props.adjustment ? undefined : controls.transformPreview(row.value))
const ownerKey = computed(() => props.imageStyle ? `${row.value.imageStyleViewKey}/${fieldKey.value}` :
  props.adjustment ? `${controls.adjustmentPreview.value?.key}/${row.value.field}` : owner(row.value))
const isDisabled = computed(() => (props.adjustment ? adjustmentDisabled.value : disabled.value) || !!row.value.disabled)
type ChoiceValue = number | string
const emptyChoice: ChoiceValue[] = []
const choiceOptions = computed<{ value: ChoiceValue, label: string }[]>(() => row.value.options || [])
const choiceDraft = shallowRef<{ owner: string, value: ChoiceValue }>()
const pendingChoice = computed(() => choiceDraft.value?.owner === ownerKey.value ? choiceDraft.value : undefined)
const selectedChoice = computed<ChoiceValue | ChoiceValue[]>(() => {
  if (pendingChoice.value) return pendingChoice.value.value
  const chosen = !hasMixedValue.value && choiceOptions.value.find(option => option.value === value.value)
  // An empty array keeps Ant's single selector controlled while showing its placeholder.
  return chosen ? chosen.value : emptyChoice
})
const choiceDisabled = computed(() => isDisabled.value || !!props.imageStyle && historyPending.value)
const draftRegistration = {}
const setDraft = (handle: unknown) => rememberDraft(fieldKey.value, handle, draftRegistration)
const reason = computed(() => {
  if (row.value.commitOnly !== true) return row.value.reason
  if (row.value.reason === 'managed-position') return tr('슬롯 묶음이 위치를 관리합니다.', 'The slot group controls this position.')
  if (row.value.reason === 'managed-scale') return tr('슬롯 묶음이 배율을 관리합니다.', 'The slot group controls this scale.')
  if (row.value.reason === 'linked-size') return tr('자식 객체에 연결된 크기입니다.', 'This size is linked to a child object.')
  if (row.value.reason === 'linked-slot-size') return tr('실행 객체 크기에 맞춰 조절됩니다.', 'The launch object controls this size.')
  if (row.value.reason === 'managed-indicator') return tr('표시기에서 관리하는 객체입니다.', 'The indicator controls this object.')
  return undefined
})
function submit(value: unknown, interaction?: string, gesture?: EditorGesturePhase, canvasBase?: string,
  placementInProgress?: boolean) {
  return props.imageStyle ? controls.submitImageStyle(row.value, value, interaction, gesture) :
    controls.submit(row.value, value, interaction, gesture, canvasBase, placementInProgress)
}
function submitSlider(value: number, interaction: string, finished: boolean, canceled?: boolean, canvasBase?: string) {
  if (props.imageStyle) return submit(value, interaction, canceled ? 'cancel' : finished ? 'commit' : 'preview')
  if (rotation.value && row.value.rotationPreview === true)
    return controls.submitRotation(row.value, value, interaction, canceled ? 'cancel' : finished ? 'commit' : 'preview', canvasBase)
  if (imageSizePercent.value) return controls.submitSizePercent(row.value, value, interaction, finished, canceled, canvasBase)
  return props.adjustment && imageField.value ? controls.submitAdjustment(imageField.value, value, interaction, finished)
    : submit(value, interaction)
}
function updateDraft(value: number | undefined) {
  if (props.adjustment && imageField.value) controls.updateAdjustmentDraft(imageField.value, value)
}
async function submitChoice(candidate: unknown) {
  const option = choiceOptions.value.find(option => option.value === candidate)
  if (choiceDisabled.value || !option || option.value === selectedChoice.value) return
  const draft = { owner: ownerKey.value, value: option.value }
  choiceDraft.value = draft
  try { await submit(option.value) }
  finally { if (choiceDraft.value === draft) choiceDraft.value = undefined }
}
let checkboxRevision = 0
async function submitCheckbox(event: Event) {
  const control = event.target as HTMLInputElement
  const revision = ++checkboxRevision
  const target = ownerKey.value
  await submit(control.checked)
  if (!props.imageStyle || revision !== checkboxRevision || target !== ownerKey.value || !control.isConnected) return
  control.checked = Boolean(value.value)
  control.indeterminate = hasMixedValue.value
}
</script>

<template>
  <div class="object-editor-row" :class="{
    'object-editor-transform-cell': transformCell, 'object-editor-transform-second': second,
    'object-editor-label-column': labelColumn || slotDensity, 'object-editor-density-row': slotDensity,
    'object-editor-image-style-choice': imageStyle && labelColumn,
    'object-editor-transform-slider': item.transformSliderLine, 'object-editor-image-offset': adjustment || adjustmentGroup,
    'object-editor-image-offset-scale': adjustmentGroup && row.field === 'image.scale',
  }" :title="row.commitOnly ? reason : undefined" :data-editor-history-controls="range || row.commitOnly ? '' : undefined">
    <label :for="inputId" :class="{ 'object-editor-transform-title': item.transformSliderLine }">{{ label }}</label>
    <ObjectEditorSlider v-if="range" :ref="setDraft" :input-id="inputId" :row="row" :value="value"
      :mixed="!adjustment && hasMixedValue" :label="controlLabel" :owner-key="ownerKey"
      :transform-preview="transformPreview" :canvas-base-generation="controls.canvasBaseGeneration"
      :disabled="isDisabled" :history-pending="(adjustment || angle || imageSizePercent || slotDensity || imageStyle) && historyPending" :range="range"
      :project-value="rotation ? displayRotation : undefined" :unit="angle ? '°' : imageStyle ? row.unit : imageSizePercent ? '%' : undefined"
      :equivalent-endpoints="angle" :fraction-digits="slotDensity ? 1 : undefined" :tooltip-while-changing="angle || imageSizePercent || slotDensity || imageStyle"
      :restore-on-cancel="rotation && row.rotationPreview === true || imageSizePercent || imageStyle" :adaptive-maximum="imageSizePercent"
      :commit-at-max="imageSizePercent && row.overLimit === true"
      :class="{ 'object-editor-transform-slider-control': item.transformSliderLine,
        'object-editor-transform-slider-control--empty': rotation && isDisabled && value == null && !hasMixedValue }"
      :default-suffix="tr(' (기본값)', ' (default)')" :submit="submitSlider" @draft-change="updateDraft" />
    <LaunchTargetInput v-else-if="row.kind === 'launchTarget'" :ref="setDraft" :value="value as JsonObject | null"
      :mixed="hasMixedValue" :disabled="isDisabled" :label="controlLabel" :owner-key="ownerKey" :korean="korean"
      :portable-launch-only="row.portableLaunchOnly" :detail-scene-names="row.detailSceneNames"
      :submit="submit" :pick="(type, restoreFocus) => pickLaunchTarget(row, type, restoreFocus)" />
    <div v-else-if="row.kind === 'color'" class="object-editor-color-controls">
      <span v-if="hasMixedValue" class="object-editor-mixed">{{ tr('여러 값', 'Multiple values') }}</span>
      <ObjectEditorColorGesture :ref="setDraft" :id="inputId" :label="controlLabel"
        :value="value" :mixed="hasMixedValue" :disabled="isDisabled || !!imageStyle && historyPending" :owner-key="ownerKey"
        :korean="korean" :preview="imageStyle === true" :submit="submit" />
    </div>
    <template v-else-if="row.kind === 'boolean'">
      <span v-if="hasMixedValue" class="object-editor-mixed">{{ tr('여러 값', 'Multiple values') }}</span>
      <input :id="inputId" type="checkbox" :checked="Boolean(value)" :indeterminate="hasMixedValue"
        :aria-checked="hasMixedValue ? 'mixed' : Boolean(value)" :disabled="isDisabled"
        @change="submitCheckbox" />
    </template>
    <ASelect v-else-if="row.kind === 'select'" :id="inputId" class="object-editor-select preference-select-wrap"
      :value="selectedChoice" :options="choiceOptions" :disabled="choiceDisabled"
      :placeholder="hasMixedValue ? tr('여러 값', 'Multiple values') : tr('미설정', 'Not set')"
      :aria-label="controlLabel" :aria-busy="!!pendingChoice" @change="submitChoice" />
    <EditorDraftInput v-else-if="row.kind === 'text' || row.kind === 'number'" :input-id="inputId" :ref="setDraft"
      :row="row" :value="value" :mixed="hasMixedValue" :label="controlLabel" :owner-key="ownerKey" :disabled="isDisabled" :preview-field="imageStyle"
      :transform-preview="transformPreview" :canvas-base-generation="controls.canvasBaseGeneration"
      :commit-steps="row.commitOnly === true && row.commitSteps !== false" :placeholder="tr('여러 값', 'Multiple values')"
      :submit="submit" :settle-placement="controls.settlePlacement" />
    <p v-else class="object-editor-notice">{{ tr('지원하지 않는 편집 항목입니다.', 'This option is unsupported.') }}</p>
    <span v-if="imageStyle && range && hasMixedValue" class="object-editor-mixed">{{ tr('여러 값', 'Multiple values') }}</span>
    <p v-if="!item.transformSliderLine && !transformCell && row.disabled && reason" class="object-editor-notice object-editor-reason">{{ reason }}</p>
  </div>
</template>

<style scoped>
.object-editor-row { display:flex; flex-direction:column; align-items:flex-start; gap:8px; min-width:0; }
.object-editor-row>label { min-inline-size:0; overflow-wrap:anywhere; font-size:13px; font-weight:600; }
.object-editor-label-column { display:grid; grid-template-columns:6rem minmax(0,1fr); align-items:start; gap:8px 12px; }
.object-editor-label-column>label { display:flex; align-items:center; min-height:32px; }
.object-editor-density-row { grid-template-columns:max-content minmax(0,1fr); align-items:center; }
.object-editor-select { inline-size:100%; min-inline-size:0; }
.object-editor-color-controls { display:flex; flex-direction:column; align-items:flex-start; gap:8px; min-width:0; }
.object-editor-label-column > .object-editor-color-controls { flex-flow:row wrap; align-items:center; min-height:32px; }
.object-editor-label-column > .object-editor-color-controls > .object-editor-mixed { order:1; }
.object-editor-image-style-choice { align-items:center; }
.object-editor-image-style-choice > .object-editor-select { justify-self:end; inline-size:min(100%, 10rem); }
.object-editor-image-style-choice > .object-editor-color-controls { justify-content:flex-end; }
.object-editor-image-style-choice > .object-editor-color-controls > .object-editor-mixed { order:0; }
.object-editor-notice,.object-editor-mixed { margin:0; color:var(--ant-color-text-secondary); font-size:12px; line-height:1.6; }
.object-editor-reason { color:var(--ant-color-text-tertiary); }
.object-editor-image-offset { gap:3px; }
.object-editor-image-offset>label { color:var(--ant-color-text-secondary); font-size:12px; font-weight:500; }
.object-editor-image-offset-scale { grid-column:1 / -1; }
.object-editor-image-offset :deep(.object-editor-slider-control) { width:auto; }
.object-editor-transform-slider { display:grid; grid-template-columns:4rem minmax(0,1fr); align-items:center; gap:10px; }
.object-editor-transform-title { display:flex; align-items:center; min-height:36px; font-size:13px; font-weight:600; }
.object-editor-transform-slider-control { box-sizing:border-box;
  padding-inline-start:calc(var(--object-editor-transform-axis-width, 2.25rem) + var(--object-editor-transform-axis-gap, 4px)); }
.object-editor-transform-slider-control :deep(.ant-slider-horizontal) { margin-inline:0; }
.object-editor-transform-slider-control--empty :deep(.ant-slider-track),
.object-editor-transform-slider-control--empty :deep(.ant-slider-handle) { visibility:hidden; }
</style>
