<script setup lang="ts">
import { computed } from 'vue'
import { Button as AButton } from 'ant-design-vue'
import PreferenceTooltip from '../../../components/preference-tooltip/index.vue'
import ObjectEditorAction from './ObjectEditorAction.vue'
import ObjectEditorField from './ObjectEditorField.vue'
import ObjectEditorSizeRatio from './ObjectEditorSizeRatio.vue'
import { useObjectEditorControls } from './objectEditorControls'
import { editorFieldKey, fieldLabel, objectEditorGroupSizeRows } from './objectEditorLayout'
import type { FieldItem, GroupItem } from './objectEditorLayout'

const props = defineProps<{ item: GroupItem, expanded?: boolean, adjustment?: boolean }>()
const { structuralEditUnavailable, historyPending, resettingImage,
  sizeModeRow, submit, translate: tr, korean, owner, rowValue } = useObjectEditorControls()
const isSecondAxis = (field: FieldItem) => field.row.field === 'object.y' || field.row.field === 'object.height'
const positionGroup = computed(() => props.item.group === 'transform.position')
const relativePosition = computed(() => positionGroup.value && props.item.fields.some(field => field.row.positionPercent === true))
const sizeRows = computed(() => objectEditorGroupSizeRows(props.item, sizeModeRow))
const ratioRow = computed(() => sizeRows.value.ratio)
const sizeLabel = computed(() => props.item.label ?? tr('크기', 'Size'))
const percentField = computed<FieldItem | undefined>(() => {
  const row = sizeRows.value.percent
  if (row) return { kind: 'field', key: editorFieldKey(row.field, row.target), row, transformSliderLine: true,
    label: sizeLabel.value }
})
const sizeLink = computed(() => props.item.sizeLink)
const sizeLinkPressed = computed(() => sizeLink.value?.row.value === true)
const sizeLinkLabel = computed(() => sizeLink.value ? fieldLabel(sizeLink.value.row, korean.value) : '')
// Both buttons use the same pending value until the native projection accepts it.
const sizeLinkDisabled = computed(() => {
  const field = sizeLink.value
  return !field || !!field.row.disabled || structuralEditUnavailable.value || historyPending.value || resettingImage.value ||
    rowValue(field.row) !== field.row.value
})
const transformTitle = computed(() => {
  if (ratioRow.value) {
    if (props.item.label && props.item.target === 'slot') return tr('슬롯 비율', 'Slot ratio')
    if (props.item.label && props.item.target === 'item') return tr('실행 객체 비율', 'Launch object ratio')
    return tr('비율', 'Ratio')
  }
  if (relativePosition.value) return tr('상대 위치', 'Relative position')
  return props.item.label ?? (positionGroup.value ? tr('위치', 'Position') : tr('크기', 'Size'))
})

function toggleSizeLink() {
  const field = sizeLink.value
  if (!field || sizeLinkDisabled.value) return
  void submit(field.row, !sizeLinkPressed.value)
}
</script>

<template>
  <div v-if="item.group === 'image.adjustment'" class="object-editor-image-offset-fields"
    :class="{ 'object-editor-image-offset-pair': item.fields.filter(field => field.row.field !== 'image.scale').length > 1 }">
    <ObjectEditorField v-for="field in item.fields" :key="owner(field.row)" :item="field" :expanded="expanded"
      :adjustment="adjustment" adjustment-group />
  </div>
  <div v-else-if="item.group === 'item.launch'" class="object-editor-launch-fields">
    <ObjectEditorField v-for="field in item.fields" :key="owner(field.row)" :item="field" :expanded="expanded" label-column />
  </div>
  <div v-else class="object-editor-transform-line" data-editor-history-controls>
    <div class="object-editor-transform-title">
      <span class="object-editor-transform-title-text">{{ transformTitle }}</span>
    </div>
    <div v-if="ratioRow" class="object-editor-transform-pair">
      <ObjectEditorAction v-if="!item.hideSizeReset" class="object-editor-ratio-reset-anchor" action="image.resetSize"
        :target="item.target" :label="item.sizeResetLabel" />
      <ObjectEditorSizeRatio :key="owner(ratioRow)" :row="ratioRow" class="object-editor-ratio-inputs" />
    </div>
    <div v-else :class="positionGroup ? 'object-editor-transform-pair object-editor-position-fields' : 'object-editor-transform-fields'">
      <ObjectEditorField v-for="field in item.fields" :key="owner(field.row)" :item="field" :expanded="expanded"
        transform-cell :second="isSecondAxis(field)"
        :aria-label="positionGroup ? `${transformTitle} ${isSecondAxis(field) ? 'Y' : 'X'}` : undefined" />
    </div>
    <div v-if="percentField || sizeLink" class="object-editor-transform-size-percent"
      :class="{ 'object-editor-transform-size-percent--with-link': sizeLink }">
      <div v-if="sizeLink" class="object-editor-size-link-placement">
        <PreferenceTooltip class="object-editor-size-link-anchor" :title="sizeLinkLabel">
          <AButton class="object-editor-transform-button" :type="sizeLinkPressed ? 'primary' : 'default'"
            :aria-label="sizeLinkLabel" :aria-pressed="sizeLinkPressed" :disabled="sizeLinkDisabled" @click="toggleSizeLink">
            <template #icon><span class="object-editor-transform-icon i-solar:link-minimalistic-2-bold" aria-hidden="true" /></template>
          </AButton>
        </PreferenceTooltip>
      </div>
      <ObjectEditorField v-if="percentField" :key="owner(percentField.row)" :item="percentField" :expanded="expanded" />
      <div v-else class="object-editor-transform-title">{{ sizeLabel }}</div>
    </div>
  </div>
</template>

<style scoped>
.object-editor-image-offset-fields { display:grid; min-width:0; gap:8px 14px; }
.object-editor-image-offset-pair { grid-template-columns:repeat(2,minmax(0,1fr)); }
.object-editor-launch-fields { display:grid; gap:12px; min-width:0; }
.object-editor-transform-line {
  --object-editor-transform-input-height:var(--object-editor-item-control-size, 36px);
  --object-editor-transform-pair-gap:var(--object-editor-item-control-gap, 4px);
  --object-editor-transform-title-column:4rem;
  --object-editor-transform-column-gap:10px;
  display:grid; grid-template-columns:var(--object-editor-transform-title-column) minmax(0,1fr);
  align-items:start; gap:8px var(--object-editor-transform-column-gap);
}
.object-editor-transform-title { display:flex; align-items:center; min-height:36px; font-size:13px; font-weight:600; }
.object-editor-transform-title-text { min-width:0; overflow-wrap:anywhere; }
.object-editor-transform-fields { grid-area:1 / 2; display:grid; grid-template-columns:minmax(0,1fr) 36px minmax(0,1fr); gap:8px; }
.object-editor-transform-fields :deep(.object-editor-transform-cell) { grid-area:1 / 1; display:grid;
  grid-template-columns:var(--object-editor-transform-axis-width, 2.25rem) minmax(0,1fr);
  align-items:start; gap:var(--object-editor-transform-axis-gap, 4px); min-width:0; }
.object-editor-transform-fields :deep(.object-editor-transform-second) { grid-column:3; }
.object-editor-transform-fields :deep(.object-editor-transform-cell > label) { padding-top:8px; text-align:right;
  color:var(--ant-color-text-secondary); font-size:12px; font-weight:400; }
.object-editor-transform-size-percent { grid-column:1 / -1; }
.object-editor-transform-size-percent--with-link {
  display:grid; grid-template-columns:var(--object-editor-transform-title-column) minmax(0,1fr);
  align-items:center; column-gap:var(--object-editor-transform-column-gap);
}
.object-editor-transform-size-percent--with-link > :deep(.object-editor-row) { grid-area:1 / 1 / 2 / -1; }
.object-editor-transform-size-percent--with-link > .object-editor-transform-title { grid-area:1 / 1; }
.object-editor-size-link-placement {
  grid-area:1 / 2; display:grid; justify-items:start; justify-self:end;
  inline-size:min(100%,var(--object-editor-transform-pair-width, 16rem)); z-index:1; pointer-events:none;
}
.object-editor-size-link-anchor { pointer-events:auto; }
.object-editor-transform-pair {
  --object-editor-transform-value-columns:minmax(0,1fr) 1rem minmax(0,1fr);
  grid-area:1 / 2; display:grid; grid-template-columns:var(--object-editor-transform-input-height) var(--object-editor-transform-value-columns);
  align-items:start; justify-self:end; column-gap:var(--object-editor-transform-pair-gap);
  inline-size:min(100%,var(--object-editor-transform-pair-width, 16rem));
}
.object-editor-position-fields :deep(.object-editor-transform-cell) { display:contents; }
.object-editor-position-fields :deep(.object-editor-transform-cell > label) { grid-area:1 / 1; display:grid; align-items:center;
  justify-self:end; block-size:var(--object-editor-transform-input-height); color:var(--ant-color-text-secondary);
  font-size:12px; font-weight:400; }
.object-editor-position-fields :deep(.object-editor-transform-second > label) { grid-column:3; justify-self:center; }
.object-editor-position-fields :deep(.object-editor-transform-cell > .editor-draft) { grid-area:1 / 2; min-width:0; }
.object-editor-position-fields :deep(.object-editor-transform-second > .editor-draft) { grid-column:4; }
.object-editor-transform-pair :deep(.editor-step-input),
.object-editor-transform-pair :deep(.object-editor-input) { box-sizing:border-box; block-size:var(--object-editor-transform-input-height); }
.object-editor-transform-pair :deep(.editor-step-input .ant-input-number-input-wrap),
.object-editor-transform-pair :deep(.editor-step-input .ant-input-number-input) { block-size:100%; }
.object-editor-ratio-reset-anchor { grid-area:1 / 1; }
.object-editor-ratio-inputs { grid-column:2 / -1; grid-row:1; }
.object-editor-transform-button { display:grid; place-items:center; padding:0;
  inline-size:var(--object-editor-transform-input-height); block-size:var(--object-editor-transform-input-height); }
.object-editor-transform-icon { display:inline-block; width:16px; height:16px; vertical-align:middle; }
</style>
