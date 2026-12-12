// Included after Probe's declaration, inside namespace hud.
namespace {
bool objectEditorGalleryImport(std::string_view action,const nlohmann::json& command) {
    return (action=="objectEditor.galleryApply" || action=="objectEditor.pickFile") && command.contains("galleryId");
}
void logObjectEditorGalleryApplyFailure(const nlohmann::json& command,const char* stage,HRESULT code) noexcept {
    try {
        HUD_LOG_EVENT(LogLevel::Warn,"object_editor","gallery_apply_rejected",
            {{"requestId",command.at("requestId")},{"sceneId",command.value("sceneId",std::string{})},
                {"target",command.value("target",std::string{})},{"stage",stage},{"hresult",static_cast<std::int32_t>(code)}});
    } catch (...) {}
}

bool sameItemSlotBindings(const SceneSnapshot& before,const SceneSnapshot& after) {
    struct Parents { std::optional<ObjectId> before,after; };
    std::map<ObjectId,Parents> parents;
    for (const auto& link:before.header().links) parents[link.child].before=link.parent;
    for (const auto& link:after.header().links) parents[link.child].after=link.parent;
    // The caller has already checked that the registered subscene roots are unchanged.
    const auto subscenes=detail_scene::readRegistry(before);
    const auto scope=[&](ObjectId id,std::optional<ObjectId> Parents::* member) {
        return detail_scene::contentAncestor(subscenes,id,[&](ObjectId child)->std::optional<ObjectId> {
            const auto found=parents.find(child);
            if (found==parents.end()) return {};
            return found->second.*member;
        });
    };
    const auto hasSlotInBoth=[&](ObjectId id) {
        const auto* old=before.object(id);
        const auto* current=after.object(id);
        return old && current && old->custom.slot && current->custom.slot &&
            old->componentEnabled(ComponentType::Slot) && current->componentEnabled(ComponentType::Slot);
    };
    for (const auto& [id,link]:parents) {
        if (link.before==link.after) continue;
        const auto* old=before.object(id);
        const auto* current=after.object(id);
        if (!old || !current || !old->custom.item || !current->custom.item ||
            !old->componentEnabled(ComponentType::Item) || !current->componentEnabled(ComponentType::Item)) return false;
        const bool oldSlot=link.before && hasSlotInBoth(*link.before);
        const bool newSlot=link.after && hasSlotInBoth(*link.after);
        if (!oldSlot && !newSlot) return false;
        if (oldSlot!=newSlot) {
            const auto outside=oldSlot?link.after:link.before;
            // A loose Item can be unparented on the main HUD or have the
            // subscene's content root as its structural parent.
            if ((outside && !subscenes.isContent(*outside)) || old->custom.slot || current->custom.slot ||
                !directEditExposure(*old) || !directEditExposure(*current)) return false;
        }
        if (scope(id,&Parents::before)!=scope(id,&Parents::after)) return false;
    }
    return true;
}
bool sameInteractiveBindingContext(const SceneSnapshot& before,const SceneSnapshot& after,const char** reason=nullptr) {
    const auto changed=[&](const char* value) {if (reason) *reason=value; return false;};
    if (before.header().sceneId!=after.header().sceneId) return changed("scene");
    if (before.size()!=after.size()) return changed("object-count");
    if (before.metadataRoot()!=after.metadataRoot()) {
        if (before.editModeEdits().objects!=after.editModeEdits().objects) return changed("provenance");
        const auto sameRemaining=[](const nlohmann::json& a,const nlohmann::json& b) {
            for (const auto& item:a.items()) if (item.key()!="editMode") {
                const auto found=b.find(item.key());
                if (found==b.end() || *found!=item.value()) return false;
            }
            return true;
        };
        if (!sameRemaining(before.metadataRoot(),after.metadataRoot()) ||
            !sameRemaining(after.metadataRoot(),before.metadataRoot())) return changed("metadata-root");
    }
    // Slot contents are resolved from the accepted graph. Preserve the plan
    // only when attachment changes preserve the declared targets.
    if (before.header().links!=after.header().links && !sameItemSlotBindings(before,after)) return changed("links");
    bool same=true; std::size_t count=0;
    after.forEachInstance([&](const nlohmann::json& instance) {
        ++count; const auto* old=before.instance(instance.at("id").get<std::string>());
        if (!old || *old!=instance) same=false;
    });
    std::size_t oldCount=0; before.forEachInstance([&](const auto&){++oldCount;});
    if (!same || count!=oldCount) return changed("instance");
    const char* objectReason=nullptr;
    after.forEachObject([&](const SavedObject& value) {
        if (!same) return;
        const auto* old=before.object(value.id);
        objectReason=old?userEditObjectBindingDifference(*old,value):"object-components";
        same=objectReason==nullptr;
    });
    if (!same && reason) *reason=objectReason?objectReason:"object";
    return same;
}
void mergeInteractiveTransform(Object& live,const Object& before,const Object& after) {
    const auto field=[&](auto member) { if (before.*member!=after.*member) live.*member=after.*member; };
    // Configuration resize pivots add a centre delta to the live pose, which
    // may currently include a gesture's temporary translation.
    live.x+=after.x-before.x;live.y+=after.y-before.y;
    field(&Object::scale); field(&Object::rotation);
    field(&Object::leftClickAllowed); field(&Object::dragAllowed); field(&Object::rightClickAllowed); field(&Object::hoverEnabled); field(&Object::active);
    field(&Object::transparentClickThrough);
    field(&Object::blockEditInput);
    field(&Object::position); field(&Object::loadOrder); field(&Object::dragEnabled);
    field(&Object::monitorId); field(&Object::sortingLayer);
    field(&Object::dragSnapAlways); field(&Object::behindDesktopIcons);
    field(&Object::width); field(&Object::height); field(&Object::sizeExplicit);
    field(&Object::resizePivotX); field(&Object::resizePivotY); field(&Object::updateMs);
}
}
void Probe::installInteractiveBindings(std::shared_ptr<const UserEditBindingPlan> bindings,bool settleInsertions,
    bool refreshSelectedScene) {
    if (!bindings) return;
    const bool hadUnboundOwners=!editModeUnboundOwners_.empty();
    if (settleInsertions) editModeUnboundOwners_.clear();
    const bool equivalent=userEditBindings_ && userEditBindings_->locallyProjected &&
        userEditBindings_->installedDevelopmentHeads==bindings->installedDevelopmentHeads &&
        sameUserEditBindingAuthority(*userEditBindings_,*bindings);
    if (equivalent) {
        // An equivalent worker projection must preserve existing editor scopes
        // and any preparation admitted after the local insertion.
        bindings=userEditBindings_;
    }
    const bool bindingChanged=!userEditBindings_ || userEditBindings_->token!=bindings->token;
    const bool refreshHover=bindingChanged && stateReady_ && !editingMode() &&
        (input_.hoveredObject().has_value() || (!hoverCalls_.received().empty() &&
            std::ranges::any_of(bindings->verifiedInstances,[](const auto& instance) {
                return instance.second->slotHighlightImages!=nullptr;
            })));
    if (bindingChanged) {
        if (interactivePreparation_) interactivePreparation_->cancelAll();
        if (pendingEditModeChange_) {
            pendingEditModeChange_.reset();
            refreshAssetPins();
        }
        interactiveStreams_.clear(); dirtyInteractiveAcks_.clear();
    }
    userEditBindings_=std::move(bindings); interactiveControlIndices_.clear();
    if (editMode_ && refreshSelectedScene) {
        const bool restoreSelection=isDeferredEditModeSelectionCurrent();
        auto pending=std::exchange(editModeSelectionAfterBindings_,std::nullopt);
        if (restoreSelection) {
            changeSelection(std::move(pending->desired.ids),pending->desired.primary,true,false,true);
            followSceneSelection();
        } else if (settleInsertions && equivalent && !hadUnboundOwners) {
            const auto previous=selectionManager_.ids();
            const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
            changeSelection(previous,primary,true,false);
            const auto selectedId=hasSelection()?std::optional(selected().id):std::nullopt;
            if (previous!=selectionManager_.ids() || primary!=selectedId) synchronizeSelection();
            else refreshObjectEditor();
        } else {
            const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
            changeSelection(selectionManager_.ids(),primary,true,false);
            synchronizeSelection();
        }
    } else if (!refreshSelectedScene) editModeSelectionAfterBindings_.reset();
    auto& edit=libraryModel_["userEdit"];
    edit["interactiveVersion"]=1; edit["interactiveFilePickerVersion"]=1; edit["bindingToken"]=userEditBindings_->token;
    if (edit.contains("instances")) for (std::size_t i=0;i<edit["instances"].size();++i) {
        const auto& instance=edit["instances"][i];
        if (!instance.contains("controls")) continue;
        for (std::size_t c=0;c<instance["controls"].size();++c)
            interactiveControlIndices_[{instance.at("instanceId").get<std::string>(),instance["controls"][c].at("id").get<std::string>()}]={i,c};
    }
    if (refreshHover && refreshSelectedScene) synchronizeScene();
}
void Probe::decorateInteractiveUserEdit(nlohmann::json& model,bool studioScripts) const {
    using nlohmann::json;
    if (!userEditBindings_ || userEditBindings_->sceneId!=workspaceSceneId_ || !sceneHistory_.acceptedSnapshot()) return;
    auto& edit=model["userEdit"];
    edit["interactiveVersion"]=1; edit["interactiveFilePickerVersion"]=1; edit["bindingToken"]=userEditBindings_->token;
    edit["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
    edit["durableGeneration"]=stateWireUnsigned(sceneHistory_.durableGeneration());
    if (model.contains("objectEditor")) edit["history"]=sceneHistoryModel();
    const auto error=sceneHistory_.interactiveSaveError();
    const char* phase=sceneHistory_.interactiveConflict()?"conflict":FAILED(error)?"error":
        sceneHistory_.interactiveSaveInFlight()?"saving":sceneHistory_.interactiveDirty()?"pending":"saved";
    edit["persistence"]={{"phase",phase},{"error",FAILED(error)?libraryUtf8(hresultText(error)):std::string{}}};
    edit["applied"]=json::array();
    for (const auto& [_,stream]:interactiveStreams_) if (stream.ack.contains("status")) edit["applied"].push_back(stream.ack);
    // Studio's script projection and the public page use the same accepted values.
    // Keep this full-model decoration ahead of native panel refresh as well.
    if (studioScripts && model.contains("studioWorkspace") && model["studioWorkspace"].value("kind",std::string{})=="asset") {
        auto& workspace=model["studioWorkspace"];
        const auto author=std::find_if(userEditBindings_->controls.begin(),userEditBindings_->controls.end(),
            [](const auto& entry){return entry.second.assetAuthoring;});
        if (author!=userEditBindings_->controls.end() && workspace.contains("scripts"))
            for (auto& script:workspace["scripts"]) if (script.contains("controls")) for (auto& control:script["controls"]) {
                const auto binding=userEditBindings_->controls.find({author->second.instanceId,control.value("id",std::string{})});
                if (binding!=userEditBindings_->controls.end()) try {
                    control["value"]=userEditBindingValue(binding->second,*sceneHistory_.acceptedSnapshot(),userEditBindings_.get());
                } catch (...) {}
            }
    }
    if (edit.contains("instances")) for (auto& instance:edit["instances"]) for (auto& control:instance["controls"]) {
        const auto binding=userEditBindings_->controls.find({instance.value("instanceId",std::string{}),control.value("id",std::string{})});
        if (binding!=userEditBindings_->controls.end()) try {
            control["value"]=userEditBindingValue(binding->second,*sceneHistory_.acceptedSnapshot(),userEditBindings_.get());
        } catch (...) {}
    }
}
std::optional<bool> Probe::updateInteractiveWorkspaceDirty() {
#if WALLPAPER_HUD_STUDIO
    if (!studioWorkspaceDirty_ || !sceneHistory_.acceptedSnapshot() ||
        !libraryModel_.contains("studioWorkspace")) return {};
    auto& workspace=libraryModel_["studioWorkspace"];
    bool current=workspace.is_object();
    // The worker returns the private baseline cache and public model together.
    // Public workspace models deliberately omit baselineHash.
    if (current) for (const auto* key:{"kind","id","sceneId","baseDevRevision"}) {
        const auto& context=studioWorkspaceDirty_->context();
        if (!workspace.contains(key) || !context.contains(key) || workspace[key]!=context[key]) { current=false; break; }
    }
    const auto dirty=current?studioWorkspaceDirty_->dirty(sceneHistory_.acceptedSnapshot()):std::optional<bool>{};
    if (dirty) { workspace["dirty"]=*dirty; return dirty; }
    // The presentation baseline and the live edit authority have separate
    // validity checks. A stale dirty indicator needs a new projection.
    studioWorkspaceDirty_.reset();
    librarySnapshotDirty_=true; requestLibrarySnapshot(true);
#endif
    return {};
}
void Probe::updateInteractiveUserEdit(nlohmann::json values,bool refreshEditor,std::optional<bool> refreshWorkspace,
    nlohmann::json imageStyleDelta) {
    using nlohmann::json;
    const auto workspaceDirty=studioValidationLive() && refreshWorkspace.value_or(refreshEditor)?
        updateInteractiveWorkspaceDirty():std::optional<bool>{};
    if (!userEditBindings_) return;
    json statusModel={{"userEdit",json::object()}};
    // Status publication deliberately avoids rebuilding controls or taking a
    // workspace snapshot. Only the bounded latest acknowledgement set moves.
    auto& edit=statusModel["userEdit"];
    edit["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
    edit["durableGeneration"]=stateWireUnsigned(sceneHistory_.durableGeneration());
    const auto error=sceneHistory_.interactiveSaveError();
    edit["persistence"]={{"phase",sceneHistory_.interactiveConflict()?"conflict":FAILED(error)?"error":
        sceneHistory_.interactiveSaveInFlight()?"saving":sceneHistory_.interactiveDirty()?"pending":"saved"},
        {"error",FAILED(error)?libraryUtf8(hresultText(error)):std::string{}}};
    edit["applied"]=json::array();
    for (const auto& key:dirtyInteractiveAcks_) {
        const auto found=interactiveStreams_.find(key);
        if (found!=interactiveStreams_.end() && found->second.ack.contains("status")) edit["applied"].push_back(found->second.ack);
    }
    dirtyInteractiveAcks_.clear();
    auto& cached=libraryModel_["userEdit"];
    // An accepted local authority change must reach Settings with the new
    // generation. Old preparations still finish through their own token fences.
    if (!cached.contains("bindingToken") || cached.at("bindingToken")!=userEditBindings_->token) {
        edit["interactiveVersion"]=1;
        edit["interactiveFilePickerVersion"]=1;
        edit["bindingToken"]=userEditBindings_->token;
    }
    for (const auto& [key,value]:edit.items()) cached[key]=value;
    // Environment results can replace the model without replacing its bindings.
    // Only update a row when the cached indices still identify the same control.
    const auto instances=cached.find("instances");
    if (instances!=cached.end() && instances->is_array()) for (const auto& value:values) {
        const auto& instanceId=value.at("instanceId").get_ref<const std::string&>();
        const auto& controlId=value.at("controlId").get_ref<const std::string&>();
        const auto found=interactiveControlIndices_.find({instanceId,controlId});
        if (found==interactiveControlIndices_.end()) continue;
        const auto [instanceIndex,controlIndex]=found->second;
        if (instanceIndex>=instances->size()) continue;
        auto& instance=(*instances)[instanceIndex];
        if (!instance.is_object()) continue;
        const auto currentInstanceId=instance.find("instanceId");
        const auto controls=instance.find("controls");
        if (currentInstanceId==instance.end() || *currentInstanceId!=instanceId ||
            controls==instance.end() || !controls->is_array() || controlIndex>=controls->size()) continue;
        auto& control=(*controls)[controlIndex];
        if (!control.is_object()) continue;
        const auto currentControlId=control.find("id");
        const auto currentValue=control.find("value");
        if (currentControlId==control.end() || *currentControlId!=controlId || currentValue==control.end()) continue;
        *currentValue=value.at("value");
    }
    json patch={{"sceneId",workspaceSceneId_},{"epoch",stateWireUnsigned(workspaceEpoch_)},
        {"generation",stateWireUnsigned(sceneHistory_.acceptedGeneration())},{"dirty",sceneHistory_.interactiveDirty()},
        {"userEdit",std::move(edit)},{"values",std::move(values)}};
    if (workspaceDirty) patch["studioWorkspace"]={{"dirty",*workspaceDirty}};
    if (settingsWindow_) settingsWindow_->updateUserEditPatch(patch);
    queueSceneSettingsRefresh();
#if WALLPAPER_HUD_STUDIO
    if (studioValidationLive()) assetQuickPanel_.applyUserEditPatch(patch);
#endif
    if (!refreshEditor && objectEditorWindow_ && objectEditorLastModel_.contains("objectEditor")) {
        auto& history=patch["userEdit"]["history"];
        history=sceneHistoryModel();
        objectEditorLastModel_["userEdit"]["history"]=history;
        if (!imageStyleDelta.is_null()) {
            mergeObjectEditorImageStyleField(objectEditorLastModel_,imageStyleDelta);
            patch["objectEditorImageStyle"]=std::move(imageStyleDelta);
        }
        objectEditorWindow_->updateUserEditPatch(std::move(patch));
    }
    refreshHistoryButtons();
    if (refreshEditor) refreshObjectEditor(true);
}
bool Probe::interactiveUserEditCommand(const nlohmann::json& command,bool appSettingsSource) {
    using nlohmann::json;
    const auto action=command.value("action",std::string{});
    if (command.value("intent",std::string{})!="interactive" ||
        (action!="userEdit.set" && action!="userEdit.pickFile" && action!="userEdit.pickTarget" && action!="userEdit.retrySave")) return false;
    const auto current=[&] {
        return userEditBindings_ && sceneHistory_.acceptedSnapshot() &&
            command.value("bindingToken",std::string{})==userEditBindings_->token &&
            command.value("sceneId",std::string{})==workspaceSceneId_ &&
            command.contains("targetEpoch") && stateUnsigned(command.at("targetEpoch"))==workspaceEpoch_;
    };
    const auto settingsOpen=[&] { return settingsWindow_ && settingsWindow_->isOpen(); };
    if (action=="userEdit.retrySave") {
        if (appSettingsSource && (!settingsOpen() || !current())) return true;
        sceneHistory_.retryInteractiveSave(GetTickCount64()); queueInteractiveSave(true); updateInteractiveUserEdit(); return true;
    }
    const auto client=command.at("clientId").get<std::string>();
    const auto instance=command.at("instanceId").get<std::string>();
    const auto control=command.at("controlId").get<std::string>();
    const auto sequence=stateUnsigned(command.at("sequence"));
    if (client.empty() || client.size()>128 || instance.size()>128 || control.size()>128 || !sequence) throw E_INVALIDARG;
    const InteractiveKey key{client,instance,control};
    const auto previous=interactiveStreams_.find(key);
    if (previous!=interactiveStreams_.end() && sequence<=previous->second.sequence) { dirtyInteractiveAcks_.insert(key); updateInteractiveUserEdit(); return true; }
    if (previous==interactiveStreams_.end() && interactiveStreams_.size()>=4096) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    {
        auto& stream=interactiveStreams_[key]; stream.sequence=sequence; stream.appSettings=appSettingsSource;
        stream.ack={{"clientId",client},{"instanceId",instance},{"controlId",control},{"sequence",stateWireUnsigned(sequence)},
            {"requestId",command.at("requestId")},{"acceptedGeneration",stateWireUnsigned(sceneHistory_.acceptedGeneration())}};
    }
    // The selector runs a modal loop: never retain a map entry or binding
    // reference across it, since target changes can clear or replace them.
    const auto latest=[&] {
        const auto found=interactiveStreams_.find(key);
        return found!=interactiveStreams_.end() && found->second.sequence==sequence;
    };
    const auto settle=[&](HRESULT code,const char* message,bool canceled=false) {
        const auto found=interactiveStreams_.find(key);
        if (found==interactiveStreams_.end() || found->second.sequence!=sequence) return;
        auto& ack=found->second.ack;
        ack["status"]=canceled?"canceled":"rejected";
        if (!canceled) ack["error"]=message;
        ack["hresult"]=static_cast<std::int32_t>(code);
        dirtyInteractiveAcks_.insert(key); updateInteractiveUserEdit();
    };
    const auto ready=[&] {
        return stateReady_ && stateWritable_ && !restoring_ && !closing_ && !closeRequested_ &&
            !sceneHistory_.editBarrier() && !librarySceneBusy() &&
            !loading_ && !sceneHistory_.hasPreview();
    };
    const auto settingsTarget=[&] {
        if (!appSettingsSource) return WALLPAPER_HUD_STUDIO!=0;
        return settingsSceneOption(instance,control);
    };
    if (!current()) {
        settle(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"편집 대상이 변경되었습니다. 옵션을 다시 여세요."); return true;
    }
    if (!settingsTarget()) { settle(E_ACCESSDENIED,"장면에서 편집할 수 있는 공개 옵션이 아닙니다."); return true; }
    if (!ready()) { settle(HRESULT_FROM_WIN32(ERROR_BUSY),"장면을 전환 중입니다. 잠시 뒤 다시 시도하세요."); return true; }
    try {
        auto selectedCommand=command;
        if (action=="userEdit.pickTarget") {
            const auto found=userEditBindings_->controls.find({instance,control});
            if (found==userEditBindings_->controls.end() || found->second.declaration.value("kind",std::string{})!="launchTarget") {
                settle(E_ACCESSDENIED,"공개된 실행 대상 항목이 아닙니다.");return true;
            }
            const auto owner=appSettingsSource?settingsWindow_->handle():controls_;
            const auto type=command.value("launchType",std::string{});
            const auto picked=type.empty()?chooseLaunchTarget(owner,owner,false):chooseExternalLaunchTarget(owner,type);
            if (!latest() || !current()) return true;
            if (!settingsTarget()) {settle(HRESULT_FROM_WIN32(ERROR_CANCELLED),"",true);return true;}
            if (FAILED(picked.code)) {settle(picked.code,"실행 대상을 선택하지 못했습니다.");return true;}
            if (!picked.action) {settle(HRESULT_FROM_WIN32(ERROR_CANCELLED),"",true);return true;}
            if (!ready()) {settle(HRESULT_FROM_WIN32(ERROR_BUSY),"현재 작업이 끝난 뒤 다시 시도하세요.");return true;}
            selectedCommand["action"]="userEdit.set";
            selectedCommand["value"]=externalLaunchTargetValue(*picked.action);
        }
        if (action=="userEdit.pickFile") {
            bool imageFile=false;
            {
                const auto found=userEditBindings_->controls.find({instance,control});
                if (found==userEditBindings_->controls.end()) { settle(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),"편집할 파일 항목을 찾지 못했습니다."); return true; }
                const auto kind=found->second.declaration.at("kind").get<std::string>();
                if (kind!="imageFile" && kind!="launchTargetFile") { settle(E_INVALIDARG,"파일 선택 항목이 아닙니다."); return true; }
                imageFile=kind=="imageFile";
                const auto checked=evaluateUserEditBinding(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),instance,control,
                    userEditBindingValue(found->second,*sceneHistory_.acceptedSnapshot()));
                if (FAILED(checked.code)) { settle(checked.code,libraryUtf8(checked.message).c_str()); return true; }
            }
            std::array<wchar_t,32768> path{};
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner=appSettingsSource?settingsWindow_->handle():controls_;
            dialog.lpstrFile=path.data(); dialog.nMaxFile=static_cast<DWORD>(path.size());
            dialog.lpstrTitle=imageFile?L"이미지 선택":L"실행 대상 선택";
            dialog.lpstrFilter=imageFile?L"이미지 / GIF\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0모든 파일\0*.*\0":L"모든 파일\0*.*\0";
            dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
            const bool selected=GetOpenFileNameW(&dialog)!=FALSE;
            if (!latest() || !current()) return true;
            if (!selected || !settingsTarget()) { settle(HRESULT_FROM_WIN32(ERROR_CANCELLED),"",true); return true; }
            if (!ready()) { settle(HRESULT_FROM_WIN32(ERROR_BUSY),"장면을 전환 중입니다. 잠시 뒤 다시 시도하세요."); return true; }
            selectedCommand["action"]="userEdit.set"; selectedCommand["value"]=libraryUtf8(path.data());
        }
        auto patch=evaluateUserEditBinding(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),instance,control,selectedCommand.at("value"));
        if (FAILED(patch.code)) { settle(patch.code,libraryUtf8(patch.message).c_str()); return true; }
        if (patch.requiresImagePreparation || patch.requiresTextPreparation) {
            queueInteractivePreparation(selectedCommand,patch); return true;
        }
        const auto code=applyInteractiveUserEdit(std::move(patch),selectedCommand);
        if (FAILED(code)) settle(code,"변경을 표시하지 못했습니다. 마지막 정상 값을 유지합니다.");
    } catch (HRESULT code) { settle(code,"옵션 값과 저장 한도를 확인하세요."); }
      catch (...) { settle(E_INVALIDARG,"옵션 값이 올바르지 않습니다."); }
    return true;
}
HRESULT Probe::applyInteractiveUserEdit(UserEditPatch patch,const nlohmann::json& command,
    const SceneEditSystem::Images& preparedImages,std::optional<InteractiveHistoryReplay> replay) {
    using nlohmann::json;
    const auto action=command.value("action",std::string{});
    const bool galleryImport=objectEditorGalleryImport(action,command);
    const bool fromSettings=[&] {
        if (action!="userEdit.set") return false;
        const InteractiveKey key{command.at("clientId").get<std::string>(),command.at("instanceId").get<std::string>(),
            command.at("controlId").get<std::string>()};
        const auto stream=interactiveStreams_.find(key);
        return stream!=interactiveStreams_.end() && stream->second.appSettings &&
            stream->second.sequence==stateUnsigned(command.at("sequence"));
    }();
    const bool galleryReset=action=="objectEditor.galleryOffsetReset";
    const bool galleryAdjustment=galleryReset || action=="objectEditor.galleryOffsetSet";
    const bool imageStyleEdit=action=="objectEditor.set" && command.contains("imageStyleGesture");
    const bool imageStylePreview=imageStyleEdit && command.at("imageStyleGesture")=="preview";
    const bool refreshWorkspace=galleryReset || (galleryAdjustment && command.value("interactionFinished",true));
    const auto before=sceneHistory_.acceptedSnapshot();
    if (!before || before->generation()==UINT64_MAX) return E_INVALIDARG;
    const bool imageVisualsChanged=patch.imageVisuals && *patch.imageVisuals!=before->imageVisuals();
    const auto acknowledge=[&](std::uint64_t generation) {
        if (action.empty()) return;
        const InteractiveKey key{command.at("clientId").get<std::string>(),command.at("instanceId").get<std::string>(),command.at("controlId").get<std::string>()};
        auto& ack=interactiveStreams_.at(key).ack;
        ack["status"]="applied"; ack["value"]=patch.value; ack["acceptedGeneration"]=stateWireUnsigned(generation);
        if (imageStyleEdit) ack["mixed"]=false;
        dirtyInteractiveAcks_.insert(key);
    };
    const auto presentStyle=[&](std::span<const SavedObject> objects) -> HRESULT {
        const auto code=presentObjectEditorImageStylePreview(command,objects);
        if (FAILED(code)) return code;
        acknowledge(before->generation());
        updateInteractiveUserEdit(json::array(),false,false);
        return S_OK;
    };
    std::optional<ObjectId> defaultGroup;
    if (!replay && !galleryAdjustment && action.starts_with("objectEditor.") && userEditBindings_ && !patch.objects.empty()) {
        const auto admitted=command.find("editorAcceptedIds");
        if (admitted!=command.end() && admitted->size()==1) {
            const auto id=stateUnsigned(admitted->front());
            const auto group=objectEditorPublicGroup(*userEditBindings_,*before,id);
            if (group && std::ranges::any_of(patch.objects,[&](const auto& object) {
                return objectEditorPublicGroupDefaultTarget(*before,group->group->templateId,object.id);
            })) defaultGroup=id;
        }
    }
    if (imageStylePreview && !defaultGroup) return presentStyle(patch.objects);
    if (imageStyleEdit && patch.objects.empty()) {
        acknowledge(before->generation());
        updateInteractiveUserEdit(json::array(),false,false,objectEditorImageStyleFieldDelta(command,patch.value));
        return S_OK;
    }
    if (!replay && action=="userEdit.set" && patch.objects.empty() &&
        !patch.libraryMetadata && !imageVisualsChanged && (command.at("value").is_boolean() || command.at("value").is_number())) {
        const auto sameOptions=[&](std::string_view id,const json& options) {
            const auto* previous=before->instanceOptions(id);
            return previous && *previous==options;
        };
        if ((!patch.changesInstance || sameOptions(patch.instanceId,patch.instance)) &&
            std::ranges::all_of(patch.instances,[&](const auto& entry) { return sameOptions(entry.first,entry.second); })) {
            acknowledge(before->generation());
            updateInteractiveUserEdit();
            queueInteractiveSave();
            return S_OK;
        }
    }
    const auto nextGeneration=before->generation()+1;
    const bool history=replay.has_value();
    auto next=history?replay->snapshot:before;
    if (!history) {
        for (auto& object:patch.objects) normalizeObjectTransform(object.transform);
        for (const auto& object:patch.objects) if (before->editGroupIndex().parent(object.id)) {
            const auto& old=before->object(object.id)->transform;
            const auto& pose=object.transform;
            if (!directEditExposure(object) || !pose.leftClickAllowed || pose.position!=old.position ||
                pose.sortingLayer!=old.sortingLayer || pose.monitorId!=old.monitorId ||
                pose.behindDesktopIcons!=old.behindDesktopIcons) return E_ACCESSDENIED;
        }
        if (patch.libraryMetadata) next=next->patch({},patch.libraryMetadata,nextGeneration);
        if (!patch.instances.empty()) {
            for (const auto& [id,options]:patch.instances)
                next=next->patchObjectsAndOptions({},id,options,nextGeneration);
            next=next->patch(patch.objects,std::nullopt,nextGeneration);
        } else if (patch.changesInstance)
            next=next->patchObjectsAndOptions(patch.objects,patch.instanceId,patch.instance,nextGeneration);
        else if (!patch.objects.empty() || !imageVisualsChanged) next=next->patch(patch.objects,std::nullopt,nextGeneration);
    }
    if (imageVisualsChanged) next=next->withImageVisuals(*patch.imageVisuals,nextGeneration);
    if (!history && userEditBindings_ && !action.empty()) {
        std::set<ObjectId> imageTargets;
        if (resource_layers::imageField(*userEditBindings_,command,imageTargets) &&
            (command.at("value")=="" || (!preparedImages.empty() && command.contains("sourceImage")))) {
            if (galleryImport) {
                const auto& root=next->metadataRoot();
                const auto previous=root.find(personalGalleryMetadataKey);
                auto layer=previous==root.end()?json{}:*previous;
                auto changes=patch.objects;
                for (const auto id:imageTargets)
                    if (std::ranges::none_of(changes,[id](const auto& value){return value.id==id;}))
                        if (const auto* current=next->object(id)) changes.push_back(*current);
                gallery_scene::recordLayer(layer,changes,imageTargets,command.at("sourceImage"),
                    [&](ObjectId id){return before->object(id);});
                if (previous==root.end() || *previous!=layer)
                    next=next->withPersonalGallery(std::move(layer),nextGeneration);
            } else {
                auto metadata=json::parse(next->libraryMetadata());
                resource_layers::recordImageSelection(metadata,imageTargets,command,resource_layers::studioHost);
                auto encoded=metadata.dump();
                if (encoded!=next->libraryMetadata()) next=next->patch({},std::move(encoded),nextGeneration);
            }
        }
    }
    const auto nextObjectId=std::max(before->header().nextObjectId,sceneManager_.nextObjectId());
    if (next->header().nextObjectId<nextObjectId)
        next=next->withAllocatorHighwater(nextObjectId);
    bool localGroupEdit=false;
    SceneEditSystem::GroupSession updatedGroupSession;
    if (defaultGroup) {
        const auto id=*defaultGroup;
        const auto& graph=sceneManager_.graph();
        auto local=preparedImages.empty() && !imageVisualsChanged?
            planPublicObjectGroupDefaultsPatch(*before,*next,graph,id,patch.objects):std::nullopt;
        if (local) {
            if (imageStylePreview) return presentStyle(local->objects);
            std::vector<ObjectId> targets;
            std::map<ObjectId,const SavedObject*> replacements;
            for (const auto& object:local->objects) {
                targets.push_back(object.id);
                replacements.emplace(object.id,&object);
            }
            const auto world=resolveTransformPaths(graph,targets,[&](ObjectId target,const Object*) -> std::optional<Object> {
                if (const auto proposed=replacements.find(target);proposed!=replacements.end())
                    return proposed->second->transform;
                const auto* object=next->object(target);
                return object?std::optional(object->transform):std::nullopt;
            });
            if (!world) return E_INVALIDARG;
            validateAffectedSceneTransformPaths(*before,graph,*world,local->objects);
            next=next->patch(local->objects,std::move(local->libraryMetadata),nextGeneration);
            std::erase_if(patch.objects,[&](const auto& object) {return replacements.contains(object.id);});
            patch.objects.insert(patch.objects.end(),std::make_move_iterator(local->objects.begin()),
                std::make_move_iterator(local->objects.end()));
            const auto& current=sceneHistory_.objectGroupSession();
            const auto parked=current.groups.find(id);
            if (parked!=current.groups.end() && parked->second->pendingDefaults.size()!=parked->second->parked.size()) {
                auto staged=current;
                if (staged.markParkedDefaults(id))
                    updatedGroupSession=std::make_shared<const PublicObjectGroupSession>(std::move(staged));
            }
            localGroupEdit=true;
        } else {
            if (imageStylePreview) return presentStyle(patch.objects);
            // Topology and prepared resources still cross the ordinary structural edit boundary.
            auto candidate=next->materialize();
            candidate.generation=before->generation();
            auto edit=resetPublicObjectGroup(candidate,id);
            const auto* previous=sceneHistory_.acceptedState();
            if (!previous) return E_ACCESSDENIED;
            reconcilePublicObjectGroupStructure(*previous,candidate,id,edit);
            std::set<ObjectId> affected{id};
            for (const auto& object:patch.objects) affected.insert(object.id);
            edit.includeAffected(affected);
            edit_mode::SceneChange change{S_OK,std::move(candidate),std::move(affected)};
            const auto interaction=command.value("interactionId",std::string{});
            if (!interaction.empty()) change.historyInteraction=command.at("clientId").get<std::string>()+"/"+
                command.at("instanceId").get<std::string>()+"/"+command.at("controlId").get<std::string>()+"/"+interaction;
            const auto code=commitEditModeChange(std::move(change),preparedImages,
                SceneChangeSource::EditMode,LiveEditImages::Collect,&command);
            if (FAILED(code)) return code;
            acknowledge(sceneHistory_.acceptedGeneration());
            json values=json::array();
            for (const auto& value:patch.values)
                values.push_back({{"instanceId",value.instanceId},{"controlId",value.controlId},{"value",value.value}});
            updateInteractiveUserEdit(std::move(values),true,galleryImport?std::optional{false}:std::nullopt);
            return S_OK;
        }
    }
    struct Swap { std::size_t index; SceneObject object; bool imageVisualChanged,geometryChanged; };
    std::vector<Swap> swaps; swaps.reserve(patch.objects.size());
    bool imageComponentsChanged=false;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    for (const auto& saved:patch.objects) {
        const auto found=indices.find(saved.id); const auto* original=before->object(saved.id);
        if (found==indices.end() || !original) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const auto& current=sceneManager_.objectAt(found->second);
        auto live=current;
        imageComponentsChanged|=original->basic.image.has_value()!=saved.basic.image.has_value();
        mergeInteractiveTransform(live.object,original->transform,saved.transform);
        if (original->name!=saved.name) live.name=saved.name;
        if (original->disabledComponents!=saved.disabledComponents) live.disabledComponents=saved.disabledComponents;
        const auto component=[](const auto& previous,const auto& value,auto& target) { if (previous!=value) target=value; };
        component(original->custom.slot,saved.custom.slot,live.custom.slot);
        component(original->custom.item,saved.custom.item,live.custom.item);
        component(original->custom.objectGroup,saved.custom.objectGroup,live.custom.objectGroup);
        component(original->custom.slotPresentation,saved.custom.slotPresentation,live.custom.slotPresentation);
        component(original->custom.indicatorBar,saved.custom.indicatorBar,live.custom.indicatorBar);
        component(original->custom.clock,saved.custom.clock,live.custom.clock);
        component(original->custom.clockText,saved.custom.clockText,live.custom.clockText);
        component(original->basic.text,saved.basic.text,live.basic.text);
        component(original->basic.rectangle,saved.basic.rectangle,live.basic.rectangle);
        component(original->basic.outline,saved.basic.outline,live.basic.outline);
        component(original->basic.clickAction,saved.basic.clickAction,live.basic.clickAction);
        component(original->basic.childSize,saved.basic.childSize,live.basic.childSize);
        component(original->basic.editExposure,saved.basic.editExposure,live.basic.editExposure);
        component(original->basic.hoverSend,saved.basic.hoverSend,live.basic.hoverSend);
        component(original->basic.hoverReceive,saved.basic.hoverReceive,live.basic.hoverReceive);
        component(original->basic.animation,saved.basic.animation,live.basic.animation);
        if (saved.basic.image) {
            const auto* previous=original->basic.image?&*original->basic.image:nullptr;
            if (!previous) live.basic.image.emplace();
            auto& image=*live.basic.image; const auto& value=*saved.basic.image;
            if (!previous || previous->path!=value.path) {
                if (value.path.empty()) {image.path.clear();image.image.reset();image.label.clear();}
                else {
                const auto ready=preparedImages.find(value.path);
                if (ready==preparedImages.end()) return E_PENDING;
                if (!ready->second) return E_FAIL;
                image.path=value.path; image.image=ready->second;
                image.label=image.image->originalName;
                }
            }
            if (value.path.empty()) {
                const auto* chosen=gallery_scene::selection(next->metadataRoot(),saved.id);
                image.image=chosen && chosen->value("missing",false)?missingObjectImage():nullptr;
            }
            const auto field=[&](auto runtime,auto stored) { if (!previous || previous->*stored!=value.*stored) image.*runtime=value.*stored; };
            field(&ImageComponent::width,&SavedImage::width); field(&ImageComponent::height,&SavedImage::height);
            field(&ImageComponent::offsetX,&SavedImage::offsetX); field(&ImageComponent::offsetY,&SavedImage::offsetY);
            field(&ImageComponent::scale,&SavedImage::scale);
            field(&ImageComponent::cropTop,&SavedImage::cropTop); field(&ImageComponent::cropBottom,&SavedImage::cropBottom);
            field(&ImageComponent::cropLeft,&SavedImage::cropLeft); field(&ImageComponent::cropRight,&SavedImage::cropRight);
            field(&ImageComponent::pixelGrid,&SavedImage::pixelGrid); field(&ImageComponent::shadow,&SavedImage::shadow);
            field(&ImageComponent::colorFill,&SavedImage::colorFill);
            field(&ImageComponent::filterMode,&SavedImage::filterMode); field(&ImageComponent::nineSlice,&SavedImage::nineSlice);
            if (!previous || previous->animationSpeed!=value.animationSpeed) {
                if (value.animationSpeed) { if (!image.animation) image.animation.emplace(); image.animation->playback.speed=*value.animationSpeed; }
                else image.animation.reset();
            }
        } else if (original->basic.image) live.basic.image.reset();
        if (original->basic.text!=saved.basic.text) {
            if (history) {
                std::wstring error; const auto code=prepareObjectText(live,error,false,true);
                if (FAILED(code)) return code;
            } else if (!installInteractivePreparedText(live,command)) return E_PENDING;
        }
        const bool imageVisualChanged=current.basic.image.has_value()!=live.basic.image.has_value() ||
            (current.basic.image && live.basic.image &&
             (current.basic.image->path!=live.basic.image->path ||
              current.basic.image->nineSlice!=live.basic.image->nineSlice ||
              current.basic.image->offsetX!=live.basic.image->offsetX ||
              current.basic.image->offsetY!=live.basic.image->offsetY ||
              current.basic.image->scale!=live.basic.image->scale));
        const bool shadowChanged=current.basic.image && live.basic.image &&
            current.basic.image->shadow!=live.basic.image->shadow;
        const bool geometryChanged=imageVisualChanged || shadowChanged || current.basic.outline!=live.basic.outline;
        swaps.push_back({found->second,std::move(live),imageVisualChanged,geometryChanged});
    }
    auto interaction=command.value("interactionId",std::string{});
    if (!interaction.empty() && !history) interaction=command.at("clientId").get<std::string>()+"/"+
        command.at("instanceId").get<std::string>()+"/"+command.at("controlId").get<std::string>()+"/"+interaction;
    const auto invalidate=[&](const Swap& swap) {
        sceneCache_.invalidateObject(swap.object.id);
        if (swap.geometryChanged) sceneCache_.invalidateGeometry(swap.object.id);
    };
    for (auto& swap:swaps) { sceneManager_.swapObject(swap.index,swap.object); invalidate(swap); }
    auto previousImageVisuals=imageVisualsChanged?std::move(*patch.imageVisuals):ImageVisualMap{};
    std::vector<ObjectId> affectedImageVisuals;
    const auto invalidateImageVisuals=[&](std::span<const ObjectId> affected) {
        // Normal-mode transparent hit testing also uses the layout revision to
        // reprobe hover under a stationary pointer after the image moves.
        bool refreshPresentation=(!editMode_ || !swaps.empty()) && !affected.empty();
        for (const auto id:affected) {
            if (!editMode_) sceneCache_.invalidateGeometry(id);
            else if (sceneCache_.invalidateImageVisual(id)) refreshPresentation=true;
        }
        if (refreshPresentation) presentation_.invalidate();
    };
    if (imageVisualsChanged) {
        affectedImageVisuals=sceneManager_.swapImageVisuals(previousImageVisuals);
        std::ranges::sort(affectedImageVisuals);
        invalidateImageVisuals(affectedImageVisuals);
    }
    if (!swaps.empty() || !affectedImageVisuals.empty()) {
        editorRenderCache_.clear();
        std::optional<ImageVisualRefresh> refresh;
        if (galleryAdjustment && swaps.empty()) {
            const bool previewScale=!refreshWorkspace && command.at("field")=="image.scale";
            refresh=ImageVisualRefresh{previewScale?std::span<const ObjectId>(affectedImageVisuals):std::span<const ObjectId>{}};
        }
        const auto mode=imageStyleEdit && !localGroupEdit?SceneSync::EditorPreview:SceneSync::Full;
        if (!synchronizeScene(mode,refresh)) {
            for (auto& swap:swaps) { sceneManager_.swapObject(swap.index,swap.object); invalidate(swap); }
            if (imageVisualsChanged) {
                invalidateImageVisuals(sceneManager_.swapImageVisuals(previousImageVisuals));
            }
            editorRenderCache_.clear(); synchronizeScene(); return E_FAIL;
        }
    }
    // Only gesture-owned position fields can be reverted by cancellation.
    // Other properties are always read from the newly accepted live object.
    const bool releaseHistoryPins=fromSettings && (sceneHistory_.undoCount() || sceneHistory_.redoCount());
    sceneHistory_.acceptInteractive(next,std::move(interaction),GetTickCount64(),!history && !fromSettings,
        std::move(updatedGroupSession));
    if (fromSettings) sceneHistory_.clear();
    if (replay) sceneHistory_.complete(replay->redo);
    workspaceGeneration_=nextGeneration; stateDirty_=true; projectSaveError_=S_OK; projectStatusDirty_=true;
    if (!history) recordOffscreenPlacement(before,next,&command,std::span<const SavedObject>(patch.objects));
    // Native owns the save even if a detached/failed presentation cannot
    // publish its acknowledgement. The timer then selects the real deadline.
    SetTimer(controls_,interactiveSaveTimer,1,nullptr);
    if (!preparedImages.empty()) {
        auto images=sceneHistory_.acceptedImages();
        images.insert(preparedImages.begin(),preparedImages.end());
        std::set<std::wstring> retained;
        next->forEachObject([&](const SavedObject& object) {
            if (object.basic.image) retained.insert(object.basic.image->path);
            if (object.custom.indicatorBar) retained.insert(object.custom.indicatorBar->emptyImagePath);
        });
        std::erase_if(images,[&](const auto& item){return !retained.contains(item.first);});
        sceneHistory_.retainLatestHistoryImages(preparedImages);
        sceneHistory_.setAcceptedImages(std::move(images));
        refreshAssetPins();
    } else if (releaseHistoryPins) refreshAssetPins();
    if (!history) acknowledge(nextGeneration);
    std::map<std::pair<std::string,std::string>,json> changedValues;
    for (const auto& value:patch.values) changedValues[{value.instanceId,value.controlId}]=value.value;
    if (userEditBindings_) {
        if (!swaps.empty()) {
            for (const auto& swap:swaps) if (swap.imageVisualChanged) affectedImageVisuals.push_back(swap.object.id);
            std::ranges::sort(affectedImageVisuals);
            affectedImageVisuals.erase(std::unique(affectedImageVisuals.begin(),affectedImageVisuals.end()),affectedImageVisuals.end());
        }
        const auto& byObject=userEditBindings_->objectControls;
        for (const auto id:affectedImageVisuals) {
            for (auto entry=byObject.lower_bound({id,std::string{}});entry!=byObject.end() && entry->first.first==id;++entry) {
                const auto& field=entry->first.second;
                if (field!="image.offsetX" && field!="image.offsetY" && field!="image.scale") continue;
                for (const auto& key:entry->second) try {
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
                    observeInteractiveEdit(&InteractiveEditMetrics::imageVisualProjectionComparisons);
#endif
                    const auto& binding=userEditBindings_->controls.at(key);
                    const auto previous=userEditBindingValue(binding,*before);
                    const auto current=userEditBindingValue(binding,*next);
                    if (previous!=current) changedValues[key]=current;
                } catch (...) { /* Removed Image bindings are refreshed by the full model. */ }
            }
        }
    }
    json values=json::array();
    for (const auto& [key,value]:changedValues)
        values.push_back({{"instanceId",key.first},{"controlId",key.second},{"value",value}});
    // Image selection and group values refresh the editor immediately. The
    // buffered save dispatch also updates the workspace fingerprint.
    std::optional<bool> updateWorkspace;
    if (history) updateWorkspace=true;
    else if (galleryAdjustment) updateWorkspace=refreshWorkspace;
    else if (galleryImport || localGroupEdit || (action=="objectEditor.set" &&
        command.at("field").get_ref<const std::string&>().starts_with("objectGroup."))) updateWorkspace=false;
    if (imageStyleEdit)
        updateInteractiveUserEdit(std::move(values),false,false,objectEditorImageStyleFieldDelta(command,patch.value));
    else
        updateInteractiveUserEdit(std::move(values),!galleryAdjustment && (!replay || replay->refreshEditor),updateWorkspace);
    queueInteractiveSave();
    if (imageComponentsChanged) { librarySnapshotDirty_=true; requestLibrarySnapshot(true); }
    return S_OK;
}
UserEditPreparationSystem& Probe::ensureInteractivePreparation() {
    if (!interactivePreparation_) {
        const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
        interactivePreparation_=std::make_unique<UserEditPreparationSystem>(root,[window=controls_] {
            PostMessageW(window,interactivePreparedMessage,0,0);
        });
    }
    return *interactivePreparation_;
}
void Probe::queueInteractivePreparation(const nlohmann::json& command,const UserEditPatch& patch,
    std::optional<UserEditPreparationSystem::ProjectImageSource> projectImageSource) {
    bool exact=studioValidationLive() || assetSceneActive();
    if (patch.requiresImagePreparation) {
        if (const auto* slice=projectImageSource?projectImageSource->imageDefault():nullptr; slice && slice->enabled) exact=true;
        std::set<ObjectId> targets;
        if (userEditBindings_ && resource_layers::imageField(*userEditBindings_,command,targets))
            if (const auto& snapshot=sceneHistory_.acceptedSnapshot()) for (const auto id:targets) {
                if (const auto* object=snapshot->object(id);object && object->basic.image &&
                    (object->basic.image->nineSlice.enabled || object->basic.image->pixelGrid)) exact=true;
            }
        for (const auto& object:patch.objects) if (object.basic.image &&
            (object.basic.image->nineSlice.enabled || object.basic.image->pixelGrid)) exact=true;
    }
    if (!ensureInteractivePreparation().submit(command,patch.requiresImagePreparation,
        patch.requiresTextPreparation?patch.objects:std::vector<SavedObject>{},std::move(projectImageSource),
        exact?ImageDecodeIntent::ExactWithDisplay:ImageDecodeIntent::SceneDisplay)) {
        const InteractiveKey key{command.at("clientId").get<std::string>(),command.at("instanceId").get<std::string>(),command.at("controlId").get<std::string>()};
        auto& ack=interactiveStreams_.at(key).ack;
        ack["status"]="rejected"; ack["error"]="자원 준비 요청이 가득 찼습니다. 다시 시도하세요.";
        dirtyInteractiveAcks_.insert(key); updateInteractiveUserEdit();
    }
}
bool Probe::installInteractivePreparedText(SceneObject& object,const nlohmann::json&) {
    const auto ready=std::find_if(interactivePreparedText_.begin(),interactivePreparedText_.end(),[&](const SceneObject& value) {
        return value.id==object.id && value.basic.text==object.basic.text;
    });
    if (ready==interactivePreparedText_.end()) return false;
    object.preparedText=ready->preparedText; object.textWidth=ready->textWidth; object.textHeight=ready->textHeight;
    // The accepted patch owns the whole-DIP object size and its component mirrors.
    return true;
}
void Probe::receiveInteractivePreparation() {
    if (!interactivePreparation_) return;
    while (auto result=interactivePreparation_->take()) {
        const auto& command=result->command;
        const auto action=command.value("action",std::string{});
        if (action=="objectEditor.galleryOpen" || action=="objectEditor.galleryThumbnail") {
            finishObjectEditorGallery(*result);
            continue;
        }
        if (action=="editMode.prepareImages") {
            finishEditModePreparation(*result);
            continue;
        }
        bool galleryImportAdded=false;
        if (result->galleryFileImport) {
            const auto& files=result->galleryImportResults;
            galleryImportAdded=SUCCEEDED(result->code) && std::ranges::any_of(files,[](const auto& file) {
                return file.value("status",std::string{})=="added";
            });
            const bool picker=action=="objectEditor.pickFile";
            if (objectEditorGalleryCurrent(command) && objectEditorGallery_->viewOpen) {
                objectEditorWindow_->postEvent({{"kind","objectEditorGalleryFileImport"},
                    {"galleryId",objectEditorGallery_->id},{"requestId",command.value("requestId",std::string{})},
                    {"source",picker?"picker":"drop"},{"status",SUCCEEDED(result->code)?"ok":"unavailable"},
                    {"files",files.is_array()?files:nlohmann::json::array()}});
            }
            if (!picker) continue;
        }
        const InteractiveKey key{command.at("clientId").get<std::string>(),command.at("instanceId").get<std::string>(),command.at("controlId").get<std::string>()};
        const auto stream=interactiveStreams_.find(key);
        if (stream==interactiveStreams_.end() || stream->second.sequence!=stateUnsigned(command.at("sequence")) ||
            stream->second.ack.contains("status")) continue;
        auto& ack=stream->second.ack;
        if (result->galleryFileImport) {
            const auto code=result->code;
            if (SUCCEEDED(code)) {
                ack["status"]="applied";
                ack["galleryImportAdded"]=galleryImportAdded;
                ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
            } else {
                const bool canceled=code==HRESULT_FROM_WIN32(ERROR_CANCELLED);
                ack["status"]=canceled?"canceled":"rejected";
                ack["error"]=canceled?"":"선택한 이미지들을 보관함에 추가하지 못했습니다.";
                ack["hresult"]=static_cast<std::int32_t>(code);
            }
            dirtyInteractiveAcks_.insert(key);
            updateInteractiveUserEdit(nlohmann::json::array(),false,false);
            continue;
        }
        const bool galleryImport=objectEditorGalleryImport(action,command);
        auto code=result->code;
        const char* stage="image_preparation";
        if (!stateReady_ || !stateWritable_ || restoring_ || !sceneHistory_.acceptedSnapshot() ||
            !userEditBindings_ || command.value("bindingToken",std::string{})!=userEditBindings_->token ||
            command.value("sceneId",std::string{})!=workspaceSceneId_ ||
            stateUnsigned(command.at("targetEpoch"))!=workspaceEpoch_ || sceneHistory_.editBarrier() ||
            librarySceneBusy() || closing_) {
            code=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            stage="scene_context";
        }
        if (SUCCEEDED(code)) try {
            stage="edit_binding";
            const bool editor=action.starts_with("objectEditor.");
            const bool detached=editor && (!objectEditorInputCurrent(command) ||
                (command.contains("galleryId") && !objectEditorGalleryCurrent(command)));
            std::set<ObjectId> acceptedIds;
            if (editor) {
                for (const auto& id:command.at("editorAcceptedIds")) acceptedIds.insert(stateUnsigned(id));
                if (acceptedIds.empty()) throw E_ACCESSDENIED;
            }
            auto patch=editor?evaluateUserEditBatch(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),command.at("targets"),
                command.at("value"),acceptedIds,command.value("target",std::string{}),command.value("editorGroupMembers",false)):
                evaluateUserEditBinding(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),
                    command.at("instanceId").get<std::string>(),command.at("controlId").get<std::string>(),command.at("value"));
            code=patch.code;
            if (SUCCEEDED(code)) {
                stage="geometry";
                UserEditImageResize imageResize;
                if (galleryImport) patch.requiresImagePreparation=true;
                const auto& value=command.at("value");
                const bool imageSelection=patch.requiresImagePreparation && value.is_string() &&
                    !value.get_ref<const std::string&>().empty();
                if (imageSelection) {
                    const auto path=profile_detail::path(value.get_ref<const std::string&>()).wstring();
                    const auto image=result->images.find(path);
                    if (image==result->images.end() || !image->second || isMissingResourceImage(*image->second) ||
                        !image->second->width || !image->second->height) throw E_FAIL;
                    if (!resource_layers::imageField(*userEditBindings_,command,imageResize.targets)) throw E_ACCESSDENIED;
                    imageResize.imageWidth=image->second->originalWidth();
                    imageResize.imageHeight=image->second->originalHeight();
                    if (result->projectImageSource) {
                        const auto& source=*result->projectImageSource;
                        for (const auto id:imageResize.targets) {
                            const auto* previous=sceneHistory_.acceptedSnapshot()->object(id);
                            if (!previous) throw E_ACCESSDENIED;
                            const auto prior=previous->basic.image?&*previous->basic.image:nullptr;
                            const auto found=std::ranges::find(patch.objects,id,&SavedObject::id);
                            if (found!=patch.objects.end()) {
                                source.applyImageDefault(*found,prior);
                            } else if (prior && source.imageDefault()) {
                                auto updated=*previous;
                                source.applyImageDefault(updated,prior);
                                if (updated.basic.image->nineSlice!=prior->nineSlice)
                                    patch.objects.push_back(std::move(updated));
                            }
                        }
                    }
                }
                code=prepareUserEditGeometry(*sceneHistory_.acceptedSnapshot(),patch,result->textObjects,sceneManager_.graph(),
                    imageSelection?&imageResize:nullptr);
                if (code==E_PENDING) { queueInteractivePreparation(command,patch,std::move(result->projectImageSource)); continue; }
                if (FAILED(code)) throw code;
                stage="scene_apply";
                // Rebase a Studio preview that started while these resources were being prepared.
                struct ResumePreview {
                    Probe& probe; std::vector<ProjectEditRequest> fields;
                    ~ResumePreview() {
                        if (!fields.empty()) try { probe.resumeProjectPreviews(std::move(fields)); }
                            catch (...) { probe.stateWritable_=false; }
                    }
                } resume{*this,suspendProjectPreviews()};
                if (!stateWritable_) throw E_ACCESSDENIED;
                interactivePreparedText_=std::move(result->textObjects);
                code=applyInteractiveUserEdit(patch,command,result->images);
                interactivePreparedText_.clear();
                if (code==E_PENDING) { queueInteractivePreparation(command,patch,std::move(result->projectImageSource)); continue; }
                if (SUCCEEDED(code) && action=="objectEditor.galleryApply" && !detached) try {
                    if (objectEditorGalleryCurrent(command))
                        objectEditorWindow_->postEvent({{"kind","objectEditorGallerySelection"},{"galleryId",command.at("galleryId")},
                            {"currentEntryId",command.at("entryId")}});
                } catch (...) { /* The edit has already been accepted. */ }
                if (detached && SUCCEEDED(code)) queueInteractiveSave(true);
            }
        } catch (HRESULT error) { code=error; } catch (...) { code=E_INVALIDARG; }
        if (FAILED(code)) {
            const bool canceled=code==HRESULT_FROM_WIN32(ERROR_CANCELLED);
            if (!canceled && action=="objectEditor.galleryApply") logObjectEditorGalleryApplyFailure(command,stage,code);
            ack["status"]=canceled?"canceled":"rejected";
            ack["error"]=canceled?"":galleryImport?"이미지를 불러오거나 원본 이미지 비율을 적용하지 못했습니다.":
                "이미지 또는 텍스트를 준비하지 못했습니다. 마지막 정상 값을 유지합니다.";
            ack["hresult"]=static_cast<std::int32_t>(code); dirtyInteractiveAcks_.insert(key); updateInteractiveUserEdit();
        }
    }
    if (closeRequested_ && interactivePreparation_->idle()) close();
}
void Probe::queueInteractiveSave(bool force) {
    if (!sceneHistory_.interactiveDirty()) forceInteractiveSave_=false;
    else if (force) forceInteractiveSave_=true;
    KillTimer(controls_,interactiveSaveTimer);
    if (!state_ || !stateReady_ || !stateWritable_ || restoring_ || closing_ || librarySceneBusy() ||
        sceneHistory_.hasInFlightSave() || sceneHistory_.hasLatestSave()) return;
    const auto now=GetTickCount64();
    const auto snapshot=sceneHistory_.nextInteractiveSave(now,
        forceInteractiveSave_ || sceneHistory_.editBarrier() || closeRequested_);
    if (!snapshot) {
        if (!sceneHistory_.interactiveDirty()) forceInteractiveSave_=false;
        if (const auto due=sceneHistory_.interactiveSaveDue(now))
            SetTimer(controls_,interactiveSaveTimer,static_cast<UINT>(std::clamp<std::uint64_t>(*due-now,1,30000)),nullptr);
        return;
    }
    const auto dispatchStarted=std::chrono::steady_clock::now();
    const auto sequence=state_->requestSnapshot(snapshot);
    const auto requestUs=std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-dispatchStarted).count();
    if (!sequence) {
        const auto error=HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        sceneHistory_.failInteractiveSave(error,GetTickCount64());
        SetTimer(controls_,interactiveSaveTimer,1000,nullptr);
        updateInteractiveUserEdit({},false);
        if (settleDetailSceneSettingsSave(snapshot->header().sceneId,snapshot->generation(),error)) updateSettings(false);
        return;
    }
    sceneHistory_.admitInteractiveSave(snapshot,sequence);
    // A closed editor or an interrupted gesture may never send its final sample.
    updateInteractiveUserEdit({},false,true);
    forceInteractiveSave_=false;
    const auto dispatchUs=std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-dispatchStarted).count();
    if (dispatchUs>=50000) try { HUD_LOG_EVENT(LogLevel::Info,"scene","save_dispatch_slow",
        {{"dispatchUs",dispatchUs},{"requestUs",requestUs},{"generation",snapshot->generation()}}); } catch (...) {}
}
bool Probe::deferForInteractiveSave(const nlohmann::json& command,bool appSettings,bool installedPrefab) {
    if (!sceneHistory_.interactiveDirty() && !sceneHistory_.interactiveSaveInFlight()) return false;
    if (interactiveBarrierCommand_) throw HRESULT_FROM_WIN32(ERROR_BUSY);
    interactiveBarrierCommand_=InteractiveBarrierCommand{command,appSettings,installedPrefab};
    sceneHistory_.setEditBarrier(true);
    // A prior conflict admits neither a forced save nor a retry timer.
    if (sceneHistory_.interactiveConflict() && FAILED(sceneHistory_.interactiveSaveError()) &&
        !sceneHistory_.interactiveSaveInFlight()) finishInteractiveBarrier();
    else queueInteractiveSave(true);
    return true;
}
void Probe::finishInteractiveBarrier() {
    if (!interactiveBarrierCommand_) return;
    const auto error=sceneHistory_.interactiveSaveError();
    if (SUCCEEDED(error) && (sceneHistory_.interactiveDirty() || sceneHistory_.interactiveSaveInFlight())) return;
    auto barrier=std::move(*interactiveBarrierCommand_);
    interactiveBarrierCommand_.reset();
    sceneHistory_.setEditBarrier(false);
    auto& command=barrier.command;
    if (command.at("action")=="objectEditor.galleryDelete") {
        auto code=error;
        if (SUCCEEDED(code)) try {
            // This carries the original, already confirmed scene and entry.
            submitObjectEditorGalleryDeletion(command);
            return;
        } catch (HRESULT result) { code=result; } catch (...) { code=E_FAIL; }
        LibraryWorkResult failure;
        failure.command=std::move(command);
        failure.requestId=failure.command.at("requestId").get<std::string>();
        failure.result.code=code;
        failure.result.message=L"이미지를 삭제하지 못했습니다.";
        finishObjectEditorGalleryMutation(failure);
        status(failure.result.message);
        return;
    }
    if (FAILED(error)) {
        libraryOperation_={{"requestId",command.at("requestId")},{"action",command.at("action")},{"phase","terminal"},
            {"terminal",true},{"durable",false},{"status","failed"},{"errorCode","SCENE_SAVE_BARRIER_FAILED"},
            {"hresult",static_cast<std::int32_t>(error)},
            {"message","마지막 변경을 저장하지 못해 장면 전환을 중단했습니다."}};
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        if (barrier.appSettings && command.at("action")=="preset.apply")
            logPresetApplyFailure("failed","SCENE_SAVE_BARRIER_FAILED","scene-save",error);
#endif
        updateSettings();
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        startRecommendedAssets();
#endif
        if (barrier.installedPrefab && !closing_ && !closeRequested_ && !libraryClosing_) {
            const auto english=objectLibraryEnglish();
            showCanvasLibraryMessage(settingsWindow_.get(),controls_,appSettings_,
                english?L"Add object":L"객체 추가",english?
                L"Recent scene changes could not be saved. Resolve the save error and try adding the object again.":
                L"최근 장면 변경을 저장하지 못했습니다. 저장 문제를 해결한 뒤 객체를 다시 추가하세요.");
        }
        return;
    }
    settingsCommand(std::move(command),barrier.appSettings,false,barrier.installedPrefab);
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    startRecommendedAssets();
#endif
}
