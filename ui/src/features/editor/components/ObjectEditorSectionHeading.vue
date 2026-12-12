<script setup lang="ts">
defineProps<{
  headingId?: string,
  label: string,
  panelId: string,
  expanded: boolean,
  collapsible?: boolean,
  toggleDisabled?: boolean,
  actionLabel?: string,
  iconClass?: string,
}>()
const emit = defineEmits<{ toggle: [event: MouseEvent] }>()
</script>

<template>
  <component :is="headingId ? 'h2' : 'div'" :id="headingId" class="object-editor-section-title preference-section-title"
    :class="{ 'object-editor-section-title--with-actions': $slots.actions }" :aria-label="headingId && $slots.actions ? label : undefined"
    @click.self="collapsible && !toggleDisabled && emit('toggle', $event)">
    <button v-if="collapsible" type="button" class="object-editor-section-toggle"
      :aria-expanded="expanded" :aria-controls="panelId" :aria-label="actionLabel" :disabled="toggleDisabled"
      @click="emit('toggle', $event)">
      <span class="object-editor-section-marker" aria-hidden="true" />
      <span v-if="iconClass" class="object-editor-section-icon" :class="iconClass" aria-hidden="true" />
      <span>{{ label }}</span>
    </button>
    <template v-else>
      <span v-if="iconClass" class="object-editor-section-icon" :class="iconClass" aria-hidden="true" />
      <span>{{ label }}</span>
    </template>
    <slot name="actions" />
  </component>
</template>

<style>
.object-editor-section-card {
  --preference-panel-fill:var(--ant-color-bg-container);
}
</style>

<style scoped>
.object-editor-section-title {
  box-sizing:border-box; display:flex; align-items:center; min-width:0;
  min-height:var(--object-editor-section-heading-height, 44px); margin:0; padding:8px 12px;
}
.object-editor-section-toggle { display:flex; align-items:center; gap:8px; width:100%; padding:0; border:0; background:none; color:inherit; font:inherit; text-align:left; cursor:pointer; }
.object-editor-section-title--with-actions { gap:6px; }
.object-editor-section-title--with-actions .object-editor-section-toggle { width:auto; min-width:0; }
.object-editor-section-toggle:focus-visible { outline:2px solid var(--preference-focus-color); outline-offset:2px; }
.object-editor-section-toggle:disabled { cursor:default; }
.object-editor-section-icon { flex:none; width:18px; height:18px; color:var(--ant-color-text-secondary); }
.object-editor-section-title > .object-editor-section-icon { margin-inline-end:8px; }
.object-editor-section-marker {
  /* WebView2 111 needs the marker's inline size when measuring the toggle's intrinsic width. */
  display:grid; flex:none; inline-size:var(--object-editor-section-marker-size, 28px);
  place-items:center; color:var(--ant-color-text-secondary);
}
.object-editor-section-marker::before { content:''; border-block:4px solid transparent; border-left:6px solid currentColor;
  transition:transform var(--preference-hover-duration); }
.object-editor-section-toggle[aria-expanded="true"] .object-editor-section-marker::before { transform:rotate(90deg); }
</style>
