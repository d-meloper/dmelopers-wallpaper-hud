// Included after the ObjectEditor section clipboard declarations, inside namespace hud.

std::optional<ObjectId> Probe::editModeOwnedSlotItem(ObjectId slotId) const {
    const auto snapshot=sceneHistory_.acceptedSnapshot();
    if (!snapshot || snapshot->header().sceneId!=workspaceSceneId_ || sceneHistory_.hasPreview() || !editExposed(slotId))
        return {};
    const auto& graph=sceneManager_.graph();
    if (objectEditorContentSlot(*snapshot,slotId)!=slotId) return {};
    if (const auto parent=graph.parent(slotId)) {
        const auto* group=snapshot->object(*parent);
        if (group && group->custom.objectGroup && group->custom.objectGroup->templateId==slotId) return {};
    }
    const auto itemId=objectEditorSlotItem(*snapshot,slotId);
    const auto* item=itemId?snapshot->object(*itemId):nullptr;
    if (!item || graph.parent(*itemId)!=slotId || !objectEditorItemAllowed(*userEditBindings_,*item)) return {};
    return itemId;
}

edit_mode::SceneChange Probe::planEditModeSlotItemEjection(ObjectId slotId,ObjectId itemId) {
    if (!editModeChangeReady() || !detailSceneEditAdmits(slotId) || editModeOwnedSlotItem(slotId)!=itemId)
        return {E_ACCESSDENIED};
    const auto world=worldTransforms(true);
    if (!world || !world->contains(slotId) || !world->contains(itemId)) return {E_INVALIDARG};
    const auto& graph=sceneManager_.graph();
    const auto slots=sceneCache_.slotPresentation(sceneManager_.objects(),graph);
    return edit_mode::ejectSlotItem(*sceneHistory_.acceptedState(),editModeSceneScope(),*userEditBindings_,slotId,itemId,
        world->at(slotId),world->at(itemId),slots->itemScale(slotId),screen_,SceneCandidateEncoding::DeferToCommit);
}

std::optional<std::pair<ObjectId,ObjectId>> Probe::objectEditorSectionSlotItemTarget(const nlohmann::json& command) const {
    if (!command.value("itemSection",false) || command.at("surface")!="editor" ||
        !objectEditorSectionClipboardCurrent(command) || objectEditorIds_.size()!=1 ||
        selectionManager_.ids()!=objectEditorIds_) return {};
    const auto slotId=*objectEditorIds_.begin();
    const auto itemId=editModeOwnedSlotItem(slotId);
    if (!itemId) return {};
    const auto& snapshot=*sceneHistory_.acceptedSnapshot();
    const auto& bindings=*userEditBindings_;
    if (!objectEditorUsesSlot(bindings,snapshot,slotId) || objectEditorDefaultsTarget(bindings,snapshot,slotId)!=slotId)
        return {};
    const auto editor=objectEditorLastModel_.find("objectEditor");
    if (editor==objectEditorLastModel_.end() || !editor->value("slotEditor",false) ||
        editor->at("itemId").is_null() || stateUnsigned(editor->at("itemId"))!=*itemId ||
        stateUnsigned(editor->at("contentSlotId"))!=slotId) return {};
    return std::pair{slotId,*itemId};
}

ObjectEditorSectionChangePlan Probe::planObjectEditorSectionItemDeletion(const nlohmann::json& command) {
    ObjectEditorSectionChangePlan result;
    const auto target=objectEditorSectionSlotItemTarget(command);
    const auto* before=target && editModeChangeReady()?sceneHistory_.acceptedState():nullptr;
    if (!before) return result;
    result.change=edit_mode::deleteSlotItem(*before,editModeSceneScope(),target->first,target->second,
        SceneCandidateEncoding::DeferToCommit);
    if (SUCCEEDED(result.change.code) && result.change.candidate) {
        result.applicable=1;
        result.change.holdObjectEditor=true;
    }
    return result;
}

ObjectEditorSectionChangePlan Probe::planObjectEditorSectionItemEjection(const nlohmann::json& command) {
    ObjectEditorSectionChangePlan result;
    if (const auto target=objectEditorSectionSlotItemTarget(command)) {
        result.change=planEditModeSlotItemEjection(target->first,target->second);
        if (SUCCEEDED(result.change.code) && result.change.candidate) result.applicable=1;
    }
    return result;
}
