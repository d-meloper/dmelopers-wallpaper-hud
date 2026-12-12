import type { JsonObject } from './bridge'

/** Compare uint64 wire values without losing the decimal string precision. */
export function compareWireUnsigned(left: unknown, right: unknown) {
  const decimal = (value: unknown) => String(value ?? '0').replace(/^0+(?=\d)/, '')
  const a = decimal(left)
  const b = decimal(right)
  if (!/^\d+$/.test(a) || !/^\d+$/.test(b)) return 0
  return a.length === b.length ? a === b ? 0 : a > b ? 1 : -1 : a.length > b.length ? 1 : -1
}

export function laterWireUnsigned(left: unknown, right: unknown) {
  return compareWireUnsigned(left, right) >= 0 ? String(left ?? '0') : String(right ?? '0')
}

/** A save result may advance durability, but never replace newer applied values. */
export function mergeUserEditStatus(current: JsonObject, incoming: JsonObject): JsonObject {
  const acceptedGeneration = laterWireUnsigned(current.acceptedGeneration, incoming.acceptedGeneration)
  const durableGeneration = laterWireUnsigned(current.durableGeneration, incoming.durableGeneration)
  const incomingIsCurrent = compareWireUnsigned(incoming.acceptedGeneration, current.acceptedGeneration) >= 0
  const persistence = { ...(incomingIsCurrent ? incoming.persistence : current.persistence) }
  if (compareWireUnsigned(durableGeneration, acceptedGeneration) < 0 && persistence.phase === 'saved') persistence.phase = 'pending'
  if (compareWireUnsigned(durableGeneration, acceptedGeneration) >= 0 && persistence.phase !== 'conflict') persistence.phase = 'saved'
  return { ...current, ...(incomingIsCurrent ? incoming : {}), acceptedGeneration, durableGeneration, persistence,
    // Acks are independent of the generation of the model carrying them.
    applied: incoming.applied ?? current.applied }
}

/** Object editor receipts use the same scope in full models and status patches. */
export function objectEditorAcknowledgements(snapshot: JsonObject, clientId: string): JsonObject[] {
  const editor = snapshot.objectEditor
  if (!editor?.session || editor.targetVersion === undefined) return []
  const applied = snapshot.userEdit?.applied
  const full = Array.isArray(editor.acks) ? editor.acks : editor.ack ? [editor.ack] : []
  return [...(Array.isArray(applied) ? applied : []), ...full].filter(ack =>
    ack?.clientId === clientId && ack.session === editor.session &&
    String(ack.targetVersion) === String(editor.targetVersion) && typeof ack.field === 'string')
}

function applyObjectEditorImageStyleField(editor: JsonObject | undefined, delta: JsonObject | undefined) {
  if (!editor || !delta || editor.session !== delta.session ||
      String(editor.targetVersion) !== String(delta.targetVersion) || !Array.isArray(editor.rows)) return editor
  const apply = (row: JsonObject) => row.field === delta.field
    ? { ...row, value: delta.value, mixed: delta.mixed === true } : row
  return { ...editor, rows: editor.rows.map((row: JsonObject) => {
    if (row.imageStyleToken !== delta.imageStyleToken || (row.target ?? '') !== (delta.target ?? '')) return row
    if (Array.isArray(row.imageStyleRows)) return { ...row, imageStyleRows: row.imageStyleRows.map(apply) }
    return apply(row)
  }) }
}

/** Keep mounted controls/IME owners intact while replacing only changed values. */
export function applyUserEditPatch(current: JsonObject | undefined, patch: JsonObject): JsonObject | undefined {
  if (!current || current.scene?.sceneId !== patch.sceneId || String(current.scene?.epoch ?? '') !== String(patch.epoch ?? '')) return current
  const previous = current.userEdit || {}
  const incoming = patch.userEdit || {}
  const isCurrent = compareWireUnsigned(incoming.acceptedGeneration, previous.acceptedGeneration) >= 0
  const userEdit = mergeUserEditStatus(previous, incoming)
  if (isCurrent && Array.isArray(patch.values) && patch.values.length) {
    const values = new Map<string, Map<string, unknown>>()
    for (const value of patch.values) {
      if (typeof value.instanceId !== 'string' || typeof value.controlId !== 'string') continue
      let instance = values.get(value.instanceId)
      if (!instance) { instance = new Map(); values.set(value.instanceId, instance) }
      instance.set(value.controlId, value.value)
    }
    userEdit.instances = (previous.instances || []).map((instance: JsonObject) => {
      const changes = values.get(instance.instanceId)
      if (!changes) return instance
      return { ...instance, controls: (instance.controls || []).map((control: JsonObject) => changes.has(control.id)
        ? { ...control, value: changes.get(control.id) } : control) }
    })
  }
  const objectEditor = isCurrent ? applyObjectEditorImageStyleField(current.objectEditor, patch.objectEditorImageStyle) : current.objectEditor
  return { ...current, scene: isCurrent ? { ...current.scene, generation: patch.generation ?? current.scene?.generation } : current.scene,
    ...(objectEditor ? { objectEditor } : {}), userEdit }
}

/** Late full models from unrelated workers must not undo a newer option patch. */
export function retainNewerUserEdit(current: JsonObject | undefined, incoming: JsonObject): JsonObject {
  if (!current || current.scene?.sceneId !== incoming.scene?.sceneId || String(current.scene?.epoch ?? '') !== String(incoming.scene?.epoch ?? '')) return incoming
  if (current.userEdit?.interactiveVersion !== 1 || incoming.userEdit?.interactiveVersion !== 1) return incoming
  const stale = compareWireUnsigned(incoming.userEdit.acceptedGeneration, current.userEdit.acceptedGeneration) < 0
  let objectEditor = incoming.objectEditor
  if (stale && objectEditor?.session === current.objectEditor?.session &&
      String(objectEditor?.targetVersion) === String(current.objectEditor?.targetVersion) &&
      Array.isArray(objectEditor?.rows) && Array.isArray(current.objectEditor?.rows)) {
    const currentEditor = current.objectEditor
    const styleKey = (row: JsonObject) => JSON.stringify([row.target, row.field, row.imageStyleToken])
    const imageStyleRows = new Map<string, JsonObject>(currentEditor.rows
      .filter((row: JsonObject) => typeof row.imageStyleToken === 'string')
      .map((row: JsonObject) => [styleKey(row), row]))
    objectEditor = { ...objectEditor, rows: objectEditor.rows.map((row: JsonObject) => {
      const latest = imageStyleRows.get(styleKey(row))
      if (!latest) return row
      return Array.isArray(latest.imageStyleRows) ? { ...row, imageStyleRows: latest.imageStyleRows }
        : { ...row, value: latest.value, mixed: latest.mixed }
    }) }
    // A status patch can advance the generation before the full editor model.
    // Keep the current transform rows when an older full model has the same owner.
    const selection = objectEditor.selectionIds
    if (Array.isArray(currentEditor.transformRows) && Array.isArray(currentEditor.selectionIds) &&
      Array.isArray(selection) && currentEditor.selectionIds.length === selection.length &&
      currentEditor.selectionIds.every((id: unknown, index: number) => String(id) === String(selection[index]))) {
      objectEditor.transformRows = currentEditor.transformRows
      objectEditor.groupTargetTransformRows = currentEditor.groupTargetTransformRows
    }
  }
  return { ...incoming, scene: stale ? { ...incoming.scene, generation: current.scene?.generation } : incoming.scene,
    ...(objectEditor ? { objectEditor } : {}),
    userEdit: { ...mergeUserEditStatus(current.userEdit, incoming.userEdit), instances: stale ? current.userEdit.instances : incoming.userEdit.instances } }
}
