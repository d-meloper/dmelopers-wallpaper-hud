<script setup lang="ts">
import { computed, nextTick, ref, watch } from 'vue'
import ObjectEditorSectionHeading from './ObjectEditorSectionHeading.vue'

const props = defineProps<{
  scrollArea?: HTMLElement,
  sections: readonly { id: string, panelId: string, label: string, expanded: boolean, iconClass?: string }[],
  collapseLabel: string,
  expandLabel: string,
  dropHeading?: string,
  labelOnly?: boolean
}>()
const emit = defineEmits<{
  toggle: [sectionId: string, expanded: boolean], headingDragOver: [sectionId: string, event: DragEvent],
  headingDragLeave: [sectionId: string, event: DragEvent], headingDrop: [sectionId: string, event: DragEvent],
}>()
const activePanelId = ref('')
const barHeading = ref<HTMLElement>()
const barToolbar = ref<HTMLElement>()
const activeSection = computed(() => props.sections.find(section => section.panelId === activePanelId.value))
const panelLayout = computed(() => JSON.stringify(props.sections.map(({ id, panelId }) => [id, panelId])))

watch([() => props.scrollArea, panelLayout, barHeading, barToolbar], ([root, , cover, toolbar], _, onCleanup) => {
  const sections = props.sections
  if (!root || !sections.length) { activePanelId.value = ''; return }
  const headings = sections.flatMap(section => {
    const element = root.ownerDocument.getElementById(`${section.panelId}-heading`)
    return element && root.contains(element) ? [{ section, element }] : []
  })
  let frame: number | undefined
  const update = () => {
    frame = undefined
    let lastCoveredPanel = ''
    if (root.clientHeight && root.scrollTop > 0) {
      const top = root.getBoundingClientRect().top + root.clientTop
      const bottom = top + root.clientHeight
      const row = cover?.firstElementChild
      const toolbarBottom = toolbar?.getBoundingClientRect().bottom
      const coverEndWithoutRow = toolbarBottom ?? (cover && row
        ? cover.getBoundingClientRect().bottom - row.getBoundingClientRect().height : undefined)
      const hiddenCutoff = toolbarBottom === undefined ? top : Math.min(bottom, toolbarBottom)
      // Headings stay mounted in vertical document order, including folded sections.
      let firstVisible = 0
      let end = headings.length
      while (firstVisible < end) {
        const middle = Math.floor((firstVisible + end) / 2)
        if (headings[middle]!.element.getBoundingClientRect().bottom <= hiddenCutoff) firstVisible = middle + 1
        else end = middle
      }
      if (firstVisible > 0) {
        lastCoveredPanel = headings[firstVisible - 1]!.section.panelId
        if (coverEndWithoutRow !== undefined) {
          const latestCoveredTop = Math.max(hiddenCutoff, coverEndWithoutRow)
          for (let index = firstVisible; index < headings.length; index++) {
            const { section, element } = headings[index]!
            const heading = element.getBoundingClientRect()
            if (heading.bottom > bottom || heading.top > latestCoveredTop) break
            if (heading.bottom <= coverEndWithoutRow + heading.height)
              lastCoveredPanel = section.panelId
          }
        }
      }
    }
    // A pinned heading may extend the cutoff after the bar appears. It cannot
    // keep the bar visible after all titles return to the scrollport.
    activePanelId.value = lastCoveredPanel
  }
  const schedule = () => {
    if (frame === undefined) frame = requestAnimationFrame(update)
  }
  const observer = new ResizeObserver(schedule)
  observer.observe(root)
  if (cover) observer.observe(cover)
  if (toolbar) observer.observe(toolbar)
  for (const { element } of headings) observer.observe(element.parentElement ?? element)
  root.addEventListener('scroll', schedule, { passive: true })
  schedule()
  onCleanup(() => {
    root.removeEventListener('scroll', schedule)
    observer.disconnect()
    if (frame !== undefined) cancelAnimationFrame(frame)
  })
}, { immediate: true, flush: 'post' })

function toggleActiveSection(event: MouseEvent) {
  const section = activeSection.value
  if (!section) return
  const root = props.scrollArea
  const scrollTop = root?.scrollTop
  const expanding = !section.expanded
  emit('toggle', section.id, expanding)
  if (event.detail === 0) root?.focus({ preventScroll: true })
  // Keep the newly opened content in view if scroll anchoring follows the next section.
  if (expanding && root && scrollTop !== undefined) void nextTick(() => {
    if (root === props.scrollArea) root.scrollTop = scrollTop
  })
}
</script>

<template>
  <div v-if="activeSection || $slots.toolbar" class="object-editor-section-bar"
    :class="{ 'object-editor-section-bar--with-toolbar': $slots.toolbar }">
    <div v-if="$slots.toolbar" ref="barToolbar" class="object-editor-section-bar-toolbar">
      <slot name="toolbar" />
    </div>
    <div v-if="activeSection" ref="barHeading" class="object-editor-section-bar-heading">
      <div class="object-editor-section-bar-row">
        <ObjectEditorSectionHeading
          :action-label="`${activeSection.expanded ? collapseLabel : expandLabel}: ${activeSection.label}`"
          class="object-editor-section-bar-title object-editor-section-card preference-panel preference-panel--inset"
          :collapsible="!labelOnly"
          :data-drop-target="!activeSection.expanded && activeSection.id === dropHeading"
          :expanded="activeSection.expanded"
          :icon-class="activeSection.iconClass"
          :label="activeSection.label"
          :panel-id="activeSection.panelId"
          @dragleave="emit('headingDragLeave', activeSection.id, $event)"
          @dragover="emit('headingDragOver', activeSection.id, $event)"
          @drop="emit('headingDrop', activeSection.id, $event)"
          @toggle="toggleActiveSection"
        >
          <template v-if="$slots.headingActions" #actions>
            <slot name="headingActions" :id="activeSection.id" :label="activeSection.label" />
          </template>
        </ObjectEditorSectionHeading>
      </div>
    </div>
  </div>
</template>

<style scoped>
.object-editor-section-bar { position:sticky; top:0; z-index:2; height:0; }
.object-editor-section-bar--with-toolbar { height:auto; }
.object-editor-section-bar-toolbar { position:relative; padding-bottom:10px; background:var(--ant-color-bg-layout); }
.object-editor-section-bar-toolbar::before { content:''; position:absolute; pointer-events:none;
  inset:calc(0px - var(--object-editor-section-top-inset, 0px)) 0 100%; background:inherit; }
.object-editor-section-bar-heading {
  position:absolute; inset:calc(0px - var(--object-editor-section-top-inset, 0px)) 0 auto;
  padding-block:var(--object-editor-section-top-inset, 0px) 10px; background:var(--ant-color-bg-layout);
}
.object-editor-section-bar--with-toolbar .object-editor-section-bar-heading { inset:100% 0 auto; padding-top:0; }
.object-editor-section-bar-row { display:flex; align-items:center; gap:8px; }
.object-editor-section-bar-title { flex:1; }
.object-editor-section-bar-title[data-drop-target='true'] {
  outline: 2px solid var(--ant-color-primary);
  outline-offset: -2px;
}
</style>
