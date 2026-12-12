<script setup lang="ts">
import { Button as AButton, Input as AInput, Modal as AModal, Spin as ASpin } from 'ant-design-vue'
import { computed, onBeforeUnmount, ref, shallowReactive, shallowRef, watch } from 'vue'
import type { ObjectDirective } from 'vue'
import { listenNativeMessages } from '../../../bridge'

type AppEntry = { id: string, name: string, searchName: string }
const props = defineProps<{
  pickerId?: string, korean: boolean,
  sendCommand: (action: 'objectEditor.appPickerOpen' | 'objectEditor.appPickerIcons', entryIds?: string[]) => void,
  select: (entryId: string) => Promise<{ applied?: boolean, error?: string, restoreValue?: true }>,
}>()
const emit = defineEmits<{ close: [], afterClose: [] }>()

const catalog = shallowRef<readonly AppEntry[]>([])
const query = ref('')
const loading = ref(false)
const catalogFailed = ref(false)
const pendingEntryId = ref<string>()
const selectionError = ref('')
const search = ref<{ focus: () => void }>()
const list = ref<HTMLElement>()
const iconSources = shallowReactive(new Map<string, string>())
const visible = new Set<string>()
const observedRows = new Map<Element, string>()
const iconBatchSize = 16
const iconCacheSize = 128
const pngPrefix = 'data:image/png;base64,'
const maxIconSourceLength = pngPrefix.length + 4 * Math.ceil(64 * 1024 / 3)
let observation: IntersectionObserver | undefined
let catalogDeadline: ReturnType<typeof setTimeout> | undefined
let iconBatch: { ids: string[], deadline: ReturnType<typeof setTimeout> } | undefined

const tr = (ko: string, en: string) => props.korean ? ko : en
const filtered = computed(() => {
  const term = query.value.trim().toLocaleLowerCase()
  return term ? catalog.value.filter(app => app.searchName.includes(term)) : catalog.value
})

function finishCatalog(failed: boolean, entries: readonly AppEntry[] = []) {
  clearTimeout(catalogDeadline)
  catalogDeadline = undefined
  catalog.value = entries
  loading.value = false
  catalogFailed.value = failed
}
function loadCatalog() {
  if (!props.pickerId || loading.value) return
  const picker = props.pickerId
  loading.value = true
  catalogFailed.value = false
  catalogDeadline = setTimeout(() => {
    if (props.pickerId === picker) finishCatalog(true)
  }, 15000)
  try { props.sendCommand('objectEditor.appPickerOpen') }
  catch { finishCatalog(true) }
}
function finishIcons(sources: ReadonlyMap<string, string>) {
  const batch = iconBatch
  if (!batch) return
  clearTimeout(batch.deadline)
  iconBatch = undefined
  for (const id of batch.ids) iconSources.set(id, sources.get(id) ?? '')
  for (const id of iconSources.keys()) {
    if (iconSources.size <= iconCacheSize) break
    if (!visible.has(id)) iconSources.delete(id)
  }
  requestIcons()
}
function requestIcons() {
  if (!props.pickerId || iconBatch || pendingEntryId.value) return
  const ids = [...visible].filter(id => !iconSources.has(id)).slice(0, iconBatchSize)
  if (!ids.length) return
  iconBatch = { ids, deadline: setTimeout(() => finishIcons(new Map()), 6000) }
  try { props.sendCommand('objectEditor.appPickerIcons', ids) }
  catch { finishIcons(new Map()) }
}
const vObserveApp: ObjectDirective<HTMLElement, string> = {
  mounted(element, { value }) {
    observedRows.set(element, value)
    if (!list.value || typeof IntersectionObserver === 'undefined') return
    observation ??= new IntersectionObserver(entries => {
      for (const entry of entries) {
        const id = observedRows.get(entry.target)
        if (!id) continue
        if (entry.isIntersecting) visible.add(id)
        else visible.delete(id)
      }
      requestIcons()
    }, { root: list.value, rootMargin: '48px 0px' })
    observation.observe(element)
  },
  unmounted(element, { value }) {
    observation?.unobserve(element)
    observedRows.delete(element)
    visible.delete(value)
  },
}
function receive(event: MessageEvent) {
  const data = event.data
  if (!props.pickerId || data?.pickerId !== props.pickerId) return
  if (data.kind === 'objectEditorAppPickerCatalog') {
    const entries: AppEntry[] = []
    const seen = new Set<string>()
    if (data.status !== 'ok' || !Array.isArray(data.entries)) { finishCatalog(true); return }
    for (const app of data.entries) {
      if (typeof app?.id !== 'string' || !app.id || typeof app.name !== 'string' || !app.name || seen.has(app.id)) continue
      entries.push({ id: app.id, name: app.name, searchName: app.name.toLocaleLowerCase() })
      seen.add(app.id)
    }
    finishCatalog(false, entries)
  } else if (data.kind === 'objectEditorAppPickerIcons' && iconBatch && Array.isArray(data.icons)) {
    const sources = new Map<string, string>()
    for (const icon of data.icons) {
      if (iconBatch.ids.includes(icon?.id) && typeof icon.source === 'string' && icon.source.length <= maxIconSourceLength)
        sources.set(icon.id, icon.source.startsWith(pngPrefix) ? icon.source : '')
    }
    if (iconBatch.ids.every(id => sources.has(id))) finishIcons(sources)
  }
}
const stop = listenNativeMessages(receive)

async function choose(entryId: string) {
  const picker = props.pickerId
  if (!picker || pendingEntryId.value) return
  pendingEntryId.value = entryId
  selectionError.value = ''
  const failure = tr('실행할 앱을 지정하지 못했습니다. 다시 시도하세요.', 'Could not set the launch app. Try again.')
  try {
    const result = await props.select(entryId)
    if (props.pickerId === picker) selectionError.value = result.error || (result.restoreValue ? failure : '')
  } catch {
    if (props.pickerId === picker) selectionError.value = failure
  } finally {
    if (props.pickerId === picker) {
      pendingEntryId.value = undefined
      requestIcons()
    }
  }
}
function reset() {
  finishCatalog(false)
  clearTimeout(iconBatch?.deadline)
  iconBatch = undefined
  observation?.disconnect()
  observation = undefined
  observedRows.clear()
  visible.clear()
  iconSources.clear()
  query.value = ''
  pendingEntryId.value = undefined
  selectionError.value = ''
}
watch(() => props.pickerId, picker => {
  reset()
  if (picker) loadCatalog()
}, { immediate: true })
watch([() => props.pickerId, search], ([picker, field]) => { if (picker) field?.focus() }, { flush: 'post' })
watch(query, () => { if (list.value) list.value.scrollTop = 0 })
onBeforeUnmount(() => { stop?.(); reset() })
</script>

<template>
  <AModal centered class="hud-dialog" :open="!!pickerId" :title="tr('실행할 앱 선택', 'Choose an app to launch')"
    :get-container="false" :footer="null" :mask-closable="false" :closable="!pendingEntryId" :keyboard="!pendingEntryId"
    :wrap-props="{ 'aria-modal': 'true' }"
    :destroy-on-close="true" :focus-trigger-after-close="false" :after-close="() => emit('afterClose')"
    @cancel="!pendingEntryId && emit('close')">
    <div class="app-picker">
      <AInput ref="search" v-model:value="query" type="search" allow-clear autocomplete="off"
        :disabled="!!pendingEntryId" :aria-label="tr('앱 검색', 'Search apps')" :placeholder="tr('앱 검색', 'Search apps')" />
      <div class="app-picker-results">
        <div v-if="selectionError" class="preference-status-line app-picker-feedback app-picker-error" role="alert">
          {{ selectionError }}
        </div>
        <div v-if="loading" class="preference-status-line app-picker-feedback" role="status">
          <ASpin size="small" /> {{ tr('설치된 앱을 불러오는 중…', 'Loading installed apps…') }}
        </div>
        <div v-else-if="catalogFailed" class="preference-status-line app-picker-feedback" role="status">
          {{ tr('설치된 앱을 불러오지 못했습니다.', 'Could not load installed apps.') }}
          <AButton type="link" size="small" :disabled="!!pendingEntryId" @click="loadCatalog">
            {{ tr('다시 시도', 'Retry') }}
          </AButton>
        </div>
        <p v-else-if="!filtered.length" class="preference-status-line app-picker-feedback" role="status">
          {{ catalog.length ? tr('검색 결과가 없습니다.', 'No matching apps.') : tr('표시할 설치 앱이 없습니다.', 'No installed apps to show.') }}
        </p>
        <ul v-show="filtered.length" ref="list" class="app-picker-list" :aria-label="tr('설치된 앱', 'Installed apps')">
          <li v-for="app in filtered" :key="app.id" v-observe-app="app.id">
            <AButton type="text" class="app-picker-row" :title="app.name" :loading="pendingEntryId === app.id"
              :disabled="!!pendingEntryId && pendingEntryId !== app.id"
              @click="choose(app.id)">
              <img v-if="iconSources.get(app.id)" :src="iconSources.get(app.id)" alt="" class="app-picker-icon"
                decoding="async" @error="iconSources.set(app.id, '')" />
              <span v-else class="app-picker-icon i-lucide:app-window" aria-hidden="true" />
              <span class="app-picker-name">{{ app.name }}</span>
            </AButton>
          </li>
        </ul>
      </div>
      <div class="preference-dialog-actions">
        <AButton :disabled="!!pendingEntryId" @click="emit('close')">{{ tr('취소', 'Cancel') }}</AButton>
      </div>
    </div>
  </AModal>
</template>

<style scoped>
.app-picker { display:grid; gap:12px; min-inline-size:0; }
.app-picker-results {
  display:flex; flex-direction:column; gap:var(--preference-action-gap, 8px);
  block-size:min(34vh, 300px); min-inline-size:0;
}
.app-picker-list {
  display:grid; flex:1; align-content:start; gap:2px; min-block-size:0; min-inline-size:0; margin:0; padding:0;
  overflow:auto; overscroll-behavior:contain; list-style:none;
}
.app-picker-list li { min-inline-size:0; }
.app-picker-row {
  display:flex; align-items:center; gap:10px; inline-size:100%; min-inline-size:0; block-size:36px;
  padding-inline:8px; text-align:start;
}
.app-picker-row:focus-visible { outline:2px solid var(--ant-color-primary); outline-offset:-2px; }
.app-picker-icon { flex:none; inline-size:20px; block-size:20px; object-fit:contain; color:var(--ant-color-text-secondary); }
.app-picker-name { min-inline-size:0; overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }
.app-picker-feedback { min-block-size:20px; margin:0; color:var(--ant-color-text-secondary); }
.app-picker-error { color:var(--ant-color-error); }
</style>
