// Included after Probe and the shared library controller, inside namespace hud.
// Stored components remain the sole source of settings. This bounded map only
// keeps the binding captured by requests which have not delivered a terminal.
bool Probe::handlesAudioClick(ObjectId id) const {
    const auto* object=sceneManager_.find(id);
    return object && object->basic.audioPlayback && object->componentEnabled(ComponentType::AudioPlayback) &&
        std::ranges::any_of(sceneManager_.audioState().events,[&](const auto& binding) {
            return binding.objectId==id && binding.event==PlaybackEvent::Click;
        });
}
AudioSubmitResult Probe::playObjectAudio(ObjectId id,AudioPlayOptions options,ObjectAudioTrigger trigger) {
    if (!controls_ || GetWindowThreadProcessId(controls_,nullptr)!=GetCurrentThreadId())
        return {RPC_E_WRONG_THREAD,{}};
    if (trigger!=ObjectAudioTrigger::Explicit && !sceneEffects().clickAudio) return {S_FALSE,{}};
    if (closing_ || closeRequested_ || !stateReady_ || restoring_)
        return {HRESULT_FROM_WIN32(ERROR_NOT_READY),{}};
#if WALLPAPER_HUD_STUDIO
    if (pendingAudioEditReceipt_ && pendingAudioEditReceipt_->objectId==id)
        return {HRESULT_FROM_WIN32(ERROR_BUSY),{}};
#endif
    const auto world=worldTransforms();
    reconcileAudioBindings(world.get());
    const auto* object=sceneManager_.find(id);
    const auto opening=trigger==ObjectAudioTrigger::DetailSceneOpen?activeDetailSceneId():std::nullopt;
    const bool active=world && (trigger==ObjectAudioTrigger::DetailSceneOpen?
        opening && detailOpenPlaybackPose(id,{*opening,detailSceneRevision_},*world,ComponentType::AudioPlayback):
        world->contains(id) && world->at(id).active);
    if (!object || !object->basic.audioPlayback ||
        !object->componentEnabled(ComponentType::AudioPlayback) || !active)
        return {E_ACCESSDENIED,{}};
    const auto& source=*object->basic.audioPlayback;
    const auto* playlist=source.playlistId.empty()?nullptr:
        findAudioPlaylist(sceneManager_.audioState(),assetParticleContext(workspaceLibraryMetadata_,id),source.playlistId);
    if ((!source.playlistId.empty() && !playlist) || (source.playlistId.empty() && source.path.empty()))
        return {HRESULT_FROM_WIN32(ERROR_NOT_FOUND),{}};
    const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
    if (playlist) {for (const auto& path:playlist->tracks) if (!managedAudioKey(root,path)) return {E_INVALIDARG,{}};}
    else if (!managedAudioKey(root,source.path)) return {E_INVALIDARG,{}};
    // Availability is an execution detail: the stored playlist, component and
    // binding retain their complete declared references for repair/reload.
    std::vector<std::wstring> availableTracks;
    nlohmann::json missing=nlohmann::json::array();
    const auto available=[&](const std::wstring& path) {
        const auto attributes=GetFileAttributesW(profile_detail::ioPath(path).c_str());
        return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY);
    };
    if (playlist) {
        availableTracks.reserve(playlist->tracks.size());
        for (const auto& path:playlist->tracks) {
            if (available(path)) availableTracks.push_back(path);
            else missing.push_back(libraryUtf8(path));
        }
    } else if (!available(source.path)) missing.push_back(libraryUtf8(source.path));
    if (!missing.empty()) {
        try { HUD_LOG_EVENT(LogLevel::Warn,"audio","missing_resource_fallback",{{"sceneId",workspaceSceneId_},
            {"objectId",id},{"playlistId",source.playlistId},{"missingPaths",missing},
            {"availableTracks",playlist?availableTracks.size():std::size_t{0}}}); } catch (...) {}
        const bool silent=!playlist || availableTracks.empty();
        status(silent?L"연결된 음원이 없어 무음 처리했습니다. 경로와 설정은 보존했습니다.":
            L"누락된 음원을 제외한 재생목록에서 재생합니다. 경로와 설정은 보존했습니다.");
        if (silent) return {S_FALSE,{}};
    }
    auto found=audioBindings_.find(id);
    const bool newBinding=found==audioBindings_.end();
    if (newBinding) {
        if (audioBindingSequence_==UINT64_MAX)
            return {HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW),{}};
        AudioObjectBinding binding;
        binding.owner={workspaceSceneId_,workspaceEpoch_,id,++audioBindingSequence_};
        binding.source=source;if (playlist) binding.playlist=*playlist;
        found=audioBindings_.emplace(id,std::move(binding)).first;
    }
    AudioSubmitResult submitted;
    try {
        submitted=playlist?audio_.playPlaylist(found->second.owner,availableTracks,std::move(options)):
            audio_.play(found->second.owner,source.path,std::move(options));
        if (submitted) found->second.handles.emplace(submitted.handle,trigger);
        else if (newBinding) audioBindings_.erase(found);
    } catch (...) {
        if (newBinding) audioBindings_.erase(found);
        if (submitted) audio_.stop(submitted.handle);
        throw;
    }
    return submitted;
}

void Probe::stopClickAudio() {
    for (const auto& [_,binding]:audioBindings_)
        for (const auto& [handle,trigger]:binding.handles)
            if (trigger!=ObjectAudioTrigger::Explicit) audio_.stop(handle);
}

void Probe::stopDetailOpenAudio() {
    for (auto& [_,binding]:audioBindings_) std::erase_if(binding.handles,[&](const auto& handle) {
        if (handle.second!=ObjectAudioTrigger::DetailSceneOpen) return false;
        audio_.stop(handle.first);
        return true;
    });
    std::erase_if(audioBindings_,[](const auto& entry) {return entry.second.handles.empty();});
}

void Probe::reconcileAudioBindings(const TransformMap* world) {
    // Playlist bindings share one exact source snapshot. A Studio preview
    // can change the bytes without advancing the scene epoch.
    std::shared_ptr<const std::string> verified;
    const auto cached=std::ranges::find_if(audioBindings_,[](const auto& entry) {
        return entry.second.verifiedMetadata!=nullptr;
    });
    if (cached!=audioBindings_.end()) {
        const auto& snapshot=cached->second.verifiedMetadata;
        if (*snapshot==workspaceLibraryMetadata_) verified=snapshot;
        else {
            for (auto& entry:audioBindings_) entry.second.verifiedMetadata.reset();
        }
    }
    nlohmann::json metadata;
    const auto playlistCurrent=[&](ObjectId id,AudioObjectBinding& binding) {
        if (!binding.playlist) return true;
        AssetParticleScope scope;
        if (verified && binding.verifiedMetadata==verified) {
            scope={binding.playlist->assetId,binding.playlist->revisionHash};
        } else if (!workspaceLibraryMetadata_.empty()) {
            if (metadata.is_null()) {
                metadata=parseSceneLibraryMetadata(workspaceLibraryMetadata_);
                if (!metadata.is_object()) throw E_INVALIDARG;
            }
            scope=assetParticleContextFromMetadata(metadata,id);
        }
        const auto* current=findAudioPlaylist(sceneManager_.audioState(),scope,binding.source.playlistId);
        if (!current || *current!=*binding.playlist) return false;
        if (!verified) verified=std::make_shared<const std::string>(workspaceLibraryMetadata_);
        binding.verifiedMetadata=verified;
        return true;
    };
    for (auto at=audioBindings_.begin();at!=audioBindings_.end();) {
        auto& binding=at->second;
        const auto* object=sceneManager_.find(at->first);
        bool pendingSource=false;
#if WALLPAPER_HUD_STUDIO
        pendingSource=pendingAudioEditReceipt_ && pendingAudioEditReceipt_->objectId==at->first &&
            pendingAudioEditReceipt_->sceneId==workspaceSceneId_ && pendingAudioEditReceipt_->epoch==workspaceEpoch_;
#endif
        const bool sourceCurrent=binding.owner.sceneId==workspaceSceneId_ && binding.owner.sceneEpoch==workspaceEpoch_ &&
            object && object->basic.audioPlayback && object->componentEnabled(ComponentType::AudioPlayback) &&
            (pendingSource || (*object->basic.audioPlayback==binding.source && playlistCurrent(at->first,binding)));
        if (sourceCurrent && world) {
            const auto id=at->first;
            const bool visible=world->contains(id) && world->at(id).active;
            const bool hasOpening=std::ranges::any_of(binding.handles,[](const auto& handle) {
                return handle.second==ObjectAudioTrigger::DetailSceneOpen;
            });
            if (!hasOpening && visible) {++at;continue;}
            const auto opening=hasOpening && sceneEffects().clickAudio?activeDetailSceneId():std::nullopt;
            const bool openingCurrent=opening &&
                detailOpenPlaybackPose(id,{*opening,detailSceneRevision_},*world,ComponentType::AudioPlayback);
            if (visible || openingCurrent) {
                std::erase_if(binding.handles,[&](const auto& handle) {
                    const bool current=handle.second==ObjectAudioTrigger::DetailSceneOpen?openingCurrent:visible;
                    if (!current) audio_.stop(handle.first);
                    return !current;
                });
                if (!binding.handles.empty()) {++at;continue;}
            }
        }
        audio_.stopOwner(binding.owner);
        at=audioBindings_.erase(at);
    }
}

void Probe::receiveAudioResults() {
    while (auto result=audio_.takeResult()) {
        const auto found=audioBindings_.find(result->owner.objectId);
        const bool current=found!=audioBindings_.end() && found->second.owner==result->owner;
        if (result->kind==AudioResultKind::Started) continue;
        if (current) {
            found->second.handles.erase(result->handle);
            if (found->second.handles.empty()) audioBindings_.erase(found);
        }
        if (current && result->kind==AudioResultKind::Failed) try {
            HUD_LOG_EVENT(LogLevel::Warn,"audio","playback_failed",{{"objectId",result->owner.objectId},
                {"hresult",static_cast<std::int32_t>(result->code)},
                {"message",libraryUtf8(result->message)}});
            status(L"음원을 재생할 수 없어 무음 처리했습니다. 연결 경로와 설정은 보존했습니다.");
        } catch (...) {}
    }
}

#if WALLPAPER_HUD_STUDIO
ProjectEditResult Probe::queueAudioComponentEdit(const ProjectEditRequest& request) {
    const auto rejected=[](HRESULT code,const std::wstring& message) {
        return ProjectEditResult{code,ProjectEditPhase::Rejected,false,message};
    };
    const auto* edit=std::get_if<ProjectEditComponent>(&request.value);
    if (!edit || edit->type!=ComponentType::AudioPlayback || request.targets.size()!=1 ||
        request.intent!=FieldEditIntent::Commit)
        return rejected(E_INVALIDARG,L"오디오 등록에는 한 객체의 확정 요청이 필요합니다.");
    const auto id=*request.targets.begin();
    const auto* object=sceneManager_.find(id);
    if (!object) return rejected(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"오디오 대상 객체가 없습니다.");
    const auto* audio=std::get_if<AudioPlaybackComponent>(&edit->value);
    if (!audio || !audio->valid()) return rejected(E_INVALIDARG,L"오디오 파일 경로를 확인하세요.");
    if (pendingAudioEditReceipt_)
        return rejected(HRESULT_FROM_WIN32(ERROR_BUSY),L"진행 중인 음원 등록이 끝난 뒤 다시 시도하세요.");
    if (!sceneHistory_.prepareImageReceiptAdmission())
        return rejected(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA),L"진행 중인 편집 결과를 먼저 확인하세요.");
    FieldTarget target{workspaceSceneId_,workspaceGeneration_,workspaceEpoch_,id};
    const auto receipt=sceneHistory_.beginComponentReceipt(target,generation_);
    auto command=nlohmann::json{{"action","scene.component"},{"type","audio-playback"},
        {"operation",edit->operation==ComponentOperation::Add?"add":"update"},
        {"objectId",stateWireUnsigned(id)},{"value",{{"path",libraryUtf8(audio->path)}}},
        {"sceneId",workspaceSceneId_},{"expectedGeneration",stateWireUnsigned(workspaceGeneration_)},
        {"requestId",libraryRequestId()}};
    if (edit->updateMs) command["updateMs"]=*edit->updateMs;
    const auto requestId=command.at("requestId").get<std::string>();
    pendingAudioEditRequest_=requestId;
    pendingAudioEditReceipt_=receipt;
    settingsCommand(std::move(command));
    if (libraryOperation_.value("requestId",std::string{})==requestId &&
        libraryOperation_.value("terminal",false)) {
        const auto code=static_cast<HRESULT>(libraryOperation_.value("hresult",std::int32_t{E_FAIL}));
        const auto message=libraryWide(libraryOperation_.value("message",std::string{}));
        completeAudioComponentEdit(requestId,code,libraryOperation_.value("durable",false));
        return {code,FAILED(code)?ProjectEditPhase::Rejected:ProjectEditPhase::Applied,
            libraryOperation_.value("durable",false),message,receipt};
    }
    return {S_OK,ProjectEditPhase::Queued,false,L"음원을 준비하고 저장하는 중입니다.",receipt};
}

void Probe::completeAudioComponentEdit(const std::string& request,HRESULT code,bool durable) {
    if (pendingAudioEditRequest_!=request || !pendingAudioEditReceipt_) return;
    const SceneEditSystem::ReceiptSettlement settlement{
        workspaceGeneration_,workspaceEpoch_,workspaceSceneId_,sceneHistory_.hasInFlightSave(),
        sceneHistory_.latestSaveGeneration(),projectSaveError_,sceneHistory_.durableState()};
    sceneHistory_.completeQueuedComponent(code,settlement,durable);
    pendingAudioEditRequest_.clear();
    pendingAudioEditReceipt_.reset();
    const auto world=worldTransforms();
    reconcileAudioBindings(world.get());
}
#endif
