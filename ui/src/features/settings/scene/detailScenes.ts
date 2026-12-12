import type { JsonObject, WireUnsigned } from '../../../bridge'

export interface DetailSceneRow {
  id: WireUnsigned
  name: string
  open: boolean
  openEffectEnabled: boolean
  objectCount: number
  thumbnailVersion?: string
  thumbnailPending?: boolean
}

export interface DetailSceneContext {
  sceneId: string
  targetEpoch: WireUnsigned
  expectedGeneration: WireUnsigned
  expectedDetailRevision: WireUnsigned
}

export interface DetailScenesView {
  items: DetailSceneRow[]
  canSwitch: boolean
  canChange: boolean
  context: DetailSceneContext | undefined
}

type DetailSceneAction =
  | { action: 'detailScene.create', name: string }
  | { action: 'detailScene.rename', id: WireUnsigned, name: string }
  | { action: 'detailScene.setOpenEffect', id: WireUnsigned, enabled: boolean }
  | { action: 'detailScene.delete', id: WireUnsigned, confirmed: true }
  | { action: 'detailScene.open' | 'detailScene.close' | 'detailScene.edit', name: string }

export type DetailSceneCommand = DetailSceneContext & DetailSceneAction

function isWireValue(value: unknown): value is WireUnsigned {
  return typeof value === 'string' ? value.length > 0 : typeof value === 'number' && Number.isSafeInteger(value) && value >= 0
}

export function validDetailSceneThumbnailVersion(value: unknown): value is string {
  return typeof value === 'string' && /^(?:0|[1-9][0-9]{0,19})$/.test(value)
}

export function readDetailScenes(model: JsonObject): DetailScenesView | undefined {
  const detail = model.detailScenes
  const rows: unknown = detail?.items
  if (detail?.ready === false || !Array.isArray(rows)) return
  const scene = model.scene
  const context = typeof scene?.sceneId === 'string' && scene.sceneId && isWireValue(scene.epoch)
    && isWireValue(scene.generation) && isWireValue(detail.revision)
    ? { sceneId: scene.sceneId, targetEpoch: scene.epoch, expectedGeneration: scene.generation, expectedDetailRevision: detail.revision }
    : undefined
  const items = rows.filter((item: unknown): item is DetailSceneRow => {
    if (!item || typeof item !== 'object') return false
    const row = item as Partial<DetailSceneRow>
    return isWireValue(row.id) && typeof row.name === 'string' && row.name.length > 0 && typeof row.open === 'boolean'
      && typeof row.objectCount === 'number' && Number.isSafeInteger(row.objectCount) && row.objectCount >= 0
      && (row.openEffectEnabled === undefined || typeof row.openEffectEnabled === 'boolean')
  })
  return { items: items.map(({ id, name, open, openEffectEnabled, objectCount, thumbnailVersion, thumbnailPending }) => ({
    id, name, open, openEffectEnabled: openEffectEnabled !== false, objectCount,
    ...(validDetailSceneThumbnailVersion(thumbnailVersion) ? { thumbnailVersion } : {}),
    ...(thumbnailPending === true ? { thumbnailPending } : {}),
  })), context, canSwitch: detail.canSwitch === true, canChange: detail.canChange === true }
}

export function sameDetailSceneContext(left: DetailSceneContext | undefined, right: DetailSceneContext): boolean {
  return left?.sceneId === right.sceneId && left.targetEpoch === right.targetEpoch
    && left.expectedGeneration === right.expectedGeneration && left.expectedDetailRevision === right.expectedDetailRevision
}

export function detailSceneRequiresSave(action: DetailSceneCommand['action']): boolean {
  return action === 'detailScene.create' || action === 'detailScene.rename' || action === 'detailScene.delete'
    || action === 'detailScene.setOpenEffect'
}
