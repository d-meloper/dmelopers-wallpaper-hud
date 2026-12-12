<script setup lang="ts">
import { Button as AButton } from 'ant-design-vue'
import { computed, nextTick, onBeforeUnmount, ref, shallowRef } from 'vue'

import { listen, send } from '@/bridge'
import UiProvider from '@/components/UiProvider.vue'
import { useNativePresentation } from '@/composables/useNativePresentation'
import { messages } from '@/locale'

interface MessageView {
  title: string
  body: string
  confirmLabel: string
  destructive: boolean
}

const settings = shallowRef<Record<string, unknown>>({})
const message = shallowRef<MessageView>()
const dialog = ref<HTMLElement>()
const presentationToken = ref('')
const submitted = ref(false)
const present = useNativePresentation()
const labels = computed(() => messages[settings.value.resolvedLanguage === 'ko-KR' ? 'ko-KR' : 'en-US'])

const dispose = listen((model) => {
  if (!model.message || typeof model.message.title !== 'string' || typeof model.message.body !== 'string') return
  settings.value = model.settings ?? {}
  message.value = model.message
  const token = typeof model.presentationToken === 'string' ? model.presentationToken : ''
  if (token && token !== presentationToken.value) {
    presentationToken.value = token
    submitted.value = false
    void nextTick(() => {
      if (token !== presentationToken.value || !dialog.value) return
      const destructive = message.value?.destructive && message.value.confirmLabel
      const start = destructive ? dialog.value : dialog.value.querySelector<HTMLButtonElement>('[data-default]') ?? dialog.value
      start.focus()
    })
  }
  present(model)
})
onBeforeUnmount(dispose)
send({ action: 'ui.ready' })

function finish(accepted: boolean) {
  if (submitted.value || !presentationToken.value) return
  submitted.value = true
  send({ action: 'ui.messageResult', accepted, presentationToken: presentationToken.value })
}

function handleKey(event: KeyboardEvent) {
  if (event.key === 'Escape') {
    event.preventDefault()
    finish(false)
  } else if (event.key === 'Tab' && dialog.value) {
    const controls = dialog.value.querySelectorAll<HTMLElement>('button:not([disabled]), [tabindex="0"]')
    const first = controls[0]
    const last = controls[controls.length - 1]
    const active = document.activeElement
    let next: HTMLElement | null | undefined
    if (active === dialog.value) {
      next = event.shiftKey ? dialog.value.querySelector<HTMLButtonElement>('[data-default]:not([disabled])') : first
    } else if (event.shiftKey && active === first) {
      next = last
    } else if (!event.shiftKey && active === last) {
      next = first
    }
    if (!next) return
    event.preventDefault()
    next.focus()
  }
}
</script>

<template>
  <UiProvider :settings="settings">
    <section v-if="message" ref="dialog" class="message-dialog" role="dialog" aria-modal="true"
      :aria-label="message.title" aria-describedby="message-body" tabindex="-1" @keydown="handleKey">
      <div id="message-body" class="message-body" tabindex="0">{{ message.body }}</div>
      <div class="preference-dialog-actions">
        <AButton data-default :type="message.confirmLabel ? 'default' : 'primary'" :disabled="submitted" @click="finish(false)">
          {{ message.confirmLabel ? labels.cancel : labels.confirm }}
        </AButton>
        <AButton v-if="message.confirmLabel" type="primary" :danger="message.destructive" :disabled="submitted" @click="finish(true)">
          {{ message.confirmLabel }}
        </AButton>
      </div>
    </section>
  </UiProvider>
</template>

<style scoped>
.message-dialog {
  display: flex;
  flex-direction: column;
  height: 100%;
  min-width: 0;
  padding: 16px 20px;
  gap: 12px;
}

.message-body {
  flex: 1;
  min-height: 0;
  overflow: auto;
  overflow-wrap: anywhere;
  white-space: pre-wrap;
}

.message-dialog button:focus-visible,
.message-body:focus-visible {
  outline: 2px solid var(--preference-focus-color);
  outline-offset: 2px;
}

.message-dialog .preference-dialog-actions {
  flex-shrink: 0;
}
</style>
