<script setup lang="ts">
import { Button as AButton, Dropdown as ADropdown, Menu as AMenu, Modal as AModal, Progress as AProgress } from 'ant-design-vue'
import { computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'

import type { JsonObject } from '../../../bridge'
import type { PublicAssetVersion, PublicLibraryCommand, PublicSceneContext, PublicationIdentity } from './publicLibraryModel'
import { showPreferenceFeedback } from '@/components/preference-feedback'
import { listenNativeMessages, requestId, send } from '../../../bridge'
import { messages } from '../../../locale'
import ScenePreviewCard from '../scene/ScenePreviewCard.vue'
import { usePublicThumbnails } from './usePublicThumbnails'
import { displayAssetRevision } from '../scene/assetSettings'
import { publicUpdatePlan, readPublicAssetCards, readPublicPresetCards, readPublicSceneContext, sameLibraryVersion, samePublicSceneContext } from './publicLibraryModel'

const AMenuItem = AMenu.Item

const props = withDefaults(defineProps<{
  kind?: 'asset' | 'preset'
  active: boolean
  connected: boolean
  busy: boolean
  locale: keyof typeof messages
  model: JsonObject
  submit: (command: PublicLibraryCommand) => Promise<JsonObject>
}>(), { kind: 'asset' })
const emit = defineEmits<{ modal: [open: boolean], presetImported: [] }>()
const t = computed(() => messages[props.locale].assetExploreLabels)
const copy = computed(() => props.kind === 'preset' ? messages[props.locale].presetExploreLabels : t.value)
const catalog = computed(() => props.model.publicCatalog)
const snapshot = computed(() => catalog.value?.snapshot)
const previewOnly = computed(() => catalog.value?.previewOnly === true)
const scene = computed(() => readPublicSceneContext(props.model))
const rawCards = computed(() => readPublicAssetCards(props.model, props.locale))
const assetCards = computed(() => catalog.value?.enabled === true ? rawCards.value.flatMap((card) => {
  const listed = card.versions.find(version => version.status !== 'unlisted')
  const installed = card.versions.some(version => version.installed)
  if (!listed && !installed) return []
  const target = card.versions.find(version => version.identity.packageVersion === card.recommendedVersion
    && (card.recommendedRevision === undefined || version.pin.revision === card.recommendedRevision)
    && version.status === 'active' && version.compatibility === true && !version.conflict)
  const update = !!target && (target.updateAvailable || (!target.installed
    && card.versions.slice(card.versions.indexOf(target) + 1).some(version => version.installed)))
  return [{ ...card, identity: (listed ?? card.versions[0]).identity, release: (target ?? listed)?.identity, target, installed, update }]
}) : [])
const presetCards = computed(() => catalog.value?.enabled === true
  ? readPublicPresetCards(props.model, props.locale).flatMap((card) => {
    const target = card.versions.find(version => version.identity.packageVersion === card.recommendedVersion
      && (card.recommendedRevision === undefined || version.pin.revision === card.recommendedRevision) && !version.conflict)
    const listed = target ?? (previewOnly.value ? card.versions[0] : undefined)
    return listed ? [{ ...card, identity: listed.identity, target, installed: listed.installed }] : []
  }) : [])
const cards = computed(() => props.kind === 'preset' ? presetCards.value : assetCards.value)
type Card = (typeof cards.value)[number]
type AssetCard = (typeof assetCards.value)[number]
type ContentAction = 'content.refresh' | 'asset.installPublished' | 'preset.installPublished'

const progress = shallowRef<JsonObject>()
const submitted = shallowRef<{ requestId: string, action: ContentAction, identity?: PublicationIdentity }>()
// A preset keeps one request ID while each dependency or registration gets its own step.
function sameStep(a: JsonObject | undefined, b: JsonObject) {
  return !!a && a.requestId === b.requestId && a.presetStepId === b.presetStepId
}
const cancellation = ref('')
const refreshOnEntry = ref(false)
const refreshFailure = ref(false)
const installFailure = shallowRef<{ identity: PublicationIdentity, code: string }>()
const recommendedFailure = shallowRef<JsonObject>()
const releaseLinkRequest = ref('')
const operation = computed(() => {
  const value = catalog.value?.operation
  const sample = progress.value
  if (!value || value.terminal || !sample || !sameStep(sample, value)) return value
  // Samples carry the whole-flow percent; keep whichever of the model and the latest sample is further along.
  if ((sample.overall ?? 0) < (value.overall ?? 0)) return value
  return {
    ...value, phase: sample.phase, percent: sample.percent, overall: sample.overall,
    recommendationStage: sample.recommendationStage ?? value.recommendationStage,
  }
})
// First-launch recommended asset install: shown as a banner because the catalog cards are not loaded yet.
const recommended = computed(() => {
  const value = operation.value
  return value?.recommended === true && value.terminal === false ? value : recommendedFailure.value
})
const recommendedLabel = computed(() => {
  const value = recommended.value
  if (!value) return ''
  if (value.terminal === true) return value.errorCode === 'STARTER_SCENE_CHANGED'
    ? t.value.recommendedSceneChanged : t.value.recommendedFailed
  if (value.phase === 'applying') return t.value.recommendedApplying
  const phase = installPhaseLabel(value)
  if (value.recommendationStage === 'preset') return `${t.value.recommendedPreset} · ${phase}`
  if (value.recommendationStage === 'asset') return `${t.value.recommendedAsset} · ${phase}`
  return phase
})
const recommendedPercent = computed(() => {
  const value = recommended.value
  if (value?.terminal === false && typeof value.overall === 'number') return value.overall
})
function installPhaseLabel(step?: JsonObject) {
  switch (step?.phase) {
    case 'downloading': return t.value.downloading
    case 'verifying': return t.value.verifying
    case 'installing': return step.presetDependency === true || step.recommendationStage === 'asset'
      ? t.value.installing : copy.value.installing
    default: return t.value.checking
  }
}
const contentBusy = computed(() => !!submitted.value || operation.value?.terminal === false)
const available = computed(() => props.active && props.connected && catalog.value?.enabled === true)
const catalogFailed = computed(() => refreshFailure.value || snapshot.value?.status === 'error' || snapshot.value?.status === 'stale'
  || (operation.value?.action === 'content.refresh' && operation.value?.status === 'failed'))
const catalogCode = computed(() => {
  const code = operation.value?.action === 'content.refresh' ? operation.value?.errorCode : undefined
  const value = snapshot.value?.error || code
  return typeof value === 'string' && /^PUBLIC_[A-Z0-9_]+$/.test(value) ? value : ''
})
const catalogDamaged = computed(() => catalogCode.value === 'PUBLIC_CATALOG_CACHE_INVALID')
const catalogNotice = computed(() => {
  const english = props.locale === 'en-US'
  switch (catalogCode.value) {
    case 'PUBLIC_CATALOG_CACHE_INVALID': return english
      ? 'Saved catalog verification data is damaged. Installed content is preserved. Contact support with the error code.'
      : '저장된 카탈로그 검증 정보가 손상되었습니다. 설치한 콘텐츠는 보존됩니다. 오류 코드를 첨부해 문의하세요.'
    case 'PUBLIC_CATALOG_CACHE_UNREADABLE': return english
      ? 'The saved catalog is in use. Wait until it is available, then try again.'
      : '저장된 카탈로그가 사용 중입니다. 잠시 기다린 뒤 다시 시도하세요.'
    case 'PUBLIC_CATALOG_FETCH_FAILED': return english
      ? 'The catalog could not be reached. Check the connection and try again.'
      : '카탈로그에 연결할 수 없습니다. 인터넷 연결을 확인한 뒤 다시 시도하세요.'
    default: return copy.value.catalogFailed
  }
})
const catalogGeneration = computed(() => Number.isSafeInteger(snapshot.value?.generation) && snapshot.value.generation > 0
  ? snapshot.value.generation : undefined)
const catalogLoading = computed(() => !props.connected || (catalog.value?.enabled === true && !catalogFailed.value
  && !snapshot.value?.generation))

function submitContent(action: ContentAction, identity?: PublicationIdentity) {
  if (contentBusy.value || !props.active || catalog.value?.enabled !== true) return
  const id = requestId()
  submitted.value = { requestId: id, action, identity }
  if (identity) installFailure.value = undefined
  else refreshFailure.value = false
  send({ action, ...identity, requestId: id })
}

watch(available, (active) => {
  refreshOnEntry.value = active
}, { immediate: true })
watch([refreshOnEntry, contentBusy], ([waiting, busy]) => {
  if (!waiting || busy || !available.value) return
  refreshOnEntry.value = false
  submitContent('content.refresh')
}, { immediate: true, flush: 'post' })

function matchesIdentity(value: JsonObject | undefined, identity?: PublicationIdentity) {
  return !!value && !!identity && value.publisherId === identity.publisherId && value.packageId === identity.packageId
    && value.packageVersion === identity.packageVersion && value.packageRevision === identity.packageRevision
}

function matchesCard(card: Card, value?: JsonObject) {
  return card.versions.some(version => matchesIdentity(value, version.identity))
}

function installAction(card: Card) {
  return card.kind === 'preset' ? 'preset.installPublished' : 'asset.installPublished'
}

function forCard(card: Card) {
  const value = operation.value
  if (value?.action === installAction(card) && value.terminal === false && value.recommended !== true
    && matchesCard(card, value)) return value
  if (submitted.value?.action === installAction(card) && matchesCard(card, submitted.value.identity)) return { phase: 'checking' }
}

function cancelInstall(value: JsonObject) {
  if (!value.cancelable || cancellation.value === value.requestId) return
  cancellation.value = value.requestId
  send({ action: 'content.cancel', targetRequestId: value.requestId })
}

watch([() => catalog.value?.operation, () => catalog.value?.rejection, () => props.model.operation], ([value, rejection, bridgeReceipt], [previous]) => {
  if (progress.value && (value?.terminal || !sameStep(value, progress.value))) progress.value = undefined
  if (!value || value.terminal || !sameStep(previous, value) || (value.cancelable === false && value.cancelRequested !== true))
    cancellation.value = ''
  if (value?.recommended === true) {
    recommendedFailure.value = value.terminal === true && value.status !== 'completed' && value.status !== 'canceled'
      ? value : undefined
  } else if (value?.action === 'asset.installPublished' && value.terminal === true && value.status === 'completed'
    && recommendedFailure.value?.publisherId === value.publisherId && recommendedFailure.value?.packageId === value.packageId) {
    recommendedFailure.value = undefined
  }
  // The presets page can remount while native is still installing a manual import.
  if (!submitted.value && props.kind === 'preset' && value?.action === 'preset.installPublished'
    && value.terminal === false && value.recommended !== true && value.requestId) {
    const { requestId, publisherId, packageId, packageVersion, packageRevision } = value
    if (publisherId && packageId && packageVersion && Number.isSafeInteger(packageRevision)) {
      submitted.value = { requestId, action: 'preset.installPublished',
        identity: { publisherId, packageId, packageVersion, packageRevision } }
    }
  }
  const pending = submitted.value
  if (!pending) return
  const receipt = [value, rejection, bridgeReceipt].find(row => row?.requestId === pending.requestId
    && row.terminal === true && row.recommended !== true
    && (!pending.identity || row.packageRevision === undefined || matchesIdentity(row, pending.identity)))
  if (!receipt) return
  if (pending.identity && receipt.status !== 'completed' && receipt.status !== 'canceled')
    installFailure.value = { identity: pending.identity, code: String(receipt.errorCode || '') }
  if (!pending.identity && receipt.status !== 'completed' && (receipt.status !== 'canceled' || !snapshot.value?.generation))
    refreshFailure.value = true
  submitted.value = undefined
  if (pending.action === 'preset.installPublished' && receipt.status === 'completed' && receipt.durable === true)
    emit('presetImported')
}, { immediate: true })

function failedCard(card: Card) {
  const failure = installFailure.value
  if (failure && matchesCard(card, failure.identity))
    return { identity: failure.identity, code: failure.code || 'PUBLIC_CONTENT_INSTALL_FAILED' }
  const value = operation.value
  if (value?.action === installAction(card) && value.terminal === true && value.status !== 'completed'
    && value.status !== 'canceled' && value.recommended !== true && card.target && matchesIdentity(value, card.target.identity)) {
    return { identity: card.target.identity, code: String(value.errorCode || 'PUBLIC_CONTENT_INSTALL_FAILED') }
  }
}

function actionLabel(card: Card) {
  const current = forCard(card)
  if (current) return cancellation.value && cancellation.value === current.requestId ? t.value.cancelling : t.value.cancel
  if (matchesIdentity(failedCard(card)?.identity, card.target?.identity)) return t.value.retry
  if (card.kind === 'asset' && card.update) return t.value.update
  if (card.target && !card.target.installed) return copy.value.install
  return card.installed ? copy.value.installed : t.value.unavailableAsset
}

function downloadHint(card: Card) {
  return !forCard(card) && !!card.target && (!card.target.installed || (card.kind === 'asset' && card.update))
}

function actionDisabled(card: Card) {
  const current = forCard(card)
  if (current) return !current.cancelable || cancellation.value === current.requestId
  return props.busy || contentBusy.value || !card.target
    || (card.target.installed && !(card.kind === 'asset' && card.target?.updateAvailable)
      && !(card.kind === 'preset' && matchesIdentity(failedCard(card)?.identity, card.target.identity)))
}

function select(card: Card) {
  if (actionDisabled(card)) return
  const current = forCard(card)
  if (current) return cancelInstall(current)
  if (!card.target) return
  if (card.kind === 'asset' && card.target?.installed) openUpdate(card.name, card.target)
  else submitContent(installAction(card), card.target.identity)
}

function openReleaseNotes(card: AssetCard) {
  if (!available.value || !card.release || releaseLinkRequest.value) return
  releaseLinkRequest.value = send({ action: 'settings.openOfficialLink', target: 'assetReleaseNotes', ...card.release })
}

watch(() => props.model.operation, (receipt) => {
  if (!releaseLinkRequest.value || receipt?.requestId !== releaseLinkRequest.value || receipt.terminal !== true) return
  releaseLinkRequest.value = ''
  if (receipt.status !== 'completed') showPreferenceFeedback(receipt.message || t.value.releaseNotesFailed, 'error')
})

interface SceneUpdate {
  name: string
  version: PublicAssetVersion
  context: PublicSceneContext
}
const update = shallowRef<SceneUpdate>()
const plan = shallowRef<ReturnType<typeof publicUpdatePlan>>()
const saving = ref(false)
const planning = ref(false)
const updateError = ref('')
const reviewedInstall = ref('')
const completedInstall = shallowRef<JsonObject>()
const changed = computed(() => !!update.value && !samePublicSceneContext(update.value.context, scene.value))
const impacts = computed(() => plan.value ? [
  { label: t.value.removed, ...plan.value.removed },
  { label: t.value.defaulted, ...plan.value.defaulted },
  { label: t.value.personalized, ...plan.value.personalized },
].filter(row => row.count) : [])
const scenePrompt = computed(() => {
  const target = update.value
  return target ? t.value.scenePrompt.replace('{name}', () => target.name)
    .replace('{version}', () => displayAssetRevision(target.version.pin.devRevision)) : ''
})

function canUpdate(card: AssetCard) {
  return available.value && card.update && !forCard(card) && !actionDisabled(card)
    && !update.value && (!card.target?.installed || !!scene.value)
}

function selectUpdate(card: AssetCard) {
  if (canUpdate(card)) select(card)
}

function updateTarget(target: SceneUpdate) {
  const { assetId, devRevision, hash } = target.version.pin
  return { ...target.context, id: assetId, targetPin: { assetId, devRevision, hash } }
}

async function openUpdate(name: string, version: PublicAssetVersion) {
  if (!props.active || props.busy || planning.value || saving.value || !scene.value || !version.updateAvailable) return
  const target = { name, version, context: scene.value }
  update.value = target
  plan.value = undefined
  updateError.value = ''
  planning.value = true
  emit('modal', true)
  try {
    const result = await props.submit({ action: 'asset.planUpdateAll', ...updateTarget(target) })
    if (update.value !== target) return
    plan.value = publicUpdatePlan(result, target.context, target.version.pin)
    if (!plan.value) updateError.value = t.value.sceneFailed
  } finally {
    planning.value = false
  }
}

function closeUpdate() {
  if (saving.value || planning.value) return
  update.value = undefined
  plan.value = undefined
  emit('modal', false)
}

function reviewChanges() {
  const target = update.value
  const current = scene.value
  if (!target || !current || target.context.sceneId !== current.sceneId
    || String(target.context.targetEpoch) !== String(current.targetEpoch)) return closeUpdate()
  const version = rawCards.value.flatMap(card => card.versions).find(version => sameLibraryVersion(version, target.version))
  if (!version?.updateAvailable) return closeUpdate()
  void openUpdate(target.name, version)
}

async function applyUpdate() {
  const target = update.value
  if (!target || !plan.value || changed.value || planning.value || saving.value || props.busy) return
  saving.value = true
  try {
    const result = await props.submit({ action: 'asset.updateAll', ...updateTarget(target), planToken: plan.value.token })
    if (Number(result.hresult ?? -1) >= 0 && result.durable === true) {
      update.value = undefined
      plan.value = undefined
      emit('modal', false)
      showPreferenceFeedback(t.value.sceneUpdated, 'success')
    } else {
      plan.value = undefined
      updateError.value = result.status === 'stale' ? t.value.sceneChanged : t.value.sceneFailed
    }
  } finally {
    saving.value = false
  }
}

watch(() => catalog.value?.operation, (value) => {
  if (value?.action === 'asset.installPublished' && value.terminal === true && value.status === 'completed'
    && value.durable === true && value.recommended !== true && value.presetDependency !== true
    && reviewedInstall.value !== value.requestId) completedInstall.value = value
}, { immediate: true })
watch([() => props.active, () => props.busy, update, completedInstall, scene, rawCards], () => {
  const value = completedInstall.value
  if (props.kind !== 'asset' || !props.active || props.busy || update.value || !scene.value || !value) return
  if (scene.value.sceneId !== value.sceneId || String(scene.value.targetEpoch) !== String(value.sceneEpoch)) {
    reviewedInstall.value = value.requestId
    completedInstall.value = undefined
    return
  }
  const matching = rawCards.value.flatMap(card => card.versions.map(version => ({ name: card.name, version })))
    .find(({ version }) => matchesIdentity(value, version.identity))
  if (!matching?.version.installed) return
  reviewedInstall.value = value.requestId
  completedInstall.value = undefined
  if (matching.version.updateAvailable) void openUpdate(matching.name, matching.version)
}, { flush: 'post' })

const publishedPreviews = usePublicThumbnails()
const vPublishedPreview = publishedPreviews?.observe ?? {}

let stopNative: (() => void) | undefined
onMounted(() => {
  stopNative = listenNativeMessages(({ data }) => {
    if (data?.kind === 'publicContentProgress' && data.operation?.requestId === catalog.value?.operation?.requestId)
      progress.value = data.operation
  })
})
onBeforeUnmount(() => {
  stopNative?.()
  if (update.value) emit('modal', false)
})
</script>

<template>
  <section v-if="kind === 'preset' && recommended" class="public-assets-notice recommended-install" role="status">
    <span>{{ t.recommendedTitle }} · {{ recommendedLabel }}<template v-if="recommendedPercent !== undefined"> {{ recommendedPercent }}%</template></span>
    <AProgress v-if="recommendedPercent !== undefined" class="recommended-progress" size="small" :percent="recommendedPercent"
      :show-info="false"
      status="active" :aria-label="recommendedLabel" />
    <AButton v-if="recommended.terminal === false" class="recommended-cancel" size="small" :disabled="!recommended.cancelable || cancellation === recommended.requestId"
      @click="cancelInstall(recommended)">{{ cancellation === recommended.requestId ? t.cancelling : t.cancel }}</AButton>
  </section>
  <p v-if="!connected || catalogLoading" class="m-0 text-sm text-color-3" role="status">{{ copy.loading }}</p>
  <p v-else-if="catalog?.enabled !== true" class="m-0 text-sm text-color-3" role="status">{{ copy.unavailable }}</p>
  <div v-if="catalogFailed" class="public-assets-notice" role="status">
    <span>{{ catalogNotice }} <code v-if="catalogCode">[{{ catalogCode }}]</code>
      <template v-if="catalogGeneration"> · {{ locale === 'ko-KR' ? '카탈로그 세대' : 'Catalog generation' }} {{ catalogGeneration }}</template>
    </span>
    <AButton v-if="!catalogDamaged" size="small" :disabled="contentBusy" @click="submitContent('content.refresh')">{{ t.retry }}</AButton>
  </div>
  <p v-if="catalog?.enabled && !catalogLoading && !catalogFailed && !cards.length" class="m-0 text-sm text-color-3" role="status">
    {{ copy.empty }}
  </p>
  <p v-if="previewOnly && cards.length" class="m-0 text-sm text-color-3" role="status">{{ t.previewOnly }}</p>
  <ul v-if="cards.length" class="preview-card-grid">
    <ScenePreviewCard v-for="card in cards" :key="card.key" :name="card.name"
      :class="{ 'public-asset-card-with-status': forCard(card) || card.installed }"
      :action-label="previewOnly ? undefined : actionLabel(card)"
      :action-icon="downloadHint(card) ? 'i-solar:download-minimalistic-linear' : undefined"
      :action-disabled="actionDisabled(card)" @activate="select(card)">
      <template v-if="card.kind === 'asset' && !previewOnly" #actions>
        <ADropdown :trigger="['click']">
          <AButton class="preference-icon-action" size="small" type="text" aria-haspopup="menu"
            :aria-label="`${t.more} · ${card.name}`" :title="t.more">
            <template #icon><span aria-hidden="true" class="ui-icon i-lucide:ellipsis" /></template>
          </AButton>
          <template #overlay>
            <AMenu>
              <AMenuItem key="release-notes" :disabled="!available || !card.release || !!releaseLinkRequest" @click="openReleaseNotes(card)">
                {{ t.releaseNotes }}
              </AMenuItem>
              <AMenuItem key="update" :disabled="!canUpdate(card)" @click="selectUpdate(card)">{{ t.update }}</AMenuItem>
            </AMenu>
          </template>
        </ADropdown>
      </template>
      <template #preview>
        <div v-published-preview="card.key" class="preview-card-thumbnail">
          <img v-if="publishedPreviews?.image(card.key)" :src="publishedPreviews.image(card.key)" alt=""
            @error="publishedPreviews.reject(card.key, ($event.currentTarget as HTMLImageElement).getAttribute('src') ?? undefined)">
          <span v-else class="preview-symbol i-lucide:box" aria-hidden="true" />
          <div v-if="!previewOnly && (forCard(card) || card.installed || !card.target)" class="public-asset-overlay">
            <AProgress v-if="typeof forCard(card)?.overall === 'number'" type="circle" :size="66"
              :percent="forCard(card)?.overall" :stroke-width="8" stroke-color="#d8c3ff"
              trail-color="rgba(255,255,255,.35)" :aria-label="installPhaseLabel(forCard(card))"
              :format="percent => String(percent) + '%'" />
            <span v-else role="status">
              {{ forCard(card) ? installPhaseLabel(forCard(card)) : card.installed ? copy.installed : t.unavailableAsset }}
            </span>
          </div>
        </div>
      </template>
      <template #feedback>
        <p v-if="cancellation && cancellation === forCard(card)?.requestId" class="m-0 text-sm" role="status">
          {{ t.cancelling }}
        </p>
        <p v-if="failedCard(card) && !forCard(card)" class="m-0 text-sm" role="alert"
          :title="failedCard(card)?.code">{{ copy.installFailed }}</p>
      </template>
    </ScenePreviewCard>
  </ul>

  <AModal :open="!!update" :title="t.sceneTitle" :mask-closable="false" :closable="!planning && !saving" @cancel="closeUpdate">
    <template v-if="update">
      <p>{{ scenePrompt }}</p>
      <p v-if="planning" role="status">{{ t.planLoading }}</p>
      <p v-else-if="changed || updateError" role="alert">{{ changed ? t.sceneChanged : updateError }}</p>
      <ul v-else-if="impacts.length">
        <li v-for="row in impacts" :key="row.label">{{ row.label }} ({{ row.count }})<span v-if="row.names.length"> · {{ row.names.join(', ') }}</span></li>
      </ul>
    </template>
    <template #footer>
      <AButton :disabled="planning || saving" @click="closeUpdate">{{ t.cancel }}</AButton>
      <AButton v-if="!planning && (changed || !plan)" type="primary" :disabled="busy || saving" @click="reviewChanges">
        {{ t.planRetry }}
      </AButton>
      <AButton v-else type="primary" :loading="saving" :disabled="planning || busy || !plan" @click="applyUpdate">{{ t.apply }}</AButton>
    </template>
  </AModal>
</template>

<style scoped>
.public-assets-notice {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: var(--preference-action-gap, 8px);
  margin-bottom: 12px;
}

.recommended-install { flex-direction: column; align-items: stretch; }
.recommended-progress { max-width: 420px; }
.recommended-cancel { align-self: flex-end; max-width: 100%; }

.public-asset-overlay {
  position: absolute;
  inset: 0;
  display: grid;
  place-items: center;
  border-radius: inherit;
  background: rgba(0, 0, 0, .58);
  color: #fff;
  font-weight: 600;
  pointer-events: none;
  text-align: center;
  overflow-wrap: anywhere;
}

.public-asset-overlay :deep(.ant-progress-text) { color: #fff; }
.public-asset-card-with-status { --preview-action-hint-top: auto; --preview-action-hint-bottom: 6px; --preview-action-hint-y: 0%; }
</style>
