<script setup lang="ts">
import { computed, onBeforeUnmount, ref, watch } from 'vue'
import { requestId, send as post } from '../../../bridge'
import { provideSettingsUiHost } from '../../../composables/settingsUiHost'
import type { SettingsScreenColorHost } from '../../../composables/settingsUiHost'
import type { InputCommitResult } from '../../../composables/useInputDraft'
import ColorPicker from '../../../components/color-picker/index.vue'
import { createObjectEditorGestureQueue } from './objectEditorGesture'
import type { EditorGesturePhase } from './objectEditorGesture'

const props = withDefaults(defineProps<{
  id: string, label: string, value: unknown, mixed: boolean, disabled: boolean, ownerKey: string, korean?: boolean
  preview?: boolean,
  submit: (value: string, interactionId: string, phase?: EditorGesturePhase) => Promise<InputCommitResult>,
}>(), { preview: true })
const draft = ref<string>()
const resetCount = ref(0)
const displayed = computed(() => draft.value ?? (typeof props.value === 'string' ? props.value : '#000000'))
const webview = window.chrome?.webview
let interaction: string | undefined
let popupOpen = false
let revision = 0
let screenRequest: { id: string, cancel: () => void } | undefined
let canceledScreenRequest: string | undefined
const queue = createObjectEditorGestureQueue<string>(async ({ value, interactionId, phase, owner }) =>
  owner === props.ownerKey ? props.submit(value, interactionId, phase) : {})

function submit(value: string, phase: EditorGesturePhase) {
  return queue.send({ value, interactionId: interaction ??= requestId(), phase, owner: props.ownerKey })
}
function editColor(value: string) {
  if (props.disabled || value === draft.value) return
  if (!props.preview) return props.submit(value, interaction ??= requestId())
  draft.value = value
  if (!popupOpen) {
    interaction = requestId()
    commitDraft()
    return
  }
  ++revision
  void submit(value, 'preview')
}
function commitDraft() {
  if (draft.value === undefined || !interaction) return
  const finished = ++revision
  const sent = submit(draft.value, 'commit')
  interaction = undefined
  void sent.then(() => {
    if (finished === revision) draft.value = undefined
  })
}
async function setPopupOpen(open: boolean) {
  popupOpen = open
  if (open) return
  if (props.preview) commitDraft()
  else interaction = undefined
}
const screenColor: SettingsScreenColorHost | undefined = webview && {
  pick: id => new Promise((resolve, reject) => {
    // The source registers a pick before awaiting the serialized popup close.
    if (canceledScreenRequest === id) {
      canceledScreenRequest = undefined
      resolve(null)
      return
    }
    const finish = () => {
      webview.removeEventListener('message', receive)
      screenRequest = undefined
    }
    const receive = (event: MessageEvent) => {
      const reply = event.data
      if (reply?.kind !== 'objectEditorScreenColor' || reply.requestId !== id) return
      finish()
      if (reply.status === 'selected') resolve(reply.color)
      else if (reply.status === 'canceled') resolve(null)
      else reject(new Error('Screen color was unavailable'))
    }
    screenRequest = { id, cancel: () => { finish(); resolve(null) } }
    webview.addEventListener('message', receive)
    try { post({ action: 'ui.screenColorPick', requestId: id }) }
    catch (error) { finish(); reject(error) }
  }),
  cancel: async id => {
    if (screenRequest?.id !== id) {
      canceledScreenRequest = id
      return
    }
    screenRequest.cancel()
    post({ action: 'ui.screenColorCancel', requestId: id })
  },
}
provideSettingsUiHost({
  ownerKey: () => `${props.ownerKey}/${resetCount.value}`,
  popupOpen: setPopupOpen,
  get screenColor() { return props.preview ? screenColor : undefined },
})
function flush() {
  if (props.preview) commitDraft()
  else cancel()
  return queue.takeError()
}
function cancel() {
  ++revision
  ++resetCount.value
  popupOpen = false
  interaction = undefined
  queue.discard()
  draft.value = undefined
}
watch(() => props.ownerKey, cancel)
onBeforeUnmount(cancel)
defineExpose({ flush, cancel })
</script>

<template>
  <ColorPicker :id="id" :label="label" :value="displayed" :disabled="disabled"
    :mixed="mixed && draft === undefined" :korean="korean" @update:value="editColor" />
</template>
