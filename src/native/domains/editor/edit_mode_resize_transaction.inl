// Included after the shared edit-mode scene transaction, inside namespace hud.
namespace edit_mode_resize_detail {

bool resizeBodyChanged(const SceneObject& live,const Object& transform) {
    return live.object.width!=transform.width || live.object.height!=transform.height;
}

struct ResizeReplacement {
    const SavedObject& before;
    const SavedObject& after;

    Object applyTransform(Object current) const {
        const auto apply=[&](auto field) {
            if (before.transform.*field!=after.transform.*field) current.*field=after.transform.*field;
        };
        apply(&Object::x); apply(&Object::y); apply(&Object::scale); apply(&Object::rotation);
        apply(&Object::width); apply(&Object::height); apply(&Object::sizeExplicit);
        return current;
    }

    bool changesTextSizeMode() const {
        return before.basic.text && after.basic.text && before.basic.text->sizeMode!=after.basic.text->sizeMode;
    }

    template<class Entry>
    void apply(Entry& entry,Object& transform) const {
        const auto pose=applyTransform(transform);
        const bool changesBody=pose.width!=transform.width || pose.height!=transform.height || changesTextSizeMode();
        transform=pose;
        if (entry.basic.text && changesTextSizeMode()) entry.basic.text->sizeMode=after.basic.text->sizeMode;
        if (changesBody) setObjectSizeFields(transform,entry.basic,pose.width,pose.height,false,false);
        if (entry.custom.slot && before.custom.slot && after.custom.slot &&
            before.custom.slot->itemSizeLink!=after.custom.slot->itemSizeLink)
            entry.custom.slot->itemSizeLink=after.custom.slot->itemSizeLink;
        if (entry.item() && before.item() && after.item() && before.item()->stretchImage!=after.item()->stretchImage)
            entry.item()->stretchImage=after.item()->stretchImage;
    }
};

using ResizeReplacements=std::map<ObjectId,ResizeReplacement>;

SceneCache::PreviewResizeObjects stageResizePreview(std::span<const SceneObject> objects,const SceneHierarchy& hierarchy,
    const ObjectGraph& graph,const SceneSnapshot& base,const SceneTransformEditPlan& plan,
    const SceneCache::PreviewResizeObjects* previous) {
    SceneCache::PreviewResizeObjects preview;
    ResizeReplacements replacements;
    std::set<std::size_t> dependentRoots;
    for (const auto& saved:plan.objects) {
        const auto found=hierarchy.indices.find(saved.id);
        const auto* start=base.object(saved.id);
        if (!start || found==hierarchy.indices.end() ||
            !replacements.emplace(saved.id,ResizeReplacement{*start,saved}).second) throw E_INVALIDARG;
        const auto index=found->second;
        const auto parent=hierarchy.parents[index];
        if (parent==SceneHierarchy::none) continue;
        if (const auto* binding=activeChildSizeBinding(objects[parent]);binding && binding->childId==saved.id &&
            ((binding->widthEnabled && start->transform.width!=saved.transform.width) ||
             (binding->heightEnabled && start->transform.height!=saved.transform.height)))
            dependentRoots.insert(hierarchy.roots[index]);
    }
    const auto stage=[&](std::size_t index,const Object& transform,std::optional<SceneObject> body) {
        const auto& live=objects[index];
        if (body && body->basic.text!=live.basic.text) {
            if (previous) if (const auto existing=previous->find(live.id);existing!=previous->end() &&
                existing->second.body && existing->second.body->basic.text==body->basic.text)
                body->preparedText=existing->second.body->preparedText;
            std::wstring error;
            if (const auto code=prepareObjectText(*body,error);FAILED(code)) throw code;
        }
        auto pose=body?body->object:transform;
        if (live.object.x==pose.x && live.object.y==pose.y && live.object.scale==pose.scale && live.object.rotation==pose.rotation &&
            !resizeBodyChanged(live,pose) && live.object.sizeExplicit==pose.sizeExplicit &&
            (!body || live.basic.text==body->basic.text)) return;
        preview.emplace(live.id,SceneCache::PreviewResizeObject{index,std::move(pose),std::move(body)});
    };
    // ChildSize is resolved by the same code as final scene admission. Only a
    // branch with a changed size driver needs this projection during a drag.
    for (const auto root:dependentRoots) {
        const auto start=hierarchy.start[root],end=hierarchy.end[root];
        std::vector<SceneObject> branch;
        branch.reserve(end-start);
        for (auto at=start;at<end;++at) {
            const auto& live=objects[hierarchy.traversal[at]];
            auto& object=branch.emplace_back(live);
            if (const auto replacement=replacements.find(live.id);replacement!=replacements.end()) {
                replacement->second.apply(object,object.object);
                replacements.erase(replacement);
            }
        }
        if (!resolveChildSizes(branch,graph,ChildSizeLinkPolicy::RejectInvalid,nullptr,
            ObjectTransformPolicy::Whole,ChildSizeSceneScope::Subtree)) throw E_INVALIDARG;
        for (auto at=start;at<end;++at) {
            const auto index=hierarchy.traversal[at];
            auto& object=branch[at-start];
            const auto pose=object.object;
            std::optional<SceneObject> body;
            if (resizeBodyChanged(objects[index],pose) || objects[index].basic.text!=object.basic.text)
                body.emplace(std::move(object));
            stage(index,pose,std::move(body));
        }
    }
    for (const auto& [id,replacement]:replacements) {
        const auto index=hierarchy.indices.at(id);
        const auto& live=objects[index];
        const auto pose=replacement.applyTransform(live.object);
        std::optional<SceneObject> body;
        if (resizeBodyChanged(live,pose) || replacement.changesTextSizeMode()) {
            body.emplace(live);
            replacement.apply(*body,body->object);
        }
        stage(index,pose,std::move(body));
    }
    return preview;
}

} // namespace edit_mode_resize_detail

bool Probe::editModeResizePreviewCurrent() const {
    if (!editModeResizePreview_ || !editingMode() || closing_ || closeRequested_ || restoring_ ||
        loading_ || uiFrozen_ || !stateReady_ || !stateWritable_) return false;
    const auto& preview=*editModeResizePreview_;
    return preview.epoch==workspaceEpoch_ && preview.base==sceneHistory_.acceptedSnapshot() &&
        preview.base->header().sceneId==workspaceSceneId_ && preview.base->generation()==workspaceGeneration_;
}

HRESULT Probe::presentEditModeResize(const SceneTransformEditPlan& plan,DragSnapGuides guides) {
    const auto base=sceneHistory_.acceptedSnapshot();
    if (!base || base->generation()!=workspaceGeneration_ || !editingMode() ||
        (editModeResizePreview_ && !editModeResizePreviewCurrent())) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    try {
        const auto live=sceneManager_.objects();
        const auto& graph=sceneManager_.graph();
        const auto& hierarchy=sceneCache_.hierarchy(live,graph);
        const auto* current=editModeResizePreview_?editModeResizePreview_->objects.get():nullptr;
        auto projection=std::make_shared<SceneCache::PreviewResizeObjects>(
            edit_mode_resize_detail::stageResizePreview(live,hierarchy,graph,*base,plan,current));
        auto previous=std::exchange(editModeResizePreview_,EditModeResizePreview{base,workspaceEpoch_,projection});
        auto previousGuides=std::exchange(dragSnapGuides_,std::move(guides));
        try {
            if (synchronizeScene(SceneSync::EditorPreview) && editModeResizePreviewCurrent() &&
                editModeResizePreview_->objects==projection) return S_OK;
        } catch (...) {}
        if (!editModeResizePreview_ || editModeResizePreview_->objects!=projection)
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        editModeResizePreview_=std::move(previous);
        dragSnapGuides_=std::move(previousGuides);
        try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
        return E_FAIL;
    } catch (HRESULT code) { return code; }
      catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
      catch (...) { return E_FAIL; }
}

void Probe::refreshEditModeResizePlayback() noexcept {
    if (!editModeResizePreviewCurrent()) return;
    const auto live=sceneManager_.objects();
    for (auto& [id,projected]:*editModeResizePreview_->objects) {
        if (!projected.body || !projected.body->basic.image || projected.index>=live.size()) continue;
        const auto& current=live[projected.index];
        if (current.id==id && current.basic.image)
            projected.body->basic.image->animation=current.basic.image->animation;
    }
}

void Probe::clearEditModeResizePreview(bool repaint) noexcept {
    if (!editModeResizePreview_) return;
    editModeResizePreview_.reset();
    if (repaint && stateReady_ && !closing_ && !closeRequested_ && !restoring_)
        try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
}

HRESULT Probe::commitEditModeResize(const SceneTransformEditPlan& plan) {
    if (plan.objects.empty()) { clearEditModeResizePreview(); return S_FALSE; }
    if (!editModeResizePreviewCurrent()) {
        clearEditModeResizePreview();
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    const auto before=editModeResizePreview_->base;
    clearEditModeResizePreview(false);
    const auto repaint=[&] {
        if (stateReady_ && !closing_ && !restoring_)
            try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
    };
    try {
        if (!editModeChangeReady()) { repaint(); return E_ACCESSDENIED; }
        edit_mode_resize_detail::ResizeReplacements replacements;
        for (const auto& object:plan.objects) {
            const auto* current=before->object(object.id);
            if (!current || !replacements.emplace(object.id,edit_mode_resize_detail::ResizeReplacement{*current,object}).second)
                throw E_INVALIDARG;
        }
        auto candidate=workspaceSnapshot();
        std::set<ObjectId> affected;
        for (auto& object:candidate.objects) if (const auto replacement=replacements.find(object.id);replacement!=replacements.end()) {
            affected.insert(object.id);
            replacement->second.apply(object,object.transform);
        }
        if (affected.size()!=replacements.size()) throw E_INVALIDARG;
        const auto code=commitEditModeChange({S_OK,std::move(candidate),std::move(affected)});
        if (FAILED(code) || before==sceneHistory_.acceptedSnapshot()) repaint();
        return code;
    } catch (HRESULT code) { repaint(); return code; }
      catch (const std::bad_alloc&) { repaint(); return E_OUTOFMEMORY; }
      catch (...) { repaint(); return E_FAIL; }
}
