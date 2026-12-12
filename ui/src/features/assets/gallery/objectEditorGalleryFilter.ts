export type GallerySourceFilter =
  | { kind: 'all' }
  | { kind: 'selected', assetIds: ReadonlySet<string>, imported: boolean }

export interface GalleryImageSource {
  imported: boolean
  sourceAssetId?: string
  sourceAssetName?: string
  sourceAssetBuiltin?: boolean
}

export function gallerySources(images: Iterable<GalleryImageSource>, builtinLabel?: string) {
  const sources = new Map<string, string>()
  for (const image of images) {
    if (!image.imported && image.sourceAssetId)
      sources.set(image.sourceAssetId, (image.sourceAssetBuiltin && builtinLabel) || image.sourceAssetName || image.sourceAssetId)
  }
  return sources
}

export function matchesGallerySource(image: GalleryImageSource, filter: GallerySourceFilter): boolean {
  if (filter.kind === 'all') return true
  if (image.imported) return filter.imported
  return !!image.sourceAssetId && filter.assetIds.has(image.sourceAssetId)
}

export function setGallerySourceChecked(filter: GallerySourceFilter, availableAssetIds: readonly string[],
  source: string | null, checked: boolean): GallerySourceFilter {
  const assetIds = new Set(filter.kind === 'all' ? availableAssetIds : filter.assetIds)
  const imported = source === null ? checked : filter.kind === 'all' || filter.imported
  if (source !== null) {
    if (checked) assetIds.add(source)
    else assetIds.delete(source)
  }
  return imported && availableAssetIds.every(id => assetIds.has(id))
    ? { kind: 'all' } : { kind: 'selected', assetIds, imported }
}
