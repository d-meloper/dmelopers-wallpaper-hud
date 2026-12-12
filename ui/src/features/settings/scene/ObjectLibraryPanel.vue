<script setup lang="ts">
import { Button as AButton, Dropdown as ADropdown, Menu as AMenu, Modal as AModal } from 'ant-design-vue'
import { computed, onBeforeUnmount, ref, shallowRef, watch } from 'vue'

import type { messages } from '../../../locale'
import type { ObjectLibraryCommand, ObjectLibraryResult, ObjectLibraryRow, ObjectLibraryView } from './objectLibrary'
import ProList from '../../../components/pro-list/index.vue'
import { showPreferenceFeedback } from '@/components/preference-feedback'
import ScenePreviewCard from './ScenePreviewCard.vue'
import { useObjectLibraryPreviews } from './useObjectLibraryPreviews'

type Dialog = { action: 'objectLibrary.save', token: string }
  | { action: 'objectLibrary.rename' | 'objectLibrary.delete', item: ObjectLibraryRow }

const AMenuItem = AMenu.Item
const props = defineProps<{
  view?: ObjectLibraryView
  labels: (typeof messages)[keyof typeof messages]['objectLibraryLabels']
  loading?: boolean
  disabled?: boolean
  submit: (command: ObjectLibraryCommand) => Promise<ObjectLibraryResult>
}>()
const emit = defineEmits<{ modal: [open: boolean], cancelSave: [token: string] }>()
const panel = ref<HTMLElement>()
const nameInput = ref<HTMLInputElement>()
const dialog = shallowRef<Dialog>()
const name = ref('')
const composingName = ref(false)
const submitting = ref(false)
const adding = ref('')
const rows = computed(() => props.view?.rows ?? [])
const previewIds = computed(() => new Set(rows.value.filter(row => row.hasPreview).map(row => row.id)))
const { observe: vPreview, rejectImage } = useObjectLibraryPreviews(() => previewIds.value,
  () => !props.loading && !props.disabled && !submitting.value && !adding.value)
let suppressedSaveToken: string | undefined
let focusAfterClose: HTMLElement | undefined
let disposed = false

const canManage = computed(() => props.view?.canManage === true && !props.disabled && !adding.value && !submitting.value)
const addDisabled = computed(() => !props.view?.canAdd || !!props.disabled || !!adding.value || !!dialog.value)
const deleteTarget = computed(() => dialog.value?.action === 'objectLibrary.delete' ? dialog.value.item : undefined)
const dialogTitle = computed(() => deleteTarget.value ? props.labels.deleteTitle
  : dialog.value?.action === 'objectLibrary.rename' ? props.labels.rename : props.labels.saveTitle)
const stale = computed(() => {
  const current = dialog.value
  return !!current && current.action !== 'objectLibrary.save'
    && !rows.value.some(item => item.id === current.item.id && item.name === current.item.name)
})
function nameKey(value: string) {
  return value.trim().normalize('NFC').toLowerCase()
}
const duplicateName = computed(() => {
  const current = dialog.value
  const itemId = current?.action === 'objectLibrary.rename' ? current.item.id : undefined
  const key = nameKey(name.value)
  return !!key && !deleteTarget.value && rows.value.some(item => item.id !== itemId && nameKey(item.name) === key)
})
const unchangedName = computed(() => dialog.value?.action === 'objectLibrary.rename'
  && name.value.trim() === dialog.value.item.name)
const nameInvalid = computed(() => stale.value || (!composingName.value && duplicateName.value))
const dialogDisabled = computed(() => !canManage.value || stale.value || (!deleteTarget.value
  && (composingName.value || !name.value.trim() || duplicateName.value || unchangedName.value)))

function startDialog(current: Dialog, input: string, trigger?: HTMLElement) {
  composingName.value = false
  name.value = input
  focusAfterClose = trigger
  dialog.value = current
  emit('modal', true)
}

function manage(action: string, item: ObjectLibraryRow) {
  if (!canManage.value || dialog.value || (action !== 'objectLibrary.rename' && action !== 'objectLibrary.delete')) return
  const trigger = document.getElementById(`object-library-more-${item.id}`) ?? undefined
  startDialog({ action, item }, action === 'objectLibrary.rename' ? item.name : '', trigger)
}

function closeDialog(cancel = false) {
  const current = dialog.value
  if (!current || submitting.value) return
  if (cancel && current.action === 'objectLibrary.save') {
    suppressedSaveToken = current.token
    emit('cancelSave', current.token)
  }
  dialog.value = undefined
  emit('modal', false)
}

function restoreFocus() {
  if (dialog.value) return
  const target = focusAfterClose?.isConnected ? focusAfterClose : panel.value
  target?.focus()
  focusAfterClose = undefined
}

async function confirmDialog() {
  const current = dialog.value
  if (!current || dialogDisabled.value) return
  const value = name.value.trim()
  const command: ObjectLibraryCommand = current.action === 'objectLibrary.save' ? { action: current.action, token: current.token, name: value }
    : current.action === 'objectLibrary.rename' ? { action: current.action, id: current.item.id, name: value }
      : { action: current.action, id: current.item.id, confirmed: true }
  submitting.value = true
  try {
    const result = await props.submit(command)
    if (disposed || dialog.value !== current) return
    if (result.error) {
      showPreferenceFeedback(result.error, 'error')
      return
    }
    if (current.action === 'objectLibrary.save') suppressedSaveToken = current.token
    const notice = result.notice || (current.action === 'objectLibrary.save' ? props.labels.saveSuccess : '')
    if (notice) showPreferenceFeedback(notice, 'success')
  } catch {
    if (!disposed && dialog.value === current) showPreferenceFeedback(props.labels.failed, 'error')
    return
  } finally {
    submitting.value = false
  }
  if (!disposed && dialog.value === current) closeDialog()
}

function handleNameKeydown(event: KeyboardEvent) {
  if (event.key !== 'Enter' && event.key !== 'Escape') return
  if (composingName.value || event.isComposing || event.keyCode === 229) {
    // Let the IME handle the key without sending it to the dialog.
    event.stopPropagation()
    return
  }
  if (event.key !== 'Enter' || event.repeat) return
  event.preventDefault()
  void confirmDialog()
}

async function add(item: ObjectLibraryRow) {
  if (addDisabled.value || item.addDisabledReason) return
  adding.value = item.id
  try {
    const result = await props.submit({ action: 'objectLibrary.add', id: item.id })
    if (!disposed) showPreferenceFeedback(result.error || result.notice || props.labels.addSuccess,
      result.error ? 'error' : result.warning ? 'warning' : 'success')
  } catch {
    if (!disposed) showPreferenceFeedback(props.labels.addFailed, 'error')
  } finally {
    adding.value = ''
  }
}

watch([() => props.view?.savePrompt, () => props.disabled, dialog, submitting, adding], ([prompt, disabled, current, pending, addId]) => {
  if (pending || addId) return
  if (current?.action === 'objectLibrary.save' && current.token !== prompt?.token) {
    closeDialog()
  } else if (prompt && !disabled && !current && prompt.token !== suppressedSaveToken) {
    startDialog({ action: 'objectLibrary.save', token: prompt.token }, prompt.suggestedName)
  }
}, { immediate: true })
watch(nameInput, (input) => {
  input?.focus()
  input?.select()
}, { flush: 'post' })

onBeforeUnmount(() => {
  disposed = true
  if (dialog.value) emit('modal', false)
})
</script>

<template>
  <section ref="panel" :aria-label="labels.title" tabindex="-1" class="object-library">
    <ProList>
      <p v-if="loading && !view" class="m-0 text-sm text-color-3" role="status">{{ labels.loading }}</p>
      <p v-else-if="!view || view.error" class="error-text m-0 text-sm" role="alert">
        {{ view?.error || labels.unavailable }}
      </p>
      <p v-else-if="!rows.length" class="m-0 text-sm text-color-3">{{ labels.empty }}</p>
      <p v-if="rows.length && !view?.canAdd && !disabled" class="m-0 text-sm text-color-3">
        {{ view?.addDisabledReason || labels.addUnavailable }}
      </p>
      <ul v-if="rows.length" class="preview-card-grid" :aria-label="labels.title">
        <ScenePreviewCard v-for="item in rows" :key="item.id" :name="item.name" :aria-busy="adding === item.id"
          :action-label="labels.add" :action-disabled="addDisabled || !!item.addDisabledReason"
          :action-description="item.addDisabledReason ? `object-library-disabled-${item.id}` : undefined" @activate="add(item)">
          <template #preview>
            <span v-preview="item.id" class="preview-card-thumbnail" aria-hidden="true">
              <img alt="" decoding="async" draggable="false" hidden @error="rejectImage(item.id)">
              <span class="preview-symbol" :class="item.kind === 'group' ? 'i-lucide:layers' : 'i-lucide:box'" />
            </span>
          </template>
          <template v-if="item.addDisabledReason" #description>
            <span :id="`object-library-disabled-${item.id}`" class="text-color-3 text-xs break-words">
              {{ item.addDisabledReason }}
            </span>
          </template>
          <template #actions>
            <ADropdown :trigger="['click']">
              <AButton :id="`object-library-more-${item.id}`" class="preference-icon-action" size="small" type="text" aria-haspopup="menu"
                :aria-label="`${labels.more} · ${item.name}`" :title="labels.more" :disabled="!!dialog || !canManage">
                <template #icon><span aria-hidden="true" class="ui-icon i-lucide:ellipsis" /></template>
              </AButton>
              <template #overlay>
                <AMenu @click="manage(String($event.key), item)">
                  <AMenuItem key="objectLibrary.rename" :disabled="!canManage">{{ labels.rename }}</AMenuItem>
                  <AMenuItem key="objectLibrary.delete" :disabled="!canManage" danger>{{ labels.delete }}</AMenuItem>
                </AMenu>
              </template>
            </ADropdown>
          </template>
        </ScenePreviewCard>
      </ul>
    </ProList>
  </section>

  <AModal centered class="hud-dialog" :open="!!dialog" :title="dialogTitle" :get-container="false"
    :mask-closable="false" :closable="!submitting" :keyboard="!submitting" :focus-trigger-after-close="false"
    :after-close="restoreFocus" @cancel="closeDialog(true)">
    <template #closeIcon><span aria-hidden="true" class="ui-icon i-lucide:x" /></template>
    <p v-if="deleteTarget" class="dialog-target text-color-1">{{ deleteTarget.name }}</p>
    <template v-else-if="dialog">
      <label for="object-library-name" class="field-label">{{ labels.name }}</label>
      <input id="object-library-name" ref="nameInput" v-model="name" class="preference-native-input object-library-name-input" type="text"
        autocomplete="off" maxlength="1024" :disabled="submitting || stale" :aria-invalid="nameInvalid"
        :aria-describedby="nameInvalid && !submitting ? 'object-library-dialog-error' : undefined"
        @compositionstart="composingName = true" @compositionend="composingName = false" @keydown="handleNameKeydown" />
    </template>
    <p v-if="dialog && nameInvalid && !submitting" id="object-library-dialog-error"
      class="error-text mt-2 mb-0 text-sm" role="alert">
      {{ stale ? labels.changed : labels.duplicateName }}
    </p>
    <template #footer>
      <div class="preference-dialog-actions">
        <AButton :disabled="submitting" @click="closeDialog(true)">{{ labels.cancel }}</AButton>
        <AButton type="primary" :danger="!!deleteTarget" :loading="submitting" :disabled="dialogDisabled" @click="confirmDialog">
          {{ submitting ? labels.saving : deleteTarget ? labels.delete : labels.save }}
        </AButton>
      </div>
    </template>
  </AModal>
</template>

<style scoped>
.object-library:focus { outline: none; }
.preference-native-input.object-library-name-input:focus {
  border-color: var(--preference-focus-color);
  outline: none;
}
.preference-native-input.object-library-name-input[aria-invalid='true']:enabled { border-color: var(--ant-color-error); }
</style>
