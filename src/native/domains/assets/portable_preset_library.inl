void LibraryManager::Impl::mergePortablePresetLibrary(const Path& path,const Json& plan,ProbeState& destination,
    const std::map<std::string,ObjectId>& detailTargets,Json* diagnostics,PlacementPackages* verifiedRecipePackages,
    PortablePresetLibraryExport* libraryExport) {
    const auto& records=plan.at("manifest").at("objectLibrary");
    const auto& plans=plan.at("objectLibraryPlans");
    if (records.size()!=plans.size()) throw E_INVALIDARG;
    ZipReader archive(profile_detail::ioPath(profileReadPath(path)));
    const auto registry=detail_scene::readRegistry(destination);
    const auto destinationObjects=objectIndex(destination);
    object_library::Store store(root);
    auto cards=libraryExport?Json::array():store.model();
    const auto identity=[](const ProbeState& fragment,const Json& context,std::string_view kind,std::size_t members) {
        return presetItemIdentity(fragment,context,kind,members,true);
    };
    std::map<std::string,std::string> existing;
    for (const auto& card:cards) {
        const auto& id=card.at("id").get_ref<const std::string&>();
        const auto fragment=store.load(id);
        // A live local link follows a renamed detail by ID. A new recipe with
        // its old name points elsewhere and must not overwrite that card.
        if (fragment.context.at("sourceSceneId")==destination.sceneId) {
            bool renamed=false;
            for (const auto& [name,reference]:fragment.context.at("detailReferences").items()) {
                if (!reference.contains("id")) continue;
                const auto target=stateUnsigned(reference.at("id"));
                if (registry.isContent(target) && destinationObjects.at(target)->name!=wide(name)) {
                    renamed=true;
                    break;
                }
            }
            if (renamed) continue;
        }
        existing.try_emplace(identity(fragment.scene,fragment.context,card.at("kind").get_ref<const std::string&>(),
            card.at("memberCount").get<std::size_t>()),id);
    }
    const auto verify=[&](Json& pin){return readExactInstancePackage(pin,nullptr,verifiedRecipePackages);};
    const auto previewFor=[&](const Json& record) -> std::vector<std::uint8_t> {
        if (!record.contains("previewHash")) return {};
        const auto bytes=archive.read(presetLibraryPreview(record),128*1024);
        return {bytes.begin(),bytes.end()};
    };
    std::size_t added=0,reused=0;
    for (std::size_t index=0;index<records.size();++index) {
        profileCancellationPoint();
        const auto& record=records.at(index);
        if (libraryExport && libraryExport->omittedItems.contains(record.at("id").get_ref<const std::string&>())) continue;
        std::map<std::string,ObjectId> ids;
        auto child=loadHudPackPackage(path,ProbeState{},plans.at(index),nullptr,false,&ids,verifiedRecipePackages);
        std::vector<ObjectId> selection;
        for (const auto& placement:record.at("roots")) selection.push_back(ids.at(placement.get_ref<const std::string&>()));
        Json detailReferences=Json::object();
        for (const auto& [key,link]:record.at("detailLinks").items()) {
            const auto id=ids.at(key);
            const auto& sourceName=link.at("name").get_ref<const std::string&>();
            const auto target=detailTargets.at(sourceName);
            if (!registry.isContent(target)) throw E_INVALIDARG;
            const auto& name=destinationObjects.at(target)->name;
            auto object=std::ranges::find(child.objects,id,&SavedObject::id);
            if (object==child.objects.end()) throw E_INVALIDARG;
            const bool omitted=libraryExport && libraryExport->omittedDetails.contains(textHash(sourceName));
            object->basic.clickAction=omitted?LaunchAction{}:detail_scene::makeLaunch(name);
            if (link.at("enabled").get<bool>()) object->disabledComponents.erase(ComponentType::ClickAction);
            else object->disabledComponents.insert(ComponentType::ClickAction);
            if (!omitted) detailReferences[narrow(name)]={{"id",target}};
        }
        const auto bindings=compileUserEditBindings(child,nullptr,verifiedRecipePackages);
        if (!bindings) throw E_ACCESSDENIED;
        auto fragment=object_library::captureFragment(child,*bindings,selection,verify,root);
        fragment.context["sourceSceneId"]=destination.sceneId;
        fragment.context["detailReferences"]=std::move(detailReferences);
        if (record.value("useAssetDisplayHelpers",false)) fragment.context["useAssetDisplayHelpers"]=true;
        if (libraryExport) {
            libraryExport->items.push_back({{{"id",record.at("id")},{"name",record.at("name")},
                {"memberCount",fragment.memberCount},{"grouped",fragment.grouped}},
                {std::move(fragment.scene),std::move(fragment.context)},previewFor(record)});
            continue;
        }
        const auto kind=fragment.grouped?"group":"object";
        const auto signature=identity(fragment.scene,fragment.context,kind,fragment.memberCount);
        if (const auto match=existing.find(signature);match!=existing.end()) {
            if (!fragment.context.at("detailReferences").empty())
                store.replaceFragment(match->second,fragment.scene,fragment.context);
            ++reused;
            continue;
        }
        const auto name=object_library::Store::availableName(cards,record.at("name").get_ref<const std::string&>());
        auto saved=store.save(name,fragment.grouped,fragment.memberCount,fragment.scene,fragment.context,previewFor(record));
        existing.emplace(signature,saved.at("id").get<std::string>());
        cards.push_back(std::move(saved));
        ++added;
    }
    if (diagnostics) diagnostics->push_back({{"kind","preset-object-library-merge"},{"reused",reused},{"added",added}});
}

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
namespace {
// Project verified passive scene copies onto receivers already supplied by the
// exact asset instance. This only runs in the temporary authoring view.
void projectPortableDisplayAliases(ProbeState& scene,const Json& aliases,const ProbeState& authored,
    const Json& asset,Json info) {
    using object_library::fragment_detail::declaredDisplayHelpers;
    using object_library::fragment_detail::instanceObjectIds;
    using edit_mode::scene_detail::SceneIndex;
    auto& instance=info.at("instances").front();
    auto& attachments=instance.at("attachmentIds");
    const auto members=instanceObjectIds(instance);
    const SceneIndex live(scene),stable(authored);
    const auto bundles=declaredDisplayHelpers(authored,asset);
    const auto registry=detail_scene::readRegistry(info);
    const auto edits=edit_mode::readSceneEditsFromJson(info);
    std::map<ObjectId,ObjectId> replacements;
    for (const auto& [id,value]:aliases.items()) {
        const auto copyId=stateUnsigned(Json(id)),stableId=stateUnsigned(value);
        const auto* copy=live.find(copyId);
        const auto* definition=stable.find(stableId);
        if (!copy || !definition || copy->name!=definition->name || directEditExposure(*copy) ||
            edits.objects.contains(copyId) || copy->basic.clickAction || copy->basic.audioPlayback ||
            copy->basic.particlePlayback || !copy->basic.hoverReceive || !definition->basic.hoverReceive ||
            copy->basic.hoverReceive->kind!=definition->basic.hoverReceive->kind ||
            std::ranges::none_of(attachments,[&](const Json& member){return stateUnsigned(member)==copyId;}) ||
            std::ranges::none_of(bundles,[&](const auto& bundle){return bundle.contains(stableId);}))
            throw E_ACCESSDENIED;
        const auto replacement=members.find(stableId);
        if (replacement==members.end() || !live.find(replacement->second) || replacement->second==copyId)
            throw E_ACCESSDENIED;
        replacements.emplace(copyId,replacement->second);
    }
    std::set<ObjectId> removed;
    std::map<ObjectId,ObjectId> parents;
    for (const auto& [copy,target]:replacements) {
        if (replacements.contains(target)) throw E_ACCESSDENIED;
        removed.insert(copy);
        if (const auto parent=live.graph.parent(copy)) {
            if (const auto replacement=replacements.find(*parent);replacement!=replacements.end()) {
                if (live.graph.parent(target)!=replacement->second) throw E_ACCESSDENIED;
            } else {
                const auto previous=live.graph.parent(target);
                if (!registry.isContent(*parent) || (previous && previous!=parent) ||
                    (parents.contains(target) && parents.at(target)!=*parent)) throw E_ACCESSDENIED;
                if (!previous) parents.emplace(target,*parent);
            }
        }
        for (const auto child:live.graph.children(copy))
            if (!replacements.contains(child)) throw E_ACCESSDENIED;
    }
    for (auto& object:scene.objects) if (!removed.contains(object.id)) {
        if (object.basic.hoverSend) for (auto& id:object.basic.hoverSend->targetIds)
            if (const auto replacement=replacements.find(id);replacement!=replacements.end()) id=replacement->second;
        if (object.custom.item && object.custom.item->tooltip)
            remapItemTooltipReferences(*object.custom.item->tooltip,replacements);
    }
    detail_scene::model_detail::rejectSurvivingReferences(scene,removed);
    detail_scene::model_detail::removeObjects(scene,removed);
    for (const auto& [target,parent]:parents) scene.links.push_back({parent,target});
    attachments.erase(std::remove_if(attachments.begin(),attachments.end(),
        [&](const Json& id){return removed.contains(stateUnsigned(id));}),attachments.end());
    if (attachments.empty()) instance.erase("attachmentIds");
    setMetadata(scene,info);
}
}
#endif
