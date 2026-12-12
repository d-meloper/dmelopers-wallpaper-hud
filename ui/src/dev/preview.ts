import type { JsonObject } from '../bridge'
import { animationFps } from '../config/animationFps'
import type { PresetPlanPlacement } from '../features/assets/presets/presetPlan'

// UI authoring fixture only. Transfers simulate results in memory. The release
// UI excludes the fixture; real files are validated by the native host.
function artwork(kind: 'slots' | 'clock' | 'scene') {
  const marks = kind === 'clock'
    ? '<rect x="44" y="38" width="152" height="104" rx="12" fill="#292929"/><text x="120" y="105" text-anchor="middle" font-family="Segoe UI,sans-serif" font-size="36" font-weight="600" fill="#f9fafd">12:48</text>'
    : Array.from({ length: kind === 'slots' ? 6 : 9 }, (_, index) => {
        const x = 43 + (index % 3) * 54
        const y = (kind === 'slots' ? 43 : 19) + Math.floor(index / 3) * 49
        return `<rect x="${x}" y="${y}" width="45" height="40" rx="7" fill="${index % 3 === 1 ? '#3aa76d' : '#292929'}"/><rect x="${x + 12}" y="${y + 10}" width="21" height="20" rx="3" fill="#f9fafd" opacity=".8"/>`
      }).join('')
  return `data:image/svg+xml,${encodeURIComponent(`<svg xmlns="http://www.w3.org/2000/svg" width="240" height="180" viewBox="0 0 240 180"><rect width="240" height="180" fill="#e9ebf1"/>${marks}</svg>`)}`
}
function initialModel(): JsonObject {
  const revision = (thumbnail: string) => ({ revision: 1, devRevision: 'r1.dev.1', hash: 'preview-only', createdAt: '2026-10-18', thumbnail, layouts: [{ id: 'default', name: '기본 배치' }, { id: 'vertical', name: '세로 배치' }] })
  const slots = artwork('slots')
  const clock = artwork('clock')
  const scene = artwork('scene')
  return {
    assets: [
      { id: 'sample-slots', name: 'Block slots', description: '선택·미리보기·레이아웃을 편집하기 위한 개발용 샘플입니다.', favorite: true, latestRevision: 1, thumbnail: slots, revisions: [revision(slots)] },
      { id: 'sample-clock', name: 'Minimal clock', description: 'UI 브라우저 미리보기용 항목입니다.', favorite: false, latestRevision: 1, thumbnail: clock, revisions: [revision(clock)] },
    ],
    presets: [{
      id: 'sample-desktop', name: 'My preset', description: '프리셋 화면의 개발용 미리보기입니다.',
      devRevision: 'r1.dev.40', hash: 'preview-preset', writable: true, updatedAt: '2026-10-18', thumbnail: scene,
      objectLibrary: [
        { id: 'preview-object-clock', name: '책상 시계' },
        { id: 'preview-object-slots', name: '즐겨 쓰는 슬롯' },
      ],
      detailScenes: [
        { id: 'preview-subscene-cabinet', name: '보관 공간', openers: [{ name: '더보기' }] },
        { id: 'preview-subscene-tools', name: '도구', openers: [{ name: '도구 열기' }] },
      ],
      placements: [
        { placementId: 'sample-slot-1', name: 'Hotbar', assetId: 'sample-slots', requiredRevision: 'r1.dev.1', selectedRevision: 'r1.dev.1', status: 'applicable' },
        { placementId: 'sample-clock-1', name: 'Clock', assetId: 'sample-clock', requiredRevision: 'r1.dev.2', selectedRevision: null, status: 'skipped', warningCode: 'PRESET_DEFINITION_UNAVAILABLE' },
      ] satisfies PresetPlanPlacement[],
    }],
    sceneInstances: [
      { instanceId: 'sample-instance', assetId: 'sample-slots', revision: 1, devRevision: 'r1.dev.1', hash: 'preview-only', name: 'Block slots', visible: true, objectIds: [1, 2, 3] },
      { instanceId: 'sample-clock-instance', assetId: 'sample-clock', revision: 1, devRevision: 'r1.dev.1', hash: 'preview-only', name: 'Minimal clock', visible: true, objectIds: [4] },
    ],
    settings: { debugLogging: true, fps: animationFps.defaultValue, language: 'ko-KR', resolvedLanguage: 'ko-KR', appearance: 'system', fullscreenPlayback: 'pause', launchAtStartup: false, startupAvailable: true },
    build: { id: '0.0.1-preview', channel: 'studio' },
    selection: { count: 3, ids: [1, 2, 3], instanceId: 'sample-instance', assetId: 'sample-slots', revision: 1 },
    scene: { sceneId: 'browser-preview', generation: 0, nextObjectId: 5, epoch: 1 },
    objectLibrary: {
      canAdd: true, canManage: true, rows: [
        { id: 'preview-object-clock', name: '책상 시계', kind: 'object', memberCount: 1, hasPreview: true },
        { id: 'preview-object-slots', name: '즐겨 쓰는 슬롯', kind: 'group', memberCount: 6, hasPreview: true },
      ],
    },
    activePreset: null,
    operation: {},
    fieldOperations: [],
    busy: false,
    message: '',
    canSavePreset: true,
    navigation: { page: 'object-library', scroll: {} },
  }
}
export function createPreviewBridge() {
  const model = initialModel()
  const listeners = new Set<(value: JsonObject) => void>()
  const objectLibraryThumbnailListeners = new Set<(value: JsonObject) => void>()
  let nextId = 1
  let upload: { id: string, name: string, size: number, received: number } | undefined
  const installedRequirements = new Set<string>()
  const importedFiles = new Map<string, JsonObject>()
  function snapshot() {
    const view = structuredClone(model)
    if (['object-library', 'detail-scenes', 'assets'].includes(view.navigation.page)) {
      const assets = new Map<string, JsonObject>()
      for (const instance of view.sceneInstances) {
        if (!instance.visible || (assets.get(instance.assetId)?.revision ?? -1) >= instance.revision) continue
        assets.set(instance.assetId, {
          assetId: instance.assetId, name: instance.name, revision: instance.revision, devRevision: instance.devRevision,
        })
      }
      view.sceneAssets = [...assets.values()]
    }
    return view
  }
  function publish() {
    for (const listener of listeners) listener(snapshot())
  }
  function sendObjectLibraryThumbnail(command: JsonObject) {
    const { id, requestId } = command
    const publishThumbnail = (source = '') => {
      for (const listener of objectLibraryThumbnailListeners) listener({ kind: 'objectLibraryThumbnail', id, requestId, source })
    }
    if (!model.objectLibrary.rows.some((item: JsonObject) => item.id === id)) { publishThumbnail(); return }
    const image = new Image()
    image.onload = () => {
      const canvas = document.createElement('canvas')
      canvas.width = 160
      canvas.height = 120
      const context = canvas.getContext('2d')
      if (context) context.drawImage(image, 0, 0, canvas.width, canvas.height)
      publishThumbnail(context ? canvas.toDataURL('image/png') : '')
    }
    image.onerror = () => publishThumbnail()
    image.src = artwork(id === 'preview-object-clock' ? 'clock' : 'slots')
  }
  const findPreset = (id: unknown) => model.presets.find((item: JsonObject) => item.id === id)
  function resolvedPlacements(item: JsonObject): PresetPlanPlacement[] {
    return item.placements.map((placement: PresetPlanPlacement) => installedRequirements.has(placement.assetId)
      ? { ...placement, status: 'applicable', selectedRevision: placement.requiredRevision, warningCode: undefined }
      : placement)
  }
  function planPreset(item: JsonObject) {
    const placements = resolvedPlacements(item)
    const skippedPlacements = placements.filter(entry => entry.status === 'skipped').length
    return [{
      kind: 'preset-plan',
      planToken: `preview-${model.scene.sceneId}-${model.scene.generation}-${item.hash}-${installedRequirements.size}`,
      applicablePlacements: placements.length - skippedPlacements,
      skippedPlacements,
      intentionalEmpty: placements.length === 0,
      requiresConfirmation: placements.length === 0 || skippedPlacements > 0,
    }, ...placements.map(entry => ({ kind: 'preset-placement', ...entry }))]
  }
  function savePreset(item: JsonObject) {
    const english = model.settings.language === 'en-US'
    const placements: PresetPlanPlacement[] = model.sceneInstances.map((instance: JsonObject) => ({
      placementId: instance.instanceId,
      name: instance.name || (english ? 'Untitled' : '이름 없음'),
      assetId: instance.assetId,
      requiredRevision: instance.devRevision || `r1.dev.${instance.revision}`,
      selectedRevision: instance.devRevision || `r1.dev.${instance.revision}`,
      status: 'applicable',
    }))
    const objectLibrary = model.objectLibrary.rows.map(({ id, name }: JsonObject) => ({ id, name }))
    Object.assign(item, { placements, objectLibrary, devRevision: 'r1.dev.40', hash: `preview-preset-${nextId++}`, updatedAt: new Date().toISOString() })
  }
  function applyPreset(item: JsonObject) {
    const placements = resolvedPlacements(item)
    model.sceneInstances = placements.filter(entry => entry.status === 'applicable').map(entry => ({
      instanceId: `preview-instance-${nextId++}`, assetId: entry.assetId, name: entry.name,
      revision: Number(entry.selectedRevision?.split('.').at(-1)), devRevision: entry.selectedRevision,
      visible: true, objectIds: [model.scene.nextObjectId++],
    }))
    model.scene.sceneId = `browser-preview-${nextId++}`
    model.activePreset = { presetId: item.id, presetName: item.name, devRevision: item.devRevision, hash: item.hash }
    model.selection = { count: 0, ids: [] }
  }
  function send(command: JsonObject) {
    const { action, id } = command
    if (action === 'ui.busy' || action === 'ui.close') return
    if (action === 'objectLibrary.thumbnail') { sendObjectLibraryThumbnail(command); return }
    if (action === 'objectLibrary.cancelSave') return
    if (action === 'preset.upload') {
      const diagnostics: JsonObject[] = []
      let valid = true
      if (command.phase === 'begin') {
        valid = !upload && Number.isSafeInteger(command.size) && command.size > 0
        if (valid) upload = { id: command.transferId, name: command.name, size: command.size, received: 0 }
      } else if (upload?.id !== command.transferId || !upload) {
        valid = false
      } else if (command.phase === 'abort') {
        upload = undefined
      } else if (command.phase === 'chunk') {
        const length = atob(command.data).length
        valid = command.offset === upload.received && length > 0 && length <= 128 * 1024
          && length <= upload.size - upload.received
        if (valid) upload.received += length
      } else if (command.phase === 'finish') {
        valid = upload.received === upload.size
        if (valid) {
          const key = JSON.stringify([upload.name, upload.size])
          const previous = importedFiles.get(key)
          const name = upload.name.replace(/\.hudpreset$/i, '')
          const preset: JsonObject = previous ?? {
            id: `preview-preset-${nextId++}`, name, favorite: false, devRevision: 'r1.dev.40',
            hash: `preview-import-${nextId}`, placements: structuredClone(model.presets[0]?.placements || []),
          }
          if (!previous) { model.presets.push(preset); importedFiles.set(key, preset) }
          diagnostics.push({ kind: 'preset-import', status: previous ? 'duplicate' : 'imported', id: preset.id, name: preset.name })
        }
        upload = undefined
      }
      model.operation = {
        action, requestId: command.requestId, terminal: true, durable: command.phase === 'finish' && valid,
        hresult: valid ? 0 : -1, diagnostics,
      }
      publish()
      return
    }
    if (action === 'ui.consumeFields') { model.fieldOperations = model.fieldOperations.filter((entry: JsonObject) => !command.requestIds?.includes(entry.requestId)); return }
    if (action === 'ui.navigation') {
      const previous = model.navigation.presetExportSelections || []
      model.navigation = structuredClone(command.value || command.navigation || {})
      const selection = command.presetExportSelection
      if (selection) {
        const retained = previous.filter((row: JsonObject) => row.id !== selection.id)
        model.navigation.presetExportSelections = selection.excludedObjectLibraryIds.length || selection.excludedDetailSceneIds.length
          ? [structuredClone(selection), ...retained] : retained
      } else model.navigation.presetExportSelections = previous
      publish()
      return
    }
    if (action === 'ui.ready' || action === 'app.snapshot') {
      publish()
      return
    }
    const operation = { requestId: command.requestId, action, phase: 'running', terminal: false, durable: false }
    const shellAction = action === 'settings.openLogFolder' || action === 'settings.openOfficialLink' || action === 'settings.open'
    model.busy = action !== 'settings.edit' && !shellAction
    model.message = ''
    model.operation = operation
    publish()
    window.setTimeout(() => {
      if ((command.sceneId !== undefined && command.sceneId !== model.scene.sceneId)
        || (command.targetEpoch !== undefined && command.targetEpoch !== model.scene.epoch)
        || (command.expectedGeneration !== undefined && (action === 'settings.edit' ? Number(command.expectedGeneration) > model.scene.generation : command.expectedGeneration !== model.scene.generation))) {
        model.busy = false
        model.message = model.settings.language === 'en-US' ? 'The scene changed. Try the action again.' : '장면이 변경됐습니다. 작업을 다시 실행하세요.'
        model.operation = { ...operation, phase: 'terminal', terminal: true, status: 'stale', hresult: -1, message: model.message }
        publish()
        return
      }
      const preset = action.startsWith('preset.') ? findPreset(id) : undefined
      let diagnostics: JsonObject[] = []
      if (action === 'preset.planExport' || action === 'preset.exportLocal') {
        const valid = preset && (command.devRevision === undefined || command.devRevision === preset.devRevision)
          && (action === 'preset.planExport' || command.hash === preset.hash)
        if (valid && action === 'preset.planExport') diagnostics = [{
          kind: 'preset-export-plan', hash: preset.hash, objectLibrary: preset.objectLibrary || [], detailScenes: preset.detailScenes || [],
        }]
        model.busy = false
        if (valid && action === 'preset.exportLocal')
          model.message = model.settings.language === 'en-US' ? 'UI preview · export simulated' : 'UI 미리보기 · 내보내기를 모의 실행했습니다'
        model.operation = {
          ...operation, phase: 'terminal', terminal: true, durable: !!valid && action === 'preset.exportLocal',
          status: valid ? 'completed' : 'stale', hresult: valid ? 0 : -1, message: model.message, diagnostics,
        }
        publish()
        return
      }
      if (action === 'preset.planApply' || action === 'preset.apply') {
        if (preset && (command.devRevision === undefined || command.devRevision === preset.devRevision)) diagnostics = planPreset(preset)
        const plan = diagnostics[0]
        let errorCode = ''
        let status = 'completed'
        if (!plan) { errorCode = 'PRESET_PLAN_INVALID'; status = 'failed' }
        else if (action === 'preset.apply') {
          if (command.planToken && plan.planToken !== command.planToken) { errorCode = 'PRESET_PLAN_CHANGED'; status = 'stale' }
          else if (!plan.applicablePlacements && !plan.intentionalEmpty) { errorCode = 'PRESET_NOTHING_APPLICABLE'; status = 'failed' }
          else if (plan.requiresConfirmation && !command.planToken) { errorCode = 'PRESET_CONFIRM_REQUIRED'; status = 'confirmation_required' }
        }
        if (errorCode || action === 'preset.planApply') {
          model.busy = false
          model.operation = {
            ...operation, phase: 'terminal', terminal: true, durable: false, status,
            hresult: errorCode ? -1 : 0, errorCode, diagnostics,
          }
          publish()
          return
        }
      }
      if (shellAction) {
        model.busy = false
        model.operation = { ...operation, phase: 'terminal', terminal: true, durable: false, status: 'completed', hresult: 0 }
        publish()
        return
      }
      if (action === 'settings.edit') {
        const valid = command.field === 'fps' ? /^\d+$/.test(String(command.value)) && Number(command.value) >= animationFps.min && Number(command.value) <= animationFps.max
          : command.field === 'debugLogging' || command.field === 'launchAtStartup' ? typeof command.value === 'boolean'
            : command.field === 'appearance' ? ['system', 'light', 'dark'].includes(command.value)
              : command.field === 'fullscreenPlayback' ? ['continue', 'pause', 'stop'].includes(command.value)
                : command.field === 'language' && ['system', 'ko-KR', 'en-US'].includes(command.value)
        if (!valid) {
          model.busy = false
          model.fieldOperations.push({ requestId: command.requestId, field: command.field, terminal: true, durable: false, hresult: -1, message: '입력값과 범위를 확인하세요.' })
          publish()
          return
        }
        model.settings[command.field] = command.field === 'fps' ? Number(command.value) : command.value
      }
      if (action === 'preset.favorite') {
        const item = preset
        if (item) item.favorite = command.value
      }
      if (action === 'preset.reorder') {
        const source = preset
        if (source && command.beforeId !== id) {
          const group = model.presets.filter((item: JsonObject) => !!item.favorite === !!source.favorite && item.id !== id)
          const before = command.beforeId ? group.findIndex((item: JsonObject) => item.id === command.beforeId) : group.length
          if (before >= 0) {
            group.splice(before, 0, source)
            let index = 0
            model.presets = model.presets.map((item: JsonObject) => !!item.favorite === !!source.favorite ? group[index++] : item)
          }
        }
      }
      if (action === 'preset.rename') {
        const item = preset
        if (item) item.name = command.name
      }
      if (action === 'preset.delete') {
        model.presets = model.presets.filter((item: JsonObject) => item.id !== id)
      }
      if (action === 'asset.importLocal' && command.catalogOnly === true) {
        for (const item of model.presets) {
          const missing = resolvedPlacements(item).find(entry => entry.status === 'skipped')
          if (missing) { installedRequirements.add(missing.assetId); break }
        }
      }
      if (action === 'preset.importLocal') {
        model.presets.push({ id: `preview-preset-${nextId++}`, name: 'Imported preset',
          devRevision: 'r1.dev.40', hash: `preview-import-${nextId}`, writable: false, imported: true,
          placements: structuredClone(model.presets[0]?.placements || []), updatedAt: new Date().toISOString(), thumbnail: artwork('scene') })
      }
      if (action === 'preset.duplicate' && preset) {
        let number = 2
        while (model.presets.some((item: JsonObject) => item.name === `${preset.name} ${number}`)) number++
        model.presets.push({ ...structuredClone(preset), id: `preview-preset-${nextId++}`, name: `${preset.name} ${number}`, favorite: false, imported: false })
      }
      if (action === 'preset.save') {
        const item = { id: `preview-preset-${nextId++}`, name: command.name, writable: true, thumbnail: artwork('scene') }
        savePreset(item)
        model.presets.push(item)
      }
      if (action === 'preset.apply') {
        model.scene.epoch++
        applyPreset(preset)
        model.scene.generation++
      }
      const objectLibraryRow = action.startsWith('objectLibrary.')
        ? model.objectLibrary.rows.find((item: JsonObject) => item.id === id) : undefined
      if (objectLibraryRow && action === 'objectLibrary.rename') objectLibraryRow.name = command.name
      if (objectLibraryRow && action === 'objectLibrary.delete' && command.confirmed)
        model.objectLibrary.rows = model.objectLibrary.rows.filter((item: JsonObject) => item.id !== id)
      if (objectLibraryRow && action === 'objectLibrary.add') model.scene.generation++
      model.busy = false
      model.message = model.settings.language === 'en-US' ? 'UI preview · changes stay in memory' : 'UI 미리보기 · 변경은 메모리에만 반영됩니다'
      model.operation = { ...operation, phase: 'terminal', terminal: true, durable: true, status: 'completed', hresult: 0, committedRevision: model.scene.generation, message: model.message, diagnostics }
      if (action === 'settings.edit') model.fieldOperations.push({ ...model.operation, field: command.field })
      publish()
    }, 100)
  }
  return {
    send,
    subscribeObjectLibraryThumbnails(listener: (value: JsonObject) => void) {
      objectLibraryThumbnailListeners.add(listener)
      return () => { objectLibraryThumbnailListeners.delete(listener) }
    },
    subscribe(listener: (value: JsonObject) => void) {
      listeners.add(listener)
      queueMicrotask(() => {
        if (listeners.has(listener)) listener(snapshot())
      })
      return () => {
        listeners.delete(listener)
      }
    },
  }
}
