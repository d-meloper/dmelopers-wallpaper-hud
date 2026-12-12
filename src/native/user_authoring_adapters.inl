// Included after Probe and common controllers, inside namespace hud.
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#error "This file requires the non-Studio host."
#endif

std::optional<LRESULT> Probe::studioControlQuery(UINT,WPARAM,LPARAM) { return std::nullopt; }
std::optional<LRESULT> Probe::studioControlMessage(UINT,WPARAM,LPARAM) { return std::nullopt; }
bool Probe::studioHasSelection() const { return false; }
DiagnosticsStore* Probe::hostDiagnostics() { return nullptr; }
void Probe::connectStudioRendererDiagnostics() {}
void Probe::stopHostWorkers() {
    ProjectSystem::stopWorkers(loader_.get(),action_,state_.get());
}
bool Probe::hostWorkersStopped() const {
    return ProjectSystem::workersStopped(loader_.get(),loaderStopped_,action_,state_.get(),stateStopped_);
}
void Probe::releaseHostWorkers() {
    ProjectSystem::releaseWorkers(loader_,action_,state_);
}
void Probe::prepareStudioLaunch() {}
void Probe::positionStudioController() {}
void Probe::startStudioTelemetry() {}
void Probe::showStudioController(int show) { (void)show; }
void Probe::startStudioSmokeLoad() {}
bool Probe::routeStudioMessage(MSG& message) { (void)message; return false; }
void Probe::closeStudioEditors() {}
void Probe::releaseStudioFonts() {
    if (font_) { DeleteObject(font_); font_ = nullptr; }
    if (headingFont_) { DeleteObject(headingFont_); headingFont_=nullptr; }
}
LRESULT Probe::handleHostSmokeTimer(WPARAM) { return 0; }
bool Probe::prepareStudioLibraryPresentation() { return false; }
void Probe::refreshStudioLibraryPresentation(nlohmann::json&,bool) {}
void Probe::showStudioWorkspaceDecision(const LibraryWorkResult&,const std::string&) {}
void Probe::clearStudioPreviewPresentation() {}
bool Probe::studioLibraryContentTab() const { return false; }
bool Probe::assetSceneActive() const { return false; }

bool Probe::applyText(const std::optional<TextComponent>&) { return false; }
bool Probe::patchText(const TextPatch&) { return false; }
void Probe::openTextEditor() {}
void Probe::refreshTextEditor() {}

bool Probe::patchImageShadow(const ImageShadowPatch&) { return false; }
bool Probe::setImageFilterMode(ImageFilterMode) { return false; }
bool Probe::setImageNineSlice(const ImageNineSlice&) { return false; }
bool Probe::patchImageNineSlice(const ImageNineSlicePatch&) { return false; }
void Probe::followImageEditorSelection(bool) {}
void Probe::openImageEditor(const FieldTarget&,bool) {}
void Probe::refreshImageEditor() {}

std::vector<ProjectEditRequest> Probe::suspendProjectPreviews() { return {}; }
void Probe::resumeProjectPreviews(std::vector<ProjectEditRequest>,const std::optional<PreviewKey>&) {}
void Probe::cancelProjectPreviews() { sceneHistory_.clearPreview(); }
ProjectEditResult Probe::cancelProjectPreview(const ProjectEditRequest&) {
    return {E_NOTIMPL,ProjectEditPhase::Rejected,false,L"미리보기를 사용할 수 없습니다."};
}
void Probe::beginProjectPreview() {}

ProjectEditResult Probe::projectEditCompletion(const FieldTarget&) const {
    return {E_NOTIMPL,ProjectEditPhase::Rejected,false,L"이 편집 기능은 DMeloper's Wallpaper HUD Studio에서 사용할 수 있습니다."};
}
bool Probe::applyProjectProperty(const ProjectPatchProperty&,std::optional<ObjectId>) { return false; }
bool Probe::installSizedObject(SceneObject) { return false; }
bool Probe::applyObjectSize(ObjectId,double,double) { return false; }
bool Probe::applyChildSize(const std::optional<ChildSizeComponent>&) { return false; }
bool Probe::applySlotItemComponents(ObjectId,std::span<const SlotItemComponentPair>) { return false; }
bool Probe::applyCopyImageComponent(ObjectId,const std::set<ObjectId>&,std::optional<ObjectId>,bool) { return false; }
bool Probe::applyBatchComponentEdit(const std::set<ObjectId>&,const ProjectBatchComponentEdit&,
    std::shared_ptr<const DecodedImage>) { return false; }
bool Probe::applyOrdersInLayer(std::span<const ObjectOrderAssignment>) { return false; }
ProjectEditResult Probe::applyProjectEdit(const ProjectEditRequest&) {
    return {E_NOTIMPL,ProjectEditPhase::Rejected,false,L"이 편집 기능은 DMeloper's Wallpaper HUD Studio에서 사용할 수 있습니다."};
}

void Probe::refreshStudioChildSizeEditor(const std::set<ObjectId>&) {}

ProjectEditResult Probe::finishProjectEdit(const ProjectEditRequest&,ProjectEditResult result) { return result; }


void Probe::bindNativeFields() {}

void Probe::enableStudioFpsFields(bool) {}

void Probe::updateStudioIsolationControl() {}

void Probe::disableStudioIsolationControls() {}

void Probe::resetStudioIsolationControl() {}


void Probe::showStudioFpsValue(unsigned) {}

void Probe::refreshStudioFpsField(unsigned) {}

void Probe::refreshStudioFpsReceipt(bool) {}
