// Included by the isolated permanent-delete fixture after its usual worker helpers.
fs::path installRetainedBlockerImage(const fs::path& root,const std::string& asset) {
    // One opaque 24-bit BMP pixel including scanline padding.
    std::string bitmap(58,'\0');
    bitmap[0]='B';bitmap[1]='M';bitmap[2]=58;bitmap[10]=54;bitmap[14]=40;
    bitmap[18]=bitmap[22]=bitmap[26]=1;bitmap[28]=24;bitmap[34]=4;
    bitmap[54]=9;bitmap[55]=17;bitmap[56]=32;
    const auto original=root/L"fixture-input"/L"owned-image.bmp";
    write(original,bitmap);
    const auto filename=digest(bitmap)+".whasset";
    const auto packed=original.parent_path()/profile_detail::path(filename);
    const auto sourceKey=managedImageKey(original.parent_path(),packed);
    check(sourceKey.has_value(),"derive the native binary key from the hashed fixture image filename");
    auto pixels=std::make_shared<DecodedImage>();
    pixels->width=pixels->height=1;pixels->stride=4;pixels->pixels={9,17,32,255};
    try {
        check(static_cast<bool>(writeImageAsset(packed,original,*sourceKey,std::move(pixels),{})),"prepare valid isolated image payload");
    } catch (const std::wstring& message) {
        throw std::runtime_error("prepare valid isolated image payload: "+profile_detail::utf8(message));
    }
    const auto sha256=profile_detail::hash(packed);
    const auto retained=repository::managedPath(root,"image",filename,sha256);
    write(retained,read(packed));
    repository::writeIndex(root,{{"format",repository::format},{"version",1},{"entries",json::array({
        registration(asset,"Owned image",filename,sha256)})}});
    return retained;
}

bool hasNamedDeleteBlocker(const json& plan,const char* kind,const char* name) {
    return std::ranges::any_of(plan.at("blockers"),[&](const auto& blocker) {
        return blocker.at("kind")==kind && blocker.at("name")==name;
    });
}

void installedFolderBlocksAssetDeletion(const fs::path& root) {
    ProbeState source;
    source.objects.push_back(rectangle(1,L"Installed asset object",90,130));
    const auto [asset,unused]=registerAsset(root,source,"Folder dependency fixture asset");
    const auto package=root/L"library"/L"assets"/profile_detail::path(asset)/L"versions"/L"40";
    const auto manifest=package/L"manifest.json";
    ProbeState scene;
    initializeSceneIdentity(scene);
    const auto scenePath=root/L"probe-state.bin",catalog=root/L"library"/L"catalog.json";
    auto remaining=rectangle(2,L"Open installed folder",168,145);
    remaining.basic.clickAction=LaunchAction{package.wstring(),false,LaunchType::Folder,{}};
    scene.objects.push_back(std::move(remaining));
    scene.nextObjectId=3;
    check(SUCCEEDED(saveVerifiedProbeState(scenePath,scene)),"save a surviving folder launch using the retiring directory");
    const auto loaded=loadProbeState(scenePath);
    check(SUCCEEDED(loaded.code) && loaded.found,"read the saved launch action");
    const auto originalScene=read(scenePath),originalCatalog=read(catalog),originalManifest=read(manifest);
    LibraryService service(nullptr,0,root,scenePath);
    initialize(service);
    const auto plan=planSummary(invoke(service,loaded.state,
        {{"action","asset.planDeletePermanently"},{"id",asset}},"plan-installed-folder"));
    check(plan.at("canApply")==false && plan.at("blockers").at(0).at("kind")=="current-object",
        "a surviving folder launch blocks retirement of its target directory");
    const auto blocked=invoke(service,loaded.state,
        {{"action","asset.deletePermanently"},{"id",asset},{"planToken",plan.at("planToken")}},"apply-installed-folder");
    check(!blocked.durable && blocked.result.errorCode=="ASSET_PERMANENT_DELETE_BLOCKED" &&
        read(scenePath)==originalScene && read(catalog)==originalCatalog && read(manifest)==originalManifest,
        "a matching blocked plan keeps the installed folder, catalog and scene");
}

void presetLaunchBlocksAssetDeletion(const fs::path& root) {
    constexpr auto presetName="Preset with a folder launch";
    ProbeState source;
    source.objects.push_back(rectangle(1,L"Installed target object",90,130));
    const auto [target,unused]=registerAsset(root,source,"Preset folder target asset");
    const auto targetFolder=root/L"library"/L"assets"/profile_detail::path(target)/L"versions"/L"40";
    const auto manifest=targetFolder/L"manifest.json";
    const auto scenePath=root/L"probe-state.bin",catalog=root/L"library"/L"catalog.json";
    const json launch={{"type","folder"},{"path",profile_detail::utf8(targetFolder.wstring())}};

    ProbeState dependent;
    initializeSceneIdentity(dependent);
    auto launcher=rectangle(1,L"Public folder launcher",120,160);
    launcher.basic.editExposure.emplace();
    launcher.basic.clickAction=LaunchAction{root.wstring(),false,LaunchType::Folder,{}};
    dependent.objects.push_back(std::move(launcher));
    const json controls=json::array({{{"id","open-folder"},{"field","click.target"},{"kind","launchTarget"},
        {"label","Folder"},{"target",{{"objectId",1}}}}});
    fs::path archivePath;
    {
        AssetLibrary library(root);
        auto registered=library.execute({{"action","asset.saveSelection"},{"name","Independent launch asset"},
            {"userControls",controls}},dependent,{1});
        check(SUCCEEDED(registered.code) && registered.scene.has_value(),"save independent asset with an exposed launch target");
        const auto& scene=*registered.scene;
        const auto dependentId=json::parse(scene.libraryMetadata).at("instances").at(0).at("assetId").get<std::string>();
        check(dependentId!=target,"preset placement belongs to an independent asset");
        const auto saved=library.execute({{"action","preset.save"},{"name","Preset launch fixture seed"}},scene,{});
        check(SUCCEEDED(saved.code),"save an ordinary preset for the independent asset");
        const auto seedCatalog=json::parse(read(catalog));
        const auto seedArchive=profile_detail::path(seedCatalog.at("presets").at(0).at("file").get<std::string>());
        library_detail::ZipReader seed(profile_detail::ioPath(seedArchive));
        auto importedManifest=json::parse(seed.read("manifest.json"));
        const auto presetId=newStateIdentity();
        importedManifest["id"]=presetId;
        importedManifest["name"]=presetName;
        importedManifest.at("placements").at(0).at("publicValues")["launch"]=launch;
        importedManifest.erase("hash");
        importedManifest["hash"]=digest(importedManifest.dump());
        const auto importManifestPath=root/L"fixture-input"/L"manifest.json";
        const auto importArchive=importManifestPath.parent_path()/L"launch.hudpreset";
        write(importManifestPath,importedManifest.dump());
        {
            library_detail::ZipWriter package(profile_detail::ioPath(importArchive));
            package.addFile("manifest.json",profile_detail::ioPath(importManifestPath));
            package.finish();
        }
        const auto imported=library.execute({{"action","preset.importLocal"},
            {"path",profile_detail::utf8(importArchive.wstring())}},scene,{});
        check(SUCCEEDED(imported.code),"register a valid v6 preset with an external folder launch");
        const auto savedCatalog=json::parse(read(catalog));
        const auto& presets=savedCatalog.at("presets");
        const auto card=std::ranges::find_if(presets,[&](const auto& row){return row.at("id")==presetId;});
        check(card!=presets.end() && card->at("name")==presetName,"find the imported preset by its exact identity");
        archivePath=profile_detail::path(card->at("file").get<std::string>());
        library_detail::ZipReader archive(profile_detail::ioPath(archivePath));
        const auto savedManifest=json::parse(archive.read("manifest.json"));
        const auto& requirements=savedManifest.at("assetRequirements");
        check(savedManifest.at("version")==6 && savedManifest.at("hash")==importedManifest.at("hash") &&
            requirements.size()==1 && requirements.at(0).at("assetId")==dependentId &&
            savedManifest.at("placements").at(0).at("publicValues").at("launch")==launch,
            "the v6 archive records the folder path and pins only the independent asset");
    }

    ProbeState blank;
    initializeSceneIdentity(blank);
    check(SUCCEEDED(saveVerifiedProbeState(scenePath,blank)),"save the blank scene without the folder launcher");
    const auto loaded=loadProbeState(scenePath);
    check(SUCCEEDED(loaded.code) && loaded.found && loaded.state.objects.empty(),"read the empty approved scene");
    LibraryService service(nullptr,0,root,scenePath);
    initialize(service);
    const auto originalScene=read(scenePath),originalCatalog=read(catalog),originalArchive=read(archivePath),originalManifest=read(manifest);
    const auto plan=planSummary(invoke(service,loaded.state,
        {{"action","asset.planDeletePermanently"},{"id",target}},"plan-preset-folder-launch"));
    check(plan.at("canApply")==true && plan.at("blockers").empty(),"the fast plan excludes saved preset dependencies");
    const auto blocked=invoke(service,loaded.state,
        {{"action","asset.deletePermanently"},{"id",target},{"planToken",plan.at("planToken")}},"apply-preset-folder-launch");
    check(!blocked.result.diagnostics.empty() && hasNamedDeleteBlocker(blocked.result.diagnostics.front(),"preset",presetName),
        "the confirmed deletion detects the saved preset's folder launch on an empty scene");
    check(!blocked.durable && blocked.result.errorCode=="ASSET_PERMANENT_DELETE_BLOCKED" &&
        read(scenePath)==originalScene && read(catalog)==originalCatalog && read(archivePath)==originalArchive &&
        read(manifest)==originalManifest,"a blocked plan preserves the preset, installed asset, catalog and scene");
}

void namedAssetDeletionBlockers(const fs::path& root) {
    ProbeState source;
    auto exposed=rectangle(1,L"Exposed asset rectangle",90,130);
    exposed.basic.editExposure.emplace();
    source.selectedId=1;
    source.objects.push_back(std::move(exposed));
    const auto [asset,scene]=registerAsset(root,source,"Dependency fixture asset");
    const auto retained=installRetainedBlockerImage(root,asset);
    const auto scenePath=root/L"probe-state.bin",catalog=root/L"library"/L"catalog.json";
    const auto peer=root/L"probe-state-keep.bin",recovery=root/L"library"/L"recovery-scenes"/L"prior.bin";
    const auto manifest=root/L"library"/L"assets"/profile_detail::path(asset)/L"versions"/L"40"/L"manifest.json";
    ProbeState blank;
    initializeSceneIdentity(blank);
    check(SUCCEEDED(saveVerifiedProbeState(scenePath,blank)),"save a blank active scene for the dependency cases");
    const json request={{"action","asset.planDeletePermanently"},{"id",asset}};
    const auto priorImage=read(retained),priorScene=read(scenePath),priorManifest=read(manifest);
    std::vector<unsigned char> dependencyBytes;
    check(SUCCEEDED(encodeProbeState(scene,dependencyBytes)),"encode the independent saved asset scene");
    {
        LibraryService service(nullptr,0,root,scenePath);
        initialize(service);
        const auto plan=planSummary(invoke(service,blank,request,"plan-without-current-use"));
        check(plan.at("canApply")==true,"target has no blockers in the active empty scene");
        const auto beforeCatalog=read(catalog);
        const json apply={{"action","asset.deletePermanently"},{"id",asset},{"planToken",plan.at("planToken")}};
        for (const auto& [path,kind,name]:{
            std::tuple{peer,"saved-scene","probe-state-keep.bin"},
            std::tuple{recovery,"recovery-scene","prior.bin"}}) {
            write(path,std::string_view(reinterpret_cast<const char*>(dependencyBytes.data()),dependencyBytes.size()));
            const auto reopened=loadProbeState(path);
            check(SUCCEEDED(reopened.code) && reopened.found && reopened.state.sceneId==scene.sceneId,
                "cold-read the persisted asset dependency added after the fast plan");
            const auto result=invoke(service,blank,apply,kind);
            check(result.result.errorCode=="ASSET_PERMANENT_DELETE_BLOCKED" && !result.durable &&
                hasNamedDeleteBlocker(result.result.diagnostics.at(0),kind,name) &&
                read(catalog)==beforeCatalog && read(scenePath)==priorScene && read(manifest)==priorManifest && read(retained)==priorImage,
                "the full apply check reports the named saved or recovery scene and leaves original bytes in place");
            fs::remove(profile_detail::ioPath(path));
        }
    }
    {
        AssetLibrary library(root);
        const auto preset=library.execute({{"action","preset.save"},{"name","Preset dependent"}},scene,{});
        check(SUCCEEDED(preset.code),"persist a validated preset using the asset");
        ProbeState unrelatedSource;
        auto unrelatedObject=rectangle(1,L"Unrelated shelf entry",40,55);
        unrelatedObject.basic.editExposure.emplace();
        unrelatedSource.objects.push_back(std::move(unrelatedObject));
        const auto [otherAsset,shelfSource]=registerAsset(root,unrelatedSource,"Unrelated shelf asset");
        check(otherAsset!=asset,"register the unrelated shelf object on a separate asset");
        AssetLibrary refreshed(root);
        const auto unrelated=refreshed.execute({{"action","objectLibrary.save"},{"name","Unrelated shelf"}},shelfSource,{1});
        check(SUCCEEDED(unrelated.code),"force the local archive with a shelf item unrelated to the target");

        auto local=blank;
        auto opener=rectangle(1,L"Local folder opener",50,80);
        opener.basic.clickAction=LaunchAction{manifest.parent_path().wstring(),false,LaunchType::Folder,{}};
        local.objects.push_back(std::move(opener));
        local.nextObjectId=2;
        const auto localPreset=refreshed.execute({{"action","preset.save"},{"name","Local folder dependent"}},local,{});
        check(SUCCEEDED(localPreset.code),"persist a local preset with an independent folder launch");
        const auto localCard=refreshed.model().at("presets").back();
        library_detail::ZipReader archive(profile_detail::ioPath(profile_detail::path(localCard.at("file").get<std::string>())));
        const auto pins=json::parse(archive.read("manifest.json")).at("localScene").at("assetPins");
        check(pins.size()==1 && pins.at(0).at("assetId")==otherAsset,
            "the local preset pins only the unrelated shelf asset");
        const auto shelf=refreshed.execute({{"action","objectLibrary.save"},{"name","Shelf dependent"}},scene,{1});
        check(SUCCEEDED(shelf.code),"persist a verified object-library fragment using the asset");
    }
    {
        LibraryService service(nullptr,0,root,scenePath);
        initialize(service);
        const auto plan=planSummary(invoke(service,blank,request,"plan-with-saved-dependents"));
        check(plan.at("canApply")==true,"fast plan still allows confirmation on an unused current scene");
        const auto beforeCatalog=read(catalog);
        const auto result=invoke(service,blank,{{"action","asset.deletePermanently"},{"id",asset},
            {"planToken",plan.at("planToken")}},"apply-with-saved-dependents");
        check(result.result.errorCode=="ASSET_PERMANENT_DELETE_BLOCKED" && !result.durable &&
            hasNamedDeleteBlocker(result.result.diagnostics.at(0),"preset","Preset dependent") &&
            hasNamedDeleteBlocker(result.result.diagnostics.at(0),"preset","Local folder dependent") &&
            hasNamedDeleteBlocker(result.result.diagnostics.at(0),"object-library-item","Shelf dependent") &&
            read(catalog)==beforeCatalog && read(scenePath)==priorScene && read(retained)==priorImage,
            "apply enumerates saved preset and object-library references without mutating original files");
    }
    auto displayed=blank;
    auto remaining=rectangle(1,L"Independent object with retained asset image",168,145);
    remaining.basic.image=SavedImage{retained.wstring(),1,1};
    displayed.objects.push_back(std::move(remaining));
    displayed.nextObjectId=2;
    ++displayed.generation;
    check(SUCCEEDED(saveVerifiedProbeState(scenePath,displayed)),"save an independent object using the asset-managed image");
    const auto loaded=loadProbeState(scenePath);
    check(SUCCEEDED(loaded.code) && loaded.found,"cold-read the independently owned object's asset resource");
    LibraryService service(nullptr,0,root,scenePath);
    initialize(service);
    const auto plan=planSummary(invoke(service,loaded.state,request,"plan-current-resource-reference"));
    check(plan.at("canApply")==false && plan.at("blockers").at(0).at("kind")=="current-object",
        "fast plan blocks an independent object referencing the retained asset image");
    const auto blocked=invoke(service,loaded.state,{{"action","asset.deletePermanently"},{"id",asset},
        {"planToken",plan.at("planToken")}},"apply-current-resource-reference");
    check(!blocked.durable && blocked.result.errorCode=="ASSET_PERMANENT_DELETE_BLOCKED" && read(retained)==priorImage,
        "confirmed deletion preserves the active object's retained image");
}
