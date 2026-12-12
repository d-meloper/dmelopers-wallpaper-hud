import type { JsonObject } from '../../../bridge'

export type Localized = { 'ko-KR': string, 'en-US': string }
export type Label = readonly [korean: string, english: string]
export type EditorTarget = 'slot' | 'item'
export const editorFieldKey = (field: string, target?: EditorTarget, groupTargetTransform = false) => {
  const key = target ? `${target}/${field}` : field
  return groupTargetTransform ? `group-target/${key}` : key
}
export const editorRowKey = (row: JsonObject) => editorFieldKey(row.field, row.target, row.groupTargetTransform === true)

export const transformDisclosureId = (sectionId: string) => `${sectionId}/transform`
export const transformSizeFields = ['object.width', 'object.height']
export const sizeResetLabel: Label = ['크기 재설정', 'Reset size']
export const imageSizePercentField = 'object.imageSizePercent'
export const sizeRatioField = 'object.sizeRatio'
export type SizeModeField = typeof imageSizePercentField | typeof sizeRatioField
export function isSizeModeField(field: unknown): field is SizeModeField {
  return field === imageSizePercentField || field === sizeRatioField
}
export const transformResizeFields = [...transformSizeFields, imageSizePercentField, sizeRatioField]
export const slotItemSizeLinkedField = 'slot.itemSizeLinked'
export const rotationRange = { min: 0, max: 360, step: 1, defaultValue: 0 }
export const slotBorderDensityField = 'image.nineSlice.borderDensity'
export const slotBorderDensityRange = { min: 0, max: 2, step: 0.1, defaultValue: 1 }
const imageOffsetRange = { min: -30, max: 30, step: 0.1, defaultValue: 0 }
export const imageSliderRanges = {
  'image.offsetX': imageOffsetRange,
  'image.offsetY': imageOffsetRange,
  'image.scale': { min: 0, max: 2, step: 0.01, defaultValue: 1 },
}
export type ImageAdjustmentField = keyof typeof imageSliderRanges
export const imageOffsetFields = Object.keys(imageSliderRanges) as ImageAdjustmentField[]

export function displayRotation(value: number) {
  if (value >= 0 && value <= rotationRange.max) return value === 0 ? 0 : value
  const angle = value % rotationRange.max
  if (angle === 0) return 0
  return angle < 0 ? angle + rotationRange.max : angle
}

export function isImageAdjustmentField(field: unknown): field is ImageAdjustmentField {
  return typeof field === 'string' && Object.hasOwn(imageSliderRanges, field)
}

const fieldLabels: Record<string, Label> = {
  'object.x': ['X', 'X'], 'object.y': ['Y', 'Y'], 'object.width': ['너비', 'Width'], 'object.height': ['높이', 'Height'],
  'object.rotation': ['회전', 'Rotation'], 'object.scale': ['배율', 'Scale'],
  'image.path': ['이미지', 'Image'], 'item.name': ['실행 객체 이름', 'Launch object name'],
  [slotBorderDensityField]: ['모서리 밀도 배율', 'Border density scale'],
  [slotItemSizeLinkedField]: ['슬롯 크기 함께 조절', 'Resize slot together'],
  'image.offsetX': ['X', 'X'], 'image.offsetY': ['Y', 'Y'], 'image.scale': ['배율', 'Scale'],
  'click.target': ['실행 대상', 'Launch target'], 'text.content': ['내용', 'Content'],
  'text.color': ['글자 색상', 'Text color'], 'text.fontSize': ['글자 크기', 'Font size'],
  'rectangle.color': ['색상', 'Color'], 'rectangle.opacity': ['불투명도', 'Opacity'],
}

export function fieldLabel(row: JsonObject, korean: boolean): string {
  const label = fieldLabels[String(row.field)]
  return label ? label[korean ? 0 : 1] : String(row.label || row.field)
}

const sectionIcons = new Map([
  ['play', 'i-solar:play-bold'],
  ['play-circle', 'i-solar:play-circle-bold'],
  ['gps', 'i-solar:gps-bold'], ['widget', 'i-solar:widget-bold'],
  ['move', 'i-lucide:move'], ['image', 'i-lucide:image'], ['package', 'i-lucide:package'], ['type', 'i-lucide:type'],
  ['rectangle-horizontal', 'i-lucide:rectangle-horizontal'], ['puzzle', 'i-lucide:puzzle'],
  ['sliders-horizontal', 'i-lucide:sliders-horizontal'], ['square', 'i-lucide:square'], ['settings', 'i-lucide:settings'],
  ['link-2', 'i-lucide:link-2'], ['gauge', 'i-lucide:gauge'],
  ['outline', 'i-lucide:scan'], ['click-action', 'i-lucide:mouse-pointer-click'], ['child-size', 'i-lucide:scaling'],
  ['edit-exposure', 'i-lucide:eye'], ['hover-send', 'i-lucide:arrow-up-right'], ['hover-receive', 'i-lucide:arrow-down-left'],
  ['animation', 'i-lucide:film'], ['input-group', 'i-lucide:group'], ['hover-feedback', 'i-lucide:mouse-pointer-2'],
  ['audio-playback', 'i-lucide:audio-lines'], ['particle-playback', 'i-lucide:sparkles'], ['slot', 'i-lucide:square-dashed'],
  ['object-group', 'i-lucide:boxes'], ['slot-presentation', 'i-lucide:layout-grid'], ['indicator-bar', 'i-lucide:gauge'],
  ['clock', 'i-lucide:clock'], ['clock-text', 'i-lucide:timer'],
])

const actionIds = [
  'image.preview', 'image.resetSize', 'image.openAdjustment', 'image.resetOverride',
  'slot.empty', 'slot.createItem', 'component.add', 'image.adjustment.preview', 'image.adjustment.reset',
] as const
export type EditorAction = typeof actionIds[number]

const groupFields = {
  'transform.position': ['object.x', 'object.y'],
  'transform.size': transformSizeFields,
  'image.adjustment': imageOffsetFields,
  'item.launch': ['item.name', 'click.target'],
}
export type EditorGroup = keyof typeof groupFields

type FieldEntry = { field: string, label?: Localized, hidden?: boolean, target?: EditorTarget }
type ActionEntry = { action: EditorAction, label?: Localized, hidden?: boolean, target?: EditorTarget }
type LayoutContentEntry = FieldEntry | ActionEntry | { group: EditorGroup | 'image.basic', label?: Localized, hidden?: boolean, target?: EditorTarget } |
  { divider: true, label?: Localized } | { row: readonly (FieldEntry | ActionEntry)[], hidden?: boolean }
type LayoutEntry = LayoutContentEntry | { transform: readonly LayoutContentEntry[] }

export interface EditorLayoutSection {
  id: string
  title: Localized
  icon?: string
  defaultCollapsed?: boolean
  items: readonly LayoutEntry[]
}

export interface ObjectEditorLayout {
  editor?: readonly EditorLayoutSection[]
  imageAdjustment?: readonly EditorLayoutSection[]
  resetFields?: readonly ImageAdjustmentField[]
}

export type ObjectEditorLayoutsByTarget = Partial<Record<'object' | EditorTarget, { primary?: ObjectEditorLayout }>>

export type FieldItem = { kind: 'field', key: string, row: JsonObject, label?: string, transformSliderLine?: boolean }
type ActionItem = { kind: 'action', key: string, action: EditorAction, label?: string, iconClass?: string, target?: EditorTarget }
export type ImagePreviewItem = { kind: 'image-preview', key: string, label?: string, target?: EditorTarget, detailsAction?: ActionItem }
export type GroupItem = { kind: 'group', key: string, group: EditorGroup, fields: readonly FieldItem[], label?: string,
  hideSizeReset?: boolean, showSizeControls?: boolean, sizeResetLabel?: string, target?: EditorTarget, sizeLink?: FieldItem }

const hasSizeFields = (fields: readonly FieldItem[]) => transformSizeFields.every(field => fields.some(item => item.row.field === field))

export function objectEditorGroupSizeRows(item: GroupItem, lookup: (field: SizeModeField, target?: EditorTarget) => JsonObject | undefined) {
  const hasSizeInputs = item.group === 'transform.size' && item.showSizeControls !== false && hasSizeFields(item.fields)
  const ratio = hasSizeInputs ? lookup(sizeRatioField, item.target) : undefined
  return { ratio, percent: ratio ? lookup(imageSizePercentField, item.target) : undefined }
}

export type LayoutItem = FieldItem | ActionItem | ImagePreviewItem | GroupItem | { kind: 'divider', key: string, label?: string } |
  { kind: 'transform-disclosure', key: string, items: readonly LayoutItem[], divider?: boolean, label?: string, target?: EditorTarget } |
  { kind: 'transform-stack', key: string, items: readonly LayoutItem[], target?: EditorTarget } |
  { kind: 'row' | 'image-stack', key: string, items: readonly LayoutItem[] }

export type ResolvedEditorSection = {
  id: string, label: string, iconClass?: string, defaultCollapsed?: boolean,
  items: readonly LayoutItem[], panelId: string, expanded: boolean, transformExpanded: boolean,
}

type CompositionContext = {
  fields: readonly JsonObject[], korean: boolean, target?: EditorTarget,
  slotSizeLink?: JsonObject,
  actionAvailable: (action: EditorAction, target?: EditorTarget) => boolean,
}
type EditorFormContext = CompositionContext & {
  transformRows: readonly JsonObject[], emptySlot: boolean, groupTarget: boolean, slotItemMissing?: boolean,
  common?: boolean, layoutPeers?: readonly ObjectEditorLayout[], layoutByTarget?: ObjectEditorLayoutsByTarget,
}

const actionItem = (action: EditorAction, label?: string, target?: EditorTarget): ActionItem =>
  ({ kind: 'action', key: editorFieldKey(action, target), action, label, target })
const fieldItem = (row: JsonObject, label?: string): FieldItem => ({
  kind: 'field', key: editorRowKey(row), row, label,
  transformSliderLine: row.field === 'object.rotation' && row.commitOnly === true,
})
const groupItem = (group: EditorGroup, fields: readonly FieldItem[], target?: EditorTarget, label?: string): GroupItem =>
  ({ kind: 'group', key: editorFieldKey(group, target), group, fields, target, ...(label ? { label } : {}) })
const transformStack = (items: readonly LayoutItem[], target?: EditorTarget): LayoutItem =>
  ({ kind: 'transform-stack', key: 'transform', items, target })
const localized = (value: Localized | undefined, korean: boolean) => value?.[korean ? 'ko-KR' : 'en-US']
const isImageRow = (row: JsonObject) => String(row.field).startsWith('image.')
const isImagePathRow = (row: JsonObject) => row.field === 'image.path' && row.kind === 'imageFile'
const imagePreviewItem = (key: string, target?: EditorTarget, label?: string): ImagePreviewItem =>
  ({ kind: 'image-preview', key, target, label })

function imageStack(fields: readonly FieldItem[], target: EditorTarget | undefined): LayoutItem | undefined {
  const preview = fields.find(field => isImagePathRow(field.row))
  const items: LayoutItem[] = []
  if (preview) items.push(imagePreviewItem(preview.key, target, preview.label))
  for (const field of fields) {
    if (field === preview) continue
    items.push(field)
  }
  return items.length ? { kind: 'image-stack', key: editorFieldKey('image.basic', target), items } : undefined
}

export function composeObjectEditorSections(sections: readonly EditorLayoutSection[], context: CompositionContext,
  fallback: readonly EditorLayoutSection[] = []) {
  const fields = new Map(context.fields.map(row => [editorFieldKey(row.field, row.target), row]))
  const usedFields = new Set<string>()
  const usedActions = new Set<string>()
  const hiddenActions = new Set<string>()
  const hiddenSizeResets = new Set<EditorTarget | undefined>()
  const ratioTargets = new Set<EditorTarget | undefined>()
  const previewTargets = new Set<EditorTarget | undefined>()
  const sizeResets = new Map<EditorTarget | undefined, ActionItem>()
  const imageDetails = new Map<EditorTarget | undefined, ActionItem>()
  let declaresSizeLink = false
  function collectDeclarations(entries: readonly LayoutEntry[], parentHidden = false) {
    for (const entry of entries) {
      const hidden = parentHidden || ('hidden' in entry && entry.hidden === true)
      if ('action' in entry && hidden) {
        const target = entry.target ?? context.target
        if (entry.action === 'image.resetSize') hiddenSizeResets.add(target)
        if (fallback.length) hiddenActions.add(editorFieldKey(entry.action, target))
      }
      if (!hidden && 'field' in entry && entry.field === slotItemSizeLinkedField &&
        (entry.target ?? context.target) === 'item') declaresSizeLink = true
      if ('row' in entry) collectDeclarations(entry.row, hidden)
      if ('transform' in entry) collectDeclarations(entry.transform, hidden)
    }
  }
  for (const section of [...sections, ...fallback]) collectDeclarations(section.items)
  const lookupField = (field: string, target?: EditorTarget, label?: Localized) => {
    const key = editorFieldKey(field, target)
    const row = fields.get(key)
    if (!row || usedFields.has(key) || (field === 'image.path' && usedActions.has(editorFieldKey('image.preview', target)))) return undefined
    usedFields.add(key)
    return fieldItem(row, localized(label, context.korean))
  }
  const lookupAction = (action: EditorAction, target?: EditorTarget, label?: Localized) => {
    const key = editorFieldKey(action, target)
    if (!actionIds.includes(action) || hiddenActions.has(key) || usedActions.has(key) || !context.actionAvailable(action, target) ||
      (action === 'image.preview' && usedFields.has(editorFieldKey('image.path', target)))) return undefined
    usedActions.add(key)
    const item = actionItem(action, localized(label, context.korean), target)
    if (action === 'image.resetSize') sizeResets.set(target, item)
    if (action === 'image.openAdjustment') imageDetails.set(target, item)
    return item
  }
  const resolve = (entry: LayoutEntry, index: number): LayoutItem | undefined => {
    if ('hidden' in entry && entry.hidden) return undefined
    const target = ('target' in entry ? entry.target : undefined) ?? context.target
    if ('field' in entry) {
      const item = lookupField(entry.field, target, entry.label)
      if (item && isImagePathRow(item.row)) {
        previewTargets.add(target)
        return imagePreviewItem(item.key, target, item.label)
      }
      return item
    }
    if ('action' in entry) {
      const item = lookupAction(entry.action, target, entry.label)
      if (item?.action === 'image.preview') {
        previewTargets.add(target)
        return imagePreviewItem(item.key, target, item.label)
      }
      return item
    }
    if ('group' in entry) {
      if (entry.group === 'image.basic') {
        const matches = context.fields.filter(row => row.target === target && isImageRow(row) &&
          !isImageAdjustmentField(row.field) && row.field !== slotBorderDensityField)
          .map(row => lookupField(row.field, target)).filter((item): item is FieldItem => !!item)
        if (matches.some(item => isImagePathRow(item.row))) {
          previewTargets.add(target)
          lookupAction('image.openAdjustment', target)
        }
        return imageStack(matches, target)
      }
      const matches = groupFields[entry.group]?.map(field => lookupField(field, target)).filter((item): item is FieldItem => !!item)
      if (!matches?.length) return undefined
      const group = groupItem(entry.group, matches, target, localized(entry.label, context.korean))
      if (group.group === 'transform.size' && target === 'slot' && declaresSizeLink && context.slotSizeLink)
        group.sizeLink = fieldItem(context.slotSizeLink)
      if (group.group === 'transform.size' && matches.some(item => item.row.field === 'object.width') &&
        transformSizeFields.every(field => {
          const row = fields.get(editorFieldKey(field, target))
          return row && !row.disabled
        })) {
        ratioTargets.add(target)
        if (hiddenSizeResets.has(target) || !context.actionAvailable('image.resetSize', target)) group.hideSizeReset = true
      }
      return group
    }
    if ('row' in entry) {
      const items = entry.row.map(resolve).filter((item): item is LayoutItem => !!item)
      return items.length ? { kind: 'row', key: `row-${index}`, items } : undefined
    }
    if ('transform' in entry) {
      const items = resolveItems(entry.transform)
      if (!items.length) return undefined
      const first = entry.transform[0]
      const target = first && 'target' in first ? first.target : undefined
      if (target !== 'item') return { kind: 'transform-disclosure', key: 'transform-disclosure', items, target }
      const sizeLink = items.find((item): item is FieldItem =>
        item.kind === 'field' && item.row.field === slotItemSizeLinkedField)
      if (sizeLink) {
        const sizeGroup = items.find((item): item is GroupItem => item.kind === 'group' && item.group === 'transform.size')
        if (sizeGroup) {
          sizeGroup.sizeLink = sizeLink
          items.splice(items.indexOf(sizeLink), 1)
        } else {
          items.splice(items.indexOf(sizeLink), 1, { ...groupItem('transform.size', [], target), sizeLink })
        }
      }
      return { kind: 'transform-disclosure', key: 'transform-disclosure', items, target,
        label: context.korean ? '실행 객체 트랜스폼' : 'Launch object transform' }
    }
    return { kind: 'divider', key: `divider-${index}`, label: localized(entry.label, context.korean) }
  }
  function resolveItems(entries: readonly LayoutEntry[]) {
    const items: LayoutItem[] = []
    for (const [index, entry] of entries.entries()) {
      const item = resolve(entry, index)
      const previous = items.at(-1)
      if (!item || (item.kind === 'divider' && (!previous || previous.kind === 'divider'))) continue
      if (previous?.kind === 'divider' && !previous.label && item.kind === 'transform-disclosure') {
        items[items.length - 1] = { ...item, divider: true }
      } else items.push(item)
    }
    if (items.at(-1)?.kind === 'divider') items.pop()
    return items
  }
  function placeEditorActions(items: readonly LayoutItem[]): LayoutItem[] {
    const result: LayoutItem[] = []
    for (const item of items) {
      if (item.kind === 'action' && item.action === 'image.resetSize' &&
        (ratioTargets.has(item.target) || hiddenSizeResets.has(item.target))) continue
      if (item.kind === 'action' && item.action === 'image.openAdjustment' && previewTargets.has(item.target)) continue
      if (item.kind === 'divider' && (!result.length || result.at(-1)?.kind === 'divider')) continue
      if ('items' in item) {
        const children = placeEditorActions(item.items)
        if (children.length) result.push({ ...item, items: children })
      } else if (item.kind === 'image-preview') {
        result.push({ ...item, detailsAction: imageDetails.get(item.target) })
      } else if (item.kind === 'group' && item.group === 'transform.size' && ratioTargets.has(item.target)) {
        const label = sizeResets.get(item.target)?.label
        result.push(label === undefined ? item : { ...item, sizeResetLabel: label })
      } else result.push(item)
    }
    if (result.at(-1)?.kind === 'divider') result.pop()
    return result
  }
  const resolvedSections = sections.map(section => ({ section, resolved: resolveItems(section.items) }))
  // Give every declared section first choice of fields, then append any remaining controls.
  for (const section of fallback) {
    const resolved = resolveItems(section.items)
    const existing = resolvedSections.find(entry => entry.section.id === section.id)
    if (!existing) {
      resolvedSections.push({ section, resolved })
      continue
    }
    for (const item of resolved) {
      const index = item.kind === 'transform-disclosure'
        ? existing.resolved.findIndex(entry => entry.kind === item.kind && entry.target === item.target)
        : -1
      const disclosure = existing.resolved[index]
      if (item.kind === 'transform-disclosure' && disclosure?.kind === 'transform-disclosure')
        existing.resolved[index] = { ...disclosure, items: [...disclosure.items, ...item.items] }
      else existing.resolved.push(item)
    }
  }
  return resolvedSections.flatMap(({ section, resolved }) => {
    const items = (sizeResets.size && (ratioTargets.size || hiddenSizeResets.size)) || previewTargets.size
      ? placeEditorActions(resolved) : resolved
    const isTransform = (item: LayoutItem) => (item.kind === 'group' &&
      (item.group === 'transform.position' || item.group === 'transform.size')) ||
      (item.kind === 'field' && item.transformSliderLine)
    const firstTransform = items.findIndex(isTransform)
    if (firstTransform >= 0 && items.slice(firstTransform).every(isTransform)) {
      const first = items[firstTransform]!
      const target = first.kind === 'group' ? first.target : first.kind === 'field' ? first.row.target : undefined
      const start = items[firstTransform - 1]?.kind === 'divider' ? firstTransform - 1 : firstTransform
      items.splice(start, items.length - start, transformStack(items.slice(start), target))
    }
    return items.length ? [{
      id: section.id, label: localized(section.title, context.korean) || section.id,
      iconClass: sectionIcons.get(section.icon ?? 'puzzle'), defaultCollapsed: section.defaultCollapsed,
      items,
    }] : []
  })
}

const imagePreviewKey = (item: ImagePreviewItem) => JSON.stringify(['image-preview', item.target])
const actionKey = (item: ActionItem) => JSON.stringify(['action', item.key])
const sizeGroupKey = (item: GroupItem) => JSON.stringify(['size-group', item.target])
const groupResetAction = (item: GroupItem) => actionItem('image.resetSize', item.sizeResetLabel, item.target)

function editorItemKeys(item: LayoutItem): readonly string[] {
  if (item.kind === 'field') return [JSON.stringify(['field', item.key, item.row.kind])]
  if (item.kind === 'image-preview') return [imagePreviewKey(item), ...(item.detailsAction ? [actionKey(item.detailsAction)] : [])]
  if (item.kind === 'action') return [actionKey(item)]
  if (item.kind === 'group') return [
    ...item.fields.flatMap(editorItemKeys), ...(item.sizeLink ? editorItemKeys(item.sizeLink) : []),
    ...(item.group === 'transform.size' && hasSizeFields(item.fields)
      ? [sizeGroupKey(item), ...(item.hideSizeReset ? [] : [actionKey(groupResetAction(item))])] : []),
  ]
  return 'items' in item ? item.items.flatMap(editorItemKeys) : []
}

function keepCommonItems(items: readonly LayoutItem[], available: (key: string) => boolean): LayoutItem[] {
  const result: LayoutItem[] = []
  for (const item of items) {
    if (item.kind === 'divider') {
      if (result.length && result.at(-1)?.kind !== 'divider') result.push(item)
    } else if ('items' in item) {
      const children = keepCommonItems(item.items, available)
      if (children.length) result.push({ ...item, items: children })
    } else if (item.kind === 'image-preview') {
      const detailsAction = item.detailsAction && available(actionKey(item.detailsAction)) ? item.detailsAction : undefined
      if (available(imagePreviewKey(item))) result.push({ ...item, detailsAction })
      else if (detailsAction) result.push(detailsAction)
    } else if (item.kind === 'group') {
      const fields = item.fields.filter(field => editorItemKeys(field).every(available))
      const sizeLink = item.sizeLink && editorItemKeys(item.sizeLink).every(available) ? item.sizeLink : undefined
      if (item.group !== 'transform.size') {
        if (fields.length || sizeLink) result.push({ ...item, fields, sizeLink })
        continue
      }
      const reset = groupResetAction(item)
      const showReset = hasSizeFields(item.fields) && !item.hideSizeReset && available(actionKey(reset))
      const showSizeControls = hasSizeFields(fields) && available(sizeGroupKey(item))
      if (fields.length || sizeLink) result.push({ ...item, fields, sizeLink, showSizeControls, hideSizeReset: !showReset })
      if (showReset && !showSizeControls) result.push(reset)
    } else if (editorItemKeys(item).every(available)) result.push(item)
  }
  if (result.at(-1)?.kind === 'divider') result.pop()
  return result
}

function commonEditorSections(context: EditorFormContext) {
  const { fields, transformRows, layoutByTarget } = context
  const sections: ReturnType<typeof composeObjectEditorSections> = []
  const ids = new Set<string>()
  for (const role of ['item', 'slot', 'object'] as const) {
    const target = role === 'object' ? undefined : role
    const properties = fields.filter(row => row.target === target && row.disabled !== true)
    const transforms = transformRows.filter(row => row.target === target && row.disabled !== true && !isSizeModeField(row.field))
    const approved = [...properties, ...transforms]
    if (!approved.length) continue

    const propertyItems: LayoutContentEntry[] = [
      { group: 'image.basic', target }, { group: 'item.launch', target },
      ...properties.filter(row => row.field !== slotItemSizeLinkedField).map(row => ({ field: String(row.field), target })),
    ]
    const transformItems: LayoutContentEntry[] = [
      { group: 'transform.position', target }, { group: 'transform.size', target },
      ...transforms.map(row => ({ field: String(row.field), target })),
    ]
    if (properties.some(row => row.field === slotItemSizeLinkedField))
      transformItems.push({ field: slotItemSizeLinkedField, target })
    const fallback: EditorLayoutSection[] = target === 'item' ? [{
      id: 'slot-item', title: { 'ko-KR': '슬롯 실행 객체', 'en-US': 'Slot launch object' }, icon: 'play-circle',
      items: [...propertyItems, { transform: transformItems }],
    }] : [
      ...(target === 'slot' ? [{ id: 'slot-image', title: { 'ko-KR': '슬롯', 'en-US': 'Slot' }, icon: 'image', items: propertyItems }] : []),
      { id: target === 'slot' ? 'slot-transform' : 'transform', title: { 'ko-KR': '트랜스폼', 'en-US': 'Transform' },
        icon: 'move', items: transformItems },
    ]
    const projected = composeObjectEditorSections(layoutByTarget?.[role]?.primary?.editor ?? [], {
      ...context, fields: approved,
      slotSizeLink: properties.find(row => row.field === slotItemSizeLinkedField && row.target === 'item'),
      actionAvailable: (action, owner) => owner === target && context.actionAvailable(action, owner),
    }, fallback)
    for (const section of projected) {
      const id = ids.has(section.id) ? `${role}/${section.id}` : section.id
      ids.add(id)
      sections.push({ ...section, id })
    }
  }
  return sections
}

export function projectObjectEditorFormSections(layout: ObjectEditorLayout | undefined, context: EditorFormContext) {
  // Native already intersected these rows by role, capability and explicit hides.
  if (context.common && context.layoutByTarget) return commonEditorSections(context)
  if (!Array.isArray(layout?.editor)) return []
  const { groupTarget, emptySlot, slotItemMissing, korean, actionAvailable, common } = context
  const fields = context.fields.filter(row => (!groupTarget || !String(row.field).startsWith('objectGroup.')) &&
    (!emptySlot || row.target === 'slot'))
  const transforms = context.transformRows.filter(row => !isSizeModeField(row.field) &&
    (!groupTarget || row.positionPercent === true || (row.field !== 'object.x' && row.field !== 'object.y')))
  const canDisplay = (row: JsonObject) => (!(emptySlot || slotItemMissing) || row.target !== 'item') &&
    (!common || row.disabled !== true)
  const composition = {
    fields: [...fields, ...transforms].filter(canDisplay),
    slotSizeLink: context.fields.find(row => row.field === slotItemSizeLinkedField && row.target === 'item' &&
      (!common || row.disabled !== true)),
    korean, actionAvailable,
  }
  const projected = composeObjectEditorSections(layout.editor, composition)
  const peers = context.layoutPeers?.map(peer => new Set(
    composeObjectEditorSections(peer.editor ?? [], composition).flatMap(section => section.items.flatMap(editorItemKeys))))
  if (!peers?.length) return projected
  return projected.flatMap(section => {
    const items = keepCommonItems(section.items, key => peers.every(peer => peer.has(key)))
    return items.length ? [{ ...section, items }] : []
  })
}

export function projectImageAdjustmentItems(rows: readonly JsonObject[]): readonly LayoutItem[] {
  return [groupItem('image.adjustment', rows.map(row => fieldItem(row))), actionItem('image.adjustment.reset')]
}

export const defaultEditorActions = {
  adjustmentPreview: [actionItem('image.adjustment.preview')],
}
