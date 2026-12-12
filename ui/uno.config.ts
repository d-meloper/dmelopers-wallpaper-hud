import {
  defineConfig,
  presetIcons,
  presetWind3,
  transformerDirectives,
  transformerVariantGroup,
} from 'unocss'
import solar from '@iconify-json/solar/icons.json'
import lucide from '@iconify-json/lucide/icons.json'
import circleBold from './src/icons/solar-circle-bold.json'
import circleLinear from './src/icons/solar-circle-linear.json'
import flatBrushLinear from './src/icons/solar-flat-brush-linear.json'
import inboxLinear from './src/icons/solar-inbox-linear.json'
import linkMinimalistic2Bold from './src/icons/solar-link-minimalistic-2-bold.json'
import refreshLinear from './src/icons/solar-refresh-linear.json'
import shadowLinear from './src/icons/solar-shadow-linear.json'
import widgetPlusLinear from './src/icons/solar-widget-plus-linear.json'

const solarIcons = { ...solar, icons: {
  ...solar.icons, 'circle-bold': circleBold, 'circle-linear': circleLinear, 'refresh-linear': refreshLinear,
  'inbox-linear': inboxLinear, 'link-minimalistic-2-bold': linkMinimalistic2Bold, 'widget-plus-linear': widgetPlusLinear,
  'flat-brush-linear': flatBrushLinear, 'shadow-linear': shadowLinear,
} }

export default defineConfig({
  presets: [
    presetWind3(),
    presetIcons({ collections: { solar: () => solarIcons, lucide: () => lucide } }),
  ],
  transformers: [
    transformerVariantGroup(),
    transformerDirectives({
      applyVariable: ['--uno'],
    }),
  ],
  safelist: [
    'i-solar:box-minimalistic-linear', 'i-solar:layers-linear', 'i-solar:settings-linear',
    'i-solar:info-circle-bold', 'i-solar:star-bold', 'i-solar:play-bold', 'i-solar:play-circle-bold', 'i-solar:tuning-bold',
    'i-solar:gps-bold', 'i-solar:widget-bold', 'i-solar:circle-bold', 'i-solar:circle-linear', 'i-solar:refresh-linear',
    ...['star', 'package', 'save', 'pencil', 'undo-2',
      'hard-drive', 'loader-circle', 'x', 'move', 'settings'].map(icon => `i-lucide:${icon}`),
  ],
  shortcuts: [
    [/^bg-color-(\d+)$/, ([, d]) => `bg-bg-${d}`],
    [/^text-color-(\d+)$/, ([, d]) => `text-text-${d}`],
    [/^b-color-(\d+)$/, ([, d]) => `b-border-${d}`],
    [/^(.*)-primary-(\d+)$/, ([, s, d]) => `${s}-[var(--app-primary-${d})]`],
  ],
  theme: {
    colors: {
      'bg-1': 'var(--ant-color-bg-layout)',
      'bg-2': 'var(--ant-color-bg-container)',
      'bg-3': 'var(--ant-color-bg-elevated)',
      'bg-4': 'var(--ant-color-bg-spotlight)',
      'bg-5': 'var(--ant-color-fill)',
      'bg-6': 'var(--ant-color-fill-secondary)',
      'bg-7': 'var(--ant-color-fill-tertiary)',
      'bg-8': 'var(--ant-color-fill-quaternary)',
      'text-1': 'var(--ant-color-text)',
      'text-2': 'var(--ant-color-text-secondary)',
      'text-3': 'var(--ant-color-text-tertiary)',
      'text-4': 'var(--ant-color-text-quaternary)',
      'border-1': 'var(--ant-color-border)',
      'border-2': 'var(--ant-color-border-secondary)',
      'primary': 'var(--app-primary)',
      'success': 'var(--ant-green)',
      'danger': 'var(--ant-red)',
    },
  },
})
