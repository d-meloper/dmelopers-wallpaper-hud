import { inject, provide, ref, toValue, type InjectionKey, type MaybeRefOrGetter } from 'vue'

export interface ScreenColorAppearance {
  /** Opaque Win32 COLORREF channels (0xBBGGRR), derived from current theme. */
  background: number
  border: number
  muted: number
}
export interface SettingsScreenColorHost {
  pick(requestId: string, instruction: string, appearance?: ScreenColorAppearance): Promise<unknown>
  cancel(requestId: string): Promise<unknown>
}
/**
 * Optional product callbacks, not a persistence or transport API.
 * Keep the host object stable; reactive availability/owner fields may be refs
 * or getters. A missing native capability is unavailable, never simulated.
 */
export interface SettingsUiHost {
  ownerKey?: MaybeRefOrGetter<unknown>
  disabled?: MaybeRefOrGetter<boolean>
  popupOpen?(open: boolean): Promise<unknown>
  screenColor?: SettingsScreenColorHost
  beginEdit?(): (() => void) | void
  markEdited?(): void
  beginShortcutRecording?(cancel: () => void): ((candidate?: string) => void) | void
}
export const SettingsUiHostKey: InjectionKey<SettingsUiHost> = Symbol('DMeloper.Settings.UiHost')
const emptyHost: SettingsUiHost = {}
export const screenColorPicking = ref(false)
export function provideSettingsUiHost(host: SettingsUiHost = {}) {
  provide(SettingsUiHostKey, host)
  return host
}
export function useSettingsUiHost() { return inject(SettingsUiHostKey, emptyHost) }
export function settingsHostDisabled(host: SettingsUiHost) { return toValue(host.disabled) === true }
export function settingsHostOwner(host: SettingsUiHost) { return toValue(host.ownerKey) }
let popupOrder: Promise<unknown> = Promise.resolve()
/** Preserve open/close order even if a popup is closed while its open awaits IPC. */
export function setSettingsColorPickerOpen(host: SettingsUiHost, open: boolean): Promise<unknown> {
  const pending = popupOrder.then(() => host.popupOpen?.(open))
  popupOrder = pending.catch(() => {})
  return pending
}

interface ThemeColors { colorBgElevated: string; colorBorder: string; colorTextSecondary: string }
function parseColor(value: string): number[] | undefined {
  if (typeof value !== 'string') return
  const hex = /^#([\da-f]{3}|[\da-f]{6})$/i.exec(value.trim())?.[1]
  if (hex) {
    const full = hex.length === 3 ? [...hex].map(channel => channel.repeat(2)).join('') : hex
    return [0, 2, 4].map(index => Number.parseInt(full.slice(index, index + 2), 16)).concat(1)
  }
  const match = /^(rgb|rgba)\(([^)]+)\)$/i.exec(value.trim())
  if (!match) return
  const parts = match[2].split(',').map(part => part.trim())
  if (parts.length !== (match[1].toLowerCase() === 'rgba' ? 4 : 3)
    || parts.some(part => !/^(?:\d+(?:\.\d+)?|\.\d+)$/.test(part))) return
  const channels = parts.map(Number)
  if (channels.some((channel, index) => !Number.isFinite(channel) || channel > (index === 3 ? 1 : 255))) return
  return channels.length === 3 ? [...channels, 1] : channels
}
/** Source theme blending retained; the optional native effect remains host-owned. */
export function createScreenColorAppearance(tokens: ThemeColors): ScreenColorAppearance | undefined {
  const background = parseColor(tokens.colorBgElevated)
  if (!background || background[3] !== 1) return
  const colors = [background, ...[tokens.colorBorder, tokens.colorTextSecondary].map(parseColor)]
  if (colors.some(value => !value)) return
  const [bg, border, muted] = colors.map(value => {
    const channels = value!.slice(0, 3).map((channel, index) => Math.round(channel * value![3] + background[index] * (1 - value![3])))
    return channels[0] | channels[1] << 8 | channels[2] << 16
  })
  return { background: bg, border, muted }
}
