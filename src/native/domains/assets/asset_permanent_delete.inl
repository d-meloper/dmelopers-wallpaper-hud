// Included by asset_library.cpp after the installed package and preset readers.
namespace {
const char* const permanentDeleteChanged="ASSET_PERMANENT_DELETE_PLAN_CHANGED";
const char* const permanentDeleteBlocked="ASSET_PERMANENT_DELETE_BLOCKED";

struct AssetDeleteDirectory {
    Path path;
    std::string kind,name,fingerprint;
};

std::vector<Path> assetDeleteEntries(const Path& root,const Path& directory,std::wstring_view extension={}) {
    if (!profile_detail::same(root,directory)) profile_detail::ordinaryPath(root,directory);
    const auto physical=profile_detail::ioPath(profileReadPath(directory));
    if (!std::filesystem::exists(physical)) return {};
    if (!std::filesystem::is_directory(physical)) throw E_INVALIDARG;
    std::vector<Path> entries;
    for (const auto& entry:std::filesystem::directory_iterator(physical)) {
        profileCancellationPoint();
        auto path=directory/entry.path().filename();
        if (!extension.empty() && !profile_detail::same(path.extension().wstring(),extension)) continue;
        profile_detail::ordinaryPath(root,path);
        entries.push_back(std::move(path));
    }
    std::sort(entries.begin(),entries.end());
    return entries;
}

// Installers and default-snapshot writers own only their declared files.
// An unrecognized sibling must never be removed with a recursive retirement.
void verifyAssetDeleteDirectory(const Path& root,const Path& directory,const std::set<std::string>& members) {
    const auto check=[&](auto&& check,const Path& parent) -> void {
        for (const auto& path:assetDeleteEntries(root,parent)) {
            const auto relative=narrow(path.lexically_relative(directory).generic_wstring());
            const auto actual=profile_detail::ioPath(profileReadPath(path));
            if (std::filesystem::is_directory(actual)) {
                const auto prefix=relative+"/";
                const auto descendant=members.lower_bound(prefix);
                if (descendant==members.end() || !descendant->starts_with(prefix)) throw E_ACCESSDENIED;
                check(check,path);
            } else if (!members.contains(relative) || !std::filesystem::is_regular_file(actual)) throw E_ACCESSDENIED;
        }
    };
    check(check,directory);
}

std::set<std::string> assetDeletePackageMembers(const Json& manifest) {
    std::set<std::string> members{"manifest.json","scene.bin"};
    if (manifest.contains(editor_layouts::manifestKey)) members.emplace(editor_layouts::member);
    for (const auto* category:{"scripts","resources"})
        for (const auto& member:manifest.at(category)) members.insert(member.at("path").get<std::string>());
    return members;
}

bool assetDeleteSupplies(const Json& value,std::string_view assetId) {
    return value.is_object() && value.value("source",std::string{})=="asset" && value.value("assetId",std::string{})==assetId;
}

bool isAssetDeleteGalleryKey(const std::string& key,const std::string& assetId) {
    return key.starts_with(assetId+":") && !key.starts_with(assetId+":custom/");
}

bool pruneAssetDeleteGalleryVisualKeys(Json& info,const std::string& assetId) {
    const auto layer=info.find(personalGalleryMetadataKey);
    if (layer==info.end()) return false;
    const auto keys=layer->find("visualKeys");
    if (keys==layer->end()) return false;
    bool changed=false;
    for (auto key=keys->begin();key!=keys->end();)
        if (isAssetDeleteGalleryKey(key.key(),assetId)) {
            key=keys->erase(key);
            changed=true;
        } else ++key;
    if (keys->empty()) layer->erase(keys);
    return changed;
}

bool assetDeletePortableDependencies(const Json& manifest,std::string_view assetId) {
    for (const auto* field:{"instances","assetPins","assetRequirements","publicDependencies","resourceRequirements"}) {
        const auto rows=manifest.find(field);
        if (rows!=manifest.end() && std::ranges::any_of(*rows,[&](const Json& row) {
            return row.is_object() && row.value("assetId",std::string{})==assetId;
        })) return true;
    }
    if (const auto placements=manifest.find("placements");placements!=manifest.end())
        for (const auto& placement:*placements)
            for (const auto& selection:presetResourceSelections(placement))
                if (assetDeleteSupplies(selection,assetId)) return true;
    if (const auto scoped=manifest.find("scopedResourceSelections");scoped!=manifest.end())
        for (const auto& row:*scoped) if (assetDeleteSupplies(row.at("selection"),assetId)) return true;
    return false;
}

std::set<ObjectId> assetDeleteOwnedObjects(const Json& info,std::string_view assetId) {
    std::set<ObjectId> result;
    for (const auto& instance:info.at("instances")) if (instance.at("assetId").get_ref<const std::string&>()==assetId)
        for (const auto& id:instance.at("elements")) result.insert(stateUnsigned(id));
    return result;
}

bool assetDeleteObjectReference(const SavedObject& object,const std::set<ObjectId>& removed) {
    const auto matches=[&](ObjectId id) {return id && removed.contains(id);};
    const auto& slot=object.custom.slot;
    return edit_mode::scene_detail::removalReferenceMatching(object,matches).has_value() ||
        (slot && slot->itemSizeLink && matches(slot->itemSizeLink->itemId));
}

ProbeState assetDeleteCandidate(const ProbeState& current,std::string_view assetId,
    const std::set<ObjectId>& removed,Json info) {
    auto candidate=current;
    const auto detailRegistry=detail_scene::readRegistry(current);
    ObjectGraph graph;
    TransformMap local;
    for (const auto& object:current.objects) {
        if (!graph.add(object.id)) throw E_INVALIDARG;
        local.emplace(object.id,object.transform);
    }
    for (const auto& link:current.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
    const auto world=resolveTransforms(graph,local);
    if (!world) throw E_INVALIDARG;
    for (auto& object:candidate.objects) {
        const auto parent=graph.parent(object.id);
        if (removed.contains(object.id) || !parent || !removed.contains(*parent)) continue;
        const auto active=object.transform.active;
        object.transform=world->at(object.id);
        object.transform.active=active;
    }
    std::erase_if(candidate.objects,[&](const auto& object) {return removed.contains(object.id);});
    std::erase_if(candidate.links,[&](const auto& link) {return removed.contains(link.parent) || removed.contains(link.child);});
    auto& instances=info.at("instances").get_ref<Json::array_t&>();
    std::erase_if(instances,[&](const Json& instance) {return instance.at("assetId").get_ref<const std::string&>()==assetId;});
    if (removed.contains(candidate.selectedId)) candidate.selectedId=candidate.objects.empty()?UINT64_MAX:candidate.objects.front().id;
    std::map<ObjectId,ObjectId> retained;
    for (const auto& object:candidate.objects) retained.emplace(object.id,object.id);
    resource_consumers::remapObjectSources(info,retained);
    if (const auto supplies=info.find(resource_consumers::supplyMetadataKey);supplies!=info.end()) {
        const auto playlistPrefix="playlist-track/"+std::string(assetId)+"/";
        const auto particlePrefix="particle-image/"+std::string(assetId)+"/";
        for (auto selection=supplies->begin();selection!=supplies->end();)
            if (selection.key().starts_with(playlistPrefix) || selection.key().starts_with(particlePrefix))
                selection=supplies->erase(selection);
            else ++selection;
        if (supplies->empty()) info.erase(supplies);
    }
    setMetadata(candidate,info);
    detachMissingChildSizeBindings(candidate);
    reconcileSceneOwnership(candidate,removed,&info);
    edit_mode::pruneSceneEdits(candidate,&info);
    pruneAssetParticleScopes(candidate);
    pruneAssetAudioScopes(candidate);
    std::vector<ObjectId> retiredDetails;
    for (const auto id:detailRegistry.contents) if (removed.contains(id)) retiredDetails.push_back(id);
    if (!retiredDetails.empty()) {
        detail_scene::attachIncoming(candidate,{},{});
        detail_scene::clearRetiredLaunches(candidate,current,retiredDetails);
    }
    return candidate;
}

struct AssetDeleteReferences {
    const Path& root;
    const std::string& assetId;
    const std::vector<AssetDeleteDirectory>& directories;
    const std::map<Path,std::string>& retirementRoots;
    const std::vector<asset_resource_repository::RetirementResource>& files;

    bool usesPath(const std::wstring& value) const {
        if (value.empty()) return false;
        const auto path=profile_detail::normalized(root/Path(value));
        if (!profile_detail::within(root,path)) return false;
        return std::ranges::any_of(directories,[&](const auto& managed) {
            return profile_detail::within(managed.path,path);
        }) || std::ranges::any_of(retirementRoots,[&](const auto& retirement) {
            return profile_detail::within(retirement.first,path);
        }) || std::ranges::any_of(files,[&](const auto& managed) {return profile_detail::same(managed.path,path);});
    }

    bool usesLaunchPath(const std::wstring& path) const {
        return Path(path).is_absolute() && usesPath(path);
    }

    bool usesObject(const SavedObject& object) const {
        if (object.basic.clickAction) {
            const auto& launch=*object.basic.clickAction;
            if ((launch.type==LaunchType::File || launch.type==LaunchType::Folder) &&
                usesLaunchPath(launch.path)) return true;
        }
        std::vector<std::wstring> paths;
        appendObjectResourcePaths(object,paths);
        return std::ranges::any_of(paths,[this](const auto& path) {return usesPath(path);});
    }

    bool usesPreset(const Json& manifest) const {
        if (assetDeletePortableDependencies(manifest,assetId)) return true;
        if (manifest.contains("localScene") && assetDeletePortableDependencies(manifest.at("localScene"),assetId)) return true;
        if (const auto items=manifest.find("objectLibrary");items!=manifest.end())
            for (const auto& item:*items) if (assetDeletePortableDependencies(item,assetId)) return true;
        for (const auto& placement:manifest.at("placements")) {
            const auto& values=placement.at("publicValues");
            const auto launch=values.find("launch");
            if (launch==values.end()) continue;
            edit_mode::PublicFields fields;
            if (!restorePresetPublicLaunch(fields,*launch) || !fields.launch) continue;
            if (const auto* file=std::get_if<edit_mode::FileTarget>(&*fields.launch);file && usesLaunchPath(file->path))
                return true;
            if (const auto* folder=std::get_if<edit_mode::FolderTarget>(&*fields.launch);folder && usesLaunchPath(folder->path))
                return true;
        }
        return false;
    }

    bool usesScene(const ProbeState& scene) const {
        const auto info=metadata(scene);
        if (assetDeletePortableDependencies(info,assetId)) return true;
        const auto edits=edit_mode::readSceneEditsFromJson(info);
        if (std::ranges::any_of(edits.objects,[this](const auto& origin) {return origin.second.source.assetId==assetId;})) return true;
        if (const auto workspace=info.find("assetScriptWorkspace");workspace!=info.end() &&
            workspace->value("assetId",std::string{})==assetId) return true;
        if (const auto supplies=info.find(resource_consumers::supplyMetadataKey);supplies!=info.end() &&
            std::ranges::any_of(*supplies,[this](const Json& selection) {return assetDeleteSupplies(selection,assetId);})) return true;
        if (const auto layer=info.find(personalGalleryMetadataKey);layer!=info.end() &&
            std::ranges::any_of(layer->at("images"),[this](const Json& choice) {
                // The gallery uses a separate namespace for personal payloads.
                return isAssetDeleteGalleryKey(choice.value("key",std::string{}),assetId);
            })) return true;
        if (const auto layer=info.find(personalGalleryMetadataKey);layer!=info.end())
            if (const auto keys=layer->find("visualKeys");keys!=layer->end())
                for (auto key=keys->begin();key!=keys->end();++key)
                    if (isAssetDeleteGalleryKey(key.key(),assetId)) return true;
        return std::ranges::any_of(scene.objects,[this](const auto& object) {return usesObject(object);}) ||
            std::ranges::any_of(sceneResourcePaths(scene),[this](const auto& path) {return usesPath(path);});
    }

    bool usesLocalPreset(const Path& path,const Json& local) const {
        // The manifest lists exact pins, but local launch and supplier
        // references can belong to independent objects or shelf fragments.
        for (const auto& [name,_]:local.at("resources").items())
            if (usesPath((root/pathValue(name)).wstring())) return true;
        PresetResourceScratch stage;
        ZipReader archive(profile_detail::ioPath(profileReadPath(path)));
        if (usesScene(readLocalPresetState(archive,stage.path,localSceneFile))) return true;
        for (const auto& item:local.at("objectLibrary")) {
            profileCancellationPoint();
            if (usesScene(readLocalPresetItem(archive,item).scene)) return true;
        }
        return false;
    }
};
} // namespace

LibraryResult LibraryManager::Impl::executePermanentAssetDelete(const Json& command,const ProbeState& current,
    const Path& sceneFile) {
    const auto id=command.at("id").get<std::string>();
    if (!safeId(id) || !command.at("sceneId").is_string() || command.at("sceneId").get_ref<const std::string&>().empty())
        throw E_INVALIDARG;
    (void)stateUnsigned(command.at("expectedGeneration"));
    const auto applying=command.at("action")==permanentAssetDeleteAction;
    const auto token=applying?command.at("planToken").get<std::string>():std::string{};
    if (applying && !isPrefabDigest(token)) throw E_INVALIDARG;
    if (builtin_asset::isId(id))
        return {E_ACCESSDENIED,L"기본 에셋은 앱이 제공합니다.",{},Json::array(),Json::array(),"failed","BUILTIN_ASSET_APP_OWNED"};
    if (!writable) throw LibraryFailure{E_ACCESSDENIED,loadError,"recovery_required",diagnostics,"PROFILE_UNAVAILABLE"};
    const auto mutex=profileMutex(root);
    std::lock_guard lock(*mutex);
    const auto& cards=catalog.at("assets");
    const auto found=std::ranges::find_if(cards,[&](const auto& card) {return card.at("id")==id;});
    if (found==cards.end())
        return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"설치한 에셋을 다시 선택해 주세요.",{},Json::array(),Json::array(),"stale",permanentDeleteChanged};
    const auto name=found->at("name").get<std::string>();
    const auto infoForCheck=metadata(current);
    const auto owned=assetDeleteOwnedObjects(infoForCheck,id);
    const auto originsForCheck=edit_mode::readSceneEditsFromJson(infoForCheck);
    const auto index=asset_resource_repository::read(root);
    std::vector<asset_resource_repository::RetirementResource> suppliedFiles;
    for (const auto& resource:index.entries())
        if (resource.assetId==id) suppliedFiles.push_back({resource.kind,resource.name,resource.path});
    std::vector<AssetDeleteDirectory> packageDirectories;
    for (const auto& version:found->at("revisions"))
        packageDirectories.push_back({versionPath(id,revisionField(version,"revision")),{},{},{}});
    std::map<Path,std::string> defaultDirectories;
    defaultDirectories.emplace(root/L"asset-resources"/wide(id)/L"default",std::string{});
    const AssetDeleteReferences currentReferences{root,id,packageDirectories,defaultDirectories,suppliedFiles};
    std::set<ObjectId> suppliedForCheck;
    if (const auto supplies=infoForCheck.find(resource_consumers::supplyMetadataKey);supplies!=infoForCheck.end())
        for (const auto& [slot,selection]:supplies->items()) if (assetDeleteSupplies(selection,id))
            if (const auto object=resource_consumers::supplyObjectId(slot,selection.at("type").get_ref<const std::string&>());object)
                suppliedForCheck.insert(*object);
    const bool inUse=std::ranges::any_of(current.objects,[&](const auto& object) {
        const auto origin=originsForCheck.objects.find(object.id);
        const auto* selection=gallery_scene::selection(infoForCheck,object.id);
        return owned.contains(object.id) || suppliedForCheck.contains(object.id) ||
            (origin!=originsForCheck.objects.end() && origin->second.source.assetId==id) ||
            (selection && isAssetDeleteGalleryKey(selection->value("key",std::string{}),id)) ||
            currentReferences.usesObject(object);
    });
    const auto checkToken=textHash(Json::array({*found,sceneJson(current),current.libraryMetadata,
        asset_resource_repository::readIndex(root)}).dump());
    Json fastBlockers=Json::array();
    if (inUse) fastBlockers.push_back({{"kind","current-object"},{"id",id},{"name",name}});
    Json fastPlan=Json::array({{{"kind","asset-permanent-delete-plan"},{"id",id},{"name",name},
        {"planToken",checkToken},{"canApply",!inUse},{"blockers",std::move(fastBlockers)},
        {"resources",Json::array()},{"objects",Json::array()}}});
    if (!applying) return {S_OK,L"에셋 사용 여부를 확인했습니다.",{},Json::array(),std::move(fastPlan)};
    if (token!=checkToken) return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"삭제 대상 또는 장면이 변경되었습니다.",
        {},Json::array(),std::move(fastPlan),"stale",permanentDeleteChanged};
    if (inUse) return {E_ACCESSDENIED,L"현재 이 에셋의 리소스를 사용 중인 객체가 있어 삭제할 수 없습니다.",
        {},Json::array(),std::move(fastPlan),"failed",permanentDeleteBlocked};

    Json blockers=Json::array(),objects=Json::array(),resources=Json::array();
    Json inputs={{"target",*found},{"sceneId",current.sceneId},{"generation",stateWireUnsigned(current.generation)},
        {"scene",textHash(Json::array({sceneJson(current),current.libraryMetadata}).dump())}};
    const auto block=[&](std::string_view kind,const std::string& key,const std::string& label) {
        Json row={{"kind",kind},{"id",key.empty()?kind:std::string_view(key)},{"name",label.empty()?kind:std::string_view(label)}};
        if (std::ranges::find(blockers,row)==blockers.end()) blockers.push_back(std::move(row));
    };
    const auto verify=[&](const char* kind,const std::string& key,const std::string& label,auto&& read) {
        try { read(); }
        catch (HRESULT code) {
            if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            block(kind,key,label);
        } catch (const std::bad_alloc&) { throw; }
        catch (...) { block(kind,key,label); }
    };

    std::vector<AssetDeleteDirectory> directories;
    std::map<Path,std::string> retirementRoots;
    const auto addRetirementRoot=[&](const Path& managed) {
        if (!std::filesystem::is_directory(profile_detail::ioPath(profileReadPath(managed)))) return;
        // Remove the per-asset scaffolding only when it contains this one
        // verified managed subtree. Unrelated siblings remain in place.
        const auto parent=managed.parent_path();
        const auto siblings=assetDeleteEntries(root,parent);
        const auto& exclusive=siblings.size()==1 && profile_detail::same(siblings.front(),managed)?parent:managed;
        retirementRoots.emplace(exclusive,profile_detail::hash(profileReadPath(exclusive)));
    };
    std::vector<asset_resource_repository::RetirementResource> targetResources;
    std::set<Path> otherPackagePaths;
    for (const auto& card:cards) {
        profileCancellationPoint();
        const auto assetId=card.at("id").get<std::string>();
        const auto target=assetId==id;
        const auto label=card.at("name").get<std::string>();
        verify("installed-asset-unverified",assetId,label,[&] {
            std::map<Path,const Json*> revisions;
            for (const auto& version:card.at("revisions"))
                if (!revisions.emplace(versionPath(assetId,revisionField(version,"revision")),&version).second) throw E_INVALIDARG;
            const auto versionRoot=assets/wide(assetId)/L"versions";
            const auto available=assetDeleteEntries(root,versionRoot);
            for (const auto& package:available) {
                const auto manifest=inspectAssetRevision(package,AssetRevisionStorage::Installed).second;
                if (manifest.at("assetId")!=assetId) throw E_INVALIDARG;
                auto revision=revisions.find(package);
                const bool archive=revision==revisions.end();
                if (archive) {
                    if (!developmentSnapshotPin(manifest) || !profile_detail::same(package,developmentSnapshotPath(manifest)))
                        throw E_INVALIDARG;
                } else {
                    const auto& descriptor=*revision->second;
                    if (descriptor.at("devRevision")!=manifest.at("devRevision") || descriptor.at("hash")!=manifest.at("hash") ||
                        content::toJson(contentContract(descriptor))!=content::toJson(contentContract(manifest))) throw E_INVALIDARG;
                    revisions.erase(revision);
                }
                if (target) {
                    verifyAssetDeleteDirectory(root,package,assetDeletePackageMembers(manifest));
                    directories.push_back({package,archive?"package-backup":"package",manifest.at("devRevision").get<std::string>(),
                        profile_detail::hash(profileReadPath(package))});
                }
                for (const auto& resource:manifest.at("resources")) {
                    const auto& kind=resource.at("kind").get_ref<const std::string&>();
                    if (!asset_resource_repository::supportedType(kind)) continue;
                    auto path=asset_resource_repository::managedPath(root,kind,resource.at("runtimeFile").get<std::string>(),
                        resource.at("sha256").get<std::string>());
                    if (target) {
                        const auto names=asset_resource_repository::resourceNames(resource,profile_detail::ioPath(profileReadPath(package)/
                            pathValue(resource.at("path").get<std::string>())),kind);
                        const auto filename=narrow(pathValue(resource.at("path").get<std::string>()).filename().wstring());
                        if (names.empty()) targetResources.push_back({kind,filename,std::move(path)});
                        else for (const auto& item:names) targetResources.push_back({kind,item.get<std::string>(),path});
                    } else otherPackagePaths.insert(std::move(path));
                }
            }
            if (!revisions.empty()) throw E_INVALIDARG;
            if (target) addRetirementRoot(versionRoot);
        });
    }

    verify("installed-resources-unverified",id,name,[&] {
        const auto defaults=root/L"asset-resources"/wide(id)/L"default";
        for (const auto& path:assetDeleteEntries(root,defaults)) {
            const auto index=readJson(path/L"resources.json");
            const auto data=readJson(path/L"data.json");
            const auto dev=index.at("devRevision").get<std::string>(),hash=index.at("hash").get<std::string>();
            if (index.at("format")!="WallpaperHUD.AssetResourceSources" || exactVersion(index)!=1 || index.at("assetId")!=id ||
                !dev.starts_with("r1.dev.") || !isPrefabDigest(hash) || path.filename()!=wide(dev+"-"+hash) ||
                data.at("format")!="WallpaperHUD.AssetResourceData" || exactVersion(data)!=1 || data.at("assetId")!=id)
                throw E_INVALIDARG;
            std::set<std::string> members{"resources.json","data.json"};
            for (const auto& resource:index.at("resources")) {
                const auto member=resource.at("source").get<std::string>();
                if (!safePackageName(member) || !members.insert(member).second) throw E_INVALIDARG;
                const auto file=path/pathValue(member);
                profile_detail::ordinaryPath(root,file);
                if (fileHash(file)!=resource.at("sha256").get_ref<const std::string&>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
            }
            verifyAssetDeleteDirectory(root,path,members);
            directories.push_back({path,"resource-defaults",dev,profile_detail::hash(profileReadPath(path))});
        }
        addRetirementRoot(defaults);
    });
    asset_resource_repository::RetirementPlan retirement;
    verify("resource-index-unverified",id,name,[&] {
        retirement=asset_resource_repository::planRetirement(root,id,targetResources,otherPackagePaths);
    });
    inputs["resourceRegistry"]=retirement.fingerprint;
    auto& packageInputs=inputs["packages"]; packageInputs=Json::array();
    for (const auto& item:directories) {
        packageInputs.push_back({{"path",pathText(item.path.lexically_relative(root))},{"hash",item.fingerprint}});
        resources.push_back({{"kind",item.kind},{"name",item.name}});
    }
    for (const auto& file:retirement.files) resources.push_back({{"kind",file.kind},{"name",file.name}});
    auto& retirementInputs=inputs["retirementRoots"];retirementInputs=Json::array();
    for (const auto& [path,digest]:retirementRoots)
        retirementInputs.push_back({{"path",pathText(path.lexically_relative(root))},{"hash",digest}});
    const AssetDeleteReferences references{root,id,directories,retirementRoots,retirement.files};

    auto info=metadata(current);
    const auto removed=assetDeleteOwnedObjects(info,id);
    const auto origins=edit_mode::readSceneEditsFromJson(info);
    std::set<ObjectId> suppliedObjects;
    if (const auto supplies=info.find(resource_consumers::supplyMetadataKey);supplies!=info.end())
        for (const auto& [slot,selection]:supplies->items()) if (assetDeleteSupplies(selection,id))
            if (const auto object=resource_consumers::supplyObjectId(slot,selection.at("type").get_ref<const std::string&>());object)
                suppliedObjects.insert(*object);
    const auto objectName=[&](const SavedObject& object) {
        return object.name.empty()?"#"+std::to_string(object.id):narrow(object.name);
    };
    for (const auto& object:current.objects) {
        const auto key=std::to_string(object.id);
        if (removed.contains(object.id)) {
            objects.push_back({{"id",stateWireUnsigned(object.id)},{"name",objectName(object)}});
            continue;
        }
        const auto origin=origins.objects.find(object.id);
        const auto* gallerySelection=gallery_scene::selection(info,object.id);
        if (references.usesObject(object) || assetDeleteObjectReference(object,removed) ||
            (origin!=origins.objects.end() && origin->second.source.assetId==id) || suppliedObjects.contains(object.id) ||
            (gallerySelection && isAssetDeleteGalleryKey(gallerySelection->value("key",std::string{}),id)))
            block("current-object",key,objectName(object));
    }
    const auto galleryChanged=pruneAssetDeleteGalleryVisualKeys(info,id);
    const auto sceneChanged=galleryChanged || std::ranges::any_of(info.at("instances"),[&](const Json& instance) {return instance.at("assetId")==id;});
    if (const auto workspace=info.find("assetScriptWorkspace");workspace!=info.end() &&
        (sceneChanged || workspace->value("assetId",std::string{})==id))
        block("studio-workspace",id,name);
    std::optional<ProbeState> candidate;
    verify("current-scene-unverified",current.sceneId,{},[&] {
        if (!blockers.empty() && !objects.empty()) return;
        candidate=sceneChanged?assetDeleteCandidate(current,id,removed,info):current;
        if (references.usesScene(*candidate)) block("current-scene",current.sceneId,{});
        if (sceneChanged && FAILED(prepareSceneCandidate(*candidate))) throw E_INVALIDARG;
    });

    for (const auto& preset:catalog.at("presets")) {
        const auto presetId=preset.at("id").get<std::string>();
        const auto presetName=preset.at("name").get<std::string>();
        for (const auto& version:preset.at("revisions")) verify("preset-unverified",presetId,presetName,[&] {
            if (assetDeletePortableDependencies(version,id)) {block("preset",presetId,presetName);return;}
            // Inactive archives keep their catalog pins but have no current
            // scene to inspect. Never attempt to decode them as v6 items.
            if (!preset_format::supportsPackageVersion(version.value("packageVersion",0u))) return;
            const auto order=revisionField(version,"revision");
            const auto path=hudPackPath(presetId,order);
            auto manifest=Json{};
            if (preset.value("deleted",false)) {
                profile_detail::ordinaryPath(root,path);
                ZipReader archive(profile_detail::ioPath(profileReadPath(path)));
                manifest=readPresetArchiveManifest(archive);
                if (manifest.at("id")!=presetId || revisionField(manifest,"revision")!=order || manifest.at("hash")!=version.at("hash"))
                    throw E_INVALIDARG;
                (void)validatePresetArchive(archive,manifest);
            } else manifest=readHudPackManifest(path);
            const auto local=manifest.find(localPresetKey);
            if (references.usesPreset(manifest) || (local!=manifest.end() && references.usesLocalPreset(path,*local)))
                block("preset",presetId,presetName);
        });
    }
    verify("object-library-unverified",{},"Object library",[&] {
        const object_library::Store store(root);
        for (const auto& row:store.model()) {
            profileCancellationPoint();
            const auto itemId=row.at("id").get<std::string>();
            const auto itemName=row.at("name").get<std::string>();
            verify("object-library-item-unverified",itemId,itemName,[&] {
                const auto fragment=store.load(itemId);
                if (references.usesScene(fragment.scene) || assetDeletePortableDependencies(fragment.context,id))
                    block("object-library-item",itemId,itemName);
            });
        }
    });

    const auto activeFile=sceneFile.empty()?root/L"probe-state.bin":profile_detail::normalized(sceneFile);
    const auto inspectSceneFile=[&](const Path& file,const char* kind,const char* unreadable) {
        const auto label=narrow(file.filename().wstring());
        verify(unreadable,label,label,[&] {
            const auto loaded=loadProbeState(file);
            if (FAILED(loaded.code) || !loaded.found) throw E_INVALIDARG;
            if (references.usesScene(loaded.state)) block(kind,loaded.state.sceneId,label);
        });
    };
    verify("saved-scenes-unverified",{},"Saved scenes",[&] {
        for (const auto& file:assetDeleteEntries(root,root,L".bin")) {
            if (profile_detail::same(file,activeFile)) continue;
            inspectSceneFile(file,"saved-scene","saved-scene-unverified");
        }
    });
    verify("recovery-scenes-unverified",{},"Recovery scenes",[&] {
        for (const auto& file:assetDeleteEntries(root,library/L"recovery-scenes",L".bin")) {
            inspectSceneFile(file,"recovery-scene","recovery-scene-unverified");
        }
    });
    verify("recovery-catalogs-unverified",{},"Recovery catalogs",[&] {
        for (const auto& file:assetDeleteEntries(root,library/L"recovery",L".json")) {
            if (!file.filename().wstring().starts_with(L"catalog-")) continue;
            const auto label=narrow(file.filename().wstring());
            verify("recovery-catalog-unverified",label,label,[&] {
                const auto saved=readJson(file);
                if (exactVersion(saved)!=preset_format::catalogVersion || !saved.at("assets").is_array() || !saved.at("presets").is_array())
                    throw E_INVALIDARG;
                if (std::ranges::any_of(saved.at("assets"),[&](const Json& asset) {return asset.at("id")==id;})) {
                    block("recovery-catalog",label,label);return;
                }
                for (const auto& preset:saved.at("presets")) for (const auto& version:preset.at("revisions"))
                    if (assetDeletePortableDependencies(version,id)) block("recovery-catalog",label,label);
            });
        }
    });

    inputs["blockers"]=blockers;
    const auto planToken=textHash(inputs.dump());
    const auto canApply=blockers.empty() && candidate.has_value();
    Json plan=Json::array({{{"kind","asset-permanent-delete-plan"},{"id",id},{"name",name},{"planToken",planToken},
        {"canApply",canApply},{"blockers",std::move(blockers)},{"resources",std::move(resources)},{"objects",std::move(objects)}}});
    if (!applying) return {S_OK,L"에셋 삭제 계획을 확인했습니다.",{},Json::array(),std::move(plan)};
    if (!canApply) return {E_ACCESSDENIED,L"에셋을 사용하는 항목이 남아 있습니다.",{},Json::array(),std::move(plan),"failed",permanentDeleteBlocked};
    auto* transaction=activeProfileTransaction();
    if (!transaction) throw E_UNEXPECTED;
    for (const auto& [path,digest]:retirementRoots) {
        if (profile_detail::hash(profileReadPath(path))!=digest) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        transaction->retirePath(path);
    }
    asset_resource_repository::stageRetirement(root,id,retirement);
    std::erase_if(catalog.at("assets").get_ref<Json::array_t&>(),[&](const Json& card) {return card.at("id")==id;});
    if (const auto rows=catalog.find("assetResourceDiagnostics");rows!=catalog.end())
        std::erase_if(rows->get_ref<Json::array_t&>(),[&](const Json& row) {return row.value("assetId",std::string{})==id;});
    std::erase_if(slotHighlightCache,[&](const auto& entry) {return entry.first.starts_with(id+"/");});
    saveCatalog();
    return {S_OK,L"에셋을 영구 삭제했습니다.",sceneChanged?std::move(candidate):std::nullopt,Json::array(),std::move(plan)};
}
