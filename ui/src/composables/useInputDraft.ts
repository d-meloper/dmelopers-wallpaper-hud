import type { MaybeRefOrGetter } from 'vue'

import { computed, onBeforeUnmount, ref, toValue, watch } from 'vue'

import { useInputGesture } from './useInputGesture'

export interface InputCommitResult { error?: string, value?: string, durable?: boolean, restoreValue?: true }
export interface InputDraftOptions {
  value: MaybeRefOrGetter<string>
  disabled?: MaybeRefOrGetter<boolean>
  ownerKey?: MaybeRefOrGetter<unknown>
  acceptInput?: (candidate: string) => boolean
  change?: (candidate: string) => void
  preview?: (candidate: string) => void
  commit: (candidate: string) => void | InputCommitResult | Promise<void | InputCommitResult>
  cancel?: () => void
}
/** UI draft/gesture adapter. Domain validation and persistence stay native. */
export function useInputDraft(options: InputDraftOptions) {
  const draft = ref(toValue(options.value))
  const focused = ref(false)
  const composing = ref(false)
  const error = ref('')
  const pending = ref(false)
  const dirty = computed(() => draft.value !== toValue(options.value))
  let submitted: string | undefined
  let submittedVersion = -1
  let submittedOwner: unknown
  const previewing = ref(false)
  let lastPreview: string | undefined
  let lastFailed = false
  let serial = 0
  let draftVersion = 0
  let commitAfterComposition = false
  let discardComposition = false
  let compositionEnter = false
  let compositionGuard = false
  let compositionTimer: ReturnType<typeof setTimeout> | undefined
  let compositionWait: { promise: Promise<void>, resolve: () => void } | undefined
  const disabled = () => toValue(options.disabled) === true
  let gestureBaseline = draft.value
  const gesture = useInputGesture({ start: (continued) => { if (!continued) gestureBaseline = draft.value },
    complete: () => { if (previewing.value || draft.value !== gestureBaseline) commit('gesture') }, cancel: () => cancel(), disabled })
  watch(() => toValue(options.value), (value, previous) => {
    if (!composing.value && !pending.value && !previewing.value && draft.value === previous) draft.value = value
    if (!pending.value && draft.value === value) error.value = ''
    if (value !== previous && !pending.value) submitted = undefined
  })
  function settleComposition() {
    const waiting = compositionWait
    compositionWait = undefined
    waiting?.resolve()
  }
  function waitForComposition() {
    if (!composing.value || discardComposition) return
    if (!compositionWait) {
      let resolve!: () => void
      const promise = new Promise<void>(complete => { resolve = complete })
      compositionWait = { promise, resolve }
    }
    return compositionWait.promise
  }
  function cancel() {
    ++serial
    pending.value = false
    submitted = undefined
    lastFailed = false
    commitAfterComposition = false
    discardComposition ||= composing.value
    draft.value = toValue(options.value)
    error.value = ''
    gesture.clear()
    previewing.value = false
    lastPreview = undefined
    settleComposition()
    options.cancel?.()
  }
  function commit(source: 'explicit' | 'blur' | 'gesture' = 'explicit') {
    if (disabled() || composing.value || discardComposition || gesture.active.value) return
    const candidate = draft.value
    const version = draftVersion
    const owner = toValue(options.ownerKey)
    if (!pending.value && candidate === toValue(options.value)) {
      if (previewing.value) { previewing.value = false; lastPreview = undefined; options.cancel?.() }
      return
    }
    const sameSubmission = candidate === submitted && version === submittedVersion && owner === submittedOwner
    if (sameSubmission && (pending.value || (lastFailed ? source !== 'explicit' : !previewing.value))) return
    submitted = candidate
    submittedVersion = version
    submittedOwner = owner
    lastFailed = false
    const token = ++serial
    pending.value = true
    error.value = ''
    let outcome: ReturnType<InputDraftOptions['commit']>
    try { outcome = options.commit(candidate) }
    catch (cause) { outcome = { error: cause instanceof Error ? cause.message : String(cause) } }
    void Promise.resolve(outcome).then((result) => {
      if (token !== serial || owner !== toValue(options.ownerKey)) return
      pending.value = false
      if (draftVersion !== version || draft.value !== candidate) return
      const completed: InputCommitResult = result || {}
      if (completed.restoreValue) { cancel(); return }
      error.value = completed.error || ''
      if (!error.value) { previewing.value = false; lastPreview = undefined }
      lastFailed = !!error.value
      if (!error.value && completed.value !== undefined) draft.value = completed.value
    }, (cause) => {
      if (token !== serial || owner !== toValue(options.ownerKey)) return
      pending.value = false
      if (draftVersion === version && draft.value === candidate) { error.value = cause instanceof Error ? cause.message : String(cause); lastFailed = true }
    })
  }
  function input(event: Event) {
    if (discardComposition) return
    const control = event.target as HTMLInputElement | HTMLTextAreaElement
    if (options.acceptInput) {
      if (composing.value) return
      if (!options.acceptInput(control.value)) {
        const caret = control.selectionStart
        const added = (event as InputEvent).data?.length ?? Math.max(0, control.value.length - draft.value.length)
        control.value = draft.value
        if (caret !== null) {
          const position = Math.max(0, Math.min(control.value.length, caret - added))
          control.setSelectionRange(position, position)
        }
        return
      }
    }
    set(control.value)
    if (!composing.value && !disabled()) options.change?.(draft.value)
  }
  function set(value: string) {
    if (value !== draft.value) { ++draftVersion; error.value = ''; if (value !== submitted) submitted = undefined }
    draft.value = value
    if (!composing.value && !discardComposition && !disabled() && options.preview && value !== lastPreview) {
      lastPreview = value; previewing.value = true; options.preview(value)
    }
  }
  function compositionStart() {
    composing.value = true
    compositionEnter = compositionGuard = false
  }
  function compositionEnd(event: CompositionEvent) {
    composing.value = false
    settleComposition()
    compositionGuard = true
    clearTimeout(compositionTimer)
    if (discardComposition) {
      discardComposition = false
      draft.value = toValue(options.value)
      commitAfterComposition = false
    } else input(event)
    compositionTimer = setTimeout(() => {
      if (!compositionEnter) compositionGuard = false
      if (commitAfterComposition) { commitAfterComposition = false; commit('blur') }
    }, 0)
  }
  function blur() {
    focused.value = false
    if (composing.value) commitAfterComposition = true
    else if (!gesture.active.value) commit('blur')
  }
  function focus() {
    focused.value = true
    // The previous focus owner may never receive the Enter keyup.
    if (!composing.value) compositionEnter = compositionGuard = false
  }
  function keydown(event: KeyboardEvent) {
    if (composing.value || event.isComposing || event.keyCode === 229) {
      if (event.key === 'Enter') compositionEnter = true
      return
    }
    if (event.key === 'Enter') {
      if (compositionGuard || compositionEnter) return
      if (event.target instanceof HTMLTextAreaElement && event.shiftKey) return
      event.preventDefault()
      event.stopPropagation()
      if (event.repeat) return
      commit()
    } else if (event.key === 'Escape') {
      event.preventDefault()
      event.stopPropagation()
      cancel()
    }
  }
  function keyup(event: KeyboardEvent) {
    if (event.key === 'Enter') compositionEnter = compositionGuard = false
  }
  watch(() => toValue(options.ownerKey), cancel)
  onBeforeUnmount(() => {
    ++serial
    clearTimeout(compositionTimer)
    settleComposition()
    if (previewing.value) options.cancel?.()
  })
  return { draft, focused, composing, dirty, error, pending, previewing, commit, cancel, set, gesture, waitForComposition,
    inputProps: { onFocus: focus, onBlur: blur, onInput: input, onKeydown: keydown,
      onKeyup: keyup, onCompositionstart: compositionStart, onCompositionend: compositionEnd },
  }
}
