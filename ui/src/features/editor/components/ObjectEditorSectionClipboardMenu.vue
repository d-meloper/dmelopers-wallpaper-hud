<script setup lang="ts">
import { Button as AButton, Dropdown as ADropdown, Menu as AMenu } from 'ant-design-vue'
import { useEventListener } from '@vueuse/core'
import { computed, nextTick, onBeforeUnmount, ref, shallowRef, watch } from 'vue'
import type { VNode } from 'vue'
import type { JsonObject } from '../../../bridge'
import { useObjectEditorControls } from './objectEditorControls'
import type { LayoutItem } from './objectEditorLayout'
import { sectionClipboardFields } from './objectEditorSectionClipboard'
import type { SectionClipboardAvailability, SectionClipboardSurface } from './objectEditorSectionClipboard'

const props = defineProps<{ label: string, surface: SectionClipboardSurface, items?: readonly LayoutItem[],
  rows?: readonly JsonObject[], itemSection?: boolean }>()
const { sectionClipboard, imageRow, sizeModeRow, translate: tr } = useObjectEditorControls()
const AMenuItem = AMenu.Item
const AMenuDivider = AMenu.Divider
const trigger = ref<{ $el?: HTMLElement }>()
const open = ref(false)
const opening = ref(false)
const keyboardOpen = ref<'first' | 'last'>()
const availability = shallowRef<SectionClipboardAvailability>()
const fields = computed(() => sectionClipboardFields(props.items ?? [], props.rows ?? [], imageRow, sizeModeRow))
const queryKey = computed(() => JSON.stringify([sectionClipboard.generation.value, props.surface, props.itemSection, fields.value]))
const unavailable = sectionClipboard.unavailable
const label = computed(() => tr(`${props.label} 더보기`, `More options for ${props.label}`))
const menuDocument = computed(() => open.value || opening.value ? trigger.value?.$el?.ownerDocument : undefined)
let openRequest = 0
let unmounted = false
let focusObserver: ResizeObserver | undefined

function closeMenu() {
  ++openRequest
  opening.value = false
  open.value = false
  keyboardOpen.value = undefined
  focusObserver?.disconnect()
  focusObserver = undefined
}

async function changeOpen(next: boolean) {
  if (!next || opening.value) { closeMenu(); return }
  if (unavailable.value || open.value) return
  if (!fields.value.length && !props.itemSection) {
    availability.value = undefined
    open.value = true
    return
  }

  const request = ++openRequest
  opening.value = true
  try {
    const result = await sectionClipboard.query(props.surface, fields.value, props.itemSection)
    if (request !== openRequest || !result || unavailable.value) return
    // Keep the admitted items mounted through the dropdown's leave animation.
    availability.value = result
    open.value = true
  } finally {
    if (request === openRequest) opening.value = false
  }
}

function openFromKeyboard(event: KeyboardEvent) {
  if (event.isComposing || event.keyCode === 229 || unavailable.value) return
  if (event.key === 'Tab') {
    if (opening.value || open.value) closeMenu()
    return
  }
  if (!['ArrowDown', 'ArrowUp', 'Enter', ' '].includes(event.key)) return
  event.preventDefault()
  if (event.repeat || opening.value || open.value) return
  keyboardOpen.value = event.key === 'ArrowUp' ? 'last' : 'first'
  void changeOpen(true)
}

function enabledItems(menu: HTMLElement) {
  return [...menu.querySelectorAll<HTMLElement>('[role="menuitem"]:not([aria-disabled="true"])')]
}

function focusOpenMenu(vnode: VNode) {
  const menu = (vnode.el as HTMLElement | null)?.closest<HTMLElement>('[role="menu"]')
  const position = keyboardOpen.value
  if (!menu || !open.value || !position) return
  // Ant mounts the menu before showing it. Move focus after the popup has a layout.
  const observer = new ResizeObserver(() => {
    if (focusObserver !== observer || !menu.getClientRects().length) return
    observer.disconnect()
    focusObserver = undefined
    if (menu.ownerDocument.activeElement !== trigger.value?.$el) return
    const items = enabledItems(menu)
    const target = position === 'last' ? items.at(-1) : items[0]
    target?.focus({ preventScroll: true })
  })
  focusObserver?.disconnect()
  focusObserver = observer
  observer.observe(menu)
}

function menuKeydown(event: KeyboardEvent) {
  if (!open.value || event.isComposing || event.keyCode === 229) return
  if (event.key === 'Tab') {
    closeMenu()
    trigger.value?.$el?.focus({ preventScroll: true })
    return
  }
  const items = enabledItems(event.currentTarget as HTMLElement)
  const index = items.indexOf(event.target as HTMLElement)
  if (index < 0) return
  if (event.key === ' ') {
    event.preventDefault()
    choose(items[index].dataset.menuId)
    return
  }
  const movement = {
    ArrowDown: (index + 1) % items.length,
    ArrowUp: (index + items.length - 1) % items.length,
    Home: 0,
    End: items.length - 1,
  } as const
  if (!Object.hasOwn(movement, event.key)) return
  event.preventDefault()
  items[movement[event.key as keyof typeof movement]]?.focus({ preventScroll: true })
}

watch([sectionClipboard.scope, unavailable, queryKey], closeMenu)
useEventListener(menuDocument, 'pointerdown', event => {
  if (opening.value && event.target instanceof Node && !trigger.value?.$el?.contains(event.target)) closeMenu()
}, true)
useEventListener(menuDocument, 'keydown', event => {
  if (!('key' in event) || event.key !== 'Escape' || (!open.value && !opening.value)) return
  event.preventDefault()
  closeMenu()
  trigger.value?.$el?.focus({ preventScroll: true })
}, true)
onBeforeUnmount(() => {
  unmounted = true
  closeMenu()
})

function choose(key: unknown) {
  const available = availability.value
  if (!open.value || unavailable.value || !available) return
  if ((key === 'copy' && available.canCopy) || (key === 'paste' && available.canPaste) ||
      (key === 'reset' && available.canReset) ||
      (key === 'ejectItem' && available.showEjectItem && available.canEjectItem) ||
      (key === 'deleteItem' && available.showDeleteItem && available.canDeleteItem)) {
    const { surface, itemSection } = props
    const focusTarget = keyboardOpen.value ? trigger.value?.$el : undefined
    const focusScope = sectionClipboard.scope.value
    closeMenu()
    focusTarget?.focus({ preventScroll: true })
    const readFields = () => unmounted || props.surface !== surface || props.itemSection !== itemSection
      ? undefined : fields.value
    const submission = sectionClipboard.submit(key, surface, readFields, key === 'paste' ? available.clipboardRevision : undefined, itemSection)
    if (focusTarget) void submission.then(async () => {
      await nextTick()
      if (unmounted || unavailable.value || focusScope !== sectionClipboard.scope.value || !focusTarget.isConnected) return
      const doc = focusTarget.ownerDocument
      if (doc.activeElement === doc.body) focusTarget.focus({ preventScroll: true })
    })
  }
}
</script>

<template>
  <ADropdown :open="open" :trigger="['click']" :disabled="unavailable" placement="bottomRight"
    @update:open="changeOpen">
    <AButton ref="trigger" type="text" size="small" class="object-editor-section-more preference-icon-action" :aria-label="label"
      :title="open || opening ? undefined : label"
      aria-haspopup="menu" :aria-expanded="open" :aria-busy="opening || undefined" :disabled="unavailable"
      @keydown="openFromKeyboard">
      <template #icon><span class="object-editor-section-more-icon i-lucide:ellipsis" aria-hidden="true" /></template>
    </AButton>
    <template #overlay>
      <AMenu class="object-editor-clipboard-menu" @click="({ key }) => choose(key)" @keydown="menuKeydown">
        <template v-if="availability?.showEjectItem || availability?.showDeleteItem">
          <AMenuItem v-if="availability?.showEjectItem" key="ejectItem" :disabled="!availability?.canEjectItem">
            {{ tr('실행 객체 꺼내기', 'Eject launch object') }}
          </AMenuItem>
          <AMenuItem v-if="availability?.showDeleteItem" key="deleteItem" danger :disabled="!availability?.canDeleteItem">
            {{ tr('실행 객체 삭제', 'Delete launch object') }}
          </AMenuItem>
          <AMenuDivider />
        </template>
        <AMenuItem key="copy" :disabled="!availability?.canCopy">{{ tr('속성 복사', 'Copy properties') }}</AMenuItem>
        <AMenuItem key="paste" :disabled="!availability?.canPaste">{{ tr('속성 붙여넣기', 'Paste properties') }}</AMenuItem>
        <AMenuDivider :key="open && keyboardOpen ? 'keyboard-focus' : 'divider'" @vue:mounted="focusOpenMenu" />
        <AMenuItem key="reset" :disabled="!availability?.canReset">{{ tr('속성 초기화', 'Reset properties') }}</AMenuItem>
      </AMenu>
    </template>
  </ADropdown>
</template>

<style scoped>
.object-editor-section-more { margin-inline-start:auto; }
.object-editor-section-more-icon { display:block; inline-size:16px; block-size:16px; }
:global(.object-editor-clipboard-menu [role="menuitem"]:focus-visible) {
  outline: 2px solid var(--preference-focus-color);
  outline-offset: -2px;
}
</style>
