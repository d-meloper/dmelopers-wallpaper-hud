<script setup lang="ts">
import type { JsonObject } from '../../../bridge'
import ObjectEditorGroupProperties from './ObjectEditorGroupProperties.vue'
import ObjectEditorLayoutItems from './ObjectEditorLayoutItems.vue'
import ObjectEditorSection from './ObjectEditorSection.vue'
import ObjectEditorSectionClipboardMenu from './ObjectEditorSectionClipboardMenu.vue'
import { transformDisclosureId } from './objectEditorLayout'
import type { ResolvedEditorSection } from './objectEditorLayout'

defineProps<{ sections: readonly ResolvedEditorSection[], adjustment?: boolean, groupClipboardRows?: readonly JsonObject[],
  slotItemSections?: ReadonlySet<string>, hideGroupPropertiesClipboard?: boolean }>()
const emit = defineEmits<{ toggle: [id: string, expanded: boolean] }>()
</script>

<template>
  <ObjectEditorSection v-for="section in sections" :key="section.id" :label="section.label"
    :panel-id="section.panelId" :expanded="section.expanded" collapsible panel-divider
    :icon-class="section.id === 'custom/slot-image' && section.iconClass === 'i-lucide:image' ? 'i-solar:circle-bold' : section.iconClass"
    :class="{ 'object-editor-slot-section': section.id === 'custom/slot-image' || section.id === 'custom/slot-item' }"
    @toggle="emit('toggle', section.id, !section.expanded)">
    <template #headingActions>
      <ObjectEditorSectionClipboardMenu v-if="!hideGroupPropertiesClipboard || section.id !== 'group-prefab/properties'"
        :label="section.label" :items="section.items"
        :rows="section.id === 'group-prefab/properties' ? groupClipboardRows : undefined"
        :item-section="slotItemSections?.has(section.id)"
        :surface="adjustment ? 'imageAdjustment' : 'editor'" />
    </template>
    <template v-if="section.id === 'group-prefab/properties'">
      <slot name="group-properties-start" :panel-id="section.panelId" />
      <ObjectEditorGroupProperties :items="section.items" :expanded="section.expanded" />
    </template>
    <ObjectEditorLayoutItems v-else :items="section.items" :expanded="section.expanded" :adjustment="adjustment"
      :transform-panel-id="transformDisclosureId(section.panelId)" :transform-expanded="section.transformExpanded"
      @toggle-transform="emit('toggle', transformDisclosureId(section.id), !section.transformExpanded)" />
  </ObjectEditorSection>
</template>

<style scoped>
.object-editor-slot-section {
  --object-editor-item-transform-gap-offset:-0.48;
}
</style>
