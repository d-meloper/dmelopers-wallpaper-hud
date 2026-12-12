import { onBeforeUnmount, watch } from 'vue'
import type { ObjectDirective } from 'vue'
import { listenNativeMessages, listenObjectLibraryThumbnails, requestId, send } from '../../../bridge'

const pngPrefix = 'data:image/png;base64,'
const maxPreviewLength = pngPrefix.length + Math.ceil(128 * 1024 / 3) * 4
const offscreenPreviewLimit = 24

export function useObjectLibraryPreviews(previewIds: () => ReadonlySet<string>, canRequest: () => boolean) {
  const sources = new Map<string, string>()
  const targets = new Map<Element, string>()
  const pictures = new Map<string, HTMLImageElement>()
  const visible = new Set<string>()
  const unavailable = new Set<string>()
  const retryOnRefresh = new Set<string>()
  const pageDocument = globalThis.document
  let observer: IntersectionObserver | undefined
  let pending: { id: string, requestId: string } | undefined
  let windowHidden = false

  function paint(id: string) {
    const image = pictures.get(id)
    if (!image) return
    const source = sources.get(id)
    image.hidden = !source
    if (source) image.src = source
    else image.removeAttribute('src')
  }

  function removeSource(id: string) {
    if (sources.delete(id)) paint(id)
  }

  function trimOffscreen() {
    let retained = 0
    for (const id of Array.from(sources.keys()).reverse()) {
      if (!visible.has(id) && ++retained > offscreenPreviewLimit) removeSource(id)
    }
  }

  function requestNext() {
    if (pending || windowHidden || pageDocument?.hidden || !canRequest()) return
    const allowed = previewIds()
    const id = [...visible].find(value => allowed.has(value) && !sources.has(value) && !unavailable.has(value) && !retryOnRefresh.has(value))
    if (!id) return
    const request = requestId()
    pending = { id, requestId: request }
    send({ action: 'objectLibrary.thumbnail', id, requestId: request })
  }

  function complete({ id, requestId, source, status }: { id: string, requestId: string, source?: unknown, status?: string }) {
    if (pending?.requestId !== requestId || pending.id !== id) return
    pending = undefined
    if (previewIds().has(id)) {
      if (status === 'failed' || status === 'canceled') retryOnRefresh.add(id)
      else if (typeof source === 'string' && source.startsWith(pngPrefix)
        && source.length > pngPrefix.length && source.length <= maxPreviewLength) {
        sources.set(id, source)
        paint(id)
      } else unavailable.add(id)
    }
    trimOffscreen()
    requestNext()
  }

  const stop = listenObjectLibraryThumbnails(complete)
  const stopVisibility = listenNativeMessages(({ data }) => {
    if (data?.kind === 'appSettingsHidden') {
      windowHidden = true
      pending = undefined
    } else if (data?.kind === 'appSettingsShown' && windowHidden) {
      windowHidden = false
      retryAfterRefresh()
    }
  })

  function retryAfterRefresh() {
    retryOnRefresh.clear()
    requestNext()
  }

  function visibilityChanged() {
    if (pageDocument.hidden) pending = undefined
    else retryAfterRefresh()
  }

  function rejectImage(id: string) {
    unavailable.add(id)
    removeSource(id)
  }

  const observe: ObjectDirective<HTMLElement, string> = {
    mounted(element, { value }) {
      targets.set(element, value)
      const image = element.querySelector('img')
      if (image) pictures.set(value, image)
      paint(value)
      observer ??= new IntersectionObserver(entries => {
        for (const entry of entries) {
          const id = targets.get(entry.target)
          if (!id) continue
          if (entry.isIntersecting) visible.add(id)
          else {
            visible.delete(id)
            retryOnRefresh.delete(id)
          }
        }
        trimOffscreen()
        requestNext()
      })
      observer.observe(element)
    },
    unmounted(element, { value }) {
      observer?.unobserve(element)
      targets.delete(element)
      pictures.delete(value)
      visible.delete(value)
    },
  }

  watch(previewIds, (ids) => {
    for (const id of sources.keys()) if (!ids.has(id)) removeSource(id)
    for (const id of unavailable) if (!ids.has(id)) unavailable.delete(id)
    retryAfterRefresh()
  })
  watch(canRequest, enabled => { if (enabled) retryAfterRefresh() })
  pageDocument?.addEventListener('visibilitychange', visibilityChanged)
  onBeforeUnmount(() => {
    observer?.disconnect()
    stop()
    stopVisibility?.()
    pageDocument?.removeEventListener('visibilitychange', visibilityChanged)
    pending = undefined
  })

  return { observe, rejectImage }
}
