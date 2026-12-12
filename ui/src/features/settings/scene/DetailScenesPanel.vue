<script setup lang="ts">
import { Button as AButton, Dropdown as ADropdown, Input as AInput, Menu as AMenu, Modal as AModal } from 'ant-design-vue'
import { computed, onBeforeUnmount, ref, watch } from 'vue'

import type { DetailSceneCommand, DetailSceneContext, DetailSceneRow, DetailScenesView } from './detailScenes'
import type { messages } from '../../../locale'
import ProList from '../../../components/pro-list/index.vue'
import { showPreferenceFeedback } from '@/components/preference-feedback'
import { sameDetailSceneContext } from './detailScenes'
import ScenePreviewCard from './ScenePreviewCard.vue'
import { useDetailScenePreviews } from './useDetailScenePreviews'

type Dialog = { action: 'detailScene.create', context: DetailSceneContext }
  | { action: 'detailScene.rename' | 'detailScene.delete', context: DetailSceneContext, item: DetailSceneRow }
type SwitchAction = 'detailScene.open' | 'detailScene.close' | 'detailScene.edit'
type DirectAction = SwitchAction | 'detailScene.setOpenEffect'
type ActionPress = { action: DirectAction, context: DetailSceneContext, id: DetailSceneRow['id'], button: EventTarget }

const AMenuItem = AMenu.Item
const props = defineProps<{
  view?: DetailScenesView
  labels: (typeof messages)[keyof typeof messages]['detailSceneLabels']
  locale: string
  actionsTarget: HTMLElement | null
  active: boolean
  loading?: boolean
  disabled?: boolean
  submit: (command: DetailSceneCommand) => Promise<{ error?: string }>
}>()
const emit = defineEmits<{ modal: [open: boolean] }>()
const addButton = ref<{ $el?: HTMLElement }>()
const nameInput = ref<{ focus: () => void, select: () => void }>()
const dialog = ref<Dialog>()
const name = ref('')
const composingName = ref(false)
const pending = ref<{ target?: DetailSceneRow['id'] }>()
const submitting = computed(() => !!pending.value)
const number = computed(() => new Intl.NumberFormat(props.locale))
const { observe: vPreview, rejectImage } = useDetailScenePreviews(() => props.view, () => props.active)
let focusAfterClose: HTMLElement | undefined
let actionPress: ActionPress | undefined
let disposed = false

const blocked = computed(() => !!props.disabled || submitting.value || !props.view?.context)
const canChange = computed(() => !blocked.value && props.view?.canChange === true)
const canSwitch = computed(() => !blocked.value && props.view?.canSwitch === true)
const deleteTarget = computed(() => dialog.value?.action === 'detailScene.delete' ? dialog.value.item : undefined)
const stale = computed(() => !!dialog.value && !sameDetailSceneContext(props.view?.context, dialog.value.context))
const unchangedName = computed(() => dialog.value?.action === 'detailScene.rename' && name.value === dialog.value.item.name)
const dialogDisabled = computed(() => !canChange.value || stale.value || (!deleteTarget.value && (!name.value.trim() || unchangedName.value)))
const dialogTitle = computed(() => deleteTarget.value ? props.labels.deleteTitle
  : dialog.value?.action === 'detailScene.rename' ? props.labels.rename : props.labels.add)

function beginDialog(current: Dialog, trigger?: EventTarget | null) {
  if (!canChange.value || dialog.value) return
  focusAfterClose = trigger instanceof HTMLElement ? trigger : undefined
  name.value = current.action === 'detailScene.rename' ? current.item.name : ''
  composingName.value = false
  dialog.value = current
  emit('modal', true)
}

function addScene(event: Event) {
  const context = props.view?.context
  if (context) beginDialog({ action: 'detailScene.create', context }, event.currentTarget)
}

function manageScene(action: 'detailScene.rename' | 'detailScene.delete', item: DetailSceneRow,
  trigger: EventTarget | null = document.getElementById(`detail-scene-more-${item.id}`)) {
  const context = props.view?.context
  if (context) beginDialog({ action, context, item }, trigger)
}

function closeDialog() {
  if (!dialog.value || submitting.value) return
  dialog.value = undefined
  emit('modal', false)
}

function restoreFocus() {
  if (dialog.value) return
  const target = focusAfterClose?.isConnected ? focusAfterClose : addButton.value?.$el
  target?.focus()
  focusAfterClose = undefined
}

async function sendCommand(command: DetailSceneCommand, target?: DetailSceneRow['id']) {
  if (pending.value) return false
  pending.value = { target }
  let failure = ''
  try {
    const result = await props.submit(command)
    failure = result.error ?? ''
  } catch {
    failure = props.labels.failed
  } finally {
    pending.value = undefined
  }
  if (disposed) return false
  if (failure) showPreferenceFeedback(failure, 'error')
  return !failure
}

async function toggleOpenEffect(item: DetailSceneRow, event: MouseEvent | KeyboardEvent) {
  const context = consumeAction('detailScene.setOpenEffect', item, event)
  if (!context) return
  const current = props.view?.items.find(row => row.id === item.id)
  if (!current || current.openEffectEnabled !== item.openEffectEnabled) return
  await sendCommand({ ...context, action: 'detailScene.setOpenEffect', id: item.id, enabled: !item.openEffectEnabled }, item.id)
}

async function confirmDialog() {
  const current = dialog.value
  if (!current || dialogDisabled.value) return
  const { action, context } = current
  let command: DetailSceneCommand
  switch (action) {
    case 'detailScene.create': command = { ...context, action, name: name.value }; break
    case 'detailScene.rename': command = { ...context, action, id: current.item.id, name: name.value }; break
    case 'detailScene.delete': command = { ...context, action, id: current.item.id, confirmed: true }; break
  }
  if (await sendCommand(command) && dialog.value === current) closeDialog()
}

function handleNameKeydown(event: KeyboardEvent) {
  if (event.key !== 'Enter' && event.key !== 'Escape') return
  if (composingName.value || event.isComposing || event.keyCode === 229) {
    event.stopPropagation()
    return
  }
  if (event.key !== 'Enter' || event.repeat) return
  event.preventDefault()
  void confirmDialog()
}

function actionAllowed(action: DirectAction) {
  return !dialog.value && (action === 'detailScene.open' || action === 'detailScene.close' ? canSwitch.value : canChange.value)
}

function beginAction(action: DirectAction, item: DetailSceneRow, event: PointerEvent) {
  actionPress = undefined
  const context = props.view?.context
  if (context && actionAllowed(action) && event.isTrusted && event.isPrimary && event.button === 0 && event.currentTarget)
    actionPress = { action, context, id: item.id, button: event.currentTarget }
}

function cancelAction() {
  actionPress = undefined
}

function consumeAction(action: DirectAction, item: DetailSceneRow, event: MouseEvent | KeyboardEvent) {
  const press = actionPress
  cancelAction()
  const context = props.view?.context
  if (!event.isTrusted || !context || !actionAllowed(action)) return
  // Menu items can activate with Enter, and native buttons can emit a click without a pointer press.
  if (event.type !== 'keydown' && event.detail !== 0 && (!press || press.action !== action || press.id !== item.id ||
    press.button !== event.currentTarget || !sameDetailSceneContext(press.context, context))) return
  return context
}

function switchScene(action: SwitchAction, item: DetailSceneRow, event: MouseEvent | KeyboardEvent) {
  const context = consumeAction(action, item, event)
  if (context) void sendCommand({ ...context, action, name: item.name }, item.id)
}

function toggleAction(item: DetailSceneRow) {
  return item.open ? 'detailScene.close' : 'detailScene.open'
}

watch(nameInput, (input) => {
  input?.focus()
  input?.select()
}, { flush: 'post' })
onBeforeUnmount(() => {
  disposed = true
  cancelAction()
  if (dialog.value) emit('modal', false)
})
</script>

<template>
  <Teleport v-if="actionsTarget && view" :to="actionsTarget">
    <AButton ref="addButton" aria-haspopup="dialog" :disabled="!canChange" @click="addScene">
      <template #icon><span aria-hidden="true" class="ui-icon i-lucide:plus" /></template>
      {{ labels.add }}
    </AButton>
  </Teleport>
  <ProList>
    <p v-if="loading && !view" class="m-0 text-sm text-color-3" role="status">{{ labels.loading }}</p>
    <p v-else-if="!view" class="m-0 text-sm text-color-3" role="alert">{{ labels.unavailable }}</p>
    <ul v-else-if="view.items.length" class="preview-card-grid" :aria-label="labels.title">
      <ScenePreviewCard v-for="item in view.items" :key="item.id" :name="item.name" :aria-busy="pending?.target === item.id"
        :action-label="item.open ? labels.close : labels.open" :action-expanded="item.open"
        :action-icon="item.open ? 'i-solar:logout-2-linear' : 'i-solar:login-2-linear'"
        :action-disabled="!canSwitch || !!dialog"
        @pointerdown="beginAction(toggleAction(item), item, $event)" @pointercancel="cancelAction"
        @activate="switchScene(toggleAction(item), item, $event)">
        <template #preview>
          <span v-preview="item.id" class="preview-card-thumbnail" aria-hidden="true">
            <img alt="" decoding="async" draggable="false" hidden @error="rejectImage(item.id)">
            <span class="preview-symbol i-solar:videocamera-linear" />
          </span>
        </template>
        <template #actions>
          <ADropdown :trigger="['click']">
            <AButton :id="`detail-scene-more-${item.id}`" class="preference-icon-action" size="small" type="text"
              aria-haspopup="menu" :aria-label="`${labels.more} · ${item.name}`" :title="labels.more"
              :disabled="!!dialog || (!canSwitch && !canChange)" :loading="pending?.target === item.id">
              <template #icon><span aria-hidden="true" class="ui-icon i-lucide:ellipsis" /></template>
            </AButton>
            <template #overlay>
              <AMenu>
                <AMenuItem key="toggle" :disabled="!canSwitch" @pointerdown="beginAction(toggleAction(item), item, $event)"
                  @pointercancel="cancelAction" @click="switchScene(toggleAction(item), item, $event)">
                  {{ item.open ? labels.close : labels.open }}
                </AMenuItem>
                <AMenuItem key="edit" :disabled="!canChange" @pointerdown="beginAction('detailScene.edit', item, $event)"
                  @pointercancel="cancelAction" @click="switchScene('detailScene.edit', item, $event)">{{ labels.edit }}</AMenuItem>
                <AMenuItem key="rename" :disabled="!canChange" @click="manageScene('detailScene.rename', item)">{{ labels.rename }}</AMenuItem>
                <AMenuItem key="open-effect" :disabled="!canChange" @pointerdown="beginAction('detailScene.setOpenEffect', item, $event)"
                  @pointercancel="cancelAction" @click="toggleOpenEffect(item, $event)">
                  {{ item.openEffectEnabled ? labels.disableOpenEffect : labels.enableOpenEffect }}
                </AMenuItem>
                <AMenuItem key="delete" :disabled="!canChange" danger @click="manageScene('detailScene.delete', item)">{{ labels.delete }}</AMenuItem>
              </AMenu>
            </template>
          </ADropdown>
        </template>
      </ScenePreviewCard>
    </ul>
    <p v-else class="m-0 text-sm text-color-3">{{ labels.empty }}</p>
  </ProList>

  <AModal centered class="hud-dialog" :open="!!dialog" :title="dialogTitle" :get-container="false"
    :mask-closable="false" :closable="!submitting" :keyboard="!submitting" :focus-trigger-after-close="false"
    :after-close="restoreFocus" @cancel="closeDialog">
    <template #closeIcon><span aria-hidden="true" class="ui-icon i-lucide:x" /></template>
    <template v-if="deleteTarget">
      <p class="dialog-target text-color-1">{{ deleteTarget.name }}</p>
      <div class="flex flex-col gap-2 text-sm">
        <p class="m-0 text-color-2">{{ labels.deleteObjects.replace('{count}', number.format(deleteTarget.objectCount)) }}</p>
        <p class="m-0 text-color-2">{{ labels.deleteLinks }}</p>
        <p class="m-0 text-color-2">{{ labels.irreversible }}</p>
      </div>
    </template>
    <template v-else-if="dialog">
      <label for="detail-scene-name" class="field-label">{{ labels.name }}</label>
      <AInput id="detail-scene-name" ref="nameInput" v-model:value="name" autocomplete="off"
        :disabled="submitting || stale" :aria-invalid="stale"
        :aria-describedby="stale && !submitting ? 'detail-scene-dialog-error' : undefined"
        :status="stale && !submitting ? 'error' : undefined"
        @compositionstart="composingName = true" @compositionend="composingName = false" @keydown="handleNameKeydown" />
    </template>
    <p v-if="dialog && stale && !submitting" id="detail-scene-dialog-error" class="error-text mt-2 mb-0 text-sm" role="alert">
      {{ labels.changed }}
    </p>
    <template #footer>
      <div class="preference-dialog-actions">
        <AButton :disabled="submitting" @click="closeDialog">{{ labels.cancel }}</AButton>
        <AButton type="primary" :danger="!!deleteTarget" :loading="submitting" :disabled="dialogDisabled" @click="confirmDialog">
          {{ deleteTarget ? labels.delete : dialog?.action === 'detailScene.rename' ? labels.save : labels.create }}
        </AButton>
      </div>
    </template>
  </AModal>
</template>
