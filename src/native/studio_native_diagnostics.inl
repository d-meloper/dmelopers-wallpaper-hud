// Included after Probe's declaration and shared controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

void Probe::telemetryInformation() {
    if (!studioValidationLive() || uiFrozen_ || !telemetryLabel_ || settingsTab_!=1) return;
    if (isolationEnabled_) {
        std::wostringstream out;
        out << L"드래그 분리 측정 · " << (isolationReady_ ? L"준비 완료" : L"준비 중…") << L"\r\n";
        if (isolatedMeasurement_) {
            const auto& m = *isolatedMeasurement_;
            out << L"HUD CPU: " << fixed(m.hudCpuPercent, 2) << L"% · " << fixed(m.hudCpuMs, 2)
                << L" ms / " << fixed(m.seconds, 3) << L" s" << (isolatedCanceled_ ? L" · 이동 취소" : L"")
                << L"\r\nDWM 전체 CPU: " << fixed(m.dwmCpuPercent, 2) << L"% (다른 앱 포함)"
                << L"\r\n측정 프로세스 CPU: " << fixed(m.monitorCpuPercent, 2) << L"% · PID " << m.monitorPid;
        } else out << L"이미지를 드래그한 뒤 구간 평균 CPU를 표시합니다.\r\n측정 중 검증창 숨김 · 내부 계측 정지";
        out << L"\r\n전체 논리 CPU 대비 · GPU 실행 시간은 측정하지 않음";
        SetWindowTextW(telemetryLabel_, out.str().c_str());
        SetWindowTextW(detailLabel_, L"");
        return;
    }
    DiagnosticScope uiTiming(&diagnostics_, DiagnosticTime::UiUpdate);
    ++telemetryUiUpdates_;
    const auto d = diagnostics_.snapshot();
    const auto& m = measurement_;
    const auto* gpuState = m.gpuDisabled ? L"비활성" : m.gpuWarmingUp ? L"표본 준비" :
        !m.gpuPercent.current ? L"수집 불가" : *m.gpuPercent.current == 0 ? L"유휴" : L"사용 중";
    std::wostringstream out;
    out << (d.enabled ? L"성능 · 현재 (평균) · 0.5초 갱신\r\n" : L"성능 · 계측 OFF · 표시값 유지\r\n")
        << L"CPU: " << metric(m.cpuPercent, L"%", 2, false) << L"\r\n"
        << L"GPU: " << gpuPercentText(m.gpuPercent.current) << L" ("
        << gpuPercentText(m.gpuPercent.average) << L") · HUD · " << gpuState << L"\r\n"
        << L"RAM: " << metric(m.workingSetMiB, L" MiB", 1, false) << L"\r\n"
        << L"VRAM: " << metric(m.gpuLocalMiB, L" MiB", 1, false);
    if (samplerFailed_ && !closing_) out << L"\r\n측정 중단";
    SetWindowTextW(telemetryLabel_, out.str().c_str());
    out.str(L"");
    out.clear();
    switch (activeDetail_) {
    case 0:
        out << L"CPU · HUD 프로세스 / 전체 논리 CPU 용량 대비\r\n"
            << L"유효 표본 " << m.cpuPercent.validSamples << L"개 · PID " << GetCurrentProcessId()
            << L"\r\n경과 " << fixed(m.elapsedSeconds) << L"s · 실제 간격 "
            << fixed(m.intervalSeconds, 3) << L"s · 측정 " << m.samples << L"회";
        break;
    case 1:
        out << L"GPU · HUD 프로세스의 가장 바쁜 엔진 · 원시 실행시간 기준\r\n"
            << L"상태 " << gpuState << L" · 활성 엔진 " << m.gpuActiveEngineCount << L"/" << m.gpuEngineCount
            << L" · 유효 표본 " << m.gpuPercent.validSamples << L"개"
            << L"\r\n최근 실행 " << fixed(m.gpuIntervalMs, 4) << L" ms · 프로세스 누적 "
            << fixed(m.gpuTotalMs, 4) << L" ms"
            << L"\r\n엔진 시간 합계 · PDH 0x" << std::hex << std::uppercase << m.gpuStatus << std::dec
            << L" · DWM 등 다른 프로세스 제외";
        break;
    case 2:
        out << L"RAM working set: " << metric(m.workingSetMiB, L" MiB")
            << L"\r\nPrivate commit: " << metric(m.privateMiB, L" MiB")
            << L"\r\n프로세스 핸들 " << fixed(m.handles, 0);
        break;
    case 3:
        out << L"VRAM/GPU local: " << metric(m.gpuLocalMiB, L" MiB")
            << L"\r\nGPU nonlocal: " << metric(m.gpuNonlocalMiB, L" MiB")
            << L"\r\nlocal 예산 " << fixed(m.gpuBudgetMiB) << L" MiB · UMA에서는 전용 VRAM과 다름";
        break;
    case 4: {
        const auto operation = [&](const wchar_t* name, DiagnosticEvent event, bool hasResult) {
            const auto i = static_cast<unsigned>(event);
            const auto& count = d.operations[i];
            out << name << L": 호출 " << count.calls << L" (" << fixed(rates_.calls[i], 1) << L"/s)";
            if (hasResult) out << L" · 성공 " << count.succeeded << L" (" << fixed(rates_.succeeded[i], 1) << L"/s)";
            out << L"\r\n";
        };
        operation(L"이미지 재그리기/EndDraw", DiagnosticEvent::ImageRedraw, true);
        operation(L"DrawBitmap", DiagnosticEvent::DrawBitmap, false);
        operation(L"Present", DiagnosticEvent::Present, true);
        operation(L"합성 Commit", DiagnosticEvent::Commit, true);
        out << L"API 횟수이며 GPU draw call/FPS가 아님 · 편집 모드 " << (editMode_ ? L"ON" : L"OFF")
            << L" · drag " << (input_.dragActive() ? L"ON" : L"OFF")
            << L" · capture " << (ownsSurface(GetCapture()) ? L"ON" : L"OFF");
        break;
    }
    case 5: {
        const auto scene = sceneCounts();
        out << L"현재 object " << scene.objects << L" · 표시 이미지 " << scene.visibleImages
            << L" · 렌더 HWND " << scene.renderWindows << L"\r\nD3D 장치 " << scene.d3dDevices
            << L" · swap chain " << scene.swapchains
            << L"\r\n공유 이미지 " << scene.imageAssets << L" · 아틀라스 페이지 " << scene.atlasPages
            << L" · CPU 이미지 " << fixed(double(scene.decodedBytes) / (1024 * 1024), 2) << L" MiB"
            << L"\r\n누적 자원 API 호출 / 성공";
        for (const auto& item : {std::pair{L"D3D 장치 생성", DiagnosticEvent::DeviceCreate},
                                std::pair{L"swap chain 생성", DiagnosticEvent::SwapchainCreate},
                                std::pair{L"ResizeBuffers", DiagnosticEvent::ResizeBuffers}}) {
            const auto& count = d.operations[static_cast<unsigned>(item.second)];
            out << L"\r\n" << item.first << L": " << count.calls << L" / " << count.succeeded;
        }
        break;
    }
    case 6: {
        out << L"경과 시간 ms · 최근 / 평균 / 최대 (작업 표본 수)";
        for (const auto& item : {std::pair{L"이미지 읽기·디코딩", DiagnosticTime::Decode},
                                std::pair{L"이미지 준비·제출", DiagnosticTime::PrepareSubmit},
                                std::pair{L"자원 조회", DiagnosticTime::ResourceQuery},
                                std::pair{L"계측 UI 갱신", DiagnosticTime::UiUpdate}}) {
            const auto& time = d.times[static_cast<unsigned>(item.second)];
            out << L"\r\n" << item.first << L": " << fixed(time.recentMs, 3) << L" / "
                << fixed(time.averageMs, 3) << L" / " << fixed(time.maximumMs, 3)
                << L" (" << time.samples << L")";
        }
        out << L"\r\nGPU 실행 시간/CPU 사용률이 아님 · UI 시간은 다음 갱신에 반영";
        break;
    }
    }
    SetWindowTextW(detailLabel_, out.str().c_str());
}

SceneCounts Probe::sceneCounts() const {
    auto value = renderer_ ? renderer_->resourceCounts() : SceneCounts{};
    value.objects = sceneManager_.objects().size();
    const auto world=worldTransforms();
    value.visibleImages=0;
    if (world) {
        for (auto index:sceneCache_.visibleOrder(sceneManager_.objects(),sceneManager_.graph(),screen_))
            if (sceneManager_.objects()[index].image()) ++value.visibleImages;
    }
    value.renderWindows = desktopSurfaces_.liveHostCount();
    return value;
}

void Probe::configureMeasurement(bool enabled, bool reset) {
    if (!studioValidationLive()) return;
    const auto generation = diagnostics_.configure(enabled, reset);
    if (telemetry_) {
        telemetry_->configure(generation, reset);
        if (enabled && renderer_) telemetry_->setAdapter(renderer_->memoryAdapter());
        samplerStopped_=!telemetry_->hasWorker();
    }
    samplerFailed_=false;
    if (reset) measurement_ = {};
    rateTracker_.reset();
    rates_ = {};
    if (enabled) rateTracker_.observe(diagnostics_.snapshot(), diagnosticSeconds());
    SendMessageW(measurementToggle_, BM_SETCHECK, enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(measurementToggle_, enabled ? L"계측 ON" : L"계측 OFF");
    telemetryInformation(); // explicit control action, never a periodic OFF refresh
}

void Probe::configureIsolation(bool enabled) {
    if (!studioValidationLive() || uiFrozen_ || closing_) return;
    if (!enabled && !isolationEnabled_) {
        isolationPendingEnable_=false;
        SendMessageW(isolationToggle_,BM_SETCHECK,BST_UNCHECKED,0);
        return;
    }
    if (enabled == isolationEnabled_) return;
    if (enabled && monitorStopping_) {
        isolationPendingEnable_=true;
        SendMessageW(isolationToggle_,BM_SETCHECK,BST_CHECKED,0);
        status(L"이전 분리 측정 종료 후 다시 시작합니다…");
        return;
    }
    if (enabled && action_.pending()) {
        SendMessageW(isolationToggle_, BM_SETCHECK, BST_UNCHECKED, 0);
        status(L"실행 요청 처리가 끝난 뒤 분리 측정을 시작하세요.");
        return;
    }
    if (enabled && (!hasSelection() || !selected().image() || !editMode_ || loading_)) {
        SendMessageW(isolationToggle_, BM_SETCHECK, BST_UNCHECKED, 0);
        status(L"이미지 준비와 편집 모드가 필요합니다.");
        return;
    }
    if (enabled) {
        restoreMeasurement_ = DiagnosticsStore::active(diagnostics_.token());
        try {
            if (!monitor_) {
                monitor_ = std::make_unique<DragMonitor>(controls_, monitorReady, monitorResult, monitorStopped);
                monitorStopped_ = false;
                monitorReady_ = false;
            }
        } catch (...) {
            SendMessageW(isolationToggle_, BM_SETCHECK, BST_UNCHECKED, 0);
            status(L"별도 측정 프로세스를 시작하지 못했습니다. CPU: ---");
            return;
        }
        isolationEnabled_ = true;
        isolationReady_ = false;
        isolatedMeasurement_.reset();
        configureMeasurement(false, false);
        status(L"분리 측정 준비 중… 내부 자원 조회가 끝나기를 기다립니다.");
    } else {
        isolationEnabled_ = false;
        isolationReady_ = false;
        isolationPendingEnable_=false;
        if (monitor_ && !monitorStopping_) { monitorStopping_=true; monitor_->stop(); }
        configureMeasurement(restoreMeasurement_, false);
        status(L"분리 측정 종료 · 이전 계측 ON/OFF 상태를 복원했습니다.");
    }
    SendMessageW(isolationToggle_, BM_SETCHECK, enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    for (auto window : {measurementToggle_, resetStatistics_})
        EnableWindow(window, !enabled);
    for (auto window : detailToggles_) EnableWindow(window, !enabled);
    fields();
    isolationReadiness();
    telemetryInformation();
}

void Probe::isolationReadiness() {
    if (closing_ || !isolationEnabled_ || isolationReady_ || !monitorReady_ || !telemetry_ || !samplerStopped_ ||
        telemetry_->settledGeneration() != diagnostics_.token() ||
        DiagnosticsStore::active(diagnostics_.token()) || (state_ && !state_->idle())) return;
    isolationReady_ = true;
    status(L"분리 측정 준비 완료 · 드래그 중 검증창을 숨기고, 끝나면 구간 평균 CPU를 표시합니다.");
    telemetryInformation();
}

bool Probe::beginIsolatedDrag() {
    if (!isolationEnabled_) return true;
    if (!isolationReady_ || uiFrozen_ || !monitor_ || monitorStopped_) return false;
    restoreVisible_ = IsWindowVisible(controls_) != FALSE;
    uiFrozen_ = true; // guard every debug UI entry before hiding / focus messages
    isolationFinishing_ = false;
    isolatedCanceled_ = false;
    ShowWindow(controls_, SW_HIDE);
    monitor_->begin(++isolatedSequence_); // helper's baseline is taken after UI work
    return true;
}

void Probe::endIsolatedDrag(bool canceled) {
    if (!uiFrozen_ || isolationFinishing_) return;
    isolatedCanceled_ = canceled;
    isolationFinishing_ = true;
    monitor_->end(); // restore only after helper has read the final CPU times
}

void Probe::restoreIsolationUi() {
    uiFrozen_ = false;
    isolationFinishing_ = false;
    if (closing_) return;
    if (!editMode_ && isolationEnabled_) configureIsolation(false);
    if (deferredLayout_) { deferredLayout_ = false; layout(); resizeForDetails(); }
    selectionInformation();
    fields();
    information();
    telemetryInformation();
    if (restoreVisible_ && studioValidationLive()) ShowWindow(controls_, SW_SHOWNOACTIVATE);
    restoreVisible_ = false;
    if (stateDirty_) queueStateSave();
}
