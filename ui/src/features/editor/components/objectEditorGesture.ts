import type { InputCommitResult } from '../../../composables/useInputDraft'

export type EditorGesturePhase = 'preview' | 'commit' | 'cancel'

type Intent<Value> = {
  value: Value
  interactionId: string
  phase: EditorGesturePhase
  owner: string
  canvasBase?: string
}

/** Keep one latest unsent sample per gesture and preserve its terminal intent. */
export function createObjectEditorGestureQueue<Value>(submit: (intent: Intent<Value>) => Promise<InputCommitResult>) {
  const queued: Intent<Value>[] = []
  let running = false
  let idle = Promise.resolve<InputCommitResult>({})
  let ownerVersion = 0
  let pendingError = ''

  async function processQueue() {
    let result: InputCommitResult = {}
    try {
      while (queued.length) {
        const intent = queued.shift()!
        const version = ownerVersion
        try { result = await submit(intent) }
        catch (error) { result = { error: String(error) } }
        if (version === ownerVersion) pendingError = result.error || ''
        const next = queued[0]
        if (result.error && next?.interactionId === intent.interactionId && next.phase === 'preview') queued.shift()
      }
      return result
    } finally { running = false }
  }

  function send(intent: Intent<Value>) {
    const last = queued.at(-1)
    if (last?.interactionId === intent.interactionId) {
      if (last.phase === 'preview' || intent.phase !== 'preview') queued[queued.length - 1] = intent
    } else queued.push(intent)
    if (!running) {
      running = true
      idle = processQueue()
    }
    return idle
  }

  async function takeError() {
    const submitted = idle
    const version = ownerVersion
    await submitted
    if (submitted !== idle || version !== ownerVersion) return ''
    const error = pendingError
    pendingError = ''
    return error
  }

  function discard() {
    ++ownerVersion
    queued.length = 0
    pendingError = ''
  }

  return { send, takeError, discard }
}
