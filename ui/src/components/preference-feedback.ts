import { message } from 'ant-design-vue'
import { h } from 'vue'

type FeedbackKind = 'success' | 'error' | 'warning' | 'info'

export function showPreferenceFeedback(text: string, kind: FeedbackKind = 'info', options?: { duration: number }) {
  if (!text.trim()) return
  message.open({
    ...options,
    type: kind,
    content: () => h('span', {
      class: ['preference-feedback-message', { 'preference-feedback-message--multiline': text.includes('\n') }],
      role: kind === 'error' ? 'alert' : 'status',
      'aria-atomic': true,
    }, text),
  })
}
