<script setup lang="ts">
import { Button as AButton, Select as ASelect } from 'ant-design-vue'
import { computed, nextTick, onBeforeUnmount, ref, watch } from 'vue'
import type { JsonObject } from '../../../bridge'
import type { InputCommitResult } from '../../../composables/useInputDraft'
import { useInputDraft } from '../../../composables/useInputDraft'

const props = defineProps<{
  value: JsonObject | null, mixed?: boolean, disabled?: boolean, label: string,
  ownerKey: string, korean: boolean, portableLaunchOnly?: boolean, detailSceneNames?: readonly string[],
  submit: (value: JsonObject | null) => Promise<InputCommitResult>,
  pick: (type: string, restoreFocus?: () => void) => Promise<InputCommitResult>,
}>()
const pathInput = ref<HTMLInputElement>()
const launchTypeSelect = ref<{ focus: () => void }>()
const tr = (ko: string, en: string) => props.korean ? ko : en
const none = 'none'
const committedType = (): string | undefined => props.mixed ? undefined : props.value?.type ?? none
const selectedType = ref(committedType())
const externalChoices = computed(() => {
  const choices = [
    { value: 'application', label: tr('앱', 'App') }, { value: 'file', label: tr('파일', 'File') },
    { value: 'folder', label: tr('폴더', 'Folder') }, { value: 'url', label: tr('웹 링크', 'Web link') },
  ]
  return props.portableLaunchOnly
    ? choices.filter(choice => !props.mixed && choice.value === props.value?.type).map(choice => ({ ...choice, disabled: true }))
    : choices
})
const detailSceneChoices = computed(() => (props.detailSceneNames ?? []).map(name => ({ value: name, label: name })))
const canChooseDetailScene = computed(() => detailSceneChoices.value.length > 0)
const choices = computed(() => [
  { value: none, label: tr('없음', 'None') },
  ...externalChoices.value,
  ...(canChooseDetailScene.value || props.value?.type === 'detailScene' ? [{ value: 'detailScene',
    label: tr('하위 장면 열기', 'Open subscene'), disabled: !canChooseDetailScene.value }] : []),
])
const detailScene = computed<string | undefined>(() => !props.mixed && props.value?.type === 'detailScene' ? props.value.name : undefined)
const noDetailScene: string[] = []
const selectedDetailScene = computed(() => detailSceneChoices.value.some(choice => choice.value === detailScene.value)
  ? detailScene.value : noDetailScene)
const selectedChoice = computed(() => choices.value.some(choice => choice.value === selectedType.value) ? selectedType.value : undefined)
const actionError = ref('')
const pendingAction = ref(false)
let disposed = false
let revision = 0
let typeDraft = false
let latest: Promise<InputCommitResult> = Promise.resolve({})
const editablePath = computed(() => ['file', 'folder', 'url'].includes(selectedChoice.value || ''))
function restorePath(): InputCommitResult {
  if (typeDraft) {
    typeDraft = false
    selectedType.value = committedType()
  }
  return { restoreValue: true }
}
const pathDraft = useInputDraft({
  value: () => props.value?.type === selectedType.value && editablePath.value ? String(props.value?.path || '') : '',
  ownerKey: () => `${props.ownerKey}:${selectedType.value}`,
  disabled: () => !!props.disabled || !!props.portableLaunchOnly || pendingAction.value || disposed,
  commit(candidate) {
    if (!editablePath.value) return
    const path = candidate.trim()
    if (selectedType.value === 'url') {
      // The bridge sends the typed string. URL() may repair a missing authority or encode invalid whitespace.
      if (!/^https?:\/\/[^/?#:]/i.test(path)) return restorePath()
      for (const character of path)
        if (character <= ' ' || character === '\u007f') return restorePath()
      try { if (!new URL(path).hostname) return restorePath() } catch { return restorePath() }
    } else if (!/^(?:[A-Za-z]:[\\/]|\\\\[^\\]+\\[^\\]+)/.test(path)) {
      return restorePath()
    }
    latest = props.submit({ type: selectedType.value, path }).then(result => result.error ? result : { ...result, value: path })
    return latest
  },
})
watch(() => props.ownerKey, () => {
  ++revision
  typeDraft = false
  actionError.value = ''
  pendingAction.value = false
  selectedType.value = committedType()
})
watch([() => props.value, () => props.mixed], () => {
  const type = committedType()
  if (type === selectedType.value) typeDraft = false
  if (!typeDraft && (!editablePath.value || (!pathDraft.dirty.value && !pathDraft.focused.value))) selectedType.value = type
}, { deep: true })
function choose(type: unknown) {
  const chosen = choices.value.find(choice => choice.value === type && !('disabled' in choice && choice.disabled))?.value
  if (props.disabled || pendingAction.value || !chosen) return
  actionError.value = ''
  if (chosen === none) return clearTarget()
  selectedType.value = chosen
  typeDraft = chosen !== committedType()
  if (['file', 'folder', 'application'].includes(chosen)) void pickSelected(chosen)
}
function clearTarget() {
  pathDraft.cancel()
  typeDraft = false
  selectedType.value = committedType()
  if (selectedType.value === none) return
  return submitTarget(null, tr('실행 대상을 해제하지 못했습니다.', 'Could not clear the launch target.'))
}
function chooseDetailScene(name: unknown) {
  if (props.disabled || pendingAction.value || !canChooseDetailScene.value || selectedChoice.value !== 'detailScene') return
  if (name === undefined && detailScene.value !== undefined) return clearTarget()
  const selected = detailSceneChoices.value.find(choice => choice.value === name)
  if (selected) return submitTarget({ type: 'detailScene', name: selected.value },
    tr('하위 장면을 지정하지 못했습니다.', 'Could not assign the subscene.'))
}
async function submitTarget(value: JsonObject | null, fallback: string) {
  const started = ++revision
  actionError.value = ''
  pendingAction.value = true
  try {
    latest = props.submit(value).catch(() => ({ error: fallback }))
    const result = await latest
    if (started === revision) actionError.value = result.error ?? ''
  } catch {
    if (started === revision) actionError.value = fallback
  } finally {
    // A cleared target has no path input, so its selection is independent of the old draft's focus.
    if (value === null) await nextTick()
    if (started === revision && value === null) selectedType.value = committedType()
    if (started === revision) pendingAction.value = false
  }
}
async function pickSelected(type: string, trigger?: HTMLElement) {
  if (props.portableLaunchOnly) return
  const started = ++revision
  const owner = props.ownerKey
  function restoreFocus() {
    if (disposed || started !== revision || owner !== props.ownerKey) return
    if (trigger?.isConnected) trigger.focus({ preventScroll: true })
    else launchTypeSelect.value?.focus()
  }
  try { await props.pick(type, restoreFocus) } catch { /* The parent displays command errors. */ }
  await nextTick()
  if (disposed || started !== revision || owner !== props.ownerKey || selectedType.value !== type) return
  if (props.mixed || props.value?.type !== type) {
    typeDraft = false
    selectedType.value = committedType()
  }
}
function pickFromButton(event: MouseEvent) {
  const trigger = event.currentTarget
  if (selectedType.value) void pickSelected(selectedType.value, trigger instanceof HTMLElement ? trigger : undefined)
}
async function flush(_releasePointer=false, reason?: 'close') {
  const started = revision
  if (pendingAction.value) await latest
  if (disposed || started !== revision) return ''
  if (actionError.value) {
    const error = actionError.value
    actionError.value = ''
    return error
  }
  if (!editablePath.value) return ''
  const type = selectedType.value
  pathInput.value?.blur()
  const composition = pathDraft.waitForComposition()
  if (composition) await composition
  if (disposed || started !== revision || type !== selectedType.value) return ''
  pathDraft.commit()
  await latest
  await Promise.resolve()
  const error = pathDraft.error.value
  if (error && reason !== 'close') pathDraft.cancel()
  return error
}
function cancel() {
  ++revision
  typeDraft = false
  actionError.value = ''
  pendingAction.value = false
  pathDraft.cancel()
  selectedType.value = committedType()
}
defineExpose({ flush, cancel })
onBeforeUnmount(() => { disposed = true; ++revision })
</script>

<template>
  <div class="launch-target-input">
    <ASelect ref="launchTypeSelect" :value="selectedChoice" :disabled="disabled || pendingAction" :options="choices"
      :placeholder="mixed ? tr('여러 값', 'Multiple values') : tr('실행 대상 지정됨', 'Launch target assigned')" :aria-label="label"
      :aria-invalid="!!actionError"
      class="launch-type-select preference-select-wrap" @change="choose" />
    <template v-if="editablePath">
      <input ref="pathInput" v-bind="pathDraft.inputProps" class="object-editor-input preference-native-input locale-ltr-input"
        :type="selectedType === 'url' ? 'url' : 'text'"
        :value="pathDraft.draft.value" :disabled="disabled || portableLaunchOnly || pendingAction" :aria-label="selectedType === 'url' ? tr('웹 주소', 'Web address') : tr('실행 경로', 'Launch path')"
        :aria-invalid="!!pathDraft.error.value" :placeholder="mixed ? tr('여러 값', 'Multiple values') : selectedType === 'url' ? 'https://' : ''" />
    </template>
    <template v-if="selectedChoice === 'detailScene'">
      <ASelect :value="selectedDetailScene" :disabled="disabled || pendingAction || !canChooseDetailScene" :options="detailSceneChoices"
        :allow-clear="detailScene !== undefined" :placeholder="tr('하위 장면 선택', 'Choose a subscene')"
        :aria-label="tr('하위 장면 이름', 'Subscene name')" :aria-invalid="!!actionError"
        class="launch-type-select preference-select-wrap" @change="chooseDetailScene" />
    </template>
    <template v-else-if="selectedChoice && selectedChoice !== none && selectedChoice !== 'url'">
      <p v-if="selectedType === 'application'" class="launch-target-value">{{ mixed ? tr('여러 값', 'Multiple values') : value?.type === selectedType ? value.path : tr('대상을 선택하세요.', 'Choose a target.') }}</p>
      <AButton v-if="!portableLaunchOnly" :disabled="disabled || pendingAction" @click="pickFromButton">{{ tr('대상 선택…', 'Choose target…') }}</AButton>
    </template>
  </div>
</template>

<style scoped>
.launch-target-input { display:flex; flex-direction:column; align-items:flex-start; gap:8px; width:100%; min-width:0; }
.launch-type-select { width:100%; }
.launch-target-value { margin:0; max-width:100%; color:var(--ant-color-text-secondary); overflow-wrap:anywhere; font-size:12px; }
</style>
