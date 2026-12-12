<script lang="ts">
import type { Ref } from 'vue'

export interface CatalogItem {
  id: string | number
  name?: string
  favorite?: boolean
}

export interface CatalogGroup<T extends CatalogItem> {
  id: string
  label: string
  entries: readonly T[]
}

export interface CatalogGridLabels {
  apply: string
  empty: string
  favorite: string
  more: string
  moveToEnd: string
  reorder: string
  reorderHint: string
  unfavorite: string
  unnamed: string
  working: string
}

export interface CatalogReorder<T extends CatalogItem> {
  draggedId: Ref<string | undefined>
  dropTarget: Ref<{ id: string, after: boolean } | undefined>
  dropAtGroupEnd: Ref<boolean>
  startPointerDrag: (event: PointerEvent, item: T) => void
  movePointerDrag: (event: PointerEvent) => void
  finishPointerDrag: (event: PointerEvent) => void
  cancelPointerDrag: (event: PointerEvent) => void
  onMoveKeydown: (event: KeyboardEvent, item: T) => void
}
</script>

<script setup lang="ts" generic="T extends CatalogItem">
import { Button as AButton, Dropdown as ADropdown, Menu as AMenu } from 'ant-design-vue'
import type { VNode } from 'vue'
import { computed } from 'vue'
import { usePublicThumbnails } from '../../settings/publicLibrary/usePublicThumbnails'

const props = defineProps<{
  groups: readonly CatalogGroup<T>[]
  disabled: boolean
  pendingId?: string
  thumbnail: (item: T) => string
  previewKey?: (item: T) => string | undefined
  labels: CatalogGridLabels
  reorder: CatalogReorder<T>
}>()

const emit = defineEmits<{
  apply: [item: T]
  favorite: [item: T]
  menuSelect: [key: string | number, item: T]
}>()
defineSlots<{ menu: (context: { item: T }) => VNode[] }>()

const draggedId = computed(() => props.reorder.draggedId.value)
const dropTarget = computed(() => props.reorder.dropTarget.value)
const dropAtGroupEnd = computed(() => props.reorder.dropAtGroupEnd.value)
const isPending = (item: T) => props.pendingId === String(item.id)
const vPublishedPreview = usePublicThumbnails()?.observe ?? {}

function apply(item: T) {
  if (!props.disabled && !draggedId.value) emit('apply', item)
}

function hideUnavailableImage(event: Event) {
  if (event.currentTarget instanceof HTMLImageElement) event.currentTarget.hidden = true
}
</script>

<template>
  <div v-if="!groups.length" class="preview-card-grid preset-grid preset-empty">
    <p>{{ labels.empty }}</p>
  </div>
  <section v-for="group in groups" :key="group.id" :aria-label="group.label">
    <h2 class="preference-section-title library-group-title">{{ group.label }}</h2>
    <ul class="preview-card-grid preset-grid">
      <li
        v-for="item in group.entries"
        :key="item.id"
        v-published-preview="previewKey?.(item)"
        class="preview-card preset-card"
        :class="{
          'preset-card-dragging': draggedId === String(item.id),
          'preset-card-drop-before': dropTarget?.id === String(item.id) && !dropTarget.after,
          'preset-card-drop-after': dropTarget?.id === String(item.id) && dropTarget.after,
        }"
        :data-library-id="item.id"
        :aria-busy="isPending(item)"
        @click="apply(item)"
      >
        <AButton
          :aria-label="`${labels.reorder}: ${item.name || labels.unnamed}`"
          class="preference-icon-action preset-drag-handle"
          :disabled="disabled"
          :title="labels.reorderHint"
          type="text"
          @click.stop
          @keydown.stop="reorder.onMoveKeydown($event, item)"
          @lostpointercapture="reorder.cancelPointerDrag"
          @pointercancel.stop="reorder.cancelPointerDrag"
          @pointerdown.stop="reorder.startPointerDrag($event, item)"
          @pointermove.stop="reorder.movePointerDrag"
          @pointerup.stop="reorder.finishPointerDrag"
        >
          <span aria-hidden="true" class="ui-icon i-lucide:grip-vertical" />
        </AButton>
        <span class="preset-name preset-card-title" :title="item.name || labels.unnamed">{{ item.name || labels.unnamed }}</span>
        <button
          :aria-label="`${labels.apply}: ${item.name || labels.unnamed}`"
          class="preview-card-content preset-select"
          :disabled="disabled"
          type="button"
        >
          <span class="preview-card-thumbnail">
            <img
              v-if="thumbnail(item)"
              :key="thumbnail(item)"
              alt=""
              draggable="false"
              :src="thumbnail(item)"
              @error="hideUnavailableImage"
            >
            <span aria-hidden="true" class="preview-symbol i-lucide:box" />
          </span>
        </button>
        <div class="preview-card-actions preset-actions">
          <AButton
            :aria-label="`${item.favorite ? labels.unfavorite : labels.favorite}: ${item.name || labels.unnamed}`"
            :aria-pressed="!!item.favorite"
            class="preference-icon-action"
            :class="{ 'preset-favorite-active': item.favorite }"
            :disabled="disabled"
            :title="item.favorite ? labels.unfavorite : labels.favorite"
            type="text"
            @click.stop="emit('favorite', item)"
            @keydown.stop
          >
            <span aria-hidden="true" class="ui-icon" :class="item.favorite ? 'i-solar:star-bold' : 'i-lucide:star'" />
          </AButton>
          <ADropdown :disabled="disabled" :trigger="['click']">
            <AButton
              aria-haspopup="menu"
              :aria-label="`${labels.more}: ${item.name || labels.unnamed}`"
              class="preference-icon-action"
              :disabled="disabled"
              :title="labels.more"
              type="text"
              @click.stop
              @keydown.stop
            >
              <span aria-hidden="true" class="ui-icon i-lucide:ellipsis" />
            </AButton>
            <template #overlay>
              <AMenu @click="({ key }) => emit('menuSelect', key, item)">
                <slot name="menu" :item="item" />
              </AMenu>
            </template>
          </ADropdown>
        </div>
        <div v-if="isPending(item)" class="preset-card-loading" role="status" @click.stop @keydown.stop>
          <span aria-hidden="true" class="ui-icon spinner i-lucide:loader-circle" />
          <span>{{ labels.working }}</span>
        </div>
      </li>
    </ul>
    <div
      v-if="draggedId && group.entries.some(item => String(item.id) === draggedId)"
      class="preset-group-end"
      :class="{ 'preset-group-drop-active': dropAtGroupEnd }"
      :data-library-group-end="group.id"
    >
      {{ labels.moveToEnd }}
    </div>
  </section>
</template>

<style scoped>
.library-group-title { margin-block-end: 8px; }
</style>
