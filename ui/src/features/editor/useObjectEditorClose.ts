import { computed, shallowRef } from 'vue'

interface CloseScope {
  session: string
  targetVersion: string
}

export interface ObjectEditorCloseRequest extends CloseScope {
  closeToken: string
}

interface CloseAdmission {
  applied?: boolean
  error?: string
}

interface ObjectEditorCloseOptions {
  scope: () => CloseScope | undefined
  flushes: () => Iterable<() => string | Promise<string>>
  pending: () => Iterable<PromiseLike<CloseAdmission>>
  targetChanges?: () => Iterable<PromiseLike<CloseAdmission>>
  waitForTarget?: () => string | Promise<string>
  finish: (request: ObjectEditorCloseRequest, accepted: boolean, error: string, retryForTargetVersion?: string) => void
  failureMessage: () => string
}

function closeRequest(message: unknown): ObjectEditorCloseRequest | undefined {
  if (typeof message !== 'object' || !message) return
  const value = message as Partial<ObjectEditorCloseRequest>
  if (typeof value.closeToken !== 'string' || !value.closeToken ||
    typeof value.session !== 'string' || !value.session || typeof value.targetVersion !== 'string') return
  return { closeToken: value.closeToken, session: value.session, targetVersion: value.targetVersion }
}

function sameScope(request: CloseScope, scope: CloseScope | undefined) {
  return !!scope && request.session === scope.session && request.targetVersion === scope.targetVersion
}

export function useObjectEditorClose(options: ObjectEditorCloseOptions) {
  const closing = shallowRef<ObjectEditorCloseRequest>()
  const active = computed(() => !!closing.value)
  let acknowledged = false
  let retargeting = false
  const targetChanges = new Set<PromiseLike<CloseAdmission>>()

  function cancel(notifyHost = true) {
    const current = closing.value
    closing.value = undefined
    if (current && notifyHost && !acknowledged) options.finish(current, false, '')
    acknowledged = false
    retargeting = false
    targetChanges.clear()
  }

  function settled(message: unknown) {
    const current = closing.value
    const receipt = closeRequest(message)
    if (current && receipt?.closeToken === current.closeToken && sameScope(current, receipt)) cancel(false)
  }

  function followTargetChange() {
    if (!closing.value || acknowledged) return false
    for (const promise of options.targetChanges?.() ?? []) targetChanges.add(promise)
    retargeting = targetChanges.size > 0
    return retargeting
  }

  async function request(message: unknown) {
    const parsed = closeRequest(message)
    if (!parsed) return
    const offered: ObjectEditorCloseRequest = parsed
    if (closing.value?.closeToken === offered.closeToken) return
    if (closing.value || !sameScope(offered, options.scope())) {
      options.finish(offered, false, '')
      return
    }
    closing.value = offered
    acknowledged = false
    let targetApplied = false
    const observed = new Set<PromiseLike<CloseAdmission>>()
    function admissions() {
      for (const promise of options.targetChanges?.() ?? []) targetChanges.add(promise)
      return [...options.pending(), ...targetChanges].flatMap(promise => {
        if (observed.has(promise)) return []
        observed.add(promise)
        return [Promise.resolve(promise).then(result => {
          if (result.applied && targetChanges.has(promise)) targetApplied = true
          return result.error || ''
        }, options.failureMessage)]
      })
    }
    function stillCurrent() {
      if (closing.value !== offered) return false
      const scope = options.scope()
      if (sameScope(offered, scope) || (retargeting && scope?.session === offered.session)) return true
      cancel()
      return false
    }
    let error = ''
    try {
      let pending = admissions()
      const flush = [...options.flushes()].map(run => {
        try { return Promise.resolve(stillCurrent() ? run() : '') }
        catch (cause) { return Promise.reject(cause) }
      })
      for (const result of await Promise.allSettled(flush)) {
        if (!stillCurrent()) return
        error ||= result.status === 'fulfilled' ? result.value : options.failureMessage()
      }
      // A held control can enqueue its final edit while another acknowledgement is in flight.
      pending.push(...admissions())
      while (pending.length) {
        const results = await Promise.all(pending)
        if (!stillCurrent()) return
        error ||= results.find(Boolean) || ''
        pending = admissions()
      }
      if (!error && targetApplied && options.waitForTarget) error = await options.waitForTarget()
    } catch {
      error ||= options.failureMessage()
    }
    if (!stillCurrent()) return
    acknowledged = true
    const retry = retargeting && targetApplied && !error ? options.scope()?.targetVersion : undefined
    options.finish(offered, !error && !retargeting, error, retry)
  }

  return { active, request, cancel, settled, followTargetChange }
}
