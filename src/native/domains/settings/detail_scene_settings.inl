// Included after the common ObjectEditor and settings controllers.
bool Probe::detailSceneSwitchReady() const {
    const auto& snapshot=sceneHistory_.acceptedSnapshot();
    return settingsScenePageOpen() && stateReady_ && libraryInitialized_ && !loading_ && !restoring_ &&
        !closing_ && !closeRequested_ && !isolationEnabled_ && !uiFrozen_ && !librarySceneBusy() &&
        !editModePointerActive() && !sceneHistory_.editBarrier() && !sceneHistory_.traversalPending() && !pendingEditModeChange_ &&
        snapshot && snapshot->header().sceneId==workspaceSceneId_ && snapshot->generation()==workspaceGeneration_;
}

nlohmann::json Probe::detailSceneSettingsModel() const {
    using nlohmann::json;
    auto items=json::array();
    bool ready=false;
    const bool canSwitch=detailSceneSwitchReady();
    const bool canChange=canSwitch && !detailSceneSettingsSave_ && !sceneHistory_.interactiveConflict() &&
        !assetSceneActive() && !sceneHistory_.hasPreview() &&
        editModeChangeReady(false,SceneChangeSource::AppSettings);
    if (const auto& snapshot=sceneHistory_.acceptedSnapshot();
        snapshot && snapshot->header().sceneId==workspaceSceneId_ && snapshot->generation()==workspaceGeneration_) {
        ready=true;
        const auto& graph=sceneManager_.graph();
        auto& rows=detailSceneSettingsRows_;
        if (rows.snapshot.lock()!=snapshot || rows.graphRevision!=graph.revision()) {
            auto next=json::array();
            const auto& registry=liveDetailSceneRegistry();
            for (const auto id:registry.contents) {
                const auto* object=snapshot->object(id);
                if (!object) continue;
                std::vector<ObjectId> descendants{id};
                for (std::size_t index=0;index<descendants.size();++index) {
                    const auto& children=graph.children(descendants[index]);
                    descendants.insert(descendants.end(),children.begin(),children.end());
                }
                next.push_back({{"id",stateWireUnsigned(id)},{"name",libraryUtf8(object->name)},
                    {"objectCount",descendants.size()-1},{"openEffectEnabled",registry.openEffectEnabled(id)}});
            }
            rows={snapshot,graph.revision(),std::move(next)};
        }
        items=rows.items;
        const auto active=activeDetailSceneId();
        for (auto& row:items) {
            const auto id=stateUnsigned(row.at("id"));
            row["open"]=active && id==*active;
            if (row.at("objectCount")==0) continue;
            if (const auto version=detailSceneThumbnails_.versions.find(id);version!=detailSceneThumbnails_.versions.end())
                row["thumbnailVersion"]=version->second;
            else if (detailSceneThumbnails_.indexReady && !stateDirty_) {
                row["thumbnailVersion"]=std::to_string(workspaceGeneration_);
                row["thumbnailPending"]=true;
            }
        }
    } else {
        detailSceneSettingsRows_={};
    }
    return {{"items",std::move(items)},{"ready",ready},{"canSwitch",canSwitch},{"canChange",canChange},
        {"revision",stateWireUnsigned(detailSceneRevision_)}};
}

bool Probe::settleDetailSceneSettingsSave(std::string_view scene,std::uint64_t generation,HRESULT code) {
    if (!detailSceneSettingsSave_) return false;
    auto& pending=*detailSceneSettingsSave_;
    const bool stale=pending.scene!=workspaceSceneId_ || pending.epoch!=workspaceEpoch_;
    const auto& durable=sceneHistory_.durableSnapshot();
    if (FAILED(code) && scene==pending.scene &&
        (generation>=pending.generation || sceneHistory_.interactiveConflict())) pending.saveError=code;
    const bool saved=pending.accepted && durable && durable->header().sceneId==pending.scene &&
        durable->generation()>=pending.generation && !stale;
    if (!stale && !saved && (!pending.accepted || SUCCEEDED(pending.saveError))) return false;
    auto settled=std::exchange(detailSceneSettingsSave_,std::nullopt);
    settled->finish(stale?HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH):saved?S_OK:settled->saveError,saved);
    return true;
}

void Probe::detailSceneSettingsCommand(const nlohmann::json& command) {
    const auto request=command.at("requestId").get<std::string>();
    const auto action=command.at("action").get<std::string>();
    const bool english=objectEditorEnglish(appSettings_);
    const auto terminal=[this,request,action,english](HRESULT code,bool durable,bool saveFailure=false) {
        const char* status=SUCCEEDED(code)?"applied":
            code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)?"stale":
            code==HRESULT_FROM_WIN32(ERROR_CANCELLED)?"canceled":"rejected";
        std::string message;
        if (FAILED(code)) {
            if (code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH))
                message=english?"The scene changed. Try again with the current list.":"장면이 변경되었습니다. 현재 목록에서 다시 시도하세요.";
            else if (code==HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
                message=english?"This subscene is unavailable.":"해당 하위 장면을 찾을 수 없습니다.";
            else if (code==HRESULT_FROM_WIN32(ERROR_BUSY))
                message=english?"Wait for the current scene operation to finish.":"현재 장면 작업이 끝난 뒤 다시 시도하세요.";
            else if (saveFailure)
                message=english?"The subscene changed on screen, but could not be saved.":"하위 장면이 화면에 반영됐지만 저장하지 못했습니다.";
            else if (code==E_INVALIDARG && (action=="detailScene.create" || action=="detailScene.rename"))
                message=english?"Enter a valid subscene name.":"올바른 하위 장면 이름을 입력하세요.";
            else if (action=="detailScene.delete")
                message=english?"The subscene could not be deleted. Check its object connections.":
                    "하위 장면을 삭제하지 못했습니다. 연결된 객체를 확인하세요.";
            else message=english?"The subscene operation could not be completed.":"하위 장면을 처리하지 못했습니다.";
        }
        lastDetailSceneSettingsOperation_={{"requestId",request},{"action",action},
            {"phase",durable?"durable":"terminal"},{"terminal",true},{"durable",durable},
            {"status",status},{"hresult",static_cast<std::int32_t>(code)},{"message",std::move(message)}};
        if (saveFailure && code!=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH))
            lastDetailSceneSettingsOperation_["errorCode"]="SCENE_SAVE_FAILED";
        libraryOperation_=lastDetailSceneSettingsOperation_;
    };
    const auto finish=[&](HRESULT code) { terminal(code,false); updateSettings(false); };
    try {
        if (!validRequestIdentity(request)) throw E_INVALIDARG;
        settleDetailSceneSettingsSave();
        if (detailSceneSettingsSave_ && detailSceneSettingsSave_->request==request) return;
        if (lastDetailSceneSettingsOperation_.value("requestId",std::string{})==request) {
            libraryOperation_=lastDetailSceneSettingsOperation_;
            updateSettings(false);
            return;
        }
        const auto scene=command.at("sceneId").get<std::string>();
        const auto epoch=stateUnsigned(command.at("targetEpoch"));
        const auto generation=stateUnsigned(command.at("expectedGeneration"));
        const auto revision=stateUnsigned(command.at("expectedDetailRevision"));
        const auto input=detailSceneInput(detail_scene::TransitionSource::AppSettings);
        const auto current=[this,input] {
            return settingsScenePageOpen() && detailSceneInputCurrent(input) &&
                sceneHistory_.acceptedGeneration()==input.generation;
        };
        if (scene!=input.scene || epoch!=input.epoch || generation!=input.generation ||
            revision!=input.detailRevision || !current()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        if (!detailSceneSwitchReady()) throw HRESULT_FROM_WIN32(ERROR_BUSY);
        const bool open=action=="detailScene.open";
        const bool close=action=="detailScene.close";
        const bool edit=action=="detailScene.edit";
        if (!(open || close || edit) && (detailSceneSettingsSave_ || sceneHistory_.interactiveConflict()))
            throw HRESULT_FROM_WIN32(ERROR_BUSY);
        if (!(open || close) && (assetSceneActive() || sceneHistory_.hasPreview() ||
            !editModeChangeReady(false,SceneChangeSource::AppSettings))) throw E_ACCESSDENIED;

        if (open || close || edit) {
            const auto name=libraryWide(command.at("name").get<std::string>());
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto id=detail_scene::findContent(liveDetailSceneRegistry(),snapshot,name);
            if (!id) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (!close || activeDetailSceneId()==id) {
                const auto target=close?std::nullopt:std::optional<std::wstring_view>{name};
                if (!switchDetailScene(input,target,edit)) throw E_FAIL;
            }
            finish(S_OK);
            return;
        }

        const auto& before=*sceneHistory_.acceptedState();
        const auto create=action=="detailScene.create";
        const auto remove=action=="detailScene.delete";
        const auto rename=action=="detailScene.rename";
        const auto setOpenEffect=action=="detailScene.setOpenEffect";
        if (!create && !remove && !rename && !setOpenEffect) throw E_INVALIDARG;
        if (remove && !command.value("confirmed",false)) throw E_ACCESSDENIED;
        const auto id=create?ObjectId{}:stateUnsigned(command.at("id"));
        const auto encoding=SceneCandidateEncoding::DeferToCommit;
        auto change=[&] {
            if (remove) return detail_scene::erase(before,id,encoding);
            if (setOpenEffect) return detail_scene::setOpenEffect(before,id,command.at("enabled").get<bool>(),encoding);
            const auto name=libraryWide(command.at("name").get<std::string>());
            return create?detail_scene::create(before,name,encoding):detail_scene::rename(before,id,name,encoding);
        }();
        change.stillCurrent=current;
        const auto nextGeneration=generation+(change.candidate && generation!=UINT64_MAX?1:0);
        ObjectId created{};
        if (create && change.candidate) {
            const auto registry=detail_scene::readRegistry(nlohmann::json::parse(change.candidate->libraryMetadata));
            if (!registry.contents.empty()) created=registry.contents.back();
        }
        detailSceneSettingsSave_=DetailSceneSettingsSave{request,scene,epoch,nextGeneration,
            [terminal](HRESULT code,bool durable) { terminal(code,durable,FAILED(code)); },created};
        // Subscene mutations change the registry, launch targets or membership.
        // They never introduce an image that needs asynchronous preparation.
        const auto code=commitEditModeChange(std::move(change),{},SceneChangeSource::AppSettings);
        if (FAILED(code)) throw code;
        if (!detailSceneSettingsSave_ || detailSceneSettingsSave_->request!=request) return;
        detailSceneSettingsSave_->generation=sceneHistory_.acceptedGeneration();
        detailSceneSettingsSave_->accepted=true;
        if (!settleDetailSceneSettingsSave()) {
            libraryOperation_={{"requestId",request},{"action",action},{"phase","saving"},{"terminal",false},
                {"durable",false},{"status","applied"},{"hresult",0}};
            // Dispatch the normal asynchronous snapshot save right after
            // visible acceptance for an explicitly confirmed structural edit.
            queueInteractiveSave(true);
        }
        updateSettings(false);
    } catch (HRESULT code) {
        if (detailSceneSettingsSave_ && detailSceneSettingsSave_->request==request) detailSceneSettingsSave_.reset();
        finish(code);
    } catch (...) {
        if (detailSceneSettingsSave_ && detailSceneSettingsSave_->request==request) detailSceneSettingsSave_.reset();
        finish(E_INVALIDARG);
    }
}
