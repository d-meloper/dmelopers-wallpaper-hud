<script setup lang="ts">
const props = defineProps<{
  name: string
  previewSource?: string
  actionLabel?: string
  actionIcon?: string
  actionDisabled?: boolean
  actionDescription?: string
  actionExpanded?: boolean
  status?: string
}>()

const emit = defineEmits<{
  activate: [event: MouseEvent]
  pointerdown: [event: PointerEvent]
  pointercancel: []
}>()

function activate(event: MouseEvent) {
  if (!props.actionDisabled) emit('activate', event)
}
</script>

<template>
  <li class="preview-card scene-preview-card" :class="{ 'scene-preview-card-with-actions': $slots.actions }">
    <div class="preview-card-content scene-preview-card-content">
      <span class="scene-preview-card-heading" :title="name">
        <span class="scene-preview-card-label">
          <span class="preset-name scene-preview-card-name">{{ name }}</span>
          <span v-if="status" class="scene-preview-card-status">{{ ` ${status}` }}</span>
        </span>
        <slot name="description" />
      </span>
      <div class="scene-preview-card-preview">
        <slot name="preview">
          <span class="preview-card-thumbnail" aria-hidden="true">
            <img v-if="previewSource" :src="previewSource" alt="">
            <span v-else class="preview-symbol i-lucide:box" />
          </span>
        </slot>
        <button v-if="actionLabel" class="preview-action-target scene-preview-card-button" type="button"
          :aria-label="`${actionLabel} · ${name}`" :aria-describedby="actionDescription"
          :aria-disabled="actionDisabled || undefined" :aria-expanded="actionExpanded"
          :tabindex="actionDisabled ? -1 : undefined"
          @pointerdown="!actionDisabled && emit('pointerdown', $event)"
          @pointercancel="emit('pointercancel')" @click="activate">
          <span class="preview-action-hint" aria-hidden="true">
            <span v-if="actionIcon" class="preview-action-hint-icon" :class="actionIcon" />
            <span>{{ actionLabel }}</span>
          </span>
        </button>
      </div>
      <slot name="feedback" />
    </div>
    <div v-if="$slots.actions" class="preview-card-actions scene-preview-card-actions">
      <slot name="actions" />
    </div>
  </li>
</template>

<style scoped>
.scene-preview-card {
  grid-template-columns: minmax(0, 1fr);
  grid-template-rows: 1fr;
  align-items: stretch;
}

.scene-preview-card:focus-within { border-color: var(--ant-color-primary); }

.scene-preview-card-content { justify-content: space-between; }
.scene-preview-card-preview { position: relative; }

.scene-preview-card-button {
  position: absolute;
  inset: 0;
  padding: 0;
  border: 0;
  border-radius: 8px;
  background: transparent;
  font: inherit;
}

.scene-preview-card-button[aria-expanded='true'] { box-shadow: inset 0 0 0 1px var(--ant-color-primary); }

.scene-preview-card-heading {
  display: flex;
  flex-direction: column;
  justify-content: center;
  gap: 4px;
  min-block-size: var(--preview-card-toolbar-size);
}

.scene-preview-card-with-actions .scene-preview-card-heading {
  padding-inline-end: calc(var(--preview-card-toolbar-size) + 6px);
}

.scene-preview-card-label {
  display: flex;
  flex-wrap: wrap;
  align-items: baseline;
  column-gap: .25em;
}

.scene-preview-card-name {
  flex: 0 1 auto;
  max-inline-size: 100%;
}

.scene-preview-card-status {
  max-inline-size: 100%;
  overflow-wrap: anywhere;
  color: var(--ant-color-primary-text);
  font-size: 14px;
  line-height: 20px;
  font-weight: 500;
}

.scene-preview-card-actions {
  position: absolute;
  z-index: 1;
  inset-block-start: var(--preview-card-padding);
  inset-inline-end: var(--preview-card-padding);
}
</style>
