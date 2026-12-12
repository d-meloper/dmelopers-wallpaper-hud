import { defineConfig, searchForWorkspaceRoot } from 'vite'
import vue from '@vitejs/plugin-vue'
import UnoCSS from 'unocss/vite'
import { readFileSync, writeFileSync, rmSync } from 'node:fs'
import { resolve } from 'node:path'

const runtimeRequirements = JSON.parse(readFileSync(resolve(import.meta.dirname, '../contracts/runtime.json'), 'utf8'))
const browserTarget = `chrome${Number(runtimeRequirements.webView2.minimumVersion.split('.')[0])}`
const minisignLicense = resolve(import.meta.dirname, '../src/content/minisign/LICENSE.minisign-verify')
const appIcon = resolve(import.meta.dirname, '../icon.png')

// One executable resource: no local web server, CDN, or adjacent asset files.
function singleFile() {
  return {
    name: 'wallpaper-hud-single-file',
    closeBundle() {
      const root = resolve(import.meta.dirname, 'dist')
      const entry = resolve(root, 'index.html')
      let html = readFileSync(entry, 'utf8')
      html = html.replace(/<script\b[^>]*\bsrc="([^"]+)"[^>]*><\/script>/g, (_all, path) => {
        const source = readFileSync(resolve(root, path.replace(/^\.\//, '').replace(/^\//, '')), 'utf8')
        return `<script type="module">${source.replace(/<\/script/gi, '<\\/script')}</script>`
      })
      html = html.replace(/<link\b[^>]*\brel="stylesheet"[^>]*\bhref="([^"]+)"[^>]*>/g, (_all, path) => {
        return `<style>${readFileSync(resolve(root, path.replace(/^\.\//, '').replace(/^\//, '')), 'utf8')}</style>`
      })
      const notice = readFileSync(resolve(import.meta.dirname, 'NOTICES.md'), 'utf8')
      writeFileSync(entry, `<!--\n${notice.replace(/-->/g, '-- >')}\n-->\n${html}`)
      rmSync(resolve(root, 'assets'), { recursive: true, force: true })
    },
  }
}
export default defineConfig({
  base: './',
  plugins: [vue(), UnoCSS(), singleFile()],
  esbuild: { target: browserTarget },
  resolve: { alias: { '@': resolve(import.meta.dirname, 'src') } },
  server: {
    host: '127.0.0.1', strictPort: true,
    // Vite checks the canonical file and the raw import ID independently.
    fs: { allow: [searchForWorkspaceRoot(import.meta.dirname), appIcon, minisignLicense, `${minisignLicense}?raw`] },
  },
  preview: { host: '127.0.0.1', strictPort: true },
  build: { target: browserTarget, cssTarget: browserTarget, assetsInlineLimit: 10000000, cssCodeSplit: false, rollupOptions: { output: { inlineDynamicImports: true } } },
})
