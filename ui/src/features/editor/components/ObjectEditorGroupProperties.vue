<script setup lang="ts">
import { computed } from 'vue'
import ObjectEditorField from './ObjectEditorField.vue'
import { useObjectEditorControls } from './objectEditorControls'
import type { FieldItem, LayoutItem } from './objectEditorLayout'

const props = defineProps<{ items: readonly LayoutItem[], expanded: boolean }>()
const { owner, translate: tr } = useObjectEditorControls()
const gridRows = [
  { ko: '개수', en: 'Count', fields: ['objectGroup.countX', 'objectGroup.countY'] },
  { ko: '간격', en: 'Spacing', fields: ['objectGroup.spaceX', 'objectGroup.spaceY'] },
]
const grid = computed(() => {
  const fields = new Map<string, FieldItem>()
  for (const item of props.items) {
    if (item.kind !== 'row') continue
    for (const field of item.items) {
      if (field.kind === 'field') fields.set(field.row.field, field)
    }
  }
  return gridRows.map(row => ({ ...row, items: row.fields.map(field => fields.get(field)) }))
    .filter(row => row.items.some(Boolean))
})
</script>

<template>
  <table v-if="grid.length" class="object-editor-group-grid" :aria-label="tr('격자 배치', 'Grid layout')">
    <colgroup><col class="object-editor-group-grid-label" /><col /><col /></colgroup>
    <thead>
      <tr>
        <td />
        <th scope="col">{{ tr('가로', 'Horizontal') }}</th>
        <th scope="col">{{ tr('세로', 'Vertical') }}</th>
      </tr>
    </thead>
    <tbody>
      <tr v-for="row in grid" :key="row.en">
        <th scope="row">{{ tr(row.ko, row.en) }}</th>
        <td v-for="(item, axis) in row.items" :key="axis">
          <ObjectEditorField v-if="item" :key="owner(item.row)" :item="item" :expanded="expanded" />
        </td>
      </tr>
    </tbody>
  </table>
</template>

<style scoped>
.object-editor-group-grid { width:100%; table-layout:fixed; border-spacing:0; }
.object-editor-group-grid-label { width:6rem; }
.object-editor-group-grid th { font-size:13px; text-align:start; overflow-wrap:anywhere; }
.object-editor-group-grid thead th { padding-block-end:4px; color:var(--ant-color-text-secondary); }
.object-editor-group-grid tbody :is(th, td) { padding-block:4px; }
.object-editor-group-grid :is(th, td) { padding-inline:0; }
.object-editor-group-grid tr > :last-child { padding-inline-start:12px; }
.object-editor-group-grid th[scope="row"] { vertical-align:top; padding-block-start:11px; }
.object-editor-group-grid :deep(.object-editor-row > label) {
  position:absolute; inline-size:1px; block-size:1px; overflow:hidden; clip-path:inset(50%); white-space:nowrap;
}
</style>
