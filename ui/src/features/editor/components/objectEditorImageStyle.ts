import type { JsonObject } from '../../../bridge'
import type { EditorTarget, FieldItem, Label } from './objectEditorLayout'

const imageShadowTypeField = 'image.shadow.type'
const imageShadowOpacityField = 'image.shadow.opacity'
const imageColorFillStrengthField = 'image.colorFill.strength'

const labels: Record<string, Label> = {
  'image.shadow.enabled': ['이미지 그림자 사용', 'Enable image shadow'],
  [imageShadowTypeField]: ['그림자 유형', 'Shadow type'],
  'image.shadow.color': ['색상', 'Color'],
  'image.shadow.angle': ['각도', 'Angle'],
  [imageShadowOpacityField]: ['불투명도', 'Opacity'],
  'image.shadow.distance': ['거리', 'Distance'],
  'image.shadow.blur': ['흐림', 'Blur'],
  'image.shadow.spread': ['확장', 'Spread'],
  'image.outline.enabled': ['외곽선 사용', 'Enable outline'],
  'image.outline.color': ['색상', 'Color'],
  'image.outline.width': ['두께', 'Width'],
  'image.colorFill.enabled': ['색상 채우기 사용', 'Enable color fill'],
  'image.colorFill.color': ['색상', 'Color'],
  [imageColorFillStrengthField]: ['강도', 'Strength'],
}

function displayShadowValue(field: string, value: unknown) {
  return typeof value === 'number' && field === imageShadowOpacityField ? Number((value * 100).toPrecision(15)) : value
}

export function imageStyleWireValue(field: string, value: unknown) {
  return typeof value === 'number' && field === imageShadowOpacityField ? value / 100 : value
}

export function imageStyleAcknowledgedValue(field: string, value: unknown) {
  const display = displayShadowValue(field, value)
  return typeof display === 'number' || typeof display === 'string' ? String(display) : undefined
}

export function projectImageStyleFields(rows: readonly JsonObject[], target: EditorTarget | undefined, viewKey: string, korean: boolean): FieldItem[] {
  const byField = new Map(rows.map(row => [row.field, row]))
  return Object.entries(labels).flatMap<FieldItem>(([field, label]) => {
    const row = byField.get(field)
    if (!row) return []
    const base: JsonObject = { ...row, target, imageStyleViewKey: viewKey }
    if (field === imageShadowTypeField) {
      base.options = [
        { value: 'original', label: korean ? '원본 복제' : 'Original duplicate' },
        { value: 'floor', label: korean ? '바닥 인식' : 'Floor detection' },
      ]
    } else if (row.kind === 'number') {
      for (const key of ['value', 'min', 'max', 'step', 'defaultValue'])
        base[key] = displayShadowValue(field, row[key])
      base.unit = field === 'image.shadow.angle' ? '°'
        : [imageShadowOpacityField, 'image.outline.width', imageColorFillStrengthField].includes(field) ? '%' : ''
    }
    return [{ kind: 'field', key: field, row: base, label: label[korean ? 0 : 1] }]
  })
}
