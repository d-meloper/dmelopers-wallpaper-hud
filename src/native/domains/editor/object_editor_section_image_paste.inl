// Included after the ObjectEditor image style and gallery helpers, inside namespace hud.
ObjectEditorSectionChangePlan Probe::planObjectEditorSectionImagePaste(const nlohmann::json& command,
    const nlohmann::json& matches) {
    using nlohmann::json;
    ObjectEditorSectionChangePlan plan;
    plan.skipped=matches.size();
    const auto accepted=sceneHistory_.acceptedSnapshot();
    if (!accepted || !userEditBindings_) return plan;
    const auto& snapshot=*accepted;
    const auto target=command.value("target",std::string{});
    const auto surface=command.value("surface",std::string{});
    const bool query=command.at("action")=="objectEditor.sectionClipboard.query";
    const auto admit=[&] { ++plan.applicable; --plan.skipped; };

    if (surface=="imageAdjustment") {
        const auto adjustment=objectEditorAdjustmentTarget(command);
        if (!adjustment) return plan;
        const auto& editor=objectEditorLastModel_.at("objectEditor");
        const auto& imageKey=adjustment->imageKey;
        const auto saved=snapshot.imageVisuals().find(imageKey);
        const auto original=saved==snapshot.imageVisuals().end()?ImageVisualTransform{}:saved->second;
        auto visual=original;
        for (const auto& match:matches) {
            if (match.value("target",std::string{})!=target) continue;
            const auto& name=match.at("field").get_ref<const std::string&>();
            const auto property=std::ranges::find_if(galleryAdjustmentFields,[&](const auto& field) {
                return name==field.name;
            });
            const auto* row=galleryAdjustmentRow(editor,name,target);
            const auto& value=match.at("value");
            if (property==std::end(galleryAdjustmentFields) || !row || !value.is_number() ||
                !galleryAdjustmentAllowed(*userEditBindings_,snapshot,editor,*row,imageKey)) continue;
            const auto number=value.get<double>();
            if (!galleryAdjustmentValueAllowed(*row,number)) continue;
            auto proposed=visual;
            proposed.*(property->value)=number;
            if (!proposed.valid()) continue;
            visual=proposed;
            admit();
        }
        if (!query && visual!=original) {
            auto candidate=snapshot.materialize();
            if (auto metadata=updateGalleryAdjustment(snapshot,candidate.imageVisuals,imageKey,adjustment->galleryKey,visual))
                candidate.libraryMetadata=std::move(*metadata);
            plan.change.candidate=std::move(candidate);
        }
        return plan;
    }

    if (surface!="imageStyle" || !objectEditorVisible()) return plan;
    const auto& binding=objectEditorImageStyleBindings_.at(objectEditorTargetIndex(target));
    if (!binding || binding->version!=objectEditorVersion_ || command.at("imageStyleToken")!=binding->token ||
        !std::ranges::all_of(binding->targets,[&](const auto& source) {
            return objectEditorImageStyleTarget(snapshot,source.id)==source;
        })) return plan;

    std::map<ObjectId,SavedObject> objects;
    std::optional<std::string> metadata;
    const auto apply=[&](const json& match) {
        if (match.value("target",std::string{})!=target || match.at("row").value("disabled",false)) return;
        try {
            auto patch=planObjectEditorImageStyleField(binding->targets,[&](ObjectId id) -> const SavedObject* {
                const auto staged=objects.find(id);
                return staged==objects.end()?snapshot.object(id):&staged->second;
            },[&] { return metadata?*metadata:snapshot.libraryMetadata(); },
                match.at("field").get_ref<const std::string&>(),match.at("value"),true);
            for (auto& object:patch.objects) objects.insert_or_assign(object.id,std::move(object));
            if (patch.libraryMetadata) metadata=std::move(patch.libraryMetadata);
            admit();
        } catch (HRESULT code) {
            if (code!=E_INVALIDARG && code!=E_ACCESSDENIED && code!=E_BOUNDS) throw;
        } catch (const json::exception&) {
        }
    };
    // Floor-specific fields depend on the selected shadow type.
    const auto isShadowType=[](const json& match) { return match.at("field")=="image.shadow.type"; };
    if (const auto type=std::ranges::find_if(matches,isShadowType);type!=matches.end()) apply(*type);
    for (const auto& match:matches) if (!isShadowType(match)) apply(match);
    if (query || objects.empty()) return plan;

    auto candidate=snapshot.materialize();
    if (metadata) candidate.libraryMetadata=std::move(*metadata);
    for (auto& object:candidate.objects) {
        const auto staged=objects.find(object.id);
        if (staged==objects.end()) continue;
        object=std::move(staged->second);
        plan.change.affected.insert(object.id);
    }
    if (objectEditorIds_.size()==1) {
        const auto id=*objectEditorIds_.begin();
        const auto group=objectEditorPublicGroup(*userEditBindings_,snapshot,id);
        if (group && std::ranges::any_of(plan.change.affected,[&](ObjectId affected) {
            return objectEditorPublicGroupDefaultTarget(snapshot,group->group->templateId,affected);
        })) {
            const auto* before=sceneHistory_.acceptedState();
            if (!before) throw E_ACCESSDENIED;
            auto edit=resetPublicObjectGroup(candidate,id);
            reconcilePublicObjectGroupStructure(*before,candidate,id,edit);
            plan.change.affected.insert(id);
            edit.includeAffected(plan.change.affected);
        }
    }
    plan.change.candidate=std::move(candidate);
    return plan;
}
