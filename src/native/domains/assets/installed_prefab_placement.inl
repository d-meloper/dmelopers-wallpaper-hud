LibraryResult LibraryManager::Impl::placeInstalledPrefab(const Json& command,const ProbeState& current,
    PlacementPackages* placementPackages) {
    using namespace edit_mode;
    if (!writable) throw E_ACCESSDENIED;
    if (current.sceneId.empty() || current.sceneId!=command.at("sceneId").get_ref<const std::string&>() ||
        current.generation!=stateUnsigned(command.at("expectedGeneration")))
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (!asset_script::readWorkspace(current).is_null()) throw E_ACCESSDENIED;

    const auto assetId=stringField(command,"id");
    const auto prefabId=stringField(command,"prefabId");
    const auto expectedInstance=stringField(command,"instanceId");
    const auto expectedHash=stringField(command,"hash");
    const auto revision=revisionField(command,"revision");
    if (!safeId(assetId) || !safeId(prefabId) || !isPrefabDigest(expectedHash) ||
        (!expectedInstance.empty() && !safeId(expectedInstance))) throw E_INVALIDARG;
    const auto& card=findAsset(assetId);
    auto info=metadata(current);
    auto& instances=info.at("instances");
    auto active=std::ranges::find_if(instances,[&](const auto& row){return row.at("assetId")==assetId;});
    const bool alreadyPlaced=active!=instances.end();
    if (alreadyPlaced) {
        if (active->at("id")!=expectedInstance || active->at("hash")!=expectedHash ||
            revisionField(*active,"revision")!=revision ||
            std::any_of(std::next(active),instances.end(),[&](const auto& row){return row.at("assetId")==assetId;}))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    } else if (!expectedInstance.empty() || revisionField(card,"latestRevision")!=revision ||
        std::ranges::none_of(card.at("revisions"),[&](const auto& row) {
            return revisionField(row,"revision")==revision && row.at("hash")==expectedHash;
        })) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);

    auto directory=versionPath(assetId,revision);
    auto package=alreadyPlaced?readExactInstancePackage(*active,&directory):readPackage(directory);
    auto& [stable,manifest]=package;
    if (manifest.at("assetId")!=assetId || manifest.at("hash")!=expectedHash ||
        revisionField(manifest,"revision")!=revision) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (!alreadyPlaced && builtin_asset::isId(assetId) && (!builtinAssetPin.is_object() ||
        builtinAssetPin.at("devRevision")!=manifest.at("devRevision") || builtinAssetPin.at("hash")!=manifest.at("hash")))
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    retainPlacementPackage(placementPackages,directory,package);
    const auto* source=assetEditModeDeclaration(manifest.at("assetScripts"));
    if (!source) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    InstancePolicy policy;
    policy.assetId=assetId;
    policy.revision=revision;
    policy.declaration=parseAssetMenuDeclaration(*source);
    const auto& prefabs=policy.declaration.prefabs;
    const auto selected=std::ranges::find(prefabs,prefabId,&PrefabDefinition::id);
    if (selected==prefabs.end() || !menuCreationPrefab(policy.declaration,*selected)) throw E_ACCESSDENIED;

    Placement placement;
    placement.instanceId=expectedInstance;
    const auto& position=command.at("placement");
    placement.localPoint={position.at("x").get<double>(),position.at("y").get<double>()};
    placement.monitorId=wide(position.at("monitor").get_ref<const std::string&>());
    if (!std::isfinite(placement.localPoint.x) || !std::isfinite(placement.localPoint.y) ||
        !validTextString(placement.monitorId)) throw E_INVALIDARG;
    const auto layer=stateUnsigned(position.at("layer")),display=stateUnsigned(position.at("position"));
    if (layer>static_cast<unsigned>(SortingLayer::InventoryHighlight) ||
        display>static_cast<unsigned>(ObjectPosition::Topmost)) throw E_INVALIDARG;
    placement.sortingLayer=static_cast<SortingLayer>(layer);
    placement.position=static_cast<ObjectPosition>(display);
    placement.behindDesktopIcons=position.at("behindDesktopIcons").get<bool>();
    const auto details=detail_scene::readRegistry(info);
    const scene_detail::SceneIndex currentIndex(current);
    if (position.contains("detail")) {
        placement.parent=stateUnsigned(position.at("detail"));
        if (!details.isContent(*placement.parent) || !currentIndex.find(*placement.parent))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto world=resolveTransformPaths(currentIndex.graph,std::span(&*placement.parent,1),
            [&](ObjectId id,const Object*) -> std::optional<Object> {return currentIndex.objects.at(id)->transform;});
        if (!world) throw E_INVALIDARG;
        if (!setChildPlacementPoint(placement,world->at(*placement.parent))) throw E_INVALIDARG;
    }

    auto gallery=manifest.contains(asset_gallery::manifestField)?asset_gallery::readPackage(manifest):
        asset_gallery::emptyDefaults(assetId,expectedHash);
    if (manifest.contains(asset_gallery::manifestField)) gallery.packageRoot=profile_detail::normalized(directory);
    policy.galleryDefaults=std::make_shared<const asset_gallery::Defaults>(std::move(gallery));

    const auto definitionFor=[&](const PrefabDefinition& prefab) {
        auto definition=assetPublicDefinition(stable,manifest,{assetId,revision,prefab.id});
        if (!definition || definition->sourceObjectId) throw E_INVALIDARG;
        return std::move(*definition);
    };
    // The same published recipes are consumed by group member and type
    // editing. Retain only their required hover/text display helpers.
    std::set<ObjectId> required;
    bool usesItemTooltip=false;
    for (const auto* related:menuCreationFamily(policy.declaration,*selected)) {
        const auto& prefab=*related;
        auto definition=definitionFor(prefab);
        required.insert(definition.requiredObjects.begin(),definition.requiredObjects.end());
        usesItemTooltip|=definition.object.custom.item.has_value() || definition.object.custom.slot.has_value();
        if (!prefab.image) continue;
        materializePublicDefinition(definition,manifest);
        if (!definition.object.basic.image) throw E_INVALIDARG;
        policy.managedImagePaths.emplace(prefab.image->path,definition.object.basic.image->path);
        if (const auto* skin=policy.galleryDefaults->prefabImage(prefab.id,pathValue(prefab.image->path),
            prefab.slotAppearance.has_value())) policy.refreshedImagePaths.emplace(prefab.id,
                asset_resource_paths::retainedImagePath(root,skin->runtimeFile,skin->sha256).wstring());
    }
    if (usesItemTooltip) for (const auto& tooltip:{policy.declaration.desktopItemTooltip,policy.declaration.detailSceneItemTooltip})
        if (tooltip) required.insert({tooltip->display,tooltip->text});

    if (alreadyPlaced) for (const auto& [key,runtime]:active->at("elements").items()) {
        const auto id=stateUnsigned(runtime);
        if (currentIndex.find(id)) policy.runtimeObjects.emplace(stateUnsigned(Json(key)),id);
    }
    if (alreadyPlaced && usesItemTooltip && placement.parent)
        policy.detailTooltips=object_library::fragment_detail::verifiedDetailTooltips(
            current,*active,stable,manifest,policy.declaration,root);
    auto candidate=current;
    AssetDisplayHelpers helpers;
    if (!required.empty() && !std::ranges::all_of(required,[&](ObjectId id){return policy.runtimeObjects.contains(id);})) {
        const auto layout=alreadyPlaced?active->at("layoutId").get<std::string>():std::string("default");
        applyLayout(stable,manifest,layout,root);
        helpers=prepareAssetDisplayHelpers(candidate,stable,required,policy.runtimeObjects);
    }

    if (!alreadyPlaced) {
        auto instance=instanceFor(helpers.scene,helpers.ids,assetId,revision,"default",directory,&manifest);
        placement.instanceId=instance.at("id").get<std::string>();
        auto& tombstones=instance.at("tombstones");
        for (const auto& object:stable.objects)
            if (!helpers.ids.contains(object.id)) tombstones.push_back(object.id);
        instances.push_back(std::move(instance));
    } else {
        extendAssetDisplayBaseline(*active,helpers);
    }

    if (!helpers.added.empty()) {
        appendAssetDisplayHelpers(candidate,std::move(helpers));
        finalizeManagedOrders(current,candidate);
    }
    setMetadata(candidate,info);
    SceneScope scope;
    scope.sceneId=candidate.sceneId;
    scope.verifiedCreationInstance=SceneScope::VerifiedCreationInstance{placement.instanceId,assetId};
    policy.addPlacementOwners(scope.owners,placement.instanceId);
    const scene_detail::SceneIndex index(candidate);
    const bool english=command.at("english").get<bool>();
    const auto node=prepareCreationRecipeNode(policy,*selected,candidate,index.graph,placement,english);
    auto change=insertObjects(candidate,scope,std::span(&node,1),placement,{},SceneCandidateEncoding::DeferToCommit);
    if (FAILED(change.code) || !change.candidate || !change.selection || change.selection->empty())
        throw FAILED(change.code)?change.code:E_UNEXPECTED;
    auto selection=Json::array();
    for (const auto id:*change.selection) selection.push_back(stateWireUnsigned(id));
    return {S_OK,english?L"Object added.":L"객체를 추가했습니다.",std::move(change.candidate),Json::array(),
        Json::array({{{"kind","object-library-placement"},{"selection",std::move(selection)}}})};
}
