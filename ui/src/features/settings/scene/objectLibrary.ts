import type { JsonObject } from '../../../bridge'

export interface ObjectLibraryRow {
  id: string
  name: string
  kind: 'object' | 'group'
  memberCount: number
  hasPreview: boolean
  addDisabledReason?: string
}

export interface ObjectLibrarySavePrompt {
  token: string
  suggestedName: string
}

export interface ObjectLibraryView {
  rows: readonly ObjectLibraryRow[]
  canAdd: boolean
  canManage: boolean
  error?: string
  addDisabledReason?: string
  savePrompt?: ObjectLibrarySavePrompt
}

export type ObjectLibraryCommand =
  | { action: 'objectLibrary.save', token: string, name: string }
  | { action: 'objectLibrary.add', id: string }
  | { action: 'objectLibrary.rename', id: string, name: string }
  | { action: 'objectLibrary.delete', id: string, confirmed: true }

export interface ObjectLibraryResult {
  error?: string
  notice?: string
  warning?: boolean
}

export function readObjectLibrary(model: JsonObject): ObjectLibraryView | undefined {
  const library = model.objectLibrary
  if (!Array.isArray(library?.rows)) return
  const rows = library.rows.filter((value: unknown): value is ObjectLibraryRow => {
    if (!value || typeof value !== 'object') return false
    const row = value as Partial<ObjectLibraryRow>
    return typeof row.id === 'string' && row.id.length > 0 && typeof row.name === 'string' && row.name.length > 0
      && (row.kind === 'object' || row.kind === 'group') && typeof row.hasPreview === 'boolean'
      && typeof row.memberCount === 'number' && Number.isSafeInteger(row.memberCount) && row.memberCount > 0
  })
  const prompt = library.savePrompt
  return {
    rows,
    canAdd: library.canAdd === true,
    canManage: library.canManage !== false,
    error: typeof library.error === 'string' ? library.error : undefined,
    addDisabledReason: typeof library.addDisabledReason === 'string' ? library.addDisabledReason : undefined,
    savePrompt: typeof prompt?.token === 'string' && prompt.token && typeof prompt.suggestedName === 'string'
      ? { token: prompt.token, suggestedName: prompt.suggestedName }
      : undefined,
  }
}
