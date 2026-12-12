<script setup lang="ts">
import { Button as AButton, Modal as AModal, Progress as AProgress } from 'ant-design-vue'
import { computed, onBeforeUnmount, ref, shallowRef, watch } from 'vue'

import type { JsonObject } from '../../../bridge'

import { requestId, send } from '../../../bridge'
import { productName } from '../../../productName'
import { showPreferenceFeedback } from '@/components/preference-feedback'

const props = defineProps<{ model: JsonObject, reply?: JsonObject, locale: 'ko-KR' | 'en-US', busy: boolean }>()
const emit = defineEmits<{ modal: [open: boolean] }>()
const labels = {
  'ko-KR': {
    title: '앱 업데이트', version: '현재 버전', check: '업데이트 확인', install: '업데이트 설치', cancel: '취소',
    confirmInstall: '다운로드 후 다시 시작',
    unavailable: '앱 업데이트를 확인할 수 없습니다.', studio: 'Studio는 개발 실행기에서 빌드하고 적용합니다.',
    current: '설치 가능한 앱 업데이트가 없습니다.',
    checking: '앱 업데이트를 확인하는 중…', downloading: '설치 프로그램을 다운로드하는 중…',
    verifying: '설치 파일의 무결성을 확인하는 중…', startingInstaller: '설치 프로그램을 준비하는 중…',
    saving: '장면과 설정을 저장하는 중…', canceled: '업데이트 요청이 취소되었습니다.',
    canceling: '업데이트를 취소하는 중…',
    failed: '앱 업데이트를 완료하지 못했습니다.', changed: '제공되는 버전이 바뀌었습니다. 다시 확인하세요.',
    handoff: '검증한 업데이트를 설치 프로그램에 전달했습니다.',
    available: '설치 가능한 버전',
    confirm: `설치 파일을 다운로드하고 검증합니다. 장면과 설정을 저장한 뒤 ${productName}를 닫고 설치를 진행합니다.`,
    recoveryTitle: '이전 업데이트 결과', recoveryInterrupted: '업데이트가 중단됐습니다.',
    recoveryFailed: '업데이트를 완료하지 못했습니다.', recoveryRestart: '설치는 끝났지만 앱을 다시 열지 못했습니다.',
    recoveryRetry: '업데이트를 다시 확인하거나 공식 릴리스에서 설치 프로그램을 받으세요.',
    recoveryOpen: '앱이 열려 있습니다. 위의 현재 버전에서 설치 결과를 확인하세요.',
    recoveryPhases: { planning: '설치 준비', applying: '파일 설치', registration: '설치 등록', restart: '앱 다시 열기', complete: '완료' },
    errors: {
      APP_UPDATE_TRANSPORT_FAILED: '앱 업데이트 서버에 연결할 수 없습니다.',
      APP_UPDATE_INTEGRITY_FAILED: '업데이트 정보 또는 설치 파일이 공식 배포본과 일치하지 않습니다.',
      APP_UPDATE_FEED_INVALID: '공식 업데이트 정보를 읽을 수 없습니다.',
      APP_UPDATE_REPLAY_REJECTED: '이전에 확인한 버전보다 오래된 업데이트 정보가 제공되었습니다.',
      APP_UPDATE_STATE_UNAVAILABLE: '저장된 업데이트 상태를 확인할 수 없습니다.',
      APP_UPDATE_STAGING_FAILED: '업데이트 설치 파일을 준비하지 못했습니다.',
      APP_UPDATE_HANDOFF_FAILED: '설치 프로그램을 열지 못했습니다.',
      APP_UPDATE_INSTALLATION_REQUIRED: `WiX로 설치한 ${productName}에서 이 기능을 사용할 수 있습니다.`,
      APP_UPDATE_CANDIDATE_CHANGED: '제공되는 버전이 바뀌었습니다. 다시 확인하세요.',
      APP_UPDATE_SAVE_FAILED: '저장을 마치지 못해 앱 업데이트를 시작하지 않았습니다.',
      REQUEST_BUSY: '진행 중인 작업이 끝난 뒤 다시 시도하세요.',
    },
  },
  'en-US': {
    title: 'App update', version: 'Current version', check: 'Check for updates', install: 'Install update', cancel: 'Cancel',
    confirmInstall: 'Download and restart',
    unavailable: 'App updates are unavailable.', studio: 'Use the development launcher to build and apply Studio updates.',
    current: 'There are no app updates available to install.',
    checking: 'Checking for app updates…', downloading: 'Downloading setup…',
    verifying: 'Verifying the setup file…', startingInstaller: 'Preparing setup…',
    saving: 'Saving your scene and settings…', canceled: 'The update request was canceled.',
    canceling: 'Canceling the update…',
    failed: 'Could not complete the app update.', changed: 'The available version changed. Check for updates again.',
    handoff: 'The verified update was handed off to setup.',
    available: 'Available version',
    confirm: `${productName} will download and verify setup, save your scene and settings, then close to install the update.`,
    recoveryTitle: 'Previous update result', recoveryInterrupted: 'The update was interrupted.',
    recoveryFailed: 'The update could not finish.', recoveryRestart: 'Setup finished but could not reopen the app.',
    recoveryRetry: 'Check for updates again or get the installer from the official releases.',
    recoveryOpen: 'The app is open. Check the current version above to confirm the installation.',
    recoveryPhases: { planning: 'Setup preparation', applying: 'File installation', registration: 'Installation registration', restart: 'Reopening the app', complete: 'Complete' },
    errors: {
      APP_UPDATE_TRANSPORT_FAILED: 'Could not reach the app update server.',
      APP_UPDATE_INTEGRITY_FAILED: 'The update information or setup file does not match the official release.',
      APP_UPDATE_FEED_INVALID: 'Could not read the official update information.',
      APP_UPDATE_REPLAY_REJECTED: 'The server returned update information older than the last accepted version.',
      APP_UPDATE_STATE_UNAVAILABLE: 'Could not verify the saved update state.',
      APP_UPDATE_STAGING_FAILED: 'Could not stage the installer for the update.',
      APP_UPDATE_HANDOFF_FAILED: 'Could not open setup.',
      APP_UPDATE_INSTALLATION_REQUIRED: `This feature is available in ${productName} installed through the WiX setup.`,
      APP_UPDATE_CANDIDATE_CHANGED: 'The available version changed. Check for updates again.',
      APP_UPDATE_SAVE_FAILED: 'The app update stopped because your scene and settings could not be saved.',
      REQUEST_BUSY: 'Wait for the current operation to finish and try again.',
    },
  },
} as const
const t = computed(() => labels[props.locale])
type AppUpdateAction = 'app.update.check' | 'app.update.confirm'
const pending = shallowRef<{ id: string, action: AppUpdateAction }>()
const confirmation = ref('')
const requestedCancel = ref('')
const candidate = computed(() => typeof props.model.candidate?.version === 'string' ? props.model.candidate.version : '')
const candidateDescription = computed(() => {
  const bytes = props.model.candidate?.sizeBytes
  return Number.isSafeInteger(bytes) && bytes > 0 ? `${candidate.value} · ${readableSize(bytes)}` : candidate.value
})
const operation = computed<JsonObject | undefined>(() => props.model.operation?.terminal === false ? props.model.operation : undefined)
const updating = computed(() => !!pending.value || !!operation.value)
const actionLabel = computed(() => candidate.value ? t.value.install : t.value.check)
const installedVersion = computed(() => typeof props.model.currentVersion === 'string' && props.model.currentVersion
  ? `v${props.model.currentVersion.replace(/^v/, '')}` : '')
const progress = computed(() => {
  if (requestedCancel.value) return t.value.canceling
  if (operation.value?.action === 'app.update.check' || pending.value?.action === 'app.update.check') return t.value.checking
  switch (operation.value?.phase) {
    case 'saving': return t.value.saving
    case 'handoff': return t.value.handoff
    case 'verifying': return t.value.verifying
    case 'startingInstaller': return t.value.startingInstaller
    default: return t.value.downloading
  }
})
const transfer = computed(() => {
  const received = operation.value?.receivedBytes
  const total = operation.value?.sizeBytes
  if (operation.value?.phase !== 'downloading' || typeof received !== 'number' || typeof total !== 'number'
    || !Number.isSafeInteger(received) || !Number.isSafeInteger(total) || received < 0 || total <= 0 || received > total) return undefined
  return { received, total }
})
const recovery = computed(() => {
  const result = props.model.recovery
  if (typeof result?.targetVersion !== 'string') return undefined
  const phases: Readonly<Partial<Record<string, string>>> = t.value.recoveryPhases
  const phase = typeof result.phase === 'string' && Object.hasOwn(phases, result.phase) ? phases[result.phase] : ''
  const details = [result.targetVersion, phase].filter(Boolean).join(' · ')
  switch (result.state) {
    case 'interrupted': return { details, text: t.value.recoveryInterrupted, next: t.value.recoveryRetry }
    case 'failed': return { details, text: t.value.recoveryFailed, next: t.value.recoveryRetry }
    case 'restartRequired': return { details, text: t.value.recoveryRestart, next: t.value.recoveryOpen }
    default: return undefined
  }
})
function reportResult(result: JsonObject) {
  if (result.status === 'completed') {
    if (result.action === 'app.update.confirm') showPreferenceFeedback(t.value.handoff, 'success')
    else if (!candidate.value) showPreferenceFeedback(t.value.current, 'success')
    return
  }
  if (result.status === 'canceled') {
    showPreferenceFeedback(t.value.canceled)
    return
  }
  const code = typeof result.errorCode === 'string' ? result.errorCode : ''
  const errors: Readonly<Partial<Record<string, string>>> = t.value.errors
  const reason = Object.hasOwn(errors, code) ? errors[code] : undefined
  showPreferenceFeedback(`${reason || t.value.failed}${code ? ` [${code}]` : ''}`, 'error')
}

function readableSize(bytes: number) {
  return new Intl.NumberFormat(props.locale, { style: 'unit', unit: 'megabyte', maximumFractionDigits: 1 }).format(bytes / (1024 * 1024))
}

function run(action: AppUpdateAction, version?: string) {
  if (props.model.enabled !== true || props.busy || updating.value) return
  const id = requestId()
  pending.value = { id, action }
  send({ action, ...(version ? { version } : {}), requestId: id })
}

function runPrimaryAction() {
  if (props.model.enabled !== true || props.busy || updating.value) return
  if (candidate.value) confirmation.value = candidate.value
  else run('app.update.check')
}

function confirm() {
  const version = confirmation.value
  if (!version || version !== candidate.value || props.busy || updating.value) return
  confirmation.value = ''
  run('app.update.confirm', version)
}

function cancelUpdate() {
  const target = operation.value
  if (!target?.cancelable || typeof target.requestId !== 'string' || requestedCancel.value === target.requestId) return
  requestedCancel.value = target.requestId
  send({ action: 'app.update.cancel', targetRequestId: target.requestId })
}

watch([() => props.model.operation, () => props.model.rejection, () => props.reply], (responses) => {
  if (!operation.value) requestedCancel.value = ''
  const request = pending.value
  if (!request) return
  const reply = responses.find(response => response?.requestId === request.id && response.action === request.action && response.terminal === true)
  if (!reply) return
  pending.value = undefined
  reportResult(reply)
})
watch(() => !!confirmation.value, value => emit('modal', value))
onBeforeUnmount(() => emit('modal', false))
</script>

<template>
  <div class="app-update" :aria-label="t.title" role="group">
    <div class="app-update-current">
      <bdi v-if="installedVersion" :title="t.version">{{ installedVersion }}</bdi>
      <AButton class="app-update-action" :aria-label="actionLabel" :title="actionLabel"
        :type="candidate ? 'primary' : 'default'" :disabled="busy || updating || model.enabled !== true" @click="runPrimaryAction">
        <span v-if="updating" aria-hidden="true" class="ui-icon spinner i-lucide:loader-circle" />
        <span v-else-if="candidate" aria-hidden="true" class="ui-icon i-lucide:download" />
        <span v-else aria-hidden="true" class="ui-icon i-lucide:refresh-cw" />
      </AButton>
      <AButton v-if="candidate && !updating" class="app-update-action" :aria-label="t.check" :title="t.check"
        :disabled="busy || model.enabled !== true" @click="run('app.update.check')">
        <span aria-hidden="true" class="ui-icon i-lucide:refresh-cw" />
      </AButton>
      <AButton v-if="operation?.cancelable" size="small" :disabled="!!requestedCancel" @click="cancelUpdate">{{ t.cancel }}</AButton>
    </div>
    <div v-if="updating" class="app-update-progress" role="status">
      <span>{{ progress }}</span>
      <AProgress v-if="transfer" class="app-update-progress-bar" :aria-label="progress"
        :percent="Math.round(100 * transfer.received / transfer.total)" />
      <span v-if="transfer"><bdi>{{ readableSize(transfer.received) }} / {{ readableSize(transfer.total) }}</bdi></span>
    </div>
    <p v-else-if="candidate" class="preference-status-line" role="status">{{ t.available }} · <bdi>{{ candidateDescription }}</bdi></p>
    <p v-if="model.enabled === false" class="preference-status-line" role="status">
      {{ model.disabledReason === 'studio' ? t.studio : t.unavailable }}
    </p>
    <p v-if="recovery" class="update-recovery preference-status-line" :aria-label="t.recoveryTitle" role="status">
      <strong>{{ recovery.text }}</strong><br>
      <bdi>{{ recovery.details }}</bdi><br>
      {{ recovery.next }}
    </p>
  </div>
  <AModal :open="!!confirmation" :title="t.install" :ok-text="t.confirmInstall" :cancel-text="t.cancel" :mask-closable="false"
    :ok-button-props="{ disabled: busy || updating || confirmation !== candidate }" @ok="confirm" @cancel="confirmation = ''">
    <p v-if="confirmation"><bdi>{{ confirmation }}</bdi></p>
    <p>{{ t.confirm }}</p>
    <p v-if="confirmation !== candidate" class="error-text" role="alert">{{ t.changed }}</p>
  </AModal>
</template>

<style scoped>
.app-update { display: grid; justify-items: center; gap: 4px; width: 100%; }
.app-update-current { display: flex; align-items: center; justify-content: center; flex-wrap: wrap; gap: 8px; }
.app-update-action { display: inline-flex; align-items: center; justify-content: center; width: 25.6px; height: 25.6px; padding: 0; }
.app-update-action .ui-icon { width: 12.8px; height: 12.8px; }
.app-update-progress { display: grid; justify-items: center; gap: 4px; width: 100%; font-size: 14.4px; }
.app-update-progress-bar { width: min(100%, 320px); }
.update-recovery { margin: 0; }
</style>
