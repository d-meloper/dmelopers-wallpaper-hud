// Included after Probe's declaration, inside namespace hud.
nlohmann::json Probe::sceneHistoryModel() const {
    const bool ready=stateReady_ && stateWritable_ && (sceneHistory_.interactiveEnabled() || !stateDirty_) && !sceneHistory_.editBarrier() && !sceneHistory_.traversalPending() &&
        (sceneHistory_.interactiveEnabled() || (!sceneHistory_.hasInFlightSave() && !sceneHistory_.hasLatestSave())) && !restoring_ && !loading_ &&
        !librarySceneBusy() && (sceneHistory_.interactiveEnabled() || !libraryBusy_) && !closing_ && !closeRequested_ &&
        !isolationEnabled_ && !uiFrozen_ && !input_.contextMenuOpen() && !input_.dragActive() && !items_.dragActive() &&
        (!libraryService_ || (libraryInitialized_ && (sceneHistory_.interactiveEnabled() || !librarySnapshotRequest_.empty() ||
            environmentQueue_.inFlight() || libraryService_->idle())));
    const bool galleryReady=libraryService_ && libraryInitialized_ && !libraryBusy_ && editModeChangeReady();
    const auto canTraverse=[&](bool redo) {
        return sceneHistory_.galleryLayoutHistory(redo)?galleryReady:
            ready && (redo?sceneHistory_.redoCount():sceneHistory_.undoCount())!=0;
    };
    return {{"limit",SceneHistory::limit},{"undoCount",sceneHistory_.undoCount()},{"redoCount",sceneHistory_.redoCount()},
        {"canUndo",canTraverse(false)},{"canRedo",canTraverse(true)},
        {"pending",sceneHistory_.traversalPending()},{"sessionOnly",true}};
}
ProjectEditResult Probe::applySceneHistory(bool redo,bool refreshEditor) {
    const auto reject=[](HRESULT code,const wchar_t* message) {
        return ProjectEditResult{code,ProjectEditPhase::Rejected,false,message};
    };
    if (offscreenPlacementConfirming_)
        return reject(HRESULT_FROM_WIN32(ERROR_BUSY),L"객체 삭제 확인을 먼저 닫아 주세요.");
    const auto cancelPendingEdits=[&] {
        offscreenPlacementPending_.reset();
        offscreenPlacementDrafts_.clear();
        if (interactivePreparation_) {
            const bool keepThumbnails=objectEditorGallery_ && objectEditorGallery_->attached && objectEditorGallery_->catalog;
            interactivePreparation_->cancelAll(keepThumbnails);
        }
        auto canceledStructure=std::exchange(pendingEditModeChange_,std::nullopt);
        if (canceledStructure) {
            refreshAssetPins();
            if (canceledStructure->change.completion)
                canceledStructure->change.completion(HRESULT_FROM_WIN32(ERROR_CANCELLED));
        }
        bool canceled=false;
        for (auto& [key,stream]:interactiveStreams_) if (!stream.ack.contains("status")) {
            stream.ack["status"]="rejected"; stream.ack["error"]="되돌리기로 자원 준비를 취소했습니다.";
            dirtyInteractiveAcks_.insert(key);
            canceled=true;
        }
        return canceled;
    };
    clearObjectEditorRotationPreview();
    if (const auto* entry=sceneHistory_.galleryLayoutHistory(redo)) {
        if (!libraryService_ || !libraryInitialized_ || libraryBusy_ || !editModeChangeReady())
            return reject(HRESULT_FROM_WIN32(ERROR_BUSY),L"이미지 보관함 변경이 끝난 뒤 다시 시도하세요.");
        const auto replacement=redo?entry->after:entry->before;
        const auto code=libraryService_->replaceGalleryLayout(gallery_profile::currentOwner,redo?entry->before:entry->after,replacement);
        if (FAILED(code)) {
            if (code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) {
                sceneHistory_.discardGalleryLayoutHistory();
                if (refreshEditor) refreshObjectEditor(true);
            }
            return reject(code,L"이미지 보관함 편집 기록을 적용하지 못했습니다.");
        }
        const bool canceled=cancelPendingEdits();
        sceneHistory_.complete(redo);
        auto* gallery=objectEditorGallery_ && objectEditorGallery_->catalog && !objectEditorGallery_->catalog->slotOnly?
            &*objectEditorGallery_:inactiveObjectEditorGallery_ && inactiveObjectEditorGallery_->catalog &&
                !inactiveObjectEditorGallery_->catalog->slotOnly?&*inactiveObjectEditorGallery_:nullptr;
        if (gallery) {
            gallery_profile::mergeLayout(gallery->catalog->personal,*replacement);
            gallery->catalogKey=newStateIdentity();
            if (gallery->attached && objectEditorWindow_) objectEditorWindow_->postEvent({
                {"kind","objectEditorGalleryLayoutChanged"},{"galleryId",gallery->id},{"catalogKey",gallery->catalogKey},
                {"folders",gallery->catalog->projection()}});
        }
        if (canceled) updateInteractiveUserEdit({},false,false);
        if (refreshEditor) refreshObjectEditor(true);
        return {S_OK,ProjectEditPhase::Applied,false,L"이미지 보관함에 적용됨 · 백그라운드 저장 중"};
    }
    if (!stateReady_ || sceneHistory_.editBarrier() || !stateWritable_ ||
        librarySceneBusy() || restoring_ || loading_ || closing_ || closeRequested_ ||
        isolationEnabled_ || uiFrozen_ || input_.contextMenuOpen() || input_.dragActive() || input_.clickActive() ||
        items_.dragActive() || selectionManager_.marqueeActive())
        return reject(HRESULT_FROM_WIN32(ERROR_BUSY),L"장면 전환 중입니다.");
    if (sceneHistory_.interactiveEnabled()) {
        if (!sceneHistory_.snapshotHistoryEndpoint(redo))
            return reject(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"현재 실행 세션에 사용할 편집 기록이 없습니다.");
        const bool structuralReplay=!sceneHistory_.interactiveHistoryEntry(redo);
        const auto next=structuralReplay?SceneSnapshot::Ref{}:sceneHistory_.prepareSnapshotHistory(redo);
        clearObjectGroupCountPreview();
        clearObjectEditorImageStylePreview();
        cancelProjectPreviews();
        if (!stateWritable_) return reject(E_ACCESSDENIED,L"확정 장면을 복구하지 못했습니다.");
        cancelPendingEdits();
        if (structuralReplay ||
            next->particleDefinitions()!=sceneManager_.particleDefinitions() ||
            next->eventBindings()!=sceneManager_.eventBindings() || next->audioState()!=sceneManager_.audioState()) {
            // The shared history also contains composition/native edits. Those
            // require the complete replay, allocator fences and a fresh binding context.
            try {
                const auto current=workspaceSnapshot();
                ProbeState replay; SceneEditSystem::Images images;
                const auto prepared=sceneHistory_.prepare(current,redo,replay,images);
                if (FAILED(prepared)) return reject(prepared,L"편집 기록이 현재 장면과 다르거나 복원할 수 없습니다.");
                asset_script::retainHighwater(replay,current);
                const bool restoreStructure=replay.objects.size()!=current.objects.size() || replay.links!=current.links;
                auto accepted=SceneSnapshot::fromState(replay);
                const auto previous=sceneHistory_.acceptedSnapshot();
                const bool refreshGroupSurfaces=editMode_ && (!previous->editModeEdits().groups.empty() ||
                    !accepted->editModeEdits().groups.empty());
                const bool refreshBindings=!sameInteractiveBindingContext(*previous,*accepted);
                auto immediateBindings=refreshBindings && userEditBindings_?
                    projectPortableEditBindings(*userEditBindings_,*previous,*accepted,replay):nullptr;
                auto selection=editMode_?sceneHistory_.historySelection(redo):std::nullopt;
                if (editMode_ && !selection) selection=SceneEditSystem::EditSelection{selectionManager_.ids(),
                    hasSelection()?std::optional(selected().id):std::nullopt};
                std::optional<EditModeScenePresentation> presentation;
                if ((restoreStructure || refreshGroupSurfaces) && selection && userEditBindings_ &&
                    userEditBindings_->sceneId==workspaceSceneId_ && (!refreshBindings || immediateBindings)) {
                    // Submit the restored scene with its final selection and group surfaces.
                    auto unbound=!refreshBindings && editModeUnboundEpoch_==workspaceEpoch_?
                        editModeUnboundOwners_:std::map<ObjectId,std::string>{};
                    presentation.emplace(EditModeScenePresentation{*accepted,*selection,
                        immediateBindings?immediateBindings:userEditBindings_,std::move(unbound)});
                }
                const auto applied=applyUserEditSceneAgainst(std::move(replay),images,current,nullptr,nullptr,
                    presentation?&*presentation:nullptr);
                if (FAILED(applied)) return reject(applied,L"편집 기록의 표시 자원을 적용하지 못했습니다.");
                sceneHistory_.setAcceptedImages(std::move(images));
                sceneHistory_.acceptInteractive(std::move(accepted),{},GetTickCount64(),false);
                sceneHistory_.complete(redo);
                stateDirty_=true; projectSaveError_=S_OK; projectStatusDirty_=true;
                if (refreshBindings) {
                    if (!presentation) {
                        editModeUnboundOwners_.clear();
                        if (immediateBindings) userEditBindings_=std::move(immediateBindings);
                        else {
                            userEditBindings_.reset(); interactiveControlIndices_.clear();
                            libraryModel_["userEdit"].erase("interactiveVersion"); libraryModel_["userEdit"].erase("bindingToken");
                        }
                    }
                    librarySnapshotDirty_=true;
                }
                if (presentation) {
                    editModeSelectionAfterBindings_.reset();
                    followSceneSelection(SceneSelectionRefresh::None);
                } else if (selection && (!refreshBindings || userEditBindings_)) {
                    editModeSelectionAfterBindings_.reset();
                    const auto displayedIds=selectionManager_.ids();
                    const auto displayedPrimary=hasSelection()?std::optional(selected().id):std::nullopt;
                    changeSelection(std::move(selection->ids),selection->primary,true,false,true);
                    const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
                    const bool sameSelection=displayedIds==selectionManager_.ids() && displayedPrimary==primary;
                    followSceneSelection(sameSelection && !refreshGroupSurfaces?
                        SceneSelectionRefresh::None:SceneSelectionRefresh::SceneOnly);
                } else {
                    if (selection) deferEditModeSelection(std::move(*selection));
                    if (refreshGroupSurfaces) synchronizeScene();
                }
                refreshAssetPins(); updateSettingsAfterSceneEdit(refreshEditor);
                if (refreshBindings) requestLibrarySnapshot(true);
                queueInteractiveSave(); refreshHistoryButtons();
                auto receipt=projectEditTarget(0); receipt.generation=sceneHistory_.acceptedGeneration();
                return {S_OK,ProjectEditPhase::Applied,false,L"화면에 적용됨 · 백그라운드 저장 중",receipt};
            } catch (HRESULT code) { return reject(code,L"편집 기록 후보를 복원하지 못했습니다."); }
              catch (...) { return reject(E_FAIL,L"편집 기록 후보를 복원하지 못했습니다."); }
        }
        UserEditPatch patch;
        next->forEachObject([&](const SavedObject& object) {
            const auto* live=sceneManager_.find(object.id);
            const auto* chosen=gallery_scene::selection(next->metadataRoot(),object.id);
            const bool missing=chosen && chosen->value("missing",false) && object.basic.image && object.basic.image->path.empty();
            const bool wasMissing=live && live->basic.image && live->basic.image->path.empty() && live->image() &&
                isMissingResourceImage(*live->image());
            if (live && (missing!=wasMissing || !scene_edit_detail::matchesPreviewBase(*live,object,sceneManager_.imageVisuals())))
                patch.objects.push_back(object);
        });
        if (next->imageVisuals()!=sceneHistory_.acceptedSnapshot()->imageVisuals()) patch.imageVisuals=next->imageVisuals();
        if (userEditBindings_) for (const auto& [_,binding]:userEditBindings_->controls)
            patch.values.push_back({binding.instanceId,binding.controlId,userEditBindingValue(binding,*next,userEditBindings_.get())});
        const auto code=applyInteractiveUserEdit(std::move(patch),nlohmann::json::object(),sceneHistory_.historyImages(redo),
            InteractiveHistoryReplay{next,redo,refreshEditor});
        if (FAILED(code)) return reject(code,L"편집 기록의 표시 자원을 적용하지 못했습니다.");
        if (!userEditBindings_) refreshHistoryButtons();
        auto receipt=projectEditTarget(0); receipt.generation=next->generation();
        return {S_OK,ProjectEditPhase::Applied,false,L"화면에 적용됨 · 백그라운드 저장 중",receipt};
    }
    if (sceneHistory_.traversalPending() || stateDirty_ || sceneHistory_.hasInFlightSave() || sceneHistory_.hasLatestSave() || !sceneHistory_.durableState())
        return reject(HRESULT_FROM_WIN32(ERROR_BUSY),L"현재 장면 저장이 끝난 뒤 다시 시도하세요.");
    cancelProjectPreviews();
    if (!stateWritable_) return reject(E_ACCESSDENIED,L"확정 장면을 복구하지 못했습니다.");
    const auto current=workspaceSnapshot();
    ProbeState next; SceneHistory::Images images;
    const auto code=sceneHistory_.prepare(current,redo,next,images);
    if (FAILED(code)) return reject(code,code==HRESULT_FROM_WIN32(ERROR_NOT_FOUND)?
        L"현재 실행 세션에 사용할 편집 기록이 없습니다.":L"편집 기록이 현재 장면과 다르거나 복원할 수 없습니다.");
    try {asset_script::retainHighwater(next,current);}
    catch (...) {return reject(E_INVALIDARG,L"에셋 스크립트의 ID 할당 정보를 복구하지 못했습니다.");}
    auto candidate=SceneEditSystem::prepareHistoryCandidate(current,std::move(next));
    auto& edit=candidate.edit;
    const auto prepared=candidate.code;
    if (FAILED(prepared)) return reject(prepared,L"편집 기록 후보를 저장할 수 없어 현재 장면을 유지합니다.");
    auto target=projectEditTarget(0); target.generation=edit.candidate.generation;
    const auto admitted=sceneHistory_.beginHistoryReceipt(target,generation_);
    if (!admitted)
        return reject(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA),L"완료된 편집 응답을 먼저 소비하세요.");
    const auto receipt=*admitted;
    bool applied=false;
    const auto rollback=[&] {
        sceneHistory_.revokeReceipt(receipt.operation);
        sceneHistory_.clearTraversal(); sceneHistory_.discardLatestSave();
        const auto restored=applyLibraryScene(current,sceneHistory_.durableImages(),false);
        if (SUCCEEDED(restored)) { sceneHistory_.setAccepted(current,sceneHistory_.durableImages()); stateDirty_=false; }
        else stateWritable_=false;
        stateUi(true); refreshAssetPins();
    };
    try {
        const auto installed=applyLibraryScene(edit.candidate,images,false);
        if (FAILED(installed)) {
            sceneHistory_.revokeReceipt(receipt.operation);
            return reject(installed,L"편집 기록의 표시 자원을 준비하지 못했습니다.");
        }
        applied=true;
        sceneHistory_.setAccepted(edit.candidate,images);
        sceneHistory_.beginTraversal(redo,edit.candidate.generation);
        sceneHistory_.queueLatestSave(std::move(edit),std::move(images));
        stateDirty_=true; projectSaveError_=S_OK; projectEditSaveError_=S_OK;
        stateUi(false); queueStateSave();
        if (!sceneHistory_.hasInFlightSave()) {
            const auto failure=FAILED(projectSaveError_)?projectSaveError_:HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            rollback(); return reject(failure,L"편집 기록 저장 요청을 접수하지 못해 현재 장면을 유지합니다.");
        }
    } catch (...) {
        // Once the writer admitted a candidate, its normal durable/failure
        // completion owns rollback. Never undo an in-flight write locally.
        if (!sceneHistory_.hasInFlightSave()) {
            if (applied) rollback();
            else sceneHistory_.revokeReceipt(receipt.operation);
            return reject(E_FAIL,L"편집 기록을 적용하지 못했습니다.");
        }
    }
    status(redo?L"다시 실행한 장면을 저장 중입니다.":L"되돌린 장면을 저장 중입니다.");
    updateSettings(); refreshProjectStatus();
    return {S_OK,ProjectEditPhase::Queued,false,statusText_,receipt};
}
ProjectEditResult Probe::applySceneHistoryRequest(bool redo,bool refreshEditor) {
#if WALLPAPER_HUD_STUDIO
    // The legacy Studio editor applies its typed authoring checks before replay.
    if (!sceneHistory_.interactiveEnabled() && !sceneHistory_.galleryLayoutHistory(redo))
        return applyProjectEdit({{},redo?ProjectEditValue{ProjectRedo{}}:ProjectEditValue{ProjectUndo{}}});
#endif
    return applySceneHistory(redo,refreshEditor);
}

bool Probe::sceneHistoryCommand(const nlohmann::json& command) {
    using nlohmann::json;
    const auto action=command.value("action",std::string{});
    const auto request=command.at("requestId").get<std::string>();
    const bool query=action=="scene.history";
    const bool traversal=action=="scene.undo" || action=="scene.redo";
    if (action=="app.operation") {
        if (!validRequestIdentity(request)) throw E_INVALIDARG;
        const auto target=command.value("targetRequestId",std::string{});
        for (const auto* operations:{&fieldOperations_,&consumedFieldOperations_})
            if (const auto found=operations->find(target);found!=operations->end() && found->second.value("history",false)) {
                refreshFieldOperations();
                libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
                    {"durable",false},{"status","completed"},{"hresult",0},{"operation",found->second}};
                updateSettings(); return true;
            }
        return false;
    }
    if (!query && !traversal) return false;
    if (!validRequestIdentity(request)) throw E_INVALIDARG;
    for (const auto* operations:{&fieldOperations_,&consumedFieldOperations_})
        if (const auto found=operations->find(request);found!=operations->end()) {
            refreshFieldOperations(); libraryOperation_=found->second; updateSettings(); return true;
        }
    if (command.value("intent",std::string{"commit"})!="commit") throw E_INVALIDARG;
    if ((command.contains("sceneId") && command.at("sceneId").get<std::string>()!=workspaceSceneId_) ||
        (command.contains("expectedGeneration") && stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_))
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (query) {
        libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
            {"durable",false},{"status","completed"},{"hresult",0},{"history",sceneHistoryModel()}};
        updateSettings(); return true;
    }
    if (fieldOperations_.size()>=64) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    const bool redo=action=="scene.redo";
    const bool galleryReplay=sceneHistory_.galleryLayoutHistory(redo)!=nullptr;
    const auto result=applySceneHistoryRequest(redo,false);
    const bool rejected=FAILED(result.code);
    try { HUD_LOG_EVENT(rejected?LogLevel::Error:LogLevel::Info,"scene","history_request",
        {{"requestId",request},{"action",action},{"sceneId",workspaceSceneId_},
            {"generation",workspaceGeneration_},{"hresult",static_cast<std::int32_t>(result.code)},
            {"errorCode",rejected?"SCENE_HISTORY_FAILED":""}}); } catch (...) {}
    json operation={{"requestId",request},{"action",action},{"domain","scene"},{"history",true},
        {"phase",rejected || galleryReplay?"terminal":"queued"},{"terminal",rejected || galleryReplay},{"durable",false},
        {"status",rejected?"failed":galleryReplay?"applied":"queued"},{"hresult",static_cast<std::int32_t>(result.code)},
        {"errorCode",rejected?"SCENE_HISTORY_FAILED":""},
        {"message",libraryUtf8(result.message)},{"sceneId",workspaceSceneId_},
        {"epoch",stateWireUnsigned(workspaceEpoch_)},{"generation",stateWireUnsigned(result.receipt.generation)},
        {"conflicts",json::array()},{"diagnostics",json::array()}};
    fieldOperations_[request]=operation; libraryOperation_=std::move(operation);
    consumeProjectCompletion(result.receipt); // JSON retains its own bounded terminal response.
    updateSettings(); return true;
}
