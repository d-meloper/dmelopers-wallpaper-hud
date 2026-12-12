import type { JsonObject, WireUnsigned } from '../../../bridge'

export interface PublicationIdentity {
  publisherId: string
  packageId: string
  packageVersion: string
  packageRevision?: number
}

export interface ExactAssetPin {
  assetId: string
  revision: number
  devRevision: string
  hash: string
}

interface ExactPresetPin {
  id: string
  revision: number
  devRevision: string
  hash: string
}

interface ActiveAsset extends ExactAssetPin {
  instanceId: string
}

interface InstalledAsset {
  pin: ExactAssetPin
  retained: boolean
}

interface PublicVersion {
  key: string
  identity: PublicationIdentity
  status: 'active' | 'deprecated' | 'withdrawn' | 'unlisted'
  compatibility?: boolean
  sizeBytes?: number
  conflict: boolean
}

export interface PublicAssetVersion extends PublicVersion {
  kind: 'asset'
  pin: ExactAssetPin
  receipt?: InstalledAsset
  installed: boolean
  layouts: { id: string, name: string }[]
  placementAvailable: boolean
  updateAvailable: boolean
  matchingInstances: ActiveAsset[]
}

interface PublicPresetVersion extends PublicVersion {
  kind: 'preset'
  pin: ExactPresetPin
  receipt?: { retained: boolean }
  installed: boolean
}

export type PublicLibraryVersion = PublicAssetVersion | PublicPresetVersion

interface PublicLibraryCard<Version extends PublicLibraryVersion = PublicLibraryVersion> {
  kind: Version['kind']
  key: string
  name: string
  summary: string
  publisherId: string
  hasPreview?: boolean
  recommendedVersion?: string
  recommendedRevision?: number
  versions: Version[]
}

export interface PublicSceneContext {
  sceneId: string
  expectedGeneration: WireUnsigned
  targetEpoch: WireUnsigned
  selection: []
}

interface UpdateTarget {
  id: string
  targetPin: Omit<ExactAssetPin, 'revision'>
}

export type PublicLibraryCommand =
  | ({ action: 'asset.planUpdateAll' } & UpdateTarget & PublicSceneContext)
  | ({ action: 'asset.updateAll', planToken: string } & UpdateTarget & PublicSceneContext)

function rows(value: unknown): JsonObject[] {
  return Array.isArray(value) ? value.filter(row => row && typeof row === 'object' && !Array.isArray(row)) : []
}

function readIdentity(value: JsonObject, packageVersion = value.packageVersion, packageRevision?: number): PublicationIdentity | undefined {
  if (typeof value.publisherId !== 'string' || !value.publisherId || typeof value.packageId !== 'string' || !value.packageId
    || typeof packageVersion !== 'string' || !packageVersion) return undefined
  return { publisherId: value.publisherId, packageId: value.packageId, packageVersion,
    ...(packageRevision === undefined ? {} : { packageRevision }) }
}

function revisionNumber(value: unknown): number | undefined {
  return typeof value === 'number' && Number.isSafeInteger(value) && value > 0 ? value : undefined
}

function readPackagePin(value: JsonObject | undefined, id: unknown): ExactPresetPin | undefined {
  const revision = revisionNumber(value?.revision)
  if (!value || typeof id !== 'string' || !id || revision === undefined
    || typeof value.devRevision !== 'string' || !value.devRevision || typeof value.hash !== 'string' || !value.hash)
    return undefined
  return { id, revision, devRevision: value.devRevision, hash: value.hash }
}

function readPin(value: JsonObject | undefined, assetId = value?.assetId): ExactAssetPin | undefined {
  const pin = readPackagePin(value, assetId)
  return pin && { assetId: pin.id, revision: pin.revision, devRevision: pin.devRevision, hash: pin.hash }
}

export function sameAssetPin(left: ExactAssetPin, right: ExactAssetPin): boolean {
  return left.assetId === right.assetId && left.revision === right.revision && left.devRevision === right.devRevision && left.hash === right.hash
}

function samePresetPin(left: ExactPresetPin, right: ExactPresetPin): boolean {
  return left.id === right.id && left.revision === right.revision && left.devRevision === right.devRevision && left.hash === right.hash
}

export function sameLibraryVersion(left: PublicLibraryVersion, right: PublicLibraryVersion): boolean {
  if (left.key !== right.key) return false
  if (left.kind === 'asset' && right.kind === 'asset') return sameAssetPin(left.pin, right.pin)
  return left.kind === 'preset' && right.kind === 'preset' && samePresetPin(left.pin, right.pin)
}

function assetPinKey(pin: ExactAssetPin): string {
  return JSON.stringify([pin.assetId, pin.revision, pin.devRevision, pin.hash])
}

export function packageKey({ publisherId, packageId }: Pick<PublicationIdentity, 'publisherId' | 'packageId'>): string {
  return JSON.stringify([publisherId, packageId])
}

function versionKey({ publisherId, packageId, packageVersion, packageRevision }: PublicationIdentity): string {
  const version = [publisherId, packageId, packageVersion]
  return JSON.stringify(packageRevision === undefined ? version : [...version, packageRevision])
}

function localized(value: JsonObject | undefined, locale: string): string {
  if (!value || typeof value !== 'object') return ''
  for (const label of [value[locale], value['en-US'], value['ko-KR'], ...Object.values(value)]) {
    if (typeof label === 'string' && label) return label
  }
  return ''
}

export function readPublicAssetCards(model: JsonObject, locale: string): PublicLibraryCard<PublicAssetVersion>[] {
  const catalog = model.publicCatalog
  const activeByAsset = new Map<string, ActiveAsset[]>()
  for (const instance of rows(catalog?.activeInstances)) {
    const pin = readPin(instance)
    if (!pin || typeof instance.instanceId !== 'string') continue
    const active = activeByAsset.get(pin.assetId) || []
    active.push({ ...pin, instanceId: instance.instanceId })
    activeByAsset.set(pin.assetId, active)
  }
  const receipts = new Map<string, { identity: PublicationIdentity, receipt: InstalledAsset }>()
  for (const row of rows(model.publishedAssetInstalls)) {
    const pin = readPin(row)
    if (!pin) continue
    const identity = readIdentity(row, row.packageVersion, pin.revision)
    if (identity) receipts.set(versionKey(identity), { identity, receipt: { pin, retained: row.retained === true } })
  }
  const localAssets = new Map(rows(model.assets).map(row => [row.id, row]))
  const groups = new Map<string, PublicLibraryCard<PublicAssetVersion>>()

  function addVersion(card: PublicLibraryCard<PublicAssetVersion>, identity: PublicationIdentity, pin: ExactAssetPin, version?: JsonObject, versionRanks?: ReadonlyMap<string, number>) {
    const key = versionKey(identity)
    const receipt = receipts.get(key)?.receipt
    receipts.delete(key)
    const conflict = !!receipt && !sameAssetPin(pin, receipt.pin)
    const localCard = localAssets.get(pin.assetId)
    const local = rows(localCard?.revisions).find(row => row.revision === pin.revision && row.devRevision === pin.devRevision && row.hash === pin.hash)
    const active = activeByAsset.get(pin.assetId) || []
    const status = version?.status === 'active' || version?.status === 'deprecated' || version?.status === 'withdrawn' ? version.status : 'unlisted'
    const compatibility = version?.compatibility?.compatible ?? local?.compatibility?.compatible
    const installed = !!receipt && !conflict && !receipt.retained && !!local
    const installedUsable = installed && compatibility === true
    const targetRank = versionRanks?.get(assetPinKey(pin))
    const activeRanks = active.map(instance => versionRanks?.get(assetPinKey(instance)))
    card.versions.push({
      kind: 'asset', key, identity, pin, status, receipt, conflict, installed, placementAvailable: installedUsable && active.length === 0,
      compatibility: typeof compatibility === 'boolean' ? compatibility : undefined,
      sizeBytes: typeof version?.sizeBytes === 'number' && version.sizeBytes > 0 ? version.sizeBytes : undefined,
      layouts: rows(local?.layouts).filter(row => typeof row.id === 'string' && row.id)
        .map(row => ({ id: row.id, name: typeof row.name === 'string' && row.name || row.id })),
      updateAvailable: installedUsable && status === 'active' && version?.compatibility?.compatible === true && targetRank !== undefined
        && activeRanks.every(rank => rank !== undefined && rank >= targetRank) && activeRanks.some(rank => rank !== undefined && rank > targetRank),
      matchingInstances: active.filter(instance => sameAssetPin(instance, pin)),
    })
  }

  for (const item of rows(catalog?.snapshot?.items)) {
    if (item.kind !== 'asset') continue
    const versions = rows(item.versions).flatMap((version) => {
      const pin = readPin(version.pin, version.pin?.id)
      if (!pin) return []
      const identity = readIdentity(item, version.packageVersion, pin.revision)
      return identity ? [{ identity, pin, version }] : []
    })
    // Preserve the verified native catalog order when comparing installed and published pins.
    const ranks = new Map(versions.map(({ pin }, index) => [assetPinKey(pin), index]))
    let card: PublicLibraryCard<PublicAssetVersion> | undefined
    for (const { identity, pin, version } of versions) {
      const key = packageKey(identity)
      card ||= {
        kind: 'asset', key, name: localized(item.displayName, locale) || identity.packageId,
        summary: localized(item.summary, locale), publisherId: identity.publisherId, hasPreview: item.hasPreview === true,
        recommendedVersion: typeof item.latestCompatibleVersion === 'string' ? item.latestCompatibleVersion : undefined,
        recommendedRevision: revisionNumber(item.latestCompatibleRevision),
        versions: [],
      }
      groups.set(key, card)
      addVersion(card, identity, pin, version, ranks)
    }
  }

  for (const { identity, receipt } of receipts.values()) {
    const key = packageKey(identity)
    const localName = localAssets.get(receipt.pin.assetId)?.name
    const card = groups.get(key) || { kind: 'asset', key, name: typeof localName === 'string' && localName || identity.packageId,
      summary: '', publisherId: identity.publisherId, versions: [] }
    groups.set(key, card)
    addVersion(card, identity, receipt.pin)
  }
  return [...groups.values()]
}

export function readPublicPresetCards(model: JsonObject, locale: string): PublicLibraryCard<PublicPresetVersion>[] {
  const previewOnly = model.publicCatalog?.previewOnly === true
  const receipts = new Map<string, { pin: ExactPresetPin, retained: boolean }>()
  for (const row of rows(model.publishedPresetInstalls)) {
    const pin = readPackagePin(row, row.presetId)
    const identity = readIdentity(row)
    if (identity && pin) receipts.set(versionKey(identity), { pin, retained: row.retained === true })
  }
  const localPresets = new Map(rows(model.presets).map(preset => [preset.id, preset]))
  const cards: PublicLibraryCard<PublicPresetVersion>[] = []
  for (const item of rows(model.publicCatalog?.snapshot?.items)) {
    if (item.kind !== 'preset') continue
    let card: PublicLibraryCard<PublicPresetVersion> | undefined
    for (const version of rows(item.versions)) {
      const compatible = version.compatibility?.compatible === true
      if (version.status !== 'active' || (!compatible && !previewOnly)) continue
      const pin = readPackagePin(version.pin, version.pin?.id)
      const identity = readIdentity(item, version.packageVersion)
      if (!identity || !pin) continue
      if (!card) {
        card = {
          kind: 'preset', key: packageKey(identity), name: localized(item.displayName, locale) || identity.packageId,
          summary: localized(item.summary, locale), publisherId: identity.publisherId,
          hasPreview: item.hasPreview === true,
          recommendedVersion: typeof item.latestCompatibleVersion === 'string' ? item.latestCompatibleVersion : undefined,
          recommendedRevision: revisionNumber(item.latestCompatibleRevision),
          versions: [],
        }
        cards.push(card)
      }
      const key = versionKey(identity)
      const record = receipts.get(key)
      const conflict = !!record && !samePresetPin(pin, record.pin)
      const exactInstalled = rows(localPresets.get(pin.id)?.revisions)
        .some(revision => revision.revision === pin.revision && revision.devRevision === pin.devRevision && revision.hash === pin.hash)
      card.versions.push({
        kind: 'preset', key, identity: { ...identity, packageRevision: pin.revision }, pin, status: 'active', compatibility: compatible, conflict,
        sizeBytes: typeof version.sizeBytes === 'number' && version.sizeBytes > 0 ? version.sizeBytes : undefined,
        receipt: record && { retained: record.retained },
        installed: !!record && !record.retained && !conflict && exactInstalled,
      })
    }
  }
  return cards
}

export function readPublicLibraryCards(model: JsonObject, locale: string): PublicLibraryCard[] {
  return [...readPublicAssetCards(model, locale), ...readPublicPresetCards(model, locale)]
}

export function readPublicSceneContext(model: JsonObject): PublicSceneContext | undefined {
  const scene = model.scene
  if (!Array.isArray(model.publicCatalog?.activeInstances) || scene?.writable !== true || typeof scene.sceneId !== 'string' || !scene.sceneId)
    return undefined
  if ((typeof scene.generation !== 'string' && typeof scene.generation !== 'number')
    || (typeof scene.epoch !== 'string' && typeof scene.epoch !== 'number')) return undefined
  return { sceneId: scene.sceneId, expectedGeneration: scene.generation, targetEpoch: scene.epoch, selection: [] }
}

export function samePublicSceneContext(before: PublicSceneContext, after?: PublicSceneContext): boolean {
  return !!after && before.sceneId === after.sceneId && String(before.expectedGeneration) === String(after.expectedGeneration)
    && String(before.targetEpoch) === String(after.targetEpoch)
}

export function publicUpdatePlan(operation: JsonObject, context: PublicSceneContext, pin: ExactAssetPin) {
  if (!(Number(operation.hresult) >= 0)) return undefined
  const plan = rows(operation.diagnostics).find(row => row.kind === 'asset-update-all-plan' && row.sceneId === context.sceneId
    && String(row.expectedGeneration) === String(context.expectedGeneration) && row.id === pin.assetId
    && row.targetPin?.assetId === pin.assetId && row.targetPin?.devRevision === pin.devRevision && row.targetPin?.hash === pin.hash)
  if (!plan || typeof plan.planToken !== 'string' || !plan.planToken) return undefined
  const scope = (value: unknown) => {
    const entries = rows(value)
    const names = new Set<string>()
    for (const entry of entries) if (typeof entry.name === 'string' && entry.name) names.add(entry.name)
    return { count: entries.length, names: [...names] }
  }
  return { token: plan.planToken as string, removed: scope(plan.removed), defaulted: scope(plan.defaulted), personalized: scope(plan.personalized) }
}
