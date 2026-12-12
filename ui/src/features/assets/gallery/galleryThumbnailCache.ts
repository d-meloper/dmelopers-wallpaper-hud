const maxThumbnailLength = 'data:image/png;base64,'.length + Math.ceil(128 * 1024 / 3) * 4

export type GalleryThumbnail = { source: string, size?: { width: number, height: number } }

export function createGalleryThumbnailCache() {
  const entries = new Map<string, GalleryThumbnail>()
  return {
    get: (key: string) => entries.get(key),
    put(key: string, thumbnail: GalleryThumbnail) {
      const { source } = thumbnail
      if (!source.startsWith('data:image/png;base64,') || source.length > maxThumbnailLength) return false
      entries.set(key, thumbnail)
      return true
    },
    retain(available: ReadonlySet<string>) {
      for (const key of entries.keys()) if (!available.has(key)) entries.delete(key)
    },
    clear() { entries.clear() },
  }
}
