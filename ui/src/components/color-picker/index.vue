<script setup lang="ts">
import { Button, message, Popover, theme } from 'ant-design-vue'
import { computed, nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'

import { createScreenColorAppearance, screenColorPicking, setSettingsColorPickerOpen, settingsHostDisabled, settingsHostOwner, useSettingsUiHost } from '@/composables/settingsUiHost'

import { hexToHsv, hexToRgb, hsvToHex, normalizeHex, pointToSv, rgbToHex } from './color'
import { colorPickerMessages } from './messages'
import { activeColorPicker, createScreenColorSession } from './session'

const props = defineProps<{
  id?: string, value: string, label: string, disabled?: boolean, mixed?: boolean, korean?: boolean,
  ownerKey?: string, commitOnClose?: boolean,
}>()

const emit = defineEmits<{ 'update:value': [color: string] }>()

type Message = keyof typeof colorPickerMessages['en-US']
function t(key: `components.colorPicker.${Message}`, values: Record<string, number> = {}) {
  const name = key.slice('components.colorPicker.'.length) as Message
  return colorPickerMessages[props.korean ? 'ko-KR' : 'en-US'][name]
    .replace(/\{(\w+)\}/g, (match, field) => String(values[field] ?? match))
}
const { token } = theme.useToken()
const host = useSettingsUiHost()
const chosenColor = ref<string>()
const color = computed(() => chosenColor.value ?? normalizeHex(props.value) ?? '#000000')
const rgb = computed(() => hexToRgb(color.value))
const hsv = ref(hexToHsv(color.value))
const hexDraft = ref(color.value)
const open = ref(false)
const opening = ref(false)
const trigger = ref<HTMLButtonElement>()
const panel = ref<HTMLDivElement>()
const blocked = computed(() => !!props.disabled || settingsHostDisabled(host))
const nativeAvailable = computed(() => !!host.screenColor)
let requested = false
let disposed = false
let openingRevision = 0

watch(color, (value) => {
  hexDraft.value = value
  // Preserve hue/saturation while dragging through black or grey.
  if (hsvToHex(hsv.value) !== value) hsv.value = hexToHsv(value, hsv.value.h)
})

function applyColor(value: string) {
  const next = normalizeHex(value)
  if (disposed || blocked.value || !next || (next === color.value && !props.mixed)) return
  if (props.commitOnClose && open.value) {
    chosenColor.value = next
    return
  }
  submitColor(next)
}

function submitColor(color: string) {
  host.markEdited?.()
  emit('update:value', color)
}

const session = createScreenColorSession({
  pick: async (id) => {
    // Await the serialized picker close before creating its owned native overlay.
    // The session is already registered, so cancellation also covers this wait.
    await setSettingsColorPickerOpen(host, false)
    if (!host.screenColor) return null
    return host.screenColor.pick(id, t('components.colorPicker.screenInstruction'), createScreenColorAppearance(token.value))
  },
  cancel: id => Promise.resolve(host.screenColor?.cancel(id)),
  canApply: () => !disposed && !blocked.value,
  selected: applyColor,
  failed: () => message.error(t('components.colorPicker.screenError')),
})

function close() {
  const chosen = chosenColor.value
  chosenColor.value = undefined
  openingRevision++
  requested = false
  opening.value = false
  open.value = false
  if (activeColorPicker.close === close) {
    activeColorPicker.close = undefined
    void setSettingsColorPickerOpen(host, false).catch(() => {})
  }
  if (chosen !== undefined && !disposed && !blocked.value && (props.mixed || chosen !== normalizeHex(props.value)))
    submitColor(chosen)
}

function discardAndClose() {
  chosenColor.value = undefined
  close()
}

async function changeOpen(value: boolean) {
  if (!value) {
    close()
    return
  }
  if (requested || disposed || blocked.value || screenColorPicking.value) return
  activeColorPicker.close?.()
  activeColorPicker.close = close
  requested = true
  const revision = ++openingRevision
  opening.value = true
  hexDraft.value = color.value
  hsv.value = hexToHsv(color.value, hsv.value.h)
  try {
    await setSettingsColorPickerOpen(host, true)
    if (revision !== openingRevision || !requested || disposed || blocked.value) return
    open.value = true
    await nextTick()
    panel.value?.focus()
  } catch {
    if (revision === openingRevision && requested) {
      close()
      message.error(t('components.colorPicker.openError'))
    }
  } finally {
    if (revision === openingRevision) opening.value = false
  }
}

async function pick() {
  if (!nativeAvailable.value || screenColorPicking.value || blocked.value || disposed) return
  screenColorPicking.value = true
  const release = host.beginEdit?.() ?? (() => {})
  // The screen pick returns the final color for its own interaction.
  discardAndClose()
  try {
    await session.start(crypto.randomUUID())
  } finally {
    release()
    screenColorPicking.value = false
  }
}

function changeHsv(value: Partial<typeof hsv.value>) {
  if (!open.value || blocked.value) return
  hsv.value = { ...hsv.value, ...value }
  applyColor(hsvToHex(hsv.value))
}

function movePointer(event: PointerEvent) {
  const element = event.currentTarget as HTMLElement
  if (!element.hasPointerCapture(event.pointerId)) return
  const bounds = element.getBoundingClientRect()
  changeHsv(pointToSv(event.clientX - bounds.left, event.clientY - bounds.top, bounds.width, bounds.height))
}

function startPointer(event: PointerEvent) {
  if (event.button !== 0 || blocked.value) return
  const element = event.currentTarget as HTMLElement
  element.focus()
  element.setPointerCapture(event.pointerId)
  movePointer(event)
}

function moveKey(event: KeyboardEvent) {
  const step = event.shiftKey ? 10 : 1
  const delta: Record<string, [number, number]> = { ArrowLeft: [-step, 0], ArrowRight: [step, 0], ArrowDown: [0, -step], ArrowUp: [0, step] }
  if (!delta[event.key]) return
  event.preventDefault()
  changeHsv({ s: Math.max(0, Math.min(100, hsv.value.s + delta[event.key][0])), v: Math.max(0, Math.min(100, hsv.value.v + delta[event.key][1])) })
}

function changeRgb(index: number, event: Event) {
  const value = (event.target as HTMLInputElement).value
  if (!/^\d{1,3}$/.test(value) || Number(value) > 255) return
  const next = [...rgb.value]
  next[index] = Number(value)
  applyColor(rgbToHex(next))
}

function restoreRgb(index: number, event: FocusEvent) {
  (event.target as HTMLInputElement).value = String(rgb.value[index])
}

function escape(event: KeyboardEvent) {
  if (event.key !== 'Escape' || !requested) return
  event.preventDefault()
  event.stopPropagation()
  discardAndClose()
  trigger.value?.focus()
}

function visibilityChanged() {
  if (document.hidden) {
    discardAndClose()
    session.cancel()
  }
}

function windowBlur() {
  if (props.commitOnClose) discardAndClose()
  else close()
}

const stopSelection = watch([() => settingsHostOwner(host), () => props.ownerKey], () => {
  discardAndClose()
  session.cancel()
})
watch(blocked, (value) => {
  if (value) {
    discardAndClose()
    session.cancel()
  }
})
onMounted(() => {
  window.addEventListener('blur', windowBlur)
  window.addEventListener('keydown', escape, true)
  document.addEventListener('visibilitychange', visibilityChanged)
})
onBeforeUnmount(() => {
  disposed = true
  discardAndClose()
  session.cancel()
  stopSelection()
  window.removeEventListener('blur', windowBlur)
  window.removeEventListener('keydown', escape, true)
  document.removeEventListener('visibilitychange', visibilityChanged)
})
</script>

<template>
  <Popover
    overlay-class-name="dmeloper-settings-popup"
    :open="open"
    placement="bottomRight"
    trigger="click"
    @open-change="changeOpen"
  >
    <template #content>
      <div
        ref="panel"
        :aria-label="label"
        class="color-picker"
        role="dialog"
        tabindex="-1"
      >
        <div class="mb-3 flex items-center justify-between gap-3">
          <span class="text-sm font-medium">{{ label }}</span>
          <Button
            :aria-label="t('components.colorPicker.close')"
            class="color-picker__close"
            size="small"
            type="text"
            @click="close(); trigger?.focus()"
          >
            <template #icon>
              <span aria-hidden="true" class="i-lucide:x block size-4" />
            </template>
          </Button>
        </div>
        <div
          :aria-label="t('components.colorPicker.saturationValue')"
          aria-valuemax="100"
          aria-valuemin="0"
          :aria-valuenow="Math.round(hsv.s)"
          :aria-valuetext="t('components.colorPicker.saturationValueText', { s: Math.round(hsv.s), v: Math.round(hsv.v) })"
          class="color-picker__area"
          role="slider"
          :style="{ backgroundColor: `hsl(${hsv.h}, 100%, 50%)` }"
          tabindex="0"
          @keydown="moveKey"
          @pointerdown.prevent="startPointer"
          @pointermove="movePointer"
        >
          <span
            class="color-picker__handle"
            :style="{ left: `${hsv.s}%`, top: `${100 - hsv.v}%`, backgroundColor: color }"
          />
        </div>
        <input
          :aria-label="t('components.colorPicker.hue')"
          class="color-picker__hue"
          max="360"
          min="0"
          step="1"
          type="range"
          :value="hsv.h"
          @input="changeHsv({ h: Number(($event.target as HTMLInputElement).value) })"
        >
        <div class="flex items-end gap-2">
          <label class="min-w-0 flex-1 text-xs">HEX
            <input
              v-model="hexDraft"
              :aria-invalid="!normalizeHex(hexDraft)"
              class="color-picker__input"
              maxlength="7"
              spellcheck="false"
              type="text"
              @blur="hexDraft = color"
              @input="applyColor(hexDraft)"
            >
          </label>
          <Button
            :aria-label="t('components.colorPicker.screenPick')"
            class="items-center justify-center inline-flex!"
            :disabled="!nativeAvailable || screenColorPicking || blocked"
            :title="t(nativeAvailable ? 'components.colorPicker.screenPick' : 'components.colorPicker.screenUnavailable')"
            @click="pick"
          >
            <template #icon>
              <div
                aria-hidden="true"
                class="i-lucide:pipette size-4"
              />
            </template>
          </Button>
        </div>
        <div class="mt-3 flex gap-2">
          <label
            v-for="(channel, index) in ['R', 'G', 'B']"
            :key="channel"
            class="min-w-0 flex-1 text-xs"
          >{{ channel }}
            <input
              class="color-picker__input"
              max="255"
              min="0"
              step="1"
              type="number"
              :value="rgb[index]"
              @blur="restoreRgb(index, $event)"
              @input="changeRgb(index, $event)"
            >
          </label>
        </div>
      </div>
    </template>
    <button
      ref="trigger"
      :id="id"
      :aria-expanded="open"
      aria-haspopup="dialog"
      :aria-label="`${label}: ${color}`"
      class="color-picker__trigger"
      :disabled="blocked || opening || screenColorPicking"
      type="button"
    >
      <span :style="{ backgroundColor: color }" />
    </button>
  </Popover>
</template>

<style scoped>
.color-picker {
  width: 240px;
  max-width: calc(100vw - 56px);
  max-height: calc(100vh - 64px);
  overflow-y: auto;
  padding: 2px 6px;
  outline: none;
}
.color-picker__close.ant-btn {
  display: inline-grid;
  flex: none;
  place-items: center;
  padding: 0;
}
.color-picker__trigger {
  width: 48px;
  height: 32px;
  flex-shrink: 0;
  border: 1px solid var(--ant-color-border, #8888);
  border-radius: 6px;
  padding: 3px;
  background: transparent;
  cursor: pointer;
}
.color-picker__trigger span {
  display: block;
  width: 100%;
  height: 100%;
  border-radius: 3px;
}
.color-picker__trigger:disabled {
  opacity: 0.4;
  cursor: not-allowed;
}
.color-picker__area {
  position: relative;
  height: 150px;
  border-radius: 4px;
  background-image: linear-gradient(to top, #000, transparent), linear-gradient(to right, #fff, transparent);
  touch-action: none;
  cursor: crosshair;
}
.color-picker__handle {
  position: absolute;
  width: 12px;
  height: 12px;
  border: 2px solid white;
  border-radius: 50%;
  box-shadow: 0 0 0 1px #0009;
  transform: translate(-50%, -50%);
  pointer-events: none;
}
.color-picker__hue {
  display: block;
  width: 100%;
  height: 14px;
  margin: 16px 0;
  border-radius: 7px;
  appearance: none;
  background: linear-gradient(to right, red, #ff0, #0f0, #0ff, #00f, #f0f, red);
  cursor: pointer;
}
.color-picker__hue::-webkit-slider-thumb {
  width: 14px;
  height: 18px;
  border: 2px solid white;
  border-radius: 4px;
  appearance: none;
  background: transparent;
  box-shadow: 0 0 0 1px #0009;
}
.color-picker__input {
  display: block;
  box-sizing: border-box;
  width: 100%;
  height: 32px;
  margin-top: 4px;
  padding: 4px 7px;
  border: 1px solid #8888;
  border-radius: 6px;
  background: transparent;
  color: inherit;
  font-size: 13px;
}
.color-picker__input[aria-invalid='true'] {
  border-color: var(--settings-color-picker-error, #dc4446);
}
.color-picker__trigger:focus-visible,
.color-picker__area:focus-visible,
.color-picker__hue:focus-visible,
.color-picker__input:focus-visible {
  outline: 2px solid var(--settings-color-picker-focus, var(--preference-focus-color, var(--app-primary)));
  outline-offset: 3px;
}
</style>

