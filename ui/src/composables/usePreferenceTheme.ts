import type { Ref } from 'vue'

import { computed, onBeforeUnmount, ref, watch } from 'vue'

export type PreferenceSettings = Record<string, unknown>

// Native settings own the selected appearance. OS events only resolve the
// automatic choice and never write an observed value back into those settings.
export function usePreferenceTheme(settings: Ref<PreferenceSettings>) {
  const media = window.matchMedia('(prefers-color-scheme: dark)')
  const systemDark = ref(media.matches)
  const appearance = computed(() => settings.value.appearance ?? settings.value.theme ?? 'system')
  const isDark = computed(() => appearance.value === 'dark'
    || (appearance.value !== 'light' && appearance.value !== 'dark' && systemDark.value))
  const resolvedLanguage = computed<'ko-KR' | 'en-US'>(() => {
    const language = settings.value.language
    if (language === 'ko-KR' || language === 'en-US') return language
    if (settings.value.resolvedLanguage === 'ko-KR' || settings.value.resolvedLanguage === 'en-US') return settings.value.resolvedLanguage
    return navigator.language.toLowerCase().startsWith('ko') ? 'ko-KR' : 'en-US'
  })

  const html = document.documentElement
  const initialDark = html.classList.contains('dark')
  const initialTheme = html.getAttribute('data-theme')
  const initialLanguage = html.lang
  const initialColorScheme = html.style.colorScheme
  const observe = (event: MediaQueryListEvent) => {
    systemDark.value = event.matches
  }
  media.addEventListener('change', observe)
  const stop = watch([isDark, resolvedLanguage], ([dark, language]) => {
    html.classList.toggle('dark', dark)
    html.setAttribute('data-theme', dark ? 'dark' : 'light')
    html.style.colorScheme = dark ? 'dark' : 'light'
    html.lang = language
  }, { immediate: true })

  onBeforeUnmount(() => {
    stop()
    media.removeEventListener('change', observe)
    html.classList.toggle('dark', initialDark)
    if (initialTheme === null) html.removeAttribute('data-theme')
    else html.setAttribute('data-theme', initialTheme)
    html.lang = initialLanguage
    html.style.colorScheme = initialColorScheme
  })
  return { appearance, isDark, resolvedLanguage }
}
