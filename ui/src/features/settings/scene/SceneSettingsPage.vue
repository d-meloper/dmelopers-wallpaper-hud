<script setup lang="ts">
import { Button as AButton, Dropdown as ADropdown, Menu as AMenu, Switch as ASwitch } from 'ant-design-vue'
import { computed, nextTick, onBeforeUnmount, ref, shallowRef, watch } from 'vue'

import type { VNode } from 'vue'
import type { JsonObject } from '../../../bridge'
import type { messages } from '../../../locale'
import type { AssetDeleteCommand, AssetDialogTarget } from './assetSettings'
import type { SceneAssetRow } from './useSceneOptions'
import OptionTransition from '../../../components/option-transition/index.vue'
import PreferenceOptionGroup from '../../../components/preference-option-group/index.vue'
import ProListItem from '../../../components/pro-list-item/index.vue'
import { showPreferenceFeedback } from '@/components/preference-feedback'
import AssetManagementDialog from './AssetManagementDialog.vue'
import ScenePreviewCard from './ScenePreviewCard.vue'
import builtinAssetPreview from './built-in-asset.png?inline'
import { usePublicThumbnails } from '../publicLibrary/usePublicThumbnails'

const AMenuItem = AMenu.Item

interface SceneOption {
  id: string
  label: string
  kind: string
  value: unknown
  description?: string
  disabled?: boolean
  pending?: boolean
  error?: string
}

interface SceneOptionGroup {
  assetId: string
  instanceId: string
  options: readonly SceneOption[]
}

interface DetailReturn {
  scrollTop: number
  trigger: HTMLElement | null
}
type AssetDetail = DetailReturn & ({ kind: 'explore' } | { kind: 'options', assetId: string, instanceId: string, name: string })

const props = defineProps<{
  locale: string
  labels: (typeof messages)[keyof typeof messages]['assetPageLabels']
  assets: readonly SceneAssetRow[]
  installedAssets: readonly SceneAssetRow[]
  optionGroups: readonly SceneOptionGroup[]
  sceneIdentity?: string
  deletionScope?: string
  submitAssetDelete: (command: AssetDeleteCommand) => Promise<JsonObject>
  scrollContainer?: HTMLElement | null
  active: boolean
  loading?: boolean
  assetsLoading?: boolean
  disabled?: boolean
  saving?: boolean
  error?: string
  retryable?: boolean
}>()

const emit = defineEmits<{
  change: [instanceId: string, controlId: string, value: boolean]
  retry: []
  optionsOpen: [open: boolean]
  modal: [open: boolean]
}>()

const detail = shallowRef<AssetDetail>()
const detailHeading = ref<HTMLElement | null>(null)
const assetsPanel = ref<HTMLElement | null>(null)
const openMenuAsset = ref<string>()
const dialog = shallowRef<AssetDialogTarget>()
let focusAfterDialog: HTMLElement | null = null
let menuFocusObserver: ResizeObserver | undefined

const collator = computed(() => new Intl.Collator(props.locale))
const usedAssetIds = computed(() => new Set(props.assets.map(asset => asset.assetId)))
const sortedAssets = computed(() => [...props.installedAssets].sort((left, right) => {
  const usedFirst = Number(usedAssetIds.value.has(right.assetId)) - Number(usedAssetIds.value.has(left.assetId))
  return usedFirst || collator.value.compare(assetName(left), assetName(right)) || left.assetId.localeCompare(right.assetId)
}))
const publishedPreviews = usePublicThumbnails()
const vPublishedPreview = publishedPreviews?.observe ?? {}
function assetPreviewKey(asset: SceneAssetRow) {
  return publishedPreviews?.packageKey('asset', asset.assetId)
}
function assetPreview(asset: SceneAssetRow) {
  return asset.builtinAppVersion === undefined
    ? publishedPreviews?.image(assetPreviewKey(asset)) || asset.thumbnail : builtinAssetPreview
}

function assetName(asset: SceneAssetRow) {
  return asset.builtinAppVersion === undefined ? asset.name : props.labels.builtinName
}
function menuTriggerId(assetId: string) { return `asset-more-${assetId}` }
function menuId(assetId: string) { return `asset-menu-${assetId}` }
const groupsByInstance = computed(() => new Map(props.optionGroups.map(group => [group.instanceId, group])))
const optionsLocation = computed(() => detail.value?.kind === 'options' ? detail.value : undefined)
const currentAsset = computed(() => props.assets.find(asset => asset.assetId === optionsLocation.value?.assetId))
const detailTitle = computed(() => detail.value?.kind === 'explore' ? props.labels.exploreAssets
  : currentAsset.value ? assetName(currentAsset.value) : optionsLocation.value?.name)
const currentOptions = computed(() => {
  const asset = currentAsset.value
  if (asset && asset.optionTarget?.instanceId === optionsLocation.value?.instanceId) {
    return optionsForAsset(asset)
  }
})

function optionsForAsset(asset: SceneAssetRow) {
  const instanceId = asset.optionTarget?.instanceId
  if (!instanceId) return
  const group = groupsByInstance.value.get(instanceId)
  if (group?.assetId === asset.assetId && group.options.length) return group
}

function assetMenuTrigger(assetId: string) {
  return document.getElementById(menuTriggerId(assetId))
}

function setAssetMenu(assetId: string, open: boolean) {
  if (open && props.active && !props.disabled && !dialog.value) openMenuAsset.value = assetId
  else if (openMenuAsset.value === assetId) openMenuAsset.value = undefined
}

function closeAssetMenu(restoreFocus = false) {
  const assetId = openMenuAsset.value
  openMenuAsset.value = undefined
  if (assetId && restoreFocus) assetMenuTrigger(assetId)?.focus({ preventScroll: true })
}

function stopMenuFocus() {
  menuFocusObserver?.disconnect()
  menuFocusObserver = undefined
}

function focusAssetMenuItem(vnode: VNode, assetId: string) {
  const item = (vnode.el as HTMLElement | null)?.closest<HTMLElement>('[role="menuitem"]')
  if (!item || openMenuAsset.value !== assetId) return
  stopMenuFocus()
  // Ant mounts the menu before showing the popup. Wait for its item to take up space before moving focus.
  const observer = new ResizeObserver(() => {
    if (menuFocusObserver !== observer || item.getClientRects().length === 0) return
    item.focus({ preventScroll: true })
    stopMenuFocus()
  })
  menuFocusObserver = observer
  observer.observe(item)
}

function optionsAsset(asset: SceneAssetRow) {
  if (asset.builtinAppVersion !== undefined) return
  const used = props.assets.find(row => row.assetId === asset.assetId)
  if (used && optionsForAsset(used)) return used
}

function chooseAssetAction(action: 'options' | 'info' | 'delete', asset: SceneAssetRow) {
  if (!props.active || props.disabled || dialog.value || openMenuAsset.value !== asset.assetId) return
  if (action === 'options') {
    const used = optionsAsset(asset)
    if (!used) return
    closeAssetMenu()
    void openAssetOptions(used)
    return
  }
  if (action === 'delete' && (asset.builtinAppVersion !== undefined || !props.deletionScope)) return
  focusAfterDialog = assetMenuTrigger(asset.assetId)
  closeAssetMenu()
  dialog.value = { action, asset }
  emit('modal', true)
}

function closeDialog(deleted = false) {
  if (!dialog.value) return
  dialog.value = undefined
  if (deleted) showPreferenceFeedback(props.labels.deleteSucceeded, 'success')
  emit('modal', false)
}

function focusList(trigger?: HTMLElement | null) {
  const focusTarget = trigger?.isConnected && !trigger.matches(':disabled') ? trigger : assetsPanel.value
  focusTarget?.focus({ preventScroll: true })
}

function restoreDialogFocus() {
  if (dialog.value) return
  if (props.active) focusList(focusAfterDialog)
  focusAfterDialog = null
}

function assetMenuKeydown(event: KeyboardEvent, asset: SceneAssetRow) {
  if (openMenuAsset.value !== asset.assetId) return
  if (event.key === 'Tab') {
    closeAssetMenu(true)
  } else if (event.key === 'Escape') {
    event.preventDefault()
    closeAssetMenu(true)
  } else {
    const menu = document.getElementById(menuId(asset.assetId))
    if (!menu || !menu.contains(event.target as Node)) return
    const items = [...menu.querySelectorAll<HTMLElement>('[role="menuitem"]:not([aria-disabled="true"])')]
    const index = items.indexOf(document.activeElement as HTMLElement)
    const target = event.key === 'Home' ? items[0] : event.key === 'End' ? items.at(-1)
      : event.key === 'ArrowDown' ? items[(index + 1) % items.length]
        : event.key === 'ArrowUp' ? items[(index + items.length - 1) % items.length] : undefined
    if (target) {
      event.preventDefault()
      target.focus({ preventScroll: true })
    } else if (event.key === ' ' && index >= 0) {
      event.preventDefault()
      items[index]?.click()
    }
  }
}

function openExplore(event: MouseEvent) {
  if (!props.active || props.disabled || dialog.value) return
  closeAssetMenu()
  void openDetail({ kind: 'explore', scrollTop: props.scrollContainer?.scrollTop ?? 0,
    trigger: event.currentTarget as HTMLElement | null })
}

function openAssetOptions(asset: SceneAssetRow) {
  const group = optionsForAsset(asset)
  if (!props.active || props.disabled || !group) return
  return openDetail({
    kind: 'options',
    assetId: asset.assetId,
    instanceId: group.instanceId,
    name: assetName(asset),
    scrollTop: props.scrollContainer?.scrollTop ?? 0,
    trigger: assetMenuTrigger(asset.assetId),
  })
}

async function openDetail(location: AssetDetail) {
  emit('optionsOpen', true)
  detail.value = location
  await nextTick()
  if (detail.value !== location || !props.active) return
  props.scrollContainer?.scrollTo({ top: 0 })
  detailHeading.value?.focus({ preventScroll: true })
}

async function backToAssets() {
  const previous = detail.value
  if (!previous) return
  detail.value = undefined
  await nextTick()
  if (!props.active || detail.value) return
  props.scrollContainer?.scrollTo({ top: previous.scrollTop })
  emit('optionsOpen', false)
  focusList(previous.trigger)
}

watch(() => props.active, (active) => {
  if (!active) {
    detail.value = undefined
    emit('optionsOpen', false)
    closeDialog()
  }
})
watch(openMenuAsset, stopMenuFocus, { flush: 'sync' })
watch([() => props.active, () => props.disabled, () => props.assetsLoading, () => props.sceneIdentity], () => closeAssetMenu())
watch(() => props.installedAssets, (assets) => {
  if (openMenuAsset.value && !assets.some(asset => asset.assetId === openMenuAsset.value)) closeAssetMenu()
})
watch(() => props.sceneIdentity, () => { if (optionsLocation.value) void backToAssets() })
onBeforeUnmount(stopMenuFocus)
watch([currentOptions, () => props.loading, () => props.assetsLoading], ([options, loading, assetsLoading]) => {
  if (!loading && !assetsLoading && !options && optionsLocation.value) void backToAssets()
})

function changeOption(group: SceneOptionGroup, option: SceneOption, value: boolean) {
  if (!props.disabled && currentOptions.value?.instanceId === group.instanceId &&
      group.options.includes(option) && !option.disabled && !option.pending && value !== option.value) {
    emit('change', group.instanceId, option.id, value)
  }
}
</script>

<template>
  <section :aria-labelledby="detail ? 'asset-detail-title' : 'assets-title'" :aria-busy="loading">
    <section v-show="!detail" ref="assetsPanel" aria-labelledby="assets-title" tabindex="-1">
      <header class="settings-list-header">
        <h1 id="assets-title" class="preference-page-title">{{ labels.title }}</h1>
        <AButton :disabled="disabled || !!dialog" @click="openExplore">
          <span class="asset-explore-action">
            <span aria-hidden="true" class="ui-icon i-lucide:search" />
            <span>{{ labels.exploreAssets }}</span>
          </span>
        </AButton>
      </header>
      <ul v-if="sortedAssets.length" class="preview-card-grid" :aria-label="labels.installedAssets">
        <ScenePreviewCard v-for="asset in sortedAssets" :key="asset.assetId" v-published-preview="assetPreviewKey(asset)" :name="assetName(asset)"
          :preview-source="assetPreview(asset)"
          :status="usedAssetIds.has(asset.assetId) ? labels.currentlyInUse : undefined">
          <template #actions>
            <ADropdown :trigger="['click']" :open="openMenuAsset === asset.assetId"
              @update:open="value => setAssetMenu(asset.assetId, value)">
              <AButton :id="menuTriggerId(asset.assetId)" class="preference-icon-action" size="small" type="text"
                aria-haspopup="menu" :aria-expanded="openMenuAsset === asset.assetId"
                :aria-controls="openMenuAsset === asset.assetId ? menuId(asset.assetId) : undefined"
                :aria-label="`${labels.more} · ${assetName(asset)}`" :title="labels.more" :disabled="disabled || !!dialog"
                @keydown.down.prevent="setAssetMenu(asset.assetId, true)"
                @keydown.up.prevent="setAssetMenu(asset.assetId, true)"
                @keydown.esc="assetMenuKeydown($event, asset)"
                @keydown.tab="assetMenuKeydown($event, asset)">
                <template #icon><span aria-hidden="true" class="ui-icon i-lucide:ellipsis" /></template>
              </AButton>
              <template #overlay>
                <AMenu :id="menuId(asset.assetId)" class="scene-asset-menu" @keydown="assetMenuKeydown($event, asset)">
                  <AMenuItem v-if="asset.builtinAppVersion === undefined" key="settings"
                    :disabled="disabled || !optionsAsset(asset)" @click="chooseAssetAction('options', asset)">
                    <span v-if="openMenuAsset === asset.assetId && optionsAsset(asset)"
                      @vue:mounted="(vnode: VNode) => focusAssetMenuItem(vnode, asset.assetId)">{{ labels.assetOptions }}</span>
                    <template v-else>{{ labels.assetOptions }}</template>
                  </AMenuItem>
                  <AMenuItem key="info" :disabled="disabled" @click="chooseAssetAction('info', asset)">
                    <span v-if="openMenuAsset === asset.assetId && !optionsAsset(asset)"
                      @vue:mounted="(vnode: VNode) => focusAssetMenuItem(vnode, asset.assetId)">{{ labels.assetInfo }}</span>
                    <template v-else>{{ labels.assetInfo }}</template>
                  </AMenuItem>
                  <AMenuItem v-if="asset.builtinAppVersion === undefined" key="delete" :disabled="disabled || !deletionScope"
                    danger @click="chooseAssetAction('delete', asset)">{{ labels.deleteAsset }}</AMenuItem>
                </AMenu>
              </template>
            </ADropdown>
          </template>
        </ScenePreviewCard>
      </ul>
      <p v-else-if="!loading" class="m-0 text-sm text-color-3">{{ labels.noInstalledAssets }}</p>
    </section>

    <section v-show="detail" aria-labelledby="asset-detail-title" class="library-explore-page">
      <AButton type="text" class="self-start" @click="backToAssets">
        <template #icon><span aria-hidden="true" class="library-explore-back-icon ui-icon i-lucide:arrow-left" /></template>
        {{ labels.backToAssets }}
      </AButton>
      <h2 id="asset-detail-title" ref="detailHeading" tabindex="-1" class="preference-section-title m-0">
        {{ detailTitle }}
      </h2>
      <div v-show="detail?.kind === 'explore'">
        <slot name="explore" :active="active && detail?.kind === 'explore'" />
      </div>
      <PreferenceOptionGroup v-if="currentOptions">
        <ProListItem v-for="option in currentOptions.options" :key="option.id" :title="option.label" plain>
          <template v-if="option.description || option.error" #description>
            <p v-if="option.description" class="m-0">{{ option.description }}</p>
            <p v-if="option.error" class="scene-error m-0" role="alert">{{ option.error }}</p>
          </template>
          <ASwitch
            v-if="option.kind === 'boolean' && typeof option.value === 'boolean'"
            :aria-label="option.label"
            :aria-busy="option.pending"
            :aria-invalid="!!option.error"
            :checked="option.value"
            :disabled="disabled || option.disabled || option.pending"
            :loading="option.pending"
            @update:checked="value => currentOptions && changeOption(currentOptions, option, Boolean(value))"
          />
          <span v-else class="text-xs text-color-3">{{ labels.unsupportedOption }}</span>
        </ProListItem>
      </PreferenceOptionGroup>
      <p v-else-if="optionsLocation" class="m-0 text-sm text-color-3" role="status">{{ labels.optionsLoading }}</p>
    </section>
    <OptionTransition v-if="detail?.kind !== 'explore'" axis="opacity">
      <div v-if="error" class="preference-status-line mt-3 text-xs">
        <span class="scene-error" role="alert">{{ error }}</span>
        <AButton v-if="retryable" :disabled="disabled || saving" @click="emit('retry')">{{ labels.retry }}</AButton>
      </div>
    </OptionTransition>
    <AssetManagementDialog :target="dialog" :name="dialog ? assetName(dialog.asset) : ''" :labels="labels"
      :scope="deletionScope" :blocked="disabled" :submit="submitAssetDelete" @close="closeDialog" @after-close="restoreDialogFocus" />
  </section>
</template>

<style scoped>
.asset-explore-action {
  display: inline-flex;
  align-items: center;
  gap: var(--preference-action-gap, 8px);
}
.scene-asset-menu :deep([role="menuitem"]:focus-visible) {
  outline: 2px solid var(--preference-focus-color);
  outline-offset: -2px;
}

.scene-error {
  color: var(--ant-color-error);
}
</style>
