import type { JsonObject } from '../bridge'

import { computed, reactive } from 'vue'

import { requestId, send } from '../bridge'
import { InteractiveUserEditState } from './interactiveUserEditState'

/** Immediate option input has application acks, not durable field receipts. */
export function useInteractiveUserEdit(model: () => JsonObject) {
  const state = reactive(new InteractiveUserEditState(requestId()))
  const supported = computed(() => model().userEdit?.interactiveVersion === 1)
  const pickerSupported = computed(() => supported.value && model().userEdit?.interactiveFilePickerVersion === 1)
  const saving = computed(() => state.pending || state.phase === 'pending' || state.phase === 'saving')
  const error = computed(() => {
    const message = state.error || (state.phase === 'error' || state.phase === 'conflict' ? model().userEdit?.persistence?.error || 'SAVE_FAILED' : '')
    const settings = model().settings || {}
    const english = (settings.language === 'system' ? settings.resolvedLanguage : settings.language) === 'en-US'
    if (message === 'OPTION_REJECTED') return english ? 'The value could not be applied.' : '값을 적용하지 못했습니다.'
    if (message === 'OPTION_INPUT_LIMIT') return english ? 'Please wait for the current changes to apply.' : '진행 중인 변경사항이 적용될 때까지 기다려 주세요.'
    if (message === 'SAVE_FAILED') return english ? 'The changes are applied, but could not be saved.' : '변경사항이 적용되었지만 저장하지 못했습니다.'
    return message
  })
  function set(instanceId: string, control: JsonObject, value: unknown, interactionId?: string) {
    const command = state.command(model(), instanceId, control, value, requestId(), interactionId)
    if (command) send(command)
  }
  function pickFile(instanceId: string, control: JsonObject) {
    const command = state.pickFileCommand(model(), instanceId, control, requestId())
    if (command) send(command)
  }
  function pickTarget(instanceId: string, control: JsonObject, launchType: string) {
    const command = state.pickTargetCommand(model(), instanceId, control, requestId(), launchType)
    if (command) send(command)
  }
  function retry() {
    if (!supported.value) return
    send({ action: 'userEdit.retrySave', intent: 'interactive', sceneId: model().scene?.sceneId,
      targetEpoch: model().scene?.epoch, clientId: state.clientId, bindingToken: model().userEdit?.bindingToken })
  }
  return { supported, pickerSupported, saving, error, phase: computed(() => state.phase), receive: (snapshot: JsonObject) => state.receive(snapshot),
    value: (instanceId: string, control: JsonObject) => state.value(instanceId, control), set, pickFile, pickTarget, retry }
}
