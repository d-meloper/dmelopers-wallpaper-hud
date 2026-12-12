import { applyUserEditPatch, retainNewerUserEdit } from './userEditPatch'

export type JsonObject = Record<string, any>
export type WireUnsigned = number | string
export interface SceneRequestContext {
  sceneId?: string
  expectedGeneration?: WireUnsigned
  selection: WireUnsigned[]
}
export function sceneRequestContext(model: JsonObject): SceneRequestContext {
  return { sceneId: model.scene?.sceneId, expectedGeneration: model.scene?.generation, selection: [...(model.selection?.ids || [])] }
}
let requestSequence = 0
export function requestId() {
  return `settings-${Date.now().toString(36)}-${(++requestSequence).toString(36)}-${Math.random().toString(36).slice(2, 10)}`
}
// Browser-only design data is lazy-loaded in Vite development. A native
// WebView always uses C++ ownership, including when served through HMR.
const preview = import.meta.env.DEV && !window.chrome?.webview
  ? import('./dev/preview').then(module => module.createPreviewBridge())
  : undefined
declare global {
  interface Window {
    chrome?: { webview?: {
      postMessage: (value: unknown) => void
      addEventListener: (name: 'message', callback: (event: MessageEvent) => void) => void
      removeEventListener: (name: 'message', callback: (event: MessageEvent) => void) => void
    } }
  }
}
export function send(value: JsonObject) {
  const command = { ...value, ...(value.action === 'ui.ready' ? { modelPatchVersion: 1 } : {}),
    requestId: value.requestId || requestId() }
  if (window.chrome?.webview) window.chrome.webview.postMessage(command)
  else void preview?.then(bridge => bridge.send(command))
  return command.requestId as string
}
export function listenNativeMessages(callback: (event: MessageEvent) => void) {
  const webview = window.chrome?.webview
  if (!webview) return
  webview.addEventListener('message', callback)
  return () => webview.removeEventListener('message', callback)
}
export function listenObjectLibraryThumbnails(callback: (reply: { id: string, requestId: string, source?: unknown, status?: string }) => void) {
  const receive = (value: JsonObject) => {
    if (value?.kind === 'objectLibraryThumbnail' && typeof value.id === 'string' && typeof value.requestId === 'string')
      callback({ id: value.id, requestId: value.requestId, source: value.source,
        ...(typeof value.status === 'string' ? { status: value.status } : {}) })
  }
  const stopNative = listenNativeMessages(event => receive(event.data))
  let disposed = false
  let stopPreview: (() => void) | undefined
  void preview?.then((bridge) => {
    if (!disposed) stopPreview = bridge.subscribeObjectLibraryThumbnails(receive)
  })
  return () => {
    disposed = true
    stopPreview?.()
    stopNative?.()
  }
}
export function listen(callback: (model: JsonObject) => void, onPresetUploadAck?: (operation: JsonObject) => void) {
  let current: JsonObject | undefined
  const event = (message: MessageEvent) => {
    if (message.data?.kind === 'model' && message.data.model) {
      current = retainNewerUserEdit(current, message.data.model)
      callback(current)
    } else if (message.data?.kind === 'modelPatch' && current && Array.isArray(message.data.removed) &&
        message.data.fields && typeof message.data.fields === 'object') {
      const { fields, removed } = message.data
      const next = { ...current }
      for (const key of removed) delete next[key]
      current = retainNewerUserEdit(current, { ...next, ...fields })
      callback(current)
    } else if (message.data?.kind === 'userEditPatch' && message.data.patch) {
      const patched = applyUserEditPatch(current, message.data.patch)
      if (patched && patched !== current) { current = patched; callback(current) }
    } else if (message.data?.type === 'presetUploadAck' && message.data.operation) {
      onPresetUploadAck?.(message.data.operation)
    }
  }
  let disposed = false
  let unsubscribe: (() => void) | undefined
  const stopNative = listenNativeMessages(event)
  void preview?.then((bridge) => {
    if (!disposed) unsubscribe = bridge.subscribe(callback)
  })
  return () => {
    disposed = true
    unsubscribe?.()
    stopNative?.()
  }
}
