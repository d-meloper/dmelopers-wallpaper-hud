<script setup lang="ts" generic="T extends CatalogItem">
import { Button as AButton, Menu as AMenu } from 'ant-design-vue'
import type { CSSProperties } from 'vue'
import { computed, nextTick, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'

import { listenNativeMessages } from '../../../bridge'
import FileDropSurface from '../../../components/file-drop-surface/index.vue'
import PreferenceSections from '../../../components/preference-sections/index.vue'
import { showPreferenceFeedback } from '@/components/preference-feedback'
import type { CatalogGridLabels, CatalogGroup, CatalogItem, CatalogReorder } from './LibraryCatalogGrid.vue'
import LibraryCatalogGrid from './LibraryCatalogGrid.vue'

const props = defineProps<{
  groups: readonly CatalogGroup<T>[]
  connected: boolean
  busy: boolean
  importing: boolean
  importCompletion: number
  recommendationExplore?: { group: string, complete: boolean }
  disabled: boolean
  canSave: boolean
  scrollContainer?: HTMLElement
  saveDisabledReason?: string
  pendingId?: string
  thumbnail: (item: T) => string
  previewKey?: (item: T) => string | undefined
  labels: CatalogGridLabels & {
    title: string
    description: string
    explore: string
    backToPresets: string
    importFile: string
    newPreset: string
    dropping: string
    invalidFiles: string
    loading: string
    exportFile: string
    changeThumbnail: string
    duplicate: string
    rename: string
    delete: string
  }
  reorder: CatalogReorder<T>
}>()

const emit = defineEmits<{
  import: [files: File[]]
  create: []
  apply: [item: T]
  favorite: [item: T]
  menuSelect: [key: string | number, item: T]
  exploreOpen: [open: boolean]
}>()

const AMenuItem = AMenu.Item
const dropSurface = ref<HTMLElement>()
const exploreHeading = ref<HTMLElement>()
const listHeading = ref<HTMLElement>()
const exploreOrigin = shallowRef<{ trigger?: HTMLElement, scrollTop: number, recommendationGroup?: string }>()
const fileInput = ref<HTMLInputElement>()
const dropRegion = ref<CSSProperties>()
const listDisabled = computed(() => props.disabled || props.busy || !!props.reorder.draggedId.value)
const importDisabled = computed(() => !props.connected || listDisabled.value || props.importing)
const pickerDisabled = computed(() => !exploreOrigin.value || importDisabled.value)
let dragDepth = 0
let stopNativeMessages: (() => void) | undefined

async function openExplore(trigger?: HTMLElement, recommendationGroup?: string) {
  if (exploreOrigin.value) return
  const origin = { trigger, scrollTop: props.scrollContainer?.scrollTop ?? 0, recommendationGroup }
  clearDropRegion()
  emit('exploreOpen', true)
  exploreOrigin.value = origin
  await nextTick()
  if (exploreOrigin.value !== origin) return
  props.scrollContainer?.scrollTo({ top: 0 })
  exploreHeading.value?.focus({ preventScroll: true })
}

function openExploreFromButton(event: MouseEvent) {
  if (!listDisabled.value && event.currentTarget instanceof HTMLElement) void openExplore(event.currentTarget)
}

async function backToPresets() {
  const origin = exploreOrigin.value
  if (!origin) return
  exploreOrigin.value = undefined
  clearDropRegion()
  emit('exploreOpen', false)
  await nextTick()
  if (exploreOrigin.value) return
  props.scrollContainer?.scrollTo({ top: origin.scrollTop })
  const target = origin.trigger?.isConnected ? origin.trigger : listHeading.value
  target?.focus({ preventScroll: true })
}

function importFiles(files: File[]) {
  if (importDisabled.value || files.length === 0) return
  const presets = files.filter(file => file.name.toLowerCase().endsWith('.hudpreset'))
  if (files.length !== presets.length) showPreferenceFeedback(props.labels.invalidFiles, 'warning')
  if (presets.length) emit('import', presets)
}

function onFileInput(event: Event) {
  const input = event.currentTarget as HTMLInputElement
  const files = Array.from(input.files ?? [])
  input.value = ''
  if (!pickerDisabled.value) importFiles(files)
}

function hasFiles(event: DragEvent) {
  return event.dataTransfer?.types.includes('Files') === true
}

function updateDropRegion() {
  const bounds = dropSurface.value?.getBoundingClientRect()
  if (!bounds) return
  const scroller = props.scrollContainer?.getBoundingClientRect()
  const top = Math.max(0, bounds.top, scroller?.top ?? 0)
  const left = Math.max(0, bounds.left, scroller?.left ?? 0)
  const bottom = Math.min(window.innerHeight, scroller?.bottom ?? window.innerHeight, bounds.bottom)
  const right = Math.min(window.innerWidth, scroller?.right ?? window.innerWidth, bounds.right)
  if (bottom <= top || right <= left) return
  dropRegion.value = {
    top: `${top}px`,
    left: `${left}px`,
    width: `${right - left}px`,
    height: `${bottom - top}px`,
  }
}

function clearDropRegion() {
  dragDepth = 0
  dropRegion.value = undefined
}

function onDragEnter(event: DragEvent) {
  if (!hasFiles(event)) return
  event.preventDefault()
  if (!importDisabled.value && ++dragDepth === 1) updateDropRegion()
}

function onDragOver(event: DragEvent) {
  if (!hasFiles(event)) return
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = importDisabled.value ? 'none' : 'copy'
  if (!importDisabled.value && !dropRegion.value) updateDropRegion()
}

function onDragLeave() {
  dragDepth = Math.max(0, dragDepth - 1)
  if (!dragDepth) dropRegion.value = undefined
}

function onDrop(event: DragEvent) {
  clearDropRegion()
  if (!hasFiles(event)) return
  event.preventDefault()
  importFiles(Array.from(event.dataTransfer?.files ?? []))
}

function preventUnhandledFileDrop(event: DragEvent) {
  if (!hasFiles(event) || event.defaultPrevented) return
  event.preventDefault()
  if (event.type === 'dragover' && event.dataTransfer) event.dataTransfer.dropEffect = 'none'
  clearDropRegion()
}

watch(importDisabled, (disabled) => {
  if (disabled) clearDropRegion()
})
watch(() => props.importCompletion, backToPresets)
watch(() => props.recommendationExplore, (request) => {
  if (!request) return
  if (!request.complete) void openExplore(undefined, request.group)
  else if (exploreOrigin.value?.recommendationGroup === request.group) void backToPresets()
}, { immediate: true, flush: 'post' })

onMounted(() => {
  window.addEventListener('dragover', preventUnhandledFileDrop)
  window.addEventListener('drop', preventUnhandledFileDrop)
  stopNativeMessages = listenNativeMessages(({ data }) => {
    if (data?.kind === 'appSettingsHidden') clearDropRegion()
  })
})
onBeforeUnmount(() => {
  window.removeEventListener('dragover', preventUnhandledFileDrop)
  window.removeEventListener('drop', preventUnhandledFileDrop)
  stopNativeMessages?.()
  if (exploreOrigin.value) emit('exploreOpen', false)
})
</script>

<template>
  <section ref="dropSurface" :aria-labelledby="exploreOrigin ? 'preset-explore-title' : 'presets-title'" class="preset-catalog"
    @dragenter="onDragEnter" @dragleave="onDragLeave" @dragover="onDragOver" @drop="onDrop">
    <section v-show="!exploreOrigin">
      <header class="library-heading">
        <h1 id="presets-title" ref="listHeading" tabindex="-1" class="preference-page-title">{{ labels.title }}</h1>
        <div class="header-actions">
          <AButton :disabled="listDisabled" @click="openExploreFromButton">
            <template #icon><span aria-hidden="true" class="ui-icon i-lucide:search" /></template>
            {{ labels.explore }}
          </AButton>
          <AButton
            :disabled="listDisabled || !connected || !canSave"
            :title="!canSave ? saveDisabledReason : undefined"
            type="primary"
            @click="emit('create')"
          >
            <template #icon><span aria-hidden="true" class="ui-icon i-lucide:plus" /></template>
            {{ labels.newPreset }}
          </AButton>
        </div>
      </header>
      <p class="library-description">{{ labels.description }}</p>
      <p v-if="!connected" class="preset-loading" role="status">{{ labels.loading }}</p>
      <PreferenceSections v-else>
        <LibraryCatalogGrid
          :groups="groups"
          :disabled="disabled || busy"
          :pending-id="pendingId"
          :thumbnail="thumbnail"
          :preview-key="previewKey"
          :labels="labels"
          :reorder="reorder"
          @apply="item => emit('apply', item)"
          @favorite="item => emit('favorite', item)"
          @menu-select="(key, item) => emit('menuSelect', key, item)"
        >
          <template #menu>
            <AMenuItem key="export">{{ labels.exportFile }}</AMenuItem>
            <AMenuItem key="rename">{{ labels.rename }}</AMenuItem>
            <AMenuItem key="thumbnail">{{ labels.changeThumbnail }}</AMenuItem>
            <AMenuItem key="duplicate">{{ labels.duplicate }}</AMenuItem>
            <AMenuItem key="delete" danger>{{ labels.delete }}</AMenuItem>
          </template>
        </LibraryCatalogGrid>
      </PreferenceSections>
    </section>

    <section v-show="exploreOrigin" class="library-explore-page" aria-labelledby="preset-explore-title">
      <AButton type="text" class="self-start" @click="backToPresets">
        <template #icon><span aria-hidden="true" class="library-explore-back-icon ui-icon i-lucide:arrow-left" /></template>
        {{ labels.backToPresets }}
      </AButton>
      <header class="settings-list-header">
        <h2 id="preset-explore-title" ref="exploreHeading" tabindex="-1" class="preference-section-title m-0">{{ labels.explore }}</h2>
        <input
          ref="fileInput"
          accept=".hudpreset"
          :aria-label="labels.importFile"
          :disabled="pickerDisabled"
          hidden
          multiple
          type="file"
          @change="onFileInput"
        >
        <AButton :disabled="pickerDisabled" :loading="importing" @click="fileInput?.click()">
          <template #icon><span aria-hidden="true" class="preset-import-icon ui-icon i-lucide:folder-open" /></template>
          {{ labels.importFile }}
        </AButton>
      </header>
      <div><slot name="explore" :active="!!exploreOrigin" /></div>
    </section>
    <FileDropSurface v-if="dropRegion" class="preset-file-drop" :style="dropRegion" :title="labels.dropping" role="status" />
  </section>
</template>

<style scoped>
.preset-catalog {
  min-height: 100%;
}

.library-heading .preference-page-title {
  margin: 0;
}

.preset-loading {
  padding-block: 24px;
  text-align: center;
  font-size: 14px;
}

.preset-import-icon { margin-inline-end: 8px; }

.preset-file-drop {
  position: fixed;
  z-index: 10;
  pointer-events: none;
}
</style>
