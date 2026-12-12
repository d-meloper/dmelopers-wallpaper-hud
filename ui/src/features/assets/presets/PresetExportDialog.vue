<script setup lang="ts">
import { Button as AButton, Checkbox as ACheckbox, Modal as AModal } from 'ant-design-vue'
import { computed } from 'vue'

import type { PresetExportPlan, PresetExportSelection } from './presetExport'

import { messages } from '../../../locale'

const props = defineProps<{
  open: boolean
  targetName: string
  targetAvailable: boolean
  locale: keyof typeof messages
  plan: PresetExportPlan | null
  selection: PresetExportSelection
  stale: boolean
  busy: boolean
  planning: boolean
  exporting: boolean
  error: string
}>()

const emit = defineEmits<{
  close: []
  confirm: []
  refresh: []
  'update:selection': [selection: PresetExportSelection]
}>()

const copy = {
  'ko-KR': {
    title: '‘{name}’ 프리셋 내보내기',
    selectionHelp: '이 프리셋과 함께 내보낼 보관된 객체와 하위 장면을 선택해주세요.',
    excludedSubsceneHelp: '선택하지 않은 하위 장면과 연결된 객체는 자동으로 실행 대상 없음으로 설정됩니다.',
    planning: '내보낼 수 있는 항목을 확인하는 중…',
    stale: '프리셋이 변경됐습니다. 내보낼 항목을 다시 확인하세요.',
    empty: '선택할 객체 보관함 항목이나 하위 장면이 없습니다.',
    all: '전체 선택',
    noneTarget: '아래 객체의 실행 대상이 내보낸 파일에서 ‘없음’으로 바뀝니다.',
    choosePath: '저장 위치 선택',
  },
  'en-US': {
    title: 'Export “{name}”',
    selectionHelp: 'Select the saved objects and subscenes to export with this preset.',
    excludedSubsceneHelp: 'Objects linked to unselected subscenes will automatically have their launch target set to None.',
    planning: 'Checking what can be included…',
    stale: 'This preset changed. Review the export choices again.',
    empty: 'This preset has no object library entries or subscenes to choose from.',
    all: 'Select all',
    noneTarget: 'The following objects will have their launch target set to None in the exported file.',
    choosePath: 'Choose save location',
  },
} as const

const t = computed(() => messages[props.locale])
const labels = computed(() => copy[props.locale])
const title = computed(() => props.targetName ? labels.value.title.replace('{name}', () => props.targetName) : t.value.presetExport)
const ready = computed(() => props.targetAvailable && !props.stale && props.plan)
const error = computed(() => {
  if (!props.open || props.planning || props.exporting) return ''
  if (!props.targetAvailable) return t.value.presetUnavailable
  if (props.stale) return labels.value.stale
  return props.error
})
const groups = computed(() => {
  if (!ready.value) return []
  return [
    { key: 'objectLibraryIds', title: t.value.objectLibraryLabels.title, rows: ready.value.objectLibrary },
    { key: 'detailSceneIds', title: t.value.detailSceneLabels.title, rows: ready.value.detailScenes },
  ].filter(group => group.rows.length > 0) as { key: keyof PresetExportSelection, title: string, rows: { id: string, name: string }[] }[]
})
const excludedLinks = computed(() => {
  const selected = new Set(props.selection.detailSceneIds)
  return ready.value ? ready.value.detailScenes.filter(scene => !selected.has(scene.id) && scene.openers.length > 0) : []
})

function toggle(key: keyof PresetExportSelection, id: string) {
  const selected = new Set(props.selection[key])
  if (selected.has(id)) selected.delete(id)
  else selected.add(id)
  emit('update:selection', { ...props.selection, [key]: [...selected] })
}

function setGroup(key: keyof PresetExportSelection, ids: string[]) {
  emit('update:selection', { ...props.selection, [key]: props.selection[key].length === ids.length ? [] : ids })
}
</script>

<template>
  <AModal
    centered
    class="hud-dialog"
    :closable="!exporting"
    :get-container="false"
    :keyboard="!exporting"
    :mask-closable="false"
    :open="open"
    :title="title"
    @cancel="emit('close')"
  >
    <template #closeIcon>
      <span aria-hidden="true" class="ui-icon i-lucide:x" />
    </template>

    <p v-if="error" class="error-text" role="alert">{{ error }}</p>
    <p v-if="planning" class="dialog-description" role="status">{{ labels.planning }}</p>

    <template v-if="ready">
      <p v-if="groups.length" class="dialog-description">
        {{ labels.selectionHelp }}<br>
        {{ labels.excludedSubsceneHelp }}
      </p>
      <p v-else class="dialog-description">{{ labels.empty }}</p>
      <fieldset v-for="group in groups" :key="group.key" class="export-group">
        <legend class="field-label">{{ group.title }}</legend>
        <ACheckbox
          :checked="selection[group.key].length === group.rows.length"
          :indeterminate="selection[group.key].length > 0 && selection[group.key].length < group.rows.length"
          :disabled="busy"
          @change="setGroup(group.key, group.rows.map(row => row.id))"
        >{{ labels.all }}</ACheckbox>
        <ul class="export-items">
          <li v-for="row in group.rows" :key="row.id">
            <ACheckbox :checked="selection[group.key].includes(row.id)" :disabled="busy" @change="toggle(group.key, row.id)">
              <bdi>{{ row.name || t.unnamed }}</bdi>
            </ACheckbox>
          </li>
        </ul>
      </fieldset>
      <div v-if="excludedLinks.length" class="export-links" role="status">
        <p>{{ labels.noneTarget }}</p>
        <ul>
          <li v-for="scene in excludedLinks" :key="scene.id">
            <strong>{{ scene.name }}</strong>
            <ul>
              <li v-for="(opener, index) in scene.openers" :key="index">{{ opener.name || t.unnamed }}</li>
            </ul>
          </li>
        </ul>
      </div>
    </template>

    <template #footer>
      <div class="preference-dialog-actions">
        <AButton :disabled="exporting" @click="emit('close')">{{ t.cancel }}</AButton>
        <AButton v-if="ready" type="primary" :disabled="busy" :loading="exporting" @click="emit('confirm')">
          {{ labels.choosePath }}
        </AButton>
        <AButton v-else type="primary" :disabled="busy || !targetAvailable" :loading="planning" @click="emit('refresh')">
          {{ t.presetPlanAgain }}
        </AButton>
      </div>
    </template>
  </AModal>
</template>

<style scoped>
.export-group {
  min-inline-size: 0;
  margin: 0 0 16px;
  padding: 0;
  border: 0;
}
.export-items {
  display: grid;
  gap: 6px;
  margin: 8px 0 0;
  padding-inline-start: 16px;
  list-style: none;
}
.export-links {
  padding: 12px;
  border-radius: var(--ant-border-radius, 6px);
  color: var(--ant-color-text);
  background: var(--ant-color-warning-bg);
}
.export-links p {
  margin: 0 0 6px;
}
.export-links ul {
  margin: 0;
  padding-inline-start: 20px;
  list-style: disc;
}
</style>
