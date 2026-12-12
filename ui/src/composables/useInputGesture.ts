import { computed, onBeforeUnmount, ref } from 'vue'

const adjustmentKeys = new Set(['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End', 'PageUp', 'PageDown'])
export const isAdjustmentKey = (key: string) => adjustmentKeys.has(key)

/** Completion boundaries only; changes during a gesture belong to UI drafts. */
export function useInputGesture(options: {
  complete: () => void, start?: (continued: boolean) => void, cancel?: (pointer: boolean) => void, disabled?: () => boolean,
  exclusivePointer?: boolean, trackPointerModifiers?: boolean,
}) {
  const kind = ref<'pointer' | 'keyboard' | 'wheel'>()
  const pointerModifierActive = ref(false)
  const held = new Set<string>()
  let wheelTimer: ReturnType<typeof setTimeout> | undefined
  let timerGeneration = 0
  const pointerEnds = ['pointerup', 'mouseup', 'touchend'] as const
  function clear() {
    ++timerGeneration
    clearTimeout(wheelTimer)
    wheelTimer = undefined
    held.clear()
    pointerModifierActive.value = false
    if (kind.value === 'pointer' && options.trackPointerModifiers) {
      window.removeEventListener('keydown', updatePointerModifiers, true)
      window.removeEventListener('keyup', updatePointerModifiers, true)
    }
    kind.value = undefined
    for (const name of pointerEnds) window.removeEventListener(name, finish)
    window.removeEventListener('pointercancel', cancel)
    window.removeEventListener('touchcancel', cancel)
    window.removeEventListener('keyup', keyup)
    window.removeEventListener('blur', finish)
  }
  function finish() {
    const active = kind.value !== undefined
    clear()
    if (active && !options.disabled?.()) options.complete()
  }
  function cancel() {
    const input = kind.value
    clear()
    if (input) options.cancel?.(input === 'pointer')
  }
  function begin(next: 'pointer' | 'keyboard' | 'wheel') {
    if (options.disabled?.() || kind.value === next) return
    const continued = kind.value === 'wheel'
    if (continued) clear()
    else finish()
    kind.value = next
    options.start?.(continued)
    if (next === 'pointer') {
      for (const name of pointerEnds) window.addEventListener(name, finish)
      window.addEventListener('pointercancel', cancel)
      window.addEventListener('touchcancel', cancel)
      if (options.trackPointerModifiers) {
        window.addEventListener('keydown', updatePointerModifiers, true)
        window.addEventListener('keyup', updatePointerModifiers, true)
      }
    } else if (next === 'keyboard') window.addEventListener('keyup', keyup)
    window.addEventListener('blur', finish)
  }
  function updatePointerModifiers(event: Pick<KeyboardEvent, 'ctrlKey' | 'shiftKey'>) {
    pointerModifierActive.value = event.ctrlKey || event.shiftKey
  }
  function beginPointer(event?: MouseEvent | TouchEvent) {
    begin('pointer')
    if (kind.value === 'pointer' && options.trackPointerModifiers && event) updatePointerModifiers(event)
  }
  function keydown(event: KeyboardEvent) {
    if (event.key === 'Escape' && kind.value !== undefined) {
      event.preventDefault(); event.stopPropagation(); cancel(); return
    }
    if (!isAdjustmentKey(event.key) || event.isComposing || event.keyCode === 229) return
    if (options.exclusivePointer && kind.value === 'pointer') {
      event.preventDefault()
      event.stopPropagation()
      return
    }
    begin('keyboard')
    if (kind.value === 'keyboard') held.add(event.key)
  }
  function keyup(event: KeyboardEvent) {
    if (kind.value !== 'keyboard' || !isAdjustmentKey(event.key)) return
    held.delete(event.key)
    if (!held.size) finish()
  }
  function wheel() {
    if (options.exclusivePointer && kind.value === 'pointer') return
    begin('wheel')
    if (kind.value !== 'wheel') return
    clearTimeout(wheelTimer)
    const generation = ++timerGeneration
    wheelTimer = setTimeout(() => { if (generation === timerGeneration && kind.value === 'wheel') finish() }, 150)
  }
  onBeforeUnmount(clear)
  return { active: computed(() => kind.value !== undefined), pointer: computed(() => kind.value === 'pointer'),
    pointerModifierActive, beginPointer, keydown, keyup, wheel, finish, cancel, clear }
}
