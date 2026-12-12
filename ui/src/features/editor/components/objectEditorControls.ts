import { inject } from 'vue'
import type { InjectionKey, Ref } from 'vue'
import type { JsonObject } from '../../../bridge'
import type { InputCommitResult } from '../../../composables/useInputDraft'
import type { EditorTarget, ImageAdjustmentField, SizeModeField } from './objectEditorLayout'
import type { EditorGesturePhase } from './objectEditorGesture'
import type { GalleryThumbnail } from '../../assets/gallery/galleryThumbnailCache'
import type { SectionClipboardControls } from './objectEditorSectionClipboard'

type ReadRef<T> = Readonly<Ref<T>>
export type GroupCountGesture = EditorGesturePhase
export type CanvasTransformPreview = { value: number | { width: number, height: number } | null, mixed: boolean }

export interface ObjectEditorControls {
  clientId: string
  korean: ReadRef<boolean>
  translate: (ko: string, en: string) => string
  disabled: ReadRef<boolean>
  structuralEditUnavailable: ReadRef<boolean>
  transitioning: ReadRef<boolean>
  selectionPending: ReadRef<boolean>
  historyPending: ReadRef<boolean>
  sectionClipboard: SectionClipboardControls
  sizeModeRow: (field: SizeModeField, target?: EditorTarget) => JsonObject | undefined
  owner: (row: JsonObject) => string
  rowValue: (row: JsonObject) => unknown
  mixed: (row: JsonObject) => boolean
  transformPreview: (row: JsonObject) => CanvasTransformPreview | undefined
  canvasBaseGeneration: () => string
  rememberDraft: (field: string, handle: unknown, registration: object) => void
  submit: (row: JsonObject, value: unknown, interaction?: string, groupCountGesture?: GroupCountGesture,
    canvasBase?: string, placementInProgress?: boolean) => Promise<InputCommitResult>
  settlePlacement?: (interaction: string, canceled?: boolean) => void
  submitSizePercent: (row: JsonObject, value: number, interaction: string, finished: boolean, canceled?: boolean,
    canvasBase?: string) => Promise<InputCommitResult>
  submitRotation: (row: JsonObject, value: number, interaction: string, phase: EditorGesturePhase, canvasBase?: string) => Promise<InputCommitResult>
  pickLaunchTarget: (row: JsonObject, type: string, restoreFocus?: () => void) => Promise<InputCommitResult>
  imageRow: (target?: EditorTarget) => JsonObject | undefined
  previewContext: ReadRef<JsonObject>
  previewRequestWindow: { nextAt: number }
  hostVisible: ReadRef<boolean>
  resettingImage: ReadRef<boolean>
  openImage: (row: JsonObject, destination?: 'details') => Promise<void>
  submitImageStyle: (row: JsonObject, value: unknown, interaction?: string, gesture?: EditorGesturePhase) => Promise<InputCommitResult>
  resetSize: (row: JsonObject) => Promise<void>
  resetImageOverride: (row: JsonObject) => Promise<void>
  emptySlot: ReadRef<boolean>
  createInAsset: ReadRef<boolean>
  canCreateItem: ReadRef<boolean>
  createItem: () => void
  componentMenuOpen: Ref<boolean>
  componentOptions: ReadRef<readonly JsonObject[]>
  canAddComponents: ReadRef<boolean>
  componentLabel: (component: JsonObject) => string
  addComponent: (type: string) => Promise<void>
  adjustmentPreview: ReadRef<{ key: string, thumbnail: Promise<GalleryThumbnail | undefined> } | undefined>
  adjustmentFrame: ReadRef<{ width: number, height: number, rotation: number } | undefined>
  adjustmentValue: (field: ImageAdjustmentField) => number | undefined
  adjustmentPreviewValue: (field: ImageAdjustmentField) => number
  updateAdjustmentDraft: (field: ImageAdjustmentField, value: number | undefined) => void
  adjustmentDisabled: ReadRef<boolean>
  submitAdjustment: (field: ImageAdjustmentField, value: number, interaction: string, finished: boolean) => Promise<InputCommitResult>
  canResetAdjustment: ReadRef<boolean>
  resettingAdjustment: ReadRef<boolean>
  resetAdjustment: () => Promise<void>
}

export const objectEditorControls: InjectionKey<ObjectEditorControls> = Symbol('Object editor controls')

export function useObjectEditorControls() {
  const controls = inject(objectEditorControls)
  if (!controls) throw new Error('Object editor controls require an editor window')
  return controls
}
