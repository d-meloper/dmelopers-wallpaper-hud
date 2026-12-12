<script setup lang="ts">
import { Button as AButton, Select as ASelect } from 'ant-design-vue'
import { computed } from 'vue'
import { useObjectEditorControls } from './objectEditorControls'
import type { ObjectEditorPrefabChoices } from './objectEditorGroupPrefab'

const props = defineProps<{ group: ObjectEditorPrefabChoices, panelId: string, disabled: boolean, canEdit: boolean }>()
const emit = defineEmits<{ choose: [id: string], edit: [] }>()
const { translate: tr } = useObjectEditorControls()
const currentOption = computed(() => {
  const choice = props.group.options.find(({ id }) => id === props.group.prefabId)
  return choice ? { value: choice.id, label: choice.label } : undefined
})
const showType = computed(() => props.group.options.length > 0)
const options = computed(() => props.group.options.filter(({ id }) => id !== props.group.prefabId)
  .map(({ id, label }) => ({ value: id, label })))

function choose(option: unknown) {
  if (option && typeof option === 'object' && 'value' in option && typeof option.value === 'string')
    emit('choose', option.value)
}
</script>

<template>
  <div v-if="showType || canEdit" class="object-editor-group-prefab-controls"
    :class="{ 'object-editor-group-prefab-controls--edit-only': !showType }">
    <label v-if="showType" :id="`${panelId}-prefab-label`" :for="`${panelId}-prefab`">
      {{ tr('대상 객체 유형', 'Target object type') }}
    </label>
    <ASelect v-if="showType" :id="`${panelId}-prefab`" :aria-labelledby="`${panelId}-prefab-label`"
      class="object-editor-group-prefab-select preference-select-wrap" :value="currentOption" :options="options" label-in-value
      :placeholder="tr('여러 값', 'Multiple values')"
      :disabled="disabled || !options.length" @change="choose" />
    <AButton v-if="canEdit" data-group-target-button type="text" class="object-editor-group-prefab-edit"
      :class="{ 'preference-icon-action': showType }" :disabled="disabled"
      :aria-label="tr('대상 객체 편집하기', 'Edit target object')" :title="tr('대상 객체 편집하기', 'Edit target object')"
      @click="emit('edit')">
      <template #icon><span class="object-editor-group-prefab-edit-icon i-lucide:pencil" aria-hidden="true" /></template>
      <template v-if="!showType">{{ tr('대상 객체 편집하기', 'Edit target object') }}</template>
    </AButton>
  </div>
</template>

<style scoped>
.object-editor-group-prefab-controls {
  display:grid; grid-template-columns:minmax(0,max-content) minmax(0,1fr) auto;
  align-items:center; gap:12px; min-inline-size:0;
}
.object-editor-group-prefab-controls--edit-only { display:flex; }
.object-editor-group-prefab-controls > label { font-size:13px; font-weight:600; line-height:1.25; }
.object-editor-group-prefab-select { inline-size:100%; min-inline-size:0; }
.object-editor-group-prefab-controls--edit-only .object-editor-group-prefab-edit.ant-btn {
  display:inline-flex; align-items:center; block-size:var(--preference-icon-action-compact); gap:6px;
  padding:0 6px; line-height:1;
}
.object-editor-group-prefab-edit-icon { display:block; inline-size:16px; block-size:16px; }
</style>
