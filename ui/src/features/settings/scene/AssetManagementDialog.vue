<script setup lang="ts">
import { Button as AButton, Modal as AModal } from 'ant-design-vue'
import { computed, ref, shallowRef, watch } from 'vue'

import type { JsonObject } from '../../../bridge'
import type { messages } from '../../../locale'
import type { AssetDeleteCommand, AssetDeletePlan, AssetDialogTarget } from './assetSettings'
import { showPreferenceFeedback } from '@/components/preference-feedback'
import { assetVersion, readAssetDeletePlan } from './assetSettings'

const props = defineProps<{
  target?: AssetDialogTarget
  name: string
  labels: (typeof messages)[keyof typeof messages]['assetPageLabels']
  scope?: string
  blocked?: boolean
  submit: (command: AssetDeleteCommand) => Promise<JsonObject>
}>()
const emit = defineEmits<{ close: [deleted?: boolean], afterClose: [] }>()

const plan = shallowRef<AssetDeletePlan>()
const pending = ref<AssetDeleteCommand['action']>()
const planChanged = ref(false)
let planScope: string | undefined
const deleting = computed(() => props.target?.action === 'delete')
const stale = computed(() => !!plan.value && planScope !== props.scope)
const settledPlan = computed(() => plan.value && !stale.value ? plan.value : undefined)
const canConfirm = computed(() => !props.blocked && !pending.value && settledPlan.value?.canApply === true)

function readFailure(operation: JsonObject) {
  if (operation.errorCode === 'ASSET_PERMANENT_DELETE_RESOURCE_IN_USE')
    return `${props.labels.deleteResourceInUse} [${operation.errorCode}]`
  return typeof operation.message === 'string' ? operation.message.trim() || props.labels.deleteFailed : props.labels.deleteFailed
}

async function requestPlan(changed = false) {
  const target = props.target
  const scope = props.scope
  if (target?.action !== 'delete' || props.blocked || !scope || pending.value) return
  plan.value = undefined
  planChanged.value = false
  pending.value = 'asset.planDeletePermanently'
  try {
    const operation = await props.submit({ action: 'asset.planDeletePermanently', id: target.asset.assetId })
    if (props.target !== target) return
    planScope = scope
    plan.value = readAssetDeletePlan(operation.diagnostics, target.asset.assetId)
    if (!plan.value || (Number(operation.hresult ?? -1) < 0 && plan.value.canApply)) {
      plan.value = undefined
      showPreferenceFeedback(readFailure(operation), 'error')
    }
    else planChanged.value = changed
  } catch {
    if (props.target === target) showPreferenceFeedback(props.labels.deleteFailed, 'error')
  } finally {
    if (props.target === target) pending.value = undefined
  }
}

async function confirmDelete() {
  const target = props.target
  const token = settledPlan.value?.token
  if (target?.action !== 'delete' || !token || !canConfirm.value) return
  const scope = props.scope
  let reviewAgain = false
  planChanged.value = false
  pending.value = 'asset.deletePermanently'
  try {
    const operation = await props.submit({ action: 'asset.deletePermanently', id: target.asset.assetId, planToken: token })
    if (props.target !== target) return
    if (Number(operation.hresult ?? -1) >= 0 && operation.durable === true) {
      pending.value = undefined
      emit('close', true)
      return
    }
    const updated = readAssetDeletePlan(operation.diagnostics, target.asset.assetId)
    if (updated && (!updated.canApply || updated.token !== token)) {
      planScope = scope
      plan.value = updated
      planChanged.value = true
    } else {
      plan.value = undefined
      reviewAgain = operation.errorCode === 'ASSET_PERMANENT_DELETE_PLAN_CHANGED'
      if (!reviewAgain) showPreferenceFeedback(readFailure(operation), 'error')
    }
  } catch {
    if (props.target === target) {
      plan.value = undefined
      showPreferenceFeedback(props.labels.deleteFailed, 'error')
    }
  } finally {
    if (props.target === target) pending.value = undefined
  }
  if (reviewAgain && props.target === target) await requestPlan(true)
}

function closeDialog() {
  if (!pending.value) emit('close')
}

watch(() => props.target, (target) => {
  plan.value = undefined
  planScope = undefined
  pending.value = undefined
  planChanged.value = false
  if (target?.action === 'delete') void requestPlan()
})
</script>

<template>
  <AModal :open="!!target" :title="deleting ? labels.deleteAsset : labels.assetInfo" centered class="hud-dialog"
    :get-container="false" :mask-closable="false" :closable="!pending" :keyboard="!pending"
    :focus-trigger-after-close="false" :after-close="() => emit('afterClose')" @cancel="closeDialog">
    <template #closeIcon><span aria-hidden="true" class="ui-icon i-lucide:x" /></template>
    <div v-if="target" class="asset-dialog-content">
      <p class="dialog-target text-color-1">{{ settledPlan?.name || name }}</p>
      <dl v-if="!deleting" class="m-0 asset-information">
        <dt class="text-color-2">{{ labels.version }}</dt>
        <dd class="m-0"><bdi>{{ assetVersion(target.asset) }}</bdi></dd>
      </dl>
      <template v-else>
        <p v-if="pending === 'asset.planDeletePermanently'" class="m-0 text-color-2" role="status">{{ labels.planningDelete }}</p>
        <p v-if="planChanged || stale" class="m-0 asset-delete-alert" role="alert">{{ labels.deleteChanged }}</p>
        <p v-if="settledPlan?.blockers.length" class="m-0" role="status">
          {{ settledPlan.blockers.some(entry => entry.kind === 'current-object') ? labels.deleteSceneInUse : labels.deleteBlocked }}
        </p>
        <p v-else-if="settledPlan" class="m-0 asset-delete-alert font-medium">{{ labels.irreversibleDelete }}</p>
      </template>
    </div>
    <template #footer>
      <div class="preference-dialog-actions">
        <AButton :disabled="!!pending" @click="closeDialog">{{ deleting ? labels.cancel : labels.close }}</AButton>
        <AButton v-if="deleting && (stale || !settledPlan)" :disabled="blocked || !scope || !!pending"
          @click="requestPlan()">{{ labels.checkDelete }}</AButton>
        <AButton v-else-if="deleting && settledPlan?.canApply" type="primary" danger :disabled="!canConfirm" :loading="pending === 'asset.deletePermanently'"
          @click="confirmDelete">{{ labels.confirmDelete }}</AButton>
      </div>
    </template>
  </AModal>
</template>

<style scoped>
.asset-dialog-content { display: grid; gap: 12px; }
.asset-information { display: grid; grid-template-columns: auto minmax(0, 1fr); gap: 8px; }
.asset-delete-alert { color: var(--ant-color-error); }
</style>
