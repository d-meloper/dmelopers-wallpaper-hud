<script setup lang="ts">
import { computed } from 'vue'
import { Button as AButton, Dropdown as ADropdown, Menu as AMenu } from 'ant-design-vue'
import PreferenceTooltip from '../../../components/preference-tooltip/index.vue'
import ObjectEditorImageAdjustmentPreview from './ObjectEditorImageAdjustmentPreview.vue'
import { useObjectEditorControls } from './objectEditorControls'
import { sizeRatioField, sizeResetLabel } from './objectEditorLayout'
import type { EditorAction, EditorTarget } from './objectEditorLayout'

const props = defineProps<{ action: EditorAction, label?: string, iconClass?: string, expanded?: boolean, target?: EditorTarget }>()
const AMenuItem = AMenu.Item
const {
  korean, translate: tr, historyPending, structuralEditUnavailable,
  imageRow: findImageRow, sizeModeRow, resettingImage, openImage, resetSize, resetImageOverride,
  emptySlot, createInAsset, canCreateItem, createItem, componentMenuOpen, componentOptions, canAddComponents, componentLabel,
  addComponent, adjustmentPreview, adjustmentFrame, adjustmentPreviewValue, canResetAdjustment, resettingAdjustment, resetAdjustment,
} = useObjectEditorControls()
const imageRow = computed(() => findImageRow(props.target))
const sizeRow = computed(() => sizeModeRow(sizeRatioField, props.target))
const resetSizeTitle = computed(() => props.label ?? tr(...sizeResetLabel))
</script>

<template>
  <PreferenceTooltip v-if="action === 'image.resetSize'" :title="resetSizeTitle">
    <AButton class="object-editor-image-action object-editor-image-action--icon" :aria-label="resetSizeTitle"
      :disabled="structuralEditUnavailable || historyPending || resettingImage || !sizeRow"
      @click="sizeRow && resetSize(sizeRow)">
      <template #icon>
        <span class="i-solar:refresh-linear object-editor-image-action-icon" aria-hidden="true" />
      </template>
    </AButton>
  </PreferenceTooltip>
  <AButton v-else-if="action === 'image.openAdjustment' && imageRow" block class="object-editor-image-action object-editor-image-action--wrap"
    :data-image-details-shortcut="target ?? ''"
    :disabled="structuralEditUnavailable || resettingImage || historyPending || !imageRow.imageStyleToken"
    @click="openImage(imageRow, 'details')">
    <span class="object-editor-image-action-label">
      <span :class="iconClass ?? 'i-solar:tuning-bold'" class="object-editor-image-action-icon" aria-hidden="true" />
      <span>{{ label ?? tr('이미지 상세 설정', 'Image details') }}</span>
    </span>
  </AButton>
  <AButton v-else-if="action === 'image.resetOverride' && imageRow" block
    :disabled="structuralEditUnavailable || resettingImage || historyPending || imageRow.canResetResourceOverride !== true"
    @click="resetImageOverride(imageRow)">
    {{ label ?? tr('기본 이미지로 복원', 'Restore default image') }}
  </AButton>
  <p v-else-if="action === 'slot.empty' && emptySlot" class="object-editor-slot-message"
    :class="{ 'object-editor-slot-message--centered': target === 'item' }">
    {{ label ?? (createInAsset
      ? tr('새 실행 객체는 원본 에셋 작업에서 추가하세요.', 'Add a launch object in its source asset workspace.')
      : tr('빈 슬롯입니다.', 'This slot is empty.')) }}
  </p>
  <AButton v-else-if="action === 'slot.createItem' && emptySlot && canCreateItem" type="primary"
    :class="{ 'object-editor-slot-create--centered': target === 'item' }"
    :disabled="structuralEditUnavailable" @click="createItem">
    {{ label ?? tr('실행 객체 추가', 'Add launch object') }}
  </AButton>
  <ADropdown v-else-if="action === 'component.add' && componentOptions.length" v-model:open="componentMenuOpen"
    :trigger="['click']" placement="top" overlay-class-name="object-editor-component-menu" :disabled="structuralEditUnavailable">
    <AButton block :disabled="structuralEditUnavailable" aria-haspopup="menu" :aria-expanded="componentMenuOpen"
      :title="canAddComponents ? undefined : tr('에셋 편집에서 컴포넌트를 추가할 수 있습니다.', 'Add components in asset editing.')">
      {{ label ?? tr('+ 컴포넌트 추가', '+ Add component') }}
    </AButton>
    <template #overlay>
      <AMenu @click="({ key }) => addComponent(String(key))">
        <AMenuItem v-for="component in componentOptions" :key="component.key" :disabled="component.disabled">
          {{ componentLabel(component) }}
        </AMenuItem>
      </AMenu>
    </template>
  </ADropdown>
  <ObjectEditorImageAdjustmentPreview v-else-if="action === 'image.adjustment.preview' && adjustmentPreview"
    :key="adjustmentPreview.key" :thumbnail="adjustmentPreview.thumbnail" :frame="adjustmentFrame" :korean="korean"
    :offset-x="adjustmentPreviewValue('image.offsetX')" :offset-y="adjustmentPreviewValue('image.offsetY')"
    :scale="adjustmentPreviewValue('image.scale')" :accessible-label="label" />
  <AButton v-else-if="action === 'image.adjustment.reset' && adjustmentPreview" block class="object-editor-image-offset-reset"
    :disabled="!canResetAdjustment" :loading="resettingAdjustment" @click="resetAdjustment">
    {{ label ?? tr('기본값으로 초기화', 'Reset to defaults') }}
  </AButton>
</template>

<style scoped>
.object-editor-image-action { display:flex; align-items:center; justify-content:center; block-size:var(--object-editor-image-action-height, 32px); }
.object-editor-image-action--icon {
  --reset-button-size:var(--object-editor-transform-input-height, var(--object-editor-image-action-height, 32px));
  inline-size:var(--reset-button-size); block-size:var(--reset-button-size); padding:0;
}
.object-editor-image-action--wrap { block-size:auto; min-block-size:var(--object-editor-image-action-height, 32px); white-space:normal; }
.object-editor-image-action-label { display:flex; align-items:center; justify-content:center; gap:8px; line-height:1.25; }
.object-editor-image-action-icon { display:block; width:16px; height:16px; flex:none; }
.object-editor-slot-message { margin:0; color:var(--ant-color-text-secondary); font-size:13px; }
.object-editor-slot-message--centered { text-align:center; }
.object-editor-slot-create--centered { align-self:center; justify-self:center; }
.object-editor-image-offset-reset { margin-top:4px; }
:global(.object-editor-component-menu .ant-dropdown-menu) { max-height:min(280px,65vh); overflow-y:auto; }
</style>
