import type { JsonObject } from '../../../bridge'

interface PresetExportEntry {
  id: string
  name: string
}

export interface PresetExportPlan {
  hash: string
  objectLibrary: PresetExportEntry[]
  detailScenes: (PresetExportEntry & { openers: { name: string }[] })[]
}

export interface PresetExportSelection {
  objectLibraryIds: string[]
  detailSceneIds: string[]
}

function isEntry(row: JsonObject | null): row is PresetExportEntry {
  return typeof row?.id === 'string' && row.id.length > 0 && typeof row.name === 'string'
}

export function readPresetExportPlan(operation: JsonObject): PresetExportPlan | null {
  if (Number(operation.hresult ?? -1) < 0 || !Array.isArray(operation.diagnostics)) return null
  const plan = operation.diagnostics.find(row => row?.kind === 'preset-export-plan')
  if (typeof plan?.hash !== 'string' || !plan.hash || !Array.isArray(plan.objectLibrary) || !Array.isArray(plan.detailScenes)) return null
  if (!plan.objectLibrary.every(isEntry) || !plan.detailScenes.every((row: JsonObject | null) => {
    if (!row || !Array.isArray(row.openers) || !row.openers.every(opener => typeof opener?.name === 'string')) return false
    return isEntry(row)
  })) return null
  return { hash: plan.hash, objectLibrary: plan.objectLibrary, detailScenes: plan.detailScenes }
}

export function presetExportSelection(plan: PresetExportPlan, id: string, saved: unknown): PresetExportSelection {
  const previous = Array.isArray(saved) ? saved.find(row => row?.id === id) : undefined
  const excludedObjects = new Set(Array.isArray(previous?.excludedObjectLibraryIds) ? previous.excludedObjectLibraryIds : [])
  const excludedScenes = new Set(Array.isArray(previous?.excludedDetailSceneIds) ? previous.excludedDetailSceneIds : [])
  return {
    objectLibraryIds: plan.objectLibrary.filter(({ id }) => !excludedObjects.has(id)).map(({ id }) => id),
    detailSceneIds: plan.detailScenes.filter(({ id }) => !excludedScenes.has(id)).map(({ id }) => id),
  }
}

export function presetExportPreference(plan: PresetExportPlan, selection: PresetExportSelection, id: string) {
  const objects = new Set(selection.objectLibraryIds)
  const scenes = new Set(selection.detailSceneIds)
  return {
    id,
    excludedObjectLibraryIds: plan.objectLibrary.filter(({ id }) => !objects.has(id)).map(({ id }) => id),
    excludedDetailSceneIds: plan.detailScenes.filter(({ id }) => !scenes.has(id)).map(({ id }) => id),
  }
}
