<script setup lang="ts">
import { ConfigProvider } from 'ant-design-vue'
import enUS from 'ant-design-vue/es/locale/en_US'
import koKR from 'ant-design-vue/es/locale/ko_KR'
import { computed, onBeforeUnmount, toRef, watch } from 'vue'

import type { PreferenceSettings } from '@/composables/usePreferenceTheme'

import { send } from '@/bridge'
import { usePreferenceTheme } from '@/composables/usePreferenceTheme'
import { useSettingsTeleportScope } from '@/composables/useSettingsTeleportScope'
import { useThemeVars } from '@/composables/useThemeVars'
import { APP_LAYOUT_BACKGROUNDS, appDarkAlgorithm, appLightAlgorithm } from '@/config/theme'

const props = defineProps<{ settings: PreferenceSettings }>()
useSettingsTeleportScope()
const { isDark, resolvedLanguage } = usePreferenceTheme(toRef(props, 'settings'))
const { generateColorVars, dispose } = useThemeVars()
generateColorVars()
onBeforeUnmount(dispose)
const locale = computed(() => resolvedLanguage.value === 'ko-KR' ? koKR : enUS)
const providerTheme = computed(() => ({
  algorithm: isDark.value ? appDarkAlgorithm : appLightAlgorithm,
  components: {
    Button: {
      controlTmpOutline: 'transparent',
      controlOutline: 'transparent',
      colorErrorOutline: 'transparent',
    },
  },
}))
watch(isDark, (dark) => {
  if (window.chrome?.webview) send({ action: 'ui.caption', dark, background: APP_LAYOUT_BACKGROUNDS[dark ? 'dark' : 'light'] })
}, { immediate: true })
</script>

<template>
  <ConfigProvider
    :dropdown-match-select-width="false"
    :locale="locale"
    :theme="providerTheme"
  >
    <div
      class="hud-ui-provider dmeloper-settings"
      :data-theme="isDark ? 'dark' : 'light'"
      :lang="resolvedLanguage"
    >
      <slot />
    </div>
  </ConfigProvider>
</template>

<style scoped>
.hud-ui-provider {
  width: 100%;
  height: 100%;
  min-width: 0;
  min-height: 0;
  background: var(--ant-color-bg-layout);
  color: var(--ant-color-text);
}
</style>
