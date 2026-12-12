import type { JsonObject } from '../bridge'

import { compareWireUnsigned, laterWireUnsigned } from '../userEditPatch'

type Intent = { value?: unknown, sequence: string, requestId: string, acceptedGeneration?: string, picking?: boolean }

/** Session drafts only. Accepted values and saving remain owned by native. */
export class InteractiveUserEditState {
  readonly latest = new Map<string, Intent>()
  error = ''
  private sequence = 0n
  private scope = ''
  acceptedGeneration = '0'
  durableGeneration = '0'
  phase = 'saved'

  constructor(readonly clientId: string) {}

  private key(instanceId: string, controlId: string) { return JSON.stringify([instanceId, controlId]) }

  private target(snapshot: JsonObject) {
    return JSON.stringify([snapshot.scene?.sceneId, snapshot.scene?.epoch, snapshot.userEdit?.bindingToken])
  }

  receive(snapshot: JsonObject) {
    const scope = this.target(snapshot)
    if (scope !== this.scope) {
      this.latest.clear()
      this.error = ''
      this.acceptedGeneration = this.durableGeneration = '0'
      this.scope = scope
    }
    const userEdit = snapshot.userEdit || {}
    this.acceptedGeneration = laterWireUnsigned(this.acceptedGeneration, userEdit.acceptedGeneration)
    this.durableGeneration = laterWireUnsigned(this.durableGeneration, userEdit.durableGeneration)
    this.phase = userEdit.persistence?.phase || 'saved'
    for (const ack of userEdit.applied || []) {
      if (ack.clientId !== this.clientId) continue
      const key = this.key(ack.instanceId, ack.controlId)
      const pending = this.latest.get(key)
      if (!pending || compareWireUnsigned(ack.sequence, pending.sequence) < 0) continue
      if (ack.status === 'applied') {
        pending.value = ack.value
        pending.picking = false
        pending.acceptedGeneration = String(ack.acceptedGeneration)
        this.acceptedGeneration = laterWireUnsigned(this.acceptedGeneration, ack.acceptedGeneration)
      } else if (ack.status === 'rejected') {
        this.latest.delete(key)
        this.error = typeof ack.error === 'string' && ack.error ? ack.error : 'OPTION_REJECTED'
      } else if (ack.status === 'superseded') this.latest.delete(key)
      else if (ack.status === 'canceled' && pending.picking &&
        compareWireUnsigned(ack.sequence, pending.sequence) === 0 && ack.requestId === pending.requestId) this.latest.delete(key)
    }
    for (const [key, intent] of this.latest) {
      if (intent.acceptedGeneration && compareWireUnsigned(userEdit.acceptedGeneration, intent.acceptedGeneration) >= 0) this.latest.delete(key)
    }
    if (compareWireUnsigned(this.durableGeneration, this.acceptedGeneration) < 0 && this.phase === 'saved') this.phase = 'pending'
  }

  command(snapshot: JsonObject, instanceId: string, control: JsonObject, value: unknown, id: string, interactionId?: string): JsonObject | undefined {
    return this.inputCommand(snapshot, instanceId, control, id, { value, interactionId })
  }

  pickFileCommand(snapshot: JsonObject, instanceId: string, control: JsonObject, id: string): JsonObject | undefined {
    if (snapshot.userEdit?.interactiveFilePickerVersion !== 1 ||
      (control.kind !== 'imageFile' && control.kind !== 'launchTargetFile')) return undefined
    return this.inputCommand(snapshot, instanceId, control, id)
  }

  pickTargetCommand(snapshot: JsonObject, instanceId: string, control: JsonObject, id: string, launchType: string): JsonObject | undefined {
    if (snapshot.userEdit?.interactiveFilePickerVersion !== 1 || control.kind !== 'launchTarget' ||
      !['file', 'folder', 'application'].includes(launchType)) return undefined
    const command = this.inputCommand(snapshot, instanceId, control, id)
    return command ? { ...command, action: 'userEdit.pickTarget', launchType } : undefined
  }

  private inputCommand(snapshot: JsonObject, instanceId: string, control: JsonObject, id: string,
    edit?: { value: unknown, interactionId?: string }): JsonObject | undefined {
    if (snapshot.userEdit?.interactiveVersion !== 1 || !snapshot.userEdit.bindingToken || !snapshot.scene?.sceneId || !instanceId || control.disabled) return undefined
    if (this.target(snapshot) !== this.scope) this.receive(snapshot)
    const key = this.key(instanceId, control.id)
    if (edit && Object.is(this.latest.get(key)?.value ?? control.value, edit.value)) return undefined
    // One entry per active field, rather than one Promise/receipt per input.
    if (!this.latest.has(key) && this.latest.size >= 256) { this.error = 'OPTION_INPUT_LIMIT'; return undefined }
    const sequence = String(++this.sequence)
    this.latest.set(key, { sequence, requestId: id, ...(edit ? { value: edit.value } : { picking: true }) })
    this.error = ''
    return { action: edit ? 'userEdit.set' : 'userEdit.pickFile', intent: 'interactive', requestId: id, sceneId: snapshot.scene.sceneId,
      targetEpoch: snapshot.scene.epoch, instanceId, controlId: control.id, ...(edit ? { value: edit.value } : {}),
      clientId: this.clientId, sequence, bindingToken: snapshot.userEdit.bindingToken,
      interactionId: edit?.interactionId || id }
  }

  value(instanceId: string, control: JsonObject) { return this.latest.get(this.key(instanceId, control.id))?.value ?? control.value }

  get pending() { return this.latest.size > 0 }
}
