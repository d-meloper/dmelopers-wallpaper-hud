// Included after Probe and common controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

// Runtime overlays share the existing edit handlers. Their base is the committed
// scene; only a finished edit can advance that base or enqueue durable storage.
using scene_edit_detail::projectPreviewKey;
std::vector<ProjectEditRequest> Probe::suspendProjectPreviews() {
    if (!sceneHistory_.hasPreview() || sceneHistory_.previewApplying() || sceneHistory_.previewRestoring()) return {};
    PreviewObjectPatch patch;
    HRESULT prepared;
    std::vector<ProjectEditRequest> fields;
    try {
        prepared=patch.prepare(*sceneHistory_.previewBase(),sceneManager_.objects(),sceneManager_.graph(),*sceneHistory_.previewImages(),sceneManager_.imageVisuals());
        if (SUCCEEDED(prepared)) fields=sceneHistory_.previewRequests();
    } catch (const std::bad_alloc&) { prepared=E_OUTOFMEMORY; }
      catch (...) { prepared=E_FAIL; }
    if (FAILED(prepared)) {
        stateWritable_=false; status(L"확정된 편집값을 복구하지 못해 저장을 중단합니다."); return {};
    }
    if (patch.empty() && workspaceLibraryMetadata_==sceneHistory_.previewBase()->libraryMetadata) {
        sceneHistory_.clearPreview();
#if WALLPAPER_HUD_STUDIO
        if (studioValidationLive()) projectStatus_.setPreviewing(false);
#endif
        return fields;
    }
    const auto selection=selectionManager_.ids();
    const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
    auto previous=sceneHistory_.takePreview();
    auto metadata=previous.before.libraryMetadata;
    sceneHistory_.setPreviewRestoring(true); sceneHistory_.setPreviewApplying(true);
    struct RestoreScope {
        SceneEditSystem& edit;
        ~RestoreScope() { edit.setPreviewApplying(false); edit.setPreviewRestoring(false); }
    } scope{sceneHistory_};
    const auto invalidate=[&] {
        if (patch.structural()) {
            sceneCache_.invalidateStructure(); clock_.invalidateSet();
            editorRenderCache_.clear();
            changeSelection(selection,primary,true,false,editingMode());
        } else for (const auto& [index,previousObject]:patch.changed) {
            sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
            sceneCache_.invalidateGeometry(sceneManager_.objects()[index].id);
            const auto speed=[](const auto& object)->std::optional<double> {
                return object.basic.image && object.basic.image->animation?std::optional(object.basic.image->animation->playback.speed):std::nullopt;
            };
            if (speed(sceneManager_.objects()[index])!=speed(previousObject)) clock_.invalidateSet();
        }
        sceneCache_.invalidateOutlines(); presentation_.invalidate();
    };
    const bool restored=SceneEditSystem::restorePreviewDisplay(patch,sceneManager_,
        workspaceLibraryMetadata_,metadata,invalidate,[&] { return synchronizeScene(); });
    if (!restored) sceneHistory_.restorePreview(std::move(previous));
    sceneHistory_.setPreviewApplying(false); sceneHistory_.setPreviewRestoring(false);
#if WALLPAPER_HUD_STUDIO
    if (studioValidationLive()) projectStatus_.setPreviewing(!restored);
#endif
    if (!restored) { stateWritable_=false; status(L"확정된 편집값을 복구하지 못해 저장을 중단합니다."); return {}; }
    return fields;
}
void Probe::resumeProjectPreviews(std::vector<ProjectEditRequest> fields,const std::optional<PreviewKey>& completed) {
    for (auto& field:fields) {
        if (completed && projectPreviewKey(field)==completed) continue;
        if (!field.context || field.context->sceneId!=workspaceSceneId_ || field.context->epoch!=workspaceEpoch_) continue;
        if (!field.targets.empty() && !sceneManager_.graph().contains(*field.targets.begin())) continue;
        field.intent=FieldEditIntent::Preview;
        applyProjectEdit(field);
    }
    refreshTextEditor();
    refreshImageEditor();
}
void Probe::cancelProjectPreviews() {
    if (sceneHistory_.previewApplying() || sceneHistory_.previewRestoring() || !sceneHistory_.hasPreview()) return;
    suspendProjectPreviews();
    projectStatusDirty_=true; fields(); highlightFields(); refreshTextEditor();refreshImageEditor();
}
ProjectEditResult Probe::cancelProjectPreview(const ProjectEditRequest& request) {
    const auto key=projectPreviewKey(request);
    if (!key || !sceneHistory_.hasPreviewField(*key)) return {S_FALSE,ProjectEditPhase::Preview,false,{}};
    if (!request.context || request.context->sceneId!=workspaceSceneId_ || request.context->epoch!=workspaceEpoch_)
        return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),ProjectEditPhase::Rejected,false,L"편집 대상이 변경되었습니다."};
    const auto* active=sceneHistory_.previewField(*key);
    if (active->context && active->context->operation!=request.context->operation) return {S_FALSE,ProjectEditPhase::Preview,false,{}};
    auto fields=suspendProjectPreviews(); resumeProjectPreviews(std::move(fields),key);
    if (!stateWritable_) return {E_FAIL,ProjectEditPhase::Rejected,false,L"확정 장면을 복구하지 못했습니다."};
    projectStatusDirty_=true; this->fields(); highlightFields();
    return {S_OK,ProjectEditPhase::Preview,false,L"미리보기를 취소했습니다."};
}
void Probe::beginProjectPreview() {
    if (sceneHistory_.hasPreview()) return;
    sceneHistory_.beginPreview(workspaceSnapshot(),sceneManager_.objects());
}
