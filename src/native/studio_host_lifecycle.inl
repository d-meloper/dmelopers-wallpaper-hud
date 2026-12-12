// Included after Probe and common controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

void Probe::prepareStudioLaunch() {
    if (!devResumeFile_.empty()) devResume_=loadDevSession(devResumeFile_);
    if (!smokeImage_.empty()) {
        // This fixture measures imageWindow_ bounds and performance controls.
        // Keep it explicit when normal scene defaults or tabs change.
        auto initial=selected().object; initial.position=ObjectPosition::Normal;
        sceneManager_.setTransform(selected().id,std::move(initial));
        settingsTab_=1;
    }
}

void Probe::positionStudioController() {
    RECT client{0,0,px(720),px(controllerHeight_)};
    const auto style = static_cast<DWORD>(GetWindowLongPtrW(controls_, GWL_STYLE));
    AdjustWindowRectExForDpi(&client, style, FALSE, WS_EX_CONTROLPARENT, uiDpi_);
    SetWindowPos(controls_, nullptr, screen_.pixels.left + px(32), screen_.pixels.top + px(32),
                  client.right - client.left, client.bottom - client.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

void Probe::startStudioTelemetry() {
    if (!studioValidationLive() || telemetry_) return;
    telemetry_ = std::make_unique<TelemetrySampler>(controls_, telemetryReady, telemetryStopped, disableGpuMetrics_, &diagnostics_);
}

void Probe::openStudioValidation() {
    if (closing_ || closeRequested_ || libraryClosing_) return;
    if (!studioValidationOpen_) {
        studioValidationOpen_=true;
        if (!settingsTabs_) {
            createControls();
            positionStudioController();
        }
        startStudioTelemetry();
        if (loader_) loader_->setDiagnostics(hostDiagnostics());
        if (renderer_) connectStudioRendererDiagnostics();
        if (libraryService_) libraryService_->setStudioPanelProjection(true);
        studioWorkspaceDirty_.reset();
        TabCtrl_SetCurSel(settingsTabs_,studioTabPosition(settingsTab_));
        refreshStudioFpsField(committedFps());
        if (auto resume=std::exchange(pendingStudioValidationResume_,std::nullopt)) restoreStudioValidationPreferences(*resume);
        information(); telemetryInformation(); fields();
        updateSettings(false);
        requestLibrarySnapshot(true);
    }
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) return;
#endif
    ShowWindow(controls_,IsIconic(controls_)?SW_RESTORE:SW_SHOW);
    SetForegroundWindow(controls_);
}

void Probe::hideStudioValidation() {
    if (!studioValidationOpen_) return;
    restoreVisible_=false;
    if (uiFrozen_) {
        cancelDrag();
        uiFrozen_=false;
        isolationFinishing_=false;
    }
    if (isolationEnabled_ || isolationPendingEnable_) {
        restoreMeasurement_=false;
        configureIsolation(false);
    }
    configureMeasurement(false,false);
    closeStudioEditors();
    studioValidationOpen_=false;
    if (loader_) loader_->setDiagnostics(hostDiagnostics());
    if (renderer_) connectStudioRendererDiagnostics();
    if (libraryService_) libraryService_->setStudioPanelProjection(false);
    if (const auto workspace=libraryModel_.find("studioWorkspace");workspace!=libraryModel_.end()) omitStudioPanelDetails(*workspace);
    studioWorkspaceDirty_.reset();
    const bool clearProjectSelection=std::exchange(showProjectTreeSelection_,false);
    ShowWindow(controls_,SW_HIDE);
    if (clearProjectSelection) queueSelectionRefresh();
}

void Probe::showStudioController(int show) {
        if (devResume_) SetWindowPos(controls_,nullptr,devResume_->position.x,devResume_->position.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
        if (!isolatedDesktopForTests_)
#endif
        ShowWindow(controls_,devResume_ && devResume_->minimized?SW_SHOWMINNOACTIVE:show);
}

void Probe::startStudioSmokeLoad() {
        // Exercise configuration changes while the provider may still be
        // initializing. Old-generation startup/query completions cannot publish.
        configureMeasurement(false, false);
        configureMeasurement(true, true);
        configureMeasurement(true, true);
        load(smokeImage_);
}

bool Probe::routeStudioMessage(MSG& message) {
        const bool livePanels=studioValidationLive();
        if (livePanels && (textEditor_.routeMessage(message) || imageEditor_.routeMessage(message) ||
            projectStatus_.routeMessage(message) || nativeFields_.routeMessage(message))) return true;
        const auto history=edit_mode::historyShortcut(message,editModeShortcutKeys());
        if (history && IsWindowEnabled(controls_) &&
            (message.hwnd==desktopSurfaces_.selectionWindow()?editingMode() && GetForegroundWindow()==message.hwnd:
                ownsSurface(message.hwnd) || (livePanels && (message.hwnd==controls_ || IsChild(controls_,message.hwnd))))) {
            wchar_t kind[64]{}; GetClassNameW(message.hwnd,kind,64);
            const auto style=GetWindowLongPtrW(message.hwnd,GWL_STYLE);
            const bool textInput=(!_wcsicmp(kind,L"EDIT") && !(style&ES_READONLY)) ||
                (!_wcsicmp(kind,L"COMBOBOX") && (style&CBS_DROPDOWNLIST)!=CBS_DROPDOWNLIST);
            // Editable fields retain their native text/IME undo. Scene history
            // gets one request per press, before dialog navigation/WM_CHAR.
            if (!textInput) {
                if (!edit_mode::repeatedShortcutKey(message))
                    requestSceneHistory(*history==edit_mode::HistoryDirection::Redo);
                return true;
            }
        }
        // Route Enter before dialog navigation can activate another row's
        // default button. Numpad Enter uses VK_RETURN as well.
        if (livePanels && message.message==WM_KEYDOWN && message.wParam==VK_RETURN && GetParent(message.hwnd)==controls_) {
            if (const auto command=inputApplyCommand(GetDlgCtrlID(message.hwnd))) {
                SendMessageW(controls_,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
                return true;
            }
        }
        return (livePanels?!ownsSurface(message.hwnd):message.hwnd==controls_ || IsChild(controls_,message.hwnd)) &&
            IsDialogMessageW(controls_,&message);
}

void Probe::closeStudioEditors() {
    textEditor_.close();refreshTextEditor();
    imageEditor_.close();refreshImageEditor();
}

void Probe::stopHostWorkers() {
    ProjectSystem::stopWorkers(loader_.get(),telemetry_.get(),monitor_.get(),action_,state_.get());
    samplerStopped_=!telemetry_ || !telemetry_->hasWorker();
}

bool Probe::hostWorkersStopped() const {
    return ProjectSystem::workersStopped(loader_.get(),loaderStopped_,telemetry_.get(),samplerStopped_,
        monitor_.get(),monitorStopped_,action_,state_.get(),stateStopped_);
}

// Both acknowledgement messages precede HWND destruction; release joins only
// completed owners and releases their shared adapter references.
void Probe::releaseHostWorkers() {
    ProjectSystem::releaseWorkers(loader_,telemetry_,monitor_,action_,state_);
}

void Probe::releaseStudioFonts() {
    if (font_) { DeleteObject(font_); font_ = nullptr; }
    if (headingFont_) { DeleteObject(headingFont_); headingFont_=nullptr; }
}

LRESULT Probe::handleHostSmokeTimer(WPARAM timer) {
    return handleStudioSmokeTimer(timer);
}

DiagnosticsStore* Probe::hostDiagnostics() {
    return studioValidationLive()?&diagnostics_:nullptr;
}

void Probe::connectStudioRendererDiagnostics() {
    renderer_->setDiagnostics(hostDiagnostics());
    if (telemetry_ && studioValidationLive()) telemetry_->setAdapter(renderer_->memoryAdapter());
}

