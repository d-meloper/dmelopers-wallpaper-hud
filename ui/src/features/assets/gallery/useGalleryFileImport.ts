import { ref } from 'vue'

import type { JsonObject } from '../../../bridge'
import { requestId, send } from '../../../bridge'
import { fileChunks } from '../../../fileTransfer'

type FileStatus = 'waiting' | 'loading' | 'added' | 'duplicate' | 'failed'
export type GalleryImportResult = {
  index: number
  name: string
  status: FileStatus
  reason?: string
  thumbnailKey?: string
}
type Phase = 'begin' | 'fileBegin' | 'chunk' | 'fileFinish' | 'fileAbort' | 'commit'
type Transfer = {
  id: string
  galleryId: string
  context: JsonObject
  waiting?: {
    id: string
    phase: Phase
    timer: ReturnType<typeof setTimeout>
    finish: (message: JsonObject) => void
    fail: (reason: Error) => void
  }
}

const maxFiles = 4096

export function galleryImportResults(message: JsonObject): GalleryImportResult[] {
  if (!Array.isArray(message.files)) return []
  return message.files.flatMap((row: JsonObject) => {
    if (!Number.isSafeInteger(row?.index) || row.index < 0 || row.index >= maxFiles ||
      typeof row.name !== 'string' || !row.name || !['added', 'duplicate', 'failed'].includes(row.status)) return []
    return [{
      index: row.index, name: row.name, status: row.status,
      reason: typeof row.reason === 'string' ? row.reason : undefined,
      thumbnailKey: typeof row.thumbnailKey === 'string' && /^[a-f0-9]{64}$/.test(row.thumbnailKey) ? row.thumbnailKey : undefined,
    }]
  })
}

export function useGalleryFileImport() {
  const active = ref(false)
  const results = ref<GalleryImportResult[]>([])
  let current: Transfer | undefined

  function sendPhase(transfer: Transfer, phase: Phase | 'abort', id: string, fields: JsonObject) {
    send({ ...transfer.context, action: 'objectEditor.galleryUpload', galleryId: transfer.galleryId,
      batchId: transfer.id, phase, requestId: id, ...fields })
  }

  function reject(transfer: Transfer, reason: Error) {
    const pending = transfer.waiting
    if (!pending) return
    transfer.waiting = undefined
    clearTimeout(pending.timer)
    pending.fail(reason)
  }

  function receive(message: JsonObject) {
    const pending = current?.waiting
    if (!current || !pending || message.galleryId !== current.galleryId || message.requestId !== pending.id) return false
    const stage = message.kind === 'objectEditorGalleryUpload'
    const settled = message.kind === 'objectEditorGalleryFileImport' && message.source === 'drop' && pending.phase === 'commit'
    if (!stage && !settled) return false
    if (stage && message.status !== 'ok') {
      reject(current, new Error(typeof message.reason === 'string' ? message.reason : 'transfer-failed'))
    } else {
      current.waiting = undefined
      clearTimeout(pending.timer)
      pending.finish(message)
    }
    return true
  }

  function upload(transfer: Transfer, phase: Phase, fields: JsonObject = {}) {
    if (transfer !== current || transfer.waiting) return Promise.reject(new Error('canceled'))
    const id = requestId()
    return new Promise<JsonObject>((finish, fail) => {
      const timer = setTimeout(() => reject(transfer, new Error('timed-out')), phase === 'commit' ? 300_000 : 30_000)
      transfer.waiting = { id, phase, finish, fail, timer }
      try { sendPhase(transfer, phase, id, fields) }
      catch { reject(transfer, new Error('transfer-failed')) }
    })
  }

  function abort(transfer: Transfer) {
    try { sendPhase(transfer, 'abort', requestId(), {}) }
    catch { /* The native gallery also releases staging when its attachment closes. */ }
  }

  function cancel() {
    const transfer = current
    if (!transfer) return
    current = undefined
    active.value = false
    reject(transfer, new Error('canceled'))
    abort(transfer)
    results.value = []
  }

  async function importFiles(files: File[], context: JsonObject, galleryId: string) {
    if (active.value || !files.length) return []
    const transfer = { context, galleryId, id: requestId() }
    current = transfer
    active.value = true
    results.value = files.map((file, index) => ({
      index, name: file.name, status: index < maxFiles ? 'waiting' : 'failed',
      reason: index < maxFiles ? undefined : 'too-many-files',
    }))
    const count = Math.min(files.length, maxFiles)
    const staged = new Set<number>()
    try {
      await upload(transfer, 'begin', { count })
      for (let fileIndex = 0; fileIndex < count; ++fileIndex) {
        const file = files[fileIndex]!
        const result = results.value[fileIndex]!
        result.status = 'loading'
        try {
          await upload(transfer, 'fileBegin', { fileIndex, name: file.name, size: file.size })
          for await (const chunk of fileChunks(file)) await upload(transfer, 'chunk', { fileIndex, ...chunk })
          await upload(transfer, 'fileFinish', { fileIndex })
          staged.add(fileIndex)
        } catch (cause) {
          if (current !== transfer) return []
          result.status = 'failed'
          result.reason = cause instanceof DOMException ? 'unreadable' :
            cause instanceof Error ? cause.message : 'transfer-failed'
          await upload(transfer, 'fileAbort', { fileIndex })
        }
      }
      if (!staged.size) { abort(transfer); return [] }
      const receipt = await upload(transfer, 'commit')
      if (current !== transfer) return []
      const saved = galleryImportResults(receipt)
      for (const entry of saved) {
        if (staged.delete(entry.index)) results.value[entry.index] = entry
      }
      for (const index of staged) {
        const result = results.value[index]!
        result.status = 'failed'
        result.reason = 'save-failed'
      }
      return saved
    } catch (cause) {
      if (current !== transfer) return []
      abort(transfer)
      const reason = cause instanceof Error ? cause.message : 'transfer-failed'
      for (const result of results.value) if (result.status === 'waiting' || result.status === 'loading') {
        result.status = 'failed'
        result.reason = reason
      }
      return []
    } finally {
      if (current === transfer) {
        current = undefined
        active.value = false
      }
    }
  }
  return { active, results, importFiles, receive, cancel }
}
