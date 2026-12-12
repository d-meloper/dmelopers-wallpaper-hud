import type { Ref } from 'vue'

import { computed, onBeforeUnmount, ref, watch } from 'vue'

import type { JsonObject } from '../../../bridge'

// Adapted from Block Pet's preset cards. The native catalog owns the order.
export function useLibraryReorder(options: {
  entries: Ref<JsonObject[]>
  groupId: (entry: JsonObject) => string
  container: Ref<HTMLElement | undefined>
  disabled: Ref<boolean>
  owner: Ref<string>
  commit: (id: string, beforeId?: string) => void
}) {
  const draggedId = ref<string>()
  const dropTarget = ref<{ id: string, after: boolean }>()
  const dropAtGroupEnd = ref(false)
  const draggedEntry = computed(() => options.entries.value.find(entry => String(entry.id) === draggedId.value))
  let pointerDrag: {
    pointerId: number
    handle: HTMLElement
    startX: number
    startY: number
    x: number
    y: number
    moved: boolean
  } | undefined
  let dragFrame: number | undefined

  function sameGroup(entry: JsonObject, source: JsonObject) {
    return !!entry.favorite === !!source.favorite && options.groupId(entry) === options.groupId(source)
  }

  function endDrag() {
    const drag = pointerDrag
    pointerDrag = undefined
    draggedId.value = undefined
    dropTarget.value = undefined
    dropAtGroupEnd.value = false
    if (dragFrame !== undefined) cancelAnimationFrame(dragFrame)
    dragFrame = undefined
    try {
      if (drag?.handle.hasPointerCapture(drag.pointerId)) drag.handle.releasePointerCapture(drag.pointerId)
    } catch { /* A removed handle may have already lost its capture. */ }
  }

  function updateDropTarget(x: number, y: number) {
    const source = draggedEntry.value
    const container = options.container.value
    let target: { id: string, after: boolean } | undefined
    let atGroupEnd = false
    if (source && container && !options.disabled.value) {
      const hit = document.elementFromPoint(x, y)
      const card = hit?.closest<HTMLElement>('[data-library-id]')
      if (card && container.contains(card)) {
        const entry = options.entries.value.find(candidate => String(candidate.id) === card.dataset.libraryId)
        if (entry && String(entry.id) !== draggedId.value && sameGroup(entry, source)) {
          const rect = card.getBoundingClientRect()
          target = { id: String(entry.id), after: x >= rect.left + rect.width / 2 }
        }
      } else {
        const groupEnd = hit?.closest<HTMLElement>('[data-library-group-end]')
        atGroupEnd = !!groupEnd && container.contains(groupEnd)
          && groupEnd.dataset.libraryGroupEnd === options.groupId(source)
      }
    }
    if (dropTarget.value?.id !== target?.id || dropTarget.value?.after !== target?.after) dropTarget.value = target
    dropAtGroupEnd.value = atGroupEnd
  }

  function updatePointerDrag() {
    dragFrame = undefined
    const drag = pointerDrag
    const scroller = options.container.value
    if (!drag?.moved || !scroller) return
    if (options.disabled.value || !draggedEntry.value) {
      endDrag()
      return
    }
    const rect = scroller.getBoundingClientRect()
    let direction = 0
    if (drag.x >= rect.left && drag.x <= rect.right) {
      if (drag.y < Math.max(0, rect.top) + 40) direction = -1
      else if (drag.y > Math.min(window.innerHeight, rect.bottom) - 40) direction = 1
    }
    const previous = direction ? scroller.scrollTop : 0
    if (direction) scroller.scrollTop = previous + direction * 12
    updateDropTarget(drag.x, drag.y)
    if (direction && scroller.scrollTop !== previous) dragFrame = requestAnimationFrame(updatePointerDrag)
  }

  function startPointerDrag(event: PointerEvent, entry: JsonObject) {
    if (event.button !== 0 || !event.isPrimary || pointerDrag || options.disabled.value) return
    event.preventDefault()
    const handle = event.currentTarget as HTMLElement
    try {
      handle.setPointerCapture(event.pointerId)
    } catch {
      return
    }
    handle.focus()
    pointerDrag = { pointerId: event.pointerId, handle, startX: event.clientX, startY: event.clientY, x: event.clientX, y: event.clientY, moved: false }
    draggedId.value = String(entry.id)
  }

  function movePointerDrag(event: PointerEvent) {
    const drag = pointerDrag
    if (!drag || event.pointerId !== drag.pointerId) return
    event.preventDefault()
    if (options.disabled.value || !draggedEntry.value || event.buttons === 0) {
      endDrag()
      return
    }
    drag.x = event.clientX
    drag.y = event.clientY
    drag.moved ||= Math.hypot(drag.x - drag.startX, drag.y - drag.startY) >= 6
    if (!drag.moved) return
    if (dragFrame === undefined) dragFrame = requestAnimationFrame(updatePointerDrag)
  }

  function finishPointerDrag(event: PointerEvent) {
    const drag = pointerDrag
    if (!drag || event.pointerId !== drag.pointerId) return
    event.preventDefault()
    if (drag.moved) updateDropTarget(event.clientX, event.clientY)
    const id = draggedId.value
    const target = dropTarget.value
    const source = draggedEntry.value
    const valid = drag.moved && id && source && !options.disabled.value && (target || dropAtGroupEnd.value)
    endDrag()
    if (!valid) return
    const group = options.entries.value.filter(entry => sameGroup(entry, source))
    const nextId = (entryId: string) => group[group.findIndex(entry => String(entry.id) === entryId) + 1]?.id
    const beforeId = target ? target.after ? nextId(target.id) : target.id : undefined
    if (beforeId !== id && beforeId !== nextId(id)) options.commit(id, beforeId)
  }

  function cancelPointerDrag(event: PointerEvent) {
    if (event.pointerId === pointerDrag?.pointerId) endDrag()
  }

  function onMoveKeydown(event: KeyboardEvent, entry: JsonObject) {
    if (event.key === 'Escape') {
      event.preventDefault()
      endDrag()
      return
    }
    if (!event.altKey || !['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'].includes(event.key)) return
    event.preventDefault()
    if (options.disabled.value) return
    const group = options.entries.value.filter(candidate => sameGroup(candidate, entry))
    const index = group.findIndex(candidate => candidate.id === entry.id)
    const backwards = event.key === 'ArrowUp' || event.key === 'ArrowLeft'
    if (index < 0 || (backwards ? index === 0 : index === group.length - 1)) return
    options.commit(String(entry.id), group[backwards ? index - 1 : index + 2]?.id)
  }

  watch(options.disabled, (disabled) => {
    if (disabled) endDrag()
  })
  watch(options.owner, endDrag)
  watch(draggedEntry, (entry) => {
    if (!entry) endDrag()
  })
  onBeforeUnmount(endDrag)
  return { draggedId, draggedEntry, dropTarget, dropAtGroupEnd, startPointerDrag, movePointerDrag, finishPointerDrag, cancelPointerDrag, onMoveKeydown }
}
