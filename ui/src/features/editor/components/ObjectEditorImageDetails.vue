<script setup lang="ts">
import { computed, reactive } from 'vue'
import { Switch as ASwitch } from 'ant-design-vue'
import type { JsonObject } from '../../../bridge'
import ObjectEditorField from './ObjectEditorField.vue'
import ObjectEditorImagePreview from './ObjectEditorImagePreview.vue'
import ObjectEditorSection from './ObjectEditorSection.vue'
import ObjectEditorSectionClipboardMenu from './ObjectEditorSectionClipboardMenu.vue'
import { useObjectEditorControls } from './objectEditorControls'
import { editorRowKey } from './objectEditorLayout'
import type { EditorTarget, FieldItem } from './objectEditorLayout'
import { projectImageStyleFields } from './objectEditorImageStyle'

const props = defineProps<{ rows: readonly JsonObject[], target?: EditorTarget, viewKey: string, leaving?: boolean,
  sourceRow?: JsonObject, slotDensityRow?: JsonObject }>()
const { clientId, korean, translate: tr, disabled, transitioning, selectionPending, historyPending, submitImageStyle } =
  useObjectEditorControls()
const fields = computed(() => projectImageStyleFields(props.rows, props.target, props.viewKey, korean.value))
const slotDensity = computed<FieldItem | undefined>(() => {
  const row = props.slotDensityRow
  if (props.target === 'slot' && row) return { kind: 'field', key: editorRowKey(row), row }
})
const previewClipboardRows = computed(() => [props.sourceRow, slotDensity.value?.row]
  .filter((row): row is JsonObject => !!row))
const sections = computed(() => ([
  { id: 'colorFill', label: tr('색상 채우기', 'Color fill'), iconClass: 'i-solar:flat-brush-linear' },
  { id: 'shadow', label: tr('그림자', 'Shadow'), iconClass: 'i-solar:shadow-linear' },
  { id: 'outline', label: tr('외곽선', 'Outline'), iconClass: 'i-solar:circle-linear' },
] as const).map(section => {
  const prefix = `image.${section.id}.`
  const sectionFields = fields.value.filter(field => field.key.startsWith(prefix))
  const toggle = sectionFields.find(field => field.key === `${prefix}enabled`)
  return {
    ...section,
    toggle,
    fields: sectionFields.filter(field => field !== toggle),
    clipboardRows: sectionFields.map(field => field.row),
  }
}))
type StyleSection = (typeof sections.value)[number]
const pending = reactive(new Map<StyleSection['id'], boolean>())
const expanded = (section: StyleSection) =>
  pending.get(section.id) ?? (section.toggle?.row.value === true && !section.toggle.row.mixed)
const toggleDisabled = (section: StyleSection) => !section.toggle || !!section.toggle.row.disabled ||
  disabled.value || transitioning.value || selectionPending.value || historyPending.value || !!props.leaving || pending.has(section.id)

async function setEnabled(section: StyleSection, enabled: boolean) {
  const row = section.toggle?.row
  if (!row || toggleDisabled(section) || (!row.mixed && row.value === enabled)) return
  pending.set(section.id, enabled)
  try {
    await submitImageStyle(row, enabled)
  } finally {
    pending.delete(section.id)
  }
}
</script>

<template>
  <ObjectEditorImagePreview :target="target" class="object-editor-image-details-preview" read-only effects
    :label="tr('현재 이미지와 효과 미리보기', 'Current image and effects preview')">
    <template v-if="previewClipboardRows.length" #details>
      <div class="object-editor-image-preview-fields" :class="{ 'has-slot-density': slotDensity }">
        <ObjectEditorField v-if="slotDensity" :item="slotDensity" image-style />
        <ObjectEditorSectionClipboardMenu :label="tr('이미지 미리보기', 'Image preview')"
          :rows="previewClipboardRows" surface="imagePreview" />
      </div>
    </template>
  </ObjectEditorImagePreview>
  <ObjectEditorSection v-for="section in sections" :key="section.id" :label="section.label" class="object-editor-image-style-section"
    :panel-id="`${clientId}-details-${section.id}`" :icon-class="section.iconClass"
    collapsible :expanded="expanded(section)" :toggle-disabled="toggleDisabled(section)"
    @toggle="setEnabled(section, !expanded(section))">
    <template #headingActions>
      <div class="object-editor-image-style-actions">
        <ASwitch v-if="section.toggle" :checked="expanded(section)" :disabled="toggleDisabled(section)"
          :aria-label="section.toggle.row.mixed ? `${section.toggle.label} (${tr('여러 값', 'Multiple values')})` : section.toggle.label"
          @change="checked => setEnabled(section, checked === true)" />
        <ObjectEditorSectionClipboardMenu :label="section.label" :rows="section.clipboardRows" surface="imageStyle" />
      </div>
    </template>
    <ObjectEditorField v-for="field in section.fields" :key="field.key" :item="field"
      :label-column="field.row.kind === 'select' || field.row.kind === 'color'" image-style />
  </ObjectEditorSection>
</template>

<style scoped>
.object-editor-image-details-preview + .object-editor-image-style-section {
  margin-block-start:var(--object-editor-section-gap);
}
.object-editor-image-preview-fields { display:flex; justify-content:flex-end; }
.object-editor-image-preview-fields.has-slot-density { display:grid; grid-template-columns:minmax(0,1fr) auto; align-items:start; gap:6px; }
.object-editor-image-style-section {
  --object-editor-section-panel-top:12px;
  --object-editor-section-panel-gap-override:25.6px;
}
.object-editor-image-style-actions { display:flex; flex:none; align-items:center; gap:6px; margin-inline-start:auto; }
</style>
