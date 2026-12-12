namespace {
struct PresetResourceUse {
    const Json* selection{};
    const Json* scope{};
    std::string placementId,instanceId,scopeAssetId,type,name,slot;
    std::optional<asset_resource_repository::Entry> supplied;
    bool supported{},required{};

    bool resolveFromArchive() const { return supported && selection->at("source")=="custom"; }
    bool available() const { return resolveFromArchive() || supplied.has_value(); }
};

class PresetResourceSupplies {
public:
    explicit PresetResourceSupplies(const Path& root):root_(root) {}

    const std::optional<asset_resource_repository::Entry>& lookup(const Json& selection) {
        profileCancellationPoint();
        if (!repository_) repository_.emplace(asset_resource_repository::read(root_));
        const auto& asset=selection.at("assetId").get_ref<const std::string&>();
        const auto& type=selection.at("type").get_ref<const std::string&>();
        const auto& name=selection.at("name").get_ref<const std::string&>();
        const auto key=asset_resource_repository::Key{asset,type,asset_resource_repository::normalizeName(name)};
        const auto [found,inserted]=supplies_.try_emplace(key);
        if (inserted) found->second=repository_->lookup(asset,type,name);
        return found->second;
    }

private:
    const Path& root_;
    std::optional<asset_resource_repository::Index> repository_;
    std::map<asset_resource_repository::Key,std::optional<asset_resource_repository::Entry>> supplies_;
};

struct PresetResourceUses {
    std::vector<PresetResourceUse> all;
    std::map<std::string,std::vector<std::size_t>> placements,scopes;
};

PresetResourceUses presetResourceUses(const Path& root,const Json& manifest) {
    PresetResourceUses result;
    PresetResourceSupplies supplies(root);
    std::map<std::string,std::string> customNames;
    std::map<std::string,std::string> assetsByInstance;
    for (const auto& instance:manifest.at("instances"))
        assetsByInstance.emplace(instance.at("instanceId").get<std::string>(),instance.at("assetId").get<std::string>());
    for (const auto& record:presetArchiveResources(manifest))
        customNames.emplace(record.at("path").get<std::string>(),record.at("name").get<std::string>());
    const auto add=[&](const Json& selection,const Json* scope,const std::string& placementId,
        const std::string& instanceId,const std::string& slot) {
        const auto& type=selection.at("type").get_ref<const std::string&>();
        PresetResourceUse use;
        use.selection=&selection;use.scope=scope;use.placementId=placementId;
        use.instanceId=instanceId;use.type=type;use.slot=slot;
        if (scope) use.scopeAssetId=assetsByInstance.at(instanceId);
        const auto source=selection.value("source",std::string{});
        use.required=selection.value("required",false);
        use.supported=asset_resource_repository::supportedType(type) &&
            (source=="asset" || source=="custom") &&
            (!scope || scope->at("target")=="playlist-track" || scope->at("target")=="particle-image");
        if (source=="asset") use.name=selection.at("name").get<std::string>();
        else if (source=="custom") use.name=customNames.at(selection.at("path").get_ref<const std::string&>());
        if (use.supported && source=="asset") use.supplied=supplies.lookup(selection);
        auto& owner=scope?result.scopes[use.scopeAssetId]:result.placements[placementId];
        owner.push_back(result.all.size());
        result.all.push_back(std::move(use));
    };
    for (const auto& placement:manifest.at("placements")) {
        const auto& id=placement.at("id").get_ref<const std::string&>();
        const auto& instance=placement.at("instanceId").get_ref<const std::string&>();
        for (const auto& [type,selection]:presetResourceSelections(placement).items())
            add(selection,nullptr,id,instance,type);
    }
    if (const auto entries=manifest.find("scopedResourceSelections");entries!=manifest.end())
        for (const auto& scope:*entries) {
            const auto& selection=scope.at("selection");
            add(selection,&scope,{},scope.at("instanceId").get_ref<const std::string&>(),
                selection.at("type").get_ref<const std::string&>());
        }
    return result;
}

bool presetResourceObjectTarget(const PresetResourceUse& use,const AssetPublicDefinition& definition,bool original) {
    const auto& object=definition.object;
    if (use.slot=="indicator-empty") return object.custom.indicatorBar.has_value();
    if (use.type=="image") return presetAllowsField(definition,"image.path") &&
        (object.basic.image || (object.custom.item && object.componentEnabled(ComponentType::Item)));
    if (use.type=="audio") return (original || !definition.sourceObjectId) && object.basic.audioPlayback.has_value();
    if (use.type=="font") return object.basic.text && (original || !definition.sourceObjectId ||
        object.componentEnabled(ComponentType::Text));
    return false;
}

bool presetResourceScopeTarget(const PresetResourceUse& use,const ProbeState& stable) {
    const auto& scope=*use.scope;
    const auto& id=scope.at("id").get_ref<const std::string&>();
    if (scope.at("target")=="playlist-track") {
        return std::ranges::any_of(stable.audio.playlists,[&](const auto& playlist) {
            return playlist.id==id;
        });
    }
    if (scope.at("target")=="particle-image")
        return std::ranges::any_of(stable.particleDefinitions,[&](const auto& particle) {return particle.id==id;});
    return false;
}

struct PresetResourceScratch {
    Path path;
    bool temporary{};
    PresetResourceScratch() {
        if (activeProfileTransaction()) path=profileScratchDirectory();
        else {
            const auto directory=profile_detail::normalized(std::filesystem::temp_directory_path());
            path=directory/pathValue("wallpaper-hud-preset-resources-"+uuid());
            if (!std::filesystem::create_directory(profile_detail::ioPath(path)))
                throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            temporary=true;
        }
    }
    ~PresetResourceScratch() {
        if (temporary) {
            std::error_code ignored;
            std::filesystem::remove_all(profile_detail::ioPath(path),ignored);
        }
    }
    PresetResourceScratch(const PresetResourceScratch&)=delete;
    PresetResourceScratch& operator=(const PresetResourceScratch&)=delete;
};

custom_resources::Bindings presetCustomBindings(const Path& root,const Path& archive,const Json& manifest,
    const std::set<std::string>& wanted,bool publish) {
    if (wanted.empty()) return {};
    PresetResourceScratch scratch;
    ZipReader zip(profile_detail::ioPath(profileReadPath(archive)));
    std::vector<custom_resources::Input> inputs;
    inputs.reserve(wanted.size());
    for (const auto& record:presetArchiveResources(manifest)) {
        profileCancellationPoint();
        const auto& entry=record.at("path").get_ref<const std::string&>();
        if (!wanted.contains(entry)) continue;
        const auto& runtimeFile=record.at("runtimeFile").get_ref<const std::string&>();
        const auto payload=scratch.path/pathValue(std::to_string(inputs.size()))/pathValue(runtimeFile);
        zip.extract(entry,profile_detail::ioPath(payload));
        inputs.push_back({entry,record.at("type").get<std::string>(),record.at("name").get<std::string>(),
            record.at("sha256").get<std::string>(),runtimeFile,payload,record.value("favorite",false),
            record.value("folderId",std::string{}),record.value("folderName",std::string{})});
    }
    if (inputs.size()!=wanted.size()) throw E_INVALIDARG;
    return publish?custom_resources::merge(root,inputs):custom_resources::plan(root,inputs);
}

Json presetResourceDecision(const PresetResourceUse& use,const custom_resources::Bindings& custom,
    const std::string& instanceId) {
    const auto& selection=*use.selection;
    Json decision{{"selection",selection},{"placementId",use.placementId},{"instanceId",instanceId}};
    if (use.slot=="indicator-empty") decision["slot"]=use.slot;
    if (use.scope) {
        decision["target"]=use.scope->at("target");
        decision["id"]=use.scope->at("id");
        if (use.scope->contains("trackIndex")) decision["trackIndex"]=use.scope->at("trackIndex");
    }
    if (use.resolveFromArchive()) {
        const auto& binding=custom.at(selection.at("path").get_ref<const std::string&>());
        decision["path"]=pathText(binding.path);decision["sha256"]=binding.sha256;
    } else if (use.supplied) {
        decision["path"]=pathText(use.supplied->path);decision["sha256"]=use.supplied->sha256;
        if (use.supplied->nineSlice) decision["nineSlice"]=resource_data::nineSlice(*use.supplied->nineSlice);
    } else return nullptr;
    return decision;
}

Json presetResourceDiagnostic(const PresetResourceUse& use,bool hasTarget) {
    const auto& selection=*use.selection;
    const bool fallback=use.supported && hasTarget && !use.required;
    Json row{{"kind","preset-resource"},{"assetId",selection.at("source")=="asset"?selection.at("assetId"):Json("")},
        {"resourceType",use.type},{"resourceName",use.name.empty()?use.type:use.name},
        {"status",fallback?"fallback":"unsupported"},
        {"warningCode",!use.supported?"PRESET_RESOURCE_UNSUPPORTED_TYPE":
            !hasTarget?"PRESET_RESOURCE_TARGET_UNAVAILABLE":"PRESET_RESOURCE_UNAVAILABLE"},
        {"message",!use.supported?"현재 버전에서 이 리소스 선택을 지원하지 않습니다.":
            !hasTarget?"선택한 에셋에서 이 리소스를 적용할 대상을 찾지 못했습니다.":
            fallback?"리소스를 찾지 못해 호환 에셋의 기본값을 사용합니다.":
            "필수 리소스를 찾지 못해 이 배치를 적용할 수 없습니다."}};
    if (!use.placementId.empty()) row["placementId"]=use.placementId;
    if (use.slot=="indicator-empty") row["target"]=use.slot;
    if (use.scope) row["instanceId"]=use.instanceId;
    return row;
}

struct PresetResourceBindings {
    std::map<const Json*,asset_resource_repository::Entry> asset;
    std::map<const Json*,custom_resources::Entry> custom;
};

bool preparePresetResourceBindings(const Path& root,const Path& archive,const Json& manifest,const Json& decisions,
    PresetResourceBindings& bindings) {
    std::set<std::string> wanted;
    PresetResourceSupplies supplies(root);
    for (const auto& decision:decisions) {
        const auto& selection=decision.at("selection");
        if (selection.at("source")=="custom") {
            wanted.insert(selection.at("path").get<std::string>());
            continue;
        }
        const auto& binding=supplies.lookup(selection);
        if (!binding || decision.at("path")!=pathText(binding->path) || decision.at("sha256")!=binding->sha256)
            return false;
        const auto slice=binding->nineSlice?resource_data::nineSlice(*binding->nineSlice):Json();
        if (decision.value("nineSlice",Json())!=slice) return false;
        bindings.asset.emplace(&decision,*binding);
    }
    const auto custom=presetCustomBindings(root,archive,manifest,wanted,true);
    for (const auto& decision:decisions) {
        const auto& selection=decision.at("selection");
        if (selection.at("source")!="custom") continue;
        const auto& binding=custom.at(selection.at("path").get_ref<const std::string&>());
        if (decision.at("path")!=pathText(binding.path) || decision.at("sha256")!=binding.sha256) return false;
        bindings.custom.emplace(&decision,binding);
    }
    return true;
}

void recordPresetResourceSource(Json& sceneInfo,ObjectId id,const Json& decision,
    const PresetResourceBindings& bindings,std::string_view member={}) {
    if (const auto supplied=bindings.asset.find(&decision);supplied!=bindings.asset.end())
        resource_consumers::recordAssetSource(sceneInfo,id,supplied->second,member);
    else if (const auto supplied=bindings.custom.find(&decision);supplied!=bindings.custom.end())
        resource_consumers::recordCustomSource(sceneInfo,id,supplied->second,member);
}

std::string presetIndicatorSupplySlot(ObjectId id) {
    return std::to_string(id)+":image:indicator-empty";
}

void applyPresetObjectResources(SavedObject& object,const std::vector<const Json*>& decisions,
    const asset_gallery::Defaults* galleryDefaults,Json& sceneInfo,const PresetResourceBindings& bindings) {
    for (const auto* decision:decisions) {
        const auto& selection=decision->at("selection");
        const auto& type=selection.at("type").get_ref<const std::string&>();
        const auto resolved=pathValue(decision->at("path").get_ref<const std::string&>());
        if (decision->value("slot",std::string{})=="indicator-empty") {
            if (!resource_consumers::projectIndicatorEmptyImage(object,resolved)) throw E_INVALIDARG;
            recordPresetResourceSource(sceneInfo,object.id,*decision,bindings,presetIndicatorSupplySlot(object.id));
            continue;
        }
        if (type=="image") {
            const auto previous=object.basic.image;
            edit_mode::PublicFields value;
            value.image=edit_mode::restorePublicImage(pathText(resolved.stem()),resolved);
            edit_mode::applyPublicFields(object,value);
            const auto supplier=bindings.asset.find(decision);
            const auto* priorSlice=galleryDefaults && previous?galleryDefaults->nineSliceForImage(previous->path):nullptr;
            const auto* selectedSlice=supplier!=bindings.asset.end() && supplier->second.nineSlice?
                &*supplier->second.nineSlice:nullptr;
            asset_gallery::applyNineSliceDefault(object,selectedSlice,priorSlice,previous?&*previous:nullptr);
        } else {
            if (type=="font" && object.basic.text)
                object.basic.text->font.faceIndex=selection.value("faceIndex",0u);
            if (!resource_consumers::projectObjectResource(object,type,resolved,
                decision->at("sha256").get_ref<const std::string&>())) throw E_INVALIDARG;
        }
        recordPresetResourceSource(sceneInfo,object.id,*decision,bindings);
    }
}

std::string presetScopedSupplySlot(const std::string& asset,const std::string& hash,const std::string& target,
    const std::string& id,std::size_t track) {
    return target+"/"+asset+"/"+hash+"/"+id+"/"+std::to_string(track);
}

void applyPresetScopedResources(ProbeState& scene,const Json& decisions,Json& sceneInfo,
    const PresetResourceBindings& bindings) {
    std::map<std::string,const Json*> owners;
    const auto& instances=sceneInfo.at("instances");
    for (const auto& instance:instances) owners.emplace(instance.at("id").get<std::string>(),&instance);
    using Scope=std::tuple<std::string,std::string,std::string,std::string,std::size_t>;
    std::map<Scope,Path> applied;
    std::map<AssetAudioPlaylist*,std::map<std::size_t,const Json*>> modifiedPlaylists;
    for (const auto& decision:decisions) {
        if (!decision.contains("target")) continue;
        const auto& instance=*owners.at(decision.at("instanceId").get_ref<const std::string&>());
        const auto& asset=instance.at("assetId").get_ref<const std::string&>();
        const auto& hash=instance.at("hash").get_ref<const std::string&>();
        const auto& target=decision.at("target").get_ref<const std::string&>();
        const auto& id=decision.at("id").get_ref<const std::string&>();
        const auto track=decision.value("trackIndex",std::size_t{});
        const auto resolved=pathValue(decision.at("path").get_ref<const std::string&>());
        const auto [previous,inserted]=applied.try_emplace(Scope{asset,hash,target,id,track},resolved);
        if (!inserted) {
            if (previous->second!=resolved) throw E_INVALIDARG;
            continue;
        }
        const auto sameScope=[&](const auto& value){return value.assetId==asset && value.revisionHash==hash && value.id==id;};
        if (target=="playlist-track") {
            const auto row=std::ranges::find_if(scene.audio.playlists,sameScope);
            if (row==scene.audio.playlists.end()) throw E_INVALIDARG;
            if (track>=row->tracks.size()) row->tracks.resize(track+1);
            if (!resource_consumers::projectPlaylistTrack(*row,track,resolved)) throw E_INVALIDARG;
            modifiedPlaylists[&*row].emplace(track,&decision);
        } else {
            const auto row=std::ranges::find_if(scene.particleDefinitions,sameScope);
            if (row==scene.particleDefinitions.end() || !resource_consumers::projectParticleImage(*row,resolved)) throw E_INVALIDARG;
            recordPresetResourceSource(sceneInfo,0,decision,bindings,presetScopedSupplySlot(asset,hash,target,id,0));
        }
    }
    for (const auto& [playlist,decisionsByTrack]:modifiedPlaylists) {
        std::set<std::wstring_view> seen;
        std::size_t next{};
        for (std::size_t index=0;index<playlist->tracks.size();++index) {
            const auto& path=playlist->tracks[index];
            if (path.empty() || !seen.insert(path).second) continue;
            if (const auto decision=decisionsByTrack.find(index);decision!=decisionsByTrack.end())
                recordPresetResourceSource(sceneInfo,0,*decision->second,bindings,
                    presetScopedSupplySlot(playlist->assetId,playlist->revisionHash,"playlist-track",playlist->id,next));
            ++next;
        }
        resource_consumers::finishPlaylistTracks(*playlist);
    }
}
}
