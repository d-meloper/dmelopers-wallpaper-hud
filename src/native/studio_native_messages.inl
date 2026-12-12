// Included after Probe and common controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

std::optional<LRESULT> Probe::studioControlQuery(UINT message,WPARAM,LPARAM) {
    if (message==devProtocolQuery) return devControlProtocol;
    if (message==devReadyQuery) return !uiWorkDepth_ && !input_.contextMenuOpen() && stateReady_ && !restoring_ && !loading_ && !closing_ && !closeRequested_;
    if (message==WM_COPYDATA && uiWorkDepth_) return 0;
    return std::nullopt;
}

std::optional<LRESULT> Probe::studioControlMessage(UINT message,WPARAM wp,LPARAM lp) {
    switch (message) {
    case devShutdownRequest:
        if (!wp && !lp && !closing_ && !closeRequested_ && !input_.contextMenuOpen() && IsWindowEnabled(controls_)) close();
        return 0;
    case ProjectStatusPanel::labelRefreshMessage:
        if (!studioValidationLive()) return 0;
        projectStatusDirty_=true; refreshProjectStatus(); return 0;
    case WM_NOTIFY:
        if (!studioValidationLive()) return 0;
        if (assetQuickPanel_.notify(reinterpret_cast<const NMHDR*>(lp))) return 0;
        if (assetSceneActive())
            if (const auto result=projectStatus_.notify(reinterpret_cast<const NMHDR*>(lp),sceneManager_.objects(),sceneManager_.graph(),workspaceSceneId_,workspaceGeneration_,workspaceEpoch_)) return *result;
        if (const auto event=reinterpret_cast<const NMHDR*>(lp);event && event->hwndFrom==settingsTabs_ && event->code==TCN_SELCHANGE && !closing_ && !restoring_ && !closeRequested_)
            setSettingsTab(studioTabAtPosition(TabCtrl_GetCurSel(settingsTabs_)));
        return 0;
    case WM_COPYDATA: return reloadDevelopment(reinterpret_cast<const COPYDATASTRUCT*>(lp));
    case WM_CTLCOLOREDIT:
        if (studioValidationLive() && nativeFields_.invalid(reinterpret_cast<HWND>(lp))) {
            SetTextColor(reinterpret_cast<HDC>(wp),RGB(180,30,30));
            SetBkColor(reinterpret_cast<HDC>(wp),GetSysColor(COLOR_WINDOW));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        return DefWindowProcW(controls_,message,wp,lp);
    case WM_COMMAND:
        if (!studioValidationLive()) {
            if (LOWORD(wp)==libraryOpenId && HIWORD(wp)==BN_CLICKED) openSettings();
            return 0;
        }
        if (HIWORD(wp)==BN_CLICKED && assetSceneActive() && projectStatus_.command(LOWORD(wp))) return 0;
        if (restoring_ || closeRequested_) return 0;
        if (closing_ || (uiFrozen_ && LOWORD(wp)!=IDCANCEL)) return 0;
        if (isolationEnabled_ && LOWORD(wp)!=isolationId && LOWORD(wp)!=IDCANCEL) return 0;
        if (particlePanel_.command(LOWORD(wp),HIWORD(wp))) return 0;
        if (assetSceneActive() && projectStatus_.fontSelectionCommand(LOWORD(wp),HIWORD(wp))) return 0;
        if (LOWORD(wp) >= detailId && LOWORD(wp) < detailId + detailCount && HIWORD(wp) == BN_CLICKED) {
            const auto selected = static_cast<int>(LOWORD(wp)) - detailId;
            activeDetail_ = activeDetail_ == selected ? -1 : selected;
            for (int i = 0; i < detailCount; ++i)
                SendMessageW(detailToggles_[i], BM_SETCHECK,
                             i == activeDetail_ ? BST_CHECKED : BST_UNCHECKED, 0);
            layout();
            resizeForDetails();
            telemetryInformation();
            return 0;
        }
        if (assetQuickPanel_.command(LOWORD(wp),HIWORD(wp),
            [this](nlohmann::json intent) { settingsCommand(std::move(intent)); },
            [this](const std::string& scriptId,const FieldTarget& target) { openAssetScriptFile(scriptId,target); })) return 0;
        if (hudPackQuickPanel_.command(LOWORD(wp),HIWORD(wp),[this](nlohmann::json intent) { settingsCommand(std::move(intent)); },
            [this](const std::string& id,const FieldTarget& target) {selectInstance(id,target);} )) return 0;
        switch (LOWORD(wp)) {
        case historyUndoId: requestSceneHistory(false); break;
        case historyRedoId: requestSceneHistory(true); break;
        case refreshAssetResourcesId: refreshCurrentAssetResources(); break;
        case libraryOpenId: openSettings(); break;
        case isolationId:
            configureIsolation(SendMessageW(isolationToggle_, BM_GETCHECK, 0, 0) == BST_CHECKED);
            break;
        case measurementId:
            configureMeasurement(SendMessageW(measurementToggle_, BM_GETCHECK, 0, 0) == BST_CHECKED, false);
            break;
        case resetStatisticsId: configureMeasurement(true, true); break;
        case projectFpsApplyId: applyProjectFps(); break;
        case IDOK: {
            const auto focused=GetFocus();
            nativeFields_.commit(focused);
            break;
        }
        case IDCANCEL:
            if (!editMode_) cancelDrag();
            break;
        }
        return 0;
    case telemetryReady:
        if (telemetry_) {
            if (auto next = telemetry_->take(); next && next->generation == diagnostics_.token() &&
                DiagnosticsStore::active(next->generation)) {
                measurement_ = std::move(*next);
                rates_ = rateTracker_.observe(diagnostics_.snapshot(), diagnosticSeconds());
                if (!closing_) telemetryInformation();
            }
        }
        isolationReadiness();
        return 0;
    case monitorReady:
        if (monitor_ && !monitorStopping_) { monitorReady_ = true; isolationReadiness(); }
        return 0;
    case monitorResult:
        if (monitor_) {
            auto result = monitor_->take();
            if (result && result->sequence == isolatedSequence_ && isolationFinishing_) {
                isolatedMeasurement_ = std::move(result);
                restoreIsolationUi();
            }
        }
        return 0;
    case monitorStopped:
    {
        const bool expected=monitorStopping_ || closing_ || !monitor_;
        monitorStopped_ = true;
        monitorReady_ = false;
        if (!closing_) {
            if (!expected) {
                cancelDrag();
                restoreIsolationUi();
                configureIsolation(false);
            }
            monitor_.reset();
            monitorStopping_=false;
            if (isolationPendingEnable_) {
                isolationPendingEnable_=false;
                configureIsolation(true);
            } else fields();
            if (!expected) status(L"별도 측정 프로세스가 중단되었습니다. CPU: ---");
        }
        finishClose();
        return 0;
    }
    case telemetryStopped:
    {
        const auto result=telemetry_?telemetry_->acknowledgeStopped():TelemetrySampler::StopResult::Stopped;
        samplerStopped_=!telemetry_ || !telemetry_->hasWorker();
        if (!closing_) {
            if (result==TelemetrySampler::StopResult::Failed) {
                if (isolationEnabled_) {
                    cancelDrag();
                    restoreIsolationUi();
                    configureIsolation(false);
                }
                configureMeasurement(false,false);
                samplerFailed_=true;
                for (auto* reading : {&measurement_.cpuPercent, &measurement_.gpuPercent,
                     &measurement_.workingSetMiB, &measurement_.privateMiB,
                     &measurement_.gpuLocalMiB, &measurement_.gpuNonlocalMiB}) reading->current.reset();
                measurement_.handles.reset();
                measurement_.gpuBudgetMiB.reset();
                measurement_.gpuIntervalMs.reset();
                measurement_.gpuTotalMs.reset();
                measurement_.gpuEngineCount = 0;
                measurement_.gpuActiveEngineCount = 0;
                measurement_.gpuWarmingUp = false;
                status(L"내부 계측이 중단되었습니다. CPU: ---");
                telemetryInformation();
            } else {
                samplerFailed_=false;
                isolationReadiness();
            }
        }
        finishClose();
        return 0;
    }
    }
    return std::nullopt;
}

bool Probe::studioHasSelection() const {
    return studioValidationLive() && !projectStatus_.selectedObjectIds().empty();
}

