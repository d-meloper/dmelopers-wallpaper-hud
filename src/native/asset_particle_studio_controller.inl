// Studio authoring adapts the native asset transaction to the particle tab.
void Probe::refreshParticlePanel() {
    if (!studioValidationLive() || settingsTab_!=4 || !controls_) return;
    const bool contextChanged=particlePanelScene_!=workspaceSceneId_ || particlePanelEpoch_!=workspaceEpoch_;
    if (contextChanged) {
        particlePanelScene_=workspaceSceneId_;particlePanelEpoch_=workspaceEpoch_;
        particlePanelTarget_=0;particlePreset_.clear();particlePanelApplyRequest_.clear();
        particlePanel_.resetDraft();
    }
    if (!particlePanelApplyRequest_.empty() && libraryOperation_.value("requestId",std::string{})==particlePanelApplyRequest_ &&
        libraryOperation_.value("terminal",false)) {
        if (libraryOperation_.value("hresult",std::int32_t{})>=0 && libraryOperation_.value("status",std::string{})=="completed") {
            particlePanel_.resetDraft();particlePanel_.status(L"저장했습니다. 변경한 정의는 다음 재생부터 적용됩니다.");
        } else particlePanel_.status(libraryWide(libraryOperation_.value("message",std::string{"저장하지 못했습니다."})));
        particlePanelApplyRequest_.clear();
    }
    std::vector<StudioParticlePanel::Target> targets;
    const auto selectedId=hasSelection()?selected().id:ObjectId{};
    for (const auto& object:sceneManager_.objects()) {
        if (!object.basic.particlePlayback && object.id!=selectedId) continue;
        targets.push_back({object.id,(object.name.empty()?L"객체":object.name)+L" #"+std::to_wstring(object.id)});
    }
    if (std::none_of(targets.begin(),targets.end(),[&](const auto& value) { return value.id==particlePanelTarget_; })) {
        particlePanelTarget_=targets.empty()?0:targets.front().id;particlePanel_.resetDraft();
    }
    const auto* object=sceneManager_.find(particlePanelTarget_);
    AssetParticleScope scope;
    try { scope=assetParticleContext(workspaceLibraryMetadata_,particlePanelTarget_); } catch (...) {}
    if (scope.assetId.empty()) try { scope=assetParticleContext(workspaceLibraryMetadata_); } catch (...) {}
    std::vector<AssetParticleDefinition> definitions;
    for (const auto& value:sceneManager_.particleDefinitions())
        if (particleDefinitionInScope(value,scope)) definitions.push_back(value);
    auto found=std::find_if(definitions.begin(),definitions.end(),[&](const auto& value) { return value.id==particlePreset_; });
    if (found==definitions.end() && !particlePanel_.hasDraft()) {
        particlePreset_.clear();
        if (object && object->basic.particlePlayback) particlePreset_=object->basic.particlePlayback->particleId;
        found=std::find_if(definitions.begin(),definitions.end(),[&](const auto& value) { return value.id==particlePreset_; });
        if (found==definitions.end() && !definitions.empty()) { found=definitions.begin();particlePreset_=found->id; }
    }
    const bool editable=assetSceneActive() && stateReady_ && stateWritable_ && !closing_ && !closeRequested_ && !restoring_ &&
        !loading_ && !libraryBusy_ && !isolationEnabled_ && !uiFrozen_ && !sceneHistory_.traversalPending();
    particlePanel_.refreshPresets(definitions,particlePreset_,editable);
    const bool click=std::any_of(sceneManager_.eventBindings().begin(),sceneManager_.eventBindings().end(),
        [&](const auto& binding) { return binding.objectId==particlePanelTarget_ && binding.event==PlaybackEvent::Click; });
    particlePanel_.refresh(targets,particlePanelTarget_,found==definitions.end()?std::nullopt:std::optional(found->config),
        object && object->basic.particlePlayback && object->componentEnabled(ComponentType::ParticlePlayback),editable,
        sceneEffects().particles,object?object->basic.particlePlayback:std::nullopt,click);
}

void Probe::particlePanelCommand(const StudioParticlePanel::Request& request) {
    if (request.action==StudioParticlePanel::Action::Select) {
        particlePanelTarget_=request.target;particlePreset_.clear();particlePanel_.resetDraft();refreshParticlePanel();return;
    }
    if (closing_ || closeRequested_ || restoring_ || isolationEnabled_ || uiFrozen_ || libraryBusy_) return;
    if (request.action==StudioParticlePanel::Action::Play && !sceneEffects().particles) return;
    if (request.action==StudioParticlePanel::Action::Stop) {
        particleSystem_.stop(*this,true,true);return;
    }
    if (request.action==StudioParticlePanel::Action::ResetTuning) return;
    AssetParticleScope scope;
    try { scope=assetParticleContext(workspaceLibraryMetadata_,particlePanelTarget_); } catch (...) {}
    if (scope.assetId.empty()) try { scope=assetParticleContext(workspaceLibraryMetadata_); } catch (...) {}
    const auto find=[&](const std::string& id)->const AssetParticleDefinition* {
        for (const auto& value:sceneManager_.particleDefinitions()) if (value.id==id && particleDefinitionInScope(value,scope)) return &value;
        return nullptr;
    };
    if (request.action==StudioParticlePanel::Action::SelectPreset) {
        particlePreset_=request.preset;particlePanel_.resetDraft();
        if (particlePreset_.empty()) {
            particlePanel_.loadDraft(ParticleEmitterComponent{},L"새 에셋 파티클");refreshParticlePanel();return;
        }
        refreshParticlePanel();
        if (const auto* value=find(particlePreset_)) particlePanel_.loadDraft(value->config,value->name);
        else particlePanel_.loadDraft(ParticleEmitterComponent{},L"새 에셋 파티클");
        return;
    }
    if (request.action==StudioParticlePanel::Action::NewPreset) {
        particlePreset_.clear();particlePanel_.loadDraft(request.config,L"새 에셋 파티클");refreshParticlePanel();return;
    }
    const auto* object=sceneManager_.find(request.target);
    if (request.action==StudioParticlePanel::Action::Play) {
        const auto* value=find(request.preset);
        if (value && request.config!=value->config) { particlePanel_.status(L"수정한 정의를 저장한 뒤 재생하세요.");return; }
        if (value && object && object->basic.particlePlayback && object->basic.particlePlayback->particleId!=value->id) {
            particlePanel_.status(L"재생 컴포넌트의 대상을 선택한 파티클로 지정하세요.");return;
        }
        particleSystem_.play(*this,request.target);return;
    }
    if (!assetSceneActive() || !stateReady_ || !stateWritable_ || sceneHistory_.traversalPending()) return;
    nlohmann::json command{{"sceneId",workspaceSceneId_},{"expectedGeneration",workspaceGeneration_}};
    if (request.action==StudioParticlePanel::Action::Apply) {
        command["action"]="scene.particlePlayback";command["objectId"]=request.target;
        command["particleId"]=request.bindingParticleId;command["playOnClick"]=request.playOnClick;
    } else if (request.action==StudioParticlePanel::Action::ToggleEnabled) {
        command["action"]="scene.component";command["type"]="particle-playback";command["operation"]="set-enabled";
        command["objectId"]=request.target;command["value"]={{"enabled",request.enabled}};
    } else if (request.action==StudioParticlePanel::Action::SavePreset || request.action==StudioParticlePanel::Action::DeletePreset) {
        command["action"]="scene.particleDefinition";command["operation"]=request.action==StudioParticlePanel::Action::SavePreset?"save":"remove";
        if (!request.preset.empty()) command["id"]=request.preset;
        if (request.action==StudioParticlePanel::Action::SavePreset) {
            if (particlePreset_.empty()) particlePreset_=profile_detail::token();
            command["id"]=particlePreset_;
            command["name"]=libraryUtf8(request.name);command["config"]=particleEmitterJson(request.config);
            if (const auto* current=find(request.preset)) command["scriptId"]=current->scriptId;
            else {
                ProbeState context;context.libraryMetadata=workspaceLibraryMetadata_;
                const auto workspace=asset_script::readWorkspace(context);
                auto owner=asset_script::objectOwner(workspace,request.target);
                if (owner.empty() && workspace.is_object()) for (const auto& script:workspace.at("scripts"))
                    if (!script.contains("componentControls")) { owner=script.at("id").get<std::string>();break; }
                command["scriptId"]=owner;
            }
        }
    } else return;
    const auto requestId=libraryRequestId();command["requestId"]=requestId;particlePanelApplyRequest_=requestId;
    settingsCommand(std::move(command));refreshParticlePanel();
}

nlohmann::json Probe::particleStudioState() const { return {{"target",particlePanelTarget_},{"preset",particlePreset_}}; }
void Probe::restoreParticleStudioState(const std::wstring& encoded) {
    try {
        const auto value=nlohmann::json::parse(libraryUtf8(encoded));
        if (!value.is_object()) return;
        particlePanelScene_=workspaceSceneId_;particlePanelEpoch_=workspaceEpoch_;
        if (value.contains("target") && value["target"].is_number_unsigned()) particlePanelTarget_=value["target"].get<ObjectId>();
        if (value.contains("preset") && value["preset"].is_string()) particlePreset_=value["preset"].get<std::string>();
        particlePanel_.resetDraft();
    } catch (...) {}
}
