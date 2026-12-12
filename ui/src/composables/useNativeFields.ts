import type { JsonObject } from '../bridge'
import type { InputCommitResult } from './useInputDraft'

import { onBeforeUnmount } from 'vue'

import { requestId, send } from '../bridge'

/** One bounded response owner shared by all permanent settings fields. */
export function useNativeFields(settingsFailure: (code: string) => string | undefined) {
  const previewOwner = requestId()
  const pending = new Map<string, {
    read: (snapshot: JsonObject) => string
    resolve: (value: InputCommitResult) => void
    failure?: typeof settingsFailure
  }>()
  function track(id: string, read: (snapshot: JsonObject) => string, failure?: typeof settingsFailure): Promise<InputCommitResult> {
    if (pending.size >= 64) return Promise.resolve({ error: '진행 중인 설정 저장을 기다려 주세요.' })
    return new Promise(resolve => pending.set(id, { read, resolve, failure }))
  }
  function commit(field: string, value: unknown): Promise<InputCommitResult> {
    if (pending.size >= 64) return Promise.resolve({ error: '진행 중인 설정 저장을 기다려 주세요.' })
    const id = requestId()
    const outcome = track(id, snapshot => String(snapshot.settings?.[field] ?? ''), settingsFailure)
    send({ action: 'settings.edit', field, value, requestId: id })
    return outcome
  }
  function preview(field: string, value: unknown) {
    send({ action: 'settings.edit', field, value, intent: 'preview', previewOwner })
  }
  function cancelPreview(field: string) {
    send({ action: 'settings.edit', field, intent: 'cancelPreview', previewOwner })
  }
  function receive(snapshot: JsonObject) {
    const receipts: JsonObject[] = [...(snapshot.fieldOperations || [])]
    if (snapshot.operation?.terminal && pending.has(snapshot.operation.requestId)) receipts.push(snapshot.operation)
    const consumed: string[] = []
    for (const receipt of receipts) {
      if (!receipt.terminal) continue
      const request = pending.get(receipt.requestId)
      if (request) {
        pending.delete(receipt.requestId)
        const failed = Number(receipt.hresult || 0) < 0 || !receipt.durable
        const code = typeof receipt.errorCode === 'string' ? receipt.errorCode : ''
        const message = request.failure?.(code) || receipt.message
          || (snapshot.settings?.language === 'en-US' ? 'The value could not be saved.' : '값을 저장하지 못했습니다.')
        request.resolve(failed ? { error: code && !message.includes(`[${code}]`) ? `${message} [${code}]` : message }
          : { durable: true, value: request.read(snapshot) })
      }
      if ((snapshot.fieldOperations || []).includes(receipt)) consumed.push(receipt.requestId)
    }
    if (consumed.length) send({ action: 'ui.consumeFields', requestIds: consumed })
  }
  function abandon(id: string) {
    const request = pending.get(id)
    if (!request) return
    pending.delete(id)
    request.resolve({ error: '' })
  }
  onBeforeUnmount(() => {
    for (const request of pending.values()) request.resolve({ error: '' })
    pending.clear()
  })
  return { commit, preview, cancelPreview, track, receive, abandon }
}
