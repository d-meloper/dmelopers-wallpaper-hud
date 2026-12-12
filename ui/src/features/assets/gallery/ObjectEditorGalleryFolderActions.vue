<script setup lang="ts">
import { computed } from 'vue'

const props = defineProps<{ label: string, korean: boolean, disabled: boolean }>()
const emit = defineEmits<{ rename: [], delete: [event: MouseEvent] }>()
const deleteLabel = computed(() => props.korean ? `${props.label} 폴더 삭제` : `Delete ${props.label} folder`)
</script>

<template>
  <div class="image-gallery-folder-actions" draggable="false" @dragstart.stop.prevent>
    <button type="button" class="image-gallery-folder-action image-gallery-rename-button" draggable="false"
      :disabled="disabled" :aria-label="korean ? `${label} 폴더 이름 변경` : `Rename ${label} folder`"
      @click.stop="emit('rename')">
      <span class="image-gallery-folder-action-icon i-lucide:pencil" aria-hidden="true" />
    </button>
    <button type="button" class="image-gallery-folder-action image-gallery-folder-delete-button" draggable="false"
      :disabled="disabled" :aria-label="deleteLabel" :title="deleteLabel" @click.stop="emit('delete', $event)">
      <span class="image-gallery-folder-action-icon i-lucide:trash-2" aria-hidden="true" />
    </button>
  </div>
</template>

<style scoped>
.image-gallery-folder-actions { display:flex; flex:none; align-items:center; gap:6px; margin-inline-start:auto; }
.image-gallery-folder-action { display:grid; width:28px; height:28px; place-items:center; margin:0; padding:0;
  border:0; border-radius:6px; background:transparent; opacity:0; pointer-events:none; cursor:pointer; }
.image-gallery-folder-action:focus-visible { opacity:1; pointer-events:auto; outline:2px solid currentColor; }
.image-gallery-folder-action:disabled { cursor:default; }
.image-gallery-folder-action-icon { display:inline-block; width:14px; height:14px; }
.image-gallery-rename-button { color:var(--ant-color-text-secondary); }
.image-gallery-rename-button:hover:not(:disabled), .image-gallery-rename-button:focus-visible {
  color:var(--ant-color-primary-text); background:var(--ant-color-primary-bg-hover); }
.image-gallery-rename-button:focus-visible { outline-color:var(--preference-focus-color); }
.image-gallery-folder-delete-button { color:var(--ant-color-error); }
.image-gallery-folder-delete-button:hover:not(:disabled) {
  background:var(--ant-color-error-bg-hover); color:var(--ant-color-error-text); }
@media (hover:none) {
  .image-gallery-folder-action { opacity:1; pointer-events:auto; }
}
</style>
