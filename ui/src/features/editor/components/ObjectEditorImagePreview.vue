<script setup lang="ts">
import { computed } from 'vue'
import ObjectEditorAction from './ObjectEditorAction.vue'
import ObjectEditorPreview from './ObjectEditorPreview.vue'
import { useObjectEditorControls } from './objectEditorControls'
import type { EditorTarget, ImagePreviewItem } from './objectEditorLayout'

const props = withDefaults(defineProps<{ target?: EditorTarget, label?: string, detailsAction?: ImagePreviewItem['detailsAction'],
  expanded?: boolean, readOnly?: boolean, effects?: boolean }>(), { expanded: true })
const {
  translate: tr, disabled, transitioning, selectionPending, structuralEditUnavailable,
  imageRow: findImageRow, previewContext, previewRequestWindow, hostVisible, mixed, resettingImage, openImage,
} = useObjectEditorControls()
const row = computed(() => findImageRow(props.target))
const context = computed(() => props.target ? { ...previewContext.value, target: props.target } : previewContext.value)
const composed = computed(() => props.effects === true && !!row.value?.imageStyleToken && !!window.chrome?.webview)
</script>

<template>
  <div v-if="row" class="object-editor-image-preview">
    <ObjectEditorPreview :data-image-preview="readOnly ? undefined : target ?? ''" :context="context" :read-only="readOnly"
      :source="composed ? undefined : row.preview" :token="composed ? row.imageStyleToken : row.previewToken"
      :composed="composed" :request-window="previewRequestWindow"
      :animated="row.previewAnimated" :mixed="mixed(row)"
      :active="hostVisible && expanded && !disabled && !transitioning && !selectionPending"
      :disabled="structuralEditUnavailable || row.disabled || resettingImage"
      :action-label="label ?? (readOnly ? tr('현재 이미지 미리보기', 'Current image preview') : tr('미리보기에서 이미지 변경', 'Change image from preview'))"
      :hover-label="label ?? tr('이미지를 변경하려면 이 곳을 클릭하세요.', 'Click here to change the image.')"
      :mixed-label="tr('서로 다른 이미지', 'Different images')"
      :loading-label="tr('미리보기를 불러오는 중…', 'Loading preview…')"
      :unavailable-label="tr('미리보기를 불러올 수 없습니다.', 'Preview is unavailable.')"
      :empty-label="tr('이미지 미리보기 없음', 'No image preview')" @activate="openImage(row)">
      <template v-if="readOnly && $slots.details" #details><slot name="details" /></template>
    </ObjectEditorPreview>
    <div v-if="!readOnly && detailsAction" class="object-editor-image-preview-actions">
      <ObjectEditorAction class="object-editor-image-details-action" :action="detailsAction.action" :label="detailsAction.label" :target="target" />
    </div>
  </div>
</template>

<style scoped>
.object-editor-image-preview { display:grid; gap:9.6px; min-width:0; }
.object-editor-image-preview-actions { display:grid; grid-template-columns:minmax(0,1fr) minmax(0,1fr);
  gap:var(--object-editor-action-column-gap, 14px); }
.object-editor-image-preview-actions > .object-editor-image-details-action { grid-column:2; }
</style>
