// Included after Probe's declaration and shared controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

// Stored settingsTab values remain stable; only the visible tab order changes.
constexpr int studioTabPosition(unsigned tab) {
    constexpr int positions[]{0,3,1,2,4};
    return tab<5?positions[tab]:0;
}
constexpr unsigned studioTabAtPosition(int position) {
    constexpr unsigned tabs[]{0,2,3,1,4};
    return position>=0 && position<5?tabs[position]:0;
}

HWND Probe::child(const wchar_t* kind, const wchar_t* label, DWORD style, int id) {
    const auto window = CreateWindowExW(kind == std::wstring(L"EDIT") ? WS_EX_CLIENTEDGE : 0,
        kind, label, WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, controls_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    if (!window) throw HRESULT_FROM_WIN32(GetLastError());
    children_.push_back(window);
    return window;
}

void Probe::createControls() {
    INITCOMMONCONTROLSEX common{sizeof(common),ICC_TAB_CLASSES|ICC_TREEVIEW_CLASSES};
    if (!InitCommonControlsEx(&common)) throw HRESULT_FROM_WIN32(GetLastError());
    libraryOpen_=child(L"BUTTON",L"앱 환경 설정…",WS_TABSTOP|BS_PUSHBUTTON,libraryOpenId);
    settingsTabs_=child(WC_TABCONTROLW,L"",WS_TABSTOP|TCS_HOTTRACK,settingsTabsId);
    TCITEMW tab{TCIF_TEXT};
    tab.pszText=const_cast<wchar_t*>(L"에셋 장면"); TabCtrl_InsertItem(settingsTabs_,0,&tab);
    tab.pszText=const_cast<wchar_t*>(L"에셋"); TabCtrl_InsertItem(settingsTabs_,1,&tab);
    tab.pszText=const_cast<wchar_t*>(L"프리셋"); TabCtrl_InsertItem(settingsTabs_,2,&tab);
    tab.pszText=const_cast<wchar_t*>(L"환경 설정"); TabCtrl_InsertItem(settingsTabs_,3,&tab);
    tab.pszText=const_cast<wchar_t*>(L"파티클"); TabCtrl_InsertItem(settingsTabs_,4,&tab);
    particlePanel_.create([this](const wchar_t* type,const wchar_t* label,DWORD style,int id) { return child(type,label,style,id); });
    particlePanel_.setHandler([this](const StudioParticlePanel::Request& request) { particlePanelCommand(request); });
    assetQuickPanel_.create([this](const wchar_t* type,const wchar_t* label,DWORD style,int id) { return child(type,label,style,id); });
    assetQuickPanel_.setSubmitHandler([this](nlohmann::json intent) { settingsCommand(std::move(intent)); });
    hudPackQuickPanel_.create([this](const wchar_t* type,const wchar_t* label,DWORD style,int id) { return child(type,label,style,id); });
    projectStatus_.create([this](const wchar_t* type,const wchar_t* label,DWORD style,int id) { return child(type,label,style,id); });
    projectStatus_.setIndicatorBarUnavailable([this](ObjectId id) { return indicatorBarUnavailable(id); });
    projectStatus_.setEditHandler([this](const ProjectEditRequest& request,const std::string& scene,std::uint64_t generation) {
        ProjectEditResult result;
        if (scene!=workspaceSceneId_ || generation>workspaceGeneration_)
            result={HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),ProjectEditPhase::Rejected,false,
                L"장면이 변경되었습니다. Esc 후 값을 다시 여세요."};
        else if (!assetSceneActive()) result={E_ACCESSDENIED,ProjectEditPhase::Rejected,false,
            L"에셋 장면은 현재 에셋을 열었을 때만 편집할 수 있습니다."};
        else result=applyProjectEdit(request);
        if (projectPanelReceipt_) consumeProjectCompletion(*projectPanelReceipt_);
        projectPanelReceipt_=result.receipt.operation?std::optional(result.receipt):std::nullopt;
        projectStatusDirty_=true; refreshProjectStatus();
        return result;
    });
    projectStatus_.setParticlePlaybackOptions([this](ObjectId id) {
        std::vector<std::pair<std::string,std::wstring>> result;
        try {
            const auto scope=assetParticleContext(workspaceLibraryMetadata_,id);
            for (const auto& definition:sceneManager_.particleDefinitions())
                if (particleDefinitionInScope(definition,scope)) result.emplace_back(definition.id,definition.name);
        } catch (...) {}
        return result;
    });
    projectStatus_.setObjectHandler([this](ProjectStatusPanel::ObjectAction action,const FieldTarget& target) {
        if (!assetSceneActive()) return;
        if (action==ProjectStatusPanel::ObjectAction::Add) showProjectObjectMenu(target);
        else removeProjectObject(target);
    });
    projectStatus_.setTextHandler([this](ProjectStatusPanel::TextAction action,const FieldTarget& target) {
        if (!assetSceneActive()) return;
        cancelProjectPreviews();
        const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& object){return object.id==target.objectId;});
        if (found==sceneManager_.objects().end()) return;
        std::optional<TextComponent> next;
        if (action==ProjectStatusPanel::TextAction::Edit) {
            next=found->basic.text.value_or(TextComponent{});
            if (!found->basic.text && found->basic.childSize) {
                next->sizeMode=TextSizeMode::Fixed;
                next->width=found->object.width;
                next->height=found->object.height;
            }
        }
        const auto result=applyProjectEdit(ProjectEditRequest{{target.objectId},ProjectSetText{next},target});
        if (FAILED(result.code)) status(result.message);
        else if (action==ProjectStatusPanel::TextAction::Edit) openTextEditor();
    });
    projectStatus_.setImageHandler([this](const FieldTarget& target) {
        if (!assetSceneActive()) return;
        openImageEditor(target);
    });
    projectStatus_.setImageSourceHandler([this](const std::set<ObjectId>& targets,const FieldTarget& target,HWND owner)->FieldCommitResult {
        const auto result=chooseAssetImageSource(targets,target,owner);
        return {result.code,result.message};
    });
    projectStatus_.setRefreshHandler([this](const FieldTarget& target) {
        if (!assetSceneActive()) return;
        if (closing_ || restoring_ || !stateReady_ || target.sceneId!=workspaceSceneId_ ||
            target.epoch!=workspaceEpoch_ || target.generation>workspaceGeneration_) return;
        if (!sceneManager_.find(target.objectId)) return;
        sceneManager_.refreshRuntimeObject(clock_,target.objectId,std::chrono::steady_clock::now());
        if (const auto found=indicatorBarSamples_.find(target.objectId);found!=indicatorBarSamples_.end()) {
            found->second.attempted=false;
            found->second.pending=false;
        }
        sceneCache_.invalidateObject(target.objectId);
        if (synchronizeScene()) { refreshProjectStatus();status(L"선택 객체의 갱신을 요청했습니다."); }
    });
    projectStatus_.setSelectionHandler([this] { showProjectTreeSelection_=true; followImageEditorSelection(); synchronizeSelection(); });
    screenLabel_=child(L"STATIC",L"",SS_LEFT);
    projectFpsLabel_=child(L"STATIC",L"애니메이션 FPS",SS_LEFT);
    projectFps_=child(L"EDIT",L"60",WS_TABSTOP|ES_AUTOHSCROLL,projectFpsId);
    projectFpsApply_=child(L"BUTTON",L"FPS 적용",WS_TABSTOP|BS_PUSHBUTTON,projectFpsApplyId);
    statusLabel_ = child(L"STATIC", L"", SS_LEFT);
    const auto developmentVersion=L"개발 버전: "+libraryWide(buildInfo::id);
    buildVersionLabel_=child(L"STATIC",developmentVersion.c_str(),SS_LEFT|SS_NOPREFIX);
    historyUndo_=child(L"BUTTON",L"Undo",WS_TABSTOP|BS_PUSHBUTTON,historyUndoId);
    historyRedo_=child(L"BUTTON",L"Redo",WS_TABSTOP|BS_PUSHBUTTON,historyRedoId);
    refreshAssetResources_=child(L"BUTTON",L"리소스 새로고침",WS_TABSTOP|BS_PUSHBUTTON,refreshAssetResourcesId);
    EnableWindow(refreshAssetResources_,FALSE);
    EnableWindow(historyUndo_,FALSE); EnableWindow(historyRedo_,FALSE);
    telemetryLabel_ = child(L"STATIC", L"", SS_LEFT);
    detailCaption_ = child(L"STATIC", L"상세", SS_LEFT);
    measurementToggle_ = child(L"BUTTON", L"계측 OFF", WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, measurementId);
    SendMessageW(measurementToggle_, BM_SETCHECK, BST_UNCHECKED, 0);
    resetStatistics_ = child(L"BUTTON", L"성능 초기화", WS_TABSTOP | BS_PUSHBUTTON, resetStatisticsId);
    isolationToggle_ = child(L"BUTTON", L"드래그 분리 측정", WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, isolationId);
    constexpr std::array<const wchar_t*, detailCount> detailNames{
        L"CPU 상세", L"GPU 상세", L"RAM 상세", L"VRAM 상세", L"렌더링·입력", L"장면·자원", L"작업·계측 시간"};
    for (int i = 0; i < detailCount; ++i)
        detailToggles_[i] = child(L"BUTTON", detailNames[i],
            WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, detailId + i);
    detailLabel_ = child(L"STATIC", L"", SS_LEFT);
    constexpr std::array<const wchar_t*,2> environmentNames{L"일반",L"성능 측정"};
    for (unsigned index=0;index<environmentNames.size();++index) {
        environmentTitles_[index]=child(L"STATIC",environmentNames[index],SS_LEFT);
        environmentLines_[index]=child(L"STATIC",L"",SS_ETCHEDHORZ);
    }
    environmentControls_={projectFpsLabel_,projectFps_,projectFpsApply_,screenLabel_,telemetryLabel_,measurementToggle_,resetStatistics_,isolationToggle_,
        detailCaption_,detailLabel_};
    for (const auto& array:{environmentTitles_,environmentLines_}) environmentControls_.insert(environmentControls_.end(),array.begin(),array.end());
    environmentControls_.insert(environmentControls_.end(),detailToggles_.begin(),detailToggles_.end());
    if (studioValidationLive()) bindNativeFields();
    layout(true); information(); fields(); highlightFields();
}

void Probe::layout(bool controllerGeometry) {
    if (!settingsTabs_ || (!controllerGeometry && !studioValidationLive())) return;
    if (uiFrozen_) { deferredLayout_ = true; return; }
    uiDpi_ = GetDpiForWindow(controls_);
    const auto nextFont = CreateFontW(-MulDiv(10, static_cast<int>(uiDpi_), 72), 0, 0, 0,
        FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (nextFont) {
        for (auto window : children_) SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(nextFont), TRUE);
        if (font_) DeleteObject(font_);
        font_ = nextFont;
    }
    const auto nextHeadingFont=CreateFontW(-MulDiv(10,static_cast<int>(uiDpi_),72),0,0,0,
        FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    if (nextHeadingFont) {
        for (auto window:environmentTitles_) SendMessageW(window,WM_SETFONT,reinterpret_cast<WPARAM>(nextHeadingFont),TRUE);
        if (headingFont_) DeleteObject(headingFont_);
        headingFont_=nextHeadingFont;
    }
    auto move=[this](HWND window,int x,int y,int width,int height) {
        MoveWindow(window,px(x),px(y),px(width),px(height),TRUE);
    };
    const auto tab=settingsTab_;
    const bool projectPage=tab==0;
    const bool environmentPage=tab==1;
    const bool assetPage=tab==2;
    const bool presetPage=tab==3;
    const auto show=[](HWND window,bool visible) { ShowWindow(window,visible?SW_SHOWNA:SW_HIDE); };
    for (auto window:projectStatus_.controls) show(window,projectPage);
    projectStatus_.setVisible(projectPage);
    for (auto window:environmentControls_) show(window,environmentPage);
    assetQuickPanel_.setVisible(assetPage);
    hudPackQuickPanel_.setVisible(presetPage);
    particlePanel_.setVisible(tab==4);
    move(settingsTabs_,16,12,488,32); move(libraryOpen_,514,12,190,30);
    projectStatus_.layout(move);
    assetQuickPanel_.layout(move);
    hudPackQuickPanel_.layout(move);
    particlePanel_.layout(move);
    constexpr std::array<int,2> environmentRows{58,176};
    for (unsigned index=0;index<environmentRows.size();++index) {
        move(environmentTitles_[index],16,environmentRows[index],148,22);
        move(environmentLines_[index],180,environmentRows[index]+9,524,2);
    }
    move(projectFpsLabel_,168,89,96,22); move(projectFps_,264,84,72,28);
    move(projectFpsApply_,346,84,90,28); move(screenLabel_,16,124,688,36);
    move(telemetryLabel_,16,204,688,104);
    move(measurementToggle_,16,318,140,30); move(resetStatistics_,168,318,140,30);
    move(isolationToggle_,328,318,230,30); move(detailCaption_,16,374,44,24);
    for (int i = 0; i < detailCount; ++i)
        move(detailToggles_[i],64+(i%4)*160,368+(i/4)*34,144,28);
    move(detailLabel_,16,442,688,132); show(detailLabel_,environmentPage && activeDetail_>=0);
    const int statusY=projectPage?534:environmentPage?(activeDetail_<0?444:590):tab==4?particlePanel_.bottom()+8:560;
    const int statusHeight=tab==4?48:68;
    move(statusLabel_,16,statusY,688,statusHeight);
    move(buildVersionLabel_,16,statusY+statusHeight+8,300,20);
    move(refreshAssetResources_,328,statusY+statusHeight+4,148,28);
    move(historyUndo_,488,statusY+statusHeight+4,100,28); move(historyRedo_,600,statusY+statusHeight+4,104,28);
    ShowWindow(projectFpsApply_,SW_HIDE);
    controllerHeight_=statusY+statusHeight+44;
}

void Probe::resizeForDetails(bool controllerGeometry) {
    if (!settingsTabs_ || (!controllerGeometry && !studioValidationLive())) return;
    if (uiFrozen_) { deferredLayout_ = true; return; }
    RECT client{0,0,px(720),px(controllerHeight_)};
    const auto style = static_cast<DWORD>(GetWindowLongPtrW(controls_, GWL_STYLE));
    const auto extended = static_cast<DWORD>(GetWindowLongPtrW(controls_, GWL_EXSTYLE));
    AdjustWindowRectExForDpi(&client, style, FALSE, extended, uiDpi_);
    SetWindowPos(controls_, nullptr, 0, 0, client.right - client.left,
                 client.bottom - client.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Probe::setSettingsTab(unsigned tab,bool save) {
    if (tab>4 || !studioValidationLive()) return;
    if (tab==0 && !assetSceneActive()) {
        TabCtrl_SetCurSel(settingsTabs_,studioTabPosition(settingsTab_));
        status(L"에셋을 열면 에셋 장면을 편집할 수 있습니다.");
        return;
    }
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    projectStatusDirty_=true;
    cancelDrag(); settingsTab_=tab; TabCtrl_SetCurSel(settingsTabs_,studioTabPosition(tab));
    if (tab==2 || tab==3) requestLibrarySnapshot(true);
    layout(); resizeForDetails(); information(); telemetryInformation(); updateSettings(); refreshParticlePanel();
    RedrawWindow(controls_,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
    if (save) saveState();
    
    synchronizeSelection();
}

void Probe::information() {
    if (!studioValidationLive() || uiFrozen_ || !screenLabel_) return;
    const auto description = L"주 모니터 · 좌하단 (0,0) · X → / Y ↑\r\n" +
        number(screen_.width()) + L" × " + number(screen_.height()) + L" 기준 DIP  |  " +
        std::to_wstring(screen_.pixels.width()) + L" × " + std::to_wstring(screen_.pixels.height()) +
        L" px  |  " + number(screen_.dpi) + L" DPI  |  자동 " + number(screen_.layoutScale*100) + L"%";
    SetWindowTextW(screenLabel_, description.c_str());
    std::wstring graphics = renderer_ ? renderer_->description() : L"이미지 선택 시 GPU 경로를 초기화합니다.";
    refreshProjectStatus();
    auto value=settingsTab_==1?statusText_+L"\r\n"+graphics:statusText_;
    const auto resourceDiagnostics=libraryModel_.find("assetResourceDiagnostics");
    if (resourceDiagnostics!=libraryModel_.end() && resourceDiagnostics->is_array()) {
        const auto missing=std::count_if(resourceDiagnostics->begin(),resourceDiagnostics->end(),[](const auto& entry) {
            return entry.is_object() && entry.value("kind",std::string{})=="asset-resource-missing";
        });
        if (missing) value=L"원본 리소스 "+std::to_wstring(missing)+
            L"개 누락 · 이미지 대체 표시 / 음원 제외·무음\r\n"+value;
    }
    SetWindowTextW(statusLabel_, value.c_str());
}

void Probe::refreshHistoryButtons() {
    if (!studioValidationLive() || !historyUndo_ || !historyRedo_) return;
    const auto history=sceneHistoryModel();
    EnableWindow(historyUndo_,history.at("canUndo").get<bool>());
    EnableWindow(historyRedo_,history.at("canRedo").get<bool>());
    if (refreshAssetResources_) EnableWindow(refreshAssetResources_,canRefreshAssetResources());
}
bool Probe::canRefreshAssetResources() const {
    return assetSceneActive() && libraryInitialized_ && stateReady_ && stateWritable_ &&
        !closing_ && !closeRequested_ && !restoring_ && !loading_ && !libraryBusy_ &&
        !isolationEnabled_ && !uiFrozen_ && !input_.contextMenuOpen() && !sceneHistory_.traversalPending();
}
void Probe::refreshCurrentAssetResources() {
    if (!canRefreshAssetResources()) return;
    try {
        const auto request=libraryRequestId();
        const auto assetId=libraryModel_.at("studioWorkspace").at("id").get<std::string>();
        const auto project=libraryUtf8(localProjectRoot(profile_detail::ioPath).wstring());
        status(L"현재 에셋의 연결 리소스를 새로고침하는 중입니다.");
        settingsCommand({{"action","asset.refreshResources"},{"requestId",request},
            {"projectRoot",project},{"assetId",assetId},
            {"sceneId",workspaceSceneId_},{"expectedGeneration",workspaceGeneration_}});
        if (libraryOperation_.value("requestId",std::string{})==request &&
            libraryOperation_.value("terminal",false) && !libraryMessage_.empty()) status(libraryMessage_);
    } catch (...) {
        status(L"현재 에셋의 개발 리소스 연결을 확인하지 못했습니다.");
    }
}
void Probe::requestSceneHistory(bool redo) {
    const auto result=applyProjectEdit({{},redo?ProjectEditValue{ProjectRedo{}}:ProjectEditValue{ProjectUndo{}}});
    if (FAILED(result.code)) status(result.message);
    else if (!studioValidationLive()) consumeProjectCompletion(result.receipt);
    else {
        if (projectPanelReceipt_) consumeProjectCompletion(*projectPanelReceipt_);
        projectPanelReceipt_=result.receipt.operation?std::optional(result.receipt):std::nullopt;
    }
    if (studioValidationLive()) { projectStatusDirty_=true; refreshProjectStatus(); }
}
void Probe::refreshProjectStatus() {
#if WALLPAPER_HUD_STUDIO
    if (!studioValidationLive()) return;
    refreshParticlePanel();
    refreshHistoryButtons();
    if (sceneHistory_.previewApplying()) return;
    if (sceneHistory_.hasPreview()) { projectStatus_.setPreviewing(true); return; }
    if (projectPanelReceipt_) {
        const auto completion=projectEditCompletion(*projectPanelReceipt_);
        if (completion.durable || FAILED(completion.code)) { consumeProjectCompletion(*projectPanelReceipt_); projectPanelReceipt_.reset(); }
    }
    if (uiFrozen_ || settingsTab_!=0 || !projectStatusDirty_) return;
    projectStatusDirty_=false;
    const auto state=!stateReady_?L"장면 초기화 중":restoring_?L"장면 불러오는 중":loading_?L"이미지 불러오는 중":
        librarySceneBusy()?L"장면 작업 처리 중":!stateWritable_?L"저장 중단 · 읽기 전용":FAILED(projectSaveError_)?L"저장 실패 · 아래 상태 메시지 확인":
        stateDirty_?L"변경사항 저장 중":L"저장된 상태";
    projectStatus_.setObjectCommandsEnabled(assetSceneActive() && stateReady_ && stateWritable_ && !closing_ && !closeRequested_ &&
        !restoring_ && !loading_ && !librarySceneBusy() && !isolationEnabled_);
    projectStatus_.refresh(sceneManager_.objects(),sceneManager_.graph(),sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()),state,workspaceSceneId_,workspaceGeneration_,workspaceEpoch_);
#endif
}

void Probe::removeProjectObject(const FieldTarget& target) {
    if (!assetSceneActive()) return;
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!stateReady_ || !stateWritable_ || closing_ || closeRequested_ || restoring_ || loading_ ||
        librarySceneBusy() || isolationEnabled_ || uiFrozen_ || input_.contextMenuOpen() || !IsWindowEnabled(controls_)) return;
    if (target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_ || target.generation>workspaceGeneration_) {
        status(L"장면이 변경되었습니다. 삭제할 객체를 다시 선택하세요."); return;
    }
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(target.objectId);
    if (found==indices.end()) return;
    const auto scene=workspaceSceneId_; const auto revision=workspaceGeneration_,epoch=workspaceEpoch_;
    if (closing_ || closeRequested_) return;
    if (scene!=workspaceSceneId_ || revision!=workspaceGeneration_ || epoch!=workspaceEpoch_) {
        status(L"장면이 변경되어 삭제하지 않았습니다. 대상을 다시 선택하세요."); return;
    }
    const auto result=applyProjectEdit(ProjectEditRequest{{target.objectId},ProjectRemoveObjects{},target});
    if (projectPanelReceipt_) consumeProjectCompletion(*projectPanelReceipt_);
    projectPanelReceipt_=result.receipt.operation?std::optional(result.receipt):std::nullopt;
    projectStatusDirty_=true; refreshProjectStatus();
    if (FAILED(result.code)) status(result.message);
}

void Probe::enableStudioFpsFields(bool editable) {
    for (auto window:{projectFps_,projectFpsApply_}) EnableWindow(window,editable);
}

void Probe::updateStudioIsolationControl() {
    EnableWindow(isolationToggle_,!closing_ && (isolationEnabled_ || (hasSelection() && selected().image() && editMode_ && !loading_)));
}

void Probe::disableStudioIsolationControls() {
            for (auto window : {measurementToggle_,resetStatistics_})
                EnableWindow(window,FALSE);
            for (auto window : detailToggles_) EnableWindow(window,FALSE);
}

void Probe::resetStudioIsolationControl() {
    if (studioValidationLive() && !isolationEnabled_) SendMessageW(isolationToggle_,BM_SETCHECK,BST_UNCHECKED,0);
}

void Probe::showStudioFpsValue(unsigned fps) {
    if (!studioValidationLive()) return;
    SetWindowTextW(projectFps_,std::to_wstring(fps).c_str());
}

void Probe::refreshStudioFpsField(unsigned fps) {
    if (!studioValidationLive()) return;
    nativeFields_.refresh(projectFps_,{"environment",0,0,0},std::to_wstring(fps));
}

void Probe::refreshStudioFpsReceipt(bool saved) {
        if (!studioValidationLive()) return;
        if (!saved) SendMessageW(projectFps_,EM_SETMODIFY,TRUE,0);
        nativeFields_.refresh(projectFps_,{"environment",0,0,0},std::to_wstring(committedFps()));
}
