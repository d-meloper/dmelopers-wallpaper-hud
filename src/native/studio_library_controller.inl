// Included after Probe and common controllers, inside namespace hud.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

void Probe::openAssetScriptFile(const std::string& scriptId,const FieldTarget& target) {
    if (!stateReady_ || closing_ || closeRequested_ || restoring_ || loading_ || libraryBusy_) {
        status(L"현재 작업이 끝난 뒤 스크립트 파일을 다시 여세요."); return;
    }
    if (target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_ || target.generation!=workspaceGeneration_) {
        status(L"편집 대상이 바뀌었습니다. 스크립트를 다시 선택하세요."); return;
    }
    try {
        const auto snapshot=workspaceSnapshot();
        const auto authoring=asset_script::readWorkspace(snapshot);
        asset_script::validateWorkspace(snapshot,authoring);
        const auto& scripts=authoring.at("scripts");
        const auto script=std::find_if(scripts.begin(),scripts.end(),[&](const auto& entry) { return entry.at("id")==scriptId; });
        if (script==scripts.end()) throw E_INVALIDARG;
        const auto metadata=nlohmann::json::parse(snapshot.libraryMetadata);
        const auto& instances=metadata.at("instances");
        if (!instances.is_array() || instances.size()!=1 || instances[0].at("assetId")!=authoring.at("assetId")) throw E_INVALIDARG;
        const auto packageText=instances[0].at("packagePath").get<std::string>();
        if (packageText.empty() || packageText.find('\0')!=packageText.npos) throw E_INVALIDARG;
        const auto package=profile_detail::path(packageText);
        if (!package.is_absolute()) throw E_INVALIDARG;
        const auto root=profile_detail::normalized(package);
        const auto file=profile_detail::normalized(root/profile_detail::path(script->at("path").get<std::string>()));
        profile_detail::ordinaryPath(root,file);
        const auto nativeFile=profile_detail::ioPath(file);
        if (!std::filesystem::is_regular_file(nativeFile)) {
            status(L"스크립트 파일이 없거나 아직 파일로 저장되지 않았습니다. 새 개정을 저장한 뒤 다시 여세요."); return;
        }
        // Launch the Windows editor explicitly; .ascrt file associations and
        // shell command parsing must not choose another application.
        std::array<wchar_t,32768> system{};
        const auto length=GetSystemDirectoryW(system.data(),static_cast<UINT>(system.size()));
        if (!length || length>=system.size()) throw E_FAIL;
        const auto editor=(std::filesystem::path(system.data())/L"notepad.exe").wstring();
        const auto path=nativeFile.wstring();
        if (path.find(L'"')!=path.npos) throw E_INVALIDARG;
        auto command=L"\""+editor+L"\" \""+path+L"\"";
        if (command.size()>=32767) throw HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
        STARTUPINFOW startup{}; startup.cb=sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(editor.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&process))
            throw HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
        status(L"선택한 에셋 스크립트를 메모장으로 열었습니다.");
    } catch (HRESULT code) {
        status(L"에셋 스크립트를 메모장으로 열지 못했습니다. 오류: "+std::to_wstring(static_cast<std::int32_t>(code)));
    } catch (...) { status(L"에셋 스크립트를 메모장으로 열지 못했습니다. 파일 위치를 확인하세요."); }
}

bool Probe::assetSceneActive() const {
    if (!libraryModel_.is_object()) return false;
    const auto workspace=libraryModel_.value("studioWorkspace",nlohmann::json::object());
    return workspace.is_object() && workspace.value("kind",std::string{})=="asset" &&
        !workspace.value("id",std::string{}).empty() &&
        workspace.value("sceneId",std::string{})==workspaceSceneId_;
}

bool Probe::prepareStudioLibraryPresentation() {
    const auto workspace=libraryModel_.is_object()?libraryModel_.value("studioWorkspace",nlohmann::json::object()):nlohmann::json::object();
    const auto workspaceKind=workspace.is_object()?workspace.value("kind",std::string{}):std::string{};
    if (settingsTabs_ && settingsTab_==0 && !assetSceneActive()) {
        settingsTab_=workspaceKind=="preset" || workspaceKind=="unsaved-preset"?3u:2u;
        TabCtrl_SetCurSel(settingsTabs_,studioTabPosition(settingsTab_));
        projectStatusDirty_=true;
        layout(); resizeForDetails(); information(); telemetryInformation();
    }
    projectStatus_.setPackPlacementOnly(workspaceKind=="preset" || workspaceKind=="unsaved-preset");
    const bool contentEnabled=stateReady_ && stateWritable_ && !closing_ && !closeRequested_ &&
        !restoring_ && !loading_ && !libraryBusy_ && !isolationEnabled_ && !sceneHistory_.traversalPending();
    const bool ready=contentEnabled && studioBootstrapDone_ && !studioSourceImportFailed_;
    return ready;
}

void Probe::refreshStudioLibraryPresentation(nlohmann::json& model,bool ready) {
    using PanelClock=std::chrono::steady_clock;
    const auto started=PanelClock::now();
    // Native and WebView consumers receive membership from this same live
    // snapshot, rather than two independently aged library projections.
    if (model.contains("studioWorkspace") && model["studioWorkspace"].is_object() &&
        model["studioWorkspace"].value("sceneId",std::string{})==workspaceSceneId_) {
        auto& currentWorkspace=model["studioWorkspace"];
        currentWorkspace["instances"]=model["sceneInstances"];
        const auto& rows=currentWorkspace["instances"];
        const auto membership=[&] {
            if (!rows.empty()) try {
                return instanceSelectionMembership(workspaceLibraryMetadata_,sceneManager_.objects());
            } catch (...) {}
            return std::map<std::string,std::set<ObjectId>,std::less<>>{};
        }();
        for (auto& instance:currentWorkspace["instances"]) try {
            const auto& members=membership.at(instance.at("instanceId").get_ref<const std::string&>());
            instance["objectIds"]=nlohmann::json::array();for (const auto id:members) instance["objectIds"].push_back(stateWireUnsigned(id));
            instance["available"]=true;
        } catch (...) {instance["available"]=false;instance["error"]="인스턴스 소속이 누락되거나 충돌했습니다.";}
    }
    const bool optionEditReady=libraryBusy_ && libraryBusyAction_=="userEdit.set" &&
        stateReady_ && stateWritable_ && !closing_ && !closeRequested_ && !restoring_ && !loading_ &&
        !isolationEnabled_ && !sceneHistory_.traversalPending();
    const bool interactiveReady=userEditBindings_ && stateReady_ && stateWritable_ && !restoring_ && !loading_ &&
        !closing_ && !closeRequested_ && !sceneHistory_.editBarrier() && !isolationEnabled_ &&
        !librarySceneBusy();
    const auto beforeAsset=PanelClock::now();
    assetQuickPanel_.refresh(model,ready || optionEditReady || interactiveReady,workspaceSceneId_,workspaceGeneration_,workspaceEpoch_);
    const auto assetDone=PanelClock::now();
    hudPackQuickPanel_.refresh(model,ready,workspaceSceneId_,workspaceGeneration_,workspaceEpoch_);
    const auto hudDone=PanelClock::now();
    const auto micros=[](PanelClock::time_point first,PanelClock::time_point last) {
        return std::chrono::duration_cast<std::chrono::microseconds>(last-first).count();
    };
    if (micros(started,hudDone)>=50000) try {
        logEvent(LogLevel::Info,"studio","quick_panels_slow",
            {{"totalUs",micros(started,hudDone)},
                {"workspaceUs",micros(started,beforeAsset)},
                {"assetPanelUs",micros(beforeAsset,assetDone)},
                {"hudPanelUs",micros(assetDone,hudDone)}});
    } catch (...) {}
}

void Probe::showStudioWorkspaceDecision(const LibraryWorkResult& value,const std::string& action) {
    const auto* result=&value;
    const bool blank=action=="studio.openBlankScene";
    const bool opening=blank || action=="asset.openForEditing" || action=="preset.openForEditing";
    const bool hasTarget=blank || (result->command.contains("id") && result->command["id"].is_string());
    const auto workspaceIntent=[&](const char* decision) {
        nlohmann::json command={{"action",action},{"decision",decision}};
        if (blank) {
            for (const auto* key:{"sceneId","expectedGeneration"})
                if (result->command.contains(key)) command[key]=result->command.at(key);
        } else command["id"]=result->command.at("id");
        return command;
    };
    if ((action=="studio.saveCurrent" || opening) &&
        result->result.errorCode=="PRESET_ASSET_CHANGES_CONFIRM_REQUIRED" &&
        result->result.diagnostics.is_array()) {
        const auto changes=std::find_if(result->result.diagnostics.begin(),result->result.diagnostics.end(),
            [](const nlohmann::json& item) {
                return item.is_object() && item.value("kind",std::string{})=="preset-asset-changes";
            });
        if (changes==result->result.diagnostics.end() || !changes->contains("changes") ||
            !(*changes)["changes"].is_array() || (*changes)["changes"].empty()) {
            status(L"에셋 변경 목록을 확인할 수 없어 저장하지 않았습니다."); return;
        }
        const auto token=changes->value("token",std::string{});
        if (token.empty() || token.size()>128 || !std::all_of(token.begin(),token.end(),[](unsigned char ch) {
            return (ch>='a' && ch<='z') || (ch>='A' && ch<='Z') ||
                (ch>='0' && ch<='9') || ch=='-' || ch=='_';
        })) {status(L"에셋 변경 확인 정보가 유효하지 않아 저장하지 않았습니다.");return;}
        std::wstring message=L"다음 변경을 에셋 r1.dev.40에 적용한 뒤 프리셋을 저장합니다.\n";
        for (const auto& change:(*changes)["changes"]) {
            if (!change.is_object() || !change.contains("assetId") || !change["assetId"].is_string() ||
                !change.contains("stableId") || !change.contains("fieldPaths") || !change["fieldPaths"].is_array()) {
                status(L"에셋 변경 목록을 확인할 수 없어 저장하지 않았습니다."); return;
            }
            const auto assetId=change["assetId"].get<std::string>();
            if (assetId.empty() || assetId.size()>128 || !std::all_of(assetId.begin(),assetId.end(),[](unsigned char ch) {
                return (ch>='a' && ch<='z') || (ch>='A' && ch<='Z') ||
                    (ch>='0' && ch<='9') || ch=='-' || ch=='_' || ch=='.';
            })) {status(L"에셋 변경 목록을 확인할 수 없어 저장하지 않았습니다.");return;}
            const auto& id=change["stableId"];
            if (!id.is_number_unsigned() && !(id.is_number_integer() && id.get<std::int64_t>()>=0)) {
                status(L"에셋 변경 목록을 확인할 수 없어 저장하지 않았습니다."); return;
            }
            message+=L"\n에셋 "+libraryWide(assetId)+L" · 객체 "+std::to_wstring(id.get<std::uint64_t>());
            if (change.contains("instanceId") && change["instanceId"].is_string()) {
                const auto instanceId=change["instanceId"].get<std::string>();
                if (!instanceId.empty() && instanceId.size()<=128 &&
                    std::all_of(instanceId.begin(),instanceId.end(),[](unsigned char ch) {
                        return (ch>='a' && ch<='z') || (ch>='A' && ch<='Z') ||
                            (ch>='0' && ch<='9') || ch=='-' || ch=='_';
                    })) message+=L"\n인스턴스 "+libraryWide(instanceId);
            }
            message+=L"\n";
            bool hasField=false;
            for (const auto& field:change["fieldPaths"]) {
                if (!field.is_string() || !librarySafeFieldPath(field.get<std::string>())) continue;
                const auto path=field.get<std::string>();
                message+=L"  · "+(path=="/transform/dragEnabled"?std::wstring(L"드래그 활성화"):libraryWide(path))+L"\n";
                hasField=true;
            }
            if (!hasField) {status(L"에셋 변경 필드를 확인할 수 없어 저장하지 않았습니다.");return;}
        }
        message+=L"\n계속할까요? 아니요를 누르면 에셋과 프리셋은 저장하지 않습니다.";
        if (MessageBoxW(controls_,message.c_str(),L"에셋 변경과 프리셋 저장",
            MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) {
            status(L"에셋과 프리셋 저장을 취소했습니다."); return;
        }
        if (opening && !hasTarget) return;
        auto command=opening?workspaceIntent("save"):nlohmann::json{{"action",action}};
        command["confirmAssetChangesToken"]=token;
        settingsCommand(std::move(command));
        return;
    }
    if (opening && hasTarget && result->result.errorCode=="WORKSPACE_DECISION_REQUIRED") {
        const auto answer=MessageBoxW(controls_,blank?
            L"현재 변경을 저장하고 빈 일반 장면을 여시겠습니까?\n예: 저장 후 전환\n아니요: 변경 버리고 전환\n취소: 돌아가기":
            L"현재 변경을 저장하고 다른 대상을 여시겠습니까?\n예: 저장 후 전환\n아니요: 변경 버리고 전환\n취소: 돌아가기",
            L"편집 대상 전환",MB_YESNOCANCEL|MB_ICONQUESTION);
        if (answer==IDYES || answer==IDNO) settingsCommand(workspaceIntent(answer==IDYES?"save":"discard"));
    }
}

void Probe::clearStudioPreviewPresentation() {
    if (studioValidationLive()) projectStatus_.setPreviewing(false);
}

bool Probe::studioLibraryContentTab() const {
    return settingsTab_==2 || settingsTab_==3;
}

