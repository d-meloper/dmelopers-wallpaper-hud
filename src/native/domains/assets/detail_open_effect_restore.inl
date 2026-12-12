LibraryResult LibraryManager::Impl::restoreDetailOpenEffect(const Json& command,const ProbeState& current) {
    if (!writable || !asset_script::readWorkspace(current).is_null()) throw E_ACCESSDENIED;
    const auto assetId=stringField(command,"id");
    const auto instanceId=stringField(command,"instanceId");
    const auto controlId=stringField(command,"controlId");
    const auto expectedHash=stringField(command,"expectedHash");
    if (!safeId(assetId) || !safeId(instanceId) || !safeId(controlId) || !isPrefabDigest(expectedHash))
        throw E_INVALIDARG;
    if (current.sceneId.empty() || command.at("sceneId")!=current.sceneId ||
        stateUnsigned(command.at("expectedGeneration"))!=current.generation)
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);

    auto info=metadata(current);
    auto& instances=info.at("instances");
    auto instance=std::ranges::find_if(instances,[&](const Json& row) {return row.at("id")==instanceId;});
    if (instance==instances.end() || instance->at("assetId")!=assetId || instance->at("hash")!=expectedHash)
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    const auto detail=stateUnsigned(command.at("detailId"));
    const auto details=detail_scene::readRegistry(info);
    const edit_mode::scene_detail::SceneIndex currentObjects(current);
    if (!details.isContent(detail) || !currentObjects.find(detail)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    auto [packaged,manifest]=readExactInstancePackage(*instance);
    applyLayout(packaged,manifest,instance->at("layoutId").get<std::string>(),root);
    const auto& controls=manifest.at("userControls");
    const auto control=std::ranges::find_if(controls,[&](const Json& row) {return row.at("id")==controlId;});
    if (control==controls.end() || !control->value("sceneOption",false) ||
        control->at("kind")!="boolean" || control->at("field")!="active") throw E_ACCESSDENIED;
    const auto stableId=stateUnsigned(control->at("target").at("objectId"));
    const edit_mode::scene_detail::SceneIndex authoredObjects(packaged);
    const auto* authored=authoredObjects.find(stableId);
    const auto parent=authoredObjects.graph.parent(stableId);
    const auto authoredDetails=assetDetailSceneContents(manifest.at("assetScripts"));
    if (!authored || !parent || std::ranges::find(authoredDetails,*parent)==authoredDetails.end() ||
        !authoredObjects.graph.children(stableId).empty() ||
        std::ranges::any_of(componentDescriptors,[&](const auto& descriptor) {
            return descriptor.type!=ComponentType::ParticlePlayback && descriptor.type!=ComponentType::AudioPlayback &&
                hasComponent(*authored,descriptor.type);
        })) throw E_ACCESSDENIED;

    auto& elements=instance->at("elements");
    const auto sourceParent=elements.find(std::to_string(*parent));
    if ((sourceParent!=elements.end() && stateUnsigned(*sourceParent)!=detail) ||
        (sourceParent==elements.end() && !details.automaticEntrance.contains(detail))) throw E_ACCESSDENIED;
    const auto stableKey=std::to_string(stableId);
    if (const auto existing=elements.find(stableKey);existing!=elements.end() &&
        currentObjects.find(stateUnsigned(*existing))) {
        if (currentObjects.graph.parent(stateUnsigned(*existing))!=detail) throw E_ACCESSDENIED;
        return {S_FALSE,L"하위 장면 효과 객체가 이미 연결되어 있습니다.",{}};
    }

    const AssetParticleScope scope{assetId,expectedHash};
    ProbeState effect;
    effect.objects.push_back(*authored);
    const auto isOpen=[&](const auto& event) {
        return event.objectId==stableId && event.event==PlaybackEvent::DetailSceneOpen;
    };
    if (std::ranges::any_of(packaged.eventBindings,isOpen)) {
        if (!authored->basic.particlePlayback || !authored->componentEnabled(ComponentType::ParticlePlayback)) throw E_INVALIDARG;
        const auto* definition=findAssetParticleDefinition(packaged,scope,authored->basic.particlePlayback->particleId);
        if (!definition) throw E_INVALIDARG;
        effect.particleDefinitions.push_back(*definition);
        effect.eventBindings.push_back({stableId,PlaybackEvent::DetailSceneOpen});
    }
    if (std::ranges::any_of(packaged.audio.events,isOpen)) {
        if (!authored->basic.audioPlayback || !authored->componentEnabled(ComponentType::AudioPlayback)) throw E_INVALIDARG;
        const auto* playlist=findAudioPlaylist(packaged.audio,scope,authored->basic.audioPlayback->playlistId);
        if (!playlist) throw E_INVALIDARG;
        effect.audio.playlists.push_back(*playlist);
        effect.audio.events.push_back({stableId,PlaybackEvent::DetailSceneOpen});
    }
    if (effect.eventBindings.empty() && effect.audio.events.empty()) throw E_ACCESSDENIED;
    const auto particle=effect.eventBindings.size(),audio=effect.audio.events.size();

    // Keep the verified authored baseline distinct from current resource and
    // option values. The ordinary active control owns subsequent changes.
    auto& baseline=instance->at("baseline");
    auto fragment=sceneJson(effect);
    if (std::ranges::none_of(baseline.at("objects"),[&](const Json& row) {
        return stateUnsigned(row.at("id"))==stableId;
    })) baseline.at("objects").push_back(fragment.at("objects").front());
    if (sourceParent!=elements.end()) fragment.at("links").push_back({{"parent",*parent},{"child",stableId}});
    for (const auto* field:{"links","particleDefinitions","audioPlaylists","eventBindings"}) {
        const auto incoming=fragment.find(field);
        if (incoming==fragment.end() || incoming->empty()) continue;
        auto& rows=baseline[field];
        for (const auto& row:*incoming)
            if (std::ranges::find(rows,row)==rows.end()) rows.push_back(row);
    }

    auto candidate=current;
    candidate.nextObjectId=nextId(candidate);
    const auto runtime=reserveObjectId(candidate.nextObjectId);
    elements[stableKey]=runtime;
    auto& tombstones=instance->at("tombstones");
    tombstones.erase(std::remove_if(tombstones.begin(),tombstones.end(),
        [&](const Json& id) {return stateUnsigned(id)==stableId;}),tombstones.end());
    auto& restored=effect.objects.front();
    if (const auto overrides=instance->find("controlOverrides");overrides!=instance->end() && overrides->contains(controlId)) {
        const auto value=userEditCanonicalOverride(overrides->at(controlId),*control);
        if (value.contains("defaultValue")) restored.transform.active=value.at("defaultValue").get<bool>();
    }
    if (const auto overrides=instance->find("userOverrides");overrides!=instance->end() && overrides->contains(controlId))
        restored.transform.active=overrides->at(controlId).get<bool>();
    remapScene(effect,{{stableId,runtime}});
    candidate.objects.push_back(std::move(effect.objects.front()));
    candidate.links.push_back({detail,runtime});
    std::erase_if(effect.particleDefinitions,[&](const auto& value) {
        return findAssetParticleDefinition(candidate,scope,value.id)!=nullptr;
    });
    std::erase_if(effect.audio.playlists,[&](const auto& value) {
        return findAudioPlaylist(candidate.audio,scope,value.id)!=nullptr;
    });
    mergeAssetParticleState(candidate,effect);
    mergeAssetAudioState(candidate,effect);
    setMetadata(candidate,info);
    return {S_OK,L"하위 장면 효과와 에셋 옵션을 복구했습니다.",std::move(candidate),Json::array(),
        Json::array({{{"kind","detail-open-effect-restored"},{"instanceId",instanceId},{"controlId",controlId},
            {"detailId",stateWireUnsigned(detail)},{"objectId",stateWireUnsigned(runtime)},{"particleBindings",particle},
            {"audioBindings",audio}}})};
}
