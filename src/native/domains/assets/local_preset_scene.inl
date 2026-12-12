// Only the live layout is a Studio scene. Shelf entries use the independent item codec.
namespace {
constexpr auto localPresetKey="localScene";
constexpr auto localSceneFile="local/scene.bin";
constexpr std::uint64_t localResourceLimit=512ull*1024*1024;

std::string localItemFile(const Json& item,std::string_view leaf) {
    return "local/objects/"+item.at("id").get<std::string>()+"/"+std::string(leaf);
}

object_library::Store::Fragment readLocalPresetItem(ZipReader& zip,const Json& item) {
    auto data=object_library::decodeItem(Json::parse(zip.read(localItemFile(item,"item.json"),stateLimits::sceneBytes)));
    if (data.context.at("roots").size()!=item.at("memberCount").get<std::size_t>()) throw E_INVALIDARG;
    return data;
}

void writeLocalPresetItem(ZipWriter& zip,const Path& scratch,Json& item,const ProbeState& scene,const Json& context) {
    const auto bytes=object_library::encodeItem(scene,context).dump();
    if (bytes.size()>stateLimits::sceneBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    writeText(scratch,bytes);
    zip.addFile(localItemFile(item,"item.json"),profile_detail::ioPath(scratch));
    item["itemHash"]=textHash(bytes);
}

// Ignore only transient linkage for deduplication. The complete stored item,
// including its relative paint order, stays authoritative for object content.
std::string presetItemIdentity(const ProbeState& fragment,const Json& context,std::string_view kind,
    std::size_t members,bool portable) {
    auto item=object_library::encodeItem(fragment,context);
    auto& links=item.at("context");
    links.erase("sourceSceneId");
    if (portable) for (auto& [_,reference]:links.at("detailReferences").items()) reference.erase("id");
    return textHash(Json::array({std::move(item),kind,members}).dump());
}

bool localResourceName(const std::string& name) {
    return safePackageName(name) && (name.starts_with("images/") || name.starts_with("audio/") ||
        name.starts_with("fonts/") || name.starts_with("asset-resources/"));
}

using LocalPresetMembers=std::map<std::string,std::pair<std::string,std::uint64_t>>;
LocalPresetMembers localPresetMembers(const Json& manifest) {
    const auto contract=contentContract(manifest);
    const auto& capabilities=contract.requirements.requiredCapabilities;
    const bool required=std::ranges::find(capabilities,content::localPresetSceneCapability)!=capabilities.end();
    const auto local=manifest.find(localPresetKey);
    if (required!=(local!=manifest.end())) throw E_INVALIDARG;
    LocalPresetMembers members;
    if (!required) return members;
    if (contract.origin.kind==content::OriginKind::Published || !local->is_object() ||
        !manifest.at("placements").empty() || !manifest.at("instances").empty() ||
        !manifest.at("assetRequirements").empty() || manifest.contains(presetDetailScenesKey)) throw E_INVALIDARG;
    const auto add=[&](const std::string& name,const Json& value,std::uint64_t limit) {
        const auto& hash=value.get_ref<const std::string&>();
        if (!presetDigest(hash)) throw E_INVALIDARG;
        members.emplace(name,std::pair{hash,limit});
    };
    auto source=pathValue(local->at("sourceRoot").get<std::string>());
    if (!source.is_absolute() || source.native().find(L'\0')!=std::wstring::npos) throw E_INVALIDARG;
    if (!local->at("objectCount").is_number_unsigned() ||
        local->at("objectCount").get<std::size_t>()>stateLimits::objects) throw E_INVALIDARG;
    add(localSceneFile,local->at("sceneHash"),stateLimits::sceneBytes);
    const auto& items=local->at("objectLibrary");
    const auto& details=local->at("detailScenes");
    const auto& resources=local->at("resources");
    const auto& pins=local->at("assetPins");
    if (!items.is_array() || items.size()>stateLimits::objects || !details.is_array() ||
        details.size()>stateLimits::objects || !resources.is_object() || resources.size()>stateLimits::links ||
        !pins.is_array() || pins.size()>stateLimits::objects)
        throw E_INVALIDARG;
    for (const auto& pin:pins) {
        const auto& id=pin.at("assetId").get_ref<const std::string&>();
        if (!safeId(id) || !presetDigest(pin.at("hash").get_ref<const std::string&>()) ||
            presetSourceRevision(pin.at("devRevision"))!=revisionField(pin,"revision")) throw E_INVALIDARG;
    }
    std::set<std::string> ids;
    for (const auto& item:items) {
        const auto id=item.at("id").get<std::string>();
        const auto count=item.at("memberCount").get<std::size_t>();
        if (!safeId(id) || !ids.insert(id).second ||
            !object_library::Store::validStoredName(item.at("name").get_ref<const std::string&>()) ||
            !count || count>stateLimits::objects || (!item.at("grouped").get<bool>() && count!=1)) throw E_INVALIDARG;
        if (item.contains("sceneHash") || item.contains("contextHash")) throw E_INVALIDARG;
        add(localItemFile(item,"item.json"),item.at("itemHash"),stateLimits::sceneBytes);
        if (item.contains("previewHash")) add(localItemFile(item,"preview.png"),item.at("previewHash"),128*1024);
    }
    ids.clear();
    for (const auto& detail:details) {
        const auto id=detail.at("id").get<std::string>();
        if (!safeId(id) || !ids.insert(id).second || !detail_scene::validName(wide(detail.at("name").get<std::string>())) ||
            !detail.at("openers").is_array() || detail.at("openers").size()>stateLimits::objects)
            throw E_INVALIDARG;
        for (const auto& opener:detail.at("openers"))
            if (!opener.at("name").is_string() || !validTextString(wide(opener.at("name").get<std::string>())))
                throw E_INVALIDARG;
    }
    for (const auto& [name,hash]:resources.items()) {
        if (!localResourceName(name)) throw E_INVALIDARG;
        add("local/resources/"+hash.get<std::string>(),hash,localResourceLimit);
    }
    return members;
}

std::string localResourceRelative(const Path& sourceRoot,const Path& file) {
    const auto absolute=(sourceRoot/profile_detail::logicalPath(file)).lexically_normal();
    if (!profile_detail::within(sourceRoot,absolute)) throw E_ACCESSDENIED;
    auto child=absolute.begin();
    std::advance(child,std::distance(sourceRoot.begin(),sourceRoot.end()));
    Path relative;
    for (;child!=absolute.end();++child) relative/=*child;
    const auto name=narrow(relative.generic_wstring());
    if (!localResourceName(name)) throw E_ACCESSDENIED;
    return name;
}

std::set<std::string> localResourceReferences(ProbeState scene,const Path& root) {
    // Asset baselines are supplied by exact installed packages. Only live
    // resource paths and the personal-gallery underlay travel in this archive.
    auto info=scene.libraryMetadata.empty()?Json::object():parseSceneLibraryMetadata(scene.libraryMetadata);
    info["instances"]=Json::array();
    scene.libraryMetadata=info.dump();
    std::set<std::string> result;
    for (const auto& path:sceneResourcePaths(scene))
        if (!path.empty()) result.insert(localResourceRelative(root,Path(path)));
    return result;
}

Json localDetailChoices(const ProbeState& scene) {
    const auto info=scene.libraryMetadata.empty()?Json::object():parseSceneLibraryMetadata(scene.libraryMetadata);
    const auto registry=detail_scene::readRegistry(info);
    const edit_mode::scene_detail::SceneIndex index(scene);
    Json rows=Json::array();
    for (const auto id:registry.contents) {
        const auto& name=index.objects.at(id)->name;
        Json openers=Json::array();
        for (const auto& object:scene.objects) {
            const auto& action=object.basic.clickAction;
            if (action && action->type==LaunchType::DetailScene && action->path==name)
                openers.push_back({{"name",narrow(object.name)}});
        }
        rows.push_back({{"id",std::to_string(id)},{"name",narrow(name)},{"openers",std::move(openers)}});
    }
    return rows;
}

ProbeState readLocalPresetState(ZipReader& zip,const Path& stage,const std::string& member) {
    const auto file=stage/L"local-probe-state.bin";
    zip.extract(member,profile_detail::ioPath(file));
    auto loaded=loadProbeState(file);
    if (FAILED(loaded.code)) throw loaded.code;
    if (!loaded.found) throw E_INVALIDARG;
    return std::move(loaded.state);
}

Json writeLocalPresetState(ZipWriter& zip,const Path& stage,const std::string& member,const ProbeState& scene) {
    // Fragment serialization does not publish a profile's custom resource layer.
    const auto file=stage/L"scene.bin";
    const auto saved=[&] {
        if (scene.libraryMetadata.find(detail_scene::presetOriginsKey)==std::string::npos) return saveVerifiedProbeState(file,scene);
        auto packed=scene;
        auto info=metadata(packed);
        if (info.erase(detail_scene::presetOriginsKey)) setMetadata(packed,info);
        return saveVerifiedProbeState(file,packed);
    }();
    if (FAILED(saved)) throw saved;
    zip.addFile(member,profile_detail::ioPath(profileReadPath(file)));
    return fileHash(file);
}

void collectLocalResourceNames(std::set<std::string>& names,const ProbeState& scene,const Path& root) {
    auto referenced=localResourceReferences(scene,root);
    names.merge(referenced);
}

void collectLocalAssetPins(Json& pins,const ProbeState& scene) {
    const auto info=metadata(scene);
    for (const auto& instance:info.at("instances")) {
        auto pin=presetKnownFields(instance,{"assetId","hash","revision","devRevision"});
        if (std::ranges::find(pins,pin)==pins.end()) pins.push_back(std::move(pin));
    }
}

Json exportChoices(const Json& manifest) {
    Json result={{"kind","preset-export-plan"},{"hash",manifest.at("hash")},
        {"objectLibrary",Json::array()},{"detailScenes",Json::array()}};
    if (const auto local=manifest.find(localPresetKey);local!=manifest.end()) {
        for (const auto& item:local->at("objectLibrary"))
            result["objectLibrary"].push_back({{"id",item.at("id")},{"name",item.at("name")}});
        result["detailScenes"]=local->at("detailScenes");
        return result;
    }
    if (const auto portable=manifest.find("objectLibrary");portable!=manifest.end())
        for (const auto& item:*portable)
            result["objectLibrary"].push_back({{"id",item.at("id")},{"name",item.at("name")}});
    const auto details=manifest.find(presetDetailScenesKey);
    if (details==manifest.end()) return result;
    std::map<std::string,std::string> names;
    for (const auto& object:manifest.at("placements"))
        names.emplace(object.at("id").get<std::string>(),object.at("name").get<std::string>());
    for (const auto& section:details->at("sections")) {
        Json openers=Json::array();
        const auto& name=section.at("name").get_ref<const std::string&>();
        for (const auto& launch:details->at("launches")) {
            if (launch.at("name")!=name) continue;
            const auto placement=launch.at("object").value("placementId",std::string{});
            openers.push_back({{"name",names.contains(placement)?names.at(placement):name}});
        }
        result["detailScenes"].push_back({{"id",textHash(name)},{"name",name},{"openers",std::move(openers)}});
    }
    return result;
}

bool localPresetUsesImageColorFill(const ProbeState& scene) {
    return std::ranges::any_of(scene.objects,[](const SavedObject& object) {
        return object.basic.image && object.basic.image->colorFill!=ImageColorFill{};
    });
}
}

bool LibraryManager::Impl::needsLocalPresetScene(const ProbeState& scene) {
    if (localPresetUsesImageColorFill(scene)) return true;
    if (!object_library::Store(root).model().empty()) return true;
    const auto info=metadata(scene);
    const auto details=detail_scene::readRegistry(info);
    if (std::ranges::any_of(details.contents,[&](ObjectId id) {
        return std::ranges::none_of(info.at("instances"),[&](const Json& instance) {
            return std::ranges::any_of(instance.at("elements"),[&](const Json& element) {
                return stateUnsigned(element)==id;
            });
        });
    })) return true;
    return std::ranges::any_of(info.at("instances"),[](const Json& instance) {
        return instance.contains("attachmentIds") && !instance.at("attachmentIds").empty();
    });
}

Json LibraryManager::Impl::saveLocalHudPackPackage(const Path& target,const ProbeState& scene,
    const std::string& id,const std::string& name,const Json& command,const std::optional<content::ContentContract>& previous,
    const std::string* verifiedSettings,const std::vector<PresetLibraryExportItem>* libraryItems) {
    const auto revision=presetSourceRevision(command.at("devRevision"));
    const auto info=metadata(scene);
    content::ContentContract contract;
    std::vector<content::ContentOrigin> origins{contentContract(info).origin};
    if (previous) origins.push_back(previous->origin);
    contract.origin=content::deriveOrigin(origins);
    contract.requirements.requiredCapabilities={content::presetV6Capability,content::localPresetSceneCapability};
    if (!detail_scene::readRegistry(info).disabledOpenEffectIds.empty())
        contract.requirements.requiredCapabilities.emplace_back(content::detailSceneOpenEffectSettingsCapability);
    Json manifest={{"format",preset_format::packageManifest},{"version",preset_format::packageVersion},
        {"id",id},{"name",name},{"revision",revision},{"devRevision",command.at("devRevision")},{"createdAt",now()},
        {"runtime",{{"engine","wallpaper-hud"},{"version",1}}},{"assetRequirements",Json::array()},
        {"instances",Json::array()},{"placements",Json::array()},{"sceneBaseSize",nullptr},
        {"controlOverrides",Json::object()},{"custom",Json::array()},{"resourceRequirements",Json::array()},
        {"contentContract",content::toJson(contract)}};
    if (command.contains("description")) manifest["description"]=command.at("description");
    const auto replace=std::filesystem::exists(profile_detail::ioPath(profileReadPath(target)));
    if (replace && (stringField(command,"action")!="preset.update" ||
        !canWritePublicPreset(revision,readHudPackManifest(target)))) throw E_ACCESSDENIED;
    const auto stage=makeStage();
    const auto temporary=profileWritePath(target,!replace);
    ZipWriter zip(profile_detail::ioPath(temporary));
    const auto sourceRoot=profile_detail::normalized(root);
    Json items=Json::array(),pins=Json::array();
    std::set<std::string> resources;
    collectLocalResourceNames(resources,scene,sourceRoot);
    collectLocalAssetPins(pins,scene);
    const auto sceneHash=writeLocalPresetState(zip,stage,localSceneFile,scene);
    bool usesImageColorFill=localPresetUsesImageColorFill(scene);
    const auto appendItem=[&](Json item,const object_library::Store::Fragment& fragment,const std::vector<std::uint8_t>& png) {
        usesImageColorFill|=localPresetUsesImageColorFill(fragment.scene);
        collectLocalResourceNames(resources,fragment.scene,sourceRoot);
        collectLocalAssetPins(pins,fragment.scene);
        writeLocalPresetItem(zip,stage/L"object-item.json",item,fragment.scene,fragment.context);
        if (!png.empty()) {
            const std::string bytes(reinterpret_cast<const char*>(png.data()),png.size());
            const auto preview=stage/L"object-preview.png";
            writeText(preview,bytes);
            zip.addFile(localItemFile(item,"preview.png"),profile_detail::ioPath(preview));
            item["previewHash"]=textHash(bytes);
        }
        items.push_back(std::move(item));
    };
    if (libraryItems) {
        for (const auto& item:*libraryItems) {
            profileCancellationPoint();
            appendItem(item.entry,item.fragment,item.preview);
        }
    } else if (command.value("_includeObjectLibrary",true)) {
        object_library::Store store(root);
        for (const auto& row:store.model()) {
            profileCancellationPoint();
            const auto& itemId=row.at("id").get_ref<const std::string&>();
            const auto fragment=store.load(itemId);
            const auto preview=row.at("hasPreview").get<bool>()?store.preview(itemId):std::vector<std::uint8_t>{};
            appendItem({{"id",itemId},{"name",row.at("name")},{"memberCount",row.at("memberCount")},
                {"grouped",row.at("kind")=="group"}},fragment,preview);
        }
    }
    Json resourceHashes=Json::object();
    std::set<std::string> written;
    for (const auto& relative:resources) {
        profileCancellationPoint();
        const auto file=sourceRoot/pathValue(relative);
        profile_detail::ordinaryPath(sourceRoot,file);
        const auto readable=profile_detail::ioPath(profileReadPath(file));
        if (std::filesystem::file_size(readable)>localResourceLimit) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        const auto hash=fileHash(file);
        if (written.insert(hash).second) zip.addFile("local/resources/"+hash,readable);
        resourceHashes[relative]=hash;
    }
    manifest[localPresetKey]={{"sourceRoot",pathText(sourceRoot)},{"sceneHash",sceneHash},{"objectCount",scene.objects.size()},
        {"objectLibrary",std::move(items)},{"detailScenes",localDetailChoices(scene)},{"resources",std::move(resourceHashes)},
        {"assetPins",std::move(pins)}};
    if (usesImageColorFill) {
        contract.requirements.requiredCapabilities.push_back("image-color-fill");
        manifest["contentContract"]=content::toJson(contract);
    }
    std::string sceneSettings;
    if (!verifiedSettings && info.contains("presetBinding") && info.at("presetBinding").contains("settings")) {
        sceneSettings=info.at("presetBinding").at("settings").dump(2);
        verifiedSettings=&sceneSettings;
    }
    if (verifiedSettings) {
        if (verifiedSettings->size()>hudSettingsByteLimit) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        const auto settingsFile=stage/L"settings.json";
        writeText(settingsFile,*verifiedSettings);
        zip.addFile("settings.json",profile_detail::ioPath(settingsFile));
        manifest["settings"]={{"path","settings.json"},{"sha256",textHash(*verifiedSettings)}};
    }
    validatePresetStructure(manifest);
    requirePresetExecution(manifest);
    manifest["hash"]=textHash(manifest.dump());
    const auto manifestFile=stage/L"manifest.json";
    writeText(manifestFile,manifest.dump(2));
    zip.addFile("manifest.json",profile_detail::ioPath(manifestFile));
    zip.finish();
    ZipReader verified(profile_detail::ioPath(temporary));
    (void)validatePresetArchive(verified,readPresetArchiveManifest(verified));
    const auto descriptor=publicPresetDescriptor(manifest,target);
    auto entry=publicPresetCatalogEntry(manifest,descriptor);
    if (replace) {
        auto revisions=findHudPack(id).at("revisions");
        const auto found=std::ranges::find_if(revisions,[&](const Json& row){return revisionField(row,"revision")==revision;});
        if (found==revisions.end()) throw E_UNEXPECTED;
        *found=descriptor;
        entry["revisions"]=std::move(revisions);
    }
    return entry;
}

void LibraryManager::Impl::rebaseLocalPresetScene(ProbeState& scene,const Path& sourceRoot) {
    const auto remap=[&](std::wstring& path) {
        if (!path.empty()) path=(root/pathValue(localResourceRelative(sourceRoot,Path(path)))).wstring();
    };
    auto info=metadata(scene);
    const auto underlay=info.find(personalGalleryMetadataKey);
    for (auto& object:scene.objects) {
        if (object.basic.image) {
            Json* active=nullptr;
            if (underlay!=info.end()) {
                auto& images=underlay->at("images");
                const auto row=images.find(std::to_string(object.id));
                if (row!=images.end() && row->at("applied")==gallery_scene::imagePath(object)) active=&*row;
            }
            remap(object.basic.image->path);
            if (active) active->at("applied")=gallery_scene::imagePath(object);
        }
        if (object.basic.audioPlayback) remap(object.basic.audioPlayback->path);
        if (object.basic.text) remap(object.basic.text->font.path);
        if (object.custom.indicatorBar) remap(object.custom.indicatorBar->emptyImagePath);
    }
    for (auto& playlist:scene.audio.playlists) for (auto& track:playlist.tracks) remap(track);
    for (auto& definition:scene.particleDefinitions) remap(definition.config.imagePath);
    auto visuals=decltype(scene.imageVisuals){};
    for (const auto& [key,value]:scene.imageVisuals) {
        auto destination=key;
        if (Path(key).is_absolute()) {
            remap(destination);
            destination=imageVisualIdentity(destination);
        }
        visuals.emplace(std::move(destination),value);
    }
    scene.imageVisuals=std::move(visuals);
    if (underlay!=info.end())
        for (auto& row:underlay->at("images")) {
            auto path=wide(row.at("base").get<std::string>());
            remap(path);
            row["base"]=narrow(path);
        }
    for (auto& instance:info.at("instances")) {
        // Never use the source host's package path to locate an installed asset.
        instance.erase("packagePath");
        const auto directory=snapshotPackagePath(instance);
        profile_detail::ordinaryPath(root,profile_detail::normalized(directory));
        const auto inspected=inspectAssetRevision(directory,AssetRevisionStorage::Installed);
        if (!snapshotPackageMatches(instance,inspected.second) ||
            instance.at("devRevision")!=inspected.second.at("devRevision"))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        instance["packagePath"]=pathText(directory);
        if (auto baseline=instance.find("baseline");baseline!=instance.end()) {
            const auto relocate=[&](auto&& self,Json& value)->void {
                if (value.is_object() || value.is_array()) {
                    for (auto& child:value) self(self,child);
                } else if (value.is_string()) {
                    auto path=wide(value.get_ref<const std::string&>());
                    if (Path(path).is_absolute() && profile_detail::within(sourceRoot,Path(path))) {
                        auto relative=Path(path).lexically_relative(sourceRoot);
                        const auto name=narrow(relative.generic_wstring());
                        if (localResourceName(name)) value=pathText(root/relative);
                    }
                }
            };
            relocate(relocate,*baseline);
        }
    }
    setMetadata(scene,info);
    if (const auto code=prepareSceneCandidate(scene);FAILED(code)) throw code;
}

Json LibraryManager::Impl::planLocalPresetScene(Json manifest,const Path& path,const ProbeState& current) {
    const auto& local=manifest.at(localPresetKey);
    const auto sourceRoot=profile_detail::normalized(pathValue(local.at("sourceRoot").get<std::string>()));
    PresetResourceScratch stage;
    ZipReader archive(profile_detail::ioPath(profileReadPath(path)));
    auto scene=readLocalPresetState(archive,stage.path,localSceneFile);
    const auto capabilities=contentContract(manifest).requirements.requiredCapabilities;
    const bool declaresEffectSettings=std::ranges::find(capabilities,content::detailSceneOpenEffectSettingsCapability)!=capabilities.end();
    const auto hasDisabledEffects=!detail_scene::readRegistry(scene).disabledOpenEffectIds.empty();
    if (scene.objects.size()!=local.at("objectCount").get<std::size_t>() ||
        localDetailChoices(scene)!=local.at("detailScenes") ||
        declaresEffectSettings!=hasDisabledEffects) throw E_INVALIDARG;
    Json pins=Json::array();
    collectLocalAssetPins(pins,scene);
    rebaseLocalPresetScene(scene,sourceRoot);
    for (const auto& item:local.at("objectLibrary")) {
        auto fragment=readLocalPresetItem(archive,item).scene;
        collectLocalAssetPins(pins,fragment);
        rebaseLocalPresetScene(fragment,sourceRoot);
    }
    if (pins!=local.at("assetPins")) throw E_INVALIDARG;
    const auto hash=manifest.at("_fileHash").get<std::string>();
    if (fileHash(path)!=hash) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    const auto token=textHash(Json::array({hash,current.sceneId,stateWireUnsigned(current.generation)}).dump());
    const auto empty=scene.objects.empty();
    Json summary={{"kind","preset-plan"},{"planToken",token},{"intentionalEmpty",empty},{"requiresConfirmation",empty},
        {"applicablePlacements",0},{"skippedPlacements",0},{"applicableLocalObjects",scene.objects.size()},{"applicableInstances",0},
        {"skippedInstances",0},{"recoveredOverrides",0},{"applicableDetailScenes",local.at("detailScenes").size()},
        {"applicableObjectLibraryItems",local.at("objectLibrary").size()}};
    return {{"manifest",std::move(manifest)},{"planToken",token},{"packages",Json::array()},
        {"diagnostics",Json::array({std::move(summary)})}};
}

ProbeState LibraryManager::Impl::loadLocalPresetScene(const Path& path,const Json& manifest,const ProbeState& current,Json* diagnostics,
    bool mergeDetails) {
    const auto& local=manifest.at(localPresetKey);
    const auto sourceRoot=profile_detail::normalized(pathValue(local.at("sourceRoot").get<std::string>()));
    const auto stage=makeStage();
    ZipReader archive(profile_detail::ioPath(profileReadPath(path)));
    auto scene=readLocalPresetState(archive,stage,localSceneFile);
    const auto& resources=local.at("resources");
    std::set<std::string> names;
    collectLocalResourceNames(names,scene,sourceRoot);
    struct Item {
        ProbeState scene;
        Json context;
        const Json* record{};
    };
    std::vector<Item> items;
    for (const auto& record:local.at("objectLibrary")) {
        auto [fragment,context]=readLocalPresetItem(archive,record);
        collectLocalResourceNames(names,fragment,sourceRoot);
        items.push_back({std::move(fragment),std::move(context),&record});
    }
    if (names.size()!=resources.size()) throw E_INVALIDARG;
    for (const auto& name:names) {
        profileCancellationPoint();
        const auto& hash=resources.at(name).get_ref<const std::string&>();
        const auto target=root/pathValue(name);
        profile_detail::ordinaryPath(root,target);
        if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(target)))) {
            if (fileHash(target)!=hash) throw HRESULT_FROM_WIN32(ERROR_CRC);
            continue;
        }
        const auto pending=profileWritePath(target,true);
        archive.extract("local/resources/"+hash,profile_detail::ioPath(pending));
        if (fileHash(pending)!=hash) throw HRESULT_FROM_WIN32(ERROR_CRC);
    }
    rebaseLocalPresetScene(scene,sourceRoot);
    const auto previousSceneId=scene.sceneId;
    scene.sceneId=uuid();
    scene.generation=current.generation;
    scene.framesPerSecond=current.framesPerSecond;
    scene.settingsTab=current.settingsTab;
    auto info=metadata(scene);
    Json members=Json::array();
    for (const auto& instance:info.at("instances"))
        members.push_back({{"instanceId",instance.at("id")},{"assetId",instance.at("assetId")}});
    info["presetBinding"]=presetBinding(manifest,std::move(members));
    info.erase(detail_scene::presetOriginsKey);
    setMetadata(scene,info);
    const auto merged=mergeDetails?mergePresetDetails(scene,current,diagnostics,true):preset_detail_merge::Result{};
    object_library::Store store(root);
    auto cards=store.model();
    std::map<std::string,std::string> existing;
    const auto identity=[](const ProbeState& fragment,const Json& context,const Json& card) {
        return presetItemIdentity(fragment,context,card.at("kind").get_ref<const std::string&>(),
            card.at("memberCount").get<std::size_t>(),false);
    };
    for (const auto& card:cards) {
        const auto& id=card.at("id").get_ref<const std::string&>();
        const auto fragment=store.load(id);
        existing.try_emplace(identity(fragment.scene,fragment.context,card),id);
    }
    std::size_t reused=0,added=0;
    for (auto& item:items) {
        profileCancellationPoint();
        rebaseLocalPresetScene(item.scene,sourceRoot);
        const auto keepLinks=item.context.at("sourceSceneId")==previousSceneId;
        if (keepLinks) {
            item.context["sourceSceneId"]=scene.sceneId;
            if (mergeDetails) for (auto& [_,reference]:item.context.at("detailReferences").items()) {
                const auto id=reference.find("id");
                if (id==reference.end()) continue;
                if (const auto target=merged.targets.find(stateUnsigned(*id));target!=merged.targets.end()) *id=target->second;
                else reference.erase(id);
            }
        }
        const auto grouped=item.record->at("grouped").get<bool>();
        const Json card={{"memberCount",item.record->at("memberCount")},{"kind",grouped?"group":"object"}};
        const auto signature=identity(item.scene,item.context,card);
        if (const auto match=existing.find(signature);match!=existing.end()) {
            if (keepLinks && !item.context.at("detailReferences").empty())
                store.replaceFragment(match->second,item.scene,item.context);
            ++reused;
            continue;
        }
        const auto name=object_library::Store::availableName(cards,item.record->at("name").get_ref<const std::string&>());
        std::vector<std::uint8_t> preview;
        if (item.record->contains("previewHash")) {
            const auto bytes=archive.read(localItemFile(*item.record,"preview.png"),128*1024);
            preview.assign(bytes.begin(),bytes.end());
        }
        auto saved=store.save(name,grouped,item.record->at("memberCount").get<std::size_t>(),item.scene,item.context,preview);
        existing.emplace(signature,saved.at("id").get<std::string>());
        cards.push_back(std::move(saved));
        ++added;
    }
    if (diagnostics) diagnostics->push_back({{"kind","preset-object-library-merge"},{"reused",reused},{"added",added}});
    return scene;
}

LibraryResult LibraryManager::Impl::planHudPackExport(const std::string& id,const Json& command) {
    const auto& card=findHudPack(id);
    const auto revision=command.contains("devRevision")?presetSourceRevision(command.at("devRevision")):
        revisionField(card,"latestRevision");
    const auto manifest=readHudPackManifest(hudPackPath(id,revision));
    return {S_OK,L"내보낼 프리셋 항목을 확인했습니다.",{},Json::array(),Json::array({exportChoices(manifest)})};
}

Json LibraryManager::Impl::filterLocalPresetExport(const Path& source,const Json& manifest,const std::string& name,
    const Path& target,const Json& command) {
    const auto choices=exportChoices(manifest);
    const auto excluded=[&](const char* key,const char* field) {
        std::set<std::string> ids,omitted;
        if (const auto selected=command.find(key);selected!=command.end()) {
            if (!selected->is_array() || selected->size()>stateLimits::objects) throw E_INVALIDARG;
            for (const auto& value:*selected) {
                const auto id=value.get<std::string>();
                if (!safeId(id) || !ids.insert(id).second) throw E_INVALIDARG;
            }
            for (const auto& row:choices.at(field)) {
                const auto& id=row.at("id").get_ref<const std::string&>();
                if (!ids.contains(id)) omitted.insert(id);
            }
        }
        return omitted;
    };
    const auto omitObjects=excluded("objectLibraryIds","objectLibrary");
    const auto omitDetails=excluded("detailSceneIds","detailScenes");
    if (omitObjects.empty() && omitDetails.empty()) return writeHudPackExport(source,manifest,name,target);
    if (!manifest.contains(localPresetKey)) {
        // Materialize public definitions in a rollback view so filtering
        // uses the same graph rules as local files.
        struct RestoreExportView {
            Json& live;
            Json saved;
            std::function<bool()> cancellation;
            ~RestoreExportView() {
                live.swap(saved);
                profileCancellationProbe=std::move(cancellation);
            }
        } restore{catalog,catalog,profileCancellationProbe};
        ProfileTransaction transaction(root,"preset.selectExport");
        if (restore.cancellation) transaction.cancellation(restore.cancellation);
        const ProbeState current;
        const auto plan=planHudPack(source,current,true,nullptr,nullptr,nullptr,&omitObjects);
        if (plan.at("manifest").at("_fileHash")!=manifest.at("_fileHash"))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto& summary=plan.at("diagnostics").at(0);
        if (summary.value("skippedPlacements",0u) || summary.value("skippedDetailReferences",0u))
            throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        PortablePresetLibraryExport libraryExport{omitObjects,omitDetails,{},{}};
        auto scene=loadHudPackPackage(source,current,plan,nullptr,false,nullptr,nullptr,&libraryExport);
        for (const auto& detail:localDetailChoices(scene))
            if (omitDetails.contains(textHash(detail.at("name").get<std::string>()))) {
                auto change=detail_scene::erase(scene,stateUnsigned(detail.at("id")));
                if (FAILED(change.code)) throw change.code;
                scene=std::move(*change.candidate);
            }
        // Applying can confirm a fallback. Export must not bake it into a retained
        // object or a scene-wide resource without the user's knowledge.
        const auto retained=objectIndex(scene);
        for (const auto& row:plan.at("diagnostics")) {
            if (row.at("kind")!="preset-resource") continue;
            if (const auto placement=row.find("placementId");placement!=row.end()) {
                const auto runtime=libraryExport.placementIds.find(placement->get_ref<const std::string&>());
                if (runtime!=libraryExport.placementIds.end() && !retained.contains(runtime->second)) continue;
            }
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                L"내보낼 리소스를 복원할 수 없습니다. 필요한 에셋을 설치한 뒤 다시 시도하세요.",
                "incompatible",Json::array({row}),"PRESET_EXPORT_RESOURCE_UNAVAILABLE"};
        }
        const auto stage=makeStage();
        const auto draft=stage/L"filtered.hudpreset";
        auto options=Json{{"devRevision",manifest.at("devRevision")}};
        if (manifest.contains("description")) options["description"]=manifest.at("description");
        const auto exportName=validPresetName(wide(name))?name:manifest.at("name").get<std::string>();
        std::optional<std::string> settings;
        if (manifest.contains("settings")) {
            ZipReader original(profile_detail::ioPath(profileReadPath(source)));
            settings=original.read("settings.json",hudSettingsByteLimit);
            if (textHash(*settings)!=manifest.at("settings").at("sha256").get_ref<const std::string&>())
                throw HRESULT_FROM_WIN32(ERROR_CRC);
        }
        auto entry=saveLocalHudPackPackage(draft,scene,manifest.at("id").get<std::string>(),exportName,options,
            contentContract(manifest),settings?&*settings:nullptr,&libraryExport.items);
        const auto readable=profileReadPath(draft);
        Json exported;
        {
            ZipReader verified(profile_detail::ioPath(readable));
            exported=readPresetArchiveManifest(verified);
        }
        if (entry.at("revisions").at(0).at("hash")!=exported.at("hash")) throw HRESULT_FROM_WIN32(ERROR_CRC);
        std::filesystem::copy_file(profile_detail::ioPath(readable),profile_detail::ioPath(target));
        transaction.rollback();
        return exported;
    }
    PresetResourceScratch stage;
    ZipReader input(profile_detail::ioPath(profileReadPath(source)));
    auto exported=readPresetArchiveManifest(input);
    if (exported.at("hash")!=manifest.at("hash")) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    auto& local=exported.at(localPresetKey);
    const auto sourceRoot=profile_detail::normalized(pathValue(local.at("sourceRoot").get<std::string>()));
    auto scene=readLocalPresetState(input,stage.path,localSceneFile);
    detail_scene::NameMapping clear;
    std::set<ObjectId> omittedContents;
    for (const auto& detail:local.at("detailScenes")) {
        if (!omitDetails.contains(detail.at("id").get_ref<const std::string&>())) continue;
        const auto id=stateUnsigned(detail.at("id"));
        omittedContents.insert(id);
        clear.emplace(wide(detail.at("name").get<std::string>()),std::wstring{});
        auto change=detail_scene::erase(scene,id);
        if (FAILED(change.code)) throw change.code;
        scene=std::move(*change.candidate);
    }
    ZipWriter zip(profile_detail::ioPath(target));
    std::set<std::string> usedResources;
    Json pins=Json::array();
    collectLocalResourceNames(usedResources,scene,sourceRoot);
    collectLocalAssetPins(pins,scene);
    local["sceneHash"]=writeLocalPresetState(zip,stage.path,localSceneFile,scene);
    local["objectCount"]=scene.objects.size();
    local["detailScenes"]=localDetailChoices(scene);
    auto contract=contentContract(exported);
    if (detail_scene::readRegistry(scene).disabledOpenEffectIds.empty() &&
        std::erase(contract.requirements.requiredCapabilities,content::detailSceneOpenEffectSettingsCapability))
        exported["contentContract"]=content::toJson(contract);
    auto& items=local.at("objectLibrary");
    items.erase(std::remove_if(items.begin(),items.end(),[&](const Json& item) {
        return omitObjects.contains(item.at("id").get_ref<const std::string&>());
    }),items.end());
    const auto payload=stage.path/L"payload";
    const auto copy=[&](const std::string& member) {
        profileCancellationPoint();
        input.extract(member,profile_detail::ioPath(payload));
        zip.addFile(member,profile_detail::ioPath(payload));
    };
    for (auto& item:items) {
        auto [fragment,context]=readLocalPresetItem(input,item);
        bool changed=false;
        if (context.at("sourceSceneId")==scene.sceneId) {
            auto clearLaunches=clear;
            auto& references=context.at("detailReferences");
            for (auto reference=references.begin();reference!=references.end();) {
                const auto name=wide(reference.key());
                const auto id=reference->find("id");
                const bool omitted=id!=reference->end()?omittedContents.contains(stateUnsigned(*id)):clear.contains(name);
                if (omitted) {
                    clearLaunches.try_emplace(name);
                    reference=references.erase(reference);
                    changed=true;
                } else {
                    clearLaunches.erase(name);
                    ++reference;
                }
            }
            for (auto& object:fragment.objects) changed|=detail_scene::rewriteIncomingLaunch(object,clearLaunches);
        }
        collectLocalResourceNames(usedResources,fragment,sourceRoot);
        collectLocalAssetPins(pins,fragment);
        if (changed) writeLocalPresetItem(zip,payload,item,fragment,context);
        else copy(localItemFile(item,"item.json"));
        if (item.contains("previewHash")) copy(localItemFile(item,"preview.png"));
    }
    local["assetPins"]=std::move(pins);
    std::set<std::string> copied;
    auto& resources=local.at("resources");
    for (auto it=resources.begin();it!=resources.end();) {
        if (!usedResources.contains(it.key())) it=resources.erase(it);
        else {
            const auto& hash=it.value().get_ref<const std::string&>();
            if (copied.insert(hash).second) copy("local/resources/"+hash);
            ++it;
        }
    }
    if (exported.contains("settings")) copy("settings.json");
    if (exported.contains("thumbnail")) copy(preset_thumbnail::member);
    const auto catalogName=validPresetName(wide(name))?name:exported.at("name").get<std::string>();
    const auto id=exported.at("id").get<std::string>();
    setCopiedPresetIdentity(exported,id,catalogName,revisionField(exported,"revision"));
    const auto manifestPath=stage.path/L"manifest.json";
    writeText(manifestPath,exported.dump(2));
    zip.addFile("manifest.json",profile_detail::ioPath(manifestPath));
    zip.finish();
    ZipReader checked(profile_detail::ioPath(target));
    (void)validatePresetArchive(checked,readPresetArchiveManifest(checked));
    return exported;
}
