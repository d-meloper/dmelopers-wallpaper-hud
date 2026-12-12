<script setup lang="ts">
import ObjectEditorAction from './ObjectEditorAction.vue'
import ObjectEditorField from './ObjectEditorField.vue'
import ObjectEditorGroup from './ObjectEditorGroup.vue'
import ObjectEditorImagePreview from './ObjectEditorImagePreview.vue'
import ObjectEditorSectionClipboardMenu from './ObjectEditorSectionClipboardMenu.vue'
import ObjectEditorSectionHeading from './ObjectEditorSectionHeading.vue'
import { useObjectEditorControls } from './objectEditorControls'
import type { LayoutItem } from './objectEditorLayout'

defineProps<{ items: readonly LayoutItem[], expanded?: boolean, adjustment?: boolean,
  transformPanelId?: string, transformExpanded?: boolean }>()
const emit = defineEmits<{ toggleTransform: [] }>()
const { owner, translate: tr } = useObjectEditorControls()
</script>

<template>
  <template v-for="item in items" :key="item.key">
    <ObjectEditorField v-if="item.kind === 'field'" :key="owner(item.row)" :item="item" :expanded="expanded" :adjustment="adjustment" />
    <ObjectEditorAction v-else-if="item.kind === 'action'" :action="item.action" :label="item.label" :icon-class="item.iconClass"
      :target="item.target" :expanded="expanded" />
    <ObjectEditorImagePreview v-else-if="item.kind === 'image-preview'" :target="item.target" :label="item.label"
      :details-action="item.detailsAction" :expanded="expanded" />
    <ObjectEditorGroup v-else-if="item.kind === 'group'" :item="item" :expanded="expanded" :adjustment="adjustment" />
    <div v-else-if="item.kind === 'divider' && item.label" class="object-editor-layout-divider-labeled">
      <hr class="object-editor-layout-divider" />
      <span>{{ item.label }}</span>
    </div>
    <hr v-else-if="item.kind === 'divider'" class="object-editor-layout-divider" />
    <template v-else-if="item.kind === 'transform-disclosure'">
      <div v-if="transformPanelId" class="object-editor-transform-disclosure"
        :class="{ 'object-editor-item-transform-disclosure': item.target === 'item' }">
        <ObjectEditorSectionHeading class="object-editor-transform-disclosure-heading"
          :label="item.label ?? tr('트랜스폼', 'Transform')" :panel-id="transformPanelId" :expanded="transformExpanded === true" collapsible
          @toggle="emit('toggleTransform')">
          <template #actions>
            <ObjectEditorSectionClipboardMenu :label="item.label ?? tr('트랜스폼', 'Transform')" :items="item.items"
              :surface="adjustment ? 'imageAdjustment' : 'editor'" />
          </template>
        </ObjectEditorSectionHeading>
        <div v-show="transformExpanded" :id="transformPanelId" class="object-editor-layout-items object-editor-layout-transform-stack"
          :class="{ 'object-editor-layout-slot-transform': item.target === 'item' || item.target === 'slot' }">
          <hr v-if="item.divider" class="object-editor-layout-divider" />
          <ObjectEditorLayoutItems :items="item.items" :expanded="expanded !== false && transformExpanded === true" :adjustment="adjustment" />
        </div>
      </div>
    </template>
    <div v-else class="object-editor-layout-items" :class="[`object-editor-layout-${item.kind}`, {
      'object-editor-layout-slot-transform': item.kind === 'transform-stack' && (item.target === 'slot' || item.target === 'item'),
    }]">
      <ObjectEditorLayoutItems :items="item.items" :expanded="expanded" :adjustment="adjustment" />
    </div>
  </template>
</template>

<style scoped>
.object-editor-layout-items { display:grid; min-width:0; gap:8px; }
.object-editor-layout-divider { border:0; border-block-start:1px solid var(--ant-color-border-secondary); margin:0; }
.object-editor-layout-divider-labeled { display:grid; gap:10px; min-inline-size:0; color:var(--ant-color-text-secondary);
  font-size:13px; font-weight:600; overflow-wrap:anywhere; }
.object-editor-layout-row { grid-template-columns:repeat(auto-fit,minmax(min(112px,100%),1fr)); align-items:start; gap:8px var(--object-editor-action-column-gap, 14px); }
.object-editor-layout-image-stack { row-gap:9.6px; }
.object-editor-layout-transform-stack { gap:12px; }
.object-editor-transform-disclosure { display:grid; min-width:0; }
.object-editor-item-transform-disclosure:not(:first-child) {
  margin-block-start:calc(var(--object-editor-section-panel-gap) * var(--object-editor-item-transform-gap-offset, 0.3));
}
.object-editor-transform-disclosure .object-editor-transform-disclosure-heading {
  --object-editor-section-marker-size:16px;
  --object-editor-section-heading-height:var(--preference-control-height); padding:0; font-size:13px; line-height:1.4;
}
.object-editor-transform-disclosure > .object-editor-layout-transform-stack { padding-block-start:8px; }
.object-editor-layout-slot-transform {
  --object-editor-item-control-size:36px;
  --object-editor-item-control-gap:4px;
  --object-editor-transform-pair-width:16rem;
}
.object-editor-layout-slot-transform :deep(.object-editor-transform-slider-control) {
  inline-size:min(100%,var(--object-editor-transform-pair-width)); justify-self:end;
  padding-inline-start:calc(var(--object-editor-item-control-size) + var(--object-editor-item-control-gap));
}
</style>
