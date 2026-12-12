namespace {
bool sameInteractiveBindingContext(const SceneSnapshot& before,const SceneSnapshot& after,const char** reason);

bool hasSceneEditBindingSurface(const nlohmann::json& metadata) {
    const auto preset=metadata.find("presetBinding");
    if (preset!=metadata.end() && preset->is_object()) return true;
#if WALLPAPER_HUD_STUDIO
    const auto authoring=metadata.find(asset_script::workspaceKey);
    if (authoring!=metadata.end() && authoring->is_object()) return true;
#endif
    const auto instances=metadata.find("instances");
    if (instances!=metadata.end() && instances->is_array() && !instances->empty()) return true;
    const auto edits=metadata.find("editMode");
    if (edits==metadata.end() || !edits->is_object()) return false;
    const auto origins=edits->find("objects");
    return origins!=edits->end() && origins->is_object() && !origins->empty();
}

bool hasBuiltInPrefabMenu(const nlohmann::json& model) {
    const auto assets=model.find("installedPrefabMenu");
    return assets!=model.end() && std::ranges::any_of(*assets,[](const auto& asset) {
        return builtin_asset::isId(asset.at("assetId").template get_ref<const std::string&>()) &&
            !asset.at("prefabs").empty();
    });
}

bool libraryActionUpdatesCatalogCard(std::string_view action) {
    return action=="asset.rename" || action=="asset.favorite" || action=="asset.reorder" || action=="asset.delete" ||
        action=="preset.rename" || action=="preset.favorite" || action=="preset.reorder" || action=="preset.delete" ||
        action=="preset.duplicate" || action=="preset.changeThumbnail" || action=="objectLibrary.save" ||
        action=="objectLibrary.rename" || action=="objectLibrary.delete";
}

bool libraryActionWritesScene(std::string_view action,const nlohmann::json& command) {
    if (action=="asset.importLocal") return !command.value("catalogOnly",false);
    if (isPublishedPackageInstallAction(action)) return false;
    return !libraryActionUpdatesCatalogCard(action) && action!="preset.planApply" && action!="preset.planExport" && action!="asset.planUpdateAll" &&
        action!=planPermanentAssetDeleteAction &&
        action!="preset.importLocal" && action!="preset.exportLocal" && action!="asset.importImage" &&
        action!="asset.importSource" && action!="preset.importSource" && action!="app.alignDevelopmentRevisions" &&
        action!="app.snapshot" && action!="app.operation" && action!="app.cancel" && action!="app.recovery" &&
        !gallery_profile::isLayoutMutation(action);
}
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
bool publishedAssetUpdateAdmitted(const nlohmann::json& command,const nlohmann::json& library,const nlohmann::json& snapshot) {
    const auto id=command.find("id"),pin=command.find("targetPin");
    if (id==command.end() || !id->is_string() || pin==command.end() || !pin->is_object() || command.contains("path") ||
        !pin->contains("assetId") || pin->at("assetId")!=*id || !pin->contains("devRevision") || !pin->contains("hash")) return false;
    const auto receipts=library.find("publishedAssetInstalls"),items=snapshot.find("items");
    if (receipts==library.end() || !receipts->is_array() || items==snapshot.end() || !items->is_array()) return false;
    const auto receipt=std::ranges::find_if(*receipts,[&](const auto& row) {
        return !row.value("retained",true) && row.at("assetId")==*id &&
            row.at("devRevision")==pin->at("devRevision") && row.at("hash")==pin->at("hash");
    });
    if (receipt==receipts->end()) return false;
    for (const auto& item:*items) {
        if (item.at("kind")!="asset" || item.at("publisherId")!=receipt->at("publisherId") ||
            item.at("packageId")!=receipt->at("packageId")) continue;
        return std::ranges::any_of(item.at("versions"),[&](const auto& version) {
            const auto& exact=version.at("pin");
            return version.at("packageVersion")==receipt->at("packageVersion") && version.at("status")=="active" &&
                version.at("compatibility").value("compatible",false) && exact.at("id")==*id && exact.at("revision")==receipt->at("revision") &&
                exact.at("devRevision")==pin->at("devRevision") && exact.at("hash")==pin->at("hash");
        });
    }
    return false;
}
#endif
void seedLibraryPreparedText(SceneObject& object,const LibraryPreparedTexts* texts) {
    if (!texts) return;
    const auto found=texts->find(object.id);
    if (found!=texts->end()) object.preparedText=found->second;
}
std::string libraryUtf8(const std::wstring& value) {
    const auto size=WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
    std::string result(size,'\0'); WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),size,nullptr,nullptr); return result;
}
std::wstring libraryWide(const std::string& value) {
    const auto size=MultiByteToWideChar(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0);
    std::wstring result(size,L'\0'); MultiByteToWideChar(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),size); return result;
}
void showCanvasLibraryMessage(SettingsSystem* settingsWindow,HWND owner,const nlohmann::json& settings,
    const wchar_t* title,const std::wstring& message) {
    if (settingsWindow && owner && IsWindowEnabled(owner))
        settingsWindow->showMessage(owner,{title,message,{}},settings);
}
bool librarySafeFieldPath(const std::string& value) {
    return !value.empty() && value.size()<=128 && value.front()=='/' &&
        std::all_of(value.begin(),value.end(),[](unsigned char character) {
            return (character>='a' && character<='z') || (character>='A' && character<='Z') ||
                (character>='0' && character<='9') || character=='/' || character=='_' ||
                character=='-' || character=='.' || character=='*' || character=='[' || character==']';
        });
}
std::wstring libraryConflictDetail(const nlohmann::json& conflicts) {
    if (!conflicts.is_array() || conflicts.empty() || !conflicts.front().is_object()) return {};
    const auto& entry=conflicts.front();
    const auto kind=entry.value("kind",std::string{});
    std::wstring detail;
    if (kind=="preset-non-placement-override") detail=L"프리셋의 에셋 내용이 원본과 다릅니다";
    else if (kind=="preset-link-override") detail=L"프리셋의 객체 연결이 원본과 다릅니다";
    else if (kind=="preset-pin-mismatch" || kind=="preset-pin-required")
        detail=L"프리셋의 에셋 개정 정보가 원본과 다릅니다";
    else return {};
    const auto id=entry.find("stableId");
    if (id!=entry.end() && (id->is_number_unsigned() ||
        (id->is_number_integer() && id->get<std::int64_t>()>=0))) {
        const auto number=id->get<std::uint64_t>();
        if (number!=UINT64_MAX) detail+=L" (객체 "+std::to_wstring(number)+L")";
    }
    const auto paths=entry.find("fieldPaths");
    if (paths!=entry.end() && paths->is_array()) for (const auto& path:*paths) {
        if (!path.is_string()) continue;
        const auto value=path.get<std::string>();
        if (!librarySafeFieldPath(value)) continue;
        detail+=L": "+libraryWide(value);
        break;
    }
    return detail+L". 에셋 원본에서 수정하거나 해당 변경을 되돌려 주세요.";
}
std::string libraryRequestId() {
    static std::atomic<std::uint64_t> sequence{};
    return "window-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++sequence);
}
}
bool Probe::packWorkspace() const {
#if WALLPAPER_HUD_STUDIO
    if (!libraryModel_.is_object()) return false;
    const auto found=libraryModel_.find("studioWorkspace");
    if (found==libraryModel_.end() || !found->is_object()) return false;
    const auto kind=found->value("kind",std::string{});
    return kind=="preset" || kind=="unsaved-preset";
#else
    return false;
#endif
}
ProbeState Probe::workspaceSnapshot() const {
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
    observeInteractiveEdit(&InteractiveEditMetrics::workspaceSnapshots);
#endif
    if (sceneHistory_.hasPreview() && !sceneHistory_.previewApplying()) {
        auto snapshot=*sceneHistory_.previewBase();
        snapshot.nextObjectId=sceneManager_.nextObjectId();
        snapshot.settingsTab=settingsTab_; snapshot.selectedHighlight=highlights_.selected();
        snapshot.framesPerSecond=durableFps_;
        for (auto& object:snapshot.objects)
            if (object.basic.hoverReceive && hoverReceiveDisplays(object.basic.hoverReceive->kind))
                object.transform.active=false;
        return snapshot;
    }
    ProbeState snapshot;
    snapshot.sceneId=workspaceSceneId_; snapshot.generation=workspaceGeneration_;
    snapshot.selectedId=projectSelectionSnapshot_.value_or(hasSelection()?selected().id:UINT64_MAX);
    snapshot.framesPerSecond=durableFps_; snapshot.settingsTab=settingsTab_;
    snapshot.selectedHighlight=highlights_.selected();
    snapshot.libraryMetadata=sceneHistory_.interactiveEnabled() && sceneHistory_.acceptedSnapshot()?
        sceneHistory_.acceptedSnapshot()->libraryMetadata():workspaceLibraryMetadata_;
    snapshot.responsiveLayout=responsiveLayout_;
    sceneManager_.fillSnapshot(snapshot);
    for (auto& object:snapshot.objects)
        if (object.basic.hoverReceive && hoverReceiveDisplays(object.basic.hoverReceive->kind))
            object.transform.active=false;
    return snapshot;
}
void Probe::createTray() {
    // Use the notification area's monitor, not the movable controller's DPI.
    auto dpi=GetDpiForSystem();
    RECT anchor{};
    NOTIFYICONIDENTIFIER identifier{sizeof(identifier)}; identifier.hWnd=controls_; identifier.uID=trayIconId;
    APPBARDATA taskbar{sizeof(taskbar)};
    if (!(trayCreated_ && SUCCEEDED(Shell_NotifyIconGetRect(&identifier,&anchor))) &&
        SHAppBarMessage(ABM_GETTASKBARPOS,&taskbar)) anchor=taskbar.rc;
    if (!IsRectEmpty(&anchor)) {
        const auto x=anchor.left+(anchor.right-anchor.left)/2;
        const auto y=anchor.top+(anchor.bottom-anchor.top)/2;
        const auto probe=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP|WS_DISABLED,
            x,y,1,1,nullptr,nullptr,instance_,nullptr);
        if (probe) {
            if (const auto monitorDpi=GetDpiForWindow(probe)) dpi=monitorDpi;
            DestroyWindow(probe);
        }
    }
    const auto icon=loadTrayIcon(instance_,GetSystemMetricsForDpi(SM_CXSMICON,dpi),GetSystemMetricsForDpi(SM_CYSMICON,dpi));
    // Explorer can announce a new taskbar before the notification area accepts icons.
    const auto retryAdd=[this] {
        if (trayCreated_ || closing_) return;
        if (trayRetryAttempts_<30 && SetTimer(controls_,trayRetryTimer,1000,nullptr)) ++trayRetryAttempts_;
        else trayRetryAttempts_=0;
    };
    if (!icon) { retryAdd(); return; }
    NOTIFYICONDATAW tray{sizeof(tray)}; tray.hWnd=controls_; tray.uID=trayIconId;
    // Version 4 requires NIF_SHOWTIP to keep the standard tooltip visible.
    tray.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP|NIF_SHOWTIP; tray.uCallbackMessage=trayMessage;
    tray.hIcon=icon;
    wcscpy_s(tray.szTip,L"DMeloper's Wallpaper HUD");
    const auto creating=!trayCreated_;
    if (Shell_NotifyIconW(creating?NIM_ADD:NIM_MODIFY,&tray)) {
        trayCreated_=true;
        if (trayIcon_) DestroyIcon(trayIcon_);
        trayIcon_=icon;
        if (creating) {
            KillTimer(controls_,trayRetryTimer);
            trayRetryAttempts_=0;
            tray.uVersion=NOTIFYICON_VERSION_4;
            trayVersion4_=Shell_NotifyIconW(NIM_SETVERSION,&tray)!=FALSE;
        }
    } else {
        DestroyIcon(icon);
        if (creating) retryAdd();
    }
}
void Probe::handleTrayNotification(WPARAM wp,LPARAM lp) {
    const auto available=[&] { return trayCreated_ && !closing_ && !closeRequested_ && !libraryClosing_; };
    if (trayMenuOpen_ || !available()) return;
    const auto icon=trayVersion4_ ? HIWORD(lp) : wp;
    if (icon!=trayIconId) return;
    const auto event=trayVersion4_ ? LOWORD(lp) : static_cast<UINT>(lp);
    const auto delivery=InSendMessageEx(nullptr);
    const bool queued=delivery==ISMEX_NOSEND;

    // Version 4 owns context activation. Right release is an optional anchor for
    // the same queued mouse event, so receiving both notifications opens once.
    if (trayVersion4_ && event==WM_RBUTTONUP) {
        if (queued) trayRelease_=TrayRelease{GetMessageTime(),{GET_X_LPARAM(wp),GET_Y_LPARAM(wp)}};
        else trayRelease_.reset();
        return;
    }
    const auto release=std::exchange(trayRelease_,std::nullopt);
    if (trayVersion4_ ? (event==NIN_SELECT || event==NIN_KEYSELECT) : event==WM_LBUTTONUP) {
        openSettings();
        return;
    }
    const UINT contextEvent=trayVersion4_ ? WM_CONTEXTMENU : WM_RBUTTONUP;
    if (event!=contextEvent) return;

    struct MenuTracking {
        bool& active;
        explicit MenuTracking(bool& flag):active(flag) { active=true; }
        ~MenuTracking() { active=false; }
    } tracking(trayMenuOpen_);
    std::optional<POINT> eventPoint;
    const bool pairedRelease=queued && release && release->time==GetMessageTime();
    if (queued) {
        if (pairedRelease) eventPoint=release->point;
        else {
            const auto position=GetMessagePos();
            eventPoint=POINT{GET_X_LPARAM(position),GET_Y_LPARAM(position)};
        }
    } else if ((delivery&(ISMEX_SEND|ISMEX_REPLIED))==ISMEX_SEND) {
        // Let the shell answer the icon bounds query while this callback runs.
        ReplyMessage(0);
    }

    NOTIFYICONIDENTIFIER identifier{sizeof(identifier)};
    identifier.hWnd=controls_; identifier.uID=trayIconId;
    TPMPARAMS placement{sizeof(placement)};
    const bool hasIconRect=SUCCEEDED(Shell_NotifyIconGetRect(&identifier,&placement.rcExclude)) &&
        !IsRectEmpty(&placement.rcExclude);
    const auto validPackedAnchor=[&] {
        if (!eventPoint) return false;
        // Packed coordinates can wrap on a very large virtual desktop.
        const auto left=GetSystemMetrics(SM_XVIRTUALSCREEN),top=GetSystemMetrics(SM_YVIRTUALSCREEN);
        const auto right=static_cast<LONGLONG>(left)+GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const auto bottom=static_cast<LONGLONG>(top)+GetSystemMetrics(SM_CYVIRTUALSCREEN);
        return left>=SHRT_MIN && top>=SHRT_MIN && right<=SHRT_MAX+1 && bottom<=SHRT_MAX+1 &&
            MonitorFromPoint(*eventPoint,MONITOR_DEFAULTTONULL);
    };
    bool excludeIcon=hasIconRect;
    POINT anchor{};
    if ((pairedRelease || !hasIconRect) && validPackedAnchor()) {
        anchor=*eventPoint;
        // The shell can report a new icon position after the mouse was released.
        excludeIcon=hasIconRect && PtInRect(&placement.rcExclude,anchor);
    } else if (hasIconRect) {
        const auto& iconRect=placement.rcExclude;
        anchor=eventPoint && PtInRect(&iconRect,*eventPoint) ? *eventPoint :
            POINT{std::midpoint(iconRect.left,iconRect.right),std::midpoint(iconRect.top,iconRect.bottom)};
    } else if (!GetCursorPos(&anchor)) return;
    if (!available()) return;

    const auto menu=CreatePopupMenu();
    if (!menu) return;
    const bool english=objectLibraryEnglish();
    const bool enableEditMode=!editMode_;
    const bool canChangeEditMode=enableEditMode ? canEditObjectWorkspace() : !pendingEditModeCutPlacement_;
    AppendMenuW(menu,MF_STRING|(canChangeEditMode ? MF_ENABLED : MF_GRAYED),trayEditModeId,
        editModeActionLabel(enableEditMode,english));
    AppendMenuW(menu,MF_STRING,libraryOpenId,english?L"Settings":L"환경 설정");
#if WALLPAPER_HUD_STUDIO
    AppendMenuW(menu,MF_STRING,trayValidationId,english?L"Validation window":L"검증창");
#endif
    if (GetMenuItemCount(menu)>0) AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    const auto canRestart=[&] {
#if !WALLPAPER_HUD_STUDIO
        if (appUpdateWork_ || appUpdateHandoff_) return false;
#endif
        return stateReady_ && stateWritable_ && !restoring_;
    };
    AppendMenuW(menu,MF_STRING|(canRestart()?MF_ENABLED:MF_GRAYED),trayRestartId,english?L"Restart DMeloper's Wallpaper HUD":L"앱 다시 시작");
#endif
    AppendMenuW(menu,MF_STRING,trayExitId,english?L"Quit DMeloper's Wallpaper HUD":L"앱 종료");
    // Tracking requires a foreground owner for outside clicks to dismiss the menu.
    if (GetForegroundWindow()!=controls_) SetForegroundWindow(controls_);
    if (!available() || GetForegroundWindow()!=controls_) { DestroyMenu(menu); return; }
    const auto selected=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,anchor.x,anchor.y,
        controls_,excludeIcon ? &placement : nullptr);
    DestroyMenu(menu);
    if (IsWindow(controls_)) PostMessageW(controls_,WM_NULL,0,0);
    if (!available()) return;
    if (selected==libraryOpenId) { openSettings(); return; }
    if (selected==trayEditModeId) {
        if (enableEditMode) setEditMode(true,std::nullopt,Point{double(anchor.x),double(anchor.y)});
        else requestExitEditMode();
        return;
    }
#if WALLPAPER_HUD_STUDIO
    if (selected==trayValidationId) { openStudioValidation(); return; }
#endif
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    if (selected==trayRestartId && canRestart()) { restartOnClose_=true; close(); return; }
#endif
    if (selected==trayExitId) close(true);
    if (available() && GetForegroundWindow()==controls_) {
        NOTIFYICONDATAW tray{sizeof(tray)}; tray.hWnd=controls_; tray.uID=trayIconId;
        Shell_NotifyIconW(NIM_SETFOCUS,&tray);
    }
}
void Probe::openSettings() {
    if (!settingsWindow_ || closing_ || closeRequested_) return;
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    const bool reopening=!settingsWindow_->isOpen();
#endif
    startupRegistration_.refresh();
    settingsWindow_->open(true,appSettings_);
    updateSettings(false);
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    if (reopening && settingsWindow_->isOpen()) {
        const auto generation=publicCatalogSnapshot_.is_object()
            ?publicCatalogSnapshot_.value("generation",std::uint64_t{}):0;
        settingsWindow_->postThumbnail({{"kind","publicAssetPreviewResume"},
            {"requestId",publicCatalogPreview_?nlohmann::json(publicCatalogPreview_->requestId):nlohmann::json(nullptr)},
            {"generation",generation}});
    }
#endif
    requestLibrarySnapshot(true);
}
bool Probe::settingsScenePageOpen() const {
    if (!settingsWindow_ || !settingsWindow_->isOpen()) return false;
    const auto page=settingsNavigation_.value("page",std::string{"object-library"});
    return page=="object-library" || page=="detail-scenes" || page=="assets" || page=="scene";
}
bool Probe::settingsSceneOption(const std::string& instance,const std::string& control) {
    return settingsScenePageOpen() && userEditBindings_ && userEditBindings_->sceneId==workspaceSceneId_ &&
        isSceneOption(*userEditBindings_,instance,control) && settingsSceneInventory().optionInstanceIds.contains(instance);
}
const SettingsSceneInventoryView& Probe::settingsSceneInventory() {
    static const auto empty=nlohmann::json::array();
    const auto assets=libraryModel_.find("assets");
    const auto userEdit=libraryModel_.find("userEdit");
    const nlohmann::json* instances=nullptr;
    if (userEdit!=libraryModel_.end()) {
        const auto found=userEdit->find("instances");
        if (found!=userEdit->end()) instances=&*found;
    }
    auto snapshot=sceneHistory_.acceptedSnapshot();
    if (snapshot && (snapshot->header().sceneId!=workspaceSceneId_ || snapshot->generation()!=workspaceGeneration_))
        snapshot.reset();
    try {
        const auto bindings=userEditBindings_ && userEditBindings_->sceneId==workspaceSceneId_?userEditBindings_:nullptr;
        return settingsSceneInventory_.read(snapshot,workspaceEpoch_,assets==libraryModel_.end()?empty:*assets,instances,bindings);
    } catch (...) {
        return settingsSceneInventory_.read({},workspaceEpoch_,empty);
    }
}
void Probe::queueSceneSettingsRefresh(bool full) {
    if (!full && !settingsScenePageOpen()) return;
    sceneSettingsFullRefreshPending_|=full;
    if (sceneSettingsRefreshPending_) return;
    // Leave the scene inventory and full Settings model out of the edit response.
    sceneSettingsRefreshPending_=SetTimer(controls_,sceneSettingsRefreshTimer,USER_TIMER_MINIMUM,nullptr)!=0;
    if (!sceneSettingsRefreshPending_) flushSceneSettingsRefresh();
}
void Probe::flushSceneSettingsRefresh() {
    if (std::exchange(sceneSettingsRefreshPending_,false)) KillTimer(controls_,sceneSettingsRefreshTimer);
    if (std::exchange(sceneSettingsFullRefreshPending_,false) ||
        (settingsScenePageOpen() && settingsSceneInventory().serial!=settingsSceneSerial_))
        updateSettings(false);
}
void Probe::requestLibrarySnapshot(bool force) {
    const bool hasCurrentBindings=userEditBindings_ && userEditBindings_->sceneId==workspaceSceneId_;
#if WALLPAPER_HUD_STUDIO
    const bool missingStudioModel=studioValidationLive() && !studioWorkspaceDirty_;
    const bool studioSnapshotNeeded=studioValidationLive() && (studioLibraryContentTab() || studioValidationOpen_);
#else
    constexpr bool studioSnapshotNeeded=false;
    constexpr bool missingStudioModel=false;
#endif
    if (!librarySnapshotDirty_ && hasCurrentBindings && !missingStudioModel) {
        librarySnapshotForced_=false; return;
    }
    if (force) librarySnapshotForced_=true;
    if (libraryClosing_) { librarySnapshotDirty_=true; return; }
#if WALLPAPER_HUD_STUDIO
    if (studioSourceImportInFlight_ || studioSourceImportIndex_<studioSourceImports_.size() || studioSourceImportFailed_) return;
#endif
    if (!librarySnapshotRequest_.empty()) return;
    const bool scenePageOpen=settingsScenePageOpen();
    auto accepted=sceneHistory_.acceptedSnapshot();
    if (accepted && (accepted->header().sceneId!=workspaceSceneId_ || accepted->generation()!=workspaceGeneration_))
        accepted.reset();
    // Menu admission and object editing share this plan even when all settings
    // windows are closed and no object is selected.
    const bool bindingsNeedRefresh=!hasCurrentBindings || librarySnapshotDirty_;
    bool sceneNeedsBindings=bindingsNeedRefresh && (editMode_ || (!assetSceneActive() && hasBuiltInPrefabMenu(libraryModel_)));
    if (bindingsNeedRefresh && !sceneNeedsBindings) {
        if (accepted) {
            sceneNeedsBindings=hasSceneEditBindingSurface(accepted->metadataRoot());
            // A placed instance can declare portable objects before the
            // workspace has been saved as a preset.
            if (!sceneNeedsBindings) accepted->forEachInstance([&](const auto&) { sceneNeedsBindings=true; });
        } else if (!workspaceLibraryMetadata_.empty()) try {
            sceneNeedsBindings=hasSceneEditBindingSurface(nlohmann::json::parse(workspaceLibraryMetadata_));
        } catch (...) {}
    }
    if ((!settingsWindow_ || !settingsWindow_->isOpen()) && !studioSnapshotNeeded &&
        !sceneNeedsBindings) {
        librarySnapshotForced_=false;
        librarySnapshotDirty_=false;
        return;
    }
    if (!librarySnapshotForced_ && !scenePageOpen && !studioSnapshotNeeded && !sceneNeedsBindings) {
        librarySnapshotDirty_=false;
        return;
    }
    librarySnapshotDirty_=true;
    if (!libraryService_ || !libraryInitialized_ || !stateReady_ || restoring_ || loading_ ||
        closing_ || closeRequested_ || libraryBusy_) return;
    try {
        ProbeState snapshot;
        if (!accepted) snapshot=workspaceSnapshot();
        const auto request=libraryRequestId();
        nlohmann::json command={{"action","app.snapshot"},{"requestId",request},
            {"sceneId",accepted?accepted->header().sceneId:snapshot.sceneId},
            {"expectedGeneration",stateWireUnsigned(accepted?accepted->generation():snapshot.generation)},
            {"targetEpoch",stateWireUnsigned(workspaceEpoch_)}};
        if (libraryService_->submit(std::move(command),std::move(snapshot),{},{},{},accepted)) {
            librarySnapshotRequest_=request;
            librarySnapshotScene_=std::move(accepted);
            librarySnapshotDirty_=false;
            librarySnapshotForced_=false;
        }
    } catch (...) {} // A later worker result retries the snapshot.
}
void Probe::updateSettingsAfterSceneEdit(bool refreshEditor) {
    updateInteractiveUserEdit({},false);
    if (!userEditBindings_) refreshHistoryButtons();
    if (refreshEditor) refreshObjectEditor(true);
    queueSceneSettingsRefresh(true);
}

void Probe::updateSettings(bool refreshEditor) {
    settleDetailSceneSettingsSave();
    if (std::exchange(sceneSettingsRefreshPending_,false)) KillTimer(controls_,sceneSettingsRefreshTimer);
    sceneSettingsFullRefreshPending_=false;
#if WALLPAPER_HUD_STUDIO
    // A scene-save barrier can fail before LibraryService admits the command.
    // Its native operation still owns a terminal reply and must release the
    // component receipt/binding barrier just like an admitted library result.
    if (pendingAudioEditReceipt_ &&
        libraryOperation_.value("requestId",std::string{})==pendingAudioEditRequest_ &&
        libraryOperation_.value("terminal",false)) {
        const auto request=pendingAudioEditRequest_;
        completeAudioComponentEdit(request,
            static_cast<HRESULT>(libraryOperation_.value("hresult",std::int32_t{E_FAIL})),
            libraryOperation_.value("durable",false));
    }
#endif
    using SettingsClock=std::chrono::steady_clock;
    const auto settingsStarted=SettingsClock::now();
    const bool awaitingEditBindings=librarySnapshotDirty_ || !librarySnapshotRequest_.empty();
    // Keep the edit session reachable when its history can bring objects back.
    if (editMode_ && !awaitingEditBindings && !librarySceneBusy() && !canEditObjectWorkspace() &&
        !sceneHistory_.snapshotHistoryEndpoint(false) && !sceneHistory_.snapshotHistoryEndpoint(true))
        setEditMode(false);
    refreshHistoryButtons();
    refreshInstanceSelection();
    const bool liveStudioPanels=studioValidationLive();
    const bool ready=liveStudioPanels && prepareStudioLibraryPresentation();
    if (liveStudioPanels) updateInteractiveWorkspaceDirty();
    auto model=libraryModel_;
    model.erase("installedPrefabMenu");
    model["assetUpdateAllAvailable"]=!WALLPAPER_HUD_STUDIO;
    const auto* currentPack=activeHudPack();
    model["activePreset"]=currentPack?*currentPack:nlohmann::json(nullptr);
    const char* buildChannel=WALLPAPER_HUD_STUDIO?"studio":"development";
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    buildChannel=app_update::installedChannel==app_update::Channel::test?"test":"official";
    model["supportLogsAvailable"]=true;
#endif
    model["build"]={{"id",buildInfo::id},{"builtAt",buildInfo::builtAt},{"channel",buildChannel}};
    auto settings=appSettings_; settings["fps"]=committedFps();
    if (!settings.contains("language")) settings["language"]=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_KOREAN?"ko-KR":"en-US";
    if (!settings.contains("appearance")) settings["appearance"]="system";
    if constexpr (developmentLoggingAvailable) {
        if (!settings.contains("debugLogging")) settings["debugLogging"]=defaultDebugLogging();
    }
    settings["launchAtStartup"]=startupRegistration_.enabled();
    settings["startupAvailable"]=startupRegistration_.available();
    settings["startupStatus"]=startupRegistration_.status();
    settings["resolvedLanguage"]=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_KOREAN?"ko-KR":"en-US";
    model["preview"]={{"fps",fpsPreviewValue_.has_value()},{"scene",sceneHistory_.hasPreview()}};
    model["settings"]=settings; model["busy"]=libraryBusy_ || restoring_ || !libraryInitialized_ || !stateReady_;
    model["message"]=libraryUtf8(libraryMessage_);
    model["operation"]=libraryOperation_;
    refreshFieldOperations();
    if (libraryOperation_.contains("requestId")) {
        const auto found=fieldOperations_.find(libraryOperation_["requestId"].get<std::string>());
        if (found!=fieldOperations_.end() && found->second.value("history",false)) {
            libraryOperation_=found->second; model["operation"]=libraryOperation_;
        }
    }
    model["fieldOperations"]=nlohmann::json::array();
    for (const auto& [_,receipt]:fieldOperations_)
        if (!receipt.value("history",false)) model["fieldOperations"].push_back(receipt);
    const bool recoveryRequired=model.contains("recovery") && model["recovery"].is_object() && model["recovery"].value("required",false);
    model["scene"]={{"sceneId",workspaceSceneId_},{"generation",stateWireUnsigned(workspaceGeneration_)},{"nextObjectId",stateWireUnsigned(sceneManager_.nextObjectId())},
        {"writable",stateWritable_ && !recoveryRequired},{"dirty",stateDirty_},{"epoch",stateWireUnsigned(workspaceEpoch_)}};
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    model["appUpdate"]=appUpdateModel();
#elif WALLPAPER_HUD_STUDIO
    model["appUpdate"]={{"enabled",false},{"disabledReason","studio"},{"currentVersion",buildInfo::id}};
#endif
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    const bool includePublicCatalog=settingsWindow_ && settingsWindow_->isOpen() && publicCatalogSnapshot_.is_object();
    auto publicCatalog=publicCatalogModel(includePublicCatalog);
    if (publicCatalog.is_object()) {
        if (const auto& snapshot=sceneHistory_.acceptedSnapshot();
            includePublicCatalog && snapshot && snapshot->header().sceneId==workspaceSceneId_ && snapshot->generation()==workspaceGeneration_) {
            auto& active=publicCatalog["activeInstances"]=nlohmann::json::array();
            const auto& metadata=snapshot->metadataRoot();
            if (const auto list=metadata.find("instances"); list!=metadata.end() && list->is_array())
                for (const auto& instance:*list) {
                    if (!instance.is_object() || !instance.contains("id") || !instance.contains("assetId") ||
                        !instance.contains("revision") || !instance.contains("devRevision") || !instance.contains("hash")) continue;
                    active.push_back({{"instanceId",instance.at("id")},{"assetId",instance.at("assetId")},
                        {"revision",instance.at("revision")},{"devRevision",instance.at("devRevision")},{"hash",instance.at("hash")}});
                }
        }
        model["publicCatalog"]=std::move(publicCatalog);
    }
#endif
    model["canSavePreset"]=stateReady_ && stateWritable_ && !recoveryRequired && model.value("writable",false) &&
        !workspaceSceneId_.empty();
#if WALLPAPER_HUD_STUDIO
    if (assetSceneActive()) model["canSavePreset"]=false;
#endif
    if (settingsScenePageOpen()) {
        const auto& inventory=settingsSceneInventory();
        model["sceneAssets"]=inventory.assets;
        refreshDetailSceneThumbnails();
        model["detailScenes"]=detailSceneSettingsModel();
        auto& objects=model["objectLibrary"];
        if (!objects.is_object()) objects={{"rows",nlohmann::json::array()},{"canManage",false}};
        if (recoveryRequired) objects["canManage"]=false;
        objects["canAdd"]=objects.value("canManage",false) && objectLibrarySceneAdmitted() &&
            !sceneHistory_.interactiveConflict();
        if (assetSceneActive()) objects["addDisabledReason"]=objectLibraryEnglish()?
            "Open a regular scene in Studio to add saved objects.":
            "에셋 편집 중입니다. Studio 프리셋 탭에서 일반 장면을 연 뒤 추가하세요.";
        if (objects.value("unavailable",false))
            objects["error"]=objectLibraryEnglish()?"The object library could not be read.":"객체 보관함을 읽을 수 없습니다.";
        if (objectLibrarySavePrompt_)
            objects["savePrompt"]={{"token",objectLibrarySavePrompt_->token},{"suggestedName",objectLibrarySavePrompt_->suggestedName}};
        settingsSceneSerial_=inventory.serial;
    } else settingsSceneInventory_.reset();
#if WALLPAPER_HUD_STUDIO
    if (liveStudioPanels) {
        model["sceneInstances"]=nlohmann::json::array();
        if (const auto& snapshot=sceneHistory_.acceptedSnapshot();
            snapshot && snapshot->header().sceneId==workspaceSceneId_ && snapshot->generation()==workspaceGeneration_) try {
            const auto& edit=model.at("userEdit");
            const auto instances=edit.find("instances");
            model["sceneInstances"]=studioSceneInstances(*snapshot,model.at("assets"),instances==edit.end()?nullptr:&*instances);
        } catch (...) {}
    }
#endif
    decorateInteractiveUserEdit(model,liveStudioPanels);
    const auto modelBuilt=SettingsClock::now();
    if (liveStudioPanels) refreshStudioLibraryPresentation(model,ready);
    const auto panelsDone=SettingsClock::now();
    nlohmann::json selection={{"count",selectionManager_.ids().size()},{"ids",nlohmann::json::array()}};
    for (const auto id:selectionManager_.ids()) selection["ids"].push_back(stateWireUnsigned(id));
    if (selectionManager_.explicitInstance()) selection["mode"]="instance";
    if (!workspaceLibraryMetadata_.empty()) {
        try {
            selection["instanceCount"]=0;
            if (!selectionManager_.ids().empty()) {
                nlohmann::json parsed;
                const auto& metadata=workspacePresentationMetadata(parsed);
                const auto instances=metadata.find("instances");
                const nlohmann::json* match=nullptr;
                std::size_t count{};
                if (instances!=metadata.end() && instances->is_array()) for (const auto& instance:*instances) {
                    const auto elements=instance.find("elements");
                    if (elements==instance.end() || !elements->is_object()) continue;
                    if (std::ranges::any_of(*elements,[&](const auto& id) {
                        return id.is_number_unsigned() && selectionManager_.ids().contains(id.template get<ObjectId>());
                    })) { ++count; match=&instance; }
                }
                selection["instanceCount"]=count;
                if (count==1) {
                    for (const auto* field:{"assetId","revision","layoutId"}) if (match->contains(field)) selection[field]=match->at(field);
                    selection["instanceId"]=match->value("id",std::string{});
                }
            }
        } catch (...) {}
    }
    model["selection"]=std::move(selection);
    if (settingsWindow_) settingsWindow_->update(std::move(model));
    const auto windowsDone=SettingsClock::now();
    if (refreshEditor) refreshObjectEditor(true);
    const auto editorDone=SettingsClock::now();
    const auto micros=[](SettingsClock::time_point first,SettingsClock::time_point last) {
        return std::chrono::duration_cast<std::chrono::microseconds>(last-first).count();
    };
    if (micros(settingsStarted,editorDone)>=50000) try {
        HUD_LOG_EVENT(LogLevel::Info,"settings","update_slow",
            {{"totalUs",micros(settingsStarted,editorDone)},
                {"modelUs",micros(settingsStarted,modelBuilt)},
                {"panelsUs",micros(modelBuilt,panelsDone)},
                {"windowsUs",micros(panelsDone,windowsDone)},
                {"objectEditorUs",micros(windowsDone,editorDone)},
                {"editMode",editMode_},{"settingsTab",settingsTab_}});
    } catch (...) {}
}
bool Probe::resolveWorkspaceDrafts() {
    // Each completed field already crossed its own validation/commit boundary.
    // Package commands never flush unrelated drafts or reconstruct a bulk edit.
    return true;
}
void Probe::settingsCommand(nlohmann::json command,bool appSettingsSource,bool resumeObjectLibrarySave,
    bool installedPrefabPlacement) {
    using nlohmann::json;
    if (!command.is_object()) return;
    const auto request=command.contains("requestId") && command["requestId"].is_string()
        ?command["requestId"].get<std::string>():libraryRequestId();
    command["requestId"]=request;
    auto action=command.value("action",std::string{});
    const bool planAssetDeletion=action==planPermanentAssetDeleteAction;
    const bool applyAssetDeletion=action==permanentAssetDeleteAction;
    const bool permanentAssetDeletion=planAssetDeletion || applyAssetDeletion;
    const bool canvasInstalledPrefab=installedPrefabPlacement && !appSettingsSource && action==edit_mode::placeInstalledPrefabAction;
    const bool savingObjectLibrary=action=="objectLibrary.save";
    const bool writesObjectLibrary=savingObjectLibrary || action=="objectLibrary.rename" || action=="objectLibrary.delete";
    const auto* waitingObjectLibrarySave=objectLibrarySavePrompt_ && objectLibrarySavePrompt_->saveAfterPreview?
        &*objectLibrarySavePrompt_->saveAfterPreview:nullptr;
    const auto phase=command.find("phase");
    const bool uploadReceipt=appSettingsSource && action=="preset.upload" && phase!=command.end() &&
        (*phase=="begin" || *phase=="chunk" || *phase=="abort");
    // The admitted operation owns terminal settlement, including while its
    // command waits for the latest interactive scene save to finish.
    if ((libraryBusy_ && request==libraryBusyRequest_) ||
        (waitingObjectLibrarySave && waitingObjectLibrarySave->at("requestId")==request) ||
        (interactiveBarrierCommand_ && request==interactiveBarrierCommand_->command.at("requestId").get_ref<const std::string&>()) ||
        (canvasInstalledPrefab && pendingInstalledPrefabPlacement_ && pendingInstalledPrefabPlacement_->at("requestId")==request)) return;
    auto reject=[&](HRESULT code,const char* status,const std::wstring& message,const char* explicitCode=nullptr) {
        const std::string errorCode=explicitCode?explicitCode:std::string(status)=="busy"?"REQUEST_BUSY":
            std::string(status)=="unsupported"?"REQUEST_UNSUPPORTED":
            std::string(status)=="read_only"?"REQUEST_READ_ONLY":
            std::string(status)=="canceled"?"REQUEST_CANCELED":
            std::string(status)=="target_missing"?"REQUEST_TARGET_MISSING":"REQUEST_INVALID";
        try { HUD_LOG_EVENT(LogLevel::Error,"bridge","request_rejected",{{"requestId",request},{"action",action},
            {"status",status},{"hresult",static_cast<std::int32_t>(code)},{"errorCode",errorCode}}); } catch (...) {}
        if (canvasInstalledPrefab) {
            // A rejected canvas request does not own the settings operation receipt.
            if (!closing_ && !closeRequested_ && !libraryClosing_) {
                const auto owner=sceneInputFocus_ && IsWindowVisible(sceneInputFocus_)?sceneInputFocus_:controls_;
                showCanvasLibraryMessage(settingsWindow_.get(),owner,appSettings_,
                    objectLibraryEnglish()?L"Add object":L"객체 추가",message);
            }
            return;
        }
        libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
            {"durable",false},{"status",status},{"hresult",static_cast<std::int32_t>(code)},
            {"message",libraryUtf8(message)},{"errorCode",errorCode},{"conflicts",json::array()},{"diagnostics",json::array()}};
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        if (appSettingsSource && action=="preset.apply") logPresetApplyFailure(status,errorCode,"admission",code);
#endif
        libraryMessage_=message+L" ["+libraryWide(errorCode)+L"]";
        if (uploadReceipt && settingsWindow_)
            settingsWindow_->postPresetUploadAck(libraryOperation_);
        else updateSettings();
    };
    std::shared_ptr<const StagedPresetUpload> stagedPreset;
    try {
        if (action=="app.update.check" || action=="app.update.confirm" || action=="app.update.cancel") {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
            if (appSettingsSource && settingsWindow_ && settingsWindow_->isOpen() && !closing_ && routeAppUpdateCommand(command)) return;
#endif
            reject(E_ACCESSDENIED,"unsupported",L"앱 환경 설정에서 업데이트를 다시 요청하세요."); return;
        }
        if (libraryClosing_) {
            reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",L"종료 중입니다. 다시 열어 요청하세요."); return;
        }
        if (appSettingsSource && (action=="ui.ready" || !settingsWindow_ || !settingsWindow_->isOpen()))
            presetUpload_.reset();
        if (action=="content.refresh" || isPublishedPackageInstallAction(action) || action=="preset.applyWithDependencies" ||
            action=="content.cancel" || action=="content.preview") {
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
            if (appSettingsSource && settingsWindow_ && settingsWindow_->isOpen() && !closing_ && !closeRequested_ &&
                routePublicCatalogCommand(command)) return;
#endif
            reject(E_ACCESSDENIED,"unsupported",L"공개 콘텐츠 요청을 처리할 수 없습니다."); return;
        }
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        if (appSettingsSource && (action=="asset.planUpdateAll" || action=="asset.updateAll") &&
            !publishedAssetUpdateAdmitted(command,libraryModel_,publicCatalogSnapshot_)) {
            reject(E_ACCESSDENIED,"stale",L"현재 검증된 공개 버전을 다시 선택하세요.","PUBLIC_CONTENT_UPDATE_UNAVAILABLE"); return;
        }
#endif
        if (action==edit_mode::placeInstalledPrefabAction) {
            if (!canvasInstalledPrefab) {
                reject(E_ACCESSDENIED,"unsupported",L"편집 모드의 객체 추가 메뉴에서 선택하세요."); return;
            }
            const auto& placement=command.at("placement");
            const auto detail=placement.contains("detail")?std::optional{stateUnsigned(placement.at("detail"))}:std::nullopt;
            if (!editModeChangeReady() || assetSceneActive() || detail!=activeDetailSceneId() ||
                command.at("sceneId")!=workspaceSceneId_ || stateUnsigned(command.at("targetEpoch"))!=workspaceEpoch_ ||
                stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_ ||
                stateUnsigned(command.at("expectedDetailRevision"))!=detailSceneRevision_) {
                reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale",
                    objectLibraryEnglish()?L"The scene changed or is unavailable for placement. Open Add object and try again.":
                        L"배치할 장면이 바뀌었거나 편집할 수 없습니다. 객체 추가 메뉴를 다시 열어 주세요.","STATE_CHANGED");
                return;
            }
            if (pendingInstalledPrefabPlacement_) {
                reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",objectLibraryEnglish()?
                    L"Another object placement is waiting. Try again after it finishes.":
                    L"대기 중인 객체 배치가 있습니다. 끝난 뒤 다시 시도하세요.");
                return;
            }
            if (libraryBusy_ && !libraryBusyWritesScene_) {
                pendingInstalledPrefabPlacement_.emplace(std::move(command));
                return;
            }
        }
        if (action.starts_with("objectLibrary.")) {
            const bool canvas=action=="objectLibrary.add" && !appSettingsSource && command.value("objectLibraryCanvas",false);
            const bool english=objectLibraryEnglish();
            const auto say=[&](const wchar_t* korean,const wchar_t* translation) { return english?translation:korean; };
            const bool confirmedSave=savingObjectLibrary && resumeObjectLibrarySave;
            if (!canvas && !confirmedSave && (!appSettingsSource || !settingsWindow_ || !settingsWindow_->isOpen())) {
                reject(E_ACCESSDENIED,"unsupported",say(L"장면 탭에서 객체 보관함을 여세요.",L"Open the object library in Scene settings."));
                return;
            }
            if (action=="objectLibrary.thumbnail") {
                const auto id=command.value("id",std::string{});
                const auto* rows=objectLibraryRows();
                const bool available=rows && std::ranges::any_of(*rows,[&](const auto& row) {
                    return row.at("id")==id && row.value("hasPreview",false);
                });
                const auto response=[&](const char* status) {
                    settingsWindow_->postThumbnail({{"kind","objectLibraryThumbnail"},
                        {"requestId",request},{"id",id},{"source",""},{"status",status}});
                };
                if (libraryService_ && validRequestIdentity(request) && available) {
                    try { libraryService_->submit({{"action",action},{"requestId",request},{"id",id}}); }
                    catch (...) { response("failed"); }
                } else response("canceled");
                return;
            }
            if (action=="objectLibrary.cancelSave") {
                if (objectLibrarySavePrompt_ && !waitingObjectLibrarySave && libraryBusyAction_!="objectLibrary.save" &&
                    command.value("token",std::string{})==objectLibrarySavePrompt_->token) {
                    objectLibrarySavePrompt_.reset();
                    updateSettings(false);
                }
                return;
            }
            command["objectLibraryEnglish"]=english;
            if (savingObjectLibrary) {
                if (waitingObjectLibrarySave || libraryBusyAction_=="objectLibrary.save") {
                    reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",
                        say(L"진행 중인 저장이 끝난 뒤 다시 시도하세요.",L"Wait for the current save to finish and try again."));
                    return;
                }
                if (!objectLibrarySaveCurrent() || command.value("token",std::string{})!=objectLibrarySavePrompt_->token) {
                    objectLibrarySavePrompt_.reset();
                    reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale",
                        say(L"저장할 선택이 변경되었습니다. 장면에서 다시 선택하세요.",L"The selection changed. Select the objects again."),"STATE_CHANGED");
                    return;
                }
                const auto& prompt=*objectLibrarySavePrompt_;
                command["selection"]=prompt.targets;
                command["sceneId"]=prompt.scene;
                command["expectedGeneration"]=stateWireUnsigned(prompt.generation);
            }
            if (action=="objectLibrary.add") {
                const auto canvasDetailMatches=[&] {
                    if (!canvas) return true;
                    const auto& placement=command.at("placement");
                    const auto detail=placement.contains("detail")?std::optional{stateUnsigned(placement.at("detail"))}:std::nullopt;
                    return detail==activeDetailSceneId();
                };
                const bool sameScene=command.value("sceneId",std::string{})==workspaceSceneId_ &&
                    command.contains("targetEpoch") && stateUnsigned(command.at("targetEpoch"))==workspaceEpoch_ &&
                    command.contains("expectedGeneration") && stateUnsigned(command.at("expectedGeneration"))==workspaceGeneration_ &&
                    (!command.contains("expectedDetailRevision") ||
                        stateUnsigned(command.at("expectedDetailRevision"))==detailSceneRevision_);
                if (!objectLibrarySceneAdmitted() || !sameScene || (canvas && !editMode_) || !canvasDetailMatches()) {
                    reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale",
                        say(L"배치할 장면이 바뀌었거나 편집할 수 없습니다.",L"The scene changed or is unavailable for placement."),"STATE_CHANGED");
                    return;
                }
                command["expectedDetailRevision"]=stateWireUnsigned(detailSceneRevision_);
                if (!canvas) {
                    command.erase("objectLibraryCanvas");
                    command["placement"]=objectLibraryPlacement(std::nullopt);
                }
                command.erase("selection");
            }
        }
        if (action=="preset.upload") {
            const bool english=appSettingsSource && objectLibraryEnglish();
            if (!appSettingsSource || !settingsWindow_ || !settingsWindow_->isOpen()) {
                reject(E_ACCESSDENIED,"unsupported",english?L"Import presets from App settings.":
                    L"환경 설정에서 프리셋을 불러오세요."); return;
            }
            if (!validRequestIdentity(request)) throw E_INVALIDARG;
            try { stagedPreset=presetUpload_.receive(command); }
            catch (HRESULT code) {
                const bool busy=code==HRESULT_FROM_WIN32(ERROR_BUSY);
                reject(code,busy?"busy":"invalid",english?L"Could not transfer the preset file.":
                    L"프리셋 파일을 전송하지 못했습니다.",busy?"REQUEST_BUSY":"PRESET_UPLOAD_FAILED"); return;
            }
            if (!stagedPreset) {
                libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
                    {"durable",false},{"status","completed"},{"hresult",0}};
                settingsWindow_->postPresetUploadAck(libraryOperation_); return;
            }
            action="preset.importLocal";
            command={{"action",action},{"requestId",request}};
        }
        if (action=="detailScene.thumbnail" && appSettingsSource) {
            detailSceneThumbnailCommand(command);
            return;
        }
        if (action.starts_with("detailScene.")) {
            if (!appSettingsSource) reject(E_ACCESSDENIED,"unsupported",L"앱 환경 설정의 장면 탭에서 하위 장면을 선택하세요.");
            else detailSceneSettingsCommand(command);
            return;
        }
        if (appSettingsSource && (action=="scene.history" || action=="scene.undo" || action=="scene.redo" ||
            action.starts_with("objectEditor."))) {
            reject(E_ACCESSDENIED,"unsupported",L"이 명령은 객체 편집 창에서 사용할 수 있습니다.");
            return;
        }
        if (objectEditorCommand(command)) return;
        if (interactiveUserEditCommand(command,appSettingsSource)) return;
        if ((action=="userEdit.set" || action=="userEdit.pickFile") && command.contains("targetEpoch") &&
            stateUnsigned(command.at("targetEpoch"))!=workspaceEpoch_) {
            reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"invalid",L"노출 항목의 편집 대상이 변경되었습니다.");return;
        }
        if (appSettingsSource && (action=="userEdit.set" || action=="userEdit.pickFile") &&
            !settingsSceneOption(command.value("instanceId",std::string{}),command.value("controlId",std::string{}))) {
            reject(E_ACCESSDENIED,"unsupported",L"장면 탭에 공개된 옵션을 다시 선택하세요."); return;
        }
#if !WALLPAPER_HUD_STUDIO
        if (action=="asset.importImage" || action=="asset.saveSelection" || action=="asset.saveRevision" ||
            action=="asset.saveSceneRevision" || action=="studio.saveCurrent" || action=="asset.openForEditing" || action=="preset.openForEditing" ||
            action=="studio.openBlankScene" || action=="asset.saveLayout" || action=="asset.inspectEditable" || action=="asset.editorLayouts.apply") {
            reject(E_NOTIMPL,"unsupported",L"이 기능은 DMeloper's Wallpaper HUD Studio에서 사용할 수 있습니다."); return;
        }
#endif
        if (!stagedPreset && (action=="asset.importLocal" || action=="preset.importLocal" || action=="userEdit.pickFile") &&
            command.value("path",std::string{}).empty()) {
            bool imageFile=false;
            if (action=="userEdit.pickFile") {
                const auto instanceId=command.value("instanceId",std::string{});
                const auto controlId=command.value("controlId",std::string{});
                if (command.value("sceneId",std::string{})!=workspaceSceneId_ ||
                    !command.contains("expectedGeneration") || stateUnsigned(command["expectedGeneration"])!=workspaceGeneration_) {
                    reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"invalid",L"장면이 변경되었습니다. 공개 옵션을 다시 여세요."); return;
                }
                const auto userEdit=libraryModel_.value("userEdit",json::object());
                bool found=false;
                for (const auto& instance:userEdit.value("instances",json::array())) {
                    if (instance.value("instanceId",std::string{})!=instanceId) continue;
                    for (const auto& control:instance.value("controls",json::array()))
                        if (control.value("id",std::string{})==controlId) {
                            const auto kind=control.value("kind",std::string{});
                            found=kind=="imageFile" || kind=="launchTargetFile";
                            imageFile=kind=="imageFile";
                        }
                }
                if (!found) { reject(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),"target_missing",L"편집할 파일 항목을 찾지 못했습니다."); return; }
            }
            std::array<wchar_t,32768> path{};
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner=appSettingsSource && settingsWindow_ && settingsWindow_->isOpen()?settingsWindow_->handle():controls_;
            dialog.lpstrFile=path.data();
            dialog.nMaxFile=static_cast<DWORD>(path.size());
            const bool assetPicker=action=="asset.importLocal";
            const bool packagePicker=assetPicker || action=="preset.importLocal";
            const bool english=packagePicker && appSettingsSource && objectLibraryEnglish();
            if (assetPicker) {
                dialog.lpstrTitle=english?L"Select an asset to install":L"설치할 에셋 선택";
                dialog.lpstrFilter=english?L"HUD asset (*.hudasset)\0*.hudasset\0All files (*.*)\0*.*\0":
                    L"HUD 에셋 (*.hudasset)\0*.hudasset\0모든 파일 (*.*)\0*.*\0";
            } else if (packagePicker) {
                dialog.lpstrTitle=english?L"Select a preset to import":L"가져올 프리셋 선택";
                dialog.lpstrFilter=english?L"HUD preset (*.hudpreset)\0*.hudpreset\0All files (*.*)\0*.*\0":
                    L"HUD 프리셋 (*.hudpreset)\0*.hudpreset\0모든 파일 (*.*)\0*.*\0";
            } else {
                dialog.lpstrTitle=imageFile?L"이미지 선택":L"실행 대상 선택";
                dialog.lpstrFilter=imageFile?L"이미지 / GIF\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0모든 파일\0*.*\0":
                    L"모든 파일\0*.*\0";
            }
            dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
            if (!GetOpenFileNameW(&dialog)) {
                if (packagePicker && CommDlgExtendedError())
                    reject(E_FAIL,"failed",english?L"Could not open the file picker.":L"파일 선택 창을 열지 못했습니다.",
                        "PACKAGE_FILE_PICKER_FAILED");
                else reject(HRESULT_FROM_WIN32(ERROR_CANCELLED),"canceled",
                    english?L"File selection canceled.":L"파일 선택을 취소했습니다.");
                return;
            }
            const auto chosen=libraryUtf8(path.data());
            if (action=="userEdit.pickFile") {
                action="userEdit.set"; command["action"]=action; command["value"]=chosen;
            } else command["path"]=chosen;
        }
        if (action=="settings.open") {
            if (!settingsWindow_ || closing_ || closeRequested_) {
                reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",L"환경 설정창을 열 수 없습니다."); return;
            }
            openSettings();
            libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
                {"durable",false},{"status","completed"},{"hresult",0}};
            updateSettings(); return;
        }
        if (action=="settings.openLogFolder") {
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
            if (!appSettingsSource || !settingsWindow_ || !settingsWindow_->isOpen() || closing_ || closeRequested_) {
                reject(E_ACCESSDENIED,"unsupported",L"앱 환경 설정에서 로그 폴더를 열어 주세요."); return;
            }
            const bool english=objectLibraryEnglish();
            HRESULT opened=S_OK;
            try {
#if WALLPAPER_HUD_STUDIO
                const auto folder=LoggingSystem::instance().directory();
                if (folder.empty()) throw E_FAIL;
                std::filesystem::create_directories(profile_detail::ioPath(folder));
#else
                const auto folder=currentInstalledUserProfilePaths().logRoot;
                const auto directories=setup::holdSetupDirectories(folder,true);
                if (directories.empty()) throw E_ACCESSDENIED;
#endif
                SHELLEXECUTEINFOW launch{sizeof(launch)};
                launch.fMask=SEE_MASK_NOASYNC; launch.lpVerb=L"open"; launch.lpFile=folder.c_str(); launch.nShow=SW_SHOWNORMAL;
                if (!ShellExecuteExW(&launch)) {
                    const auto error=GetLastError(); throw error?HRESULT_FROM_WIN32(error):E_FAIL;
                }
            } catch (HRESULT code) { opened=code; }
              catch (const std::filesystem::filesystem_error& error) {
                  const auto code=error.code().value();
                  opened=code?HRESULT_FROM_WIN32(code):E_FAIL;
              }
              catch (...) { opened=E_FAIL; }
            if (FAILED(opened)) {
                reject(opened,"failed",english?L"Could not open the log folder.":L"로그 폴더를 열지 못했습니다.","LOG_FOLDER_OPEN_FAILED"); return;
            }
            try { HUD_LOG_EVENT(LogLevel::Info,"settings","log_folder_opened",{{"requestId",request}}); } catch (...) {}
            const auto message=english?L"Opened the log folder.":L"로그 폴더를 열었습니다.";
            libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
                {"durable",false},{"status","completed"},{"hresult",0},{"message",libraryUtf8(message)}};
            libraryMessage_=message; status(libraryMessage_);
            updateSettings(); return;
#else
            reject(E_NOTIMPL,"unsupported",L"지원하지 않는 명령입니다."); return;
#endif
        }
        if (action=="settings.openOfficialLink") {
            if (!appSettingsSource || !settingsWindow_ || !settingsWindow_->isOpen() || closing_ || closeRequested_) {
                reject(E_ACCESSDENIED,"unsupported",L"앱 환경 설정에서 공식 링크를 열어 주세요."); return;
            }
            const auto target=command.value("target",std::string{});
            const bool english=objectLibraryEnglish();
            std::wstring assetReleaseUrl;
            const wchar_t* url=nullptr;
            if (target=="project") url=L"https://github.com/d-meloper/dmelopers-wallpaper-hud";
            else if (target=="releases") url=L"https://github.com/d-meloper/dmelopers-wallpaper-hud/releases";
            else if (target=="notionIntroduction") url=L"https://aismash.notion.site/4312dc0bb4ae819d931efcbd5ab7bf07";
            else if (target=="notionReleaseNotes") url=L"https://aismash.notion.site/4312dc0bb4ae8187a6cec753fbe0e961";
            else if (target=="support") url=L"https://aismash.notion.site/4312dc0bb4ae81718450d7fb98bd5cb1?pvs=105";
            else if (target=="developer") url=english?L"https://linktr.ee/dmeloper.dev":L"https://litt.ly/dmeloper";
            else if (target=="encouragement") url=L"https://ko-fi.com/dmeloper";
            else if (target=="assetReleaseNotes") {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
                const auto& publisher=command.at("publisherId").get_ref<const std::string&>();
                const auto& package=command.at("packageId").get_ref<const std::string&>();
                const auto& version=command.at("packageVersion").get_ref<const std::string&>();
                const auto& revision=command.at("packageRevision");
                if (revision.is_number_unsigned() && publicCatalogSnapshot_.is_object()) {
                    for (const auto& item:publicCatalogSnapshot_.at("items")) {
                        if (item.at("kind")!="asset" || item.at("publisherId")!=publisher || item.at("packageId")!=package) continue;
                        for (const auto& entry:item.at("versions")) {
                            if (entry.at("packageVersion")!=version || entry.at("pin").at("revision")!=revision) continue;
                            assetReleaseUrl=libraryWide(entry.at("releaseUrl").get_ref<const std::string&>());
                            break;
                        }
                        break;
                    }
                }
#endif
                if (assetReleaseUrl.empty()) {
                    reject(E_INVALIDARG,"invalid",english?L"Could not find the asset's release notes.":L"에셋의 릴리즈 노트를 찾을 수 없습니다."); return;
                }
                url=assetReleaseUrl.c_str();
            }
            if (!url) { reject(E_INVALIDARG,"invalid",english?L"Unknown official link.":L"알 수 없는 공식 링크입니다."); return; }
            SHELLEXECUTEINFOW launch{sizeof(launch)};
            launch.fMask=SEE_MASK_NOASYNC; launch.lpVerb=L"open"; launch.lpFile=url; launch.nShow=SW_SHOWNORMAL;
            if (!ShellExecuteExW(&launch)) {
                const auto error=GetLastError();
                reject(error?HRESULT_FROM_WIN32(error):E_FAIL,"failed",
                    english?L"Could not open the official link.":L"공식 링크를 열지 못했습니다.","OFFICIAL_LINK_OPEN_FAILED"); return;
            }
            libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
                {"durable",false},{"status","completed"},{"hresult",0}};
            updateSettings(false); return;
        }
        if (action=="settings.refreshStartup") {
            if (!appSettingsSource || !settingsWindow_ || !settingsWindow_->isOpen() || closing_ || closeRequested_) return;
            const auto previous=startupRegistration_.status();
            startupRegistration_.refresh();
            if (std::string_view(previous)!=startupRegistration_.status()) updateSettings(false);
            return;
        }

        if (animationLoopCommand(command)) return;
        if (sceneHistoryCommand(command)) return;
        if (sceneHistory_.traversalPending() && action!="ui.consumeFields" && action!="app.snapshot" && action!="ui.ready") {
            reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",L"편집 기록 저장이 끝난 뒤 다시 시도하세요."); return;
        }
        if (action=="ui.consumeFields") {
            if (command.contains("requestIds") && command["requestIds"].is_array() && command["requestIds"].size()<=64)
                for (const auto& id:command["requestIds"]) if (id.is_string()) {
                    const auto found=fieldOperations_.find(id.get<std::string>());
                    if (found!=fieldOperations_.end() && found->second.value("terminal",false)) {
                        consumedFieldOperations_[found->first]=found->second; fieldOperations_.erase(found);
                    }
                }
            return;
        }
        if (action=="ui.navigation") {
            auto navigation=command.value("navigation",command.value("value",json::object()));
            const bool wasScenePage=settingsScenePageOpen();
            if (navigation.is_object() && navigation.value("page",std::string{})=="scene")
                navigation["page"]="object-library";
            queueNavigation(std::move(navigation));
            const bool scenePage=settingsScenePageOpen();
            if (!scenePage) settingsSceneInventory_.reset();
            if (scenePage!=wasScenePage) {
                updateSettings(false);
                if (scenePage) requestLibrarySnapshot(true);
            }
            return;
        }
        if (action=="settings.edit") {
            const auto intent=command.value("intent",std::string{});
            if (intent=="preview" || intent=="cancelPreview") {
                if (command.value("field",std::string{})=="fps") {
                    const auto owner=command.value("previewOwner",std::string{"settings"});
                    if (intent=="cancelPreview") cancelFpsPreview(owner);
                    else previewFps(command.value("value",json{}),owner);
                }
                return;
            }
            if (!intent.empty() && intent!="commit") { reject(E_INVALIDARG,"invalid",L"지원하지 않는 입력 의도입니다."); return; }
            const auto code=queueSettingField(command);
            if (FAILED(code)) {
                const auto* errorCode=code==E_INVALIDARG?"SETTINGS_INVALID_VALUE":"SETTINGS_SAVE_UNAVAILABLE";
                if (!command.value("internal",false) && fieldOperations_.size()<64)
                    fieldOperations_[request]={{"requestId",request},{"field",command.value("field",std::string{})},
                        {"terminal",true},{"durable",false},{"phase","terminal"},{"hresult",static_cast<std::int32_t>(code)},
                        {"errorCode",errorCode},
                        {"message",libraryUtf8(code==E_INVALIDARG?L"설정값과 범위를 확인하세요.":L"설정값을 접수하지 못했습니다.")}};
                reject(code,"invalid",code==E_INVALIDARG?L"설정값과 범위를 확인하세요.":L"설정값을 접수하지 못했습니다. 진행 중인 작업이 끝난 뒤 다시 시도하세요.",errorCode);
                // Rejection is not an admitted save owner; this single response
                // is delivered through the existing operation channel.
            }
            return;
        }
        if (action=="ui.ready" || action=="app.snapshot") {
            libraryOperation_={{"requestId",request},{"action",action},{"phase","terminal"},{"terminal",true},
                {"durable",false},{"status","completed"},{"committedRevision",workspaceGeneration_},{"hresult",0}};
            updateSettings(false); return;
        }
        const bool inspection=action=="app.operation" || action=="app.cancel" || action=="app.recovery";
        const bool planQuery=action=="preset.planApply" || action=="preset.planExport" || action=="asset.planUpdateAll" || planAssetDeletion;
        if (!libraryService_ || !libraryInitialized_ || (!inspection && (libraryBusy_ || waitingObjectLibrarySave ||
            environmentQueue_.hasPendingFields() || restoring_ || loading_ || closing_ || closeRequested_))) {
            reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",L"진행 중인 작업이 끝난 뒤 다시 시도하세요."); return;
        }
#if WALLPAPER_HUD_STUDIO
        const bool studioParticleEdit=action=="scene.audioPlaylist" || action=="scene.audioPlayback" || action=="scene.particleDefinition" || action=="scene.particlePlayback" ||
            (action=="scene.component" && (command.value("type",std::string{})=="particle-playback" ||
             command.value("type",std::string{})=="audio-playback"));
#else
        constexpr bool studioParticleEdit=false;
#endif
        if (!inspection && !studioParticleEdit && action!="settings.edit" && action!="userEdit.set" && action!="studio.saveCurrent" &&
            action!="studio.openBlankScene" && action!="app.alignDevelopmentRevisions" && !action.starts_with("asset.") && !action.starts_with("preset.") &&
            action!="objectLibrary.save" && action!="objectLibrary.add" &&
            action!="objectLibrary.rename" && action!="objectLibrary.delete" &&
            action!=edit_mode::placeInstalledPrefabAction &&
            action!="app.recover" && action!="app.applyBundledPreset" &&
            action!="library.recoverCatalog") {
            reject(E_NOTIMPL,"unsupported",L"지원하지 않는 명령입니다."); return;
        }
        const bool recovery=action=="app.recover" || action=="library.recoverCatalog";
        const bool writesScene=libraryActionWritesScene(action,command);
        const auto settingsField=command.value("field",std::string{});
        const bool environmentOnly=action=="settings.edit" && (settingsField=="language" || settingsField=="appearance" ||
            (developmentLoggingAvailable && settingsField=="debugLogging"));
        const bool catalogOnly=libraryActionUpdatesCatalogCard(action) ||
            action=="preset.importLocal" || action=="preset.exportLocal" ||
            (action=="asset.importLocal" && !writesScene) || action=="asset.importImage" ||
            action=="asset.importSource" || action=="preset.importSource" || action=="app.alignDevelopmentRevisions";
        if (permanentAssetDeletion) {
            if (!appSettingsSource || !settingsWindow_ || !settingsWindow_->isOpen()) {
                reject(E_ACCESSDENIED,"unsupported",L"앱 환경 설정에서 에셋 삭제를 요청하세요."); return;
            }
            if (!command.contains("id") || !command.at("id").is_string() ||
                !validRequestIdentity(command.at("id").get_ref<const std::string&>()) ||
                !command.contains("sceneId") || !command.at("sceneId").is_string() || !command.contains("expectedGeneration") ||
                (applyAssetDeletion && (!command.contains("planToken") || !command.at("planToken").is_string()))) throw E_INVALIDARG;
            if (command.at("sceneId")!=workspaceSceneId_ || stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_) {
                reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale",L"삭제를 확인할 장면이 변경되었습니다.","STATE_CHANGED"); return;
            }
        }
        if (action=="asset.refreshResources" && command.contains("expectedEditModeBaseHash") &&
            (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
        if (action=="preset.apply" && command.value("requirePublishedPreset",false) &&
            (command.at("sceneId")!=workspaceSceneId_ || stateUnsigned(command.at("targetEpoch"))!=workspaceEpoch_ ||
                stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_)) {
            reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale",L"적용할 장면이 변경되었습니다.","STATE_CHANGED");
            return;
        }
        if ((action=="asset.planUpdateAll" || action=="asset.updateAll" || action=="asset.editorLayouts.apply") &&
            (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
        if ((action=="preset.save" || action=="preset.update") &&
            (command.value("sceneId",workspaceSceneId_)!=workspaceSceneId_ ||
             (command.contains("expectedGeneration") && stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_))) {
            reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale",L"저장할 장면이 변경되었습니다. 확인창을 닫고 다시 시도하세요.","STATE_CHANGED");
            return;
        }
        // Snapshot autosaves and scene/library transactions share one scene
        // write grant. Read-only inspections and unrelated catalog/environment
        // commands need no scene durability barrier.
        if (!inspection && !planQuery && !environmentOnly && !recovery && writesScene &&
            deferForInteractiveSave(command,appSettingsSource,installedPrefabPlacement)) return;
        if (!inspection && !planQuery && !recovery && !environmentOnly && !catalogOnly && !stateWritable_) {
            reject(E_ACCESSDENIED,"read_only",L"장면 저장이 중단된 상태입니다. 원본 저장 자료를 유지합니다."); return;
        }
        if (action=="settings.edit" && command.value("field",std::string{})=="fps" && command.contains("value") && command["value"].is_string()) {
            const auto raw=command["value"].get<std::string>(); std::size_t end{};
            const auto value=std::stoi(raw,&end); if (end!=raw.size()) throw E_INVALIDARG;
            command["value"]=value;
        }
        if (!inspection && !planQuery && !writesObjectLibrary) {
            cancelProjectPreviews();cancelFpsPreview();
            if (action!="userEdit.set") cancelDrag();
        }
        if (action=="asset.add") { command["x"]=screen_.width()/2; command["y"]=screen_.height()/2; }
        if (action=="preset.apply" || action=="asset.applyLayout" || action=="asset.update" ||
            action=="asset.updateAll" || applyAssetDeletion ||
            action=="asset.saveSceneRevision" || action=="studio.saveCurrent" || action=="asset.openForEditing" ||
            action=="studio.openBlankScene" || action=="preset.save" || action=="preset.update" || action=="asset.saveSelection" || action=="asset.saveRevision" ||
            action=="asset.saveLayout" || action=="asset.refreshResources" || action=="asset.setImageSource" || action=="app.applyBundledPreset") {
            if (!resolveWorkspaceDrafts()) { reject(HRESULT_FROM_WIN32(ERROR_CANCELLED),"canceled",L"미적용 입력을 처리한 뒤 다시 시도하세요."); return; }
        }
        if (action=="asset.importImage") {
            std::array<wchar_t,32768> path{};
            OPENFILENAMEW dialog{sizeof(dialog)}; dialog.hwndOwner=controls_; dialog.lpstrFile=path.data(); dialog.nMaxFile=static_cast<DWORD>(path.size());
            dialog.lpstrTitle=L"에셋으로 등록할 이미지 / GIF";
            dialog.lpstrFilter=L"이미지 / GIF\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0모든 파일\0*.*\0";
            dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
            if (!GetOpenFileNameW(&dialog)) { reject(HRESULT_FROM_WIN32(ERROR_CANCELLED),"canceled",L"이미지 선택을 취소했습니다."); return; }
            command["path"]=libraryUtf8(path.data());
            if (!command.contains("name") || command["name"].get<std::string>().empty()) command["name"]=libraryUtf8(std::filesystem::path(path.data()).stem().wstring());
        }
        if (action=="preset.changeThumbnail") {
            if (!appSettingsSource || !settingsWindow_ || !settingsWindow_->isOpen() || command.contains("path")) {
                reject(E_ACCESSDENIED,"unsupported",L"환경 설정에서 프리셋 썸네일을 선택하세요."); return;
            }
            const auto& id=command.at("id").get_ref<const std::string&>();
            if (!validRequestIdentity(id) || !command.at("devRevision").is_string() || !command.at("hash").is_string())
                throw E_INVALIDARG;
            const auto english=objectLibraryEnglish();
            using Microsoft::WRL::ComPtr;
            ComPtr<IFileOpenDialog> picker;
            const auto check=[](HRESULT code) { if (FAILED(code)) throw code; };
            check(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&picker)));
            const std::array<COMDLG_FILTERSPEC,1> filters{{{english?L"Images":L"이미지",L"*.png;*.jpg;*.jpeg;*.bmp;*.gif"}}};
            check(picker->SetFileTypes(static_cast<UINT>(filters.size()),filters.data()));
            check(picker->SetOptions(FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR|FOS_STRICTFILETYPES));
            check(picker->SetTitle(english?L"A 16:10 aspect ratio is recommended for preset thumbnails.":
                L"프리셋 썸네일은 16:10 비율을 권장합니다."));
            const auto shown=picker->Show(settingsWindow_->handle());
            if (shown==HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                reject(shown,"canceled",L"이미지 선택을 취소했습니다."); return;
            }
            check(shown);
            if (libraryBusy_ || closing_ || closeRequested_) {
                reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",L"진행 중인 작업이 끝난 뒤 다시 시도하세요."); return;
            }
            ComPtr<IShellItem> selected;
            check(picker->GetResult(&selected));
            PWSTR raw{};
            check(selected->GetDisplayName(SIGDN_FILESYSPATH,&raw));
            std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> path(raw,&CoTaskMemFree);
            if (!path) throw E_FAIL;
            command["path"]=libraryUtf8(path.get());
        }
        if (action=="preset.exportLocal" && appSettingsSource && command.value("path",std::string{}).empty()) {
            if (!settingsWindow_ || !settingsWindow_->isOpen()) {
                reject(E_ACCESSDENIED,"unsupported",L"환경 설정에서 내보낼 프리셋을 선택하세요."); return;
            }
            std::array<wchar_t,32768> path{};
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner=settingsWindow_->handle();
            dialog.lpstrFile=path.data();
            dialog.nMaxFile=static_cast<DWORD>(path.size());
            dialog.lpstrFilter=L"프리셋 (*.hudpreset)\0*.hudpreset\0";
            dialog.lpstrDefExt=L"hudpreset";
            dialog.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
            if (!GetSaveFileNameW(&dialog)) {
                const auto error=CommDlgExtendedError();
                reject(error?E_FAIL:HRESULT_FROM_WIN32(ERROR_CANCELLED),error?"failed":"canceled",
                    error?L"프리셋 저장 위치를 선택하지 못했습니다.":L"내보내기를 취소했습니다.");
                return;
            }
            if (libraryBusy_ || closing_ || closeRequested_) {
                reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",L"진행 중인 작업이 끝난 뒤 다시 시도하세요."); return;
            }
            if (std::filesystem::exists(profile_detail::ioPath(std::filesystem::path(path.data())))) {
                reject(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS),"failed",
                    L"같은 이름의 파일이 있습니다. 새 파일 이름을 선택하세요.","PRESET_EXPORT_DESTINATION_EXISTS"); return;
            }
            command["path"]=libraryUtf8(path.data());
        }
        SceneSnapshot::Ref frozenScene;
        std::shared_ptr<ImageDetailsPreviewPixels> thumbnail;
        if (permanentAssetDeletion) {
            frozenScene=sceneHistory_.acceptedSnapshot();
            if (!frozenScene || frozenScene->header().sceneId!=workspaceSceneId_ || frozenScene->generation()!=workspaceGeneration_ ||
                command.at("sceneId")!=workspaceSceneId_ || stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_) {
                reject(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale",L"삭제를 확인할 장면이 변경되었습니다.","STATE_CHANGED"); return;
            }
        }
        if (savingObjectLibrary) {
            auto& prompt=*objectLibrarySavePrompt_;
            if (prompt.previewPending) {
                // The queued selection refresh will attempt the preview even
                // if WebView confirms the name before that frame is ready.
                prompt.saveAfterPreview=std::move(command);
                return;
            }
            frozenScene=sceneHistory_.acceptedSnapshot();
            thumbnail=prompt.preview;
        }
        if (action=="preset.save") thumbnail=captureSceneThumbnail();
        ProbeState snapshot;
        if (writesObjectLibrary || permanentAssetDeletion) {
            snapshot.sceneId=workspaceSceneId_;
            snapshot.generation=workspaceGeneration_;
        } else snapshot=workspaceSnapshot();
        if (action=="userEdit.set" && input_.dragActive()) {
            // A public option does not commit an in-progress gesture's transient pose.
            const auto retainPose=[&](ObjectId id,const Object& original) {
                const auto found=std::find_if(snapshot.objects.begin(),snapshot.objects.end(),[&](const auto& object){return object.id==id;});
                if (found!=snapshot.objects.end()) {ItemManager::copyItemPose(found->transform,original);found->transform.monitorId=original.monitorId;}
            };
            for (const auto& [id,original]:groupDragLocal_) retainPose(id,original);
        }
        std::vector<ObjectId> selection;
        if (!writesObjectLibrary && !permanentAssetDeletion && !command.contains("selection"))
            selection.assign(selectionManager_.ids().begin(),selectionManager_.ids().end());
        if (command.contains("selection") && !permanentAssetDeletion && (!writesObjectLibrary || savingObjectLibrary)) {
            if (!command["selection"].is_array() || command["selection"].size()>4096) throw E_INVALIDARG;
            for (const auto& value:command["selection"]) {
                const auto id=stateUnsigned(value);
                if (!sceneManager_.graph().contains(id)) { reject(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),"target_missing",L"선택한 객체가 더 이상 없습니다."); return; }
                selection.push_back(id);
            }
        }
        command["selection"]=selection;
        if (!command.contains("sceneId")) command["sceneId"]=snapshot.sceneId;
        if (!command.contains("expectedGeneration")) command["expectedGeneration"]=snapshot.generation;
        else command["expectedGeneration"]=stateUnsigned(command["expectedGeneration"]);
        if (!writesScene || applyAssetDeletion) command["targetEpoch"]=stateWireUnsigned(workspaceEpoch_);
        std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
        if (!writesObjectLibrary && !planAssetDeletion) for (const auto& object:sceneManager_.objects())
            if (object.basic.image && !object.basic.image->path.empty()) images[object.basic.image->path]=object.image();
        // The core resolves exactly one instance from this frozen selection, or an explicit instanceId.
        auto userEditBase=action=="userEdit.set"?std::optional<ProbeState>(snapshot):std::nullopt;
        const bool scenePreviouslyPersisted=permanentAssetDeletion && sceneHistory_.durableSnapshot()!=nullptr;
        if (libraryService_->submit(command,std::move(snapshot),std::move(selection),std::move(images),
                std::move(stagedPreset),std::move(frozenScene),std::move(thumbnail),{},scenePreviouslyPersisted)) {
            if (action=="userEdit.set") {libraryRollback_=std::move(userEditBase);libraryUserEditApplied_.reset();}
            if (!inspection) {
                libraryDrafts_.clear();
                const bool blockSceneControls=studioValidationLive() && action!="userEdit.set" && writesScene;
                if (blockSceneControls) for (const auto window:children_) {
                    wchar_t kind[32]{}; GetClassNameW(window,kind,32);
                    if (!_wcsicmp(kind,L"EDIT") && SendMessageW(window,EM_GETMODIFY,0,0)) libraryDrafts_.push_back({window,text(window)});
                }
                libraryBusy_=true; libraryBusyWritesScene_=writesScene; libraryBusyAction_=action; libraryBusyRequest_=request;
                libraryBusyFromSettings_=appSettingsSource;
                libraryMessage_=L"";
                if (blockSceneControls) {libraryControlsDisabled_=true;stateUi(false);}
                libraryOperation_={{"requestId",request},{"action",action},{"phase","queued"},{"terminal",false},{"durable",false}};
            }
            // The service owns completion after admission. A failed settings
            // update must preserve the queued receipt and the worker's result.
            try { updateSettings(!writesObjectLibrary); }
            catch (const std::exception& error) {
                try { HUD_LOG_EVENT(LogLevel::Error,"bridge","request_publication_failed",
                    {{"requestId",request},{"action",action},{"error",error.what()}}); } catch (...) {}
            } catch (...) {
                try { HUD_LOG_EVENT(LogLevel::Error,"bridge","request_publication_failed",
                    {{"requestId",request},{"action",action}}); } catch (...) {}
            }
        } else if (canvasInstalledPrefab) reject(HRESULT_FROM_WIN32(ERROR_BUSY),"busy",objectLibraryEnglish()?
            L"The object placement could not start. Try again after the current work finishes.":
            L"객체 배치를 시작하지 못했습니다. 진행 중인 작업이 끝난 뒤 다시 시도하세요.");
    } catch (HRESULT error) { reject(error,"invalid",L"명령의 대상이나 입력값이 올바르지 않습니다."); }
      catch (...) { reject(E_INVALIDARG,"invalid",L"명령의 대상이나 입력값이 올바르지 않습니다."); }
}
void Probe::applyStartupContent() {
    if (!libraryService_ || !libraryInitialized_ || !stateReady_ || restoring_ || loading_ ||
        libraryBusy_ || libraryClosing_ || closing_ || closeRequested_ || !stateWritable_) return;
#if WALLPAPER_HUD_STUDIO
    if (studioBootstrapDone_ || studioSourceImportFailed_ || studioSourceImportInFlight_) return;
    if (studioSourceImportIndex_<studioSourceImports_.size()) {
        const auto& [action,path]=studioSourceImports_[studioSourceImportIndex_];
        studioSourceImportInFlight_=true;
        settingsCommand({{"action",action},{"path",profile_detail::utf8(path.wstring())}});
        if (!libraryBusy_) {
            studioSourceImportInFlight_=false;
            if (studioSourceOptionalStart_ && studioSourceImportIndex_>=*studioSourceOptionalStart_) {
                studioSourceUpdateFailed_=true; ++studioSourceImportIndex_; applyStartupContent();
            } else { studioSourceImportFailed_=true; stateWritable_=false; }
        }
        return;
    }
    if (!studioSourceImports_.empty() && !studioSourceUpdateFailed_) {
        try {
            const auto marker=studioProfileRoot_/studioBootstrap::sourceImportMarker;
            auto pending=marker; pending+=L".pending";
            profile_detail::write(pending,"block:r1.dev.40\nsponge:r1.dev.40\nclock-text:r1.dev.40\nblock-preset:r1.dev.40\nsponge-preset:r1.dev.40\n");
            profile_detail::move(pending,marker,false);
            studioSourceImports_.clear(); studioSourceImportIndex_=0;
        } catch (...) {
            studioSourceUpdateFailed_=true;
            status(L"Studio 소스 등록 완료 표식을 저장하지 못했습니다. 다음 실행에서 다시 등록합니다.");
        }
    }
    studioBootstrapDone_=true;
    if (studioSourceUpdateFailed_)
        status(L"새 에셋 소스 등록을 마치지 못했습니다. 기존 편집 자료를 유지하며 다음 실행에서 다시 시도합니다.");
    requestLibrarySnapshot(true);
    updateSettings();
#else
    if (!bundleApplyPending_) return;
    bundleApplyPending_=false;
    settingsCommand({{"action","app.applyBundledPreset"},{"path",profile_detail::utf8(bundledManifest_.wstring())}});
#endif
}
void Probe::resumeInstalledPrefabPlacement() {
    if (!pendingInstalledPrefabPlacement_) return;
    if (closing_ || closeRequested_ || libraryClosing_) {
        pendingInstalledPrefabPlacement_.reset();
        return;
    }
    if (libraryBusy_ || editModePointerActive() || !IsWindowEnabled(controls_)) return;
    auto command=std::exchange(pendingInstalledPrefabPlacement_,std::nullopt);
    settingsCommand(std::move(*command),false,false,true);
}

void Probe::receiveLibrary() {
    if (!libraryService_ || closing_) return;
    while (auto result=libraryService_->take()) {
        const auto action=result->command.value("action",std::string{});
        if (action=="objectLibrary.thumbnail") {
            if (settingsWindow_ && result->terminal) {
                const bool succeeded=SUCCEEDED(result->result.code);
                const auto status=succeeded?"completed":result->result.status=="canceled"?"canceled":"failed";
                settingsWindow_->postThumbnail({{"kind","objectLibraryThumbnail"},
                    {"requestId",result->requestId},{"id",result->command.value("id",std::string{})},{"status",status},
                    {"source",succeeded && result->model.is_object()?result->model.value("source",std::string{}):std::string{}}});
            }
            libraryService_->consume(result->requestId,result->internal);
            continue;
        }
        if (receiveDetailSceneThumbnail(*result)) {
            libraryService_->consume(result->requestId,result->internal);
            continue;
        }
        if (receiveEnvironment(*result)) continue;
#if WALLPAPER_HUD_STUDIO
        if (!studioValidationLive() && result->model.is_object()) {
            if (const auto workspace=result->model.find("studioWorkspace");workspace!=result->model.end())
                omitStudioPanelDetails(*workspace);
        }
        const bool resourceDiagnosticsChanged=!result->objectLibraryCatalogOnly && studioValidationLive() &&
            result->terminal && result->model.is_object() &&
            result->model.contains("assetResourceDiagnostics") &&
            libraryModel_.value("assetResourceDiagnostics",nlohmann::json::array())!=result->model.at("assetResourceDiagnostics");
#endif
        if (result->requestId==librarySnapshotRequest_) {
            if (result->terminal) {
                librarySnapshotRequest_.clear();
                const auto submitted=std::exchange(librarySnapshotScene_,{});
                const bool sameTarget=result->command.value("sceneId",std::string{})==workspaceSceneId_ &&
                    result->command.value("targetEpoch",nlohmann::json{})==stateWireUnsigned(workspaceEpoch_);
                const auto& accepted=sceneHistory_.acceptedSnapshot();
                const bool latestGeneration=stateUnsigned(result->command.at("expectedGeneration"))==workspaceGeneration_;
                // A selection or scalar edit can advance generation without
                // changing the authority compiled from the submitted scene.
                const bool current=sameTarget && (latestGeneration ||
                    (!librarySnapshotDirty_ && submitted && accepted && accepted->generation()==workspaceGeneration_ &&
                        sameInteractiveBindingContext(*submitted,*accepted,nullptr)));
                if (current && result->model.is_object()) {
                    librarySnapshotDirty_=librarySnapshotForced_=false;
                    libraryModel_=std::move(result->model);
#if WALLPAPER_HUD_STUDIO
                    if (studioValidationLive()) {
                        studioWorkspaceDirty_=std::move(result->studioWorkspaceDirty);
                        const auto workspace=libraryModel_.find("studioWorkspace");
                        // A projection already queued while hidden may finish after the tray opens the panel.
                        if (studioValidationOpen_ && workspace!=libraryModel_.end() && workspace->is_object() &&
                            workspace->contains("sceneId") && !workspace->contains("scriptSummary")) librarySnapshotDirty_=true;
                    }
                    if (resourceDiagnosticsChanged) information();
#endif
                    if (result->userEditBindings && result->userEditBindings->sceneId==workspaceSceneId_) {
                        noteObjectEditorBindingResult(true);
                        installInteractiveBindings(result->userEditBindings,true);
                        if (accepted && accepted->generation()==workspaceGeneration_) retainPlacementBindingsFor(*accepted);
                    } else if (const auto edit=libraryModel_.find("userEdit");edit!=libraryModel_.end() && edit->is_object()) {
                        const auto diagnostics=edit->find("diagnostics");
                        const bool failed=diagnostics!=edit->end() && diagnostics->is_array() &&
                            std::ranges::any_of(*diagnostics,[](const auto& row) {
                                return row.is_object() && row.value("warningCode",std::string{})=="USER_EDIT_MODEL_UNAVAILABLE";
                            });
                        if (failed) {
                            if (latestGeneration) noteObjectEditorBindingResult(false);
                            else librarySnapshotDirty_=true;
                        }
                    }
                }
                else librarySnapshotDirty_=true;
                libraryService_->consume(result->requestId,result->internal);
                updateSettings();
                if (librarySnapshotDirty_) requestLibrarySnapshot();
            }
            continue;
        }
        const bool ownRequest=libraryBusy_ && libraryBusyRequest_==result->requestId;
        const bool fromSettings=ownRequest && libraryBusyFromSettings_;
        const bool permanentAssetDeletion=action==permanentAssetDeleteAction;
        const bool audioComponentEdit=action=="scene.component" &&
            result->command.value("type",std::string{})=="audio-playback";
        const bool galleryMutation=gallery_profile::isMutation(action);
        if (gallery_profile::isLayoutMutation(action)) {
            if (ownRequest) { libraryBusy_=libraryBusyFromSettings_=false; libraryBusyAction_.clear(); libraryBusyRequest_.clear(); }
            finishObjectEditorGalleryMutation(*result);
            libraryService_->consume(result->requestId,result->internal);
            continue;
        }
        const bool libraryPlacement=action=="objectLibrary.add" || action==edit_mode::placeInstalledPrefabAction;
        const bool localSceneEdit=action=="userEdit.set" || audioComponentEdit || action=="objectEditor.galleryDelete" || libraryPlacement;
        if (!result->terminal) {
            if (ownRequest && result->phase=="prepared") {
                const bool stale=result->command.value("sceneId",workspaceSceneId_)!=workspaceSceneId_ ||
                    (result->command.contains("expectedGeneration")?stateUnsigned(result->command["expectedGeneration"]):workspaceGeneration_)!=workspaceGeneration_ ||
                    (permanentAssetDeletion && stateUnsigned(result->command.at("targetEpoch"))!=workspaceEpoch_) ||
                    (libraryPlacement && (stateUnsigned(result->command.at("targetEpoch"))!=workspaceEpoch_ ||
                        stateUnsigned(result->command.at("expectedDetailRevision"))!=detailSceneRevision_)) ||
                    (action==edit_mode::placeInstalledPrefabAction && (!editMode_ || assetSceneActive()));
                auto applied=stale?HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH):S_OK;
                if (!stale && libraryPlacement) applied=applyObjectLibraryPlacement(*result);
                else if (!stale && result->result.scene) {
                    if (!localSceneEdit || !libraryRollback_) libraryRollback_=workspaceSnapshot();
                    libraryRollbackImages_.clear();
                    for (const auto& object:sceneManager_.objects()) if (object.basic.image && !object.basic.image->path.empty())
                        libraryRollbackImages_[object.basic.image->path]=object.image();
                    // The display acknowledgement still allows the profile commit to roll back.
                    if (!localSceneEdit) {
                        libraryRollbackDetailScene_=activeDetailSceneId();
                        if (editMode_) libraryRollbackEditMode_=LibraryEditModeRollback{std::exchange(editModeClipboard_,std::nullopt)};
                    }
                    applied=localSceneEdit?
                        applyUserEditScene(*result->result.scene,result->images,libraryRollback_?&*libraryRollback_:nullptr,&result->preparedTexts):
                        applyLibraryScene(*result->result.scene,result->images,true,false,nullptr,&result->preparedTexts,
                            nullptr,std::nullopt,action=="preset.apply");
                    if (FAILED(applied) && !localSceneEdit && libraryRollbackEditMode_) {
                        editModeClipboard_=std::move(libraryRollbackEditMode_->clipboard);
                        libraryRollbackEditMode_.reset();
                    }
                    if (localSceneEdit && SUCCEEDED(applied)) libraryUserEditApplied_=*result->result.scene;
                }
                if (!libraryService_->ack(result->requestId,applied) && libraryPlacement && SUCCEEDED(applied))
                    restoreObjectLibraryPlacement();
            } else if (result->phase=="prepared") libraryService_->ack(result->requestId,HRESULT_FROM_WIN32(ERROR_CANCELLED));
            if (ownRequest) libraryOperation_={{"requestId",result->requestId},{"action",action},{"phase",result->phase},{"terminal",false},{"durable",false}};
            if (!libraryPlacement) updateSettings(false);
            continue;
        }
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        receivePublicCatalogInstallResult(*result);
#endif
        libraryInitialized_=true;
        const bool inspectionReply=action=="app.cancel" || action=="app.operation";
        if (result->objectLibraryCatalogOnly) {
            // A library card can settle while local scene edits advance. Merge
            // only the catalog data and resource pins owned by this result.
            if (const auto cards=result->model.find("objectLibrary");cards!=result->model.end())
                libraryModel_["objectLibrary"]=std::move(*cards);
            libraryModel_["resourcePinsAvailable"]=result->model.value("resourcePinsAvailable",true);
            libraryPins_=std::move(result->pins);
        } else if (!inspectionReply) {
            const bool staleSceneProjection=isPublishedPackageInstallAction(action) || action=="preset.planStagedDependencies" ||
                (!libraryActionWritesScene(action,result->command) && !result->result.scene &&
                result->command.contains("targetEpoch") &&
                result->command.contains("expectedGeneration") &&
                (result->command.at("targetEpoch")!=stateWireUnsigned(workspaceEpoch_) ||
                 result->command.value("sceneId",std::string{})!=workspaceSceneId_ ||
                 (result->command.at("expectedGeneration")!=workspaceGeneration_ &&
                   result->command.at("expectedGeneration")!=stateWireUnsigned(workspaceGeneration_))));
            if (staleSceneProjection) {
                // A catalog result still owns its cards and operation status.
                // Keep the newer scene's editing authority and published values.
                if (result->model.is_object()) for (const auto* key:{"userEdit","studioWorkspace","activePreset"}) {
                    const auto current=libraryModel_.find(key);
                    if (current==libraryModel_.end()) result->model.erase(key);
                    else result->model[key]=*current;
                }
                librarySnapshotDirty_=true;
            }
            if (result->model.is_object()) libraryModel_=std::move(result->model);
#if WALLPAPER_HUD_STUDIO
            if (!staleSceneProjection && studioValidationLive()) studioWorkspaceDirty_=std::move(result->studioWorkspaceDirty);
#endif
            if (!staleSceneProjection && result->userEditBindings &&
                (!libraryPlacement || (!result->rollback && result->userEditBindings!=userEditBindings_)))
                installInteractiveBindings(result->userEditBindings);
            libraryPins_=std::move(result->pins);appSettings_=std::move(result->settings);
            configureDesktopPlayback();
        }
        applyDebugLoggingPreference(appSettings_);
        if (ownRequest && libraryPlacement && objectLibraryPlacementRollback_ &&
            (result->rollback || !result->durable || FAILED(result->result.code))) {
            restoreObjectLibraryPlacement(result->rollback && result->result.scene?&*result->result.scene:nullptr,
                result->rollback && !result->images.empty()?&result->images:nullptr);
        } else if (!libraryPlacement && result->rollback && result->result.scene) {
            const auto& rollbackImages=result->images.empty()?libraryRollbackImages_:result->images;
            const bool restoreTarget=ownRequest && libraryRollback_ &&
                result->result.scene->sceneId==libraryRollback_->sceneId &&
                result->result.scene->generation==libraryRollback_->generation;
            const bool restoreEditMode=restoreTarget && libraryRollbackEditMode_.has_value();
            const auto restored=localSceneEdit?
                applyUserEditScene(*result->result.scene,rollbackImages,libraryUserEditApplied_?&*libraryUserEditApplied_:nullptr):
                applyLibraryScene(*result->result.scene,rollbackImages,true,restoreEditMode,nullptr,nullptr,nullptr,
                    restoreTarget?libraryRollbackDetailScene_:std::nullopt);
            if (FAILED(restored)) { stateWritable_=false; libraryMessage_=L"이전 장면 표시를 복구하지 못했습니다. 원본을 보존하며 저장을 중단합니다."; }
            else {
                acceptDurableScene(*result->result.scene,rollbackImages,false);
                if (restoreEditMode && editMode_ && libraryRollbackEditMode_->clipboard &&
                    libraryRollbackEditMode_->clipboard->scene==workspaceSceneId_) {
                    editModeClipboard_=std::move(libraryRollbackEditMode_->clipboard);
                    editModeClipboard_->epoch=workspaceEpoch_;
                }
            }
        }
        if (SUCCEEDED(result->result.code) && result->durable && result->result.scene) {
            const bool replace=action=="preset.apply" || action=="asset.openForEditing" ||
                action=="preset.openForEditing" || action=="studio.openBlankScene" || action=="app.applyBundledPreset" || action=="app.recover";
            const auto* previous=fromSettings && !replace && !libraryPlacement?sceneHistory_.acceptedState():nullptr;
            const bool changedFromSettings=previous &&
                (previous->sceneId!=result->result.scene->sceneId ||
                    (previous->generation<result->result.scene->generation &&
                        !SceneEditSystem::sameContent(*previous,*result->result.scene)));
            if (replace || changedFromSettings) sceneHistory_.clear();
            if (ownRequest && libraryPlacement && objectLibraryPlacementRollback_) {
                auto& placement=*objectLibraryPlacementRollback_;
                acceptDurableScene(*result->result.scene,result->images,true,result->preparedSceneSnapshot,std::move(placement.selection));
                // The prepared frame already published the selection. Advance the
                // binding and editor command scopes without composing that frame again.
                userEditBindings_=std::move(placement.bindings);
                installInteractiveBindings(result->userEditBindings,true,false);
                followSceneSelection(SceneSelectionRefresh::None);
            } else acceptDurableScene(*result->result.scene,result->images,
                !replace && !galleryMutation && !permanentAssetDeletion && (!fromSettings || libraryPlacement));
            if (replace && editMode_) setEditMode(false);
            if (action=="app.recover") stateWritable_=true;
        }
        if (ownRequest && permanentAssetDeletion && SUCCEEDED(result->result.code) && result->durable) {
            sceneHistory_.clear();
            refreshHistoryButtons();
        }
        if (action=="objectLibrary.save" && ownRequest && SUCCEEDED(result->result.code) && result->durable)
            objectLibrarySavePrompt_.reset();
        if (action=="objectEditor.galleryDelete" && SUCCEEDED(result->result.code) && result->durable) {
            const auto& asset=result->command.at("assetId").get_ref<const std::string&>();
            const auto keys=gallery_profile::deleteKeys(result->command);
            if (editModeClipboard_ && std::ranges::any_of(editModeClipboard_->nodes,[&](const auto& node) {
                return node.galleryLayer.contains("image") &&
                    keys.contains(node.galleryLayer.at("image").at("key").template get_ref<const std::string&>());
            })) editModeClipboard_.reset();
            sceneHistory_.transformHistory([&](const SceneSnapshot::Ref& snapshot) -> SceneSnapshot::Ref {
                if (!gallery_scene::referencesImages(snapshot->metadataRoot(),keys)) return snapshot;
                auto candidate=snapshot->materialize();
                return gallery_scene::deleteImages(candidate,asset,keys)?SceneSnapshot::fromState(candidate):snapshot;
            });
        }
#if WALLPAPER_HUD_STUDIO
        if (ownRequest && audioComponentEdit)
            completeAudioComponentEdit(result->requestId,result->result.code,result->durable);
#endif
        if (ownRequest) {
            const bool resumeParticlePreparation=libraryRollback_ &&
                ((workspaceSceneId_==libraryRollback_->sceneId && workspaceGeneration_==libraryRollback_->generation) ||
                    (SUCCEEDED(result->result.code) && result->durable && result->result.scene &&
                        workspaceSceneId_==result->result.scene->sceneId && workspaceGeneration_==result->result.scene->generation));
            objectLibraryPlacementRollback_.reset();
            libraryRollbackEditMode_.reset();
            libraryRollbackDetailScene_.reset();
            libraryRollback_.reset();libraryUserEditApplied_.reset();libraryRollbackImages_.clear();
            if (resumeParticlePreparation) synchronizeParticleImages();
        }
        if (action=="userEdit.set" && result->command.value("editorResourceReset",false)) {
            const InteractiveKey key{result->command.value("clientId",std::string{}),"@object-editor",
                result->command.value("editorControlId",std::string{"image.path"})};
            const auto stream=interactiveStreams_.find(key);
            if (stream!=interactiveStreams_.end() && stream->second.sequence==stateUnsigned(result->command.at("sequence"))) {
                auto& ack=stream->second.ack;const bool applied=SUCCEEDED(result->result.code) && result->durable;
                ack["status"]=applied?"applied":"rejected";ack["hresult"]=static_cast<std::int32_t>(result->result.code);
                ack["acceptedGeneration"]=stateWireUnsigned(workspaceGeneration_);
                if (!applied) ack["error"]=libraryUtf8(result->result.message);
                dirtyInteractiveAcks_.insert(key);
            }
            refreshObjectEditor(true);
        }
        if (action=="app.initialize") {
            if (const auto panel=appSettings_.find(editModePanelPositionField);panel!=appSettings_.end())
                editModeOverlay_.restoreEditBannerPosition({libraryWide(panel->at("monitorId").get_ref<const std::string&>()),
                    {panel->at("x").get<double>(),panel->at("y").get<double>()}});
            settingsNavigation_=result->navigation;
            if (settingsWindow_) settingsWindow_->restoreNavigation(settingsNavigation_);
            if (settingsWindow_) settingsWindow_->preload();
            if (pendingSettingsResume_) {
                settingsNavigation_=*pendingSettingsResume_; pendingSettingsResume_.reset();
                if (settingsNavigation_.value("open",false)) openSettings();
            }
            requestLibrarySnapshot();
        }
        if (SUCCEEDED(result->result.code) && (action=="app.initialize" || (action=="settings.edit" && result->command.value("field",std::string{})=="fps") ||
            (action=="app.recover" && result->command.value("source",std::string{})=="environment")) &&
            appSettings_.contains("fps") && appSettings_["fps"].is_number_integer()) {
            const auto fps=appSettings_["fps"].get<unsigned>();
            if (PlaybackSettings::valid(fps)) { durableFps_=fps; clock_.configure(fps,false); synchronizePlaybackDriver(); showStudioFpsValue(fps); }
        }
        if (action!="ui.navigation") {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
            const bool manualPresetApply=fromSettings && libraryBusyAction_=="preset.apply";
#endif
            if (ownRequest) { libraryBusy_=libraryBusyFromSettings_=false; libraryBusyAction_.clear(); libraryBusyRequest_.clear(); }
            libraryOperation_={{"requestId",result->requestId},{"action",action},{"phase",result->phase},{"terminal",true},
                {"durable",result->durable},{"committedRevision",result->committedRevision},{"status",result->result.status},
                {"hresult",static_cast<std::int32_t>(result->result.code)},{"message",libraryUtf8(result->result.message)},
                {"conflicts",result->result.conflicts},{"diagnostics",result->result.diagnostics}};
            if (FAILED(result->result.code)) {
                const auto errorCode=result->result.errorCode.empty()?std::string("LIBRARY_OPERATION_FAILED"):result->result.errorCode;
                libraryOperation_["errorCode"]=errorCode;
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
                if (manualPresetApply) logPresetApplyFailure(result->result.status,errorCode,
                    result->rollback?"rollback":"apply",result->result.code);
#endif
                const auto reason=result->result.message.empty()?L"작업을 완료하지 못했습니다. 기존 자료를 유지합니다.":result->result.message;
                const auto detail=errorCode=="LIBRARY_CONTENT_CONFLICT"?
                    libraryConflictDetail(result->result.conflicts):std::wstring{};
                libraryMessage_=(detail.empty()?reason:detail)+L" ["+libraryWide(errorCode)+L"]";
            } else if (!result->result.message.empty()) libraryMessage_=result->result.message;
            else if (action=="preset.planApply") libraryMessage_=L"프리셋 적용 계획을 확인했습니다.";
            else if (action!="app.initialize" && result->durable) libraryMessage_=L"저장했습니다.";
            if (action=="preset.apply" && SUCCEEDED(result->result.code) && result->durable &&
                result->result.diagnostics.is_array() && !result->result.diagnostics.empty() &&
                result->result.diagnostics.front().is_object() &&
                result->result.diagnostics.front().value("kind",std::string{})=="preset-plan") {
                const auto& summary=result->result.diagnostics.front();
                const auto skipped=summary.value("skippedPlacements",0);
                if (skipped>0) libraryMessage_=L"프리셋을 부분 적용했습니다. 객체 "+std::to_wstring(skipped)+L"개를 건너뛰었습니다.";
            }
            if (!libraryMessage_.empty()) status(libraryMessage_);
            try { HUD_LOG_EVENT(FAILED(result->result.code)?LogLevel::Error:LogLevel::Info,"bridge","operation_consumed",
                {{"requestId",result->requestId},{"action",action},{"phase",result->phase},
                    {"durable",result->durable},{"status",result->result.status},
                    {"hresult",static_cast<std::int32_t>(result->result.code)},
                    {"errorCode",result->result.errorCode}}); } catch (...) {}
            if (ownRequest && libraryControlsDisabled_ && !restoring_) {
                stateUi(true);
                if (!result->result.scene) for (const auto& [window,value]:libraryDrafts_) {
                    SetWindowTextW(window,value.c_str()); SendMessageW(window,EM_SETMODIFY,TRUE,0);
                }
                libraryDrafts_.clear(); libraryControlsDisabled_=false;
            }
            updateSettings(!result->objectLibraryCatalogOnly);
        }
        if (galleryMutation) finishObjectEditorGalleryMutation(*result);
        libraryService_->consume(result->requestId,result->internal);
        refreshAssetPins();
        if (ownRequest && action==edit_mode::placeInstalledPrefabAction && FAILED(result->result.code) &&
            !closing_ && !closeRequested_ && !libraryClosing_ && !libraryMessage_.empty()) {
            const auto owner=sceneInputFocus_ && IsWindowVisible(sceneInputFocus_)?sceneInputFocus_:controls_;
            showCanvasLibraryMessage(settingsWindow_.get(),owner,appSettings_,
                objectLibraryEnglish()?L"Add object":L"객체 추가",libraryMessage_);
        }
        if (ownRequest && action=="objectLibrary.add" && result->command.value("objectLibraryCanvas",false) &&
            FAILED(result->result.code) && !closing_ && !closeRequested_ && !libraryMessage_.empty()) {
            const auto owner=sceneInputFocus_ && IsWindowVisible(sceneInputFocus_)?sceneInputFocus_:controls_;
            showCanvasLibraryMessage(settingsWindow_.get(),owner,appSettings_,
                objectLibraryEnglish()?L"Object library":L"객체 보관함",libraryMessage_);
        }
        showStudioWorkspaceDecision(*result,action);
#if WALLPAPER_HUD_STUDIO
        if ((action=="asset.importSource" || action=="preset.importSource") && studioSourceImportInFlight_) {
            studioSourceImportInFlight_=false;
            if (FAILED(result->result.code) && studioSourceOptionalStart_ && studioSourceImportIndex_>=*studioSourceOptionalStart_) {
                studioSourceUpdateFailed_=true;
                ++studioSourceImportIndex_;
            }
            else if (FAILED(result->result.code)) { studioSourceImportFailed_=true; stateWritable_=false; }
            else ++studioSourceImportIndex_;
        }
#endif
        applyStartupContent();
#if WALLPAPER_HUD_STUDIO
        if (!inspectionReply && resourceDiagnosticsChanged) information();
#endif
    }
    if (librarySnapshotDirty_ && librarySnapshotRequest_.empty()) requestLibrarySnapshot();
    dispatchEnvironment();
    receiveSavedStates();
    resumeInstalledPrefabPlacement();
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    startRecommendedAssets();
#endif
    if (!libraryClosing_) flushDetailSceneThumbnails();
    if (libraryClosing_ && environmentQueue_.pending()) return;
    if (libraryClosing_ && libraryService_->idle() && libraryService_->gallerySaveStatus()!=S_FALSE) {
        libraryClosing_=false; close();
        if (!closing_ && !libraryClosing_ && !closeRequested_ && librarySnapshotDirty_) requestLibrarySnapshot();
    }
}
HRESULT Probe::applyObjectLibraryPlacement(const LibraryWorkResult& result) try {
    const auto& before=sceneHistory_.acceptedSnapshot();
    const auto& prepared=result.preparedSceneSnapshot;
    if (!before || !prepared || !result.result.scene || before->header().sceneId!=workspaceSceneId_ ||
        before->generation()!=workspaceGeneration_ || prepared->header().sceneId!=workspaceSceneId_ ||
        prepared->generation()!=result.result.scene->generation)
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (!result.userEditBindings || result.userEditBindings->sceneId!=workspaceSceneId_) return E_ACCESSDENIED;
    const auto& diagnostics=result.result.diagnostics;
    const auto placement=std::ranges::find_if(diagnostics,[](const auto& row) {
        return row.is_object() && row.value("kind",std::string{})=="object-library-placement";
    });
    if (placement==diagnostics.end() || !placement->at("selection").is_array()) return E_INVALIDARG;

    ObjectLibraryPlacementRollback rollback;
    rollback.before=before;
    rollback.selection.before={selectionManager_.ids(),hasSelection()?std::optional(selected().id):std::nullopt};
    rollback.explicitInstance=selectionManager_.explicitInstance();
    rollback.detailScene=activeDetailSceneId();
    rollback.editMode=editMode_;
    auto& selection=rollback.selection.after;
    for (const auto& value:placement->at("selection")) {
        const auto id=stateUnsigned(value);
        const auto* object=prepared->object(id);
        if (before->object(id) || !object || !directEditExposure(*object) ||
            !result.userEditBindings->editWorkspaceMembers.contains(id)) return E_ACCESSDENIED;
        selection.ids.insert(id);
    }
    if (selection.ids.empty()) return E_INVALIDARG;
    selection.primary=*selection.ids.begin();
    const bool hadUnbound=editModeUnboundEpoch_==workspaceEpoch_;
    EditModeScenePresentation presentation{*prepared,selection,result.userEditBindings,{},true,{}};
    const auto applied=applyLibraryScene(*result.result.scene,result.images,false,false,nullptr,&result.preparedTexts,&presentation);
    if (FAILED(applied)) return applied;
    rollback.bindings=std::move(presentation.bindings);
    if (hadUnbound) rollback.unbound=std::move(presentation.unbound);
    objectLibraryPlacementRollback_.emplace(std::move(rollback));
    return S_OK;
} catch (HRESULT code) { return code; }
  catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
  catch (...) { return E_INVALIDARG; }

void Probe::restoreObjectLibraryPlacement(const ProbeState* scene,const SceneEditSystem::Images* images) {
    const auto rollback=std::exchange(objectLibraryPlacementRollback_,std::nullopt);
    if (!rollback) return;
    try {
        const auto& before=rollback->before;
        auto restored=scene && scene->sceneId==before->header().sceneId && scene->generation==before->generation()?
            *scene:before->materialize();
        const auto& restoreImages=images?*images:sceneHistory_.acceptedImages();
        EditModeScenePresentation presentation{*before,rollback->selection.before,
            rollback->bindings,rollback->unbound,rollback->editMode,rollback->explicitInstance};
        if (SUCCEEDED(applyLibraryScene(restored,restoreImages,false,false,nullptr,nullptr,&presentation,rollback->detailScene))) {
            acceptDurableScene(restored,restoreImages,false,before);
            if (editMode_) followSceneSelection(SceneSelectionRefresh::None);
            return;
        }
    } catch (...) {}
    stateWritable_=false;
    libraryMessage_=L"이전 장면 표시를 복구하지 못했습니다. 원본을 보존하며 저장을 중단합니다.";
}

bool Probe::synchronizeEditModeScene(EditModeScenePresentation& presentation) {
    // The candidate group and binding data must be available before history accepts the frame.
    userEditBindings_.swap(presentation.bindings);
    editModeUnboundOwners_.swap(presentation.unbound);
    const auto previousUnboundEpoch=std::exchange(editModeUnboundEpoch_,workspaceEpoch_);
    struct GroupSnapshotScope {
        const SceneSnapshot*& target;
        const SceneSnapshot* previous;
        ~GroupSnapshotScope() { target=previous; }
    } scope{editModePresentationSnapshot_,std::exchange(editModePresentationSnapshot_,&presentation.snapshot)};
    try {
        if (presentation.explicitInstance) selectionManager_.setExplicitInstance(*presentation.explicitInstance);
        changeSelection(presentation.selection.ids,presentation.selection.primary,true,false,true,
            presentation.editMode?MultiSelectionIds::ExactExposed:MultiSelectionIds::Normalize);
        if ((!presentation.editMode || selectionManager_.ids()==presentation.selection.ids) && synchronizeScene()) return true;
    } catch (...) {}
    userEditBindings_.swap(presentation.bindings);
    editModeUnboundOwners_.swap(presentation.unbound);
    editModeUnboundEpoch_=previousUnboundEpoch;
    return false;
}
HRESULT Probe::applyUserEditScene(ProbeState scene,const std::map<std::wstring,std::shared_ptr<const DecodedImage>>& images,
    const ProbeState* baseline,const LibraryPreparedTexts* preparedTexts,EditModeScenePresentation* editPresentation) {
    const auto before=workspaceSnapshot();
    try {asset_script::retainHighwater(scene,before);} catch (...) {return E_INVALIDARG;}
    return applyUserEditSceneAgainst(std::move(scene),images,before,baseline,preparedTexts,editPresentation);
}

HRESULT Probe::applyUserEditSceneAgainst(ProbeState scene,const SceneEditSystem::Images& images,
    const ProbeState& before,const ProbeState* baseline,const LibraryPreparedTexts* preparedTexts,
    EditModeScenePresentation* editPresentation) {
    // Native option edits may change more than one explicitly declared object.
    // Compare the prepared candidate and replace only objects whose saved state changed.
    const auto& compared=baseline?*baseline:before;
    const auto restoreScene=[&] {
        return applyLibraryScene(std::move(scene),images,false,false,&before,preparedTexts,editPresentation);
    };
    if (scene.sceneId!=workspaceSceneId_ || compared.sceneId!=scene.sceneId ||
        scene.objects.size()!=compared.objects.size() || scene.objects.size()!=before.objects.size() ||
        scene.links!=compared.links || sceneHistory_.hasPreview() || sceneHistory_.previewRestoring())
        return restoreScene();
    if (const auto hr=resolveObjectOutlines(scene);FAILED(hr)) return hr;
    auto comparable=compared;
    comparable.objects=scene.objects;
    comparable.libraryMetadata=scene.libraryMetadata;
    comparable.generation=scene.generation;
    comparable.nextObjectId=scene.nextObjectId;
    if (!SceneEditTransaction::sameSnapshot(std::move(comparable),scene))
        return restoreScene();
    struct Patch { ObjectId id; SceneObject previous,next; };
    std::vector<Patch> patches;
    const auto missingGalleryImages=gallery_scene::missingObjects(scene.libraryMetadata);
    const auto previousMissingGalleryImages=gallery_scene::missingObjects(compared.libraryMetadata);
    const auto& current=sceneManager_.objects();
    for (std::size_t i=0;i<scene.objects.size();++i) {
        const auto& saved=scene.objects[i];
        const auto& original=compared.objects[i];
        if (current[i].id!=saved.id || original.id!=saved.id) return restoreScene();
        const bool savedChanged=!sameSavedObject(original,saved) ||
            missingGalleryImages.contains(saved.id)!=previousMissingGalleryImages.contains(saved.id);
        // Resolved variable output is derived and intentionally absent from the codec.
        const bool outlineChanged=current[i].basic.outline && saved.basic.outline &&
            current[i].basic.outline->resolved!=saved.basic.outline->resolved;
        if (!savedChanged && !outlineChanged) continue;
        auto next=savedChanged?restoreObject(saved):current[i];
        if (outlineChanged) next.basic.outline->resolved=saved.basic.outline->resolved;
        if (baseline) {
            // Preserve live fields which this option did not change, including gesture pose.
            const auto merge=[&](auto member) {
                if (saved.transform.*member==original.transform.*member)
                    next.object.*member=current[i].object.*member;
            };
            merge(&Object::x);
            merge(&Object::y);
            merge(&Object::scale);
            merge(&Object::leftClickAllowed); merge(&Object::dragAllowed); merge(&Object::rightClickAllowed);
            merge(&Object::transparentClickThrough);
            merge(&Object::blockEditInput);
            merge(&Object::hoverEnabled);
            merge(&Object::active);
            merge(&Object::position);
            merge(&Object::loadOrder);
            merge(&Object::dragEnabled);
            merge(&Object::monitorId);
            merge(&Object::sortingLayer);
            merge(&Object::dragSnapAlways);
            merge(&Object::behindDesktopIcons);
            merge(&Object::width);
            merge(&Object::height);
            merge(&Object::sizeExplicit);
            merge(&Object::rotation);
            merge(&Object::resizePivotX);
            merge(&Object::resizePivotY);
            merge(&Object::updateMs);
        }
        if (current[i].basic.text && next.basic.text && current[i].preparedText &&
            current[i].preparedText->warning.empty()) next.preparedText=current[i].preparedText;
        seedLibraryPreparedText(next,preparedTexts);
        std::wstring error;
        if (const auto hr=prepareObjectText(next,error,false);FAILED(hr)) {
            libraryMessage_=error.empty()?L"텍스트와 폰트를 준비하지 못했습니다.":std::move(error);
            return hr;
        }
        if (next.basic.image) {
            const auto found=images.find(next.basic.image->path);
            if (found!=images.end()) next.basic.image->image=found->second;
            if (next.basic.image->path.empty() && missingGalleryImages.contains(saved.id))
                next.basic.image->image=missingObjectImage();
            if (current[i].basic.image && current[i].basic.image->path==next.basic.image->path) {
                next.basic.image->label=current[i].basic.image->label;
                if (current[i].basic.image->animation && next.basic.image->animation) {
                    const auto speed=next.basic.image->animation->playback.speed;
                    next.basic.image->animation=current[i].basic.image->animation;
                    next.basic.image->animation->playback.speed=speed;
                }
            } else next.basic.image->label=next.basic.image->image && !next.basic.image->image->originalName.empty()?
                next.basic.image->image->originalName:std::filesystem::path(next.basic.image->path).filename().wstring();
        }
        patches.push_back({saved.id,current[i],std::move(next)});
    }
    const auto oldMetadata=workspaceLibraryMetadata_;
    const auto oldGeneration=workspaceGeneration_;
    auto oldSelection=editPresentation?std::optional{selectionManager_}:std::nullopt;
    const auto oldInspectedId=objectEditorInspectedId_;
    for (auto& patch:patches) {
        sceneManager_.replaceObject(patch.id,std::move(patch.next));
        sceneCache_.invalidateObject(patch.id);
    }
    workspaceLibraryMetadata_=std::move(scene.libraryMetadata);
    sceneManager_.observeNextObjectId(scene.nextObjectId);
    workspaceGeneration_=scene.generation;
    if (!patches.empty()) editorRenderCache_.clear();
    const bool applied=editPresentation?synchronizeEditModeScene(*editPresentation):patches.empty() || synchronizeScene();
    if (!applied) {
        for (auto& patch:patches) {
            sceneManager_.replaceObject(patch.id,std::move(patch.previous));
            sceneCache_.invalidateObject(patch.id);
        }
        workspaceLibraryMetadata_=oldMetadata;
        workspaceGeneration_=oldGeneration;
        if (oldSelection) {
            selectionManager_=std::move(*oldSelection);
            objectEditorInspectedId_=oldInspectedId;
        }
        editorRenderCache_.clear();synchronizeScene();
        libraryMessage_=L"표시 자원을 적용하지 못했습니다. 기존 장면을 유지합니다.";
        return E_FAIL;
    }
    // Gesture cancellation and group movement must retain options applied since admission.
    // Only refresh the public non-pose fields which this apply (or inverse apply) changed.
    for (const auto& patch:patches) {
        const auto& value=sceneManager_.find(patch.id)->object;
        const auto retainOptions=[&](Object& snapshot) {
            if (value.active!=patch.previous.object.active) snapshot.active=value.active;
            if (value.leftClickAllowed!=patch.previous.object.leftClickAllowed) snapshot.leftClickAllowed=value.leftClickAllowed;
            if (value.dragAllowed!=patch.previous.object.dragAllowed) snapshot.dragAllowed=value.dragAllowed;
            if (value.rightClickAllowed!=patch.previous.object.rightClickAllowed) snapshot.rightClickAllowed=value.rightClickAllowed;
            if (value.transparentClickThrough!=patch.previous.object.transparentClickThrough)
                snapshot.transparentClickThrough=value.transparentClickThrough;
            if (value.blockEditInput!=patch.previous.object.blockEditInput) snapshot.blockEditInput=value.blockEditInput;
            if (value.dragEnabled!=patch.previous.object.dragEnabled) snapshot.dragEnabled=value.dragEnabled;
            if (value.dragSnapAlways!=patch.previous.object.dragSnapAlways) snapshot.dragSnapAlways=value.dragSnapAlways;
            if (value.updateMs!=patch.previous.object.updateMs) snapshot.updateMs=value.updateMs;
        };
        for (auto* snapshots:{&groupDragLocal_,&groupDragWorld_})
            if (const auto found=snapshots->find(patch.id);found!=snapshots->end()) retainOptions(found->second);
        if (items_.dragActive() && items_.drag()->item==patch.id) {
            auto drag=items_.takeDrag();retainOptions(drag.local);retainOptions(drag.world);
            items_.beginDrag(std::move(drag));
        }
    }
    projectStatusDirty_=true;
    information();fields();actionFields();highlightFields();layout();resizeForDetails();
    return S_OK;
}
HRESULT Probe::applyLibraryScene(ProbeState scene,const std::map<std::wstring,std::shared_ptr<const DecodedImage>>& images,
    bool replaceTarget,bool restoreEditMode,const ProbeState* liveBefore,const LibraryPreparedTexts* preparedTexts,
    EditModeScenePresentation* editPresentation,std::optional<ObjectId> restoreDetail,bool presetReplacement) {
    if (const auto code=normalizePointerPolicy(scene);FAILED(code)) return code;
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
    observeInteractiveEdit(&InteractiveEditMetrics::fullSceneRestores);
#endif
    const auto explicitSelection=selectionManager_.explicitInstance();
    if (!replaceTarget && !editPresentation) try {
        if (liveBefore) asset_script::retainHighwater(scene,*liveBefore);
        else asset_script::retainHighwater(scene,workspaceSnapshot());
    }
    catch (...) {return E_INVALIDARG;}
    if (const auto hr=resolveObjectOutlines(scene);FAILED(hr)) return hr;
    if (!sceneHistory_.previewRestoring()) {
        sceneHistory_.clearPreview();
        clearStudioPreviewPresentation();
        cancelFpsPreview();
    }
    const auto referenceLayout=scene.responsiveLayout.value_or(ResponsiveLayout::capture(screen_));
    const auto resolved=referenceLayout.resolve(screen_);
    if (!resolved) { libraryMessage_=L"장면의 기준 화면 크기를 적용할 수 없습니다."; return E_INVALIDARG; }
    cancelDrag(); ++generation_; loader_->cancel(); loading_=false; loadingObject_.reset();loadingBatchImage_.reset();
    advanceAnimations(true);
    const auto oldObjects=sceneManager_.copyObjects(); const auto oldGraph=sceneManager_.graph();
    const auto oldImageVisuals=sceneManager_.imageVisuals();
    const auto oldSelected=selectionManager_.ids(); const auto oldPrimary=hasSelection()?std::optional(selected().id):std::nullopt;
    const auto oldMetadata=workspaceLibraryMetadata_; const auto oldHighlight=highlights_.selected();
    const auto oldParticles=sceneManager_.particleDefinitions();const auto oldParticleEvents=sceneManager_.eventBindings();
    const auto oldAudio=sceneManager_.audioState();
    const auto oldLayout=responsiveLayout_; const auto oldScreen=screen_;
    const auto oldSceneId=workspaceSceneId_; const auto oldGeneration=workspaceGeneration_,oldEpoch=workspaceEpoch_;
    const auto oldEditMode=editMode_; const auto oldFps=clock_.fps();
    const auto oldDetailActivation=detailSceneActivation_;
    const auto oldDetail=activeDetailSceneId();
    auto acceptedDetail=restoreDetail?restoreDetail:(!presetReplacement && scene.sceneId==oldSceneId?oldDetail:std::nullopt);
    if (acceptedDetail) try {
        if (!detail_scene::readRegistry(scene).isContent(*acceptedDetail)) acceptedDetail.reset();
    } catch (...) { return E_INVALIDARG; }
    const auto oldEffects=sceneEffects();
    const auto resetBarSampling=[&] {
        indicatorBarSamples_.clear();indicatorBarTargets_={};
        indicatorBarFlight_.reset();indicatorBarNextDue_.reset();
    };
    std::map<ObjectId,const SceneObject*> existing;
    for (const auto& object:oldObjects) existing[object.id]=&object;
    std::vector<SceneObject> candidate; ObjectGraph graph;
    candidate.reserve(scene.objects.size());
    const auto missingGalleryImages=gallery_scene::missingObjects(scene.libraryMetadata);
    for (const auto& saved:scene.objects) {
        auto object=restoreObject(saved);
        if (const auto old=existing.find(object.id);old!=existing.end() && old->second->basic.text && object.basic.text &&
            old->second->preparedText && old->second->preparedText->warning.empty()) {
            object.preparedText=old->second->preparedText;
        }
        seedLibraryPreparedText(object,preparedTexts);
        std::wstring textError;
        const auto textCode=prepareObjectText(object,textError,false);
        if (FAILED(textCode)) {libraryMessage_=textError.empty()?L"텍스트와 폰트를 준비하지 못했습니다.":std::move(textError);return textCode;}
        if (!graph.add(object.id)) { libraryMessage_=L"중복된 객체 ID가 있습니다."; return E_INVALIDARG; }
        if (object.basic.image) {
            const auto found=images.find(object.basic.image->path);
            if (found!=images.end()) object.basic.image->image=found->second;
            if (object.basic.image->path.empty() && missingGalleryImages.contains(saved.id))
                object.basic.image->image=missingObjectImage();
            const auto old=existing.find(object.id);
            if (old!=existing.end() && old->second->basic.image && old->second->basic.image->path==object.basic.image->path) {
                object.basic.image->label=old->second->basic.image->label;
                if (old->second->basic.image->animation && object.basic.image->animation) {
                    const auto speed=object.basic.image->animation->playback.speed;
                    object.basic.image->animation=old->second->basic.image->animation;
                    object.basic.image->animation->playback.speed=speed;
                }
            } else object.basic.image->label=object.basic.image->image && !object.basic.image->image->originalName.empty()?
                object.basic.image->image->originalName:std::filesystem::path(object.basic.image->path).filename().wstring();
        }
        candidate.push_back(std::move(object));
    }
    if (!graph.assignLinks(scene.links)) { libraryMessage_=L"객체 연결을 적용할 수 없습니다."; return E_INVALIDARG; }
    std::set<ObjectId> resized;
    if (!resolveChildSizes(candidate,graph,ChildSizeLinkPolicy::RejectInvalid,&resized)) {
        libraryMessage_=L"자식 크기 연동을 적용할 수 없습니다. 기존 장면을 유지합니다.";
        return E_INVALIDARG;
    }
    for (auto& object:candidate) if (resized.contains(object.id) && object.basic.text) {
        std::wstring textError;
        const auto textCode=prepareObjectText(object,textError,false);
        if (FAILED(textCode)) {
            libraryMessage_=textError.empty()?L"연동된 텍스트 크기를 준비하지 못했습니다.":std::move(textError);
            return textCode;
        }
    }
    if (!renderer_ && std::any_of(candidate.begin(),candidate.end(),[](const auto& object){return object.image()!=nullptr || object.basic.text.has_value();})) {
        auto renderer=std::make_unique<Renderer>(hostDiagnostics()); const auto hr=renderer->initialize(imageWindow_);
        if (FAILED(hr)) { libraryMessage_=L"GPU 표시를 준비하지 못했습니다. 기존 장면을 유지합니다."; return hr; }
        renderer_=std::move(renderer);
        connectStudioRendererDiagnostics();
    }
    clearNormalHover();
    if (replaceTarget) {
        // The first composition can request a sample. Give it the new epoch
        // now, and release pending requests owned by the previous target.
        ++workspaceEpoch_;resetBarSampling();
    }
    sceneManager_.setImageVisuals(scene.imageVisuals);
    sceneManager_.replaceScene(std::move(candidate),std::move(graph),SceneManager::ManagedPolicyState::AlreadyNormalized);
    workspaceLibraryMetadata_=std::move(scene.libraryMetadata);
    sceneManager_.setParticleState(std::move(scene.particleDefinitions),std::move(scene.eventBindings));
    sceneManager_.setAudioState(std::move(scene.audio));
    workspaceSceneId_=scene.sceneId; workspaceGeneration_=scene.generation;
    if (acceptedDetail) detailSceneActivation_=detail_scene::Activation{workspaceSceneId_,workspaceEpoch_,*acceptedDetail};
    else detailSceneActivation_.reset();
    const bool newWorkspace=replaceTarget && scene.sceneId!=oldSceneId;
    const bool detailClosed=oldDetail && !acceptedDetail;
    const bool nextEditMode=editPresentation && editPresentation->editMode?*editPresentation->editMode:
        restoreEditMode || (oldEditMode && !newWorkspace && !detailClosed && !presetReplacement);
    // A composition failure restores the old epoch. Keep its pending
    // preparation and selection until composition accepts the transition.
    const bool leavingEditMode=oldEditMode && !nextEditMode;
    auto previousPreparation=leavingEditMode?std::exchange(pendingEditModeChange_,std::nullopt):std::nullopt;
    auto previousEditSelection=leavingEditMode?std::exchange(editModeSelectionAfterBindings_,std::nullopt):std::nullopt;
    resetSceneInteraction(nextEditMode);
    const auto effectFps=fpsPreviewValue_.value_or(committedFps());
    if (PlaybackSettings::valid(effectFps)) {
        if (effectFps!=clock_.fps()) clock_.configure(effectFps,false);
        synchronizePlaybackDriver();
    }
    responsiveLayout_=referenceLayout; screen_=*resolved; editorRenderCache_.clear();
    sceneManager_.observeNextObjectId(scene.nextObjectId);
    for (const auto& object:sceneManager_.objects()) if (object.id<UINT64_MAX) sceneManager_.observeNextObjectId(object.id+1);
    resetHoverCalls(sceneEffects().objectHover);
    presentation_.clear(); restorePendingRoots_.clear(); sceneCache_.invalidateStructure(); clock_.invalidateSet();
    highlights_.select(scene.selectedHighlight);
    if (!replaceTarget && explicitSelection && explicitSelection->sceneId==workspaceSceneId_) {
        try {
            auto ids=instanceSelectionIds(workspaceLibraryMetadata_,sceneManager_.objects(),explicitSelection->instanceId);
            const auto primary=ids.contains(scene.selectedId)?scene.selectedId:*ids.begin();
            selectionManager_.setExplicitInstance({explicitSelection->instanceId,workspaceSceneId_,workspaceEpoch_,ids});
            if (!editPresentation) changeSelection(std::move(ids),primary,true,false,editingMode());
        } catch (...) {selectionManager_.clearSelection(noSelection);}
    } else {
        selectionManager_.clearExplicitInstance();
        if (!editPresentation) changeSelection({scene.selectedId},scene.selectedId,true,false,editingMode());
    }
    const bool applied=editPresentation?synchronizeEditModeScene(*editPresentation):synchronizeScene();
    if (!applied) {
        sceneManager_.setImageVisuals(oldImageVisuals);
        sceneManager_.replaceScene(oldObjects,oldGraph); workspaceLibraryMetadata_=oldMetadata;
        resetHoverCalls(oldEffects.objectHover);
        sceneManager_.setParticleState(oldParticles,oldParticleEvents);
        sceneManager_.setAudioState(oldAudio);
        workspaceSceneId_=oldSceneId; workspaceGeneration_=oldGeneration; workspaceEpoch_=oldEpoch;
        detailSceneActivation_=oldDetailActivation;
        resetSceneInteraction(oldEditMode);
        if (leavingEditMode) {
            pendingEditModeChange_=std::move(previousPreparation);
            editModeSelectionAfterBindings_=previousEditSelection;
        }
        if (replaceTarget) resetBarSampling();
        clock_.configure(oldFps,false); synchronizePlaybackDriver();
        responsiveLayout_=oldLayout; screen_=oldScreen; editorRenderCache_.clear();
        highlights_.select(oldHighlight);
        presentation_.clear(); sceneCache_.invalidateStructure(); clock_.invalidateSet();
        if (explicitSelection) selectionManager_.setExplicitInstance(*explicitSelection);
        else selectionManager_.clearExplicitInstance();
        changeSelection(oldSelected,oldPrimary,true,false,editingMode(),
            editPresentation && editPresentation->editMode?MultiSelectionIds::ExactExposed:MultiSelectionIds::Normalize);
        synchronizeScene();
        libraryMessage_=L"표시 자원을 적용하지 못했습니다. 기존 장면을 유지합니다.";
    } else {
        if (replaceTarget) {
            // The successful submission already excluded previews from the previous epoch.
            clearObjectGroupCountPreview(false);
            clearObjectEditorImageStylePreview(false);
            clearObjectEditorGallery();
        }
        if (previousPreparation) refreshAssetPins();
    }
    projectStatusDirty_=true;
    information();  fields(); actionFields(); highlightFields(); layout(); resizeForDetails();
    return applied?S_OK:E_FAIL;
}
