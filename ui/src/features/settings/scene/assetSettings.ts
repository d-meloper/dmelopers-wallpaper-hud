import type { JsonObject } from '../../../bridge'
import type { SceneAssetRow } from './useSceneOptions'

export type AssetDialogTarget = { action: 'info' | 'delete', asset: SceneAssetRow }
export type AssetDeleteCommand = { action: 'asset.planDeletePermanently', id: string }
  | { action: 'asset.deletePermanently', id: string, planToken: string }

export interface AssetDeletePlan {
  name: string
  token?: string
  canApply: boolean
  blockers: { kind: string, id: string, name: string }[]
}

export function readInstalledAssets(rows: unknown): SceneAssetRow[] {
  if (!Array.isArray(rows)) return []
  return rows.flatMap((asset: JsonObject) => {
    if (typeof asset?.id !== 'string' || typeof asset.name !== 'string') return []
    const latest = Array.isArray(asset.revisions)
      ? asset.revisions.find((entry: JsonObject) => entry?.revision === asset.latestRevision) : undefined
    const devRevision = asset.devRevision ?? latest?.devRevision
    if (typeof devRevision !== 'string') return []
    const builtinAppVersion = latest?.builtinAppVersion
    const thumbnail = asset.thumbnail || latest?.thumbnail
    return [{ assetId: asset.id, name: asset.name, devRevision,
      ...(typeof builtinAppVersion === 'string' ? { builtinAppVersion } : {}),
      ...(typeof thumbnail === 'string' && thumbnail.startsWith('data:image/png;base64,') ? { thumbnail } : {}) }]
  })
}

export function displayAssetRevision(devRevision: string) {
  const match = /^(r[1-9]\d*)\.dev\.(\d+)$/.exec(devRevision)
  if (!match) return devRevision
  // The public revision range is reserved by the content contract.
  const revision = Number(match[2])
  return revision >= 500001 && revision <= 1000000 ? match[1] : devRevision
}

export function assetVersion(asset: SceneAssetRow) {
  return asset.builtinAppVersion || displayAssetRevision(asset.devRevision)
}

export function readAssetDeletePlan(diagnostics: unknown, id: string): AssetDeletePlan | undefined {
  if (!Array.isArray(diagnostics)) return
  const plan = diagnostics.find(row => row?.kind === 'asset-permanent-delete-plan' && row.id === id)
  if (typeof plan?.name !== 'string' || !Array.isArray(plan.blockers) || !Array.isArray(plan.resources)
    || !Array.isArray(plan.objects) || typeof plan.canApply !== 'boolean') return
  if (!plan.blockers.every((row: JsonObject) => typeof row?.kind === 'string' && typeof row.id === 'string'
    && typeof row.name === 'string') || !plan.resources.every((row: JsonObject) => typeof row?.kind === 'string'
    && typeof row.name === 'string') || !plan.objects.every((row: JsonObject) => (typeof row?.id === 'string'
      || Number.isSafeInteger(row?.id)) && typeof row.name === 'string')) return
  const token = typeof plan.planToken === 'string' && plan.planToken ? plan.planToken : undefined
  return { name: plan.name, token, canApply: plan.canApply && !!token && !plan.blockers.length,
    blockers: plan.blockers }
}
