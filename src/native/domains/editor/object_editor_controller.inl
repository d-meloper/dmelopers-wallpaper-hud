// Included after the common library and interactive controllers.
namespace {
std::size_t objectEditorTargetIndex(std::string_view target) {
    if (target.empty()) return 0;
    if (target=="slot") return 1;
    if (target=="item") return 2;
    throw E_INVALIDARG;
}

constexpr double slotBorderDensityMax=2.0;
constexpr double slotBorderDensityStepsPerUnit=10.0;

const SavedImage* objectEditorSlotNineSliceImage(const SavedObject& object) {
    const auto& image=object.basic.image;
    return image && object.componentEnabled(ComponentType::Image) && !image->path.empty() &&
        image->nineSlice.enabled?&*image:nullptr;
}

std::optional<ObjectId> objectEditorSlotItemSizeLinkTarget(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const ObjectGraph& graph,ObjectId slotId) {
    if (!objectEditorUsesSlot(plan,snapshot,slotId)) return {};
    const auto contentSlot=objectEditorContentSlot(snapshot,slotId);
    const auto* content=snapshot.object(contentSlot);
    if (!content || !userEditObjectExposed(plan,*content)) return {};
    const auto item=sceneSlotItemSizeTarget(snapshot,graph,contentSlot);
    const auto* itemObject=item?snapshot.object(*item):nullptr;
    return itemObject && objectEditorItemAllowed(plan,*itemObject)?item:std::nullopt;
}

bool objectEditorCanLinkSlotItemSize(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const ObjectGraph& graph,ObjectId slotId) {
    return objectEditorSlotItemSizeLinkTarget(plan,snapshot,graph,slotId) &&
        canEnableSlotItemSizeLink(snapshot,graph,objectEditorContentSlot(snapshot,slotId));
}

bool objectEditorCanDriveSlotSize(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const ObjectGraph& graph,ObjectId id,std::string_view target) {
    return target=="slot" && objectEditorContentSlot(snapshot,id)==id &&
        objectEditorCanLinkSlotItemSize(plan,snapshot,graph,id);
}

bool objectEditorRowMatches(const nlohmann::json& row,std::string_view field,std::string_view target) {
    return row.at("field").get_ref<const std::string&>()==field && row.value("target",std::string{})==target;
}

bool objectEditorUsesSlotImageGallery(const nlohmann::json& row,const asset_gallery::Defaults& defaults) {
    return objectEditorRowMatches(row,"image.path","slot") && defaults.hasSlotSkins();
}

ObjectId objectEditorDefaultsTarget(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,ObjectId id) {
    const auto group=objectEditorPublicGroup(plan,snapshot,id);
    return group?group->group->templateId:id;
}

struct ObjectEditorParentSelection {
    edit_mode::GroupMember target;
    std::set<ObjectId> ids;

    nlohmann::json model() const {
        if (const auto* object=std::get_if<ObjectId>(&target))
            return {{"kind","object"},{"id",stateWireUnsigned(*object)}};
        return {{"kind","group"},{"id",std::get<edit_mode::EditGroupId>(target)}};
    }
};

template<class Exposed>
std::optional<ObjectEditorParentSelection> objectEditorParentSelection(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,const ObjectGraph& graph,const std::set<ObjectId>& ids,Exposed exposed) {
    if (ids.empty()) return {};
    const auto eligible=[&](ObjectId id) {
        const auto* object=snapshot.object(id);
        return object && exposed(id) && userEditObjectExposed(plan,*object) && !objectEditorScopedChild(plan,snapshot,*object) &&
            (!object->custom.objectGroup || !object->custom.objectGroup->publicPrefab || objectEditorPublicGroup(plan,snapshot,id));
    };
    const auto& groups=snapshot.editModeEdits().groups;
    if (!groups.empty()) {
        const auto& index=snapshot.editGroupIndex();
        const auto units=edit_mode::selectedEditUnits(groups,index,ids);
        if (units.size()!=1) return {};
        if (const auto group=index.parent(*units.begin())) {
            auto members=index.leaves(groups,*group);
            if (members!=ids && std::ranges::all_of(members,eligible))
                return ObjectEditorParentSelection{*group,std::move(members)};
        }
    } else if (ids.size()!=1) return {};
    const auto parent=graph.parent(*ids.begin());
    if (!parent || !eligible(*parent) || !std::ranges::all_of(ids,[&](ObjectId id){return graph.parent(id)==parent;})) return {};
    const auto links=std::ranges::count_if(snapshot.header().links,[&](const ObjectLink& link) {
        return link.parent==*parent && ids.contains(link.child);
    });
    if (static_cast<std::size_t>(links)!=ids.size()) return {};
    return ObjectEditorParentSelection{*parent,{*parent}};
}

bool objectEditorEnglish(const nlohmann::json& settings) {
    const auto language=settings.value("language",std::string{"system"});
    return language=="en-US" || (language=="system" && PRIMARYLANGID(GetUserDefaultUILanguage())!=LANG_KOREAN);
}

std::set<ObjectId> objectEditorTransformTargets(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& ids,std::string_view target,bool defaultsTarget=false,bool groupMembers=false) {
    if (ids.size()>1 || groupMembers) {
        const auto selection=resolveObjectEditorSelection(plan,snapshot,ids,groupMembers);
        if (!selection.valid) return {};
        if (target=="slot") return selection.scopedSlots?selection.slotIds:std::set<ObjectId>{};
        if (target=="item") return selection.scopedSlots && selection.itemsEditable?selection.itemIds:std::set<ObjectId>{};
        return selection.displayIds;
    }
    auto targets=ids;
    if (ids.size()==1 && (defaultsTarget || !target.empty()))
        targets={objectEditorDefaultsTarget(plan,snapshot,*ids.begin())};
    if (target!="item") return targets;
    std::set<ObjectId> items;
    for (const auto id:targets) {
        if (!objectEditorUsesSlot(plan,snapshot,id)) return {};
        const auto contentSlot=objectEditorContentSlot(snapshot,id);
        const auto* content=snapshot.object(contentSlot);
        const auto item=objectEditorSlotItem(snapshot,contentSlot);
        const auto* child=item?snapshot.object(*item):nullptr;
        if (!content || !userEditObjectExposed(plan,*content) || !child || !objectEditorItemAllowed(plan,*child)) return {};
        items.insert(*item);
    }
    return items;
}
nlohmann::json objectEditorSlotIdentity(const ObjectEditorSelection& selection) {
    auto identity=nlohmann::json::array();
    for (const auto& [id,content]:selection.slotContents)
        identity.push_back({stateWireUnsigned(id),stateWireUnsigned(content.slot),
            content.item?nlohmann::json(stateWireUnsigned(*content.item)):nullptr,content.occupied,content.itemEditable});
    return identity;
}
}

std::vector<ObjectId> objectEditorPreviewTargets(const UserEditBindingPlan& plan,const nlohmann::json& row) {
    std::vector<ObjectId> ids;
    for (const auto& target:row.at("targets")) {
        const auto found=plan.editorBindings.find({target.at("instanceId").get<std::string>(),
            target.at("controlId").get<std::string>()});
        if (found!=plan.editorBindings.end() && found->second.objectId) ids.push_back(found->second.objectId);
    }
    return ids;
}

const SceneObject* objectEditorPreviewObject(const SceneManager& scene,std::span<const ObjectId> ids) {
    for (const auto id:ids)
        if (const auto* object=scene.find(id);object && object->basic.image) return object;
    return nullptr;
}

std::optional<std::string> objectEditorGalleryEntry(const object_editor_gallery::Catalog& catalog,
    const SceneSnapshot& snapshot,const UserEditBindingPlan& plan,ObjectId id,const std::filesystem::path& path) {
    if (const auto* choice=gallery_scene::selection(snapshot.metadataRoot(),id);
        choice && choice->at("applied")==profile_detail::utf8(path)) {
        if (auto entry=catalog.idForKey(choice->at("key").get_ref<const std::string&>())) return entry;
    }
    if (auto entry=catalog.idForRuntime(path);entry || catalog.slotOnly) return entry;

    // A type conversion can preserve an authored object's old image while
    // changing its prefab ID. Verify the image against that same stable object's definitions.
    const auto owner=plan.editModeOwners.find(id);
    if (owner==plan.editModeOwners.end() || plan.sceneId!=snapshot.header().sceneId) return {};
    const auto& instanceId=owner->second;
    const auto verified=plan.verifiedInstances.find(instanceId);
    const auto* instance=snapshot.instanceDefinition(instanceId);
    if (verified==plan.verifiedInstances.end() || !verified->second || !instance) return {};
    const auto& asset=*verified->second;
    if (instance->at("assetId")!=asset.assetId || instance->at("hash")!=asset.packageHash) return {};

    const auto& elements=instance->at("elements");
    const auto mapping=std::ranges::find_if(elements,[id](const auto& runtime){return stateUnsigned(runtime)==id;});
    if (mapping==elements.end()) return {};
    const auto stableId=stateUnsigned(nlohmann::json(mapping.key()));
    const auto knownImage=std::ranges::any_of(asset.definitions,[&](const auto& entry) {
        const auto& definition=entry.second;
        if (definition.authoredSource!=stableId) return false;
        const auto& fields=definition.resetDefaults.fields;
        const auto image=fields.find("image.path");
        return image!=fields.end() && image->is_string() &&
            profile_detail::same(path,profile_detail::path(image->template get_ref<const std::string&>()));
    });
    if (!knownImage) return {};

    const auto& originals=instance->at("baseline").at("objects");
    const auto original=std::ranges::find_if(originals,[stableId](const auto& object){return stateUnsigned(object.at("id"))==stableId;});
    if (original==originals.end()) return {};
    const auto& basic=original->at("components").at("basic");
    if (const auto image=basic.find("image");image!=basic.end())
        return catalog.idForRuntime(profile_detail::path(image->at("path").get_ref<const std::string&>()),asset.assetId);
    return {};
}

bool Probe::canEditObjectWorkspace() const {
    if (stateReady_ && stateWritable_ && activeDetailSceneId()) return true;
    if (objectLibraryRows() && objectLibrarySceneAdmitted()) return true;
    if (!userEditBindings_ || userEditBindings_->sceneId!=workspaceSceneId_) return false;
    if (stateReady_ && stateWritable_ && !assetSceneActive() && hasBuiltInPrefabMenu(libraryModel_)) return true;
    const auto& objects=sceneManager_.objects();
    return std::any_of(objects.begin(),objects.end(),[this](const SceneObject& object) {
        return directEditExposure(object) && editModeMember(object.id);
    });
}

void Probe::ensureObjectEditorWindow() {
    if (objectEditorWindow_) return;
    const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
    objectEditorWindow_=std::make_unique<ObjectEditorWindow>(instance_,controls_,root);
    objectEditorWindow_->setWindowChangedHandler([owner=controls_] { PostMessageW(owner,windowInputRefresh,0,0); });
    objectEditorWindow_->setSubmitHandler([this](nlohmann::json command){settingsCommand(std::move(command));});
}

void Probe::resetObjectEditor(bool repaint) {
    endCanvasTransformPreview();
    clearObjectEditorAppPicker();
    const bool hadSession=!objectEditorSession_.empty();
    const bool clearGalleryCache=!editMode_ || closing_ || closeRequested_ || restoring_ ||
        (hadSession && (objectEditorScene_!=workspaceSceneId_ || objectEditorEpoch_!=workspaceEpoch_));
    objectEditorComposedPreview_.reset();
    clearObjectGroupCountPreview(repaint);
    clearObjectEditorImageStylePreview(repaint);
    clearObjectEditorRotationPreview(repaint);
    for (auto& binding:objectEditorImageStyleBindings_) binding.reset();
    if (clearGalleryCache) clearObjectEditorGallery();
    else if (objectEditorGallery_) {
        objectEditorGallery_->viewOpen=false;
        if (objectEditorGallery_->attached) {
            detachObjectEditorGallery();
            if (libraryService_) libraryService_->flushGalleryLayouts();
        }
    }
    for (auto& gesture:objectEditorSizeGestures_) gesture.reset();
    for (auto& basis:objectEditorSizeBases_) { basis.sources.clear();basis.states.clear(); }
    objectEditorSession_.clear(); objectEditorScene_.clear(); objectEditorBinding_.clear();
    objectEditorIds_.clear(); objectEditorPendingIds_.clear(); objectEditorSuppressedIds_.clear();
    objectEditorGroupMembers_=false;
    objectEditorInspectedId_.reset();
    objectEditorPending_=objectEditorSuppressed_=objectEditorWaitingForBindings_=false;
    objectEditorCaptureDeferred_=false;
    objectEditorPublishedGeneration_=UINT64_MAX; objectEditorLastModel_=nullptr;
    objectEditorFormPreviewDeferred_=false;
    for (auto& preview:objectEditorPreviews_) preview.clear();
    if (objectEditorWindow_) objectEditorWindow_->close(clearGalleryCache);
    if (hadSession) queueInteractiveSave(true);
}

void Probe::noteObjectEditorBindingResult(bool available) {
    if (available) objectEditorBindingFailure_.reset();
    else objectEditorBindingFailure_=std::pair(workspaceEpoch_,workspaceGeneration_);
}

void Probe::holdObjectEditorForBindings() {
    if (objectEditorSession_.empty() || !objectEditorLastModel_.is_object() ||
        !objectEditorWindow_ || !objectEditorWindow_->isOpen()) return;
    auto& editor=objectEditorLastModel_.at("objectEditor");
    const auto& preparing=pendingEditModeChange_;
    const bool replacing=preparing && preparing->change.holdObjectEditor && !preparing->change.stillCurrent &&
        preparing->scene==workspaceSceneId_ && preparing->epoch==workspaceEpoch_;
    const bool failed=!replacing && objectEditorBindingFailure_==std::pair(workspaceEpoch_,workspaceGeneration_);
    if (failed && editor.value("bindingsUnavailable",false)) return;
    const bool entering=!std::exchange(objectEditorWaitingForBindings_,!failed);
    if (entering) {
        clearObjectEditorAppPicker();
        objectEditorComposedPreview_.reset();
        clearObjectGroupCountPreview();
        clearObjectEditorImageStylePreview();
        clearObjectEditorRotationPreview();
        objectEditorPending_=false;
        objectEditorPendingIds_.clear();
        detachObjectEditorGallery();
    }
    if (failed) {
        objectEditorBinding_.clear();
        objectEditorPublishedGeneration_=UINT64_MAX;
        auto selection=nlohmann::json::array();
        for (const auto id:objectEditorIds_) selection.push_back(stateWireUnsigned(id));
        editor={{"session",objectEditorSession_},{"targetVersion",std::to_string(++objectEditorVersion_)},
            {"selectionIds",std::move(selection)},{"selectionCount",objectEditorIds_.size()},
            {"rows",nlohmann::json::array()},{"transformRows",nlohmann::json::array()},{"acks",nlohmann::json::array()},
            {"title",editor.value("title",std::string{})},{"emptyView","readOnly"},
            {"bindingsUnavailable",true},{"ready",true}};
        objectEditorWindow_->update(objectEditorLastModel_);
        return;
    }
    if (entering) {
        editor["ready"]=false;
        editor["waitingForBindings"]=true;
        editor.erase("bindingsUnavailable");
        editor.erase("pendingSelection");
    }
    auto acks=objectEditorAcks();
    if (entering || editor.value("acks",nlohmann::json())!=acks) {
        // Settle replies on the old editor scope before a new binding token retires it.
        editor["acks"]=std::move(acks);
        objectEditorWindow_->update(objectEditorLastModel_);
    }
}

nlohmann::json Probe::objectEditorAcks() const {
    auto acks=nlohmann::json::array();
    for (const auto& [key,stream]:interactiveStreams_) if (std::get<1>(key)=="@object-editor" &&
        stream.ack.value("session",std::string{})==objectEditorSession_ && stream.ack.contains("status"))
        acks.push_back(stream.ack);
    return acks;
}

bool Probe::objectEditorRotationPreviewCurrent() const {
    return objectEditorRotationPreview_ && editMode_ && !closing_ && !closeRequested_ && !restoring_ &&
        !loading_ && !uiFrozen_ && !objectEditorPending_ && !objectEditorWaitingForBindings_ && objectEditorVisible() &&
        !librarySceneBusy() && !sceneHistory_.hasPreview() && !input_.dragActive() && !input_.clickActive() &&
        !input_.contextMenuOpen() && !selectionManager_.marqueeActive() &&
        userEditBindings_ && objectEditorBinding_==userEditBindings_->token &&
        objectEditorRotationPreview_->epoch==workspaceEpoch_ &&
        objectEditorRotationPreview_->generation==sceneHistory_.acceptedGeneration() &&
        objectEditorRotationPreview_->generation==workspaceGeneration_ &&
        objectEditorRotationPreview_->version==objectEditorVersion_;
}
bool Probe::clearObjectEditorRotationPreview(bool repaint) noexcept {
    if (!objectEditorRotationPreview_) return false;
    objectEditorRotationPreview_.reset();
    sceneCache_.clearPreviewRotations();
    if (repaint && stateReady_ && !closing_ && !closeRequested_ && !restoring_)
        try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
    return true;
}
HRESULT Probe::presentObjectEditorRotationPreview(std::string owner,std::span<const SavedObject> objects) {
    if (objects.empty()) {
        if (objectEditorRotationPreview_ && objectEditorRotationPreview_->owner==owner)
            clearObjectEditorRotationPreview();
        return S_OK;
    }
    auto angles=std::make_shared<SceneLayoutSystem::PreviewRotations>();
    for (const auto& object:objects) angles->emplace(object.id,object.transform.rotation);
    objectEditorRotationPreview_=ObjectEditorRotationPreview{
        workspaceEpoch_,sceneHistory_.acceptedGeneration(),objectEditorVersion_,std::move(owner),std::move(angles)};
    try {
        if (objectEditorRotationPreviewCurrent() && synchronizeScene(SceneSync::EditorPreview)) return S_OK;
    } catch (...) {}
    clearObjectEditorRotationPreview();
    return E_FAIL;
}

HRESULT Probe::applySlotItemSizeLinkEdit(ObjectId displayedSlot,ObjectId expectedItem,bool enabled,
    const nlohmann::json& command) {
    if (command.empty() && (!editModeChangeReady() || selectionManager_.ids()!=std::set<ObjectId>{displayedSlot} ||
        !editExposed(displayedSlot))) return E_ACCESSDENIED;
    const auto snapshot=sceneHistory_.acceptedSnapshot();
    if (!snapshot || !userEditBindings_ ||
        objectEditorSlotItemSizeLinkTarget(*userEditBindings_,*snapshot,sceneManager_.graph(),displayedSlot)!=expectedItem)
        return E_ACCESSDENIED;
    const auto slotId=objectEditorContentSlot(*snapshot,displayedSlot);
    const auto& graph=sceneManager_.graph();
    const auto* link=activeSlotItemSizeLink(*snapshot,graph,slotId);
    if (enabled==(link && link->sizeEnabled)) return S_FALSE;
    if (enabled && !canEnableSlotItemSizeLink(*snapshot,graph,slotId)) return E_ACCESSDENIED;
    UserEditPatch patch;
    patch.objects.push_back(planSlotItemSizeLink(*snapshot,graph,slotId,enabled));
    patch.value=enabled;
    const auto code=applyInteractiveUserEdit(std::move(patch),command);
    if (code==S_OK) try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
    return code;
}

bool Probe::objectEditorInputCurrent(const nlohmann::json& command) const {
    if (objectEditorWaitingForBindings_ || !stateReady_ || !stateWritable_ || loading_ || restoring_ || closing_ || closeRequested_ || libraryClosing_ || sceneHistory_.editBarrier() ||
        librarySceneBusy() || !editMode_ || !userEditBindings_ ||
        userEditBindings_->sceneId!=workspaceSceneId_ || !objectEditorWindow_ || !objectEditorWindow_->isOpen() ||
        objectEditorSession_.empty() || objectEditorIds_.empty() || !sceneHistory_.acceptedSnapshot() ||
        (objectEditorInspectedId_ && objectEditorIds_.contains(*objectEditorInspectedId_)) ||
        command.value("session",std::string{})!=objectEditorSession_ ||
        command.value("targetVersion",std::string{})!=std::to_string(objectEditorVersion_) ||
        command.value("sceneId",std::string{})!=workspaceSceneId_ ||
        command.value("bindingToken",std::string{})!=userEditBindings_->token ||
        !command.contains("targetEpoch") || stateUnsigned(command.at("targetEpoch"))!=workspaceEpoch_) return false;
    const auto target=command.value("target",std::string{});
    if (command.contains("target") && target.empty()) return false;
    (void)objectEditorTargetIndex(target);
    const auto& snapshot=*sceneHistory_.acceptedSnapshot();
    const auto editor=objectEditorLastModel_.find("objectEditor");
    if (editor==objectEditorLastModel_.end()) return false;
    const bool closeMembers=objectEditorGroupMembers_ && target.empty() &&
        command.value("action",std::string{})=="objectEditor.closeGroupMembers";
    if (!closeMembers && editor->value("emptyView",std::string{})=="readOnly") return false;
    if (objectEditorIds_.size()>1 || objectEditorGroupMembers_) {
        const auto selection=command.find("selectionIds");
        if (selection==command.end() || *selection!=editor->at("selectionIds")) return false;
        if (closeMembers) return true;
        const auto actual=resolveObjectEditorSelection(*userEditBindings_,snapshot,objectEditorIds_,objectEditorGroupMembers_);
        if (!actual.valid || !editor->contains("editorDisplayTargets") ||
            !std::ranges::equal(editor->at("editorDisplayTargets"),actual.displayIds,[](const auto& wire,ObjectId id) {
                return stateUnsigned(wire)==id;
            }) || objectEditorSlotIdentity(actual)!=editor->at("editorSlotIdentity")) return false;
        if (target=="slot") return actual.scopedSlots && !actual.slotIds.empty();
        if (target=="item") return actual.scopedSlots && actual.itemsEditable && !actual.itemIds.empty();
        return true;
    }
    if (!target.empty()) {
        if (!editor->value("slotEditor",false)) return false;
        const auto editorSlot=objectEditorDefaultsTarget(*userEditBindings_,snapshot,*objectEditorIds_.begin());
        if (!objectEditorUsesSlot(*userEditBindings_,snapshot,editorSlot)) return false;
        const auto slot=objectEditorContentSlot(snapshot,editorSlot);
        if (stateUnsigned(editor->at("contentSlotId"))!=slot) return false;
        if (target=="slot") {
            const auto selection=command.find("selectionIds");
            if (selection==command.end() || !selection->is_array() || selection->size()!=1 ||
                stateUnsigned(selection->front())!=*objectEditorIds_.begin()) return false;
        } else {
            const auto live=objectEditorSlotItem(snapshot,slot);
            const auto& published=editor->at("itemId");
            if (live ? published.is_null() || *live!=stateUnsigned(published) : !published.is_null()) return false;
        }
    }
    return std::all_of(objectEditorIds_.begin(),objectEditorIds_.end(),[&](ObjectId id){
        const auto* object=snapshot.object(id);
        return object && editExposed(id) && !objectEditorScopedChild(*userEditBindings_,snapshot,*object);
    });
}

std::shared_ptr<const asset_gallery::Defaults> Probe::objectEditorGalleryDefaults(const nlohmann::json& row) const {
    if (!userEditBindings_ || row.value("field",std::string{})!="image.path" || row.value("disabled",false)) return {};
    std::shared_ptr<const asset_gallery::Defaults> defaults;
    bool mixed=false;
    for (const auto& target:row.at("targets")) {
        const auto binding=userEditBindings_->editorBindings.find({target.at("instanceId").get<std::string>(),
            target.at("controlId").get<std::string>()});
        if (binding==userEditBindings_->editorBindings.end() || !binding->second.editable) return {};
        const auto owner=userEditBindings_->editModeOwners.find(binding->second.objectId);
        const auto& instance=owner==userEditBindings_->editModeOwners.end()?binding->first.first:owner->second;
        const auto found=userEditBindings_->verifiedInstances.find(instance);
        if (found==userEditBindings_->verifiedInstances.end()) return {};
        const auto& gallery=found->second->galleryDefaults;
        if (!gallery) return {};
        if (!defaults) defaults=gallery;
        else if (defaults->assetId!=gallery->assetId || defaults->hash!=gallery->hash) mixed=true;
    }
    if (mixed) {
        if (objectEditorRowMatches(row,"image.path","slot")) return {};
        static const auto sharedDefault=std::make_shared<const asset_gallery::Defaults>();
        return sharedDefault;
    }
    return defaults;
}
bool Probe::objectEditorGalleryAvailable(const nlohmann::json& row) const {
    return static_cast<bool>(objectEditorGalleryDefaults(row));
}

bool Probe::objectEditorVisible() const {
    const auto window=objectEditorWindow_?objectEditorWindow_->handle():nullptr;
    return window && IsWindowVisible(window) && !IsIconic(window);
}

bool Probe::objectEditorGalleryCurrent(const nlohmann::json& command,bool requireImagePathField,
    bool finishingDisplayedSelection) const {
    const bool selectionCurrent=objectEditorPending_?finishingDisplayedSelection:selectionManager_.ids()==objectEditorIds_;
    return selectionCurrent && objectEditorGallery_ && objectEditorGallery_->attached &&
        command.value("galleryId",std::string{})==objectEditorGallery_->id &&
        command.value("target",std::string{})==objectEditorGallery_->target &&
        command.contains("selectionIds") && command.at("selectionIds")==objectEditorGallery_->selection &&
        (!requireImagePathField || command.value("field",std::string{})=="image.path") &&
        objectEditorVisible() && objectEditorInputCurrent(command);
}

namespace {
struct GalleryAdjustmentField {
    const char* name;
    double ImageVisualTransform::*value;
};
constexpr GalleryAdjustmentField galleryAdjustmentFields[]{
    {"image.offsetX",&ImageVisualTransform::offsetX},
    {"image.offsetY",&ImageVisualTransform::offsetY},
    {"image.scale",&ImageVisualTransform::scale},
};

bool isGalleryAdjustmentField(std::string_view field) {
    return std::ranges::any_of(galleryAdjustmentFields,[&](const auto& property){return field==property.name;});
}

bool objectEditorCanResetField(const nlohmann::json& row) {
    const std::string_view field=row.at("field").get_ref<const std::string&>();
    return !row.value("disabled",false) && !field.empty() && !field.starts_with('@') &&
        field!=imageNineSliceBorderDensityField && !isGalleryAdjustmentField(field);
}

nlohmann::json galleryAdjustmentValues(const ImageVisualTransform& visual) {
    auto values=nlohmann::json::object();
    for (const auto& field:galleryAdjustmentFields) values[field.name]=visual.*(field.value);
    return values;
}

std::optional<std::string> updateGalleryAdjustment(const SceneSnapshot& snapshot,ImageVisualMap& visuals,
    const std::wstring& imageKey,const std::string& galleryKey,const ImageVisualTransform& visual) {
    const bool retain=!visual.isDefault();
    if (retain) visuals.insert_or_assign(imageKey,visual);
    else visuals.erase(imageKey);
    const auto digest=profile_detail::utf8(imageKey);
    const auto& root=snapshot.metadataRoot();
    if (retain && (galleryKey.empty() || gallery_scene::visualKeyRecorded(root,galleryKey,digest))) return {};
    auto metadata=root;
    if (!gallery_scene::recordVisualKey(metadata,galleryKey,digest,retain)) return {};
    return snapshot.serializeLibraryMetadata(std::move(metadata));
}

bool galleryAdjustmentValueAllowed(const nlohmann::json& row,double value) {
    return std::isfinite(value) && value>=row.value("min",-std::numeric_limits<double>::infinity()) &&
        value<=row.value("max",std::numeric_limits<double>::infinity());
}

bool galleryAdjustmentCanReset(const nlohmann::json& editor,const nlohmann::json& row,
    const GalleryAdjustmentField& field) {
    constexpr ImageVisualTransform defaults{};
    if (!galleryAdjustmentValueAllowed(row,defaults.*(field.value))) return false;
    const auto layout=editor.find(editor.contains("objectGroupPrefab")?"groupTargetLayout":"layout");
    if (layout==editor.end()) return true;
    const auto fields=layout->find("resetFields");
    return fields==layout->end() || std::ranges::any_of(*fields,[&](const auto& name) { return name==field.name; });
}

bool sameObjectEditorLayout(const nlohmann::json& editor,const nlohmann::json* layout) {
    const auto previous=editor.find("layout");
    return layout?previous!=editor.end() && *previous==*layout:previous==editor.end();
}

nlohmann::json objectEditorLayoutPeers(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& ids,ObjectId primary,const nlohmann::json& layout) {
    auto peers=nlohmann::json::array();
    for (const auto id:ids) {
        if (id==primary) continue;
        const auto* peer=plan.editorLayoutFor(snapshot,id);
        if (!peer) return nullptr;
        if (*peer!=layout && std::ranges::find(peers,*peer)==peers.end()) peers.push_back(*peer);
    }
    return peers;
}

const nlohmann::json* galleryAdjustmentRow(const nlohmann::json& editor,std::string_view field,std::string_view target) {
    const auto& rows=editor.at("rows");
    const auto row=std::ranges::find_if(rows,[&](const nlohmann::json& candidate) {
        return objectEditorRowMatches(candidate,field,target) &&
            candidate.value("kind",std::string{})=="number" && !candidate.value("disabled",false);
    });
    return row==rows.end()?nullptr:&*row;
}

bool galleryAdjustmentAllowed(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const nlohmann::json& editor,const nlohmann::json& row,const std::wstring& key) {
    if (!editor.value("groupedCommon",false)) return true;
    const auto targets=objectEditorPreviewTargets(plan,row);
    bool blocked=false;
    snapshot.forEachObject([&](const SavedObject& object) {
        if (!blocked && object.basic.image && !object.basic.image->path.empty() &&
            std::ranges::find(targets,object.id)==targets.end() && imageVisualIdentity(object.basic.image->path)==key)
            blocked=true;
    });
    return !blocked;
}

}

std::optional<Probe::ObjectEditorAdjustmentTarget> Probe::objectEditorAdjustmentTarget(
    const nlohmann::json& command,bool finishingDisplayedSelection) const {
    if (!objectEditorGalleryCurrent(command,false,finishingDisplayedSelection) || !objectEditorGallery_->catalog ||
        objectEditorGallery_->catalog->slotOnly) return {};
    const auto* entry=objectEditorGallery_->catalog->find(command.value("entryId",std::string{}));
    if (!entry) return {};
    auto imageKey=imageVisualIdentity(entry->path.wstring());
    if (!asset_gallery::digest(profile_detail::utf8(imageKey))) return {};
    return ObjectEditorAdjustmentTarget{std::move(imageKey),entry->key};
}

void Probe::detachObjectEditorGallery() {
    if (!objectEditorGallery_) return;
    objectEditorGallery_->attached=false;
    objectEditorGallery_->deleteConfirmation.reset();
    if (interactivePreparation_) interactivePreparation_->cancelGallery();
}

void Probe::clearObjectEditorGallery() {
    if (!objectEditorGallery_ && !inactiveObjectEditorGallery_) return;
    detachObjectEditorGallery();
    objectEditorGallery_.reset();
    inactiveObjectEditorGallery_.reset();
    if (libraryService_) libraryService_->flushGalleryLayouts();
}

nlohmann::json effectiveObjectEditorGalleryFavorites(const SettingsEnvironmentQueue& queue,const nlohmann::json& settings) {
    if (const auto latest=queue.latestValue(objectEditorGalleryFavoritesField)) return *latest;
    if (const auto inFlight=queue.inFlightValue(objectEditorGalleryFavoritesField)) return *inFlight;
    return settings.value(objectEditorGalleryFavoritesField,nlohmann::json::array());
}

void reorderGalleryOrder(std::vector<std::string>& order,const std::string& id,const std::string& anchor,
    const nlohmann::json& command) {
    if (id==anchor) throw E_INVALIDARG;
    if (command.value("swap",false)) {
        const auto source=std::ranges::find(order,id),target=std::ranges::find(order,anchor);
        if (source==order.end() || target==order.end()) throw E_ACCESSDENIED;
        std::iter_swap(source,target);
        return;
    }
    std::erase(order,id);
    const auto target=std::ranges::find(order,anchor);
    if (target==order.end()) throw E_ACCESSDENIED;
    order.insert(command.at("after").get<bool>()?std::next(target):target,id);
}

void Probe::readObjectEditorImageAdjustment(nlohmann::json& reply,const std::wstring& key,std::string_view target) {
    using nlohmann::json;
    const auto& editor=objectEditorLastModel_.at("objectEditor");
    const auto& snapshot=*sceneHistory_.acceptedSnapshot();
    const auto saved=snapshot.imageVisuals().find(key);
    const auto visual=saved==snapshot.imageVisuals().end()?ImageVisualTransform{}:saved->second;
    auto fields=json::array();
    for (const auto& field:galleryAdjustmentFields) {
        const auto* row=galleryAdjustmentRow(editor,field.name,target);
        if (!row || !galleryAdjustmentAllowed(*userEditBindings_,snapshot,editor,*row,key)) continue;
        json control={{"field",field.name},{"canReset",galleryAdjustmentCanReset(editor,*row,field)}};
        for (const auto* name:{"min","max","step"})
            if (row->contains(name)) control[name]=row->at(name);
        fields.push_back(std::move(control));
    }
    if (!fields.empty()) {
        reply["status"]="ok";
        reply["fields"]=std::move(fields);
        reply["values"]=galleryAdjustmentValues(visual);
        const auto& rows=editor.at("rows");
        const auto imageRow=std::ranges::find_if(rows,[&](const json& row) {
            return objectEditorRowMatches(row,"image.path",target);
        });
        if (imageRow!=rows.end()) {
            const auto targets=objectEditorPreviewTargets(*userEditBindings_,*imageRow);
            for (const auto targetId:targets) {
                const auto* object=sceneManager_.find(targetId);
                if (!object || !object->basic.image ||
                    imageVisualIdentity(object->basic.image->path)!=key) continue;
                const auto world=worldTransforms(true);
                if (!world || !world->contains(targetId)) break;
                const auto& objects=sceneManager_.objects();
                const auto& graph=sceneManager_.graph();
                const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
                const auto slots=sceneCache_.slotPresentation(objects,graph);
                const auto owner=activeItemSlot(objects,graph,indices,targetId);
                const auto selectedSlot=editor.contains("slotId")?stateUnsigned(editor.at("slotId")):ObjectId{};
                auto display=world->at(targetId);
                auto surfaceScale=owner?slots->itemScale(*owner):1.0;
                if (owner && selectedSlot && slots->sourceSlot(selectedSlot)==owner &&
                    world->contains(selectedSlot) && world->contains(*owner)) {
                    surfaceScale=slots->itemScale(selectedSlot);
                    display=linkedItemSurfaceDisplay(world->at(selectedSlot),world->at(*owner),display,surfaceScale);
                } else display.scale*=surfaceScale;
                const auto frame=imageVisualFrame(*object,display,screen_.forMonitor(display.monitorId),surfaceScale,{},
                    objectImageFit(*object));
                if (frame && frame->offsetScale>0) reply["previewFrame"]={
                    {"width",frame->size.x/frame->offsetScale},{"height",frame->size.y/frame->offsetScale},
                    {"rotation",std::remainder(frame->rotation,360.0)}};
                break;
            }
        }
    }
}

bool Probe::objectEditorGalleryCommand(const nlohmann::json& command,std::string_view action) {
    using nlohmann::json;
    const bool opening=action=="objectEditor.galleryOpen";
    const bool mutation=gallery_profile::isMutation(action);
    const bool adjustment=action=="objectEditor.galleryOffsetGet";
    const bool upload=action=="objectEditor.galleryUpload";
    if (!opening && !mutation && !adjustment && !upload && action!="objectEditor.galleryThumbnail" &&
        action!="objectEditor.galleryClose") return false;
    const auto id=command.value("galleryId",std::string{});
    const auto editorTarget=command.value("target",std::string{});
    if (id.empty() || id.size()>128) return true;
    if (action=="objectEditor.galleryClose") {
        if (objectEditorGallery_ && command.value("session",std::string{})==objectEditorSession_ &&
            id==objectEditorGallery_->id && editorTarget==objectEditorGallery_->target) {
            objectEditorGallery_->viewOpen=false;
            if (objectEditorGallery_->catalog) {
                // End this attachment. A later open must revalidate the retained catalog and its target.
                detachObjectEditorGallery();
                if (libraryService_) libraryService_->flushGalleryLayouts();
            } else { detachObjectEditorGallery(); objectEditorGallery_.reset(); }
            if (imageScalePreview_.pending()) synchronizeScene(SceneSync::Full,ImageVisualRefresh{});
            if (objectEditorFormPreviewDeferred_ && objectEditorVisible()) refreshObjectEditor(true);
        }
        return true;
    }
    const auto request=command.value("requestId",std::string{});
    if (upload) {
        if (request.empty() || request.size()>128) return true;
        json receipt={{"kind","objectEditorGalleryUpload"},{"galleryId",id},{"requestId",request},{"status","unavailable"}};
        try {
            if (!objectEditorGalleryCurrent(command) || !objectEditorGallery_->viewOpen ||
                !objectEditorGallery_->catalog || objectEditorGallery_->catalog->slotOnly) throw E_ACCESSDENIED;
            if (ensureInteractivePreparation().receiveGalleryUpload(command)) return true;
            receipt["status"]="ok";
        } catch (HRESULT code) {
            if (code==HRESULT_FROM_WIN32(ERROR_INVALID_NAME)) receipt["reason"]="invalid-name";
            else if (code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)) receipt["reason"]="unsupported-format";
            else if (code==HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)) receipt["reason"]="too-large";
            else if (code==HRESULT_FROM_WIN32(ERROR_HANDLE_EOF)) receipt["reason"]="unreadable";
            else receipt["reason"]="transfer-failed";
            receipt["hresult"]=static_cast<std::int32_t>(code);
        } catch (...) {}
        if (objectEditorWindow_) objectEditorWindow_->postEvent(std::move(receipt));
        return true;
    }
    const auto entries=command.find("entryIds");
    const bool multiple=gallery_profile::acceptsMultipleEntries(action) && entries!=command.end();
    const bool needsEntry=!multiple && (adjustment || (!opening && gallery_profile::entryMutation(action)));
    const auto entry=needsEntry?command.value("entryId",std::string{}):std::string{};
    if (request.empty() || request.size()>128 || (needsEntry && (entry.empty() || entry.size()>10))) return true;
    json reply={{"kind",adjustment?"objectEditorGalleryOffset":
            opening?"objectEditorGalleryCatalog":mutation?"objectEditorGalleryMutation":"objectEditorGalleryThumbnail"},
        {"requestId",request},{"status","unavailable"}};
    reply["galleryId"]=id;
    if (needsEntry) reply["entryId"]=entry;
    try {
        if (adjustment) {
            if (const auto target=objectEditorAdjustmentTarget(command))
                readObjectEditorImageAdjustment(reply,target->imageKey,editorTarget);
        } else if (opening) {
            if (objectEditorPending_ || selectionManager_.ids()!=objectEditorIds_ || !objectEditorVisible() ||
                command.value("field",std::string{})!="image.path" || !objectEditorInputCurrent(command)) throw E_ACCESSDENIED;
            const auto& selected=command.at("selectionIds");
            if (!selected.is_array() || !std::ranges::equal(selected,objectEditorIds_,[](const json& wire,ObjectId object) {
                return stateUnsigned(wire)==object;
            })) throw E_ACCESSDENIED;
            const auto requestedCatalog=command.value("catalogKey",std::string{});
            if (requestedCatalog.size()>128) throw E_INVALIDARG;
            const auto& rows=objectEditorLastModel_.at("objectEditor").at("rows");
            std::shared_ptr<const asset_gallery::Defaults> defaults;
            const auto row=std::ranges::find_if(rows,[&](const json& value){
                if (!objectEditorRowMatches(value,"image.path",editorTarget)) return false;
                defaults=objectEditorGalleryDefaults(value);
                return static_cast<bool>(defaults);
            });
            if (row==rows.end()) throw E_ACCESSDENIED;
            UserEditPreparationSystem::GalleryCurrentEntry currentEntry;
            if (!row->value("mixed",false)) {
                const auto targets=objectEditorPreviewTargets(*userEditBindings_,*row);
                const auto snapshot=sceneHistory_.acceptedSnapshot();
                const auto* object=targets.empty()?nullptr:snapshot->object(targets.front());
                if (object && object->basic.image && !object->basic.image->path.empty()) {
                    currentEntry=[snapshot,plan=userEditBindings_,objectId=object->id,imagePath=object->basic.image->path](
                        const object_editor_gallery::Catalog& catalog,const std::filesystem::path&,
                        std::stop_token stop)->std::optional<std::string> {
                        object_editor_gallery::checkStop(stop);
                        return objectEditorGalleryEntry(catalog,*snapshot,*plan,objectId,imagePath);
                    };
                }
            }
            const bool slotOnly=objectEditorUsesSlotImageGallery(*row,*defaults);
            const auto profile=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
            detachObjectEditorGallery();
            if (objectEditorGallery_) objectEditorGallery_->viewOpen=false;
            if ((!objectEditorGallery_ || !objectEditorGallery_->catalog || objectEditorGallery_->catalog->slotOnly!=slotOnly) &&
                inactiveObjectEditorGallery_ && inactiveObjectEditorGallery_->catalog &&
                inactiveObjectEditorGallery_->catalog->slotOnly==slotOnly) {
                objectEditorGallery_.swap(inactiveObjectEditorGallery_);
                if (inactiveObjectEditorGallery_ && !inactiveObjectEditorGallery_->catalog)
                    inactiveObjectEditorGallery_.reset();
            }
            if (objectEditorGallery_ && objectEditorGallery_->catalog &&
                objectEditorGallery_->catalog->reusableFor(*defaults,slotOnly,profile)) {
                auto& gallery=*objectEditorGallery_;
                auto& catalog=*gallery.catalog;
                // General folders describe the profile, while supplier precedence
                // for the selected image still belongs to the newly admitted row.
                gallery.defaults=defaults;
                catalog.defaults=defaults;
                const bool alreadyDisplayed=requestedCatalog==gallery.catalogKey;
                reply["catalogKey"]=gallery.catalogKey;
                if (alreadyDisplayed) reply["catalogReused"]=true;
                else reply["folders"]=catalog.projection();
                std::string selectedEntry;
                if (currentEntry) try { selectedEntry=currentEntry(catalog,profile,{}).value_or(std::string{}); }
                catch (...) { /* A missing source link does not invalidate the catalog. */ }
                reply["currentEntryId"]=std::move(selectedEntry);
                gallery.id=id; gallery.target=editorTarget; gallery.selection=selected;
                gallery.attached=true;gallery.viewOpen=true;
                reply["status"]="ok";
            } else {
                if (objectEditorGallery_ && objectEditorGallery_->catalog && objectEditorGallery_->catalog->slotOnly!=slotOnly)
                    inactiveObjectEditorGallery_=std::move(objectEditorGallery_);
                objectEditorGallery_.emplace(ObjectEditorGallery{id,editorTarget,newStateIdentity(),defaults,selected,{}});
                if (ensureInteractivePreparation().submitGallery(command,std::move(defaults),{},std::move(currentEntry),
                    slotOnly?json{}:effectiveObjectEditorGalleryFavorites(environmentQueue_,appSettings_),slotOnly)) return true;
            }
        } else if (objectEditorGalleryCurrent(command) && objectEditorGallery_->catalog) {
            const auto& catalog=*objectEditorGallery_->catalog;
            const auto* item=needsEntry?catalog.find(entry):nullptr;
            if (needsEntry && !item) throw E_ACCESSDENIED;
            if (catalog.slotOnly && mutation) throw E_ACCESSDENIED;
            if (!mutation) {
                if (ensureInteractivePreparation().submitGallery(command,catalog.defaults,*item)) return true;
                reply["status"]="busy";
            } else {
                if (!libraryService_ || libraryBusy_ || !stateWritable_) throw HRESULT_FROM_WIN32(ERROR_BUSY);
                const bool deletion=action=="objectEditor.galleryDelete";
                std::vector<const object_editor_gallery::Entry*> selected;
                gallery_scene::ImageKeys keys;
                if (multiple) {
                    const auto limit=deletion?gallery_profile::limit:2*gallery_profile::limit;
                    if (command.contains("entryId") || !entries->is_array() || entries->empty() || entries->size()>limit)
                        throw E_INVALIDARG;
                    for (const auto& wireId:*entries) {
                        const auto* next=catalog.find(wireId.get_ref<const std::string&>());
                        if (!next || !keys.insert(next->key).second) throw E_ACCESSDENIED;
                        selected.push_back(next);
                    }
                } else if (deletion) {
                    selected.push_back(item);
                    keys.insert(item->key);
                }
                ProbeState snapshot;
                if (deletion) {
                    if (!std::ranges::all_of(selected,[](const auto* image) { return image->imported(); })) throw E_ACCESSDENIED;
                    snapshot=workspaceSnapshot();
                    auto users=gallery_scene::imageUsers(snapshot,gallery_profile::currentOwner,keys);
                    auto& confirmation=objectEditorGallery_->deleteConfirmation;
                    if (!confirmation || confirmation->keys!=keys ||
                        confirmation->sceneId!=snapshot.sceneId || confirmation->users!=users ||
                        command.value("confirmationToken",std::string{})!=confirmation->token) {
                        std::size_t affectedCount{};
                        for (const auto& [_,objects]:users) affectedCount+=objects.size();
                        confirmation.emplace(ObjectEditorGallery::DeleteConfirmation{
                            newStateIdentity(),snapshot.sceneId,keys,std::move(users)});
                        reply["status"]="confirmation-required";
                        reply["affectedCount"]=affectedCount;
                        reply["confirmationToken"]=confirmation->token;
                        objectEditorWindow_->postEvent(std::move(reply));
                        return true;
                    }
                    confirmation.reset();
                }
                json work={{"action",action},{"requestId",request},{"galleryId",id},{"assetId",gallery_profile::currentOwner}};
                if (gallery_profile::isLayoutMutation(action)) work["historySession"]=objectEditorSession_;
                if (item) work["key"]=item->key;
                if (action=="objectEditor.galleryMove") {
                    const auto destination=command.at("folderId").get<std::string>();
                    if (!catalog.canMoveTo(destination)) throw E_ACCESSDENIED;
                    work["folderId"]=destination;
                    if (multiple) {
                        auto placements=json::array();
                        auto order=catalog.orderedImageKeys(destination);
                        for (const auto* image:selected) {
                            if (catalog.folderFor(*image)==destination) continue;
                            placements.push_back({{"key",image->key},{"defaultFolder",image->defaultFolder}});
                            order.push_back(image->key);
                        }
                        if (placements.empty()) {
                            reply["folders"]=catalog.projection();reply["status"]="ok";
                            reply["catalogKey"]=objectEditorGallery_->catalogKey;
                            objectEditorWindow_->postEvent(std::move(reply));
                            return true;
                        }
                        work["placements"]=std::move(placements);
                        work["order"]=std::move(order);
                    } else if (command.value("append",false)) {
                        auto order=catalog.orderedImageKeys(destination);
                        std::erase(order,item->key);
                        order.push_back(item->key);
                        work["order"]=std::move(order);
                    }
                    if (item) work["defaultFolder"]=item->defaultFolder;
                } else if (action=="objectEditor.galleryFavorite") {
                    work["favorite"]=command.at("favorite").get<bool>();
                } else if (action=="objectEditor.galleryCreateFolder") {
                    work["name"]=command.at("name").get<std::string>();
                    work["order"]=catalog.orderedMovableFolderIds();
                } else if (action=="objectEditor.galleryRenameFolder") {
                    const auto folderId=command.at("folderId").get<std::string>();
                    if (!catalog.canRename(folderId)) throw E_ACCESSDENIED;
                    work["folderId"]=folderId;work["name"]=command.at("name").get<std::string>();
                } else if (action=="objectEditor.galleryDeleteFolder") {
                    const auto folderId=command.at("folderId").get<std::string>();
                    if (!catalog.canRename(folderId)) throw E_ACCESSDENIED;
                    work["folderId"]=folderId;
                } else if (action=="objectEditor.galleryReorderFolder") {
                    const auto source=command.at("folderId").get<std::string>();
                    const auto target=command.at("targetFolderId").get<std::string>();
                    if (gallery_profile::fixedFolderId(source) || gallery_profile::fixedFolderId(target) ||
                        !catalog.hasFolder(source) || !catalog.hasFolder(target)) throw E_ACCESSDENIED;
                    auto order=catalog.orderedMovableFolderIds();
                    reorderGalleryOrder(order,source,target,command);
                    work["order"]=std::move(order);
                } else if (action=="objectEditor.galleryReorderImage") {
                    const auto source=command.at("sourceFolderId").get<std::string>();
                    const auto destination=command.at("folderId").get<std::string>();
                    const auto* target=catalog.find(command.at("targetEntryId").get_ref<const std::string&>());
                    if (!target || target==item || (source=="favorites")!=(destination=="favorites")) throw E_ACCESSDENIED;
                    if (source=="favorites") {
                        if (!catalog.isFavorite(item->key) || !catalog.isFavorite(target->key)) throw E_ACCESSDENIED;
                    } else if (!catalog.canMoveTo(destination) || catalog.folderFor(*item)!=source ||
                        catalog.folderFor(*target)!=destination) throw E_ACCESSDENIED;
                    auto order=catalog.orderedImageKeys(destination);
                    if (source!=destination && command.value("swap",false)) {
                        if (!catalog.canMoveTo(source)) throw E_ACCESSDENIED;
                        auto sourceOrder=catalog.orderedImageKeys(source);
                        const auto from=std::ranges::find(sourceOrder,item->key),to=std::ranges::find(order,target->key);
                        if (from==sourceOrder.end() || to==order.end()) throw E_ACCESSDENIED;
                        std::swap(*from,*to);
                        work["exchange"]={{"key",target->key},{"folderId",source},{"defaultFolder",target->defaultFolder},
                            {"order",std::move(sourceOrder)}};
                    } else reorderGalleryOrder(order,item->key,target->key,command);
                    work["folderId"]=destination;work["defaultFolder"]=item->defaultFolder;
                    work["order"]=std::move(order);
                } else if (deletion) {
                    if (multiple) work["keys"]=std::move(keys);
                    work["sceneId"]=snapshot.sceneId;work["expectedGeneration"]=snapshot.generation;
                    if (!deferForInteractiveSave(work)) submitObjectEditorGalleryDeletion(std::move(work));
                    return true;
                }
                if (!libraryService_->submit(std::move(work))) throw HRESULT_FROM_WIN32(ERROR_BUSY);
                libraryBusy_=true;libraryBusyWritesScene_=false;libraryBusyAction_=action;libraryBusyRequest_=request;
                return true;
            }
        }
    } catch (...) {}
    if (opening && reply["status"]!="ok" && objectEditorGallery_ && objectEditorGallery_->id==id &&
        !objectEditorGallery_->catalog) detachObjectEditorGallery();
    if (objectEditorWindow_) objectEditorWindow_->postEvent(std::move(reply));
    return true;
}

void Probe::submitObjectEditorGalleryDeletion(nlohmann::json command) {
    const auto request=command.at("requestId").get<std::string>();
    if (!libraryService_ || libraryBusy_ || !stateWritable_) throw HRESULT_FROM_WIN32(ERROR_BUSY);
    if (command.at("sceneId")!=workspaceSceneId_ || stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_)
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
    for (const auto& object:sceneManager_.objects())
        if (object.basic.image && !object.basic.image->path.empty() && object.image())
            images.try_emplace(object.basic.image->path,object.image());
    if (!libraryService_->submit(std::move(command),workspaceSnapshot(),{},std::move(images))) throw HRESULT_FROM_WIN32(ERROR_BUSY);
    libraryBusy_=true;libraryBusyWritesScene_=true;libraryBusyAction_="objectEditor.galleryDelete";libraryBusyRequest_=request;
}

void Probe::finishObjectEditorGalleryMutation(LibraryWorkResult& result) {
    if (result.command.value("assetId",std::string{})!=gallery_profile::currentOwner) return;
    const auto action=result.command.value("action",std::string{});
    const bool accepted=SUCCEEDED(result.result.code) && (result.durable || result.phase=="applied");
    if (accepted && result.galleryLayoutBefore && result.galleryLayoutAfter && editMode_ &&
        result.command.value("historySession",std::string{})==objectEditorSession_) {
        sceneHistory_.recordGalleryLayout({result.galleryLayoutBefore,result.galleryLayoutAfter});
        refreshObjectEditor(true);
    } else if (accepted && action=="objectEditor.galleryDelete") {
        sceneHistory_.discardGalleryLayoutHistory();
        refreshObjectEditor(true);
    }
    const auto id=result.command.value("galleryId",std::string{});
    auto* gallery=objectEditorGallery_ && objectEditorGallery_->catalog && !objectEditorGallery_->catalog->slotOnly?
        &*objectEditorGallery_:inactiveObjectEditorGallery_ && inactiveObjectEditorGallery_->catalog &&
            !inactiveObjectEditorGallery_->catalog->slotOnly?&*inactiveObjectEditorGallery_:nullptr;
    if (!gallery || !objectEditorWindow_) return;
    auto& catalog=*gallery->catalog;
    const bool sameView=id==gallery->id;
    nlohmann::json reply={{"kind","objectEditorGalleryMutation"},{"galleryId",id},
        {"requestId",result.requestId},{"status","unavailable"}};
    if (accepted && result.galleryState.is_object()) {
        const bool deleted=action=="objectEditor.galleryDelete";
        if (deleted) gallery->deleteConfirmation.reset();
        const auto removed=deleted?gallery_profile::deleteKeys(result.command):gallery_scene::ImageKeys{};
        const bool changed=!removed.empty() || std::ranges::any_of(gallery_profile::layoutFields,[&](const auto* field) {
            return catalog.personal.at(field)!=result.galleryState.at(field);
        });
        if (gallery_profile::isLayoutMutation(action)) gallery_profile::mergeLayout(catalog.personal,result.galleryState);
        else catalog.applyPersonal(std::move(result.galleryState),removed);
        if (changed) gallery->catalogKey=newStateIdentity();
        reply["folders"]=catalog.projection();reply["status"]="ok";
        reply["catalogKey"]=gallery->catalogKey;
        if (!sameView) {
            reply["kind"]="objectEditorGalleryLayoutChanged";
            reply["galleryId"]=gallery->id;
        }
    } else if (!result.result.message.empty()) reply["message"]=libraryUtf8(result.result.message);
    if (gallery->attached && (sameView || reply["status"]=="ok")) objectEditorWindow_->postEvent(std::move(reply));
}

void Probe::finishObjectEditorGallery(UserEditPreparationSystem::Result& result) {
    const auto& command=result.command;
    if (!objectEditorGalleryCurrent(command)) return;
    const bool opening=command.at("action")=="objectEditor.galleryOpen";
    nlohmann::json reply={{"kind",opening?"objectEditorGalleryCatalog":"objectEditorGalleryThumbnail"},
        {"galleryId",objectEditorGallery_->id},{"requestId",command.at("requestId")},{"status","unavailable"}};
    if (opening && SUCCEEDED(result.code) && result.galleryCatalog) {
        try {
            if (libraryService_ && !result.galleryCatalog->slotOnly) {
                const auto layout=libraryService_->galleryLayout(gallery_profile::currentOwner);
                if (layout) gallery_profile::mergeLayout(result.galleryCatalog->personal,*layout);
            }
            reply["folders"]=result.galleryCatalog->projection();
            reply["catalogKey"]=objectEditorGallery_->catalogKey;
            reply["currentEntryId"]=result.galleryCurrentEntry.value_or(std::string{});
            objectEditorGallery_->catalog=std::move(result.galleryCatalog);
            reply["status"]="ok";
        } catch (...) {}
    } else if (!opening) {
        reply["entryId"]=command.at("entryId");
        if (SUCCEEDED(result.code) && !result.galleryThumbnail.source.empty()) {
            reply["source"]=std::move(result.galleryThumbnail.source);
            reply["sourceWidth"]=result.galleryThumbnail.sourceWidth;
            reply["sourceHeight"]=result.galleryThumbnail.sourceHeight;
            reply["status"]="ok";
        } else if (result.code==HRESULT_FROM_WIN32(ERROR_RETRY)) reply["status"]="paused";
    }
    if (opening && reply["status"]!="ok") detachObjectEditorGallery();
    objectEditorWindow_->postEvent(std::move(reply));
}

HRESULT Probe::createObjectEditorItem(const nlohmann::json& command,const nlohmann::json& model,
    std::function<void(HRESULT)> completion) {
    try {
        if (!objectEditorInputCurrent(command) || objectEditorIds_.size()!=1 || objectEditorPending_ ||
            selectionManager_.ids()!=objectEditorIds_ || !editModeChangeReady() || sceneHistory_.hasPreview())
            return E_ACCESSDENIED;
        if (!model.value("slotEmpty",false) || !model.contains("contentSlotId")) return E_ACCESSDENIED;
        const auto sourceSlot=stateUnsigned(model.at("contentSlotId"));
        const auto language=appSettings_.value("language",std::string{"system"});
        const bool english=language=="en-US" || (language=="system" && PRIMARYLANGID(GetUserDefaultUILanguage())!=LANG_KOREAN);
        const auto before=workspaceSnapshot();
        const auto scope=editModeSceneScope();
        const auto insertion=asset_edit::prepareVerifiedSlotItem(before,scope,*userEditBindings_,sourceSlot,english);
        if (!insertion) return E_ACCESSDENIED;
        auto change=edit_mode::insertObjects(before,scope,std::span(&insertion->node,1),insertion->placement,{},
            SceneCandidateEncoding::DeferToCommit);
        if (change.candidate) {
            if (const auto group=objectEditorPublicGroup(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),
                *objectEditorIds_.begin());group && group->group->templateId==sourceSlot) {
                auto defaults=resetPublicObjectGroup(*change.candidate,*objectEditorIds_.begin());
                reconcilePublicObjectGroupStructure(before,*change.candidate,*objectEditorIds_.begin(),defaults);
                defaults.includeAffected(change.affected);
                change.affected.insert(*objectEditorIds_.begin());
                edit_mode::scene_detail::prepareWithMembers(*change.candidate,SceneCandidateEncoding::DeferToCommit);
            }
            change.selection=objectEditorIds_;
            change.selected=*objectEditorIds_.begin();
            change.candidate->selectedId=*change.selected;
            change.holdObjectEditor=true;
            change.stillCurrent=[this,command,selection=objectEditorIds_] {
                return objectEditorIds_==selection && selectionManager_.ids()==selection && objectEditorInputCurrent(command);
            };
            change.completion=std::move(completion);
        }
        return prepareEditModeChange(std::move(change));
    } catch (HRESULT code) {return code;}
      catch (...) {return E_INVALIDARG;}
}

namespace {
struct ObjectEditorTransformField {
    const char* field;
    ProjectProperty property;
};
constexpr ObjectEditorTransformField objectEditorTransformFields[]{
    {"object.x",ProjectProperty::X},
    {"object.y",ProjectProperty::Y},
    {"object.rotation",ProjectProperty::Rotation},
    {"object.width",ProjectProperty::Width},
    {"object.height",ProjectProperty::Height},
    {"object.scale",ProjectProperty::Scale},
};

bool objectEditorIncludesPublicGroup(const SceneSnapshot& snapshot,const std::set<ObjectId>& ids) {
    return std::ranges::any_of(ids,[&](ObjectId id) {
        const auto* object=snapshot.object(id);
        return object && object->custom.objectGroup && object->custom.objectGroup->publicPrefab;
    });
}

constexpr std::string_view commonGroupGridFields[]{"objectGroup.countX","objectGroup.countY",
    "objectGroup.spaceX","objectGroup.spaceY"};

nlohmann::json commonObjectEditorGroupTypes(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& ids,bool english=false) {
    using nlohmann::json;
    json result={{"prefabId",nullptr},{"options",json::array()}};
    if (ids.empty()) return result;
    const auto first=objectEditorPublicGroup(plan,snapshot,*ids.begin());
    if (!first) return result;
    const auto& selected=first->group->publicPrefab->prefabId;
    if (std::ranges::all_of(ids,[&](ObjectId id) {
        const auto group=objectEditorPublicGroup(plan,snapshot,id);
        return group && group->group->publicPrefab->prefabId==selected;
    })) result["prefabId"]=selected;
    for (const auto& type:first->recipe->objectGroup->prefabs) {
        const auto* recipe=editModeGroupMemberRecipe(*first->policy,*first->recipe->objectGroup,type);
        if (!recipe || !std::ranges::all_of(ids,[&](ObjectId id) {
            const auto group=objectEditorPublicGroup(plan,snapshot,id);
            return group && group->policy->assetId==first->policy->assetId && group->policy->revision==first->policy->revision &&
                !objectEditorFieldHidden(plan,snapshot,id,"objectGroup.prefabType",{}) &&
                editModeGroupMemberRecipe(*group->policy,*group->recipe->objectGroup,type);
        })) continue;
        result["options"].push_back({{"id",type},{"label",libraryUtf8(recipe->name.text(english))}});
    }
    return result;
}

void appendCommonObjectEditorGroupRows(nlohmann::json& rows,const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,const std::set<ObjectId>& ids) {
    for (const auto field:commonGroupGridFields) {
        if (std::ranges::any_of(ids,[&](ObjectId id) { return objectEditorFieldHidden(plan,snapshot,id,field,{}); })) continue;
        const bool count=field=="objectGroup.countX" || field=="objectGroup.countY";
        const auto valueFor=[&](ObjectId id) -> double {
            const auto& group=*snapshot.object(id)->custom.objectGroup;
            if (field=="objectGroup.countX") return group.countX;
            if (field=="objectGroup.countY") return group.countY;
            return field=="objectGroup.spaceX"?group.spaceX:group.spaceY;
        };
        const auto first=valueFor(*ids.begin());
        const bool mixed=std::ranges::any_of(ids,[&](ObjectId id) { return valueFor(id)!=first; });
        nlohmann::json row={{"field",field},{"group","objectGroup"},{"kind","number"},
            {"value",mixed?nlohmann::json(nullptr):nlohmann::json(first)},{"mixed",mixed},
            {"targets",nlohmann::json::array()},{"disabled",false},{"step",1},{"integer",true}};
        if (count) {row["min"]=1;row["max"]=stateLimits::objects;}
        rows.push_back(std::move(row));
    }
}

bool objectEditorUsesLocalItemTransform(const SceneSnapshot& snapshot,const ObjectGraph& graph,
    const std::set<ObjectId>& ids,std::string_view target) {
    if ((!target.empty() && target!="item") || ids.size()!=1) return target=="item";
    const auto id=*ids.begin();
    const auto* item=snapshot.object(id);
    const auto parent=graph.parent(id);
    const auto* link=parent?activeSlotItemSizeLink(snapshot,graph,*parent):nullptr;
    if (link && link->sizeEnabled && link->itemId==id && !objectGroupOwnsChild(graph,*parent,[&](ObjectId objectId) {
        return snapshot.object(objectId);
    })) return false;
    return target=="item" || (item && selectsDirectSlotItem(*item) && parent && objectEditorSlotItem(snapshot,*parent)==id);
}

std::optional<ObjectId> objectEditorPositionSlot(const SceneSnapshot& snapshot,const ObjectGraph& graph,
    const std::set<ObjectId>& ids,std::string_view target) {
    if (ids.size()!=1 || (!target.empty() && target!="item")) return {};
    return sceneSlotForItem(snapshot,graph,*ids.begin());
}

SceneObjectSizes objectEditorSizes(const SceneSnapshot& snapshot,const std::set<ObjectId>& ids) {
    SceneObjectSizes sizes;
    for (const auto id:ids) {
        const auto* object=snapshot.object(id);
        if (!object) throw E_INVALIDARG;
        sizes.emplace(id,SceneObjectSize{object->transform.width,object->transform.height});
    }
    return sizes;
}

constexpr std::string_view objectEditorSizePercentField="object.imageSizePercent";
constexpr std::string_view objectEditorSizeRatioField="object.sizeRatio";
constexpr double objectEditorSizePercentMax=1000;

SceneObjectSize objectEditorNormalizedRatio(SceneObjectSize size) {
    const auto unit=std::min(size.first,size.second);
    const SceneObjectSize ratio{size.first/unit,size.second/unit};
    if (!std::isfinite(ratio.first) || !std::isfinite(ratio.second) || ratio.first<=0 || ratio.second<=0)
        throw E_INVALIDARG;
    return ratio;
}

double objectEditorSizePercent(double scale) {
    return std::round(std::min(scale,objectEditorSizePercentMax/100)*100);
}

template<class States,class Select>
auto objectEditorCommonSizeValue(const States& states,Select select) {
    using Value=decltype(select(states.begin()->second));
    std::optional<Value> value;
    for (const auto& [_,state]:states) {
        const auto next=select(state);
        if (value && *value!=next) return std::optional<Value>{};
        value=next;
    }
    return value;
}

struct ObjectEditorTransformPreviewView {
    struct Move {
        const SceneManager& scene;
        const TransformMap& objects;
    };
    const SceneCache::PreviewResizeObjects* resized{};
    std::span<const SavedObject> replacements;
    std::optional<Move> moving;

    const Object& transform(const SavedObject& accepted) const {
        if (resized) {
            const auto found=resized->find(accepted.id);
            if (found!=resized->end()) return found->second.transform;
        }
        if (moving && moving->objects.contains(accepted.id)) {
            if (const auto* object=moving->scene.find(accepted.id)) return object->object;
        }
        return accepted.transform;
    }

    SlotItemPositionRatios slotPosition(const SavedObject& slot,const SavedObject& item) const {
        if (moving && moving->objects.contains(item.id)) {
            if (const auto* object=moving->scene.find(slot.id);object && object->slot())
                return sceneSlotItemPosition(transform(slot),transform(item),item.id,object->slot()->itemSizeLink);
        }
        const auto found=std::ranges::find(replacements,slot.id,&SavedObject::id);
        const auto& link=(found==replacements.end()?slot:*found).custom.slot->itemSizeLink;
        return sceneSlotItemPosition(transform(slot),transform(item),item.id,link);
    }
};

nlohmann::json objectEditorTransformRows(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const ObjectGraph& graph,const std::set<ObjectId>& ids,std::string_view target={},bool defaultsTarget=false,
    const ObjectEditorTransformPreviewView* preview=nullptr) {
    using nlohmann::json;
    auto rows=json::array();
    const bool local=defaultsTarget || objectEditorUsesLocalItemTransform(snapshot,graph,ids,target);
    if ((target!="item" && ids.empty()) || plan.sceneId!=snapshot.header().sceneId) return rows;
    const std::vector<ObjectId> targets(ids.begin(),ids.end());
    const bool omitScale=!target.empty() || objectEditorIncludesPublicGroup(snapshot,ids);
    const auto positionSlot=objectEditorPositionSlot(snapshot,graph,ids,target);
    for (const auto& field:objectEditorTransformFields) {
        if (omitScale && field.property==ProjectProperty::Scale) continue;
        json row={{"field",field.field},{"kind","number"},{"integer",true},{"step",1},
            {"value",nullptr},{"mixed",false},{"disabled",ids.empty()}};
        if (!target.empty()) row["target"]=target;
        if (sceneTransformSizeField(field.property)) row["min"]=1;
        if (field.property==ProjectProperty::Rotation) {
            row["min"]=0;
            row["max"]=fullTurnDegrees;
            row["rotationPreview"]=true;
        }
        if (positionSlot && sceneTransformPositionField(field.property)) {
            row["integer"]=false;
            row["step"]=0.1;
            row["positionPercent"]=true;
        }
        if (field.property==ProjectProperty::Scale) {
            row["integer"]=false;
            row["step"]=0.01;
            row["exclusiveMin"]=0;
            row["defaultValue"]=Object{}.scale;
        }
        rows.push_back(std::move(row));
    }
    if (ids.empty()) return rows;
    const auto world=preview?resolveTransformPaths(graph,targets,[&](ObjectId id,const Object*) -> std::optional<Object> {
        if (const auto* object=snapshot.object(id)) return preview->transform(*object);
        return std::nullopt;
    }):readSceneTransformPaths(snapshot,graph,targets);
    if (!world) return json::array();
    bool first=true;
    for (const auto id:ids) {
        const auto* object=snapshot.object(id);
        if (!object || (target=="item"?!objectEditorItemAllowed(plan,*object):!userEditObjectExposed(plan,*object)))
            return json::array();
        const auto restrictions=sceneTransformRestrictions(snapshot,graph,*object);
        const bool resizeLinkedSlot=restrictions.linkedSlotSize && objectEditorCanDriveSlotSize(plan,snapshot,graph,id,target) &&
            canEditSceneTransformSize(snapshot,graph,*object,true);
        const auto parentId=graph.parent(id);
        const auto& pose=world->at(id);
        const auto* parent=parentId?&world->at(*parentId):nullptr;
        const auto& localPose=preview?preview->transform(*object):object->transform;
        SlotItemPositionRatios ratios{};
        if (positionSlot) {
            const auto& slot=*snapshot.object(*positionSlot);
            ratios=preview?preview->slotPosition(slot,*object):sceneSlotItemPosition(slot,*object);
        }
        for (std::size_t index=0;index<rows.size();++index) {
            const auto& field=objectEditorTransformFields[index];
            auto& row=rows[index];
            const bool percent=positionSlot && sceneTransformPositionField(field.property);
            const auto value=percent?100*(field.property==ProjectProperty::X?ratios.x:ratios.y):
                sceneTransformValue(field.property,local?localPose:pose,localPose);
            if (!std::isfinite(value)) return json::array();
            if (first) row["value"]=value;
            else if (!sceneTransformValuesMatch(field.property,value,row["value"].get<double>())) row["mixed"]=true;
            if (!percent)
                row["step"]=std::max(row["step"].get<double>(),sceneTransformStep(field.property,local?nullptr:parent));
            if (const auto* reason=restrictions.reason(field.property,resizeLinkedSlot)) row["reason"]=reason;
        }
        first=false;
    }
    for (auto& row:rows) {
        row["disabled"]=row.contains("reason");
        if (row["mixed"].get<bool>()) row["value"]=nullptr;
    }
    return rows;
}

bool objectEditorComponentAddable(const SceneSnapshot& snapshot,const SavedObject& object,
    const ComponentDescriptor& descriptor) {
    if (!descriptor.addable || hasComponent(object,descriptor.type)) return false;
    if (descriptor.type==ComponentType::SlotPresentation) return object.custom.objectGroup.has_value();
    if (descriptor.type==ComponentType::ObjectGroup) return !snapshot.editGroupIndex().parent(object.id);
    if (descriptor.type==ComponentType::Item) {
        const auto& links=snapshot.header().links;
        const auto parent=std::ranges::find(links,object.id,&ObjectLink::child);
        if (parent!=links.end()) {
            const auto* slot=snapshot.object(parent->parent);
            if (slot && slot->custom.slot && std::ranges::any_of(links,[&](const auto& link) {
                if (link.parent!=slot->id) return false;
                const auto* child=snapshot.object(link.child);
                return child && child->custom.item;
            })) return false;
        }
    }
    return true;
}
}

bool Probe::ObjectEditorSizeBasis::rebind(std::vector<ObjectEditorSizeSource> next) {
    if (sources==next) return false;
    sources=std::move(next);
    ++version;
    states.clear();
    return true;
}

void Probe::ObjectEditorSizeBasis::synchronize(const SceneObjectSizes& sizes) {
    for (const auto& source:sources) {
        const auto size=sizes.at(source.target);
        if (const auto found=states.find(source.target);found!=states.end() && found->second.size==size) continue;
        states.insert_or_assign(source.target,stateFor(source,size));
    }
}

Probe::ObjectEditorSizeState Probe::ObjectEditorSizeBasis::stateFor(const ObjectEditorSizeSource& source,SceneObjectSize size) const {
    if (const auto found=states.find(source.target);found!=states.end() && found->second.size==size) return found->second;
    const auto ratio=objectEditorNormalizedRatio(size);
    return {size,ratio,resize_geometry::scaleForAreaReference(size,source.size)};
}

void Probe::appendObjectEditorSizeRows(nlohmann::json& rows,std::string_view target,
    const ObjectEditorSizeStates& states,std::uint64_t version) {
    using nlohmann::json;
    if (states.empty()) return;
    const auto value=objectEditorCommonSizeValue(states,[](const auto& state) {return objectEditorSizePercent(state.scale);});
    const auto ratio=objectEditorCommonSizeValue(states,[](const auto& state) {return state.ratio;});
    const bool overLimit=std::ranges::any_of(states,[](const auto& entry) {
        return entry.second.scale>objectEditorSizePercentMax/100;
    });
    const auto token=std::to_string(version);
    json row={{"field",objectEditorSizePercentField},{"kind","number"},{"integer",true},{"step",1},{"min",0},
        {"max",objectEditorSizePercentMax},{"defaultValue",100},{"value",value?json(*value):json(nullptr)},
        {"mixed",!value},{"disabled",false},{"overLimit",overLimit},{"sizeBasisToken",token}};
    json ratioRow={{"field",objectEditorSizeRatioField},{"kind","ratio"},
        {"value",ratio?json{{"width",ratio->first},{"height",ratio->second}}:json(nullptr)},
        {"mixed",!ratio},{"disabled",false},{"sizeBasisToken",token}};
    if (!target.empty()) { row["target"]=target;ratioRow["target"]=target; }
    rows.push_back(std::move(row));
    rows.push_back(std::move(ratioRow));
}

void Probe::queueCanvasTransformPreview() noexcept {
    if (!objectEditorVisible() || canvasTransformPreviewQueued_) return;
    constexpr UINT intervalMs=102;
    const auto elapsed=GetTickCount64()-canvasTransformPreviewAt_;
    if (elapsed<intervalMs) {
        canvasTransformPreviewQueued_=SetTimer(controls_,canvasTransformPreviewTimer,static_cast<UINT>(intervalMs-elapsed),nullptr)!=0;
        return;
    }
    publishCanvasTransformPreview();
}

void Probe::publishCanvasTransformPreview() noexcept {
    using nlohmann::json;
    if (std::exchange(canvasTransformPreviewQueued_,false)) KillTimer(controls_,canvasTransformPreviewTimer);
    const bool resizing=sceneResizeGesture_ && editModeResizePreviewCurrent();
    const bool moving=!resizing && objectEditorMovePreviewCurrent();
    if ((!resizing && !moving) || !objectEditorVisible() || objectEditorIds_!=selectionManager_.ids() ||
        objectEditorPending_ || objectEditorWaitingForBindings_ || !sceneHistory_.acceptedSnapshot() ||
        objectEditorScene_!=workspaceSceneId_ || objectEditorEpoch_!=workspaceEpoch_ ||
        objectEditorPublishedGeneration_!=sceneHistory_.acceptedGeneration() || !userEditBindings_ ||
        objectEditorBinding_!=userEditBindings_->token) return;
    canvasTransformPreviewAt_=GetTickCount64();
    try {
        const auto& editor=objectEditorLastModel_.at("objectEditor");
        const auto& published=editor.at("transformRows");
        const auto& snapshot=*sceneHistory_.acceptedSnapshot();
        const auto& graph=sceneManager_.graph();
        ObjectEditorTransformPreviewView preview;
        if (resizing) {
            preview.resized=editModeResizePreview_->objects.get();
            preview.replacements=sceneResizeGesture_->candidate.objects;
        } else {
            preview.moving.emplace(ObjectEditorTransformPreviewView::Move{sceneManager_,groupDragLocal_});
        }
        const bool groupPrefab=editor.contains("objectGroupPrefab");
        auto changed=json::array();
        if (moving || (!groupPrefab && !preview.replacements.empty())) {
            const bool slotEditor=editor.value("slotEditor",false);
            const auto collect=[&](std::string_view target,const std::set<ObjectId>& ids) {
                auto rows=objectEditorTransformRows(*userEditBindings_,snapshot,graph,ids,target,false,&preview);
                if (rows.empty()) return;
                if (resizing) {
                    const auto& basis=objectEditorSizeBases_.at(objectEditorTargetIndex(target));
                    ObjectEditorSizeStates sizes;
                    for (const auto& source:basis.sources) if (const auto* object=snapshot.object(source.target))
                        sizes.emplace(source.target,basis.stateFor(source,sceneObjectSize(preview.transform(*object))));
                    appendObjectEditorSizeRows(rows,target,sizes,basis.version);
                }
                for (const auto& row:rows) {
                    const auto& field=row.at("field").get_ref<const std::string&>();
                    if (moving && field!="object.x" && field!="object.y") continue;
                    const auto original=std::ranges::find_if(published,[&](const auto& entry) {
                        return objectEditorRowMatches(entry,field,target);
                    });
                    if (original==published.end() || (row.at("value")==original->at("value") &&
                        row.at("mixed")==original->at("mixed") && row.value("overLimit",false)==original->value("overLimit",false))) continue;
                    json change={{"field",field},{"value",row.at("value")},{"mixed",row.at("mixed")}};
                    if (!target.empty()) change["target"]=target;
                    if (row.contains("overLimit")) change["overLimit"]=row.at("overLimit");
                    changed.push_back(std::move(change));
                }
            };
            if (slotEditor && !groupPrefab) {
                collect("slot",objectEditorTransformTargets(*userEditBindings_,snapshot,objectEditorIds_,"slot",false,objectEditorGroupMembers_));
                collect("item",objectEditorTransformTargets(*userEditBindings_,snapshot,objectEditorIds_,"item",false,objectEditorGroupMembers_));
            } else collect({},objectEditorTransformTargets(*userEditBindings_,snapshot,objectEditorIds_,{},false,objectEditorGroupMembers_));
        }
        if (canvasTransformPreviewEvent_.is_null() && changed.empty()) return;
        auto selectionIds=json::array();
        for (const auto id:objectEditorIds_) selectionIds.push_back(std::to_string(id));
        json event={{"kind","objectEditorTransformPreview"},{"sceneId",workspaceSceneId_},
            {"epoch",std::to_string(workspaceEpoch_)},{"session",objectEditorSession_},
            {"targetVersion",std::to_string(objectEditorVersion_)},{"selectionIds",std::move(selectionIds)},
            {"generation",std::to_string(snapshot.generation())},{"rows",std::move(changed)}};
        if (!canvasTransformPreviewEvent_.is_null()) {
            auto& previous=canvasTransformPreviewEvent_;
            if (previous.at("session")==event.at("session") && previous.at("targetVersion")==event.at("targetVersion") &&
                previous.at("generation")==event.at("generation") && previous.at("selectionIds")==event.at("selectionIds") &&
                previous.at("rows")==event.at("rows")) return;
        }
        event["serial"]=std::to_string(++canvasTransformPreviewSerial_);
        objectEditorWindow_->postEvent(event);
        canvasTransformPreviewEvent_=std::move(event);
    } catch (...) {
        // An unavailable ObjectEditor must never fail a canvas gesture.
    }
}

void Probe::endCanvasTransformPreview() noexcept {
    if (std::exchange(canvasTransformPreviewQueued_,false)) KillTimer(controls_,canvasTransformPreviewTimer);
    canvasTransformPreviewAt_=0;
    if (canvasTransformPreviewEvent_.is_null()) return;
    auto event=std::exchange(canvasTransformPreviewEvent_,nullptr);
    try {
        event["rows"]=nullptr;
        event["serial"]=std::to_string(++canvasTransformPreviewSerial_);
        if (objectEditorWindow_) objectEditorWindow_->postEvent(std::move(event));
    } catch (...) {}
}

void Probe::noteCanvasTransformCommit(std::uint64_t before) noexcept {
    const auto accepted=sceneHistory_.acceptedGeneration();
    if (accepted>before) objectEditorCanvasCommit_=std::pair{workspaceEpoch_,accepted};
}

std::vector<Probe::ObjectEditorSizeSource> Probe::objectEditorSizeSources(const UserEditBindingPlan& bindings,
    const SceneSnapshot& snapshot,const ObjectGraph& graph,const std::set<ObjectId>& targets,std::string_view target) const {
    std::vector<ObjectEditorSizeSource> sources;
    sources.reserve(targets.size());
    for (const auto id:targets) {
        const auto* object=snapshot.object(id);
        if (!object || !canEditSceneTransformSize(snapshot,graph,*object,
            objectEditorCanDriveSlotSize(bindings,snapshot,graph,id,target))) return {};
        const auto [width,height]=objectEditorDefaultSize(bindings,snapshot,id);
        sources.push_back({id,{wholeObjectSize(width),wholeObjectSize(height)}});
    }
    return sources;
}

bool Probe::canAttachObjectEditorComponent(ObjectId id) const {
#if WALLPAPER_HUD_STUDIO
    if (!assetSceneActive() || !editModeMember(id) || !sceneHistory_.acceptedSnapshot()) return false;
    const auto* object=sceneHistory_.acceptedSnapshot()->object(id);
    if (!object || (object->custom.objectGroup && object->custom.objectGroup->fixedCells)) return false;
    const auto& metadata=sceneHistory_.acceptedSnapshot()->metadataRoot();
    const auto workspace=metadata.find(asset_script::workspaceKey);
    return workspace!=metadata.end() && !asset_script::objectOwner(*workspace,id).empty();
#else
    (void)id;
    return false;
#endif
}

std::set<ObjectId> Probe::objectEditorDisplayIds() const {
    auto ids=selectionManager_.ids();
    std::erase_if(ids,[this](ObjectId id){return !editExposed(id);});
    if (ids.empty() && objectEditorInspectedId_ && editModeMember(*objectEditorInspectedId_) &&
        sceneManager_.find(*objectEditorInspectedId_) && !editExposed(*objectEditorInspectedId_))
        ids.insert(*objectEditorInspectedId_);
    return ids;
}

edit_mode::SceneChange Probe::planObjectEditorCommonGroupEdit(std::string_view field,const nlohmann::json& value) {
    const bool convert=field=="objectGroup.prefabType";
    if (!convert && std::ranges::find(commonGroupGridFields,field)==std::end(commonGroupGridFields)) throw E_ACCESSDENIED;
    const bool countX=field=="objectGroup.countX",countY=field=="objectGroup.countY";
    const bool spacingX=field=="objectGroup.spaceX",spacingY=field=="objectGroup.spaceY";
    const auto& snapshot=*sceneHistory_.acceptedSnapshot();
    const auto selection=resolveObjectEditorSelection(*userEditBindings_,snapshot,objectEditorIds_);
    if (!selection.valid || !selection.allGroups) throw E_ACCESSDENIED;
    const auto english=objectEditorEnglish(appSettings_);
    const auto type=convert?value.get<std::string>():std::string{};
    const bool count=countX || countY;
    double number=0;
    if (convert) {
        const auto types=commonObjectEditorGroupTypes(*userEditBindings_,snapshot,objectEditorIds_,english);
        if (std::ranges::none_of(types.at("options"),[&](const auto& typeOption){return typeOption.at("id")==type;}))
            throw E_ACCESSDENIED;
    } else {
        if (std::ranges::any_of(objectEditorIds_,[&](ObjectId id) {
            return objectEditorFieldHidden(*userEditBindings_,snapshot,id,field,{});
        })) throw E_ACCESSDENIED;
        if (!value.is_number()) throw E_BOUNDS;
        number=value.get<double>();
        if (!std::isfinite(number) || number!=std::trunc(number) ||
            (count && (number<1 || number>stateLimits::objects))) throw E_BOUNDS;
    }
    auto candidate=workspaceSnapshot();
    auto gridSession=sceneHistory_.objectGroupSession();
    const auto scope=editModeSceneScope();
    std::set<ObjectId> affected;
    std::vector<ObjectId> roots(objectEditorIds_.begin(),objectEditorIds_.end());
    if (count) std::stable_partition(roots.begin(),roots.end(),[&](ObjectId id) {
        const auto& grid=*snapshot.object(id)->custom.objectGroup;
        return (countX?grid.countX:grid.countY)>number;
    });
    for (const auto id:roots) {
        const auto group=objectEditorPublicGroup(*userEditBindings_,snapshot,id);
        if (!group) throw E_ACCESSDENIED;
        if (convert) {
            if (group->group->publicPrefab->prefabId==type) continue;
            const auto* recipe=editModeGroupMemberRecipe(*group->policy,*group->recipe->objectGroup,type);
            if (!recipe) throw E_ACCESSDENIED;
            const auto& origin=snapshot.editModeEdits().objects.at(id);
            auto destination=edit_mode::preparePrefabConversionContent(*group->policy,*recipe,english);
            auto change=edit_mode::convertScenePrefab(candidate,scope,id,
                {origin.instanceId,{group->policy->assetId,group->policy->revision,recipe->id}},
                std::move(destination),{},{},true,SceneCandidateEncoding::DeferToCommit,&gridSession);
            if (FAILED(change.code)) throw change.code;
            if (!change.candidate) continue;
            affected.merge(change.affected);
            candidate=std::move(*change.candidate);
        } else {
            const auto& grid=*group->group;
            const auto x=countX?static_cast<unsigned>(number):grid.countX;
            const auto y=countY?static_cast<unsigned>(number):grid.countY;
            const auto sx=spacingX?number:grid.spaceX;
            const auto sy=spacingY?number:grid.spaceY;
            if (x==grid.countX && y==grid.countY && sx==grid.spaceX && sy==grid.spaceY) continue;
            std::optional<ProbeState> beforeResize;
            if (count) beforeResize=candidate;
            auto edit=resizePublicObjectGroup(candidate,id,x,y,sx,sy,&gridSession);
            if (beforeResize) reconcilePublicObjectGroupStructure(*beforeResize,candidate,id,edit);
            edit.includeAffected(affected);
            affected.insert(id);
        }
    }
    if (affected.empty()) return {S_OK};
    edit_mode::scene_detail::prepareWithMembers(candidate);
    const auto primary=hasSelection() && objectEditorIds_.contains(selected().id)?selected().id:*objectEditorIds_.begin();
    edit_mode::SceneChange change{S_OK,std::move(candidate),std::move(affected),primary,objectEditorIds_};
    change.groupSession=std::move(gridSession);
    change.holdObjectEditor=convert;
    return change;
}

nlohmann::json Probe::objectEditorProjection() {
    using nlohmann::json;
    const auto& snapshot=*sceneHistory_.acceptedSnapshot();
    const bool inspected=objectEditorInspectedId_ && objectEditorIds_.contains(*objectEditorInspectedId_);
    const bool unexposed=std::ranges::any_of(objectEditorIds_,[this](ObjectId id){return !editExposed(id);});
    const auto ids=(inspected || unexposed)?std::set<ObjectId>{}:objectEditorIds_;
    const auto selection=resolveObjectEditorSelection(*userEditBindings_,snapshot,ids,objectEditorGroupMembers_);
    auto editor=objectEditorModel(*userEditBindings_,snapshot,ids,objectEditorGroupMembers_);
    const bool common=ids.size()>1 || objectEditorGroupMembers_;
    const auto primary=hasSelection() && objectEditorIds_.contains(selected().id)?selected().id:
        objectEditorIds_.empty()?ObjectId{}:*objectEditorIds_.begin();
    if (common) editor["layoutPrimary"]=stateWireUnsigned(primary);
    editor["editScope"]=objectEditorGroupMembers_?"groupMembers":"selection";
    editor["offscreenPlacementConfirm"]=true;
    bool readOnly=inspected || unexposed || editor.at("emptyView")=="readOnly" || (common && !selection.valid);
    if (common) {
        const auto wireIds=[](const std::set<ObjectId>& targets) {
            auto result=json::array();
            for (const auto id:targets) result.push_back(stateWireUnsigned(id));
            return result;
        };
        editor["editorDisplayTargets"]=wireIds(selection.displayIds);
        editor["editorSlotTargets"]=wireIds(selection.slotIds);
        editor["editorItemTargets"]=wireIds(selection.itemsEditable?selection.itemIds:std::set<ObjectId>{});
        editor["editorSlotIdentity"]=objectEditorSlotIdentity(selection);
        auto& layouts=editor["layoutByTarget"]=json::object();
        const auto publishLayout=[&](std::string_view role,const std::set<ObjectId>& owners) {
            const auto lookup=[&](ObjectId id){return userEditBindings_->editorLayoutFor(snapshot,id);};
            const auto* layout=owners.contains(primary)?lookup(primary):nullptr;
            for (const auto owner:owners) {
                if (layout) break;
                layout=lookup(owner);
            }
            if (layout) layouts[std::string(role)]={{"primary",*layout}};
        };
        if (selection.scopedSlots) {
            publishLayout("slot",selection.slotIds);
            publishLayout("item",selection.itemSlotIds);
        } else publishLayout("object",selection.displayIds);
        if (!readOnly && !objectEditorGroupMembers_ && selection.allGroups) {
            editor["groupMembersAvailable"]=resolveObjectEditorSelection(*userEditBindings_,snapshot,ids,true).valid;
            editor["objectGroupPrefab"]=commonObjectEditorGroupTypes(*userEditBindings_,snapshot,ids,
                objectEditorEnglish(appSettings_));
            editor["rows"]=json::array();
            appendCommonObjectEditorGroupRows(editor["rows"],*userEditBindings_,snapshot,ids);
        }
    } else if (!readOnly && primary && !editor.contains("objectGroupPrefab")) {
        if (const auto* layout=userEditBindings_->editorLayoutFor(snapshot,primary)) {
            auto peers=objectEditorLayoutPeers(*userEditBindings_,snapshot,objectEditorIds_,primary,*layout);
            if (peers.is_null()) readOnly=true;
            else {
                editor["layout"]=*layout;
                if (!peers.empty()) editor["layoutPeers"]=std::move(peers);
            }
        } else readOnly=true;
    }
    const auto& graph=sceneManager_.graph();
    auto& transformRows=editor["transformRows"];
    const auto appendSlotOptions=[&](const SavedObject& slot) {
        const auto* image=objectEditorSlotNineSliceImage(slot);
        editor["rows"].push_back({{"field",imageNineSliceBorderDensityField},{"target","slot"},{"kind","number"},
            {"value",image?image->nineSlice.borderDensity:ImageNineSlice{}.borderDensity},
            {"min",0.0},{"max",slotBorderDensityMax},{"step",1.0/slotBorderDensityStepsPerUnit},{"disabled",!image}});
        const auto* link=activeSlotItemSizeLink(snapshot,graph,objectEditorContentSlot(snapshot,slot.id));
        const bool linked=link && link->sizeEnabled;
        editor["rows"].push_back({{"field",slotItemSizeLinkedField},{"target","item"},{"kind","boolean"},{"value",linked},
            {"disabled",!objectEditorSlotItemSizeLinkTarget(*userEditBindings_,snapshot,graph,slot.id) ||
                (!linked && !objectEditorCanLinkSlotItemSize(*userEditBindings_,snapshot,graph,slot.id))}});
    };
    if (readOnly) transformRows=json::array();
    else if (const auto group=objectEditorIds_.size()==1?
        objectEditorPublicGroup(*userEditBindings_,snapshot,*objectEditorIds_.begin()):std::nullopt) {
        transformRows=objectEditorTransformRows(*userEditBindings_,snapshot,graph,objectEditorIds_);
        std::erase_if(transformRows.get_ref<json::array_t&>(),[](const auto& row) {
            return row.at("field")=="object.width" || row.at("field")=="object.height";
        });
        auto& options=editor.at("objectGroupPrefab").at("options");
        const auto english=objectEditorEnglish(appSettings_);
        for (const auto& id:group->recipe->objectGroup->prefabs)
            if (const auto* recipe=editModeGroupMemberRecipe(*group->policy,*group->recipe->objectGroup,id))
                options.push_back({{"id",id},{"label",libraryUtf8(recipe->name.text(english))}});
        const auto templateId=group->group->templateId;
        if (const auto* layout=userEditBindings_->editorLayoutFor(snapshot,templateId))
            editor["groupTargetLayout"]=*layout;
        auto& targetRows=editor["groupTargetTransformRows"]=json::array();
        const auto appendTargetTransforms=[&](std::string_view target) {
            const auto targets=objectEditorTransformTargets(*userEditBindings_,snapshot,objectEditorIds_,target,true);
            auto rows=objectEditorTransformRows(*userEditBindings_,snapshot,graph,targets,target,true);
            for (auto& row:rows) {
                const auto& field=row.at("field");
                if ((field=="object.x" || field=="object.y") && !row.value("positionPercent",false)) continue;
                if (field=="object.width" || field=="object.height") transformRows.push_back(row);
                else row["groupTargetTransform"]=true;
                targetRows.push_back(std::move(row));
            }
        };
        if (editor.value("slotEditor",false)) {
            appendSlotOptions(*snapshot.object(templateId));
            appendTargetTransforms("slot");
            appendTargetTransforms("item");
        } else appendTargetTransforms({});
    } else if (editor.value("slotEditor",false)) {
        const auto& slots=common?selection.slotIds:objectEditorIds_;
        transformRows=objectEditorTransformRows(*userEditBindings_,snapshot,graph,slots,"slot");
        if (!common) appendSlotOptions(*snapshot.object(*objectEditorIds_.begin()));
        const auto targets=common?(selection.itemsEditable?selection.itemIds:std::set<ObjectId>{}):
            objectEditorTransformTargets(*userEditBindings_,snapshot,objectEditorIds_,"item");
        if (!common || !targets.empty()) {
            auto itemRows=objectEditorTransformRows(*userEditBindings_,snapshot,graph,targets,"item");
            for (auto& row:itemRows) {
                if (common && (row.at("field")=="object.x" || row.at("field")=="object.y")) continue;
                transformRows.push_back(std::move(row));
            }
        }
    } else transformRows=objectEditorTransformRows(*userEditBindings_,snapshot,graph,common?selection.displayIds:objectEditorIds_);
    const bool includesGroup=common && objectEditorIncludesPublicGroup(snapshot,selection.displayIds);
    if (common) std::erase_if(transformRows.get_ref<json::array_t&>(),[&](const auto& row) {
        const auto& field=row.at("field").template get_ref<const std::string&>();
        const auto role=row.value("target",std::string{});
        if (row.value("disabled",false)) return true;
        if (role.empty() && includesGroup &&
            field!="object.x" && field!="object.y" && field!="object.rotation") return true;
        const auto& contributors=role=="item"?selection.itemSlotIds:role=="slot"?selection.slotIds:selection.displayIds;
        return std::ranges::any_of(contributors,[&](ObjectId id) {
            return objectEditorFieldHidden(*userEditBindings_,snapshot,id,field,role);
        });
    });
    for (const std::string_view target:{"","slot","item"}) {
        const auto targetIndex=objectEditorTargetIndex(target);
        const auto enabledField=[&](std::string_view field) {
            return std::ranges::any_of(transformRows,[&](const json& row) {
                return objectEditorRowMatches(row,field,target) && !row.value("disabled",false);
            });
        };
        std::vector<ObjectEditorSizeSource> sources;
        std::set<ObjectId> targets;
        if (enabledField("object.width") && enabledField("object.height")) {
            targets=objectEditorTransformTargets(*userEditBindings_,snapshot,objectEditorIds_,target,true,objectEditorGroupMembers_);
            sources=objectEditorSizeSources(*userEditBindings_,snapshot,graph,targets,target);
        }
        auto& basis=objectEditorSizeBases_.at(targetIndex);
        if (basis.rebind(std::move(sources))) objectEditorSizeGestures_.at(targetIndex).reset();
        if (basis.sources.empty()) continue;
        basis.synchronize(objectEditorSizes(snapshot,targets));
        appendObjectEditorSizeRows(transformRows,target,basis.states,basis.version);
    }
    if (readOnly) {
        editor["emptyView"]="readOnly";
        editor["rows"]=json::array();
        editor["selectionCount"]=objectEditorIds_.size();
    }
    if (!readOnly && editor.contains("componentTargetId")) {
        const auto id=stateUnsigned(editor.at("componentTargetId"));
        if (const auto* object=snapshot.object(id)) {
            const bool canAttach=canAttachObjectEditorComponent(id);
            editor["canAddComponents"]=canAttach;
            auto& components=editor["componentOptions"]=json::array();
            const auto& exposed=userEditBindings_->editorComponentsFor(id);
            for (const auto& descriptor:componentDescriptors) {
                if (!exposed.contains(descriptor.commandKey)) continue;
                const bool attached=hasComponent(*object,descriptor.type);
                const bool addable=canAttach && objectEditorComponentAddable(snapshot,*object,descriptor);
                if (attached || addable) components.push_back({
                    {"key",descriptor.commandKey},{"name",libraryUtf8(descriptor.name)},{"disabled",!addable}});
            }
        }
    }
    for (auto& row:editor["rows"]) if (row.value("field",std::string{})=="image.path") {
        row["canResetResourceOverride"]=!row.value("disabled",false) &&
            resource_layers::canResetImageOverride(snapshot,*userEditBindings_,json{{"targets",row.at("targets")}});
        if (const auto defaults=objectEditorGalleryDefaults(row)) {
            row["imageGalleryAvailable"]=true;
            if (objectEditorUsesSlotImageGallery(row,*defaults)) {
                row["slotImageGallery"]=true;
                row["canResetResourceOverride"]=false;
            }
        }
    }
    editor["session"]=objectEditorSession_; editor["targetVersion"]=std::to_string(objectEditorVersion_);
    editor["bindingToken"]=userEditBindings_->token;
    bool createItem=false;
    if (editor.value("canCreateItem",false) && editor.contains("contentSlotId")) {
        const auto owner=userEditBindings_->editModeOwners.find(stateUnsigned(editor.at("contentSlotId")));
        const auto* policy=owner==userEditBindings_->editModeOwners.end()?nullptr:editModeAssetPolicy(owner->second);
        createItem=policy && !policy->slotItemPrefabId.empty();
    }
    editor["canCreateItem"]=createItem;
    editor["selectionIds"]=json::array();
    for (const auto id:objectEditorIds_) editor["selectionIds"].push_back(stateWireUnsigned(id));
    const bool english=objectEditorEnglish(appSettings_);
    editor["title"]=common?(english?"Common edit":"공통 수정"):(english?"Object editor":"객체 편집");
    editor["canResetObject"]=false;
    if (!readOnly) {
        if (const auto parent=objectEditorParentSelection(*userEditBindings_,snapshot,graph,objectEditorIds_,
            [this](ObjectId id){return editExposed(id);})) editor["returnTarget"]=parent->model();
    }
    if (!readOnly && objectEditorIds_.size()==1) {
        const auto id=*objectEditorIds_.begin();
        if (const auto* recipe=userEditBindings_->editorPrefabFor(id))
            editor["title"]=libraryUtf8(recipe->name.text(english));
        editor["canResetObject"]=objectEditorHasPrefabResetDefaults(*userEditBindings_,snapshot,id) &&
            (std::ranges::any_of(editor.at("rows"),objectEditorCanResetField) ||
                std::ranges::any_of(transformRows,objectEditorCanResetField) || editor.contains("objectGroupPrefab"));
        if (const auto conversion=editModePrefabConversion(*userEditBindings_,snapshot,graph,id)) {
            auto options=json::array();
            for (const auto& [type,recipe]:conversion->options)
                options.push_back({{"id",type},{"label",libraryUtf8(recipe->name.text(english))}});
            editor["prefabConversion"]={{"prefabId",conversion->prefabId},{"options",std::move(options)}};
        }
    }
    editor["ready"]=stateReady_ && stateWritable_ && !restoring_ && !loading_ && !closing_ && !closeRequested_ &&
        !sceneHistory_.editBarrier() && !librarySceneBusy();
    editor["acks"]=objectEditorAcks();
    if (objectEditorPending_) {
        editor["pendingSelection"]={{"version",std::to_string(objectEditorPendingVersion_)},
            {"selectionCount",objectEditorPendingIds_.size()},{"selectionIds",json::array()}};
        for (const auto id:objectEditorPendingIds_) editor["pendingSelection"]["selectionIds"].push_back(stateWireUnsigned(id));
    }
    return editor;
}

void Probe::flushObjectEditorCaptureSelection() {
    if (!objectEditorCaptureDeferred_ || ownsSurface(GetCapture())) return;
    if (!editMode_ || closing_ || closeRequested_ || restoring_ ||
        !objectEditorWindow_ || !objectEditorWindow_->isOpen()) {
        objectEditorCaptureDeferred_=false;
        return;
    }
    refreshObjectEditor();
}

void Probe::refreshObjectEditor(bool force,std::optional<POINT> placement) {
    if (objectEditorRefreshing_) return;
    using EditorClock=std::chrono::steady_clock;
    struct EditorTiming {
        EditorClock::time_point started=EditorClock::now();
        std::uint64_t projectionUs{},thumbnailUs{},windowUs{};
        ~EditorTiming() noexcept {
            const auto totalUs=std::chrono::duration_cast<std::chrono::microseconds>(EditorClock::now()-started).count();
            if (totalUs<50000) return;
            try { HUD_LOG_EVENT(LogLevel::Info,"object_editor","refresh_slow",
                {{"totalUs",totalUs},{"projectionUs",projectionUs},
                    {"thumbnailUs",thumbnailUs},{"windowUs",windowUs}}); } catch (...) {}
        }
    } timing;
    const auto elapsed=[](EditorClock::time_point start) {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(EditorClock::now()-start).count());
    };
    objectEditorRefreshing_=true;
    struct Scope { bool& flag; ~Scope(){flag=false;} } scope{objectEditorRefreshing_};
    if (!editMode_ || closing_ || closeRequested_ || restoring_ || !stateReady_ || !sceneHistory_.acceptedSnapshot()) {
        resetObjectEditor(); return;
    }
    // Canvas selection is live during a pointer gesture. Keep the editor's
    // current target until capture ends and mouse-up publishes the final set.
    if (ownsSurface(GetCapture()) || cancelingDrag_) {
        objectEditorCaptureDeferred_=true;
        return;
    }
    objectEditorCaptureDeferred_=false;
    const bool workspaceChanged=objectEditorScene_!=workspaceSceneId_ || objectEditorEpoch_!=workspaceEpoch_;
    if (workspaceChanged && !objectEditorSession_.empty()) resetObjectEditor();
    if (objectEditorContextMenuSelection_ && !placement && (!objectEditorWindow_ || !objectEditorWindow_->isOpen()))
        return;
    if (!userEditBindings_ || userEditBindings_->sceneId!=workspaceSceneId_) {
        holdObjectEditorForBindings();
        return;
    }
    const auto ids=objectEditorDisplayIds();
    // Keep the editor's published scope while preparing a type replacement
    // or waiting for its new bindings. A section paste keeps the current
    // input available until its prepared candidate revalidates the scope.
    const auto& preparing=pendingEditModeChange_;
    const auto& pending=editModeSelectionAfterBindings_;
    if ((preparing && preparing->change.holdObjectEditor && !preparing->change.stillCurrent &&
        preparing->scene==workspaceSceneId_ && preparing->epoch==workspaceEpoch_) ||
        (isDeferredEditModeSelectionCurrent() && !pending->desired.ids.empty()) ||
        std::ranges::any_of(ids,[this](ObjectId id){return !userEditBindings_->editWorkspaceMembers.contains(id);})) {
        holdObjectEditorForBindings();
        return;
    }
    if (std::exchange(objectEditorWaitingForBindings_,false)) force=true;
    if (objectEditorSuppressed_ && ids==objectEditorSuppressedIds_ && !placement) return;
    if (objectEditorSuppressed_) {objectEditorSuppressed_=false;objectEditorSuppressedIds_.clear();}
    const bool changedBinding=objectEditorBinding_!=userEditBindings_->token;
    if (changedBinding || ids!=objectEditorIds_) clearObjectEditorAppPicker();
    if (objectEditorRotationPreview_ && (changedBinding || ids!=objectEditorIds_ || !objectEditorRotationPreviewCurrent()))
        clearObjectEditorRotationPreview();
    if (objectGroupCountPreview_ && (changedBinding || ids.size()!=1 || !ids.contains(objectGroupCountPreview_->groupId)))
        clearObjectGroupCountPreview();
    const bool invalidOld=std::ranges::any_of(objectEditorIds_,[&](ObjectId id) {
        return !editExposed(id) && !ids.contains(id);
    });
    if (!changedBinding && !invalidOld && !objectEditorPending_ && ids.size()==1 &&
        objectEditorIds_.size()==1 && ids!=objectEditorIds_ && objectEditorLastModel_.is_object()) {
        const auto previous=objectEditorLastModel_.find("objectEditor");
        if (previous!=objectEditorLastModel_.end() && previous->is_object()) {
            const auto previousItem=previous->find("itemId");
            const auto nextSlot=*ids.begin();
            const auto contentSlot=objectEditorContentSlot(*sceneHistory_.acceptedSnapshot(),nextSlot);
            const auto nextItem=objectEditorSlotItem(*sceneHistory_.acceptedSnapshot(),contentSlot);
            const auto* item=nextItem?sceneHistory_.acceptedSnapshot()->object(*nextItem):nullptr;
            const bool sameItem=previousItem!=previous->end() && nextItem && item &&
                *previousItem==stateWireUnsigned(*nextItem) && editExposed(contentSlot) &&
                editItemTransferAllowed(*nextItem,nextSlot);
            try { HUD_LOG_EVENT(LogLevel::Info,"object_editor","slot_selection_transition",
                {{"sameItem",sameItem},{"previousSlot",*objectEditorIds_.begin()},{"nextSlot",nextSlot},
                    {"previousItem",previousItem!=previous->end()?*previousItem:nlohmann::json(nullptr)},
                    {"nextItem",nextItem?nlohmann::json(stateWireUnsigned(*nextItem)):nlohmann::json(nullptr)}}); } catch (...) {}
            if (sameItem && sameObjectEditorLayout(*previous,userEditBindings_->editorLayoutFor(*sceneHistory_.acceptedSnapshot(),nextSlot))) {
                // A Slot move changed the displayed surface, not the edited Item.
                // Keep its session/version so drafts and in-flight edits still
                // resolve to the same Item under the same layout after the accepted graph changes.
                detachObjectEditorGallery();
                objectEditorIds_=ids;
                force=true;
            }
        }
    }
    const bool present=!ids.empty() && (placement || !objectEditorWindow_ || !objectEditorWindow_->isOpen());
    if (objectEditorSession_.empty()) {
        if (ids.empty()) return;
        objectEditorSession_=newStateIdentity(); objectEditorScene_=workspaceSceneId_;
        objectEditorEpoch_=workspaceEpoch_; objectEditorBinding_=userEditBindings_->token;
        objectEditorIds_=ids; ++objectEditorVersion_;
    } else if (changedBinding || invalidOld) {
        // Invalidate input owners while retaining the presentation session.
        objectEditorComposedPreview_.reset();
        detachObjectEditorGallery();
        objectEditorBinding_=userEditBindings_->token;
        if (ids!=objectEditorIds_) objectEditorGroupMembers_=false;
        objectEditorIds_=ids; ++objectEditorVersion_;
        objectEditorPending_=false;objectEditorPendingIds_.clear();force=true;
    } else if (ids!=objectEditorIds_) {
        if (!objectEditorPending_ || objectEditorPendingIds_!=ids) {
            // The displayed editor drains its last adjustment before acknowledging
            // the new selection. Keep its admitted gallery identity until that point.
            if (interactivePreparation_) interactivePreparation_->cancelGallery();
            objectEditorPending_=true; objectEditorPendingIds_=ids; ++objectEditorPendingVersion_; force=true;
            try { HUD_LOG_EVENT(LogLevel::Info,"object_editor","selection_pending",
                {{"pendingVersion",objectEditorPendingVersion_},{"selectionCount",ids.size()}}); } catch (...) {}
        }
    } else if (objectEditorPending_) {
        objectEditorPending_=false; objectEditorPendingIds_.clear(); force=true;
    }
    if (!force && !present && objectEditorWindow_ && objectEditorWindow_->isOpen() &&
        objectEditorPublishedGeneration_==sceneHistory_.acceptedGeneration() &&
        (objectEditorIds_.size()<2 || !hasSelection() || !objectEditorIds_.contains(selected().id) ||
         objectEditorLastModel_.at("objectEditor").value("layoutPrimary",nlohmann::json())==stateWireUnsigned(selected().id))) return;
    auto stage=EditorClock::now();
    auto editor=objectEditorProjection();
    const auto previous=objectEditorLastModel_.find("objectEditor");
    const auto layout=editor.find("layout");
    if (previous!=objectEditorLastModel_.end() &&
        previous->value("session",std::string{})==objectEditorSession_ &&
        previous->value("targetVersion",std::string{})==std::to_string(objectEditorVersion_) &&
        (previous->at("editGroupId")!=editor.at("editGroupId") || previous->at("orderAvailable")!=editor.at("orderAvailable") ||
         previous->at("itemIds")!=editor.at("itemIds") ||
         previous->value("objectGroupPrefab",nlohmann::json())!=editor.value("objectGroupPrefab",nlohmann::json()) ||
         previous->value("prefabConversion",nlohmann::json())!=editor.value("prefabConversion",nlohmann::json()) ||
         previous->value("groupTargetLayout",nlohmann::json())!=editor.value("groupTargetLayout",nlohmann::json()) ||
         previous->value("layoutByTarget",nlohmann::json())!=editor.value("layoutByTarget",nlohmann::json()) ||
         previous->value("editorDisplayTargets",nlohmann::json())!=editor.value("editorDisplayTargets",nlohmann::json()) ||
         previous->value("editorSlotTargets",nlohmann::json())!=editor.value("editorSlotTargets",nlohmann::json()) ||
         previous->value("editorItemTargets",nlohmann::json())!=editor.value("editorItemTargets",nlohmann::json()) ||
         previous->value("editorSlotIdentity",nlohmann::json())!=editor.value("editorSlotIdentity",nlohmann::json()) ||
         previous->value("layoutPeers",nlohmann::json())!=editor.value("layoutPeers",nlohmann::json()) ||
         !sameObjectEditorLayout(*previous,layout==editor.end()?nullptr:&*layout) ||
         (previous->at("selectionIds")==editor.at("selectionIds") &&
          previous->value("contentSlotId",nlohmann::json())!=editor.value("contentSlotId",nlohmann::json())))) {
        // Group, Slot content, and layout changes invalidate input owners.
        clearObjectEditorAppPicker();
        objectEditorComposedPreview_.reset();
        detachObjectEditorGallery();
        editor["targetVersion"]=std::to_string(++objectEditorVersion_);
    }
    projectObjectEditorImageStyle(editor);
    timing.projectionUs=elapsed(stage);
    // An acknowledged structural edit can remove the last target. Publish the
    // empty scope for the close handoff before retiring its document.
    const bool drainingClose=objectEditorWindow_ && objectEditorWindow_->closePending();
    if (!drainingClose && editor.at("transformRows").empty() && editor.at("rows").empty() &&
        editor.value("emptyView",std::string{}).empty() && !editor.value("canReorder",false)) {
        resetObjectEditor(); return;
    }
    ensureObjectEditorWindow();
    stage=EditorClock::now();
    // Attachment authorizes commands and is retired during selection handoff.
    // The gallery view can remain open while the new target is being published.
    const bool galleryVisible=objectEditorGallery_ && objectEditorGallery_->viewOpen &&
        std::ranges::any_of(editor.at("rows"),[&](const auto& row) {
            return objectEditorRowMatches(row,"image.path",objectEditorGallery_->target) &&
                row.value("imageGalleryAvailable",false);
        });
    const bool formPreviewVisible=!galleryVisible;
    objectEditorFormPreviewDeferred_=!formPreviewVisible;
    std::array<bool,3> hasPreview{};
    if (formPreviewVisible) {
        for (auto& row:editor["rows"]) if (row.value("field",std::string{})=="image.path" && !row.value("mixed",false)) {
            const auto target=row.value("target",std::string{});
            const auto targetIndex=objectEditorTargetIndex(target);
            auto& thumbnail=objectEditorPreviews_.at(targetIndex);
            auto previewIds=objectEditorPreviewTargets(*userEditBindings_,row);
            if (const auto* preview=objectEditorPreviewObject(sceneManager_,previewIds)) {
                const auto& image=preview->basic.image->image;
                row["preview"]=thumbnail.get(image);
                row["previewToken"]=thumbnail.token();
                const bool shown=!row["preview"].get_ref<const std::string&>().empty();
                row["previewAnimated"]=image && image->animated() && shown &&
                    std::all_of(previewIds.begin(),previewIds.end(),[&](ObjectId id) {
                        const auto* object=sceneManager_.find(id);
                        return object && object->basic.image && object->basic.image->image==image;
                    });
                hasPreview[targetIndex]=bool(image);
            }
        }
        for (std::size_t i=0;i<hasPreview.size();++i)
            if (!hasPreview[i]) objectEditorPreviews_[i].clear();
    }
    timing.thumbnailUs=elapsed(stage);
    stage=EditorClock::now();
    nlohmann::json model={{"settings",appSettings_},{"objectEditor",std::move(editor)},
        {"scene",{{"sceneId",workspaceSceneId_},{"epoch",stateWireUnsigned(workspaceEpoch_)},{"generation",stateWireUnsigned(workspaceGeneration_)}}}};
    model["settings"]["resolvedLanguage"]=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_KOREAN?"ko-KR":"en-US";
#if WALLPAPER_HUD_STUDIO
    model["settings"][objectEditorGalleryFavoritesField]=effectiveObjectEditorGalleryFavorites(environmentQueue_,appSettings_);
#endif
    decorateInteractiveUserEdit(model);
    if (!present && model==objectEditorLastModel_ && objectEditorWindow_->isOpen()) return;
    objectEditorLastModel_=model;
    objectEditorWindow_->update(std::move(model));
    if (present && !objectEditorWindow_->open(workspaceSceneId_,placement.has_value(),appSettings_,placement)) {
        resetObjectEditor(); objectEditorSuppressed_=true;
        objectEditorSuppressedIds_=selectionManager_.ids();
        return;
    }
    objectEditorPublishedGeneration_=sceneHistory_.acceptedGeneration();
    timing.windowUs=elapsed(stage);
}

bool Probe::objectEditorCommand(nlohmann::json command) {
    using nlohmann::json;
    const auto action=command.value("action",std::string{});
    if (!action.starts_with("objectEditor.")) return false;
    if (action=="objectEditor.placementSettled") {
        const auto interaction=command.value("interactionId",std::string{});
        const auto client=command.value("clientId",std::string{});
        if (!client.empty() && client.size()<=128 && validRequestIdentity(interaction) && objectEditorInputCurrent(command))
            finishOffscreenPlacement(json::array({client,interaction}).dump(),command.value("canceled",false));
        return true;
    }
    if (action=="objectEditor.escape") {
        const auto window=objectEditorWindow_?objectEditorWindow_->handle():nullptr;
        if (editMode_ && objectEditorVisible() && GetForegroundWindow()==window && !objectEditorSession_.empty() &&
            command.value("session",std::string{})==objectEditorSession_ &&
            command.value("targetVersion",std::string{})==std::to_string(objectEditorVersion_) &&
            command.value("sceneId",std::string{})==workspaceSceneId_ && command.contains("targetEpoch") &&
            stateUnsigned(command.at("targetEpoch"))==workspaceEpoch_) handleEditModeEscape();
        return true;
    }
    if (objectEditorSectionClipboardCommand(command,action)) return true;
    if (objectEditorAppPickerCommand(command,action)) return true;
    if (objectEditorGalleryCommand(command,action)) return true;
    if ((action=="objectEditor.previewFrame" && command.contains("imageStyleToken")) || action=="objectEditor.previewClose")
        return objectEditorComposedPreviewCommand(command);
    if (action=="objectEditor.previewFrame") {
        json reply={{"kind","objectEditorPreviewFrame"},{"status","unavailable"}};
        for (const auto* key:{"requestId","session","targetVersion","previewToken"}) {
            const auto found=command.find(key);
            if (found==command.end() || !found->is_string() || found->get_ref<const std::string&>().size()>128) return true;
            reply[key]=*found;
        }
        try {
            const auto target=command.value("target",std::string{});
            auto& thumbnail=objectEditorPreviews_.at(objectEditorTargetIndex(target));
            if (!target.empty()) reply["target"]=target;
            const auto window=objectEditorWindow_?objectEditorWindow_->handle():nullptr;
            if (!window || !IsWindowVisible(window) || IsIconic(window)) return true;
            const auto elapsed=command.at("elapsedMs").get<double>();
            if (!std::isfinite(elapsed) || elapsed<0 || !objectEditorInputCurrent(command) || objectEditorPending_ ||
                command.at("previewToken")!=thumbnail.token()) throw E_INVALIDARG;
            const auto& published=objectEditorLastModel_.at("objectEditor").at("rows");
            const auto row=std::find_if(published.begin(),published.end(),[&](const json& entry) {
                return objectEditorRowMatches(entry,"image.path",target) && entry.value("previewAnimated",false) &&
                    entry.value("previewToken",std::string{})==thumbnail.token();
            });
            if (row==published.end()) throw E_INVALIDARG;
            std::shared_ptr<const DecodedImage> image;
            const auto previewIds=objectEditorPreviewTargets(*userEditBindings_,*row);
            if (previewIds.empty()) throw E_INVALIDARG;
            for (const auto id:previewIds) {
                const auto* object=sceneManager_.find(id);
                if (!object || !object->basic.image || !thumbnail.matches(object->basic.image->image)) throw E_INVALIDARG;
                image=object->basic.image->image;
            }
            if (!image || !image->animated()) throw E_INVALIDARG;
            Playback playback; playback.advance(elapsed,image->durationMs,image->loopCount);
            const auto frame=playback.frame(image->frameEndsMs);
            reply["frame"]=frame; reply["finished"]=playback.finished;
            bool unchanged=false;
            if (command.contains("previousFrame")) {
                if (!command["previousFrame"].is_number_integer()) throw E_INVALIDARG;
                const auto previous=command["previousFrame"].get<std::int64_t>();
                if (previous<0 || static_cast<std::uint64_t>(previous)>=image->frames.size()) throw E_INVALIDARG;
                unchanged=static_cast<std::size_t>(previous)==frame;
            }
            if (!unchanged) {
                const auto& data=thumbnail.frame(frame);
                if (data.empty()) throw E_FAIL;
                reply["source"]=data;
            }
            reply["status"]="ok";
        } catch (...) { reply["status"]="unavailable"; }
        if (objectEditorWindow_) objectEditorWindow_->postEvent(std::move(reply));
        return true;
    }
    if (action=="objectEditor.closed" || action=="objectEditor.presentationFailed") {
        if (!editMode_ || objectEditorSession_.empty() ||
            command.value("session",std::string{})!=objectEditorSession_ ||
            command.value("targetVersion",std::string{})!=std::to_string(objectEditorVersion_)) return true;
        if (action=="objectEditor.closed") {
            setEditMode(false);
            return true;
        }
        resetObjectEditor(); objectEditorSuppressed_=true;
        objectEditorSuppressedIds_=selectionManager_.ids();
        if (imageScalePreview_.pending()) synchronizeScene(SceneSync::Full,ImageVisualRefresh{});
        return true;
    }
    if (action=="objectEditor.closeReady" || action=="objectEditor.closeCanceled") {
        const auto token=command.value("closeToken",std::string{});
        const auto session=command.value("session",std::string{});
        const auto version=command.value("targetVersion",std::string{});
        if (!objectEditorWindow_ || token.empty()) return true;
        const bool currentScene=editMode_ && !closing_ && !closeRequested_ && !session.empty() &&
            session==objectEditorSession_ &&
            command.value("sceneId",std::string{})==workspaceSceneId_ && command.contains("targetEpoch") &&
            stateUnsigned(command.at("targetEpoch"))==workspaceEpoch_;
        const auto currentVersion=std::to_string(objectEditorVersion_);
        const bool close=currentScene && version==currentVersion && !pendingEditModeCutPlacement_ && action=="objectEditor.closeReady";
        const bool retry=currentScene && !pendingEditModeCutPlacement_ && !objectEditorPending_ && !objectEditorWaitingForBindings_ &&
            action=="objectEditor.closeCanceled" && command.value("retryForTargetVersion",std::string{})==currentVersion;
        // UserClosed exits edit mode through its normal immediate-save path.
        if (objectEditorWindow_->finishClose(token,session,version,close) && retry)
            objectEditorWindow_->requestClose();
        return true;
    }
    if (action=="objectEditor.selectionReady") {
        const bool current=command.value("session",std::string{})==objectEditorSession_ &&
            command.value("targetVersion",std::string{})==std::to_string(objectEditorVersion_) &&
            objectEditorPending_ && !objectEditorWaitingForBindings_ &&
            (!objectEditorWindow_ || !objectEditorWindow_->closePending()) &&
            command.value("pendingVersion",std::string{})==std::to_string(objectEditorPendingVersion_);
        try { HUD_LOG_EVENT(LogLevel::Info,"object_editor","selection_ready_received",
            {{"current",current},{"pending",objectEditorPending_},{"pendingVersion",objectEditorPendingVersion_},
                {"requestedVersion",command.value("pendingVersion",std::string{})}}); } catch (...) {}
        if (!current) return true;
        auto next=objectEditorDisplayIds();
        if (next!=objectEditorPendingIds_) {refreshObjectEditor(true);return true;}
        clearObjectEditorAppPicker();
        objectEditorComposedPreview_.reset();
        clearObjectEditorImageStylePreview();
        clearObjectEditorRotationPreview();
        detachObjectEditorGallery();
        objectEditorGroupMembers_=false;
        objectEditorIds_=std::move(next); objectEditorPending_=false;objectEditorPendingIds_.clear();++objectEditorVersion_;
        if (objectEditorIds_.empty()) resetObjectEditor(); else refreshObjectEditor(true);
        return true;
    }
    if (action=="objectEditor.retrySave") {
        if (objectEditorInputCurrent(command)) {
            sceneHistory_.retryInteractiveSave(GetTickCount64());queueInteractiveSave(true);refreshObjectEditor(true);
        }
        return true;
    }
    const bool resetAdjustment=action=="objectEditor.galleryOffsetReset";
    if (action!="objectEditor.set" && action!="objectEditor.pickFile" && action!="objectEditor.galleryApply" &&
        action!="objectEditor.pickTarget" && action!="objectEditor.createItem" &&
        action!="objectEditor.addComponent" && action!="objectEditor.reorder" && action!="objectEditor.history" &&
        action!="objectEditor.resetSize" && action!="objectEditor.goBack" &&
        action!="objectEditor.openGroupMembers" && action!="objectEditor.closeGroupMembers" &&
        action!="objectEditor.galleryOffsetSet" && !resetAdjustment) return true;
    const auto client=command.value("clientId",std::string{}),field=command.value("field",std::string{});
    const auto target=command.value("target",std::string{});
    const auto targetIndex=objectEditorTargetIndex(target);
    if (command.contains("target") && target.empty()) throw E_INVALIDARG;
    const auto sequence=stateUnsigned(command.at("sequence"));
    if (client.empty() || client.size()>128 || field.empty() || field.size()>128 || field.find('/')!=field.npos || !sequence)
        throw E_INVALIDARG;
    const bool countX=field=="objectGroup.countX",countY=field=="objectGroup.countY";
    const bool spacingX=field=="objectGroup.spaceX",spacingY=field=="objectGroup.spaceY";
    const bool groupGridInput=countX || countY || spacingX || spacingY;
    const auto countGesture=command.value("groupCountGesture",std::string{});
    std::string countGestureOwner;
    if (command.contains("groupCountGesture")) {
        if (action!="objectEditor.set" || (!countX && !countY) ||
            (countGesture!="preview" && countGesture!="commit" && countGesture!="cancel")) throw E_INVALIDARG;
        const auto& interaction=command.at("interactionId").get_ref<const std::string&>();
        if (!validRequestIdentity(interaction)) throw E_INVALIDARG;
        countGestureOwner=json::array({client,field,command.at("session"),command.at("targetVersion"),interaction}).dump();
    }
    const bool transientCount=countGesture=="preview" || countGesture=="cancel";
    const auto rotationGesture=command.value("rotationGesture",std::string{});
    if (command.contains("rotationGesture") &&
        (action!="objectEditor.set" || field!="object.rotation" ||
            (rotationGesture!="preview" && rotationGesture!="commit" && rotationGesture!="cancel") ||
            !validRequestIdentity(command.at("interactionId").get_ref<const std::string&>()))) throw E_INVALIDARG;
    const bool transientRotation=rotationGesture=="preview" || rotationGesture=="cancel";
    const bool imageStyleEdit=field.starts_with("image.shadow.") || field.starts_with("image.outline.") || field.starts_with("image.colorFill.") ||
        field==imageNineSliceBorderDensityField;
    const bool groupTargetTransform=command.value("groupTargetTransform",false);
    const bool itemPosition=target=="item" && (field=="object.x" || field=="object.y");
    if (groupTargetTransform && (action!="objectEditor.set" || (field!="object.rotation" && field!="object.scale" && !itemPosition)))
        throw E_INVALIDARG;
    auto controlId=target.empty()?field:target+"/"+field;
    if (groupTargetTransform) controlId="group-target/"+controlId;
    const InteractiveKey key{client,"@object-editor",controlId};
    const auto rotationOwner=rotationGesture.empty()?std::string{}:
        json::array({client,controlId,command.at("session"),command.at("targetVersion"),command.at("interactionId")}).dump();
    const auto ownsRotationPreview=[&] {
        return objectEditorRotationPreview_ && objectEditorRotationPreview_->owner==rotationOwner;
    };
    bool repaintRotation=false;
    const auto paintAcceptedRotation=[&] {
        if (std::exchange(repaintRotation,false))
            try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
    };
    const auto publishFieldReceipt=[&] {
        if (!userEditBindings_) { refreshObjectEditor(true); return; }
        dirtyInteractiveAcks_.insert(key);
        updateInteractiveUserEdit(json::array(),false,false);
    };
    const auto clearCountGesture=[&] {
        if (objectGroupCountPreview_ && objectGroupCountPreview_->owner==countGestureOwner)
            clearObjectGroupCountPreview();
    };
    const auto old=interactiveStreams_.find(key);
    if (old!=interactiveStreams_.end() && sequence<=old->second.sequence) {
        if (transientCount || transientRotation || imageStyleEdit) publishFieldReceipt(); else refreshObjectEditor(true);
        return true;
    }
    if (old==interactiveStreams_.end() && interactiveStreams_.size()>=4096) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    auto& stream=interactiveStreams_[key];stream.sequence=sequence;
    stream.ack={{"clientId",client},{"field",field},{"sequence",stateWireUnsigned(sequence)},
        {"session",command.value("session",std::string{})},{"targetVersion",command.value("targetVersion",std::string{})},
        {"requestId",command.at("requestId")}};
    if (!target.empty()) stream.ack["target"]=target;
    if (groupTargetTransform) stream.ack["groupTargetTransform"]=true;
    const char* galleryApplyStage="editor_context";
    bool terminalImageStyleCommand=false;
    const auto settle=[&](HRESULT hr,const char* message,bool canceled=false,bool restoreValue=false) {
        const auto found=interactiveStreams_.find(key);if(found==interactiveStreams_.end() || found->second.sequence!=sequence)return;
        found->second.ack["status"]=canceled?"canceled":"rejected";
        if (restoreValue) found->second.ack["restoreValue"]=true;
        else found->second.ack["error"]=message;
        found->second.ack["hresult"]=static_cast<std::int32_t>(hr);
        if (!canceled && action=="objectEditor.galleryApply") logObjectEditorGalleryApplyFailure(command,galleryApplyStage,hr);
        if (countGesture=="commit" || countGesture=="cancel") clearCountGesture();
        if (terminalImageStyleCommand && objectEditorImageStylePreview_ &&
            objectEditorImageStylePreview_->owner==objectEditorImageStyleOwner(command))
            clearObjectEditorImageStylePreview();
        if (ownsRotationPreview()) clearObjectEditorRotationPreview();
        paintAcceptedRotation();
        if (transientCount || transientRotation || imageStyleEdit) publishFieldReceipt(); else refreshObjectEditor(true);
    };
    const auto restoreOption=[&](HRESULT hr) { settle(hr,"",false,true); };
    const auto current=[&] {
        const auto found=interactiveStreams_.find(key);
        return found!=interactiveStreams_.end() && found->second.sequence==sequence && objectEditorInputCurrent(command);
    };
    if (!current() || (rotationGesture=="preview" && objectEditorPending_)) {settle(E_ACCESSDENIED,"편집 대상이 변경되었습니다.");return true;}
    if (!stateWritable_ || loading_ || sceneHistory_.editBarrier() || sceneHistory_.hasPreview() ||
        librarySceneBusy()) {settle(HRESULT_FROM_WIN32(ERROR_BUSY),"현재 작업이 끝난 뒤 다시 편집하세요.");return true;}
    command["editorAcceptedIds"]=json::array();
    for (const auto id:objectEditorIds_) command["editorAcceptedIds"].push_back(stateWireUnsigned(id));
    command["editorGroupMembers"]=objectEditorGroupMembers_;
    command.erase("placementInteraction");
    const auto placementId=command.value("interactionId",std::string{});
    if (action=="objectEditor.set" && validRequestIdentity(placementId))
        command["placementInteraction"]=json::array({client,placementId}).dump();
    const auto historyInteraction=[&] {
        return objectEditorSession_+"/"+std::to_string(objectEditorVersion_)+"/"+
            command.value("interactionId",command.at("requestId").get<std::string>());
    };
    const auto prepareLocalEdit=[&] {
        command.erase("targets");
        command["instanceId"]="@object-editor";
        command["controlId"]=controlId;
        command["interactionId"]=historyInteraction();
    };
    const auto applyLocalEdit=[&](UserEditPatch patch) {
        prepareLocalEdit();
        return applyInteractiveUserEdit(std::move(patch),command);
    };
    const auto applyStructuralEdit=[&](edit_mode::SceneChange change,const json& value,const char* error) {
        if (FAILED(change.code)) throw change.code;
        change.historyInteraction=historyInteraction();
        const auto complete=[this,key,sequence,value,error,owner=countGestureOwner](HRESULT code) {
            const auto found=interactiveStreams_.find(key);
            if (found==interactiveStreams_.end() || found->second.sequence!=sequence) return;
            if (!owner.empty() && objectGroupCountPreview_ && objectGroupCountPreview_->owner==owner) {
                const bool displayed=objectGroupCountPreview_->epoch==workspaceEpoch_ &&
                    objectGroupCountPreview_->generation==workspaceGeneration_;
                clearObjectGroupCountPreview(displayed);
            }
            auto& ack=found->second.ack;
            if (SUCCEEDED(code)) {
                ack["status"]="applied";
                ack["value"]=value;
                ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
            } else {
                ack["status"]=code==HRESULT_FROM_WIN32(ERROR_CANCELLED)?"canceled":"rejected";
                ack["error"]=error;
                ack["hresult"]=static_cast<std::int32_t>(code);
            }
            refreshObjectEditor(true);
        };
        change.completion=complete;
        stream.ack["status"]="processing";
        const auto code=prepareEditModeChange(std::move(change));
        if (FAILED(code) || !pendingEditModeChange_) complete(code);
        else refreshObjectEditor(true);
    };
    try {
        if (action=="objectEditor.openGroupMembers" || action=="objectEditor.closeGroupMembers") {
            const bool open=action=="objectEditor.openGroupMembers";
            if (field!=(open?"@openGroupMembers":"@closeGroupMembers") || !target.empty() || objectEditorPending_ ||
                selectionManager_.ids()!=objectEditorIds_ || command.at("selectionIds")!=command.at("editorAcceptedIds") ||
                open==objectEditorGroupMembers_) throw E_ACCESSDENIED;
            if (open) {
                const auto& snapshot=*sceneHistory_.acceptedSnapshot();
                const auto selection=resolveObjectEditorSelection(*userEditBindings_,snapshot,objectEditorIds_,true);
                if (objectEditorIds_.size()<2 || !selection.valid || !selection.allGroups || selection.displayIds.empty())
                    throw E_ACCESSDENIED;
            }
            endCanvasTransformPreview();
            clearObjectEditorAppPicker();
            clearObjectEditorImageStylePreview();
            clearObjectEditorRotationPreview();
            detachObjectEditorGallery();
            objectEditorComposedPreview_.reset();
            objectEditorGroupMembers_=open;
            ++objectEditorVersion_;
            stream.ack["status"]="applied";
            refreshObjectEditor(true);
            return true;
        }
        if (imageStyleEdit) {
            const auto phase=command.value("imageStyleGesture",std::string{});
            const auto interaction=command.value("interactionId",std::string{});
            const auto token=command.value("imageStyleToken",std::string{});
            if (action!="objectEditor.set" || !validRequestIdentity(interaction) || !validRequestIdentity(token) ||
                (phase!="preview" && phase!="commit" && phase!="cancel") || command.value("resetResourceOverride",false))
                throw E_INVALIDARG;
            command.erase("targets");
            command["instanceId"]="@object-editor";
            command["controlId"]=controlId;
            command["interactionId"]=historyInteraction();
            terminalImageStyleCommand=phase!="preview";
            const auto code=applyObjectEditorImageStyleCommand(command);
            if (FAILED(code)) settle(code,"이미지 상세 설정을 적용하지 못했습니다.");
            return true;
        }
        if (command.contains("imageStyleGesture") || command.contains("imageStyleToken")) throw E_INVALIDARG;
        if (action=="objectEditor.set" && isGalleryAdjustmentField(field)) throw E_ACCESSDENIED;
        if (action=="objectEditor.goBack") {
            if (field!="@goBack" || !target.empty() || objectEditorPending_ ||
                selectionManager_.ids()!=objectEditorIds_) throw E_ACCESSDENIED;
            const auto& selection=command.at("selectionIds");
            if (!selection.is_array() || selection.size()!=objectEditorIds_.size() ||
                !std::equal(selection.begin(),selection.end(),objectEditorIds_.begin(),
                    [](const json& wire,ObjectId id){return stateUnsigned(wire)==id;})) throw E_ACCESSDENIED;
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            auto parent=objectEditorParentSelection(*userEditBindings_,snapshot,sceneManager_.graph(),objectEditorIds_,
                [this](ObjectId id){return editExposed(id);});
            if (!parent || command.at("returnTarget")!=parent->model()) throw E_ACCESSDENIED;
            const auto anchor=hasSelection() && parent->ids.contains(selected().id)?selected().id:*parent->ids.begin();
            stream.ack["status"]="applied";
            changeSelection(std::move(parent->ids),anchor,true,true,true,MultiSelectionIds::ExactExposed);
            return true;
        }
        if (objectEditorIds_.size()>1 && (groupGridInput || field=="objectGroup.prefabType")) {
            const bool selectionCurrent=objectEditorPending_?
                groupGridInput && objectEditorPendingIds_==objectEditorDisplayIds():selectionManager_.ids()==objectEditorIds_;
            if (action!="objectEditor.set" || !target.empty() || objectEditorGroupMembers_ || !selectionCurrent ||
                !editModeChangeReady() || transientCount || command.at("selectionIds")!=command.at("editorAcceptedIds"))
                throw E_ACCESSDENIED;
            if (stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_)
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            const auto& value=command.at("value");
            applyStructuralEdit(planObjectEditorCommonGroupEdit(field,value),value,"객체 묶음 변경을 적용하지 못했습니다.");
            return true;
        }
        if (field=="object.prefabType" || field=="objectGroup.prefabType") {
            if (action!="objectEditor.set" || !target.empty() || objectEditorPending_ || objectEditorIds_.size()!=1 ||
                selectionManager_.ids()!=objectEditorIds_ || !editModeChangeReady()) throw E_ACCESSDENIED;
            const auto id=*objectEditorIds_.begin();
            const auto& selection=command.at("selectionIds");
            if (!selection.is_array() || selection.size()!=1 || stateUnsigned(selection.front())!=id) throw E_ACCESSDENIED;
            if (stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_)
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            const auto& type=command.at("value").get_ref<const std::string&>();
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto english=objectEditorEnglish(appSettings_);
            const auto scope=editModeSceneScope();
            if (field=="objectGroup.prefabType") {
                const auto group=objectEditorPublicGroup(*userEditBindings_,snapshot,id);
                if (!group) throw E_ACCESSDENIED;
                const auto* recipe=editModeGroupMemberRecipe(*group->policy,*group->recipe->objectGroup,type);
                if (!recipe) throw E_ACCESSDENIED;
                if (type==group->group->publicPrefab->prefabId) {
                    applyStructuralEdit({S_OK},type,"대상 객체 유형을 변경하지 못했습니다.");
                    return true;
                }
                const auto& origin=snapshot.editModeEdits().objects.at(id);
                auto destination=edit_mode::preparePrefabConversionContent(*group->policy,*recipe,english);
                const auto changeTarget=edit_mode::ObjectOrigin{origin.instanceId,{group->policy->assetId,group->policy->revision,recipe->id}};
                auto gridSession=sceneHistory_.objectGroupSession();
                auto change=edit_mode::convertScenePrefab(workspaceSnapshot(),scope,id,changeTarget,std::move(destination),
                    {},{},true,SceneCandidateEncoding::DeferToCommit,&gridSession);
                if (change.candidate) change.groupSession=std::move(gridSession);
                applyStructuralEdit(std::move(change),type,"대상 객체 유형을 변경하지 못했습니다.");
            } else {
                const auto conversion=editModePrefabConversion(*userEditBindings_,snapshot,sceneManager_.graph(),id);
                if (!conversion) throw E_ACCESSDENIED;
                applyStructuralEdit(editModeConvertPrefab(workspaceSnapshot(),scope,id,*conversion,type,english),
                    type,"객체 유형을 변경하지 못했습니다.");
            }
            return true;
        }
        if (field.starts_with("objectGroup.")) {
            if (!groupGridInput) throw E_ACCESSDENIED;
            // Selection handoff drains numeric drafts from the displayed group.
            // Replacing the object type requires that group to be selected.
            const bool selectionCurrent=objectEditorPending_?
                groupGridInput && objectEditorPendingIds_==objectEditorDisplayIds():selectionManager_.ids()==objectEditorIds_;
            if (!target.empty() || objectEditorIds_.size()!=1 || !selectionCurrent || !editModeChangeReady() ||
                action!="objectEditor.set") throw E_ACCESSDENIED;
            const auto id=*objectEditorIds_.begin();
            const auto& selection=command.at("selectionIds");
            if (!selection.is_array() || selection.size()!=1 || stateUnsigned(selection.front())!=id)
                throw E_ACCESSDENIED;
            if (stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_)
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto group=objectEditorPublicGroup(*userEditBindings_,snapshot,id);
            if (!group) throw E_ACCESSDENIED;
            const auto& value=command.at("value");
            const auto integerValue=[&] {
                if (!value.is_number()) throw E_BOUNDS;
                const auto parsed=value.get<double>();
                if (!std::isfinite(parsed) || parsed!=std::trunc(parsed)) throw E_BOUNDS;
                return parsed;
            };
            const auto countValue=[](double parsed) {
                if (parsed<1 || parsed>stateLimits::objects) throw E_BOUNDS;
                return static_cast<unsigned>(parsed);
            };
            if (transientCount) {
                if (countGesture=="cancel") clearCountGesture();
                else {
                    if (objectEditorPending_) throw E_ACCESSDENIED;
                    const auto count=countValue(integerValue());
                    const auto code=previewObjectGroupCount(id,countX?count:group->group->countX,
                        countY?count:group->group->countY,countGestureOwner);
                    if (FAILED(code)) throw code;
                }
                stream.ack["status"]="applied";
                stream.ack["acceptedGeneration"]=stateWireUnsigned(snapshot.generation());
                publishFieldReceipt();
                return true;
            }
            const auto parsed=integerValue();
            if (spacingX || spacingY) {
                const auto& graph=sceneManager_.graph();
                auto patch=planPublicObjectGroupSpacingPatch(snapshot,graph,id,
                    spacingX?parsed:group->group->spaceX,spacingY?parsed:group->group->spaceY);
                if (patch) {
                    std::vector<ObjectId> targets;
                    std::map<ObjectId,const SavedObject*> replacements;
                    for (const auto& object:patch->objects) {
                        targets.push_back(object.id);
                        replacements.emplace(object.id,&object);
                    }
                    const auto world=resolveTransformPaths(graph,targets,[&](ObjectId targetId,const Object*) -> std::optional<Object> {
                        if (const auto found=replacements.find(targetId);found!=replacements.end()) return found->second->transform;
                        if (const auto* object=snapshot.object(targetId)) return object->transform;
                        return std::nullopt;
                    });
                    if (!world) throw E_BOUNDS;
                    try { validateAffectedSceneTransformPaths(snapshot,graph,*world,patch->objects); }
                    catch (HRESULT hr) { if (hr!=E_INVALIDARG) throw; throw E_BOUNDS; }
                    if (patch->objects.empty()) {
                        stream.ack["status"]="applied";
                        stream.ack["value"]=value;
                        stream.ack["acceptedGeneration"]=stateWireUnsigned(snapshot.generation());
                        refreshObjectEditor(true);
                    } else {
                        patch->value=value;
                        const auto code=applyLocalEdit(std::move(*patch));
                        if (FAILED(code)) settle(code,"객체 묶음 변경을 적용하지 못했습니다.");
                    }
                    return true;
                }
            }
            auto candidate=workspaceSnapshot();
            const auto root=std::ranges::find(candidate.objects,id,&SavedObject::id);
            if (root==candidate.objects.end() || !root->custom.objectGroup || !root->custom.objectGroup->publicPrefab)
                throw E_ACCESSDENIED;
            auto& settings=*root->custom.objectGroup;
            const bool countChanges=(countX && countValue(parsed)!=settings.countX) ||
                (countY && countValue(parsed)!=settings.countY);
            if (countChanges) if (const auto origins=objectEditorVerifiedGroupOriginAdditions(*userEditBindings_,snapshot,id); !origins.empty()) {
                const auto* accepted=sceneHistory_.acceptedState();
                if (!accepted || candidate.sceneId!=accepted->sceneId || candidate.generation!=accepted->generation ||
                    candidate.libraryMetadata!=accepted->libraryMetadata) throw E_ACCESSDENIED;
                addPublicObjectGroupCandidateOrigins(candidate,origins);
            }
            std::set<ObjectId> affected{id};
            auto gridSession=sceneHistory_.objectGroupSession();
            PublicObjectGroupChange edit;
            {
                if (countX)
                    edit=resizePublicObjectGroup(candidate,id,countValue(parsed),settings.countY,
                        settings.spaceX,settings.spaceY,&gridSession);
                else if (countY)
                    edit=resizePublicObjectGroup(candidate,id,settings.countX,countValue(parsed),
                        settings.spaceX,settings.spaceY,&gridSession);
                else if (spacingX)
                    edit=resizePublicObjectGroup(candidate,id,settings.countX,settings.countY,parsed,settings.spaceY,&gridSession);
                else if (spacingY)
                    edit=resizePublicObjectGroup(candidate,id,settings.countX,settings.countY,settings.spaceX,parsed,&gridSession);
                else throw E_ACCESSDENIED;
            }
            const auto* before=sceneHistory_.acceptedState();
            if (!before) throw E_ACCESSDENIED;
            reconcilePublicObjectGroupStructure(*before,candidate,id,edit);
            edit.includeAffected(affected);
            edit_mode::scene_detail::prepareWithMembers(candidate);
            edit_mode::SceneChange change{S_OK,std::move(candidate),std::move(affected)};
            change.groupSession=std::move(gridSession);
            applyStructuralEdit(std::move(change),value,"객체 묶음 변경을 적용하지 못했습니다.");
            return true;
        }
        if (field==slotItemSizeLinkedField) {
            if (action!="objectEditor.set" || target!="item" || objectEditorIds_.size()!=1 ||
                !command.at("value").is_boolean()) throw E_INVALIDARG;
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto slotId=objectEditorDefaultsTarget(*userEditBindings_,snapshot,*objectEditorIds_.begin());
            const auto itemId=objectEditorSlotItem(snapshot,objectEditorContentSlot(snapshot,slotId));
            if (!itemId) throw E_ACCESSDENIED;
            const bool enable=command.at("value").get<bool>();
            prepareLocalEdit();
            const auto code=applySlotItemSizeLinkEdit(slotId,*itemId,enable,command);
            if (code==E_ACCESSDENIED) {
                settle(E_ACCESSDENIED,"이 실행 객체와 슬롯 이미지를 함께 조절할 수 없습니다.");
                return true;
            }
            if (code==S_FALSE) {
                stream.ack["status"]="applied";
                stream.ack["value"]=enable;
                stream.ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
                refreshObjectEditor(true);
                return true;
            }
            if (FAILED(code)) settle(code,"슬롯 이미지 연동을 적용하지 못했습니다.");
            return true;
        }
        if (action=="objectEditor.galleryOffsetSet" || resetAdjustment) {
            const auto adjustment=editModeChangeReady()?objectEditorAdjustmentTarget(command,!resetAdjustment):std::nullopt;
            if (!adjustment) {settle(E_ACCESSDENIED,"이 이미지의 세부 조정을 변경할 수 없습니다.");return true;}
            if (resetAdjustment && field!="@resetImageAdjustment") throw E_INVALIDARG;
            const auto& editor=objectEditorLastModel_.at("objectEditor");
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto& imageKey=adjustment->imageKey;
            const auto digest=profile_detail::utf8(imageKey);
            const auto editableRow=[&](std::string_view name) {
                const auto* row=galleryAdjustmentRow(editor,name,target);
                return row && galleryAdjustmentAllowed(*userEditBindings_,snapshot,editor,*row,imageKey)?row:nullptr;
            };
            const auto saved=snapshot.imageVisuals().find(imageKey);
            const auto original=saved==snapshot.imageVisuals().end()?ImageVisualTransform{}:saved->second;
            auto visual=original;
            json value;
            if (resetAdjustment) {
                constexpr ImageVisualTransform defaults{};
                bool allowed=false;
                for (const auto& property:galleryAdjustmentFields) {
                    const auto* row=editableRow(property.name);
                    if (!row || !galleryAdjustmentCanReset(editor,*row,property)) continue;
                    visual.*(property.value)=defaults.*(property.value);
                    allowed=true;
                }
                if (!allowed) {settle(E_ACCESSDENIED,"초기화할 수 있는 이미지 조정값이 없습니다.");return true;}
                value=galleryAdjustmentValues(visual);
            } else {
                const auto property=std::ranges::find_if(galleryAdjustmentFields,[&](const auto& adjustment) {
                    return field==adjustment.name;
                });
                if (property==std::end(galleryAdjustmentFields)) throw E_INVALIDARG;
                const auto* row=editableRow(field);
                if (!row) {settle(E_ACCESSDENIED,"이 이미지의 세부 조정을 변경할 수 없습니다.");return true;}
                value=command.at("value");
                if (!value.is_number()) throw E_INVALIDARG;
                const auto number=value.get<double>();
                if (!galleryAdjustmentValueAllowed(*row,number)) throw E_INVALIDARG;
                visual.*(property->value)=number;
            }
            const bool finished=resetAdjustment || command.value("interactionFinished",true);
            if (visual==original) {
                if (finished && (field=="image.scale" || resetAdjustment) && imageScalePreview_.pending() &&
                    !synchronizeScene(SceneSync::Full,ImageVisualRefresh{})) {
                    settle(E_FAIL,"이미지 세부 조정을 표시하지 못했습니다.");return true;
                }
                stream.ack["status"]="applied";
                stream.ack["value"]=value;
                stream.ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
                dirtyInteractiveAcks_.insert(key);
                updateInteractiveUserEdit({},false,finished);
                return true;
            }
            if (!visual.valid()) throw E_INVALIDARG;
            UserEditPatch patch;
            patch.imageVisuals.emplace(snapshot.imageVisuals());
            patch.libraryMetadata=updateGalleryAdjustment(snapshot,*patch.imageVisuals,imageKey,adjustment->galleryKey,visual);
            patch.value=std::move(value);
            command.erase("targets");
            command["instanceId"]="@object-editor";
            command["controlId"]=controlId;
            command["interactionId"]=objectEditorSession_+"/"+std::to_string(objectEditorVersion_)+"/"+digest+"/"+
                command.value("interactionId",command.at("requestId").get<std::string>());
            if (const auto code=applyInteractiveUserEdit(std::move(patch),command);FAILED(code))
                settle(code,"이미지 세부 조정을 적용하지 못했습니다.");
            return true;
        }
        if (action=="objectEditor.history") {
            const auto direction=command.value("direction",std::string{});
            if (!target.empty() || field!="@history" || (direction!="undo" && direction!="redo") || objectEditorPending_)
                throw E_INVALIDARG;
            // Traversal cancels outstanding resource preparations. This receipt belongs to the traversal itself.
            stream.ack["status"]="processing";
            const auto galleryId=objectEditorGallery_?objectEditorGallery_->id:std::string{};
            const auto galleryTarget=objectEditorGallery_?objectEditorGallery_->target:std::string{};
            const auto redo=direction=="redo";
            // The final editor model includes this command's completion acknowledgement.
            const auto result=applySceneHistoryRequest(redo,false);
            if (FAILED(result.code)) {
                settle(result.code,libraryUtf8(result.message).c_str(),result.code==HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
                return true;
            }
            consumeProjectCompletion(result.receipt);
            for (auto& gesture:objectEditorSizeGestures_) gesture.reset();
            for (auto& basis:objectEditorSizeBases_) basis.states.clear();
            if (const auto found=interactiveStreams_.find(key);found!=interactiveStreams_.end() && found->second.sequence==sequence) {
                found->second.ack["status"]="applied";
                found->second.ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
            }
            refreshObjectEditor(true);
            if (!galleryId.empty()) try {
                command["galleryId"]=galleryId;
                if (!galleryTarget.empty()) command["target"]=galleryTarget;
                if (objectEditorGalleryCurrent(command,false)) {
                    json event={{"kind","objectEditorGallerySelection"},{"galleryId",galleryId}};
                    if (const auto& catalog=objectEditorGallery_->catalog) {
                        const auto& snapshot=*sceneHistory_.acceptedSnapshot();
                        const auto& rows=objectEditorLastModel_.at("objectEditor").at("rows");
                        const auto row=std::ranges::find_if(rows,[&](const json& value){
                            return objectEditorRowMatches(value,"image.path",galleryTarget) && objectEditorGalleryAvailable(value);
                        });
                        std::optional<std::string> selected;
                        if (row!=rows.end() && !row->value("mixed",false)) {
                            const auto targets=objectEditorPreviewTargets(*userEditBindings_,*row);
                            const auto* object=targets.empty()?nullptr:snapshot.object(targets.front());
                            if (object && object->basic.image && !object->basic.image->path.empty())
                                selected=objectEditorGalleryEntry(*catalog,snapshot,*userEditBindings_,object->id,object->basic.image->path);
                        }
                        event["currentEntryId"]=selected.value_or(std::string{});
                    }
                    objectEditorWindow_->postEvent(std::move(event));
                }
            } catch (...) {}
            return true;
        }
        command.erase("sourceImage");
        const bool resetSize=action=="objectEditor.resetSize";
        const bool sizePercent=field==objectEditorSizePercentField;
        const bool sizeRatio=field==objectEditorSizeRatioField;
        const bool pairedSize=resetSize || sizePercent || sizeRatio;
        const auto transform=std::ranges::find_if(objectEditorTransformFields,
            [&](const auto& entry){return field==entry.field;});
        if (pairedSize || transform!=std::end(objectEditorTransformFields)) {
            if (objectEditorCanvasCommit_ && objectEditorCanvasCommit_->first==workspaceEpoch_ &&
                command.contains("canvasBaseGeneration") &&
                stateUnsigned(command.at("canvasBaseGeneration"))<objectEditorCanvasCommit_->second) {
                restoreOption(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                return true;
            }
            const auto& selection=command.at("selectionIds");
            const auto& published=objectEditorLastModel_.at("objectEditor");
            const bool scoped=published.value("slotEditor",false);
            const bool group=published.contains("objectGroupPrefab");
            const bool sizeEdit=pairedSize || sceneTransformSizeField(transform->property);
            if (groupTargetTransform && (!group || !std::ranges::any_of(published.at("groupTargetTransformRows"),
                [&](const auto& row) {
                    return objectEditorRowMatches(row,field,target) && !row.value("disabled",false);
                }))) throw E_ACCESSDENIED;
            const bool defaultsTransform=group && (sizeEdit || groupTargetTransform);
            if (group && !defaultsTransform) {
                if (!target.empty()) throw E_ACCESSDENIED;
            } else if (scoped==target.empty()) throw E_ACCESSDENIED;
            if ((resetSize ? field!="@resetSize" || objectEditorPending_ || selectionManager_.ids()!=objectEditorIds_
                           : action!="objectEditor.set") || !editModeChangeReady() || !selection.is_array() ||
                selection.size()!=objectEditorIds_.size() ||
                (target!="item" && !std::equal(selection.begin(),selection.end(),objectEditorIds_.begin(),
                    [](const json& wire,ObjectId id) {return stateUnsigned(wire)==id;}))) {
                settle(E_ACCESSDENIED,"편집 대상이 변경되었습니다.");return true;
            }
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto& graph=sceneManager_.graph();
            const auto targets=objectEditorTransformTargets(*userEditBindings_,snapshot,objectEditorIds_,target,
                pairedSize || defaultsTransform,objectEditorGroupMembers_);
            if ((objectEditorIds_.size()>1 || objectEditorGroupMembers_) && !resetSize &&
                !std::ranges::any_of(published.at("transformRows"),[&](const auto& row) {
                    return objectEditorRowMatches(row,field,target) && !row.value("disabled",false);
                })) throw E_ACCESSDENIED;
            if (!sizeEdit && transform->property==ProjectProperty::Scale &&
                (scoped || objectEditorIncludesPublicGroup(snapshot,targets))) throw E_ACCESSDENIED;
            if (targets.empty() || std::ranges::any_of(targets,[&](ObjectId id) {
                const auto* object=snapshot.object(id);
                return !object || (target=="item"?!objectEditorItemAllowed(*userEditBindings_,*object):
                    !userEditObjectExposed(*userEditBindings_,*object));
            })) {
                settle(E_ACCESSDENIED,"선택한 객체의 트랜스폼 값을 직접 바꿀 수 없습니다.");return true;
            }
            SceneTransformEditRequest request;
            request.resizeLinkedSlot=sizeEdit && target=="slot" && std::ranges::all_of(targets,[&](ObjectId id) {
                return objectEditorCanDriveSlotSize(*userEditBindings_,snapshot,graph,id,target);
            });
            const bool local=objectEditorUsesLocalItemTransform(snapshot,graph,targets,target);
            request.localSpace=defaultsTransform || local || (target=="item" && sizeEdit);
            auto& sizeGesture=objectEditorSizeGestures_.at(targetIndex);
            auto& basis=objectEditorSizeBases_.at(targetIndex);
            ObjectEditorSizeStates nextSizes;
            bool sizePreview=false,restoreSizeScale=false;
            std::optional<SceneObjectSize> requestedRatio;
            std::optional<double> requestedScale;
            if (pairedSize) {
                if (basis.sources.empty() || objectEditorSizeSources(*userEditBindings_,snapshot,graph,targets,target)!=basis.sources ||
                    command.value("sizeBasisToken",std::string{})!=std::to_string(basis.version))
                    throw E_ACCESSDENIED;
                const auto accepted=objectEditorSizes(snapshot,targets);
                basis.synchronize(accepted);
                nextSizes=basis.states;
            }
            if (sizeRatio) {
                const auto& value=command.at("value");
                if (!value.is_object() || !value.contains("width") || !value.contains("height") ||
                    !value.at("width").is_number() || !value.at("height").is_number()) {
                    restoreOption(E_INVALIDARG);return true;
                }
                const SceneObjectSize ratio{value.at("width").get<double>(),value.at("height").get<double>()};
                const auto validInput=[](double factor) {
                    return std::isfinite(factor) && factor>=0.01 &&
                        (factor==std::trunc(factor) || factor==std::round(factor*100)/100);
                };
                if (!validInput(ratio.first) || !validInput(ratio.second)) {restoreOption(E_INVALIDARG);return true;}
                requestedRatio=ratio;
            } else if (sizePercent) {
                const auto phase=command.value("sizeGesture",std::string{});
                const auto interactionId=command.value("interactionId",std::string{});
                if (interactionId.empty() || interactionId.size()>128 ||
                    (phase!="preview" && phase!="commit" && phase!="cancel")) throw E_INVALIDARG;
                const auto& value=command.at("value");
                if (!value.is_number()) throw E_INVALIDARG;
                const auto percent=value.get<double>();
                if (!std::isfinite(percent) || percent<0 || percent>objectEditorSizePercentMax ||
                    percent!=std::trunc(percent)) throw E_INVALIDARG;
                const auto interaction=client+"/"+interactionId;
                const auto accepted=objectEditorSizes(snapshot,targets);
                const auto linked=captureSceneSlotItemResizeBases(snapshot,graph,targets);
                const bool continuing=sizeGesture && sizeGesture->interaction==interaction &&
                    sizeGesture->targetVersion==objectEditorVersion_ && sizeGesture->basisVersion==basis.version;
                if (continuing && (sizeGesture->accepted!=accepted || sizeGesture->acceptedLinked!=linked))
                    throw E_ACCESSDENIED;
                sizePreview=phase=="preview";
                if (sizePreview && !continuing)
                    sizeGesture=ObjectEditorSizeGesture{interaction,objectEditorVersion_,basis.version,basis.states,accepted,linked,linked};
                if (continuing || sizePreview) request.linkedResizeBases=sizeGesture->originalLinked;
                if (phase!="cancel") requestedScale=percent/100;
                else restoreSizeScale=continuing;
            } else if (!resetSize) {
                const auto& value=command.at("value");
                if (!value.is_number()) {restoreOption(E_INVALIDARG);return true;}
                request.field=transform->property;
                request.value=value.get<double>();
                request.slotPositionPercent=sceneTransformPositionField(*request.field) &&
                    objectEditorPositionSlot(snapshot,graph,targets,target).has_value();
                const bool valid=request.slotPositionPercent?std::isfinite(request.value):
                    validSceneTransformInput(*request.field,request.value);
                if (!valid || (*request.field==ProjectProperty::Rotation && !validAngleInput(request.value))) {
                    restoreOption(E_INVALIDARG);return true;
                }
            }
            if (pairedSize) for (const auto& source:basis.sources) {
                auto& state=nextSizes.at(source.target);
                const auto* original=restoreSizeScale?&sizeGesture->original.at(source.target):nullptr;
                // Restore the exact rounded starting size unless ratio was edited during the gesture.
                if (resetSize) state={source.size,objectEditorNormalizedRatio(source.size),1.0};
                else if (original && original->ratio==state.ratio) state=*original;
                else if (requestedRatio || requestedScale || original) {
                    if (requestedRatio) state.ratio=*requestedRatio;
                    if (requestedScale) state.scale=*requestedScale;
                    if (original) state.scale=original->scale;
                    const auto size=resize_geometry::scaledSizeForAreaReference(source.size,state.ratio,state.scale);
                    if (!size) {
                        if (sizeRatio) {restoreOption(E_BOUNDS);return true;}
                        throw E_INVALIDARG;
                    }
                    state.size=*size;
                }
                request.sizes.emplace(source.target,state.size);
            }
            SceneTransformEditPlan plan;
            try { plan=planSceneTransformEdit(snapshot,graph,targets,request); }
            catch (HRESULT hr) {
                if (hr!=E_INVALIDARG || resetSize || sizePercent) throw;
                restoreOption(hr);return true;
            }
            if (transientRotation) {
                if (rotationGesture=="preview") {
                    const auto code=presentObjectEditorRotationPreview(rotationOwner,plan.objects);
                    if (FAILED(code)) {settle(code,"회전을 미리 표시하지 못했습니다.");return true;}
                } else if (ownsRotationPreview()) clearObjectEditorRotationPreview();
                stream.ack["status"]="applied";
                stream.ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
                publishFieldReceipt();
                return true;
            }
            if (rotationGesture=="commit" && ownsRotationPreview())
                repaintRotation=clearObjectEditorRotationPreview(false);
            if (sizePercent) plan.value=objectEditorCommonSizeValue(nextSizes,[](const auto& state) {return objectEditorSizePercent(state.scale);});
            auto& followerBasis=objectEditorSizeBases_.at(objectEditorTargetIndex(target=="slot"?"item":"slot"));
            std::optional<ObjectEditorSizeStates> nextFollowerSizes;
            if (sizeEdit && !target.empty()) for (const auto& source:followerBasis.sources) {
                if (targets.contains(source.target)) continue;
                const auto changed=std::ranges::find(plan.objects,source.target,&SavedObject::id);
                const auto previous=followerBasis.states.find(source.target);
                if (changed==plan.objects.end() || previous==followerBasis.states.end()) continue;
                const SceneObjectSize size{changed->transform.width,changed->transform.height};
                if (size==previous->second.size) continue;
                if (!nextFollowerSizes) nextFollowerSizes=followerBasis.states;
                auto& state=nextFollowerSizes->at(source.target);
                state.size=size;
                state.scale=resize_geometry::scaleForAreaReference(size,source.size);
            }
            // Publishing can project the accepted edit immediately. Stage the precise
            // ratio and scale so the projection does not infer them from rounded sizes.
            const auto applyWithSizeState=[&](auto apply) {
                const auto basisVersion=basis.version;
                const auto followerVersion=followerBasis.version;
                if (pairedSize) basis.states.swap(nextSizes);
                if (nextFollowerSizes) followerBasis.states.swap(*nextFollowerSizes);
                const auto restore=[&] {
                    if (pairedSize && basis.version==basisVersion) basis.states.swap(nextSizes);
                    if (nextFollowerSizes && followerBasis.version==followerVersion)
                        followerBasis.states.swap(*nextFollowerSizes);
                };
                HRESULT code;
                try { code=apply(); }
                catch (...) { restore();throw; }
                if (FAILED(code)) restore();
                return code;
            };
            const auto acceptSizeGesture=[&] {
                if ((sizePreview || sizeRatio) && sizeGesture) {
                    const auto& accepted=*sceneHistory_.acceptedSnapshot();
                    sizeGesture->accepted=objectEditorSizes(accepted,targets);
                    sizeGesture->acceptedLinked=captureSceneSlotItemResizeBases(accepted,sceneManager_.graph(),targets);
                } else if (sizeEdit) sizeGesture.reset();
            };
            if ((!plan.prepareScene || defaultsTransform) && !plan.objects.empty()) {
                UserEditPatch patch;
                patch.objects=std::move(plan.objects);
                patch.value=plan.value?json(*plan.value):json(nullptr);
                const auto code=applyWithSizeState([&] {return applyLocalEdit(std::move(patch));});
                if (FAILED(code)) settle(code,"트랜스폼 값을 적용하지 못했습니다.");
                else { repaintRotation=false;acceptSizeGesture(); }
                return true;
            }
            if (plan.prepareScene) {
                const std::vector<ObjectId> objects(targets.begin(),targets.end());
                auto candidate=workspaceSnapshot();
                std::map<ObjectId,SavedObject*> replacements;
                for (auto& object:plan.objects) replacements.emplace(object.id,&object);
                std::set<ObjectId> affected;
                for (auto& object:candidate.objects) if (const auto it=replacements.find(object.id);it!=replacements.end()) {
                    affected.insert(object.id);
                    object=std::move(*it->second);
                }
                if (affected.size()!=replacements.size()) throw E_INVALIDARG;
                edit_mode::SceneChange change{S_OK,std::move(candidate),std::move(affected)};
                change.historyInteraction=historyInteraction();
                const auto code=applyWithSizeState([&] {
                    return commitEditModeChange(std::move(change),{},SceneChangeSource::EditMode,LiveEditImages::Collect,&command);
                });
                if (FAILED(code)) {settle(code,"트랜스폼 값을 적용하지 못했습니다.");return true;}
                if (request.field) {
                    const auto& accepted=*sceneHistory_.acceptedSnapshot();
                    const auto world=readSceneTransformPaths(accepted,sceneManager_.graph(),objects);
                    if (!world) throw E_INVALIDARG;
                    plan.value=commonSceneTransformValue(objects,*world,*request.field,[&](ObjectId id) -> const Object& {
                        return accepted.object(id)->transform;
                    },local);
                }
                repaintRotation=false;
            } else if (pairedSize) basis.states=std::move(nextSizes);
            paintAcceptedRotation();
            acceptSizeGesture();
            if (const auto found=interactiveStreams_.find(key);found!=interactiveStreams_.end() && found->second.sequence==sequence) {
                found->second.ack["status"]="applied";
                found->second.ack["value"]=plan.value?json(*plan.value):json(nullptr);
                found->second.ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
            }
            refreshObjectEditor(true);
            return true;
        }
        if ((action=="objectEditor.createItem" || action=="objectEditor.addComponent" || action=="objectEditor.reorder") &&
            (!command.contains("expectedGeneration") || stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_ ||
             sceneHistory_.acceptedGeneration()!=workspaceGeneration_)) {
            settle(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"장면이 변경되었습니다. 현재 선택을 확인한 뒤 다시 시도하세요.");
            return true;
        }
        if (action=="objectEditor.addComponent") {
            const auto model=objectEditorModel(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),objectEditorIds_);
            if (!target.empty() || field!="@addComponent" || !model.contains("componentTargetId") || objectEditorPending_ ||
                selectionManager_.ids()!=objectEditorIds_ || !editModeChangeReady()) {
                settle(E_ACCESSDENIED,"대상이 변경되었습니다. 객체를 다시 선택하세요.");return true;
            }
            const auto id=stateUnsigned(model.at("componentTargetId"));
            const auto name=command.value("component",std::string{});
            const auto descriptor=std::ranges::find_if(componentDescriptors,[&](const auto& value) {return name==value.commandKey;});
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto* object=snapshot.object(id);
            if (!object || descriptor==componentDescriptors.end() || !canAttachObjectEditorComponent(id) ||
                !userEditBindings_->editorComponentsFor(id).contains(name) || !objectEditorComponentAddable(snapshot,*object,*descriptor)) {
                settle(E_ACCESSDENIED,"이 컴포넌트를 추가할 수 없습니다.");return true;
            }
            std::optional<std::int32_t> updateMs;
            if ((descriptor->type==ComponentType::Clock || descriptor->type==ComponentType::ClockText) &&
                object->transform.updateMs<=0) updateMs=1000;
            auto edit=editObjectComponent(workspaceSnapshot(),id,descriptor->type,ComponentOperation::Add,{},updateMs);
            if (FAILED(edit.code)) {
                settle(edit.code,"현재 객체에 컴포넌트를 추가할 수 없습니다.");return true;
            }
            const auto code=commitEditModeChange({edit.code,std::move(edit.candidate),{id}});
            if (FAILED(code)) {
                settle(code,"컴포넌트를 적용하지 못했습니다.");return true;
            }
            if (const auto found=interactiveStreams_.find(key);found!=interactiveStreams_.end() && found->second.sequence==sequence)
                found->second.ack["status"]="applied";
            refreshObjectEditor(true);
            return true;
        }
        if (action=="objectEditor.reorder") {
            const auto model=objectEditorModel(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),objectEditorIds_);
            if (!target.empty() || field!="@reorder" || !model.value("orderAvailable",false) || objectEditorPending_ ||
                selectionManager_.ids()!=objectEditorIds_) {
                settle(E_ACCESSDENIED,"선택한 객체의 표시 순서를 바꿀 수 없습니다.");return true;
            }
            const auto name=command.value("operation",std::string{});
            std::optional<ObjectReorderOperation> operation;
            if (name=="step-forward") operation=ObjectReorderOperation::Forward;
            else if (name=="to-front") operation=ObjectReorderOperation::Front;
            else if (name=="step-backward") operation=ObjectReorderOperation::Backward;
            else if (name=="to-back") operation=ObjectReorderOperation::Back;
            if (!operation) {settle(E_INVALIDARG,"유효한 표시 순서 변경 명령이 아닙니다.");return true;}
            const auto code=applyEditModeOrder(editModeSceneScope(),objectEditorIds_,*operation);
            if (FAILED(code)) {
                settle(code,"표시 순서를 바꾸지 못했습니다.");return true;
            }
            if (const auto found=interactiveStreams_.find(key);found!=interactiveStreams_.end() && found->second.sequence==sequence) {
                found->second.ack["status"]="applied";
                found->second.ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
            }
            publishFieldReceipt();
            return true;
        }
        if (action=="objectEditor.createItem") {
            const auto model=objectEditorModel(*userEditBindings_,*sceneHistory_.acceptedSnapshot(),objectEditorIds_);
            if (target=="slot" || field!="@createItem" || command.contains("withImage") ||
                !model.value("canCreateItem",false) || objectEditorIds_.size()!=1) {
                settle(E_ACCESSDENIED,"빈 슬롯 하나를 선택하세요.");return true;
            }
            command["instanceId"]="@object-editor";
            command["controlId"]=controlId;
            const auto complete=[this,key,sequence](HRESULT code) {
                const auto found=interactiveStreams_.find(key);
                if (found==interactiveStreams_.end() || found->second.sequence!=sequence) return;
                auto& ack=found->second.ack;
                if (SUCCEEDED(code)) ack["status"]="applied";
                else {
                    ack["status"]=code==HRESULT_FROM_WIN32(ERROR_CANCELLED)?"canceled":"rejected";
                    ack["error"]="실행 객체를 추가하지 못했습니다. 슬롯과 저장 상태를 확인하세요.";
                    ack["hresult"]=static_cast<std::int32_t>(code);
                }
                refreshObjectEditor(true);
            };
            stream.ack["status"]="processing";
            const auto code=createObjectEditorItem(command,model,complete);
            if (FAILED(code) || !pendingEditModeChange_) complete(code);
            else refreshObjectEditor(true);
            return true;
        }
        galleryApplyStage="edit_binding";
        auto bindings=userEditBindings_;
        auto snapshot=sceneHistory_.acceptedSnapshot();
        auto row=objectEditorField(*bindings,*snapshot,objectEditorIds_,field,target,objectEditorGroupMembers_);
        if (row.is_null() || row.value("disabled",false)) {settle(E_ACCESSDENIED,"선택한 모든 객체에 공개된 편집 항목이 아닙니다.");return true;}
        command["targets"]=row.at("targets");command["instanceId"]="@object-editor";command["controlId"]=controlId;
        command["interactionId"]=historyInteraction();
        std::optional<UserEditPreparationSystem::ProjectImageSource> projectImageSource;
        std::vector<std::filesystem::path> galleryFiles;
        const auto galleryDefaults=objectEditorGalleryDefaults(row);
        const bool slotOnly=galleryDefaults && objectEditorUsesSlotImageGallery(row,*galleryDefaults);
        if (slotOnly && action!="objectEditor.galleryApply") {
            settle(E_ACCESSDENIED,"슬롯 이미지 보관함에서 물방울을 선택하세요.");return true;
        }
        if (action=="objectEditor.galleryApply") {
            galleryApplyStage="gallery_context";
            if (!galleryDefaults || !objectEditorGalleryCurrent(command) || !objectEditorGallery_->catalog ||
                objectEditorGallery_->catalog->slotOnly!=slotOnly ||
                objectEditorGallery_->defaults->assetId!=galleryDefaults->assetId ||
                objectEditorGallery_->defaults->hash!=galleryDefaults->hash) {
                settle(E_ACCESSDENIED,"이미지 목록을 다시 여세요.");return true;
            }
            galleryApplyStage="gallery_entry";
            const auto* entry=objectEditorGallery_->catalog->find(command.value("entryId",std::string{}));
            if (!entry || (slotOnly && !galleryDefaults->slotSkin(entry->path))) {
                settle(E_INVALIDARG,"선택한 이미지를 찾을 수 없습니다.");return true;
            }
            projectImageSource=UserEditPreparationSystem::ProjectImageSource{
                entry->assetId,entry->path,*entry,galleryDefaults,
                slotOnly};
            command.erase("resetResourceOverride");
            command["value"]=libraryUtf8(entry->path.wstring());
        } else if (action=="objectEditor.pickFile") {
            if (field!="image.path") {settle(E_INVALIDARG,"이미지 항목이 아닙니다.");return true;}
            const bool fromGallery=command.contains("galleryId");
            if (fromGallery && !objectEditorGalleryCurrent(command)) {
                settle(HRESULT_FROM_WIN32(ERROR_CANCELLED),"",true);return true;
            }
            std::array<wchar_t,32768> path{};OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner=objectEditorWindow_->handle();dialog.lpstrFile=path.data();dialog.nMaxFile=static_cast<DWORD>(path.size());
            dialog.lpstrTitle=L"이미지 선택";dialog.lpstrFilter=L"이미지 / GIF\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0모든 파일\0*.*\0";
            dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
            if (fromGallery) dialog.Flags|=OFN_ALLOWMULTISELECT;
            const bool picked=GetOpenFileNameW(&dialog)!=FALSE;
            const auto pickerError=picked?0:CommDlgExtendedError();
            if (!current() || (fromGallery && !objectEditorGalleryCurrent(command))) {
                settle(HRESULT_FROM_WIN32(ERROR_CANCELLED),"",true);return true;
            }
            if (!picked) {
                if (pickerError) settle(E_FAIL,"이미지 파일을 선택하지 못했습니다.");
                else settle(S_OK,"",true);
                return true;
            }
            const auto end=path.data()+path.size();
            const auto firstEnd=std::find(path.data(),end,L'\0');
            if (firstEnd==end) throw E_INVALIDARG;
            const std::wstring_view first(path.data(),static_cast<std::size_t>(firstEnd-path.data()));
            auto next=firstEnd+1;
            if (fromGallery && next!=end && *next) {
                const std::filesystem::path folder(first);
                while (next!=end && *next) {
                    const auto nameEnd=std::find(next,end,L'\0');
                    if (nameEnd==end) throw E_INVALIDARG;
                    const std::wstring_view name(next,static_cast<std::size_t>(nameEnd-next));
                    const std::filesystem::path file(name);
                    if (file!=file.filename() || galleryFiles.size()>=gallery_profile::limit) throw E_INVALIDARG;
                    galleryFiles.push_back(folder/file);
                    next=nameEnd+1;
                }
            } else {
                command["value"]=libraryUtf8(std::wstring(first));
                if (fromGallery)
                    projectImageSource=UserEditPreparationSystem::ProjectImageSource{
                        gallery_profile::currentOwner,std::filesystem::path(first),{},objectEditorGallery_->defaults};
            }
        } else if (action=="objectEditor.pickTarget") {
            if (field!="click.target") {settle(E_INVALIDARG,"실행 대상 항목이 아닙니다.");return true;}
            const auto type=command.value("launchType",std::string{});
            const auto picked=type=="application"?pickObjectEditorApplication(command):
                chooseExternalLaunchTarget(objectEditorWindow_->handle(),type);
            if (!current()) {settle(HRESULT_FROM_WIN32(ERROR_CANCELLED),"",true);return true;}
            if (picked.code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) {settle(picked.code,"",true);return true;}
            if (FAILED(picked.code)) {settle(picked.code,"실행 대상을 선택하지 못했습니다.");return true;}
            if (!picked.action) {settle(S_OK,"",true);return true;}
            command["value"]=externalLaunchTargetValue(*picked.action);
        }
        if (snapshot!=sceneHistory_.acceptedSnapshot() || bindings!=userEditBindings_) {
            // Native pickers pump messages. Check the original admitted targets against the new authority.
            snapshot=sceneHistory_.acceptedSnapshot();
            bindings=userEditBindings_;
            row=objectEditorField(*bindings,*snapshot,objectEditorIds_,field,target,objectEditorGroupMembers_);
            if (row.is_null() || row.value("disabled",false) || row.at("targets")!=command.at("targets")) {
                settle(E_ACCESSDENIED,"편집 대상이 변경되었습니다.");return true;
            }
        }
        if (!galleryFiles.empty()) {
            if (!ensureInteractivePreparation().submitGalleryFiles(command,std::move(galleryFiles)))
                settle(HRESULT_FROM_WIN32(ERROR_BUSY),"이미지 가져오기 요청을 시작하지 못했습니다. 다시 시도하세요.");
            return true;
        }
        if (projectImageSource && objectEditorGallery_ && objectEditorGallery_->catalog) {
            const auto& catalog=*objectEditorGallery_->catalog;
            for (const auto id:objectEditorPreviewTargets(*bindings,row)) {
                const auto* object=snapshot->object(id);
                const auto* choice=gallery_scene::selection(snapshot->metadataRoot(),id);
                if (!object || !object->basic.image || !choice ||
                    choice->at("applied")!=gallery_scene::imagePath(*object)) continue;
                const auto prior=catalog.idForKey(choice->at("key").get_ref<const std::string&>());
                if (const auto* entry=prior?catalog.find(*prior):nullptr)
                    projectImageSource->previousGallerySlices.emplace(id,entry->nineSlice);
            }
        }
        if (command.value("resetResourceOverride",false)) {
            if (field!="image.path" || !resource_layers::canResetImageOverride(*sceneHistory_.acceptedSnapshot(),*userEditBindings_,command)) {
                settle(E_ACCESSDENIED,"기본값으로 복원할 이미지 변경이 없습니다.");return true;
            }
            const auto target=command.at("targets").at(0);
            command["action"]="userEdit.set";command["intent"]="commit";
            command["instanceId"]=target.at("instanceId");command["controlId"]=target.at("controlId");
            command["editorControlId"]=controlId;
            command["editorResourceReset"]=true;command["value"]="";
            const auto requestId=command.at("requestId").get<std::string>();
            settingsCommand(std::move(command));
            if (libraryOperation_.value("requestId",std::string{})==requestId && libraryOperation_.value("terminal",false)) {
                const auto code=static_cast<HRESULT>(libraryOperation_.value("hresult",std::int32_t{E_FAIL}));
                if (FAILED(code)) settle(code,libraryOperation_.value("message",std::string("기본값을 복원하지 못했습니다.")).c_str());
            }
            return true;
        }
        galleryApplyStage="edit_binding";
        auto patch=evaluateObjectEditorField(*bindings,*snapshot,row,command.at("value"));
        if (FAILED(patch.code)) {settle(patch.code,libraryUtf8(patch.message).c_str());return true;}
        if (objectEditorGalleryImport(action,command)) patch.requiresImagePreparation=true;
        if (patch.requiresImagePreparation || patch.requiresTextPreparation) {
            // Only the native-admitted targets may survive dismissal of this view.
            queueInteractivePreparation(command,patch,std::move(projectImageSource));
        } else {
            const auto code=applyInteractiveUserEdit(std::move(patch),command);
            if (FAILED(code)) settle(code,"변경을 표시하지 못했습니다. 이전 값을 유지합니다.");
        }
    } catch (HRESULT hr) {
        if (groupGridInput && hr==E_BOUNDS) restoreOption(hr);
        else settle(hr,"입력값을 적용하지 못했습니다.");
    }
      catch (...) {settle(E_INVALIDARG,"입력값을 적용하지 못했습니다.");}
    return true;
}
