import type { Ref } from 'vue'
import type { JsonObject } from '../../../bridge'
import type { PresetApplyPlan } from './presetPlan'

import { computed, onScopeDispose, ref, shallowRef, watch } from 'vue'

import { showPreferenceFeedback } from '@/components/preference-feedback'
import { listenNativeMessages, requestId, sceneRequestContext, send } from '../../../bridge'
import { exactPresetRevision, presetPlanCanApply, presetPlanInstallAssetIds, readPresetApplyPlan, readPublicPresetDependencies } from './presetPlan'

interface PresetDialogContext {
  action: string
  reference: ReturnType<typeof presetReference>
  targetName: string
  exactRevision?: boolean
}

interface PresetApplyOptions {
  model: () => JsonObject
  dialog: () => PresetDialogContext | null
  presets: () => readonly JsonObject[]
  busy: () => boolean
  sceneChanged: () => boolean
  pendingAction: () => string | undefined
  error: Ref<string>
  formatFailure: (operation: JsonObject, kind?: 'dependency') => string
  unavailablePlanMessage: () => string
  onApplied: (skipped: number) => void
  sendCommand: (action: 'preset.planApply' | 'preset.apply' | 'asset.importLocal', properties: JsonObject) => void
}

export function presetReference(model: JsonObject, target?: JsonObject) {
  const { sceneId, expectedGeneration } = sceneRequestContext(model)
  return { sceneId, expectedGeneration, targetEpoch: model.scene?.epoch,
    id: target?.id, devRevision: target?.devRevision, hash: target?.hash }
}

export function presetCommandTarget(current: Pick<PresetDialogContext, 'reference'>) {
  const { id, devRevision, sceneId, expectedGeneration } = current.reference
  return { id, devRevision, sceneId, expectedGeneration, selection: [] }
}

export function usePresetApply(options: PresetApplyOptions) {
  const presetPlan = ref<PresetApplyPlan | null>(null)
  const needsPublicDependencies = ref(false)
  const publicApply = shallowRef<{ id: string, dialog: PresetDialogContext }>()
  const progressSample = shallowRef<JsonObject>()
  const pendingCancel = shallowRef<{ stepId?: string }>()
  const presetApplying = computed(() => !!publicApply.value || options.pendingAction() === 'preset.apply')
  const presetPlanning = computed(() => options.pendingAction() === 'preset.planApply')
  const presetInstalling = computed(() => options.pendingAction() === 'asset.importLocal')
  const publicApplyOperation = computed(() => {
    const active = options.model().publicCatalog?.operation
    return active?.requestId === publicApply.value?.id ? active : undefined
  })
  const publicApplyProgress = computed(() => publicApply.value
    ? Math.max(publicApplyOperation.value?.overall ?? 0, progressSample.value?.overall ?? 0) : undefined)
  const publicInstallCancelable = computed(() => {
    const operation = publicApplyOperation.value
    return !!publicApply.value && operation?.cancelable === true && operation.cancelRequested !== true
      && (!pendingCancel.value || pendingCancel.value.stepId !== operation.presetStepId)
  })
  const stopProgress = listenNativeMessages(({ data }) => {
    if (publicApply.value && data?.kind === 'publicContentProgress' && data.operation?.requestId === publicApply.value.id
      && !publicApplyOperation.value?.terminal && (data.operation.overall ?? 0) >= (progressSample.value?.overall ?? 0))
      progressSample.value = data.operation
  })
  onScopeDispose(() => stopProgress?.())
  const presetTarget = computed(() => {
    const current = options.dialog()
    const card = options.presets().find(item => item.id === current?.reference.id)
    return current?.exactRevision ? exactPresetRevision(card, current.reference) : card
  })
  const presetPlanStale = computed(() => {
    if (options.sceneChanged()) return true
    const current = options.dialog()
    if (current?.action !== 'preset.apply') return false
    const target = presetTarget.value
    if (current.exactRevision && !target) return true
    return !!(target && (target.devRevision !== current.reference.devRevision || target.hash !== current.reference.hash))
  })

  function resetPresetPlan() {
    presetPlan.value = null
    needsPublicDependencies.value = false
  }

  function requestPresetPlan(current: PresetDialogContext, refresh = false) {
    const target = presetTarget.value
    if (!target || (presetPlanStale.value && !refresh)) return
    if (refresh) {
      current.reference = presetReference(options.model(), target)
      current.targetName = String(target.name || '')
    }
    resetPresetPlan()
    options.error.value = ''
    options.sendCommand('preset.planApply', presetCommandTarget(current))
  }

  function confirmPresetApply() {
    const current = options.dialog()
    if (current?.action !== 'preset.apply' || options.busy() || presetApplying.value || presetPlanStale.value) return
    if (needsPublicDependencies.value) {
      if (options.model().publicCatalog?.enabled !== true) return
      const id = requestId()
      publicApply.value = { id, dialog: current }
      progressSample.value = undefined
      pendingCancel.value = undefined
      options.error.value = ''
      send({ action: 'preset.applyWithDependencies', ...presetCommandTarget(current),
        targetEpoch: current.reference.targetEpoch, hash: current.reference.hash, requestId: id })
      return
    }
    if (!presetPlan.value || !presetPlanCanApply(presetPlan.value)) return
    options.error.value = ''
    options.sendCommand('preset.apply', { ...presetCommandTarget(current), planToken: presetPlan.value.planToken })
  }

  function refreshPresetPlan() {
    const current = options.dialog()
    if (current?.action === 'preset.apply' && !options.busy()) requestPresetPlan(current, true)
  }

  function installPresetAsset() {
    const dialog = options.dialog()
    if (dialog?.action !== 'preset.apply' || options.busy() || presetInstalling.value || presetPlanStale.value) return
    if (!presetPlanInstallAssetIds(presetPlan.value).length) return
    resetPresetPlan()
    options.error.value = ''
    options.sendCommand('asset.importLocal', { ...sceneRequestContext(options.model()), catalogOnly: true })
  }

  function cancelPresetAssetInstall() {
    if (!publicApply.value || !publicInstallCancelable.value) return
    pendingCancel.value = { stepId: publicApplyOperation.value?.presetStepId }
    send({ action: 'content.cancel', targetRequestId: publicApply.value.id })
  }

  watch(() => options.model(), (model) => {
    const pending = publicApply.value
    if (!pending) return
    const receipt = [model.publicCatalog?.rejection, model.publicCatalog?.operation, model.operation]
      .find(row => row?.requestId === pending.id && row.action === 'preset.applyWithDependencies' && row.terminal === true)
    if (!receipt) return
    publicApply.value = undefined
    progressSample.value = undefined
    pendingCancel.value = undefined
    if (options.dialog() !== pending.dialog) return
    if (receipt.status === 'completed' && receipt.durable === true) {
      const skipped = readPresetApplyPlan(receipt.diagnostics ?? [])?.skippedPlacements ?? 0
      options.onApplied(skipped)
    } else if (receipt.status === 'confirmation_required' && !presetPlanStale.value) {
      needsPublicDependencies.value = false
      receivePresetPlan(receipt.diagnostics ?? [])
    } else if (receipt.status !== 'canceled') {
      options.error.value = options.formatFailure(receipt, receipt.errorCode === 'STATE_CHANGED' ? undefined : 'dependency')
    }
  })

  function receivePresetPlan(diagnostics: JsonObject[]) {
    presetPlan.value = readPresetApplyPlan(diagnostics)
    if (!presetPlan.value) {
      options.error.value = options.unavailablePlanMessage()
    } else if (!presetPlanCanApply(presetPlan.value)) {
      options.error.value = options.formatFailure({ errorCode: 'PRESET_NOTHING_APPLICABLE' })
    }
  }

  function receivePresetOperation(action: 'preset.planApply' | 'preset.apply', operation: JsonObject) {
    if (options.dialog()?.action !== 'preset.apply') return
    const diagnostics: JsonObject[] = Array.isArray(operation.diagnostics) ? operation.diagnostics : []
    if (action === 'preset.planApply') {
      if (Number(operation.hresult ?? -1) < 0) {
        needsPublicDependencies.value = operation.errorCode === 'PRESET_PUBLIC_DEPENDENCY_MISSING'
          && options.model().publicCatalog?.enabled === true && readPublicPresetDependencies(diagnostics).length > 0
        if (!needsPublicDependencies.value) options.error.value = options.formatFailure(operation)
      }
      else receivePresetPlan(diagnostics)
      return
    }
    if (Number(operation.hresult ?? -1) < 0 || operation.durable !== true) {
      if (operation.status === 'canceled') return
      const failure = options.formatFailure(operation)
      if (['PRESET_PLAN_CHANGED', 'PRESET_CONFIRM_REQUIRED', 'PRESET_NOTHING_APPLICABLE'].includes(operation.errorCode)) {
        options.error.value = failure
        const updated = readPresetApplyPlan(diagnostics)
        presetPlan.value = operation.errorCode === 'PRESET_PLAN_CHANGED' && updated?.planToken === presetPlan.value?.planToken
          ? null : updated
      } else if (operation.errorCode === 'PRESET_PLAN_INVALID') {
        resetPresetPlan()
        options.error.value = failure
      } else showPreferenceFeedback(failure, 'error')
      return
    }
    const skipped = readPresetApplyPlan(diagnostics)?.skippedPlacements ?? presetPlan.value?.skippedPlacements ?? 0
    options.onApplied(skipped)
  }

  function receivePresetAssetInstall(current: PresetDialogContext, operation: JsonObject) {
    if (Number(operation.hresult ?? -1) >= 0 && operation.durable === true) requestPresetPlan(current, true)
    else if (operation.status !== 'canceled') showPreferenceFeedback(options.formatFailure(operation, 'dependency'), 'error')
  }

  return {
    presetPlan, presetTarget, presetPlanStale, presetApplying, presetPlanning, presetInstalling, needsPublicDependencies,
    publicApplyProgress, publicInstallCancelable,
    resetPresetPlan, requestPresetPlan, confirmPresetApply, refreshPresetPlan, installPresetAsset,
    receivePresetOperation, receivePresetAssetInstall, cancelPresetAssetInstall,
  }
}
