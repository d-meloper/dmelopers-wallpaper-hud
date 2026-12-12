<script setup lang="ts">
import type { VNodeChild } from 'vue'

import { Slider } from 'ant-design-vue'
import { computed, nextTick, ref, watch } from 'vue'

import type { SliderDisplayMode } from './displayValue'

import { formatSliderDisplayValue, fromSliderDisplayValue, sliderDisplayRange, toSliderDisplayValue } from './displayValue'
import { snapSliderValue } from './snapValue'
import { isAdjustmentKey, useInputGesture } from '../../composables/useInputGesture'

defineOptions({ inheritAttrs: false })

const props = withDefaults(defineProps<{
  value: number
  defaultValue: number
  min?: number
  max?: number
  step?: number
  displayStep?: number
  displayMode?: SliderDisplayMode
  disabled?: boolean
  tipFormatter?: ((value?: number) => VNodeChild) | null
  defaultSuffix?: string
  ownerKey?: unknown
  snapToDefault?: boolean
  tooltipWhileChanging?: boolean
  commitAtMax?: boolean
  exclusivePointer?: boolean
  inputLocked?: boolean
}>(), {
  min: 0,
  max: 100,
  step: 1,
  displayMode: 'centered',
  disabled: false,
  defaultSuffix: '',
  snapToDefault: true,
})

const emit = defineEmits<{
  'update:value': [value: number]
  'change': [value: number]
  'preview': [value: number]
  'cancel': []
  'gestureStart': []
  'gestureEnd': []
  'afterChange': [value: number]
}>()

const slider = ref<{ focus: () => void }>()
const root = ref<HTMLElement>()
const sliderKey = ref(0)
let latestValue = props.value
let initialValue = props.value
const inputChanged = ref(false)
let untrackedChanged = false
let commitCurrentMax = false
const gesture = useInputGesture({
  disabled: () => props.disabled,
  exclusivePointer: props.exclusivePointer,
  trackPointerModifiers: true,
  start: (continued) => {
    if (!continued) {
      initialValue = latestValue = props.value
      inputChanged.value = commitCurrentMax = false
      emit('gestureStart')
    }
  },
  complete: () => {
    const shouldCommit = inputChanged.value || commitCurrentMax
    inputChanged.value = untrackedChanged = commitCurrentMax = false
    if (shouldCommit) emit('afterChange', latestValue)
    emit('gestureEnd')
  },
  cancel: (pointer) => {
    if (props.exclusivePointer && pointer) releaseSliderPointer(!!root.value?.contains(document.activeElement))
    inputChanged.value = untrackedChanged = commitCurrentMax = false
    latestValue = initialValue
    emit('update:value', initialValue)
    emit('change', initialValue)
    emit('cancel')
    emit('gestureEnd')
  },
})
const pointerInput = gesture.pointer
const shouldSnap = computed(() => pointerInput.value && props.snapToDefault && !gesture.pointerModifierActive.value)
const tooltipOpen = computed(() => props.tipFormatter === null ? false :
  props.tooltipWhileChanging ? gesture.active.value && inputChanged.value : undefined)
const displayRange = computed(() => sliderDisplayRange(props, props.displayMode))
const displayValue = computed(() => toSliderDisplayValue(props.value, props, props.displayMode))
const tipFormatter = computed<((value?: number) => VNodeChild) | undefined>(() => {
  if (props.tipFormatter === null) return undefined
  return (value?: number): VNodeChild => {
    const formatted = props.tipFormatter
      ? props.tipFormatter(value)
      : value === undefined ? '' : formatSliderDisplayValue(value)
    if (!pointerInput.value || props.disabled || value !== displayRange.value.defaultValue) return formatted
    const suffix = props.defaultSuffix
    return typeof formatted === 'string' || typeof formatted === 'number'
      ? `${formatted}${suffix}`
      : [formatted, suffix]
  }
})

watch(() => props.disabled, (disabled) => {
  if (disabled) {
    const active = gesture.active.value
    gesture.clear()
    if (active) emit('gestureEnd')
    commitCurrentMax = false
  }
})
watch(() => props.ownerKey, () => {
  const active = gesture.active.value
  gesture.clear()
  if (active) emit('gestureEnd')
  ++sliderKey.value
  inputChanged.value = untrackedChanged = commitCurrentMax = false
})

function blockLockedInput(event: Event) {
  if (!props.inputLocked) return false
  event.stopPropagation()
  if (event.type !== 'wheel') event.preventDefault()
  return true
}

function startMouseInput(event: MouseEvent) {
  if (props.disabled || event.button !== 0 || blockLockedInput(event)) return
  // Ant ends dragging on handle blur. Focus before its track mousedown starts
  // dragging, then prevent the browser from blurring the handle afterward.
  event.preventDefault()
  slider.value?.focus()
  startPointerInput(event)
}

function startPointerInput(event: MouseEvent | TouchEvent) {
  if (props.disabled || blockLockedInput(event)) return
  gesture.beginPointer(event)
  allowCurrentMaxCommit()
  // A handle click may not emit a change when its current value is already nearby.
  if (shouldSnap.value && snapSliderValue(displayValue.value, displayRange.value) !== displayValue.value) updateValue(displayValue.value)
}

function allowCurrentMaxCommit() {
  if (props.commitAtMax && latestValue === props.max) commitCurrentMax = true
}

function keydown(event: KeyboardEvent) {
  if (isAdjustmentKey(event.key) && blockLockedInput(event)) return
  gesture.keydown(event)
  if (!event.defaultPrevented && !props.disabled && event.key === 'End' && !event.isComposing && event.keyCode !== 229)
    allowCurrentMaxCommit()
}

function wheel(event: WheelEvent) {
  if (!blockLockedInput(event)) gesture.wheel()
}

function updateValue(value: number | [number, number]) {
  if (props.disabled || props.inputLocked || typeof value !== 'number' || !Number.isFinite(value)) return
  const displayed = shouldSnap.value ? snapSliderValue(value, displayRange.value) : value
  const nextValue = fromSliderDisplayValue(displayed, props, props.displayMode)
  // Touching the capped handle alone applies its value only on completion.
  if (commitCurrentMax && !inputChanged.value && nextValue === latestValue) return
  if (gesture.active.value) inputChanged.value ||= nextValue !== latestValue
  else untrackedChanged ||= nextValue !== props.value
  latestValue = nextValue
  emit('update:value', nextValue)
  emit('change', nextValue)
  emit('preview', nextValue)
}

function finishSliderInput() {
  // Ant emits afterChange on every repeated keydown and can end on handle blur.
  // The wrapper owns gesture completion; preserve standalone accessible changes.
  if (props.inputLocked || gesture.active.value || !untrackedChanged) return
  untrackedChanged = false
  emit('afterChange', latestValue)
}
function finish(releasePointer = false) {
  const release = releasePointer && pointerInput.value
  const focus = release && root.value?.contains(document.activeElement)
  gesture.finish()
  if (release) releaseSliderPointer(!!focus)
}
function releaseSliderPointer(focus: boolean) {
  // Ant owns document listeners while dragging; remount the handle to release them.
  ++sliderKey.value
  if (focus) void nextTick(() => {
    if (document.activeElement === document.body) slider.value?.focus()
  })
}
function discard() {
  const release = pointerInput.value
  const focus = release && root.value?.contains(document.activeElement)
  const active = gesture.active.value
  gesture.clear()
  if (active) emit('gestureEnd')
  latestValue = initialValue = props.value
  inputChanged.value = untrackedChanged = commitCurrentMax = false
  if (release) releaseSliderPointer(!!focus)
}
function releaseFocus() {
  const focused = document.activeElement
  if (!gesture.active.value && focused instanceof HTMLElement && root.value?.contains(focused)) focused.blur()
}
defineExpose({ finish, discard, releaseFocus })
</script>

<template>
  <!-- Capture on a DOM wrapper: Ant's slider does not forward native listeners. -->
  <div
    ref="root"
    class="default-snap-slider"
    @keydown.capture="keydown"
    @keyup.capture="gesture.keyup"
    @mousedown.capture="startMouseInput"
    @touchstart.capture="startPointerInput"
    @wheel.capture="wheel"
  >
    <Slider
      :key="sliderKey"
      ref="slider"
      v-bind="$attrs"
      :disabled="disabled"
      :max="displayRange.max"
      :min="displayRange.min"
      :step="displayRange.step"
      :tip-formatter="tipFormatter"
      :tooltip-open="tooltipOpen"
      :value="displayValue"
      @after-change="finishSliderInput"
      @update:value="updateValue"
    />
  </div>
</template>

<style scoped>
/* Keep Ant's original layout height; only the transparent hit strip grows. */
.default-snap-slider :deep(.ant-slider-horizontal) {
  height: 12px;
  padding-block: 4px;
}

.default-snap-slider :deep(.ant-slider-horizontal::before) {
  content: '';
  height: 50px;
  inset-block-start: 50%;
  inset-inline: 0;
  position: absolute;
  translate: 0 -50%;
}

.default-snap-slider :deep(.ant-slider-horizontal .ant-slider-handle) {
  inset-block-start: 50%;
  translate: 0 -50%;
}

/* Ant enlarges this on focus/hover; keep the hit target stable in every state. */
.default-snap-slider :deep(.ant-slider-horizontal .ant-slider-handle::before) {
  height: 50px;
  inset-block-start: calc(50% - 25px);
  inset-inline-start: calc(50% - 25px);
  width: 50px;
}

/* Numeric hints are teleported to body and must not steal nearby handle presses. */
:global(.dmeloper-settings-teleports .ant-slider-tooltip),
:global(.dmeloper-settings .ant-slider-tooltip) {
  pointer-events: none;
}

:global(.dmeloper-settings-teleports .ant-slider-tooltip .ant-tooltip-inner),
:global(.dmeloper-settings .ant-slider-tooltip .ant-tooltip-inner) {
  text-align: center;
}
</style>
