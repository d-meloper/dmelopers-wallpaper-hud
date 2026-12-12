<script setup lang="ts">
import PreferenceOptionGroup from '../../../components/preference-option-group/index.vue'
import ObjectEditorSectionHeading from './ObjectEditorSectionHeading.vue'

defineProps<{ label: string, panelId: string, expanded: boolean, collapsible?: boolean, toggleDisabled?: boolean,
  headingDraggable?: boolean, panelDivider?: boolean, iconClass?: string }>()
const emit = defineEmits<{
  toggle: [], headingDragStart: [event: DragEvent], headingDragEnd: [],
}>()
</script>

<template>
  <section class="object-editor-section" :aria-labelledby="`${panelId}-heading`">
    <slot name="beforeHeading" />
    <div class="object-editor-section-card preference-panel preference-panel--inset">
      <ObjectEditorSectionHeading :heading-id="`${panelId}-heading`" :panel-id="panelId" :label="label"
        :icon-class="iconClass" :expanded="expanded" :collapsible="collapsible" :toggle-disabled="toggleDisabled"
        :draggable="headingDraggable || undefined"
        class="object-editor-section-heading" @toggle="emit('toggle')" @dragstart="emit('headingDragStart', $event)"
        @dragend="emit('headingDragEnd')">
        <template v-if="$slots.headingActions" #actions><slot name="headingActions" /></template>
      </ObjectEditorSectionHeading>
      <PreferenceOptionGroup v-show="expanded" :id="panelId" :grouped="false" class="object-editor-section-panel"
        :class="{ 'object-editor-section-panel--divider': panelDivider }">
        <slot />
      </PreferenceOptionGroup>
    </div>
    <slot name="afterPanel" />
  </section>
</template>

<style scoped>
.object-editor-section { --object-editor-section-gap:12px; min-width:0; }
.object-editor-section + .object-editor-section { margin-block-start:var(--object-editor-section-gap); }
.object-editor-section-panel {
  --object-editor-section-panel-gap:var(--object-editor-section-panel-gap-override, 32px);
  gap:var(--object-editor-section-panel-gap);
  padding:var(--object-editor-section-panel-top, 4px) var(--object-editor-content-inset, 16px) 16px;
}
.object-editor-section-panel--divider { position:relative; padding-block-start:20px; }
.object-editor-section-panel--divider::before {
  content:''; position:absolute; inset-block-start:1px; inset-inline:var(--object-editor-content-inset, 16px);
  border-block-start:2px solid var(--ant-color-border-secondary); pointer-events:none;
}
.object-editor-section-heading[draggable="true"] { cursor:grab; }
</style>
