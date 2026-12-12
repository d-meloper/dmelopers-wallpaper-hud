import type { JsonObject } from '../../../bridge'

export function exactPresetRevision(card: JsonObject | undefined, reference: { id: unknown, devRevision: unknown, hash: unknown }): JsonObject | undefined {
  if (!card || card.id !== reference.id || typeof reference.devRevision !== 'string' || !reference.devRevision
    || typeof reference.hash !== 'string' || !reference.hash || !Array.isArray(card.revisions)) return undefined
  const revision = card.revisions.find(row => row?.devRevision === reference.devRevision && row.hash === reference.hash)
  return revision && { ...card, devRevision: reference.devRevision, hash: reference.hash }
}

export interface PresetPlanPlacement {
  placementId: string
  name: string
  assetId: string
  requiredRevision: string
  selectedRevision: string | null
  status: 'applicable' | 'skipped'
  resolvedPrefabId?: string
  warningCode?: string
  message?: string
}

export interface PresetPlanResource {
  placementId?: string
  assetId: string
  resourceType: string
  resourceName: string
  status: 'fallback' | 'unsupported'
  warningCode: string
  message: string
}

export interface PublicPresetDependency {
  publisherId: string
  packageId: string
  packageVersion: string
  packageRevision: number
  assetId: string
  devRevision: string
  hash: string
}

export function readPublicPresetDependencies(diagnostics: JsonObject[]): PublicPresetDependency[] {
  return diagnostics.flatMap((row) => {
    if (row?.kind !== 'preset-public-dependency' || row.status !== 'missing') return []
    const { publisherId, packageId, packageVersion, revision, assetId, devRevision, hash } = row
    if (![publisherId, packageId, packageVersion, assetId, devRevision, hash].every(value => typeof value === 'string' && value)
      || !Number.isSafeInteger(revision) || revision < 500001 || revision > 1000000) return []
    return [{ publisherId, packageId, packageVersion, packageRevision: revision, assetId, devRevision, hash }]
  })
}

export interface PresetApplyPlan {
  planToken: string
  applicablePlacements: number
  skippedPlacements: number
  applicableLocalObjects: number
  applicableObjectLibraryItems: number
  applicableDetailScenes: number
  skippedDetailReferences: number
  intentionalEmpty: boolean
  requiresConfirmation: boolean
  placements: PresetPlanPlacement[]
  resources: PresetPlanResource[]
}

function isPlacement(entry: JsonObject): entry is PresetPlanPlacement {
  return typeof entry.placementId === 'string' && !!entry.placementId
    && typeof entry.name === 'string'
    && typeof entry.assetId === 'string'
    && typeof entry.requiredRevision === 'string'
    && (typeof entry.selectedRevision === 'string' || entry.selectedRevision === null)
    && (entry.status === 'skipped' || (entry.status === 'applicable' && !!entry.selectedRevision))
    && (entry.resolvedPrefabId === undefined || (typeof entry.resolvedPrefabId === 'string' && !!entry.resolvedPrefabId))
    && (entry.warningCode === undefined || typeof entry.warningCode === 'string')
    && (entry.message === undefined || typeof entry.message === 'string')
}

function isResource(entry: JsonObject): entry is PresetPlanResource {
  return (entry.placementId === undefined || typeof entry.placementId === 'string')
    && typeof entry.assetId === 'string'
    && typeof entry.resourceType === 'string' && !!entry.resourceType
    && typeof entry.resourceName === 'string'
    && (entry.status === 'fallback' || entry.status === 'unsupported')
    && typeof entry.warningCode === 'string'
    && typeof entry.message === 'string'
}

export function readPresetApplyPlan(diagnostics: JsonObject[]): PresetApplyPlan | null {
  const summary = diagnostics.find(entry => entry?.kind === 'preset-plan')
  if (!summary || typeof summary.planToken !== 'string' || !summary.planToken
    || !Number.isSafeInteger(summary.applicablePlacements) || summary.applicablePlacements < 0
    || !Number.isSafeInteger(summary.skippedPlacements) || summary.skippedPlacements < 0
    || (summary.intentionalEmpty !== undefined && typeof summary.intentionalEmpty !== 'boolean')
    || (summary.requiresConfirmation !== undefined && typeof summary.requiresConfirmation !== 'boolean')) return null
  const { applicableDetailScenes = 0, skippedDetailReferences = 0, applicableLocalObjects = 0, applicableObjectLibraryItems = 0 } = summary
  if (!Number.isSafeInteger(applicableDetailScenes) || applicableDetailScenes < 0
    || !Number.isSafeInteger(skippedDetailReferences) || skippedDetailReferences < 0
    || !Number.isSafeInteger(applicableLocalObjects) || applicableLocalObjects < 0
    || !Number.isSafeInteger(applicableObjectLibraryItems) || applicableObjectLibraryItems < 0) return null

  const placements = diagnostics.filter(entry => entry?.kind === 'preset-placement')
  const resources = diagnostics.filter(entry => entry?.kind === 'preset-resource')
  if (!placements.every(isPlacement) || !resources.every(isResource)) return null
  const skipped = placements.filter(entry => entry.status === 'skipped').length
  if (placements.length - skipped !== summary.applicablePlacements || skipped !== summary.skippedPlacements
    || new Set(placements.map(entry => entry.placementId)).size !== placements.length
    || (summary.intentionalEmpty && (placements.length !== 0 || applicableDetailScenes > 0 || applicableLocalObjects > 0))) return null

  return {
    planToken: summary.planToken,
    applicablePlacements: summary.applicablePlacements,
    skippedPlacements: summary.skippedPlacements,
    applicableLocalObjects,
    applicableObjectLibraryItems,
    applicableDetailScenes,
    skippedDetailReferences,
    intentionalEmpty: summary.intentionalEmpty === true,
    requiresConfirmation: summary.requiresConfirmation === true,
    placements,
    resources,
  }
}

export function presetPlanCanApply(plan: PresetApplyPlan | null) {
  return !!plan && (plan.intentionalEmpty || plan.applicablePlacements > 0 || plan.applicableLocalObjects > 0 || plan.applicableDetailScenes > 0)
}

export function presetPlanAffectedPlacements(plan: PresetApplyPlan | null) {
  if (!plan) return []
  const placementResources = new Map<string, PresetPlanResource[]>()
  for (const resource of plan.resources) {
    if (!resource.placementId) continue
    const group = placementResources.get(resource.placementId)
    if (group) group.push(resource)
    else placementResources.set(resource.placementId, [resource])
  }
  return plan.placements.flatMap((placement) => {
    const resources = placementResources.get(placement.placementId) ?? []
    return placement.status === 'skipped' || placement.warningCode || placement.message || placement.resolvedPrefabId
      || placement.selectedRevision !== placement.requiredRevision || resources.length
      ? [{ ...placement, resources }]
      : []
  })
}

export function presetPlanInstallAssetIds(plan: PresetApplyPlan | null) {
  if (!plan) return []
  const missing = plan.placements.filter(entry => entry.status === 'skipped'
    && entry.warningCode === 'PRESET_DEFINITION_UNAVAILABLE')
  return [...new Set([...missing, ...plan.resources].map(entry => entry.assetId).filter(Boolean))]
}
