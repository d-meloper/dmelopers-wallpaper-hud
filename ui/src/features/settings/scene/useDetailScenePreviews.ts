import { onBeforeUnmount, watch } from 'vue'
import type { ObjectDirective } from 'vue'
import { listenNativeMessages, requestId, send } from '../../../bridge'
import type { WireUnsigned } from '../../../bridge'
import type { DetailScenesView } from './detailScenes'

const pngPrefix = 'data:image/png;base64,'
const maxSourceLength = pngPrefix.length + Math.ceil(128 * 1024 / 3) * 4
const offscreenLimit = 24

export function useDetailScenePreviews(view: () => DetailScenesView | undefined, active: () => boolean) {
  const targets = new Map<HTMLElement, WireUnsigned>()
  const visible = new Set<HTMLElement>()
  const sources = new Map<WireUnsigned, { version: string, source: string }>()
  const failed = new Map<WireUnsigned, { version: string, retryable: boolean }>()
  const pageDocument = globalThis.document
  let observer: IntersectionObserver | undefined
  let retainedScene: string | undefined
  let requestTimer: ReturnType<typeof setTimeout> | undefined
  let windowHidden = false
  let pending: {
    requestId: string
    sceneId: string
    targetEpoch: WireUnsigned
    id: WireUnsigned
    thumbnailVersion: string
  } | undefined

  function paint(element: HTMLElement, id: WireUnsigned) {
    const image = element.querySelector('img')
    if (!image) return
    const source = sources.get(id)?.source
    image.hidden = !source
    if (source) {
      if (image.getAttribute('src') !== source) image.src = source
    } else image.removeAttribute('src')
  }

  function removeSource(id: WireUnsigned) {
    if (!sources.delete(id)) return
    for (const [element, target] of targets) if (target === id) paint(element, id)
  }

  function trim() {
    const ids = new Set(Array.from(visible, element => targets.get(element)))
    let retained = 0
    for (const id of Array.from(sources.keys()).reverse()) {
      if (ids.has(id) || ++retained <= offscreenLimit) continue
      removeSource(id)
    }
  }

  function requestNext() {
    const current = view()
    if (!active() || windowHidden || pageDocument?.hidden || pending || !current?.context) return
    const { sceneId, targetEpoch } = current.context
    const rows = new Map(current.items.map(row => [row.id, row.thumbnailVersion] as const))
    for (const element of visible) {
      const id = targets.get(element)
      if (id === undefined) continue
      const thumbnailVersion = rows.get(id)
      if (!thumbnailVersion || sources.get(id)?.version === thumbnailVersion || failed.get(id)?.version === thumbnailVersion) continue
      const request = { action: 'detailScene.thumbnail', requestId: requestId(), sceneId, targetEpoch, id, thumbnailVersion }
      pending = request
      requestTimer = setTimeout(() => {
        if (pending?.requestId === request.requestId) complete(undefined, true)
      }, 14000)
      send(request)
      return
    }
  }

  function complete(source?: string, retryable = false) {
    if (!pending) return
    const { id, sceneId, targetEpoch, thumbnailVersion } = pending
    pending = undefined
    clearTimeout(requestTimer)
    const current = view()
    if (current?.context?.sceneId === sceneId && current.context.targetEpoch === targetEpoch &&
      current.items.some(row => row.id === id && row.thumbnailVersion === thumbnailVersion)) {
      if (source) {
        sources.delete(id)
        sources.set(id, { version: thumbnailVersion, source })
        for (const [element, target] of targets) if (target === id) paint(element, id)
      } else failed.set(id, { version: thumbnailVersion, retryable })
    }
    trim()
    requestNext()
  }

  const stop = listenNativeMessages(({ data }) => {
    if (data?.kind === 'appSettingsHidden') {
      windowHidden = true
      releasePending()
    } else if (data?.kind === 'publicAssetPreviewResume') {
      windowHidden = false
      retryAfterRefresh()
    }
    if (!pending || data?.kind !== 'detailSceneThumbnail' || data.requestId !== pending.requestId ||
      data.sceneId !== pending.sceneId || data.targetEpoch !== pending.targetEpoch ||
      data.id !== pending.id || data.thumbnailVersion !== pending.thumbnailVersion) return
    if (data.status === 'failed' || data.status === 'canceled') {
      complete(undefined, true)
      return
    }
    const source = data.source
    if (typeof source !== 'string' || !source.startsWith(pngPrefix) ||
      source.length <= pngPrefix.length || source.length > maxSourceLength) {
      complete()
      return
    }
    // Decode separately so a malformed replacement leaves the current image in place.
    const request = pending.requestId
    const image = new Image()
    image.src = source
    void image.decode().then(() => {
      if (pending?.requestId === request) complete(image.naturalWidth <= 160 && image.naturalHeight <= 160 ? source : undefined)
    }, () => {
      if (pending?.requestId === request) complete()
    })
  })

  function rejectImage(id: WireUnsigned) {
    const version = sources.get(id)?.version
    if (version) failed.set(id, { version, retryable: false })
    removeSource(id)
  }

  function retryAfterRefresh() {
    for (const [id, result] of failed) if (result.retryable) failed.delete(id)
    requestNext()
  }

  function releasePending() {
    pending = undefined
    clearTimeout(requestTimer)
  }

  function visibilityChanged() {
    if (pageDocument.hidden) releasePending()
    else retryAfterRefresh()
  }

  const observe: ObjectDirective<HTMLElement, WireUnsigned> = {
    mounted(element, { value }) {
      targets.set(element, value)
      paint(element, value)
      observer ??= new IntersectionObserver(entries => {
        for (const entry of entries) {
          const target = entry.target as HTMLElement
          const id = targets.get(target)
          if (id === undefined) continue
          if (entry.isIntersecting) visible.add(target)
          else {
            visible.delete(target)
            failed.delete(id)
          }
        }
        trim()
        requestNext()
      })
      observer.observe(element)
    },
    updated(element, { value, oldValue }) {
      if (value === oldValue) return
      targets.set(element, value)
      paint(element, value)
      requestNext()
    },
    unmounted(element) {
      observer?.unobserve(element)
      targets.delete(element)
      visible.delete(element)
    },
  }

  watch([() => view()?.context?.sceneId, () => view()?.context?.targetEpoch], ([sceneId]) => {
    // Native discards the old reader with the scene epoch and may omit its reply.
    releasePending()
    failed.clear()
    if (sceneId && sceneId !== retainedScene) {
      retainedScene = sceneId
      sources.clear()
      for (const [element, id] of targets) paint(element, id)
    }
    requestNext()
  })
  watch(view, current => {
    if (!current?.context) return
    const ids = new Set(current.items.map(row => row.id))
    for (const id of sources.keys()) if (!ids.has(id)) removeSource(id)
    for (const id of failed.keys()) if (!ids.has(id)) failed.delete(id)
    retryAfterRefresh()
  })
  watch(active, value => { if (value) retryAfterRefresh() })
  pageDocument?.addEventListener('visibilitychange', visibilityChanged)
  onBeforeUnmount(() => {
    observer?.disconnect()
    stop?.()
    pageDocument?.removeEventListener('visibilitychange', visibilityChanged)
    releasePending()
  })

  return { observe, rejectImage }
}
