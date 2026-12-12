import { inject, onBeforeUnmount, provide, shallowReactive, watch } from 'vue'
import type { InjectionKey, ObjectDirective } from 'vue'
import { listenNativeMessages, requestId, send } from '../../../bridge'
import type { JsonObject } from '../../../bridge'
import { packageKey as publicPackageKey } from './publicLibraryModel'

interface ThumbnailProvider {
  image: (key?: string) => string | undefined
  observe: ObjectDirective<HTMLElement, string | undefined>
  reject: (key: string | undefined, source: string | undefined) => void
  packageKey: (kind: 'asset' | 'preset', id: string, origin?: JsonObject) => string | undefined
}

const providerKey: InjectionKey<ThumbnailProvider> = Symbol('publicThumbnails')
const defaultCacheSize = 24

export function usePublicThumbnails() {
  return inject(providerKey, undefined)
}

export function providePublicThumbnails(snapshot: () => JsonObject | undefined) {
  const images = shallowReactive(new Map<string, string>())
  const fresh = new Set<string>()
  const elements = new Map<HTMLElement, string | undefined>()
  const visible = new Set<HTMLElement>()
  let paused = false
  let trimQueued = false
  let pending: { id: string, key?: string, generation: number } | undefined
  let timer: number | undefined
  let observer: IntersectionObserver | undefined

  const items = () => (Array.isArray(snapshot()?.items) ? snapshot()!.items : []) as JsonObject[]
  const keyFor = (item: JsonObject) => publicPackageKey({ publisherId: item.publisherId, packageId: item.packageId })
  function packageKey(kind: 'asset' | 'preset', id: string, origin?: JsonObject) {
    const item = items().find(row => row.kind === kind && row.hasPreview === true && (
      (Array.isArray(row.versions) && row.versions.some((version: JsonObject) => version.pin?.id === id)) ||
      (origin?.kind !== 'local' && origin?.identity?.publisherId === row.publisherId && origin?.identity?.packageId === row.packageId)))
    return item && keyFor(item)
  }

  function wait(id: string, generation: number, key?: string) {
    pending = { id, generation, key }
    timer = window.setTimeout(() => { if (!paused) receive(id) }, 14000)
  }

  function forgetFailure(key?: string) {
    if (key && !images.has(key) && ![...visible].some(element => elements.get(element) === key)) fresh.delete(key)
  }

  function visibleKeys() {
    const wanted = new Set(Array.from(visible, element => elements.get(element)))
    wanted.delete(undefined)
    return wanted
  }

  // Failed and busy requests do not need a cache slot. Evict only the actual
  // excess after a response or a reduction in the number of visible cards.
  function trim(wanted: ReadonlySet<string | undefined>) {
    const limit = Math.max(defaultCacheSize, wanted.size)
    if (images.size <= limit) return
    for (const key of images.keys()) {
      if (wanted.has(key)) continue
      images.delete(key)
      fresh.delete(key)
      if (images.size <= limit) break
    }
  }

  function pump() {
    const generation = snapshot()?.generation
    const ready = !paused && !pending && Number.isSafeInteger(generation) && generation >= 1
    if (!ready && images.size <= defaultCacheSize) return
    const wanted = visibleKeys()
    trim(wanted)
    if (!ready) return
    const item = items().find(row => row.hasPreview === true && wanted.has(keyFor(row)) && !fresh.has(keyFor(row)))
    if (!item) return
    const id = requestId()
    wait(id, generation, keyFor(item))
    send({ action: 'content.preview', requestId: id, publisherId: item.publisherId, packageId: item.packageId, generation })
  }

  function receive(id: string, source?: unknown, busyId?: unknown) {
    if (pending?.id !== id) return
    const { key, generation } = pending
    pending = undefined
    clearTimeout(timer)
    if (typeof busyId === 'string' && busyId) { wait(busyId, generation); return }
    if (key && generation === snapshot()?.generation) {
      fresh.add(key)
      if (typeof source === 'string' && source.startsWith('data:image/png;base64,') && source.length < 440000)
        images.set(key, source)
      forgetFailure(key)
    }
    pump()
  }

  const observe: ThumbnailProvider['observe'] = {
    mounted(element, { value }) {
      elements.set(element, value)
      observer ??= new IntersectionObserver(entries => {
        for (const entry of entries) {
          const target = entry.target as HTMLElement
          if (!elements.has(target)) continue
          if (entry.isIntersecting) visible.add(target)
          else {
            visible.delete(target)
            forgetFailure(elements.get(target))
          }
        }
        pump()
      })
      observer.observe(element)
    },
    updated(element, { value, oldValue }) {
      if (value === oldValue) return
      elements.set(element, value)
      forgetFailure(oldValue ?? undefined)
      pump()
    },
    unmounted(element) {
      const key = elements.get(element)
      observer?.unobserve(element)
      elements.delete(element)
      if (visible.delete(element) && images.size > defaultCacheSize && !trimQueued) {
        trimQueued = true
        queueMicrotask(() => { trimQueued = false; trim(visibleKeys()) })
      }
      forgetFailure(key)
    },
  }
  watch(() => snapshot()?.generation, (generation, previous) => {
    if (generation && generation !== previous) fresh.clear()
    pump()
  })
  const stop = listenNativeMessages(({ data }) => {
    if (data?.kind === 'publicAssetPreview') receive(data.requestId, data.source, data.busyRequestId)
    else if (data?.kind === 'appSettingsHidden') { paused = true; clearTimeout(timer) }
    else if (data?.kind === 'publicAssetPreviewResume') {
      const generation = snapshot()?.generation
      if (!Number.isSafeInteger(data.generation) || data.generation < 0 ||
        (data.generation > 0 && generation !== undefined && data.generation !== generation)) return
      const request: string | undefined = typeof data.requestId === 'string' && data.requestId ? data.requestId : undefined
      if (!paused) {
        if (request && !pending) wait(request, data.generation)
        return
      }
      paused = false
      clearTimeout(timer)
      const prior = pending
      pending = undefined
      if (request)
        wait(request, data.generation, prior?.id === request ? prior.key : undefined)
      else pump()
    }
  })
  onBeforeUnmount(() => { stop?.(); clearTimeout(timer); observer?.disconnect() })
  const provider: ThumbnailProvider = {
    observe, packageKey,
    image: key => key ? images.get(key) : undefined,
    reject: (key, source) => { if (key && images.get(key) === source) images.delete(key) },
  }
  provide(providerKey, provider)
  return provider
}
