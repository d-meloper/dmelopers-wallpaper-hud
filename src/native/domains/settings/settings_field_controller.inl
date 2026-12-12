// Included after Probe's declaration, inside namespace hud.
unsigned Probe::committedFps() const {
    if (const auto fps=environmentQueue_.pendingFps()) return *fps;
    if (appSettings_.contains("fps") && appSettings_["fps"].is_number_integer()) return appSettings_["fps"].get<unsigned>();
    return durableFps_;
}
HRESULT Probe::previewFps(const nlohmann::json& input,const std::string& owner) {
    if (!validRequestIdentity(owner)) return E_INVALIDARG;
    auto value=input; const auto code=validateSettingField("fps",value); if (FAILED(code)) return code;
    if (!libraryInitialized_ || !stateReady_ || closing_ || closeRequested_ || restoring_ || libraryBusy_) return HRESULT_FROM_WIN32(ERROR_BUSY);
    if (libraryModel_.contains("environment") && !libraryModel_["environment"].value("writable",true)) return E_ACCESSDENIED;
    const auto fps=value.get<unsigned>();
    const bool first=!fpsPreviewValue_;
    if (first && fps==committedFps()) return S_FALSE;
    fpsPreviewValue_=fps; fpsPreviewOwner_=owner;
    if (fps!=clock_.fps()) { advanceAnimations(); clock_.configure(fps,false); synchronizePlaybackDriver(); }
    if (first) { status(L"공통 FPS 미리보기 · 저장 전"); updateSettings(); } return S_OK;
}
void Probe::cancelFpsPreview(const std::string& owner) {
    if (!fpsPreviewValue_ || (!owner.empty() && owner!=fpsPreviewOwner_)) return;
    const auto fps=committedFps(); fpsPreviewValue_.reset(); fpsPreviewOwner_.clear();
    if (fps!=clock_.fps()) { advanceAnimations(); clock_.configure(fps,false); synchronizePlaybackDriver(); }
    refreshStudioFpsField(fps);
    updateSettings();
}
HRESULT Probe::queueSettingField(nlohmann::json command) {
    using nlohmann::json;
    const auto id=command.value("requestId",libraryRequestId());
    if (!validRequestIdentity(id)) return E_INVALIDARG;
    if (fieldOperations_.contains(id)) { updateSettings(); return S_FALSE; }
    if (const auto previous=consumedFieldOperations_.find(id);previous!=consumedFieldOperations_.end()) {
        if (fieldOperations_.size()>=64) return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        fieldOperations_[id]=previous->second; updateSettings(); return S_FALSE;
    }
    const auto field=command.value("field",std::string{});
    auto value=command.value("value",json{});
    const auto valid=field=="launchAtStartup"?(value.is_boolean()?S_OK:E_INVALIDARG):validateSettingField(field,value);
    if (FAILED(valid)) return valid;
    if (!libraryService_ || !libraryInitialized_ || closing_ || closeRequested_ || restoring_ ||
        (libraryBusy_ && field!=editModePanelPositionField)) return HRESULT_FROM_WIN32(ERROR_BUSY);
    if (fieldOperations_.size()>=64) return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    if (field=="launchAtStartup") {
        const auto code=startupRegistration_.setEnabled(value.get<bool>());
        fieldOperations_[id]={{"requestId",id},{"field",field},{"value",value},{"domain","startup"},
            {"terminal",true},{"durable",SUCCEEDED(code)},{"phase",SUCCEEDED(code)?"durable":"terminal"},
            {"hresult",static_cast<std::int32_t>(code)},{"internal",command.value("internal",false)}};
        if (FAILED(code)) {
            fieldOperations_[id]["errorCode"]="STARTUP_REGISTRATION_FAILED";
            fieldOperations_[id]["message"]=objectLibraryEnglish()?"Could not change the Windows startup setting.":"Windows 자동 실행 설정을 변경하지 못했습니다.";
        }
        updateSettings(); return S_OK;
    }
    const auto applyFinishedFps=[&] {
        if (field!="fps") return;
        fpsPreviewValue_.reset(); fpsPreviewOwner_.clear();
        const auto fps=value.get<unsigned>();
        if (fps!=clock_.fps()) { advanceAnimations(); clock_.configure(fps,false); synchronizePlaybackDriver(); }
        status(L"공통 FPS 반영 · 저장 결과 대기");
    };
    if (libraryModel_.contains("environment") && !libraryModel_["environment"].value("writable",true)) return E_ACCESSDENIED;
    const auto latestValue=environmentQueue_.latestValue(field),flightValue=environmentQueue_.inFlightValue(field);
    const auto effective=latestValue?&*latestValue:flightValue?&*flightValue:appSettings_.contains(field)?&appSettings_[field]:nullptr;
    if (effective && *effective==value) {
        fieldOperations_[id]={{"requestId",id},{"field",field},{"domain","environment"},{"value",value},
            {"terminal",!latestValue && !flightValue},{"durable",!latestValue && !flightValue},{"phase",latestValue || flightValue?"saving":"durable"},
            {"hresult",0},{"internal",command.value("internal",false)}};
        if (latestValue) environmentQueue_.associateLatest(id);
        else if (flightValue) environmentQueue_.associateInFlight(id);
        applyFinishedFps(); updateSettings(); return S_FALSE;
    }
    fieldOperations_[id]={{"requestId",id},{"field",field},{"domain","environment"},{"value",value},
        {"terminal",false},{"durable",false},{"phase","queued"},{"internal",command.value("internal",false)}};
    environmentQueue_.queueField(field,value,id);
    applyFinishedFps();
    dispatchEnvironment();
    updateSettings();
    // The Studio field records its submitted text only on a successful
    // callback. A synchronous service rejection already settled this receipt.
    if (field=="fps" && command.value("internal",false)) {
        const auto result=consumedFieldOperations_.find(id);
        if (result!=consumedFieldOperations_.end())
            return static_cast<HRESULT>(result->second.at("hresult").get<std::int32_t>());
    }
    return S_OK;
}
void Probe::queueNavigation(nlohmann::json navigation) {
    if (!navigation.is_object() || closing_) return;
    settingsNavigation_=navigation;
    environmentQueue_.queueNavigation(std::move(navigation));
    dispatchEnvironment();
}
void Probe::dispatchEnvironment() {
    if (!libraryService_ || !libraryInitialized_ || libraryBusy_ || environmentQueue_.inFlight() || !environmentQueue_.hasLatest() || closing_) return;
    auto command=environmentQueue_.prepareCommand(libraryRequestId());
    const auto requests=environmentQueue_.latestRequests();
    // The worker owns environment transaction/terminal/consume. No scene or
    // decoded-image snapshot is needed for an environment-only write.
    try { libraryService_->submit(command); } // Ordinary rejected admission has a terminal response.
    catch (...) {
        // No response slot was accepted. Settle these original field owners
        // directly instead of leaving a candidate with no completion source.
        for (const auto& id:requests) if (fieldOperations_.contains(id)) {
            auto& receipt=fieldOperations_[id]; receipt["terminal"]=true; receipt["durable"]=false;
            receipt["phase"]="terminal"; receipt["hresult"]=static_cast<std::int32_t>(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA));
            receipt["errorCode"]="SETTINGS_SAVE_UNAVAILABLE";
            receipt["message"]="설정 저장 응답의 대기 한도를 초과했습니다.";
        }
        const auto discarded=environmentQueue_.discardLatest();
        if (discarded.fields.contains("fps") && !fpsPreviewValue_) {
            const auto fps=committedFps();
            if (PlaybackSettings::valid(fps) && fps!=clock_.fps()) {
                advanceAnimations();
                clock_.configure(fps,false);
                synchronizePlaybackDriver();
            }
            refreshStudioFpsReceipt(false);
        }
        failTrayRestart();
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED");
#endif
#if WALLPAPER_HUD_STUDIO
        if (discarded.fields.contains(objectEditorGalleryFavoritesField) && objectEditorGallery_ && objectEditorWindow_)
            objectEditorWindow_->postEvent({{"kind","objectEditorGalleryFavoriteError"},{"galleryId",objectEditorGallery_->id}});
#endif
        status(L"환경 저장 응답의 대기 한도를 초과했습니다."); return;
    }
    for (const auto& id:requests) if (fieldOperations_.contains(id)) fieldOperations_[id]["phase"]="saving";
    environmentQueue_.submitted();
}
bool Probe::receiveEnvironment(LibraryWorkResult& result) {
    if (!environmentQueue_.matchesInFlight(result.requestId)) return false;
    if (!result.terminal) {
        if (result.phase=="prepared") libraryService_->ack(result.requestId,E_UNEXPECTED);
        return true;
    }
    auto completed=environmentQueue_.finishInFlight();
    if (FAILED(result.result.code) || !result.durable) failTrayRestart();
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    if (FAILED(result.result.code) || !result.durable) rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED");
#endif
    if (result.environmentOnly && completed.fields.empty() && completed.requests.empty() &&
        !environmentQueue_.hasPendingFields() && result.settings==appSettings_) {
        // Navigation was already applied when it was queued.
        libraryService_->consume(result.requestId,result.internal);
        dispatchEnvironment();
        return true;
    }
    if (!result.environmentOnly) {
        if (result.model.is_object()) libraryModel_=std::move(result.model);
        libraryPins_=std::move(result.pins);
    }
    appSettings_=std::move(result.settings);
    applyDebugLoggingPreference(appSettings_);
    const bool saved=SUCCEEDED(result.result.code) && result.durable;
    if (saved && completed.fields.contains(fullscreenPlaybackField)) configureDesktopPlayback();
#if WALLPAPER_HUD_STUDIO
    if (!saved && completed.fields.contains(objectEditorGalleryFavoritesField) && objectEditorGallery_ && objectEditorWindow_)
        objectEditorWindow_->postEvent({{"kind","objectEditorGalleryFavoriteError"},{"galleryId",objectEditorGallery_->id}});
#endif
    if (saved && appSettings_.contains("fps") && appSettings_["fps"].is_number_integer()) durableFps_=appSettings_["fps"].get<unsigned>();
    if (!fpsPreviewValue_) {
        const auto fps=committedFps();
        if (PlaybackSettings::valid(fps) && fps!=clock_.fps()) {
            advanceAnimations(); clock_.configure(fps,false); synchronizePlaybackDriver();
        }
    }
    for (const auto& id:completed.requests) if (const auto found=fieldOperations_.find(id);found!=fieldOperations_.end()) {
        auto& receipt=found->second;
        const auto field=receipt.value("field",std::string{});
        const bool superseded=completed.fields.contains(field) && receipt.contains("value") && receipt["value"]!=completed.fields[field];
        receipt["phase"]=superseded?"superseded":saved?"durable":"terminal"; receipt["terminal"]=true; receipt["durable"]=saved && !superseded;
        receipt["hresult"]=static_cast<std::int32_t>(superseded?HRESULT_FROM_WIN32(ERROR_CANCELLED):result.result.code);
        if (!saved || superseded) receipt["errorCode"]=superseded?"REQUEST_CANCELED":
            result.result.errorCode.empty()?"SETTINGS_SAVE_FAILED":result.result.errorCode;
        receipt["message"]=superseded?"":libraryUtf8(result.result.message);
        try { HUD_LOG_EVENT((!saved || superseded)?LogLevel::Error:LogLevel::Info,"settings","field_terminal",
            {{"requestId",id},{"field",field},{"durable",saved && !superseded},
                {"hresult",superseded?static_cast<std::int32_t>(HRESULT_FROM_WIN32(ERROR_CANCELLED)):
                    static_cast<std::int32_t>(result.result.code)},
                {"errorCode",receipt.value("errorCode",std::string{})}}); } catch (...) {}
        if (receipt.value("internal",false)) {
            if (!saved) status(result.result.message.empty()?L"입력값을 저장하지 못했습니다.":result.result.message);
            consumedFieldOperations_[found->first]=receipt;
            fieldOperations_.erase(found);
        }
    }
    if (!saved && !result.result.message.empty()) libraryMessage_=result.result.message;
    const bool newerNativeFps=std::any_of(fieldOperations_.begin(),fieldOperations_.end(),[](const auto& entry) {
        return entry.second.value("field",std::string{})=="fps" && entry.second.value("internal",false) && !entry.second.value("terminal",false);
    });
    if (completed.fields.contains("fps") && !newerNativeFps) {
        // Another field's or an older FPS response must not rewrite this input.
        // On failure retain the submitted draft, but Escape restores the last
        // native value instead of presenting a failed write as confirmed.
        refreshStudioFpsReceipt(saved);
        if (saved && !fpsPreviewValue_ && committedFps()==durableFps_) status(L"공통 FPS 저장됨");
    }
    libraryService_->consume(result.requestId,result.internal);
    dispatchEnvironment(); updateSettings();
    if (!result.environmentOnly) refreshAssetPins();
    return true;
}
void Probe::refreshFieldOperations() {
    for (auto it=fieldOperations_.begin();it!=fieldOperations_.end();) {
        auto& receipt=it->second;
        if (receipt.value("domain",std::string{})=="scene" && !receipt.value("terminal",false)) {
            const auto generation=stateUnsigned(receipt.at("generation"));
            const bool stale=receipt.value("sceneId",std::string{})!=workspaceSceneId_ || stateUnsigned(receipt.at("epoch"))!=workspaceEpoch_;
            const bool durable=sceneHistory_.durableState() && sceneHistory_.durableState()->sceneId==workspaceSceneId_ && sceneHistory_.durableState()->generation>=generation;
            if (stale || durable || FAILED(projectSaveError_)) {
                receipt["terminal"]=true; receipt["durable"]=durable && !stale;
                receipt["phase"]=durable && !stale?"durable":"terminal";
                receipt["hresult"]=static_cast<std::int32_t>(stale?HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH):durable?S_OK:projectSaveError_);
                if (!durable || stale) receipt["errorCode"]=stale?"SCENE_STALE":"SCENE_SAVE_FAILED";
            }
        }
        if (receipt.value("terminal",false) && receipt.value("internal",false)) {
            consumedFieldOperations_[it->first]=receipt; it=fieldOperations_.erase(it);
        }
        else {
            if (receipt.value("history",false) && receipt.value("terminal",false)) {
                const bool saved=receipt.value("durable",false);
                receipt["status"]=saved?"completed":"failed";
                receipt["committedRevision"]=saved?receipt.at("generation"):nlohmann::json(0);
            }
            ++it;
        }
    }
}
