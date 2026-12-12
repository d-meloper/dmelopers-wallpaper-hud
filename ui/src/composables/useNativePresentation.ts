import { nextTick, onBeforeUnmount } from 'vue'
import type { JsonObject } from '../bridge'
import { send } from '../bridge'

/** Acknowledge the current native document only after Vue has applied its model. */
export function createNativePresentation(
  schedule: (callback: () => void) => void,
  publish: (message: JsonObject) => void,
) {
  let active = true
  let currentToken = ''
  let revision = 0
  return {
    receive(snapshot: JsonObject) {
      if (!active) return
      const token = typeof snapshot.presentationToken === 'string' ? snapshot.presentationToken : ''
      if (token === currentToken) return
      currentToken = token
      const scheduled = ++revision
      if (!token) return
      schedule(() => {
        if (!active || scheduled !== revision) return
        publish({ action: 'ui.presented', presentationToken: token })
      })
    },
    dispose() { active = false; ++revision },
  }
}

export function useNativePresentation() {
  const presentation = createNativePresentation(callback => { void nextTick(callback) }, send)
  onBeforeUnmount(presentation.dispose)
  return presentation.receive
}
