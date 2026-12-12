// The existing Studio development-source replacement owns this migration's journal.
Json LibraryManager::Impl::migrateSpongePrefabPlacements(ProbeState& scene,const Json& previous,const Json& replacement,
    const Json& floor,bool applying) {
    const std::string assetId(spongePrefabAssetId);
    const auto& from=previous.at("hash").get_ref<const std::string&>();
    const auto& to=replacement.at("hash").get_ref<const std::string&>();
    const auto directory=versionPath(assetId,developmentContentRevision);
    auto info=metadata(scene);
    auto binding=info.find("presetBinding");
    const auto oldFile=exactAssetImagePath(floor);
    const auto& fileSha=floor.at("sha256").get_ref<const std::string&>();
    if (fileHash(oldFile)!=fileSha) throw HRESULT_FROM_WIN32(ERROR_CRC);
    const auto& runtimeFile=floor.at("runtimeFile").get_ref<const std::string&>();
    const auto customPath="custom/image/"+fileSha+"/"+runtimeFile;
    Json presets=Json::array(),items=Json::array();

    for (auto& card:catalog.at("presets")) {
        if (card.value("deleted",false) || revisionField(card,"latestRevision")!=developmentContentRevision) continue;
        const auto version=std::ranges::find_if(card.at("revisions"),[](const auto& row) {
            return revisionField(row,"revision")==developmentContentRevision && canWritePublicPreset(developmentContentRevision,row) &&
                preset_format::supportsPackageVersion(row.value("packageVersion",0u));
        });
        if (version==card.at("revisions").end() || !std::ranges::any_of(version->at("assetRequirements"),[&](const Json& row) {
            return row.at("assetId")==assetId && row.at("sourceRevision")=="r1.dev.40";
        })) continue;
        profileCancellationPoint();
        const auto& id=card.at("id").get_ref<const std::string&>();
        const auto path=hudPackPath(id,developmentContentRevision);
        auto preset=readHudPackManifest(path);
        const auto originalHash=preset.at("hash").get<std::string>();
        const auto originalFile=preset.at("_fileHash").get<std::string>();
        if (!canWritePublicPreset(developmentContentRevision,preset) || originalHash!=version->at("hash").get_ref<const std::string&>() ||
            preset.at("id")!=id || fileHash(path)!=originalFile) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto& custom=preset.at("custom");
        const auto existing=std::ranges::find_if(custom,[&](const Json& row) {
            return row.at("type")=="image" && row.at("sha256")==fileSha;
        });
        const bool addCustom=existing==custom.end();
        const auto archivePath=addCustom?customPath:existing->at("path").get<std::string>();
        std::size_t changed=0;
        for (auto& placement:preset.at("placements")) {
            const auto source=presetOrigin(placement.at("source"));
            if (source.assetId!=assetId || source.revision!=developmentContentRevision || source.prefabId!=spongePrefabImageId ||
                placement.at("bindOriginal")==true || placement.at("publicValues").contains("image") ||
                presetResourceSelections(placement).contains("image")) continue;
            placement["resourceSelections"]["image"]={{"source","custom"},{"type","image"},{"path",archivePath},{"required",true}};
            ++changed;
        }
        if (!changed) continue;
        if (addCustom) preset.at("custom").push_back({{"path",archivePath},{"type","image"},
            {"name",floor.at("names").at(0)},{"sha256",fileSha},{"runtimeFile",runtimeFile}});
        preset.erase("_settings");
        preset.erase("_fileHash");
        preset.erase("hash");
        validatePresetStructure(preset);
        preset["hash"]=textHash(preset.dump());
        presets.push_back({{"id",id},{"previousHash",originalHash},{"fileHash",originalFile},
            {"hash",preset.at("hash")},{"placements",changed}});
        if (binding!=info.end() && binding->at("id")==id && binding->at("devRevision")=="r1.dev.40" &&
            binding->at("hash")==originalHash) (*binding)["hash"]=preset.at("hash");
        if (!applying) continue;

        const auto stage=makeStage();
        ZipReader input(profile_detail::ioPath(profileReadPath(path)));
        const auto destination=profileWritePath(path);
        writeText(stage/L"manifest.json",preset.dump(2));
        ZipWriter output(profile_detail::ioPath(destination));
        output.addFile("manifest.json",profile_detail::ioPath(stage/L"manifest.json"));
        bool hasFloor=false;
        for (const auto& [member,_]:input.entries()) {
            if (member=="manifest.json") continue;
            hasFloor|=member==archivePath;
            if (!safePackageName(member)) throw E_INVALIDARG;
            const auto copy=stage/pathValue(member);
            std::filesystem::create_directories(profile_detail::ioPath(copy.parent_path()));
            input.extract(member,profile_detail::ioPath(copy));
            output.addFile(member,profile_detail::ioPath(copy));
        }
        if (!hasFloor) output.addFile(archivePath,profile_detail::ioPath(profileReadPath(oldFile)));
        output.finish();
        (*version)["hash"]=preset.at("hash");
        const auto verified=readHudPackManifest(path);
        if (verified.at("hash")!=preset.at("hash")) throw HRESULT_FROM_WIN32(ERROR_CRC);
    }

    const auto package=readPackage(directory);
    const auto& [stable,verified]=package;
    if (verified.at("hash")!=to) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    object_library::Store store(root);
    for (const auto& id:store.itemsForPackage(assetId,from)) {
        profileCancellationPoint();
        auto saved=store.load(id);
        auto fragmentInfo=metadata(saved.scene);
        auto& instances=fragmentInfo.at("instances");
        if (instances.size()!=1) throw E_INVALIDARG;
        if (!snapshotPackageMatches(instances.front(),previous)) continue;
        auto prior=instances.front();
        auto destination=instanceFor(stable,{},assetId,developmentContentRevision,"default",directory);
        destination["id"]=prior.at("id");
        const auto verify=[&](Json& pin) {return readExactInstancePackage(pin);};
        auto origins=object_library::fragment_detail::migrateCopyOrigins(saved.scene,edit_mode::readSceneEditsFromJson(fragmentInfo),
            prior,destination,package,verify,false);
        auto instance=object_library::fragment_detail::shelfInstance(destination,saved.scene,origins,true);
        instances.front()=std::move(instance);
        edit_mode::writeSceneEditsToJson(fragmentInfo,origins);
        items.push_back({{"id",id},{"previousSceneHash",textHash(Json::array({sceneJson(saved.scene),saved.scene.libraryMetadata}).dump())}});
        if (!applying) continue;
        rebaseAssetCopyPlayback(saved.scene,ProbeState{},prior,destination);
        setMetadata(saved.scene,fragmentInfo);
        object_library::fragment_detail::verifyResources(saved.scene,saved.context.at("resources"),root,false);
        store.replaceFragment(id,saved.scene,saved.context);
    }
    if (applying && !presets.empty()) saveCatalog();
    if (!presets.empty() && binding!=info.end()) setMetadata(scene,info);
    return {{"assetId",assetId},{"previousHash",from},{"hash",to},{"presets",std::move(presets)},{"objectLibrary",std::move(items)}};
}
