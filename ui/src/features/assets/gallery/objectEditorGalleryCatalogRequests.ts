import type { JsonObject } from '../../../bridge'
import { send } from '../../../bridge'

type GalleryRequest = { id: string, context: JsonObject }

export function createGalleryCatalogRequests(replyTimeoutMs: number) {
  let deadline: ReturnType<typeof setTimeout> | undefined
  let requested: GalleryRequest | undefined
  let acknowledged: (GalleryRequest & { catalogKey?: string }) | undefined

  function open(request: GalleryRequest, catalogKey: string | undefined, onTimeout: () => void) {
    requested = request
    deadline = setTimeout(onTimeout, replyTimeoutMs)
    send({ ...request.context, action: 'objectEditor.galleryOpen', galleryId: request.id, requestId: request.id,
      ...(catalogKey ? { catalogKey } : {}) })
  }

  function cancelOpen() {
    clearTimeout(deadline)
  }

  function finishOpen(galleryId: string) {
    cancelOpen()
    return requested?.id === galleryId ? requested : undefined
  }

  function acknowledge(request: GalleryRequest, catalogKey?: string) {
    acknowledged = { ...request, catalogKey }
  }

  function updateAcknowledgedKey(galleryId: string, catalogKey?: string) {
    if (acknowledged?.id === galleryId) acknowledged.catalogKey = catalogKey
  }

  function close() {
    const closeRequest = (request: GalleryRequest, catalogKey?: string) =>
      send({ ...request.context, action: 'objectEditor.galleryClose', galleryId: request.id, ...(catalogKey ? { catalogKey } : {}) })
    // A rebind can leave both the opening request and the last acknowledged owner to close.
    if (requested) closeRequest(requested, acknowledged?.catalogKey)
    if (acknowledged && acknowledged.id !== requested?.id) closeRequest(acknowledged, acknowledged.catalogKey)
  }

  return { open, cancelOpen, finishOpen, acknowledge, updateAcknowledgedKey, close }
}
