import { createApp } from 'vue'

import App from './features/settings/App.vue'
import ObjectEditorApp from './features/editor/ObjectEditorApp.vue'
import MessageApp from './features/messages/MessageApp.vue'
import { send } from './bridge'
import 'ant-design-vue/dist/reset.css'
import 'virtual:uno.css'

import './style.css'
import './preferences.css'

declare global {
  interface Window { readonly wallpaperHudDevelopmentLogging?: boolean }
}

const developmentLogging = window.wallpaperHudDevelopmentLogging === true && !!window.chrome?.webview

function bounded(value: string, length: number) {
  return Array.from(value).slice(0, length).join('')
}

function errorMessage(error: unknown) {
  if (error instanceof Error) return error.message
  return typeof error === 'string' ? error : 'Unknown UI error'
}

function reportDiagnostic(source: string, message: string, location?: string, line?: number, column?: number) {
  if (!developmentLogging) return
  try {
    send({
      action: 'ui.diagnostic', source,
      message: bounded(message, 512),
      ...(location ? { location: bounded(location, 256) } : {}),
      ...(typeof line === 'number' && Number.isFinite(line) ? { line } : {}),
      ...(typeof column === 'number' && Number.isFinite(column) ? { column } : {}),
    })
  } catch { /* Reporting must not cause a second UI failure. */ }
}

if (developmentLogging) {
  window.addEventListener('error', event => {
    reportDiagnostic('window', event.message || errorMessage(event.error), event.filename, event.lineno, event.colno)
  })
  window.addEventListener('unhandledrejection', event => {
    reportDiagnostic('promise', errorMessage(event.reason))
  })
}

const path = window.location.pathname
const app = createApp(path === '/message.html' ? MessageApp : path === '/editor.html' ? ObjectEditorApp : App)
app.config.errorHandler = (error, _instance, info) => {
  if (developmentLogging) reportDiagnostic('vue', errorMessage(error), info)
}
app.mount('#app')
