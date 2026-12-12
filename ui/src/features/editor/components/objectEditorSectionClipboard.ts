import type { Ref } from 'vue'
import type { JsonObject, WireUnsigned } from '../../../bridge'
import { editorFieldKey, objectEditorGroupSizeRows } from './objectEditorLayout'
import type { EditorTarget, LayoutItem, SizeModeField } from './objectEditorLayout'

export type SectionClipboardSurface = 'editor' | 'imagePreview' | 'imageStyle' | 'imageAdjustment'
export type SectionClipboardAction = 'copy' | 'paste' | 'reset' | 'ejectItem' | 'deleteItem'
export type SectionClipboardField = { field: string, target?: EditorTarget, groupTargetTransform?: true }

export interface SectionClipboardAvailability {
  canCopy: boolean
  canPaste: boolean
  canReset: boolean
  showEjectItem?: boolean
  canEjectItem?: boolean
  showDeleteItem?: boolean
  canDeleteItem?: boolean
  clipboardRevision?: string
}

export interface SectionClipboardControls {
  unavailable: Readonly<Ref<boolean>>
  scope: Readonly<Ref<string>>
  generation: Readonly<Ref<WireUnsigned | undefined>>
  query: (surface: SectionClipboardSurface, fields: readonly SectionClipboardField[],
    itemSection?: boolean) => Promise<SectionClipboardAvailability | undefined>
  submit: (action: SectionClipboardAction, surface: SectionClipboardSurface,
    readFields: () => readonly SectionClipboardField[] | undefined, clipboardRevision?: string, itemSection?: boolean) => Promise<void>
}

export function isObjectEditorItemSection(items: readonly LayoutItem[]): boolean {
  let hasItemContent = false
  let hasSlotScope = false
  const inspect = (target: unknown, itemContent = false) => {
    hasSlotScope ||= target === 'slot'
    hasItemContent ||= itemContent && target === 'item'
  }
  const isContentField = (field: unknown) => field === 'image.path' || field === 'item.name' || field === 'click.target'
  function visit(items: readonly LayoutItem[], canIdentifyItem: boolean) {
    for (const item of items) {
      if (item.kind === 'field') inspect(item.row.target, canIdentifyItem && isContentField(item.row.field))
      else if (item.kind === 'image-preview') inspect(item.target, canIdentifyItem)
      else if (item.kind === 'action') inspect(item.target)
      else if (item.kind === 'group') {
        inspect(item.target)
        for (const field of item.fields)
          inspect(field.row.target, canIdentifyItem && isContentField(field.row.field))
      } else if ('items' in item) {
        const transform = item.kind === 'transform-disclosure' || item.kind === 'transform-stack'
        if (transform) inspect(item.target)
        visit(item.items, canIdentifyItem && !transform)
      }
    }
  }
  visit(items, true)
  return hasItemContent && !hasSlotScope
}

export function sectionClipboardFields(
  items: readonly LayoutItem[],
  rows: readonly JsonObject[],
  imageRow: (target?: EditorTarget) => JsonObject | undefined,
  sizeModeRow: (field: SizeModeField, target?: EditorTarget) => JsonObject | undefined,
): SectionClipboardField[] {
  const fields = new Map<string, SectionClipboardField>()
  const add = (row?: JsonObject) => {
    if (typeof row?.field !== 'string' || !row.field || row.field.startsWith('@')) return
    const target = row.target === 'slot' || row.target === 'item' ? row.target : undefined
    const groupTargetTransform = row.groupTargetTransform === true
    fields.set(editorFieldKey(row.field, target, groupTargetTransform), {
      field: row.field,
      ...(target ? { target } : {}),
      ...(groupTargetTransform ? { groupTargetTransform: true } : {}),
    })
  }
  function visit(items: readonly LayoutItem[]) {
    for (const item of items) {
      if (item.kind === 'field') add(item.row)
      else if (item.kind === 'image-preview') add(imageRow(item.target))
      else if (item.kind === 'group') {
        add(item.sizeLink?.row)
        const { ratio, percent } = objectEditorGroupSizeRows(item, sizeModeRow)
        if (ratio) {
          add(ratio)
          add(percent)
        } else for (const field of item.fields) add(field.row)
      } else if ('items' in item) visit(item.items)
    }
  }
  for (const row of rows) add(row)
  visit(items)
  return [...fields.values()]
}
