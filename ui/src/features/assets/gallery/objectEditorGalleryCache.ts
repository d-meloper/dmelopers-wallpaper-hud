import { createGalleryThumbnailCache } from './galleryThumbnailCache'
import type { GalleryImageSource } from './objectEditorGalleryFilter'

export type GalleryEntry = GalleryImageSource & {
  id: string, thumbnailKey: string, name: string, folderId: string, favorite: boolean, canDelete: boolean,
  label?: { 'ko-KR': string, 'en-US': string },
}
export type GalleryFolder = {
  id: string, label: { 'ko-KR': string, 'en-US': string }, entries: GalleryEntry[],
  canRename: boolean, canReorder: boolean, acceptsImages: boolean, userCreated: boolean,
}
type GalleryCatalog = { key: string, folders: GalleryFolder[] }

export function createObjectEditorGalleryCache() {
  const thumbnails = createGalleryThumbnailCache()
  const catalogs = new Map<boolean, GalleryCatalog>()
  return {
    catalog: (slotOnly: boolean) => catalogs.get(slotOnly),
    invalidate(slotOnly: boolean) {
      const catalog = catalogs.get(slotOnly)
      if (catalog) catalog.key = ''
    },
    remember(slotOnly: boolean, key: string, folders: GalleryFolder[]) {
      catalogs.set(slotOnly, { key, folders })
      const available = new Set<string>()
      for (const catalog of catalogs.values())
        for (const folder of catalog.folders)
          for (const entry of folder.entries) available.add(entry.thumbnailKey)
      thumbnails.retain(available)
    },
    thumbnails,
    clear() {
      catalogs.clear()
      thumbnails.clear()
    },
  }
}

export type ObjectEditorGalleryCache = ReturnType<typeof createObjectEditorGalleryCache>
