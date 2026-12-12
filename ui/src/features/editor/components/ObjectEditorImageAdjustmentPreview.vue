<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, shallowRef } from 'vue'
import type { GalleryThumbnail } from '../../assets/gallery/galleryThumbnailCache'

type Size = { width: number, height: number }
const props = defineProps<{
  thumbnail: Promise<GalleryThumbnail | undefined>, korean: boolean,
  accessibleLabel?: string,
  frame?: Size & { rotation: number },
  offsetX: number, offsetY: number, scale: number,
}>()
const tr = (ko: string, en: string) => props.korean ? ko : en
const previewFillRatio = 0.7
const stage = ref<HTMLElement>()
const viewport = shallowRef<Size>()
const asset = shallowRef<GalleryThumbnail>()
const failed = ref(false)
const layout = computed(() => {
  const frame = props.frame ?? asset.value?.size
  const box = viewport.value
  if (!frame || !box) return
  const rotation = props.frame?.rotation ?? 0
  const roomX = Math.max(1, box.width - 20)
  const roomY = Math.max(1, box.height - 20)
  // Fit the unadjusted bounds once. Adjustments can extend past the stage.
  const radians = rotation * Math.PI / 180
  const cosine = Math.abs(Math.cos(radians))
  const sine = Math.abs(Math.sin(radians))
  const factor = previewFillRatio * Math.min(roomX / (frame.width * cosine + frame.height * sine),
    roomY / (frame.width * sine + frame.height * cosine))
  return { factor, rotation: `rotate(${rotation}deg)`,
    style: { width: `${frame.width * factor}px`, height: `${frame.height * factor}px` } }
})
const adjustedStyle = computed(() => {
  if (!layout.value) return
  const { factor, style } = layout.value
  // Scene offsets are applied independently of image scale and positive Y is up.
  return { ...style, transform: `translate(${props.offsetX * factor}px, ${-props.offsetY * factor}px) scale(${props.scale})` }
})

let observer: ResizeObserver | undefined
let disposed = false
function originalLoaded(event: Event) {
  // Allow current frontend previews to run against older Studio builds in HMR.
  if (!asset.value || asset.value.size) return
  const { naturalWidth, naturalHeight } = event.currentTarget as HTMLImageElement
  if (naturalWidth > 0 && naturalHeight > 0)
    asset.value = { ...asset.value, size: { width: naturalWidth, height: naturalHeight } }
}
function imageFailed() {
  asset.value = undefined
  failed.value = true
}
onMounted(() => {
  if (!stage.value) return
  observer = new ResizeObserver(([entry]) => {
    if (!entry) return
    viewport.value = { width: entry.contentRect.width, height: entry.contentRect.height }
  })
  observer.observe(stage.value)
  void props.thumbnail.then(image => {
    if (disposed) return
    asset.value = image
    failed.value = !image
  })
})
onBeforeUnmount(() => {
  disposed = true
  observer?.disconnect()
})
</script>

<template>
  <figure class="adjustment-preview">
    <div ref="stage" class="adjustment-preview-stage" :aria-busy="!asset && !failed">
      <p v-if="!asset" class="adjustment-preview-status" role="status">
        {{ failed ? tr('미리보기를 불러올 수 없습니다.', 'Preview is unavailable.') : tr('미리보기를 불러오는 중…', 'Loading preview…') }}
      </p>
      <div v-else class="adjustment-preview-layers" :style="{ transform: layout?.rotation }" role="img"
        :aria-label="accessibleLabel ?? tr('반투명한 원본과 원본 영역의 테두리, 그 위에 겹친 조정 결과',
        'Adjusted image overlaid on the translucent original with its bounds outlined')">
        <img v-show="layout" class="adjustment-preview-image adjustment-preview-original" :src="asset.source"
          :style="layout?.style" alt="" aria-hidden="true" draggable="false" @load="originalLoaded" @error="imageFailed" />
        <img v-show="layout && scale > 0" class="adjustment-preview-image" :src="asset.source" :style="adjustedStyle"
          alt="" aria-hidden="true" draggable="false" />
        <span v-if="layout" class="adjustment-preview-original-bounds" :style="layout.style" aria-hidden="true" />
      </div>
    </div>
    <div v-if="asset" class="adjustment-preview-legend">
      <span class="adjustment-preview-legend-original">{{ tr('원본', 'Original') }}</span>
      <span>{{ tr('조정 결과', 'Adjusted') }}</span>
    </div>
  </figure>
</template>

<style scoped>
.adjustment-preview { display:grid; gap:6px; margin:0 0 16px; }
.adjustment-preview-stage { position:relative; display:grid; place-items:center; height:174px; overflow:hidden;
  border:1px solid var(--ant-color-border-secondary); border-radius:6px; background-color:var(--ant-color-bg-container);
  background-image:conic-gradient(var(--ant-color-fill-quaternary) 25%, transparent 0 50%,
    var(--ant-color-fill-quaternary) 0 75%, transparent 0); background-size:16px 16px; }
.adjustment-preview-status { margin:0; padding:8px; text-align:center; color:var(--ant-color-text-secondary); font-size:12px; }
.adjustment-preview-layers { position:absolute; inset:0; }
.adjustment-preview-image, .adjustment-preview-original-bounds { position:absolute; inset:50% auto auto 50%; translate:-50% -50%;
  max-width:none; pointer-events:none; }
.adjustment-preview-original { opacity:.3; }
.adjustment-preview-original-bounds { z-index:1; outline:1px dashed var(--ant-color-primary); outline-offset:-1px;
  box-shadow:0 0 0 1px var(--ant-color-bg-container); }
.adjustment-preview-legend { display:flex; flex-wrap:wrap; justify-content:flex-end; gap:6px 12px;
  color:var(--ant-color-text-secondary); font-size:11px; }
.adjustment-preview-legend > span { display:inline-flex; align-items:center; gap:5px; }
.adjustment-preview-legend > span::before { content:''; flex:none; width:7px; height:7px; border-radius:50%;
  background:var(--ant-color-text-secondary); }
.adjustment-preview-legend > .adjustment-preview-legend-original::before { opacity:.3; }
</style>
