// Included by asset_library.cpp in the Studio authoring build.
namespace {
struct OriginMigrationAsset {
    Path target;
    Json verified,manifest,script;
    std::string relative;
    std::map<ObjectId,std::string> publicIds;
};
struct OriginMigrationPreset {
    Path target;
    Json manifest;
    std::string beforeHash,fileHash;
};

bool addMigrationSlotRecipe(Json& editMode,const Json& recipe) {
    if (recipe.is_null() || editMode.contains("slotItemPrefab")) return true;
    auto& prefabs=editMode.at("prefabs");
    const auto existing=std::find_if(prefabs.begin(),prefabs.end(),[&](const Json& prefab) {return prefab.at("id")==recipe.at("id");});
    if (existing!=prefabs.end() && *existing!=recipe) return false;
    if (existing==prefabs.end()) prefabs.push_back(recipe);
    editMode["slotItemPrefab"]=recipe.at("id");
    return true;
}

void removeLegacyMenuLock(Json& editMode) {
    auto& menu=editMode.at("objectMenu");
    auto result=Json::array();
    for (const auto& action:menu) {
        if (action=="lock" || (action=="separator" && (result.empty() || result.back()=="separator"))) continue;
        result.push_back(action);
    }
    if (!result.empty() && result.back()=="separator") result.erase(result.end()-1);
    menu=std::move(result);
}

const Json* assetEditModeOwner(const Json& scripts) {
    const auto found=std::find_if(scripts.begin(),scripts.end(),[](const Json& script) {return script.contains("editMode");});
    return found==scripts.end()?nullptr:&*found;
}
}

LibraryResult LibraryManager::Impl::migrateEditOrigins(const Json& command,const ProbeState& current,const Path& sceneFile) {
    using namespace asset_resources;
    const bool applying=command.at("action")=="studio.applyEditOrigins";
    const auto expectedToken=stringField(command,"expectedPlanToken");
    if (applying && !isPrefabDigest(expectedToken)) throw E_INVALIDARG;
    const auto mismatch=[] {throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);};
    if (command.at("sceneId")!=current.sceneId || stateUnsigned(command.at("expectedGeneration"))!=current.generation) mismatch();
    const auto project=checkedProject(command);
    const auto receiptPath=library/L"edit-origin-migration-v1/receipt.json";
    if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(receiptPath))))
        return {S_OK,L"편집 출처 변환이 이미 완료되었습니다.",{},Json::array(),Json::array({readJson(receiptPath)})};

    std::map<std::string,Json> gitRecipes;
    Json inputs={{"sceneId",current.sceneId},{"generation",stateWireUnsigned(current.generation)},
        {"sceneContent",textHash(Json::array({sceneJson(current),current.libraryMetadata}).dump())},
        {"catalog",fileHash(library/L"catalog.json")},{"projectRoot",pathText(project)}};
    inputs["git"]=Json::array();
    for (const auto* slug:{L"sponge-hud",L"block-hud"}) {
        const auto source=project/L"content/assets"/slug/L"revisions/r1.dev.40";
        const auto manifest=readJson(source/L"manifest.json");
        const auto document=readJson(source/L"scripts/edit-mode.ascrt");
        const auto& scripts=manifest.at("scripts");
        const auto descriptor=std::find_if(scripts.begin(),scripts.end(),[](const Json& row) {
            return row.at("path")=="scripts/edit-mode.ascrt";
        });
        if (manifest.at("devRevision")!="r1.dev.40" || descriptor==scripts.end() ||
            descriptor->at("sha256")!=textHash(document.dump()) || manifest.at("hash")!=textHash(assetScriptLogical(manifest).dump()))
            mismatch();
        const auto& declaration=document.at("editMode");
        const auto menu=parseAssetMenuDeclaration(declaration);
        if (menu.slotItemPrefabId.empty()) throw E_INVALIDARG;
        const auto& recipes=declaration.at("prefabs");
        const auto recipe=std::find_if(recipes.begin(),recipes.end(),[&](const Json& row) {return row.at("id")==menu.slotItemPrefabId;});
        if (recipe==recipes.end() || !gitRecipes.emplace(manifest.at("assetId").get<std::string>(),*recipe).second)
            throw E_INVALIDARG;
        inputs["git"].push_back({{"assetId",manifest.at("assetId")},{"hash",manifest.at("hash")}});
    }

    Json details=Json::array();
    const auto preserved=[&](const char* kind,const std::string& id,const char* reason) {
        details.push_back({{"kind","edit-origin-preserved"},{"targetKind",kind},{"id",id},{"reason",reason}});
    };
    std::map<std::string,OriginMigrationAsset> verifiedAssets;
    inputs["assets"]=Json::array();
    for (const auto& asset:catalog.at("assets")) {
        if (asset.value("deleted",false) || revisionField(asset,"latestRevision")!=developmentContentRevision) continue;
        const auto id=asset.at("id").get<std::string>();
        try {
            const auto& revisions=asset.at("revisions");
            const auto version=std::find_if(revisions.begin(),revisions.end(),[](const Json& row) {
                return revisionField(row,"revision")==developmentContentRevision;
            });
            if (version==revisions.end()) {preserved("asset",id,"catalog-head-missing");continue;}
            if (!mutableDevelopmentHead(developmentContentRevision,*version)) {
                preserved("asset",id,"exact-editable-head-unverified");
                continue;
            }
            const auto target=versionPath(id,developmentContentRevision);
            auto [stable,verified]=inspectAssetRevision(target,AssetRevisionStorage::Installed);
            auto manifest=readJson(target/L"manifest.json");
            if (verified.at("assetId")!=id || verified.at("hash")!=version->at("hash") ||
                !mutableDevelopmentHead(developmentContentRevision,manifest)) {
                preserved("asset",id,"exact-editable-head-unverified");
                continue;
            }
            const auto oldScripts=verified.at("assetScripts");
            auto scripts=oldScripts;
            declareAuthoredPublicObjects(stable,scripts);
            const auto* newOwner=assetEditModeOwner(scripts);
            const auto gitRecipe=gitRecipes.find(id);
            if (!newOwner && gitRecipe!=gitRecipes.end() && !scripts.empty()) {
                scripts.front()["editMode"]={{"version",1},{"anchors",Json::array()},
                    {"objectMenu",Json::array()},{"emptyMenu",Json::array()},{"prefabs",Json::array()}};
                newOwner=&scripts.front();
            }
            OriginMigrationAsset plan{target,std::move(verified),std::move(manifest)};
            if (newOwner) {
                auto declaration=newOwner->at("editMode");
                removeLegacyMenuLock(declaration);
                if (gitRecipe!=gitRecipes.end() && !addMigrationSlotRecipe(declaration,gitRecipe->second)) {
                    preserved("asset",id,"local-slot-prefab-id-conflicts");
                    continue;
                }
                for (const auto& row:declaration.value("publicObjects",Json::array()))
                    plan.publicIds.emplace(stateUnsigned(row.at("objectId")),row.at("prefabId").get<std::string>());
                const auto ownerId=newOwner->at("id").get<std::string>();
                const auto original=std::find_if(oldScripts.begin(),oldScripts.end(),[&](const Json& row) {return row.at("id")==ownerId;});
                if (original==oldScripts.end()) throw E_INVALIDARG;
                if (!original->contains("editMode") || original->at("editMode")!=declaration) {
                    plan.relative=newOwner->at("path").get<std::string>();
                    plan.script=readJson(child(target,plan.relative));
                    plan.script["editMode"]=declaration;
                    for (auto& descriptor:plan.manifest.at("scripts")) if (descriptor.at("path")==plan.relative)
                        descriptor["sha256"]=textHash(plan.script.dump());
                    auto contract=contentContract(plan.manifest);
                    if (std::find(contract.requirements.requiredCapabilities.begin(),contract.requirements.requiredCapabilities.end(),
                        assetEditModeCapability)==contract.requirements.requiredCapabilities.end())
                        contract.requirements.requiredCapabilities.push_back(assetEditModeCapability);
                    plan.manifest["contentContract"]=content::toJson(contract);
                    plan.manifest["hash"]=textHash(assetScriptLogical(plan.manifest).dump());
                    details.push_back({{"kind","edit-origin-asset"},{"assetId",id},{"devRevision","r1.dev.40"},
                        {"previousHash",plan.verified.at("hash")},{"hash",plan.manifest.at("hash")}});
                }
            }
            inputs["assets"].push_back({{"assetId",id},{"files",plan.verified.at("_fileState")},
                {"nextHash",plan.manifest.at("hash")}});
            verifiedAssets.emplace(id,std::move(plan));
        } catch (HRESULT code) {
            if (applying || code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            preserved("asset",id,"installed-assets-could-not-be-verified");
        } catch (...) {
            // A failed verification can be retried only while there is no completion receipt.
            if (applying) throw;
            preserved("asset",id,"installed-assets-could-not-be-verified");
        }
    }

    std::vector<OriginMigrationPreset> presets;
    inputs["presets"]=Json::array();
    for (const auto& card:catalog.at("presets")) {
        if (card.value("deleted",false) || revisionField(card,"latestRevision")!=developmentContentRevision) continue;
        const auto id=card.at("id").get<std::string>();
        try {
            const auto& versions=card.at("revisions");
            const auto version=std::find_if(versions.begin(),versions.end(),[](const Json& row) {
                return revisionField(row,"revision")==developmentContentRevision;
            });
            if (version==versions.end() || !preset_format::supportsPackageVersion(version->value("packageVersion",0u)) ||
                !canWritePublicPreset(developmentContentRevision,*version)) continue;
            const auto path=hudPackPath(id,developmentContentRevision);
            auto manifest=readHudPackManifest(path);
            const auto hash=manifest.at("hash").get<std::string>();
            const auto physical=fileHash(path);
            if (manifest.at("id")!=id || hash!=version->at("hash").get<std::string>() ||
                !canWritePublicPreset(developmentContentRevision,manifest)) mismatch();
            inputs["presets"].push_back({{"id",id},{"hash",hash},{"fileHash",physical}});
            auto& placements=manifest.at("placements");
            if (std::none_of(placements.begin(),placements.end(),[](const Json& row) {return row.at("locked")==true;}))
                continue;
            bool unresolvedReadFailure=false;
            const auto plan=planHudPack(path,current,true,&unresolvedReadFailure);
            if (unresolvedReadFailure) throw E_FAIL;
            const auto& result=plan.at("diagnostics").front();
            if (result.at("skippedPlacements")!=0) {
                preserved("preset",id,"placement-source-unverified");
                continue;
            }
            for (auto& placement:placements) placement["locked"]=false;
            manifest.erase("_fileHash");
            manifest.erase("_settings");
            manifest.erase("hash");
            manifest["hash"]=textHash(manifest.dump());
            details.push_back({{"kind","edit-origin-preset"},{"presetId",id},{"devRevision","r1.dev.40"},
                {"previousHash",hash},{"hash",manifest.at("hash")}});
            presets.push_back({path,std::move(manifest),hash,physical});
        } catch (HRESULT code) {
            if (applying || code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            preserved("preset",id,"preset-could-not-be-verified");
        } catch (...) {
            if (applying) throw;
            preserved("preset",id,"preset-could-not-be-verified");
        }
    }

    auto candidate=current;
    auto info=metadata(candidate);
    auto edits=edit_mode::readSceneEditsFromJson(info);
    const auto workspace=studioWorkspaceModel(current);
    auto authoring=asset_script::readWorkspace(current);
    if (!authoring.is_null()) asset_script::validateWorkspace(current,authoring);
    const auto objects=objectIndex(current);
    std::set<ObjectId> resolved;
    bool sceneChanged=info.contains("editMode") && info.at("editMode").at("version")==1;
    for (auto& instance:info.at("instances")) {
        const auto id=instance.at("assetId").get<std::string>(),instanceId=instance.at("id").get<std::string>();
        const auto found=verifiedAssets.find(id);
        if (found==verifiedAssets.end() || !snapshotPackageMatches(instance,found->second.verified)) {
            preserved("instance",instanceId,"live-asset-identity-unverified");
            continue;
        }
        const auto& plan=found->second;
        for (const auto& [stable,runtime]:instance.at("elements").items()) {
            const auto objectId=stateUnsigned(runtime),stableId=stateUnsigned(Json(stable));
            const auto object=objects.find(objectId);
            if (object==objects.end() || !directEditExposure(*object->second)) continue;
            if (const auto stored=edits.objects.find(objectId);stored!=edits.objects.end()) {
                if (stored->second.instanceId==instanceId && publicDefinitionRecord(plan.verified,stored->second.source))
                    resolved.insert(objectId);
                continue;
            }
            if (const auto prefab=plan.publicIds.find(stableId);prefab!=plan.publicIds.end()) {
                edits.objects.emplace(objectId,edit_mode::ObjectOrigin{instanceId,{id,developmentContentRevision,prefab->second}});
                resolved.insert(objectId);
                sceneChanged=true;
            } else if (!authoring.is_null() && authoring.at("assetId")==id && !asset_script::objectOwner(authoring,objectId).empty()) {
                edits.objects.emplace(objectId,edit_mode::ObjectOrigin{instanceId,
                    {id,developmentContentRevision,"object-"+std::to_string(stableId)}});
                resolved.insert(objectId);
                sceneChanged=true;
            }
        }
        if (plan.relative.empty()) continue;
        const auto beforeHash=instance.at("hash").get<std::string>();
        const auto afterHash=plan.manifest.at("hash").get<std::string>();
        for (auto& definition:candidate.particleDefinitions)
            if (definition.assetId==id && definition.revisionHash==beforeHash) definition.revisionHash=afterHash;
        for (auto& playlist:candidate.audio.playlists)
            if (playlist.assetId==id && playlist.revisionHash==beforeHash) playlist.revisionHash=afterHash;
        instance["hash"]=afterHash;
        instance["packagePath"]=pathText(plan.target);
        copyContract(plan.manifest,instance);
        sceneChanged=true;
        if (authoring.is_null() || authoring.at("assetId")!=id) continue;
        for (auto& script:authoring.at("scripts")) if (script.contains("editMode")) {
            auto& declaration=script.at("editMode");
            if (const auto git=gitRecipes.find(id);git!=gitRecipes.end() && !addMigrationSlotRecipe(declaration,git->second)) {
                preserved("authoring",instanceId,"draft-slot-prefab-id-conflicts");
                continue;
            }
            removeLegacyMenuLock(declaration);
        }
    }
    for (const auto& object:current.objects) if (directEditExposure(object) && !resolved.contains(object.id)) {
        const auto old=edits.objects.find(object.id);
        if (old!=edits.objects.end()) {
            const auto asset=verifiedAssets.find(old->second.source.assetId);
            if (asset!=verifiedAssets.end() && publicDefinitionRecord(asset->second.verified,old->second.source) &&
                std::any_of(info.at("instances").begin(),info.at("instances").end(),[&](const Json& instance) {
                    return instance.at("id")==old->second.instanceId && instance.at("assetId")==old->second.source.assetId;
                })) continue;
        }
        preserved("object",std::to_string(object.id),"object-source-unverified");
    }
    for (const auto& preset:presets) if (auto binding=info.find("presetBinding");binding!=info.end() &&
        binding->value("id",std::string{})==preset.manifest.at("id").get<std::string>() &&
        binding->value("hash",std::string{})==preset.beforeHash && binding->at("devRevision")=="r1.dev.40") {
        (*binding)["hash"]=preset.manifest.at("hash");
        sceneChanged=true;
    }
    if (sceneChanged) {
        setMetadata(candidate,info);
        if (!authoring.is_null()) asset_script::writeWorkspace(candidate,authoring);
        edit_mode::writeSceneEdits(candidate,edits);
    }
    const auto token=textHash(Json::array({inputs,details}).dump());
    Json summary={{"kind","edit-origin-migration"},{"planToken",token},{"sceneId",current.sceneId},
        {"expectedGeneration",stateWireUnsigned(current.generation)},{"receiptPath",pathText(receiptPath)},
        {"sceneChanges",sceneChanged},{"presetCount",presets.size()},{"catalogSha256",inputs.at("catalog")}};
    details.insert(details.begin(),summary);
    if (!applying) return {S_OK,L"편집 출처 변환 대상을 확인했습니다.",{},Json::array(),std::move(details)};
    if (expectedToken!=token) mismatch();
    auto* transaction=activeProfileTransaction();
    if (!transaction) throw E_UNEXPECTED;
    if (fileHash(library/L"catalog.json")!=inputs.at("catalog").get<std::string>()) mismatch();

    // The journal retains the original catalog, scene and presets until this
    // operation commits. Their replacements need no second recovery copy.
    for (const auto& [id,plan]:verifiedAssets) if (!plan.relative.empty()) {
        const auto currentPackage=inspectAssetRevision(plan.target,AssetRevisionStorage::Installed).second;
        if (currentPackage.at("_fileState")!=plan.verified.at("_fileState")) mismatch();
        const auto stage=makeStage();
        const auto existing=profileReadPath(plan.target);
        copyAssetScriptFiles(existing,stage,plan.manifest);
        copyFile(existing/L"scene.bin",stage/L"scene.bin");
        for (const auto& resource:plan.manifest.at("resources")) {
            const auto relative=resource.at("path").get<std::string>();
            copyFile(child(existing,relative),child(stage,relative));
        }
        writeText(child(stage,plan.relative),plan.script.dump(2));
        writeText(stage/L"manifest.json",plan.manifest.dump(2));
        const auto installed=installAssetDirectory(stage);
        if (installed.id!=id || installed.manifest.at("hash")!=plan.manifest.at("hash")) mismatch();
    }
    for (const auto& preset:presets) {
        if (fileHash(preset.target)!=preset.fileHash) mismatch();
        const auto id=preset.manifest.at("id").get<std::string>();
        const auto stage=makeStage();
        ZipReader previous(profile_detail::ioPath(profileReadPath(preset.target)));
        const auto next=profileWritePath(preset.target);
        writeText(stage/L"manifest.json",preset.manifest.dump(2));
        ZipWriter zip(profile_detail::ioPath(next));
        zip.addFile("manifest.json",profile_detail::ioPath(stage/L"manifest.json"));
        for (const auto& [relative,_]:previous.entries()) if (relative!="manifest.json") {
            const auto file=child(stage,relative);
            std::filesystem::create_directories(profile_detail::ioPath(file.parent_path()));
            previous.extract(relative,profile_detail::ioPath(file));
            zip.addFile(relative,profile_detail::ioPath(file));
        }
        zip.finish();
        auto& card=findHudPack(id);
        for (auto& revision:card.at("revisions")) if (revisionField(revision,"revision")==developmentContentRevision)
            revision["hash"]=preset.manifest.at("hash");
    }
    if (sceneChanged && !workspace.at("dirty").get<bool>())
        catalog["studioWorkspace"]["baselineHash"]=studioWorkspaceFingerprint(candidate,workspace.at("kind").get<std::string>());
    saveCatalog();

    // Read the staged packages through the same catalog and readers Studio
    // uses after restart, including resolution of the rewritten placements.
    Impl reopened(root);
    if (!reopened.writable || reopened.catalog!=catalog) mismatch();
    for (const auto& preset:presets) {
        const auto plan=reopened.planHudPack(preset.target,candidate);
        if (plan.at("diagnostics").front().at("skippedPlacements")!=0) mismatch();
    }
    auto resourcePaths=sceneResourcePaths(candidate);
    const bool replacingAssets=std::ranges::any_of(verifiedAssets,[](const auto& entry) {return !entry.second.relative.empty();});
    object_library::Store::PackagePins objectLibraryPins,peerPins,recoveryPins;
    bool objectLibraryReferencesUnverified=false;
    if (replacingAssets) try {
        const object_library::Store objects(root);
        objectLibraryPins=objects.packagePins();
        const auto savedObjectPaths=objects.pins();
        resourcePaths.insert(resourcePaths.end(),savedObjectPaths.begin(),savedObjectPaths.end());
    } catch (HRESULT code) {
        if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
        objectLibraryReferencesUnverified=true;
    } catch (...) {
        objectLibraryReferencesUnverified=true;
    }
    const auto activeFile=sceneFile.empty()?root/L"probe-state.bin":profile_detail::normalized(sceneFile);
    const auto verifyStoredScenes=[&](const Path& directory,object_library::Store::PackagePins& pins) {
        try {
            for (const auto& path:assetDeleteEntries(root,directory,L".bin")) {
                if (profile_detail::same(path,activeFile)) continue;
                profileCancellationPoint();
                const auto backup=loadProbeState(profileReadPath(path));
                if (FAILED(backup.code)) throw backup.code;
                if (!backup.found) throw E_INVALIDARG;
                const auto backupInfo=metadata(backup.state);
                for (const auto& pin:backupInfo.at("instances"))
                    pins.emplace(pin.at("assetId").get<std::string>(),pin.at("hash").get<std::string>());
                const auto backupPaths=sceneResourcePaths(backup.state);
                resourcePaths.insert(resourcePaths.end(),backupPaths.begin(),backupPaths.end());
            }
            return true;
        } catch (HRESULT code) {
            if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
        } catch (...) {}
        return false;
    };
    const bool peerReferencesUnverified=replacingAssets && !verifyStoredScenes(root,peerPins);
    const bool recoveryReferencesUnverified=replacingAssets && !verifyStoredScenes(library/L"recovery-scenes",recoveryPins);
    const auto referencedPath=[&](const Path& target) {
        return std::any_of(resourcePaths.begin(),resourcePaths.end(),[&](const auto& resource) {
            return profile_detail::within(target,profile_detail::normalized(root/Path(resource)));
        });
    };
    std::size_t retiredAssets=0,retiredResourceSnapshots=0;
    for (const auto& [id,plan]:verifiedAssets) if (!plan.relative.empty()) {
        const auto installed=reopened.inspectAssetRevision(plan.target,AssetRevisionStorage::Installed).second;
        if (!snapshotPackageMatches(plan.manifest,installed)) mismatch();
        const auto& previous=plan.verified;
        const auto& previousHash=previous.at("hash");
        const auto samePreviousHash=[&](const Json& pin) {
            return pin.is_object() && pin.value("assetId",std::string{})==id && pin.contains("hash") && pin.at("hash")==previousHash;
        };
        bool previousPinned=std::any_of(info.at("instances").begin(),info.at("instances").end(),samePreviousHash);
        for (const auto& card:reopened.catalog.at("presets")) if (!card.value("deleted",false))
            for (const auto& revision:card.at("revisions")) {
                const auto pins=revision.value("assetPins",Json::array());
                previousPinned=previousPinned || std::any_of(pins.begin(),pins.end(),samePreviousHash);
            }
        for (const auto& instance:info.at("instances")) if (samePreviousHash(instance) || snapshotPackageMatches(instance,installed)) {
            if (!instance.contains("packagePath")) mismatch();
            const auto& path=instance.at("packagePath").get_ref<const std::string&>();
            if (profile_detail::same(profile_detail::normalized(pathValue(path)),plan.target) &&
                !snapshotPackageMatches(instance,installed)) mismatch();
        }
        if (previousPinned) {
            preserved("asset-archive",id,"previous-package-still-referenced");
            continue;
        }
        if (objectLibraryReferencesUnverified || objectLibraryPins.contains({id,previousHash.get<std::string>()})) {
            preserved("asset-archive",id,objectLibraryReferencesUnverified?"object-library-references-could-not-be-verified":
                "previous-package-in-object-library");
            continue;
        }
        if (peerReferencesUnverified || peerPins.contains({id,previousHash.get<std::string>()})) {
            preserved("asset-archive",id,peerReferencesUnverified?"saved-scene-references-could-not-be-verified":
                "previous-package-in-saved-scene");
            continue;
        }
        if (recoveryReferencesUnverified || recoveryPins.contains({id,previousHash.get<std::string>()})) {
            preserved("asset-archive",id,recoveryReferencesUnverified?"recovery-references-could-not-be-verified":
                "previous-package-in-recovery-scene");
            continue;
        }
        if (developmentSnapshotPin(previous) && !snapshotPackageMatches(previous,installed)) {
            const auto archive=developmentSnapshotPath(previous);
            if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(archive)))) {
                profile_detail::ordinaryPath(root,archive);
                if (referencedPath(archive)) preserved("asset-archive",id,"previous-package-path-still-referenced");
                else {
                    if (!snapshotPackageMatches(previous,reopened.readPackage(archive).second)) mismatch();
                    transaction->retirePath(archive);
                    ++retiredAssets;
                }
            }
        }
        if (previousHash==installed.at("hash")) continue; // Both identities use the same defaults.
        const auto defaults=root/L"asset-resources"/wide(id)/L"default"/wide("r1.dev.40-"+previousHash.get<std::string>());
        if (!std::filesystem::exists(profile_detail::ioPath(profileReadPath(defaults)))) continue;
        profile_detail::ordinaryPath(root,defaults);
        if (referencedPath(defaults)) {
            preserved("resource-snapshot",id,"previous-default-path-still-referenced");
            continue;
        }
        const auto index=readJson(defaults/L"resources.json");
        if (index.at("format")!="WallpaperHUD.AssetResourceSources" || exactVersion(index)!=1 ||
            index.at("assetId")!=id || index.at("devRevision")!="r1.dev.40" || index.at("hash")!=previousHash) mismatch();
        transaction->retirePath(defaults);
        ++retiredResourceSnapshots;
    }
    summary["applied"]=true;
    summary["retiredAssetCount"]=retiredAssets;
    summary["retiredResourceSnapshotCount"]=retiredResourceSnapshots;
    details.front()=summary;
    summary["details"]=details;
    writeText(profileWritePath(receiptPath,true),summary.dump(2));
    // The caller saves and reopens this scene before the journal can publish
    // replacements or remove the superseded copies.
    return {S_OK,L"개발 편집 출처를 변환하고 대체된 개발 자료를 정리했습니다.",
        std::move(candidate),Json::array(),std::move(details)};
}
