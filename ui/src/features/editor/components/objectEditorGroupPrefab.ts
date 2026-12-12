import type { JsonObject } from '../../../bridge'
import { composeObjectEditorSections } from './objectEditorLayout'
import type { EditorLayoutSection } from './objectEditorLayout'

export const groupPrefabTypeField = 'objectGroup.prefabType'

type PrefabOption = { id: string, label: string }
export type ObjectEditorPrefabChoices = {
  prefabId: string | null,
  options: readonly PrefabOption[],
}

export function readObjectEditorGroupPrefab(value: unknown, common = false): ObjectEditorPrefabChoices | undefined {
  if (!value || typeof value !== 'object') return
  const { prefabId, options } = value as Partial<ObjectEditorPrefabChoices>
  if (!Array.isArray(options) || (!(typeof prefabId === 'string' && prefabId) && !(common && prefabId === null))) return
  const valid = new Map<string, PrefabOption>()
  for (const option of options) {
    if (typeof option?.id !== 'string' || !option.id || typeof option.label !== 'string' || !option.label) continue
    if (!valid.has(option.id)) valid.set(option.id, { id: option.id, label: option.label })
  }
  if (prefabId === null || (typeof prefabId === 'string' && (common || valid.has(prefabId))))
    return { prefabId, options: [...valid.values()] }
}

const label = (ko: string, en: string) => ({ 'ko-KR': ko, 'en-US': en })
const countFields = [
  { field: 'objectGroup.countX', label: label('가로 개수', 'Columns') },
  { field: 'objectGroup.countY', label: label('세로 개수', 'Rows') },
]
const spacingFields = [
  { field: 'objectGroup.spaceX', label: label('가로 간격', 'Horizontal spacing') },
  { field: 'objectGroup.spaceY', label: label('세로 간격', 'Vertical spacing') },
]
const gridPropertyNames = new Set([...countFields, ...spacingFields].map(property => property.field))
const gridCountNames = new Set(countFields.map(property => property.field))
const groupTransformNames = new Set(['object.x', 'object.y', 'object.rotation'])

export function withGroupPrefabCommitBehavior(row: JsonObject): JsonObject {
  if (row.kind !== 'number' || !gridPropertyNames.has(row.field)) return row
  // Only the completed gesture may remove occupied cells. A capable native host previews separately.
  if (gridCountNames.has(row.field)) return { ...row, commitOnly: true, commitSteps: true, commitStepOnRelease: true }
  return { ...row, commitOnly: true, commitSteps: true }
}

export function projectObjectEditorGroupPrefabSections(rows: readonly JsonObject[], transforms: readonly JsonObject[],
  korean: boolean) {
  const options: EditorLayoutSection = { id: 'properties', title: label('묶음 속성', 'Group properties'), icon: 'widget', items: [
    { row: countFields }, { row: spacingFields },
  ] }
  const transform: EditorLayoutSection = { id: 'transform', title: label('트랜스폼', 'Transform'), icon: 'move', items: [
    { group: 'transform.position' }, { field: 'object.rotation' },
  ] }
  const sections = composeObjectEditorSections([options, transform], {
    fields: [...rows, ...transforms.filter(row => row.target === undefined && groupTransformNames.has(row.field))],
    korean, actionAvailable: () => false,
  })
  if (sections[0]?.id !== options.id) {
    sections.unshift({ id: options.id, label: options.title[korean ? 'ko-KR' : 'en-US'],
      iconClass: 'i-solar:widget-bold', defaultCollapsed: options.defaultCollapsed, items: [] })
  }
  return sections
}
