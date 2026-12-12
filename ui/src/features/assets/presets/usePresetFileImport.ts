import { ref } from 'vue'

import type { JsonObject } from '../../../bridge'

import { requestId, send } from '../../../bridge'
import { fileChunks } from '../../../fileTransfer'

interface ImportResult {
  file: string
  status: 'waiting' | 'loading' | 'imported' | 'duplicate' | 'failed'
  message?: string
  errorCode?: string
}
interface UploadResponse {
  id: string
  timer: ReturnType<typeof setTimeout>
  complete: (operation: JsonObject) => void
  fail: (cause: Error) => void
}

class PresetImportError extends Error {
  readonly code: string

  constructor(code: string) {
    super(code)
    this.code = code
  }
}

export function usePresetFileImport() {
  const active = ref(false)
  const results = ref<ImportResult[]>([])
  let awaiting: UploadResponse | undefined
  let transferId: string | undefined
  let disposed = false

  function stopAwaiting(cause: Error) {
    const pending = awaiting
    if (!pending) return
    awaiting = undefined
    clearTimeout(pending.timer)
    pending.fail(cause)
  }

  function receiveOperation(operation?: JsonObject) {
    const pending = awaiting
    if (!pending || operation?.requestId !== pending.id || operation.terminal !== true) return
    awaiting = undefined
    clearTimeout(pending.timer)
    if (Number(operation.hresult ?? -1) < 0) {
      const code = typeof operation.errorCode === 'string' ? operation.errorCode : 'PRESET_IMPORT_FAILED'
      pending.fail(new PresetImportError(code))
    } else pending.complete(operation)
  }

  function upload(phase: 'begin' | 'chunk' | 'finish', properties: JsonObject = {}) {
    if (disposed || !transferId || awaiting) return Promise.reject(new PresetImportError('PRESET_IMPORT_CLOSED'))
    const id = requestId()
    return new Promise<JsonObject>((complete, fail) => {
      const timer = setTimeout(() => stopAwaiting(new PresetImportError('PRESET_IMPORT_TIMEOUT')), phase === 'finish' ? 300_000 : 30_000)
      awaiting = { id, timer, complete, fail }
      try { send({ action: 'preset.upload', phase, transferId, requestId: id, ...properties }) }
      catch (cause) { stopAwaiting(cause instanceof Error ? cause : new Error(String(cause))) }
    })
  }

  function abort() {
    if (!transferId) return
    const target = transferId
    transferId = undefined
    try { send({ action: 'preset.upload', phase: 'abort', transferId: target }) }
    catch { /* The native window also cleans up abandoned transfers. */ }
  }

  async function importFiles(files: File[]) {
    if (active.value || disposed || !files.length) return
    results.value = files.map(file => ({ file: file.name, status: 'waiting' }))
    active.value = true
    try {
      for (const [index, file] of files.entries()) {
        if (disposed) break
        const result = results.value[index]
        result.status = 'loading'
        transferId = requestId()
        try {
          await upload('begin', { name: file.name, size: file.size })
          for await (const chunk of fileChunks(file)) await upload('chunk', chunk)
          const receipt = await upload('finish')
          const diagnostic = Array.isArray(receipt.diagnostics)
            ? receipt.diagnostics.find((value: JsonObject) => value?.kind === 'preset-import')
            : undefined
          if (diagnostic?.status === 'duplicate') result.status = 'duplicate'
          else if (receipt.durable === true && diagnostic?.status === 'imported') result.status = 'imported'
          else throw new PresetImportError('PRESET_IMPORT_NOT_DURABLE')
          if (diagnostic?.name && diagnostic.name !== file.name.replace(/\.hudpreset$/i, '')) {
            result.message = String(diagnostic.name)
          }
          transferId = undefined
        } catch (cause) {
          result.status = 'failed'
          result.errorCode = cause instanceof PresetImportError ? cause.code : 'PRESET_IMPORT_FAILED'
          abort()
        }
      }
    } finally {
      active.value = false
    }
  }

  function dispose() {
    disposed = true
    stopAwaiting(new PresetImportError('PRESET_IMPORT_CLOSED'))
    abort()
  }

  return { active, results, importFiles, receiveOperation, dispose }
}
