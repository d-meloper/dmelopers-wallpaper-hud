// Included after Probe's declaration and shared controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

LRESULT Probe::reloadDevelopment(const COPYDATASTRUCT* packet) {
    if (!packet || packet->dwData!=devProtocol || !packet->lpData || packet->cbData<sizeof(wchar_t) ||
        packet->cbData>65536 || packet->cbData%sizeof(wchar_t))
        return -1;

    if (!state_ || !stateWritable_)
        return -1;

    if (!stateReady_ || closing_ || closeRequested_ || restoring_ || loading_ || input_.dragActive() || uiFrozen_ ||
        action_.pending() || libraryBusy_ || (libraryService_ && !libraryService_->idle()) ||
        (settingsWindow_ && settingsWindow_->busy()) || input_.contextMenuOpen() || editModeOverlay_.moving() || !IsWindowEnabled(controls_) || GetCapture()) return 0;
    const auto* value=static_cast<const wchar_t*>(packet->lpData);
    const auto count=packet->cbData/sizeof(wchar_t);
    if (value[count-1] || std::wcslen(value)!=count-1)
        return -1;

    try {
        const auto path=std::filesystem::absolute(value).lexically_normal();
        const auto root=std::filesystem::weakly_canonical(localProjectRoot(profile_detail::ioPath)/L"out/dev-live/sessions");
        const auto parent=std::filesystem::weakly_canonical(path.parent_path()).wstring();
        auto prefix=root.wstring()+L"\\";
        const auto name=path.filename().wstring();
        if (parent.size()<prefix.size() || _wcsnicmp(parent.c_str(),prefix.c_str(),prefix.size()) ||
            !name.starts_with(L"handoff-") || path.extension()!=L".bin")
        return -1;

        advanceAnimations(true);
        DevSession session=pendingStudioValidationResume_.value_or(DevSession{});
        if (settingsWindow_) {
            auto navigation=settingsWindow_->navigation(); navigation["open"]=settingsWindow_->isOpen();
            const auto encoded=navigation.dump();
            const auto length=MultiByteToWideChar(CP_UTF8,0,encoded.data(),static_cast<int>(encoded.size()),nullptr,0);
            std::wstring navigationText(length,L'\0'); MultiByteToWideChar(CP_UTF8,0,encoded.data(),static_cast<int>(encoded.size()),navigationText.data(),length);
            session.settingsWindowState=std::move(navigationText);
        }
        if (settingsTabs_) {
            RECT bounds{}; GetWindowRect(controls_,&bounds);
            session.position={bounds.left,bounds.top}; session.minimized=IsIconic(controls_)!=FALSE;
            if (session.minimized) {
                WINDOWPLACEMENT placement{sizeof(placement)};
                if (GetWindowPlacement(controls_,&placement)) session.position={placement.rcNormalPosition.left,placement.rcNormalPosition.top};
            }
            session.measurement=SendMessageW(measurementToggle_,BM_GETCHECK,0,0)==BST_CHECKED;
            session.detail=activeDetail_;
            session.drafts[5]=text(projectFps_);
            session.settingsTab=settingsTab_;
            session.particleStudioState=libraryWide(particleStudioState().dump());
        }
        session.selected=hasSelection()?selected().id:UINT64_MAX;
        session.selection.assign(selectionManager_.ids().begin(),selectionManager_.ids().end());
        session.animations.clear();
        for (const auto& object:sceneManager_.objects()) if (object.basic.image && object.basic.image->animation && object.image()) {
            const auto& playback=object.basic.image->animation->playback;
            session.animations.push_back({object.id,object.basic.image->path,playback.positionMs,playback.completedLoops,playback.finished});
        }
        if (!saveDevSession(path,session))
        return -1;

        saveState(); // also persists the selected object when no durable field changed
        close();
        return 1;

    } catch (...) {
        return -1;
    }
}
bool Probe::restoreDevelopment() {
    if (!devResume_) return false;
    auto session=std::move(*devResume_); devResume_.reset();
    if (session.settingsWindowState) {
        try {
            pendingSettingsResume_=nlohmann::json::parse(libraryUtf8(*session.settingsWindowState));
            if (libraryInitialized_) {
                settingsNavigation_=*pendingSettingsResume_; pendingSettingsResume_.reset();
                if (settingsNavigation_.value("open",false)) openSettings();
            }
        } catch (...) { pendingSettingsResume_.reset(); }
    }
    const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& object) { return object.id==session.selected; });
    std::set<ObjectId> ids;
    for (auto id:session.selection) if (sceneManager_.graph().contains(id)) ids.insert(id);
    if (ids.empty() && found!=sceneManager_.objects().end()) ids.insert(found->id);
    changeSelection(std::move(ids),session.selected,true,true,editingMode());
    for (const auto& animation:session.animations) {
        sceneManager_.restorePlayback(animation.id,animation.asset,animation.position,animation.loops,
            animation.finished,std::chrono::steady_clock::now());
    }
    clock_.invalidateSet();
    if (studioValidationLive()) restoreStudioValidationPreferences(session);
    else {
        session.animations.clear();
        session.selection.clear();
        session.settingsWindowState.reset();
        pendingStudioValidationResume_=std::move(session);
    }
    return synchronizeScene();
}

void Probe::restoreStudioValidationPreferences(const DevSession& session) {
    SetWindowPos(controls_,nullptr,session.position.x,session.position.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    activeDetail_=session.detail>=-1 && session.detail<detailCount?session.detail:-1;
    if (session.particleStudioState) restoreParticleStudioState(*session.particleStudioState);
    if (session.settingsTab) { settingsTab_=std::min(*session.settingsTab,4u); TabCtrl_SetCurSel(settingsTabs_,studioTabPosition(settingsTab_)); }
    for (int index=0;index<detailCount;++index) SendMessageW(detailToggles_[index],BM_SETCHECK,index==activeDetail_?BST_CHECKED:BST_UNCHECKED,0);
    configureMeasurement(session.measurement,false);
    layout(); resizeForDetails(); selectionInformation(); fields(); actionFields(); highlightFields();
    telemetryInformation();
    SetWindowTextW(projectFps_,session.drafts[5].c_str());
}
