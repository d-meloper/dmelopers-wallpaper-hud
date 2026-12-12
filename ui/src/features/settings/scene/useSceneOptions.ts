import type { JsonObject } from '../../../bridge'

import { computed } from 'vue'

import { useInteractiveUserEdit } from '../../../composables/useInteractiveUserEdit'

export interface SceneAssetRow {
  assetId: string
  name: string
  devRevision: string
  builtinAppVersion?: string
  thumbnail?: string
  optionTarget?: { instanceId: string }
}

export function readSceneAssets(rows: unknown): SceneAssetRow[] {
  if (!Array.isArray(rows)) return []
  return rows.flatMap((row: JsonObject) => {
    if (typeof row?.assetId !== 'string' || typeof row.name !== 'string' || typeof row.devRevision !== 'string') return []
    const { assetId, name, devRevision } = row
    const instanceId = row.optionTarget?.instanceId
    return [{ assetId, name, devRevision,
      ...(typeof row.builtinAppVersion === 'string' ? { builtinAppVersion: row.builtinAppVersion } : {}),
      ...(typeof instanceId === 'string' && instanceId.length > 0 ? { optionTarget: { instanceId } } : {}),
    }]
  })
}

export function useSceneOptions(model: () => JsonObject) {
  const interactive = useInteractiveUserEdit(model)
  const blocked = computed(() => {
    const snapshot = model()
    return snapshot.busy === true || snapshot.scene?.writable === false
      || !snapshot.scene?.sceneId || !snapshot.userEdit?.bindingToken || !interactive.supported.value
  })

  const nativeAssets = computed(() => model().sceneAssets)
  const sceneAssets = computed(() => readSceneAssets(nativeAssets.value))
  const nativeInstances = computed(() => model().userEdit?.instances)
  const instances = computed(() => {
    const entries = nativeInstances.value
    if (!Array.isArray(entries)) return []

    const byId = new Map<string, JsonObject>(entries
      .filter(entry => typeof entry?.instanceId === 'string')
      .map(entry => [entry.instanceId, entry]))
    return sceneAssets.value.flatMap(({ assetId, name, optionTarget }) => {
      if (!optionTarget) return []
      const { instanceId } = optionTarget
      const instance = byId.get(instanceId)
      if (instance?.assetId !== assetId || !Array.isArray(instance.controls)) return []
      const controls = instance.controls.filter((control: JsonObject) =>
        control?.sceneOption === true && typeof control.id === 'string' && !!control.id,
      ) as JsonObject[]
      return controls.length ? [{ assetId, instanceId, name, controls }] : []
    })
  })

  const pending = (instanceId: string, control: JsonObject) => control.kind === 'boolean'
    && !Object.is(interactive.value(instanceId, control), control.value)

  const optionGroups = computed(() => instances.value.map(({ assetId, instanceId, name, controls }) => ({
    assetId,
    instanceId,
    label: name,
    options: controls.map(control => ({
      id: control.id,
      label: control.label || control.id,
      kind: control.kind,
      value: control.value,
      description: control.disabled && control.reason ? control.reason : control.description,
      disabled: blocked.value || control.disabled === true,
      pending: pending(instanceId, control),
    })),
  })))

  function change(instanceId: string, controlId: string, value: boolean) {
    if (blocked.value) return
    const control = instances.value.find(instance => instance.instanceId === instanceId)
      ?.controls.find(entry => entry.id === controlId)
    if (!control || control.kind !== 'boolean' || control.disabled
      || typeof control.value !== 'boolean' || pending(instanceId, control)) return
    interactive.set(instanceId, control, value)
  }

  const retryable = computed(() => !blocked.value && interactive.phase.value === 'error')
  function retry() {
    if (retryable.value) interactive.retry()
  }

  return { sceneAssets, optionGroups, receive: interactive.receive, change, retry,
    saving: interactive.saving, error: interactive.error, retryable }
}
