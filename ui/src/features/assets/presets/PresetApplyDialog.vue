<script setup lang="ts">
import { Button as AButton, Modal as AModal, Progress as AProgress } from 'ant-design-vue'
import { computed } from 'vue'

import type { PresetApplyPlan, PresetPlanPlacement, PresetPlanResource } from './presetPlan'

import { messages } from '../../../locale'
import { displayAssetRevision } from '../../settings/scene/assetSettings'
import { presetPlanAffectedPlacements, presetPlanCanApply, presetPlanInstallAssetIds } from './presetPlan'

const props = defineProps<{
  open: boolean
  targetName: string
  targetVersion?: string
  locale: keyof typeof messages
  plan: PresetApplyPlan | null
  stale: boolean
  targetAvailable: boolean
  error: string
  busy: boolean
  planning: boolean
  applying: boolean
  installing: boolean
  assetNames?: Readonly<Record<string, string>>
  needsPublicDependencies?: boolean
  publicApplyProgress?: number
  publicInstallCancelable?: boolean
}>()

const emit = defineEmits<{
  close: []
  confirm: []
  refresh: []
  install: []
  cancelInstall: []
}>()

const detail = {
  'ko-KR': {
    title: '‘{name}’ 프리셋을 불러올까요?',
    selectedVersion: '선택한 공개 개정',
    emptyWarning: '빈 프리셋입니다. 적용하면 기본 장면의 객체가 비워집니다. 객체 보관함과 하위 장면은 유지됩니다.',
    applyEmpty: '기본 장면 비우기',
    oneSkipped: '객체 1개를 건너뜁니다.',
    partialWarning: '적용할 수 있는 구성으로 현재 장면을 교체합니다.',
    confirmWarning: '현재 장면을 교체할 때 아래 변경 사항도 함께 적용됩니다.',
    applyWithChanges: '변경 사항과 함께 적용',
    dependencies: '설치할 수 있는 에셋',
    dependencyHelp: '필요한 .hudasset 파일을 설치하면 적용 계획을 다시 확인합니다.',
    publicDependencyHelp: '불러오기를 누르면 필요한 에셋을 먼저 설치합니다.',
    cancelInstall: '설치 취소',
    resources: '리소스 적용 결과',
    revisionSubstitution: '저장된 개정 대신 표시된 호환 개정을 사용합니다.',
    prefabSubstitution: '저장된 프리팹 대신 호환되는 대체 프리팹을 사용합니다.',
    objectWarning: '이 객체를 적용하는 데 문제가 있습니다.',
    resourceWarning: '이 리소스를 적용할 수 없습니다.',
    resourceUnsupported: '이 버전은 해당 리소스 설정을 지원하지 않습니다.',
    resourceTargetMissing: '선택한 에셋에서 이 리소스를 적용할 대상을 찾지 못했습니다.',
    resourceFallback: '리소스를 찾지 못해 에셋의 기본값을 사용합니다.',
    resourceRequired: '적용에 필요한 리소스를 찾지 못했습니다.',
    detailScenes: '하위 장면',
    localObjects: '장면 객체 {count}개를 불러옵니다.',
    objectLibraryItems: '객체 보관함 항목 {count}개를 확인해 병합합니다.',
    detailScenesApplied: '하위 장면 {count}개를 확인해 병합합니다.',
    skippedDetailReferences: '적용할 수 없는 하위 장면의 객체 및 열기 연결 {count}건을 건너뜁니다.',
    fallback: '대체 적용',
    unsupported: '지원하지 않음',
    image: '이미지',
    audio: '음원',
    font: '폰트',
  },
  'en-US': {
    title: 'Load “{name}”?',
    selectedVersion: 'Selected public revision',
    emptyWarning: 'This preset is empty. Applying it clears the main scene and keeps the object library and subscenes.',
    applyEmpty: 'Clear main scene',
    oneSkipped: 'One object will be skipped.',
    partialWarning: 'The available configuration will replace the current scene.',
    confirmWarning: 'Review the changes below before replacing the current scene.',
    applyWithChanges: 'Apply with changes',
    dependencies: 'Assets you can install',
    dependencyHelp: 'Install the required .hudasset files to check the apply plan again.',
    publicDependencyHelp: 'Loading the preset installs its required assets first.',
    cancelInstall: 'Cancel installation',
    resources: 'Resource results',
    revisionSubstitution: 'Uses a compatible revision in place of the saved revision.',
    prefabSubstitution: 'Uses a compatible replacement for the saved prefab.',
    objectWarning: 'This object has an apply warning.',
    resourceWarning: 'This resource could not be applied.',
    resourceUnsupported: 'This version does not support the resource setting.',
    resourceTargetMissing: 'The selected asset has no target for this resource.',
    resourceFallback: 'The resource is unavailable. The asset default will be used.',
    resourceRequired: 'A required resource could not be found.',
    detailScenes: 'Subscenes',
    localObjects: 'Scene objects to load ({count})',
    objectLibraryItems: 'Object library entries to merge ({count})',
    detailScenesApplied: 'Subscenes to merge ({count})',
    skippedDetailReferences: 'Unavailable objects or opening links to skip ({count})',
    fallback: 'Fallback',
    unsupported: 'Unsupported',
    image: 'Image',
    audio: 'Audio',
    font: 'Font',
  },
} as const

const t = computed(() => messages[props.locale])
const copy = computed(() => detail[props.locale])
const title = computed(() => props.targetName
  ? copy.value.title.replace('{name}', () => props.targetName)
  : t.value.applyTitle)
const currentPlan = computed(() => props.applying || (props.targetAvailable && !props.stale) ? props.plan : null)
const affectedPlacements = computed(() => presetPlanAffectedPlacements(currentPlan.value))
const remainingResources = computed(() => {
  const objectIds = new Set(affectedPlacements.value.map(placement => placement.placementId))
  return currentPlan.value?.resources.filter(resource => !resource.placementId || !objectIds.has(resource.placementId)) ?? []
})
const detailSceneMessages = computed(() => {
  const plan = currentPlan.value
  if (!plan) return []
  const result = []
  if (plan.applicableDetailScenes) result.push(copy.value.detailScenesApplied.replace('{count}', String(plan.applicableDetailScenes)))
  if (plan.skippedDetailReferences) result.push(copy.value.skippedDetailReferences.replace('{count}', String(plan.skippedDetailReferences)))
  return result
})
const hasPlanDetails = computed(() => affectedPlacements.value.length > 0 || detailSceneMessages.value.length > 0
  || remainingResources.value.length > 0)
const installAssetIds = computed(() => presetPlanInstallAssetIds(currentPlan.value))
const canInstall = computed(() => installAssetIds.value.length > 0)
const disabled = computed(() => props.busy || props.planning || props.applying || props.installing)
const closeBlocked = computed(() => props.applying || props.installing)
const buttonMode = computed(() => {
  if (!props.targetAvailable) return 'blocked'
  if (props.needsPublicDependencies && !props.stale) return 'apply'
  const plan = currentPlan.value
  if (!plan) return 'refresh'
  if (!presetPlanCanApply(plan)) return 'blocked'
  if (plan.intentionalEmpty) return 'empty'
  if (plan.skippedPlacements) return 'partial'
  if (plan.requiresConfirmation) return 'changes'
  return 'apply'
})
const buttonLabel = computed(() => {
  if (props.planning) return t.value.apply
  switch (buttonMode.value) {
    case 'refresh': return t.value.presetPlanAgain
    case 'empty': return copy.value.applyEmpty
    case 'partial': return t.value.presetPartialApply
    case 'changes': return hasPlanDetails.value ? copy.value.applyWithChanges : t.value.apply
    default: return t.value.apply
  }
})
const alertText = computed(() => {
  if (!props.open || props.applying || props.installing || props.planning) return ''
  if (!props.targetAvailable) return t.value.presetUnavailable
  if (props.stale) return t.value.presetPlanStale
  if (props.error) return props.error
  if (currentPlan.value && buttonMode.value === 'blocked') return t.value.presetErrors.PRESET_NOTHING_APPLICABLE
  return ''
})

function confirm() {
  if (disabled.value || buttonMode.value === 'blocked') return
  if (buttonMode.value === 'refresh') emit('refresh')
  else emit('confirm')
}

function close() {
  if (!closeBlocked.value) emit('close')
}

function install() {
  if (!disabled.value && canInstall.value) emit('install')
}

function placementReasons(placement: PresetPlanPlacement) {
  const notes: { text: string, code?: string }[] = []
  const reasons: Readonly<Partial<Record<string, string>>> = t.value.presetPlacementWarnings
  const code = placement.warningCode
  if (placement.status === 'skipped' || code || placement.message) {
    const knownReason = code && Object.hasOwn(reasons, code) ? reasons[code] : undefined
    const fallback = placement.status === 'skipped' ? t.value.presetObjectSkipped : copy.value.objectWarning
    notes.push({ text: knownReason || fallback, code })
  }
  if (placement.status === 'applicable') {
    if (placement.resolvedPrefabId) notes.push({ text: copy.value.prefabSubstitution })
    if (placement.selectedRevision !== placement.requiredRevision) notes.push({ text: copy.value.revisionSubstitution })
  }
  return notes
}

function resourceReason(resource: PresetPlanResource) {
  switch (resource.warningCode) {
    case 'PRESET_RESOURCE_UNSUPPORTED_TYPE': return copy.value.resourceUnsupported
    case 'PRESET_RESOURCE_TARGET_UNAVAILABLE': return copy.value.resourceTargetMissing
    case 'PRESET_RESOURCE_UNAVAILABLE': return resource.status === 'fallback' ? copy.value.resourceFallback : copy.value.resourceRequired
    default: return copy.value.resourceWarning
  }
}

function resourceType(type: string) {
  if (type === 'image' || type === 'audio' || type === 'font') return copy.value[type]
  return type
}

function assetName(id: string) {
  return props.assetNames && Object.hasOwn(props.assetNames, id) ? props.assetNames[id] || id : id
}
</script>

<template>
  <AModal
    centered
    class="hud-dialog"
    :closable="!closeBlocked"
    :get-container="false"
    :keyboard="!closeBlocked"
    :mask-closable="false"
    :open="open"
    :title="title"
    :width="640"
    @cancel="close"
  >
    <template #closeIcon>
      <span aria-hidden="true" class="ui-icon i-lucide:x" />
    </template>

    <p v-if="targetVersion" class="dialog-description">{{ copy.selectedVersion }} · <bdi>{{ targetVersion }}</bdi></p>
    <p class="replacement-warning">{{ t.applyText }}</p>
    <p v-if="currentPlan?.intentionalEmpty" class="replacement-warning">{{ copy.emptyWarning }}</p>
    <p v-if="alertText" class="error-text" role="alert">{{ alertText }}</p>
    <p v-if="planning" class="dialog-description" role="status">{{ t.presetPlanning }}</p>
    <AProgress v-if="publicApplyProgress !== undefined" :percent="publicApplyProgress"
      :aria-label="t.presetLoadingWithAssets" status="active" class="dialog-description" />

    <template v-if="currentPlan">
      <p v-if="currentPlan.applicableLocalObjects" class="dialog-description">
        {{ copy.localObjects.replace('{count}', String(currentPlan.applicableLocalObjects)) }}
      </p>
      <p v-if="currentPlan.applicableObjectLibraryItems" class="dialog-description">
        {{ copy.objectLibraryItems.replace('{count}', String(currentPlan.applicableObjectLibraryItems)) }}
      </p>
      <div v-if="currentPlan.skippedPlacements && presetPlanCanApply(currentPlan)" class="plan-changes">
        <strong>{{ currentPlan.skippedPlacements === 1 ? copy.oneSkipped : t.presetSkippedCount.replace('{count}', String(currentPlan.skippedPlacements)) }}</strong>
        <p>{{ copy.partialWarning }}</p>
      </div>
      <p v-else-if="buttonMode === 'changes' && hasPlanDetails" class="plan-changes">
        <strong>{{ copy.confirmWarning }}</strong>
      </p>

      <section v-if="affectedPlacements.length" class="plan-section">
        <h3>{{ t.presetPlanObjects }}</h3>
        <ul class="plan-objects">
          <li v-for="placement in affectedPlacements" :key="placement.placementId">
            <strong>{{ placement.name || t.unnamed }}</strong>
            <dl class="plan-versions">
              <div>
                <dt>{{ t.presetRequiredRevision }}</dt>
                <dd><bdi>{{ displayAssetRevision(placement.requiredRevision) }}</bdi></dd>
              </div>
              <div>
                <dt>{{ t.presetSelectedRevision }}</dt>
                <dd><bdi>{{ placement.selectedRevision ? displayAssetRevision(placement.selectedRevision) : t.presetNoRevision }}</bdi></dd>
              </div>
            </dl>
            <p v-for="reason in placementReasons(placement)" :key="reason.text">
              {{ reason.text }}
              <code v-if="reason.code">[{{ reason.code }}]</code>
            </p>
            <div v-for="(resource, index) in placement.resources" :key="index" class="plan-resource">
              <span>{{ resource.resourceName || t.unnamed }}</span>
              <span class="resource-status">{{ resourceType(resource.resourceType) }} · {{ copy[resource.status] }}</span>
              <span class="resource-message">{{ resourceReason(resource) }}</span>
              <code v-if="resource.warningCode">[{{ resource.warningCode }}]</code>
            </div>
          </li>
        </ul>
      </section>

      <section v-if="detailSceneMessages.length" class="plan-section">
        <h3>{{ copy.detailScenes }}</h3>
        <p v-for="message in detailSceneMessages" :key="message">{{ message }}</p>
      </section>

      <section v-if="remainingResources.length" class="plan-section">
        <h3>{{ copy.resources }}</h3>
        <ul>
          <li v-for="(resource, index) in remainingResources" :key="index">
            <strong>{{ resource.resourceName || t.unnamed }}</strong>
            <span class="resource-status">{{ resourceType(resource.resourceType) }} · {{ copy[resource.status] }}</span>
            <span class="resource-message">{{ resourceReason(resource) }}</span>
            <code v-if="resource.warningCode">[{{ resource.warningCode }}]</code>
          </li>
        </ul>
      </section>

      <section v-if="installAssetIds.length" class="plan-section">
        <h3>{{ copy.dependencies }}</h3>
        <ul>
          <li v-for="id in installAssetIds" :key="id">{{ assetName(id) }}</li>
        </ul>
        <p>{{ copy.dependencyHelp }}</p>
      </section>
    </template>

    <p v-if="needsPublicDependencies && !stale && publicApplyProgress === undefined" class="dialog-description">
      {{ copy.publicDependencyHelp }}
    </p>

    <template #footer>
      <div class="preference-dialog-actions">
        <AButton v-if="publicInstallCancelable" @click="emit('cancelInstall')">{{ copy.cancelInstall }}</AButton>
        <AButton
          v-if="canInstall"
          :disabled="disabled"
          :loading="installing"
          @click="install"
        >
          {{ t.installAsset }}
        </AButton>
        <AButton :disabled="closeBlocked" @click="close">{{ t.cancel }}</AButton>
        <AButton
          :danger="buttonMode === 'empty'"
          :disabled="disabled || buttonMode === 'blocked'"
          :loading="applying"
          type="primary"
          @click="confirm"
        >
          {{ buttonLabel }}
        </AButton>
      </div>
    </template>
  </AModal>
</template>

<style scoped>
.replacement-warning {
  margin: 0 0 16px;
  color: var(--ant-color-primary-text);
}

.plan-changes {
  margin: 0 0 12px;
}

.plan-changes p,
.plan-section p {
  margin: 4px 0 0;
  color: var(--ant-color-text-secondary);
}

.plan-section .plan-objects {
  padding: 0;
  border: 1px solid var(--border);
  border-radius: 8px;
  list-style: none;
  font-size: 13px;
}

.plan-objects > li {
  padding: 8px 12px;
}

.plan-section .plan-objects > li + li {
  margin: 0;
  border-block-start: 1px solid var(--border);
}

.plan-versions {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(min(100%, 10rem), 1fr));
  gap: 4px 16px;
  margin: 4px 0;
}

.plan-versions dt {
  overflow-wrap: normal;
  word-break: keep-all;
  color: var(--ant-color-text-secondary);
}

.plan-versions dd {
  margin: 0;
}

.plan-resource {
  margin-block-start: 8px;
}

.plan-section code,
.resource-message {
  display: block;
  color: var(--ant-color-text-secondary);
}

.plan-section code {
  font-size: 11px;
}

.plan-section {
  margin-top: 16px;
  overflow-wrap: anywhere;
}

.plan-section h3 {
  margin: 0 0 4px;
  font-size: 14px;
  font-weight: 600;
}

.plan-section ul {
  margin: 0;
  padding-inline-start: 20px;
}

.plan-section li + li {
  margin-top: 4px;
}

.resource-status {
  margin-inline-start: 8px;
  color: var(--ant-color-text-secondary);
}
</style>
