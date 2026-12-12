<script setup lang="ts">
import { GithubFilled } from '@ant-design/icons-vue'
import { Button as AButton, Modal as AModal } from 'ant-design-vue'
import { computed, onBeforeUnmount, ref, shallowRef, watch } from 'vue'

import type { JsonObject } from '../../../bridge'
import { send } from '../../../bridge'
import PreferenceSections from '../../../components/preference-sections/index.vue'
import PreferenceAboutOverview from '../../../components/PreferenceAboutOverview.vue'
import ProListItem from '../../../components/pro-list-item/index.vue'
import ProList from '../../../components/pro-list/index.vue'
import { messages } from '../../../locale'
import { productName } from '../../../productName'
import appIcon from '../../../../../icon.png'
import minisignLicense from '../../../../../src/content/minisign/LICENSE.minisign-verify?raw'
import thirdPartyLicenses from './third-party-licenses.txt?raw'
import { showPreferenceFeedback } from '@/components/preference-feedback'
import NotionIcon from './NotionIcon.vue'

type OfficialLink = 'project' | 'releases' | 'notionIntroduction' | 'notionReleaseNotes' | 'developer'
type Destination = OfficialLink | 'logs'
type AboutDialog = 'licenses' | 'data' | 'icons'

const props = defineProps<{
  build?: JsonObject
  operation?: JsonObject
  locale: keyof typeof messages
  disabled: boolean
  canOpenLogs: boolean
}>()
const emit = defineEmits<{ modal: [open: boolean] }>()
const t = computed(() => messages[props.locale])
const developerEmail = 'dmeloper@gmail.com'
const buildVersion = computed(() => typeof props.build?.id === 'string' && props.build.id
  ? `v${props.build.id}` : t.value.buildUnavailable)
const channel = computed(() => {
  switch (props.build?.channel) {
    case 'official': return t.value.aboutChannelOfficial
    case 'test': return t.value.aboutChannelTest
    case 'studio': return t.value.aboutChannelStudio
    case 'development': return t.value.aboutChannelDevelopment
    default: return t.value.buildUnavailable
  }
})
const resourceGroups = computed(() => [
  { id: 'introduction', title: t.value.aboutIntroduction, github: 'project', notion: 'notionIntroduction' },
  { id: 'release-notes', title: t.value.aboutReleaseNotes, github: 'releases', notion: 'notionReleaseNotes' },
] as const)
const pending = shallowRef<{ id: string, destination: Destination }>()
const copying = ref<'email' | 'info'>()
const dialog = ref<AboutDialog>()
const busy = computed(() => props.disabled || !!pending.value || !!copying.value)
let disposed = false

function open(destination: Destination) {
  if (busy.value || (destination === 'logs' && !props.canOpenLogs)) return
  const id = send(destination === 'logs' ? { action: 'settings.openLogFolder' } : { action: 'settings.openOfficialLink', target: destination })
  pending.value = { id, destination }
}

async function copy(kind: 'email' | 'info') {
  if (busy.value) return
  copying.value = kind
  try {
    const appInfo = {
      name: productName, version: props.build?.id, channel: props.build?.channel,
      builtAt: props.build?.builtAt, locale: props.locale,
    }
    await navigator.clipboard.writeText(kind === 'email' ? developerEmail : JSON.stringify(appInfo, null, 2))
    if (!disposed) showPreferenceFeedback(t.value.aboutCopied, 'success')
  } catch {
    if (!disposed) showPreferenceFeedback(t.value.aboutCopyFailed, 'error')
  } finally {
    if (!disposed) copying.value = undefined
  }
}

watch(() => props.operation, (operation) => {
  if (!pending.value || operation?.requestId !== pending.value.id || operation.terminal !== true) return
  if (operation.status !== 'completed') {
    const reason = String(operation.message || (pending.value.destination === 'logs' ? t.value.aboutLogFailed : t.value.aboutLinkFailed))
    const code = typeof operation.errorCode === 'string' && operation.errorCode ? `[${operation.errorCode}]` : ''
    showPreferenceFeedback(code && !reason.includes(code) ? `${reason} ${code}` : reason, 'error')
  }
  pending.value = undefined
})
watch(() => !!dialog.value, open => emit('modal', open))
onBeforeUnmount(() => {
  disposed = true
  emit('modal', false)
})
</script>

<template>
  <section aria-labelledby="about-title">
    <PreferenceSections>
      <PreferenceAboutOverview :title="productName" heading-id="about-title" :icon="appIcon" :resources="resourceGroups">
        <template #developer>
          <AButton class="preference-about-developer" :disabled="busy" :title="t.aboutAuthor" type="text" @click="open('developer')">
            {{ t.aboutDeveloperName }}
            <span aria-hidden="true" class="ui-icon i-lucide:arrow-up-right size-3" />
          </AButton>
        </template>
        <template #version>
          <slot name="updates">
            <bdi :title="channel">{{ buildVersion }}</bdi>
          </slot>
        </template>
        <template #resource-actions="{ group }">
          <AButton class="preference-about-brand-action" :aria-label="t.aboutNotion" :title="t.aboutNotion"
            :disabled="busy" type="text" @click="open(group.notion)">
            <NotionIcon />
          </AButton>
          <AButton class="preference-about-brand-action" :aria-label="t.aboutGitHub" :title="t.aboutGitHub"
            :disabled="busy" type="text" @click="open(group.github)">
            <GithubFilled aria-hidden="true" class="preference-about-brand-glyph" />
          </AButton>
        </template>
        <template #policies>
          <AButton class="preference-about-policy-action" :disabled="busy" :title="t.aboutLicensesText" type="text" @click="dialog = 'licenses'">
            {{ t.aboutLicenses }}
          </AButton>
          <AButton class="preference-about-policy-action" :disabled="busy" type="text" @click="dialog = 'data'">{{ t.aboutDataNotice }}</AButton>
          <AButton class="preference-about-policy-action" :disabled="busy" type="text" @click="dialog = 'icons'">{{ t.aboutIconCredits }}</AButton>
        </template>
      </PreferenceAboutOverview>

      <ProList :title="t.aboutSupport">
        <div class="about-support-content">
          <div class="preference-panel about-support-grid">
            <ProListItem class="about-support-item" :title="t.aboutEmail" plain>
              <template #description><bdi dir="ltr">{{ developerEmail }}</bdi></template>
              <AButton class="about-support-action" :disabled="busy" :loading="copying === 'email'" type="text"
                :aria-label="`${t.aboutCopy} · ${t.aboutEmail}`" @click="copy('email')">
                <span aria-hidden="true" class="ui-icon i-lucide:copy size-4" />
                {{ t.aboutCopy }}
              </AButton>
            </ProListItem>
            <ProListItem class="about-support-item" :title="t.aboutAppDetails" :description="t.aboutAppDetailsText" plain>
              <AButton class="about-support-action" :disabled="busy" :loading="copying === 'info'" type="text"
                :aria-label="`${t.aboutCopy} · ${t.aboutAppDetails}`" @click="copy('info')">
                <span aria-hidden="true" class="ui-icon i-lucide:copy size-4" />
                {{ t.aboutCopy }}
              </AButton>
            </ProListItem>
            <ProListItem v-if="canOpenLogs" class="about-support-item" :title="t.logFolder" :description="t.logFolderText" plain>
              <AButton class="about-support-action" :disabled="busy" :loading="pending?.destination === 'logs'" type="text" @click="open('logs')">
                <span aria-hidden="true" class="ui-icon i-lucide:folder-open size-4" />
                {{ t.openLogFolder }}
              </AButton>
            </ProListItem>
          </div>
        </div>
      </ProList>
    </PreferenceSections>

    <AModal :open="dialog === 'licenses'" :title="t.aboutLicenses" :footer="null" :width="900" @cancel="dialog = undefined">
      <pre class="legal-notices" dir="ltr" tabindex="0" :aria-label="t.aboutLicenses">{{ thirdPartyLicenses }}
■ minisign-verify

{{ minisignLicense }}</pre>
    </AModal>
    <AModal :open="dialog === 'data'" :title="t.aboutDataNotice" :footer="null" :width="900" @cancel="dialog = undefined">
      <div class="legal-notices" tabindex="0" :aria-label="t.aboutDataNotice">
        <p>{{ t.aboutLocalData }}</p>
        <p>{{ t.aboutExternalAccess }}</p>
      </div>
    </AModal>
    <AModal :open="dialog === 'icons'" :title="t.aboutIconCredits" :footer="null" :width="600" @cancel="dialog = undefined">
      <div class="about-credit-grid">
        <ProListItem class="about-credit-item" title="Solar Icons" :description="t.aboutSolarCredits" plain />
        <ProListItem class="about-credit-item" title="Lucide Icons" :description="t.aboutLucideCredits" plain />
        <ProListItem class="about-credit-item" title="Ant Design Icons" :description="t.aboutAntDesignCredits" plain />
        <ProListItem class="about-credit-item" title="Notion" :description="t.aboutNotionCredits" plain />
      </div>
    </AModal>
  </section>
</template>

<style scoped>
.about-support-content { margin-top: 12px; }
.about-support-grid {
  display: flex;
  min-width: 0;
  flex-direction: column;
  padding: 2px 18px;
  border-radius: 16px;
  --preference-panel-fill: var(--ant-color-fill-quaternary);
}
.about-support-item {
  min-width: 0;
  align-items: center;
  gap: 16px;
  padding: 16px 0;
  border-bottom: 1px solid var(--ant-color-border-secondary);
}
.about-support-item:last-child { border-bottom: 0; }
.about-support-item :deep(> .ant-flex) { min-width: 0; align-items: center; }
.about-support-item :deep(.text-xs) { line-height: 1.65; overflow-wrap: anywhere; word-break: normal; }
.about-support-action {
  display: inline-flex;
  height: auto;
  align-items: center;
  justify-content: center;
  gap: 7px;
  max-width: 42%;
  flex-shrink: 0;
  padding: 7px 10px;
  color: var(--ant-color-text-secondary);
  font-size: 12px;
  white-space: normal;
}
.about-credit-grid { display: flex; flex-direction: column; max-height: 60vh; overflow: auto; }
.about-credit-item { min-width: 0; align-items: flex-start; padding: 10px 4px; }
.about-credit-item :deep(.text-sm) { font-size: 12px; color: var(--ant-color-text-secondary); }
.about-credit-item :deep(.text-xs) { margin-top: 4px; line-height: 1.65; }
.legal-notices { max-height: 60vh; overflow: auto; color: inherit; font: inherit; font-size: 12px; line-height: 1.6; white-space: pre-wrap; overflow-wrap: anywhere; }
</style>
