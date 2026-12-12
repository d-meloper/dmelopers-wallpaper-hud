import { theme } from 'ant-design-vue'
import { kebabCase } from 'es-toolkit'

import {
  APP_PRIMARY_PALETTES,
  appDarkAlgorithm,
  appLightAlgorithm,
} from '@/config/theme'

// The same token-to-CSS mapping used by Block Pet. Native HUD settings remain
// the only persistence owner; these styles are just an in-memory projection.
export function useThemeVars() {
  const styles: HTMLStyleElement[] = []

  function generateColorVars() {
    if (styles.length) return
    const themes = [
      { isDark: false, primaryPalette: APP_PRIMARY_PALETTES.light, token: appLightAlgorithm(theme.defaultConfig.token) },
      { isDark: true, primaryPalette: APP_PRIMARY_PALETTES.dark, token: appDarkAlgorithm(theme.defaultConfig.token) },
    ]

    for (const { isDark, primaryPalette, token } of themes) {
      const variables: Record<string, string | number> = {}
      for (const [key, value] of Object.entries(token)) {
        if (typeof value !== 'string' && typeof value !== 'number') continue
        const isNumericRadius = typeof value === 'number' && key.startsWith('borderRadius')
        variables[`--ant-${kebabCase(key)}`] = isNumericRadius ? `${value}px` : value
      }
      variables['--app-primary'] = token.colorPrimary
      primaryPalette.forEach((value, index) => {
        variables[`--app-primary-${index + 1}`] = value
      })

      const style = document.createElement('style')
      style.dataset.hudTheme = isDark ? 'dark' : 'light'
      const selector = isDark ? 'html.dark' : ':root'
      style.textContent = `${selector}{\n${Object.entries(variables).map(([key, value]) => `${key}: ${value};`).join('\n')}\n}`
      document.head.appendChild(style)
      styles.push(style)
    }
  }

  function dispose() {
    for (const style of styles.splice(0)) style.remove()
  }
  return { generateColorVars, dispose }
}
