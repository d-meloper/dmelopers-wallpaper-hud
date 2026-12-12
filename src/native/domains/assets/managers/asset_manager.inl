#include "asset_update_all.inl"

bool compatibleAssetCopyDefinitions(const Json& before,const Json& after) {
    if (before.contains("sourceObjectId")!=after.contains("sourceObjectId") ||
        before.contains("objectGroup")!=after.contains("objectGroup")) return false;
    if (before.contains("objectGroup") && before.at("objectGroup")!=after.at("objectGroup")) return false;
    for (const auto* type:{"basic","custom"}) {
        const auto& original=before.at("object").at("components").at(type);
        const auto& replacement=after.at("object").at("components").at(type);
        if (original.size()!=replacement.size()) return false;
        for (const auto& entry:original.items()) if (!replacement.contains(entry.key())) return false;
    }
    return true;
}

template<class Definition>
std::map<std::string,std::string> rebaseAssetPlaybackDefinitions(std::vector<Definition>& copied,
    const std::vector<Definition>& current,const AssetParticleScope& source,const AssetParticleScope& target) {
    std::map<std::string,std::string> ids;
    std::map<std::string,const Definition*> existing;
    for (const auto& value:current) if (value.assetId==target.assetId && value.revisionHash==target.revisionHash)
        existing.emplace(value.id,&value);
    for (auto& value:copied) {
        if (value.assetId!=source.assetId || value.revisionHash!=source.revisionHash) continue;
        const auto previous=value.id;
        value.assetId=target.assetId;
        value.revisionHash=target.revisionHash;
        if (const auto at=existing.find(previous);at!=existing.end() && *at->second!=value) {
            const auto equivalent=std::ranges::find_if(existing,[&](const auto& entry) {
                auto comparison=value;
                comparison.id=entry.first;
                return comparison==*entry.second;
            });
            if (equivalent!=existing.end()) value.id=equivalent->first;
            else do { value.id=profile_detail::token(); } while (existing.contains(value.id));
        }
        if (!ids.emplace(previous,value.id).second) throw E_INVALIDARG;
        existing.try_emplace(value.id,&value);
    }
    return ids;
}

AssetParticleScope playbackScope(const Json& instance) {
    return {instance.at("assetId").get<std::string>(),instance.at("hash").get<std::string>()};
}

void rebaseAssetCopyPlayback(ProbeState& copied,const ProbeState& current,const Json& before,const Json& after,
    const std::set<ObjectId>* members=nullptr) {
    const auto source=playbackScope(before),target=playbackScope(after);
    const auto particles=rebaseAssetPlaybackDefinitions(copied.particleDefinitions,current.particleDefinitions,source,target);
    const auto playlists=rebaseAssetPlaybackDefinitions(copied.audio.playlists,current.audio.playlists,source,target);
    const auto replace=[](std::string& id,const auto& mapping) {
        if (const auto next=mapping.find(id);next!=mapping.end()) id=next->second;
    };
    for (auto& object:copied.objects) {
        if (members && !members->contains(object.id)) continue;
        if (object.basic.particlePlayback) replace(object.basic.particlePlayback->particleId,particles);
        if (object.basic.audioPlayback) replace(object.basic.audioPlayback->playlistId,playlists);
    }
}

void retainAssetCopyAttachments(const Json& original,Json& replacement) {
    const auto attachments=original.find("attachmentIds");
    if (attachments==original.end()) return;
    std::set<ObjectId> originals;
    for (const auto& [_,id]:replacement.at("elements").items()) originals.insert(stateUnsigned(id));
    for (const auto& value:*attachments)
        if (!originals.contains(stateUnsigned(value))) replacement["attachmentIds"].push_back(value);
}

template<class Library>
LibraryResult AssetManager::execute(Library& owner,const std::string& action,const std::string& id,
    const Json& command,const ProbeState& current,const std::vector<ObjectId>& selection) {
    if (action=="asset.planUpdateAll" || action=="asset.updateAll")
        return updateAll(owner,action,id,command,current);
    return executeImpl(owner,action,id,command,current,selection,nullptr);
}

template<class Library>
LibraryResult AssetManager::executeImpl(Library& owner,const std::string& action,const std::string& id,
    const Json& command,const ProbeState& current,const std::vector<ObjectId>& selection,AssetUpdateBatch* batch) {
    const auto retainItemActive=[](SavedObject& object,Object pose) {
        const auto localActive=object.transform.active;
        object.transform=std::move(pose);
        if (object.item()) object.transform.active=localActive;
    };
    const auto remapKnownGroupReferences=[](ObjectGroupComponent& group,const std::map<ObjectId,ObjectId>& ids) {
        remapObjectGroupReferences(group,ids);
    };
    const auto remapKnownSlotPresentationReference=[](std::optional<SlotPresentationComponent>& rule,
        const std::map<ObjectId,ObjectId>& ids) {
        if (rule && rule->sourceGroupId) {
            if (const auto found=ids.find(*rule->sourceGroupId);found!=ids.end()) rule->sourceGroupId=found->second;
            else { rule->sourceGroupId.reset();rule->sourceEnabled=false; }
        }
    };
    const auto remapKnownBarReferences=[](IndicatorBarComponent& bar,const std::map<ObjectId,ObjectId>& ids) {
        const auto known=[&](ObjectId& id) { if (const auto found=ids.find(id);found!=ids.end()) id=found->second; };
        for (auto& cell:bar.cells) { known(cell.cellId);known(cell.emptyImageId);known(cell.filledImageId); }
    };
    const auto remapKnownChildSizeReference=[](std::optional<ChildSizeComponent>& childSize,const std::map<ObjectId,ObjectId>& ids) {
        if (!childSize) return;
        if (const auto found=ids.find(childSize->childId);found!=ids.end()) childSize->childId=found->second;
        else childSize->childId=0;
    };
    const auto remapKnownHoverTargets=[](std::optional<HoverSendComponent>& sender,const std::map<ObjectId,ObjectId>& ids) {
        if (!sender) return;
        for (auto& target:sender->targetIds)
            if (const auto found=ids.find(target);found!=ids.end()) target=found->second;
    };
    auto& catalog=owner.catalog;
    auto& root=owner.root;
    enum class PlacementAdmission { Absent, AlreadyPlaced, Upgrade };
    const auto placementAdmission=[&](const std::string& assetId,unsigned revision,const Json& manifest) {
        const auto info=metadata(current);
        auto admission=PlacementAdmission::Absent;
        for (const auto& instance:info.at("instances")) {
            if (instance.at("assetId")!=assetId) continue;
            const auto placed=revisionField(instance,"revision");
            if (placed>revision || (placed==revision && (instance.at("hash")==manifest.at("hash") ||
                !mutableDevelopmentHead(revision,instance) || !mutableDevelopmentHead(revision,manifest))))
                return PlacementAdmission::AlreadyPlaced;
            admission=PlacementAdmission::Upgrade;
        }
        return admission;
    };
    if (action=="asset.importLocal") {
        const auto path=pathValue(command.at("path").get<std::string>());
        const auto catalogOnly=command.value("catalogOnly",false);
        const auto installed=owner.installAssetZip(path);
        if (catalogOnly)
            return {S_OK,L"에셋 개정을 라이브러리에서 사용할 수 있습니다.",{},Json::array(),
                Json::array({{{"kind","asset-import"},{"assetId",installed.id},
                    {"devRevision",installed.manifest.at("devRevision")},{"hash",installed.manifest.at("hash")}}})};
        const auto admission=placementAdmission(installed.id,installed.revision,installed.manifest);
        if (admission==PlacementAdmission::AlreadyPlaced)
            return {S_OK,L"에셋을 라이브러리에서 사용할 수 있습니다. 현재 장면의 배치를 유지했습니다.",{}};
        if (!installed.first && admission==PlacementAdmission::Absent)
            return {S_OK,L"에셋 개정을 라이브러리에서 사용할 수 있습니다.",{}};
        const auto displaySkipped=[&](const std::wstring& reason) -> LibraryResult {
            const auto message=L"에셋은 라이브러리에 설치했지만 현재 장면에는 표시하지 않았습니다. "+reason;
            return {S_OK,message,{},Json::array(),Json::array({{{"kind","safe-skip"},
                {"warningCode","ASSET_INITIAL_DISPLAY_SKIPPED"},{"message",narrow(message)},
                {"assetId",installed.id},{"devRevision",installed.manifest.at("devRevision")},
                {"hash",installed.manifest.at("hash")}}})};
        };
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
        if (admission==PlacementAdmission::Upgrade) {
            const auto& card=owner.findAsset(installed.id);
            if (hasVerifiedPublishedAssetPlacement(card,current) || verifiedPublishedAssetRevision(card,installed.manifest))
                return displaySkipped(L"공개 에셋의 개정을 바꾸려면 업데이트 계획을 확인하세요.");
        }
#else
        if (owner.studioWorkspaceModel(current).at("kind")=="asset")
            return displaySkipped(L"현재 열린 에셋의 파일 소속을 보존했습니다. 프리셋 작업 장면에서 인스턴스를 추가하세요.");
#endif
        const auto stable=readSceneFile(owner.versionPath(installed.id,installed.revision)/L"scene.bin");
        if ((admission==PlacementAdmission::Absent && (current.objects.size()+stable.objects.size()>stateLimits::objects ||
            current.links.size()+stable.links.size()>stateLimits::links)) || nextId(current)>=UINT64_MAX-stable.objects.size())
            return displaySkipped(L"장면의 객체 또는 연결 한도에 도달했습니다.");
        auto scene=current;
        auto diagnostics=Json::array();
        try {
            owner.addAssetInstance(scene,assetPin(installed.id,installed.revision,installed.manifest),uuid(),nullptr,
                "default",{},nullptr,true,admission==PlacementAdmission::Upgrade);
            if (admission==PlacementAdmission::Upgrade) owner.normalizeAssetInstances(scene,&diagnostics);
        } catch (const LibraryFailure& failure) {
            if (failure.code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            auto skipped=displaySkipped(failure.message);
            for (const auto& detail:failure.diagnostics) skipped.diagnostics.push_back(detail);
            return skipped;
        } catch (HRESULT failure) {
            if (failure==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            return displaySkipped(L"설치한 개정을 현재 장면에 적용할 수 없어 기존 배치를 유지했습니다.");
        } catch (const std::wstring& failure) {
            return displaySkipped(failure);
        }
        preserveAppState(scene,current);
        if (FAILED(prepareSceneCandidate(scene)))
            return displaySkipped(L"현재 장면과 함께 표시할 수 없어 기존 배치를 유지했습니다.");
        return {S_OK,admission==PlacementAdmission::Upgrade?L"로컬 에셋을 설치하고 장면의 배치를 최신 개정으로 통합했습니다.":
            L"로컬 에셋을 설치하고 기본 레이아웃 인스턴스를 추가했습니다.",std::move(scene),Json::array(),std::move(diagnostics)};
    }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    if (action=="asset.saveSceneRevision") {
        if (current.objects.empty()) throw std::wstring(L"현재 장면에 저장할 객체가 없습니다.");
        auto& asset=owner.findAsset(id);
        const auto previousRevision=asset.at("latestRevision").get<unsigned>();
        const auto revision=owner.nextRevision(asset);
        if (revision!=developmentContentRevision) throw E_INVALIDARG;
        auto info=metadata(current);
        const Json* target=nullptr;
        for (const auto& instance:info.at("instances")) if (instance.value("assetId",std::string{})==id) {
            if (target) throw std::wstring(L"같은 에셋의 인스턴스가 여러 개 있습니다. 편집할 장면을 하나로 정리하세요.");
            target=&instance;
        }
        const auto sourceRevision=target?revisionField(*target,"revision"):previousRevision;
        const auto sourcePath=target && target->contains("packagePath")?
            pathValue(target->at("packagePath").get<std::string>()):owner.versionPath(id,sourceRevision);
        auto [previous,manifest]=owner.readPackage(sourcePath);
        manifest=runtimeManifest(manifest,previous,sourcePath);
        const auto detailRegistry=detail_scene::readRegistry(current);
        std::vector<ObjectId> allIds;
        allIds.reserve(current.objects.size());
        for (const auto& object:current.objects)
            if (object.id!=detailRegistry.root && object.id!=detailRegistry.backdrop) allIds.push_back(object.id);
        const std::set<ObjectId> included(allIds.begin(),allIds.end());
        auto stable=selectionScene(current,allIds);
        stable.particleDefinitions=current.particleDefinitions;stable.audio=current.audio;
        stable.responsiveLayout=current.responsiveLayout;
        const auto selectedContract=selectionContract(current,stable);
        std::map<ObjectId,ObjectId> runtimeToStable,stableToRuntime;
        ObjectId next=owner.stableHighwater(asset);
        if (target) {
            next=std::max(next,target->value("nextStableId",ObjectId{1}));
            for (const auto& element:target->at("elements").items()) {
                const auto runtime=element.value().get<ObjectId>();
                if (!included.contains(runtime)) continue;
                const auto stableId=static_cast<ObjectId>(std::stoull(element.key()));
                runtimeToStable.emplace(runtime,stableId);
                stableToRuntime.emplace(stableId,runtime);
            }
        }
        for (const auto objectId:allIds) if (!runtimeToStable.contains(objectId)) {
            const auto stableId=reserveObjectId(next);
            runtimeToStable.emplace(objectId,stableId);
            stableToRuntime.emplace(stableId,objectId);
        }
        stable.libraryMetadata.clear();
        remapScene(stable,runtimeToStable);
        const auto& oldLayouts=manifest.at("layouts");
        Json layouts=Json::array();
        std::string defaultName="기본 레이아웃";
        for (const auto& layout:oldLayouts) if (layout.value("id",std::string{})=="default") {
            defaultName=layout.value("name",defaultName); break;
        }
        layouts.push_back(layoutJson(stable,"default",defaultName));
        for (const auto& old:oldLayouts) if (old.value("id",std::string{})!="default") {
            auto layout=old;
            Json elements=Json::object();
            for (const auto& object:stable.objects) {
                const auto key=std::to_string(object.id);
                const auto placement=layoutPlacementJson(object);
                auto saved=layout.at("elements").value(key,placement);
                if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic)
                    for (const auto* field:{"width","height","sizeExplicit"}) saved[field]=placement.at(field);
                elements[key]=std::move(saved);
            }
            layout["elements"]=std::move(elements);
            layouts.push_back(std::move(layout));
        }
        auto contract=contentContract(manifest);
        contract.origin=content::deriveOrigin({contract.origin,selectedContract.origin});
        contract.requirements=content::mergeRequirements(contract.requirements,selectedContract.requirements);
        auto versionCommand=revisionCommand(manifest,profileReadPath(sourcePath),command);
        const auto scriptWorkspace=asset_script::readWorkspace(current);
        if (!scriptWorkspace.is_null()) {
            asset_script::validateWorkspace(current,scriptWorkspace);
            if (scriptWorkspace.at("assetId")!=id) throw E_INVALIDARG;
            auto descriptors=scriptWorkspace.at("scripts");
            asset_script::projectDetailSceneDeclarations(descriptors,detailRegistry);
            versionCommand["assetScripts"]=asset_script::remapDescriptors(std::move(descriptors),runtimeToStable);
            versionCommand[editor_layouts::workspaceKey]=scriptWorkspace.value(editor_layouts::workspaceKey,Json{});
        }
        if (target && versionCommand.contains("assetScripts"))
            versionCommand["assetScripts"]=asset_common::bakeInstanceOptions(versionCommand.at("assetScripts"),*target);
        Json diagnostics=Json::array();
        if (versionCommand.contains("userControls"))
            versionCommand["userControls"]=userEditCheckedControls(versionCommand.at("userControls"),stable,true,&diagnostics);

        // A deliberate source selection supersedes the installed gallery relationship
        // even when another original has the same managed image filename.
        if (target && manifest.contains(asset_gallery::manifestField) && info.contains(resource_layers::selectionKey)) {
            auto& gallery=manifest.at(asset_gallery::manifestField);
            auto linked=gallery.find(asset_gallery::linkedObjectImagesField);
            const auto& owners=info.at(resource_layers::selectionKey).at("instances");
            const auto selections=owners.find(target->at("id").get_ref<const std::string&>());
            if (linked!=gallery.end() && selections!=owners.end() && selections->at("assetId")==id) {
                for (const auto& [stableKey,change]:selections->at("objects").items()) {
                    const auto image=change.find("image");
                    if (image!=change.end() && image->value("layer",std::string{})=="default-draft" &&
                        image->value("state",std::string{})=="selected") linked->erase(stableKey);
                }
                if (linked->empty()) gallery.erase(linked);
            }
        }
        const auto descriptor=owner.writeVersion(id,revision,stable,layouts,versionCommand,std::move(contract),next,&manifest,
            profileReadPath(sourcePath));
        asset["latestRevision"]=revision;
        storeRevisionDescriptor(asset["revisions"],descriptor);
        auto nextInstance=owner.instanceFor(stable,stableToRuntime,id,revision,"default",owner.versionPath(id,revision));
        if (target) {
            nextInstance["id"]=target->at("id");
            nextInstance["userOverrides"]=target->value("userOverrides",Json::object());
            nextInstance["controlOverrides"]=target->value("controlOverrides",Json::object());
        }
        nextInstance["nextStableId"]=descriptor.at("nextStableId");
        info["instances"]=Json::array({std::move(nextInstance)});
        if (!scriptWorkspace.is_null()) {
            info[asset_script::workspaceKey]["scripts"]=asset_script::remapDescriptors(
                descriptor.at("assetScripts"),stableToRuntime);
        }
        auto scene=current;
        rebaseAuthoringParticleScope(scene,info.dump());rebaseAuthoringAudioScope(scene,info.dump());
        setMetadata(scene,info);
        (void)owner.refreshDevelopmentPackPins(id);
        owner.saveCatalog();
        return {S_OK,L"현재 장면의 모든 객체를 에셋의 새 개발 개정으로 저장했습니다.",std::move(scene),Json::array(),std::move(diagnostics)};
    }
    if (action=="asset.openForEditing") {
        auto& asset=owner.findAsset(id);
        const auto revision=asset.at("latestRevision").get<unsigned>();
        const auto path=owner.versionPath(id,revision);
        auto [stable,manifest]=owner.readPackage(path);
        manifest=runtimeManifest(manifest,stable,path);
        ProbeState scene;
        scene.sceneId=current.sceneId;scene.generation=current.generation;
        scene.nextObjectId=nextId(current);
        scene.responsiveLayout=current.responsiveLayout;
        owner.addAssetInstance(scene,assetPin(id,revision,manifest),uuid());
        preserveAppState(scene,current);
        if (FAILED(prepareSceneCandidate(scene))) throw std::wstring(L"선택한 에셋을 편집 장면으로 열 수 없습니다. 현재 장면을 유지합니다.");
        return {S_OK,L"에셋을 편집용으로 열었습니다.",std::move(scene)};
    }
    if (action=="asset.importImage" || action=="asset.saveSelection") {
        ProbeState scene,materialized=current;
        if (action=="asset.importImage") {
            const auto path=pathValue(command.at("path").get<std::string>());
            if (!std::filesystem::is_regular_file(profile_detail::ioPath(path)) || _wcsicmp(path.extension().c_str(),L".whasset")) throw E_INVALIDARG;
            SavedObject object; object.id=1; object.basic.image=SavedImage{path.wstring(),command.value("width",0.0),command.value("height",0.0),{}};
            if (command.value("animated",false)) object.basic.image->animationSpeed=1;
            object.name=wide(displayName(command,pathText(path.stem()))); scene.objects.push_back(object); scene.selectedId=1;
        } else {
            scene=selectionScene(current,selection,SelectedAudioScopes::MergeIntoAsset);
            std::set<ObjectId> included; for (const auto& object:scene.objects) included.insert(object.id);
            std::set<ObjectId> outsideTargets;
            for (const auto& object:current.objects) if (!included.contains(object.id)) {
                if (const auto& sender=object.basic.hoverSend)
                    outsideTargets.insert(sender->targetIds.begin(),sender->targetIds.end());
                if (object.custom.item && object.custom.item->tooltip) {
                    const auto& tooltip=*object.custom.item->tooltip;
                    if (tooltip.displayObjectId) outsideTargets.insert(tooltip.displayObjectId);
                    if (tooltip.textObjectId) outsideTargets.insert(tooltip.textObjectId);
                }
            }
            std::set<ObjectId> sharedReceivers,tooltipDisplays;
            for (const auto& object:scene.objects) {
                if (object.basic.hoverReceive && outsideTargets.contains(object.id)) sharedReceivers.insert(object.id);
                if (object.custom.item && object.custom.item->tooltip) {
                    const auto& tooltip=*object.custom.item->tooltip;
                    if (tooltip.displayObjectId) tooltipDisplays.insert(tooltip.displayObjectId);
                    if (outsideTargets.contains(tooltip.textObjectId)) sharedReceivers.insert(tooltip.textObjectId);
                }
            }
            for (const auto display:tooltipDisplays) {
                // A shared descendant can belong to a different Item's smaller
                // display tree. Copy from this Item's root to preserve both trees.
                const auto subtree=descendants(scene,{display});
                if (std::any_of(subtree.begin(),subtree.end(),[&](const auto id){return outsideTargets.contains(id);}))
                    sharedReceivers.insert(display);
            }
            const auto copied=descendants(scene,std::move(sharedReceivers));
            auto sequence=nextId(current);
            std::map<ObjectId,ObjectId> mapping;
            for (const auto& object:scene.objects)
                mapping.emplace(object.id,copied.contains(object.id)?reserveObjectId(sequence):object.id);
            if (!copied.empty()) for (auto& candidate:materialized.objects) {
                if (!included.contains(candidate.id) || copied.contains(candidate.id)) continue;
                remapKnownHoverTargets(candidate.basic.hoverSend,mapping);
                if (candidate.custom.item && candidate.custom.item->tooltip)
                    remapItemTooltipReferences(*candidate.custom.item->tooltip,mapping);
                if (candidate.basic.clickAction) remapObjectAction(*candidate.basic.clickAction,mapping,false);
                if (auto& childSize=candidate.basic.childSize;childSize)
                    if (const auto child=mapping.find(childSize->childId);child!=mapping.end()) childSize->childId=child->second;
            }
            // The saved asset and live scene must use the same copied receiver tree.
            remapScene(scene,mapping);
            for (const auto& object:scene.objects) if (!included.contains(object.id)) materialized.objects.push_back(object);
            for (const auto& link:scene.links) if (!included.contains(link.child)) materialized.links.push_back(link);
            materialized.nextObjectId=sequence;
        }
        const auto assetId=uuid(),name=displayName(command,action=="asset.importImage"?narrow(scene.objects.front().name):"새 에셋");
        auto contract=action=="asset.saveSelection"?selectionContract(current,scene):content::ContentContract{};
        auto descriptor=owner.writeVersion(assetId,developmentContentRevision,scene,Json::array({layoutJson(scene,"default","기본 레이아웃")}),command,std::move(contract));
        catalog["assets"].push_back({{"id",assetId},{"name",name},{"favorite",false},{"createdAt",now()},
            {"latestRevision",developmentContentRevision},{"revisions",Json::array({descriptor})},{"deleted",false}});
        LibraryResult result; result.message=L"에셋을 라이브러리에 저장했습니다.";
        if (action=="asset.saveSelection") {
            const auto package=owner.versionPath(assetId,developmentContentRevision);
            auto info=metadata(materialized);
            std::set<ObjectId> ids;
            std::map<ObjectId,ObjectId> mapping;
            for (const auto& object:scene.objects) { ids.insert(object.id); mapping.emplace(object.id,object.id); }
            if (!scene.audio.playlists.empty()) {
                // Use the installed package's exact scope, script IDs, and verified audio paths.
                auto packaged=owner.readPackage(package).first;
                std::map<ObjectId,const AudioPlaybackComponent*> playlists;
                for (const auto& object:packaged.objects)
                    if (object.basic.audioPlayback && !object.basic.audioPlayback->playlistId.empty())
                        playlists.emplace(object.id,&*object.basic.audioPlayback);
                // The stable IDs in this package are already the live IDs, including copied receivers.
                for (auto& object:materialized.objects)
                    if (const auto binding=playlists.find(object.id);binding!=playlists.end())
                        object.basic.audioPlayback=*binding->second;
                scene.audio=std::move(packaged.audio);
            }
            mergeAssetAudioState(materialized,scene);
            removeOwnership(info,ids);
            info["instances"].push_back(owner.instanceFor(scene,mapping,assetId,developmentContentRevision,"default",package));
            setMetadata(materialized,info);
            pruneAssetAudioScopes(materialized);
            result.scene=std::move(materialized);
        }
        owner.saveCatalog(); return result;
    }
#endif
    if (action=="asset.rename" || action=="asset.favorite" || action=="asset.delete") {
        auto& asset=owner.findAsset(id);
        if (action=="asset.rename") asset["name"]=displayName(command,asset.at("name").get<std::string>());
        if (action=="asset.favorite") asset["favorite"]=command.value("value",command.value("favorite",!asset.value("favorite",false)));
        if (action=="asset.delete") asset["deleted"]=true; // Immutable versions remain available to existing instances.
        owner.saveCatalog(); return {S_OK,action=="asset.delete"?L"에셋을 라이브러리에서 삭제했습니다. 적용 중인 구성은 유지됩니다.":L"에셋 정보를 저장했습니다.",{}};
    }
    if (action=="asset.removeInstance") {
        auto scene=current; auto info=metadata(current); auto* instance=owner.selectedInstance(info,selection,id,command);
        if (!instance) throw std::wstring(L"제거할 인스턴스를 하나 지정하세요.");
        const auto identity=instance->at("id"); std::set<ObjectId> ids;
        for (const auto& element:instance->at("elements").items()) ids.insert(element.value().get<ObjectId>());
        auto detailRegistry=detail_scene::readRegistry(current);
        // User attachments belong to the scene. Detach them in world space.
        ObjectGraph graph; TransformMap local;
        for (const auto& object:scene.objects) { graph.add(object.id); local.emplace(object.id,object.transform); }
        for (const auto& link:scene.links) graph.connect(link.parent,link.child);
        const auto world=resolveTransforms(graph,local); if (!world) throw E_INVALIDARG;
        for (const auto& link:scene.links) if (ids.contains(link.parent) && !ids.contains(link.child)) {
            auto child=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& object){return object.id==link.child;});
            if (child!=scene.objects.end()) retainItemActive(*child,world->at(child->id));
        }
        // A receiver shared with a surviving sender remains in the scene.
        for (const auto& object:scene.objects) if (!ids.contains(object.id) && object.basic.hoverSend)
            for (const auto target:object.basic.hoverSend->targetIds) ids.erase(target);
        std::erase_if(scene.objects,[&](const auto& object){return ids.contains(object.id);});
        std::erase_if(scene.links,[&](const auto& link){return ids.contains(link.parent)||ids.contains(link.child);});
        auto& instances=info["instances"]; instances.erase(std::remove_if(instances.begin(),instances.end(),[&](const auto& value){return value.at("id")==identity;}),instances.end());
        if (ids.contains(scene.selectedId)) scene.selectedId=scene.objects.empty()?UINT64_MAX:scene.objects.front().id;
        detachMissingChildSizeBindings(scene);
        setMetadata(scene,info);pruneAssetParticleScopes(scene);pruneAssetAudioScopes(scene);
        std::vector<ObjectId> retiredDetails;
        for (const auto content:detailRegistry.contents) if (ids.contains(content)) retiredDetails.push_back(content);
        if (!retiredDetails.empty()) {
            detail_scene::attachIncoming(scene,{},{});
            detail_scene::clearRetiredLaunches(scene,current,retiredDetails);
        }
        return {S_OK,L"인스턴스를 장면에서 제거했습니다. 사용자 attachment와 라이브러리 개정은 보존했습니다.",std::move(scene)};
    }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    if (action=="asset.saveRevision" || action=="asset.saveLayout") {
        auto& asset=owner.findAsset(id); auto info=metadata(current); auto* instance=owner.selectedInstance(info,selection,id,command);
        if (!instance) throw std::wstring(L"이 에셋의 적용된 객체를 선택하세요.");
        const auto oldRevision=asset.at("latestRevision").get<unsigned>(),revision=owner.nextRevision(asset);
        if (revision>stateLimits::revisions) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        // A layout is authored against this instance's exact composition,
        // including when latest has acquired different stable objects.
        const auto sourceRevision=action=="asset.saveLayout"?revisionField(*instance,"revision"):oldRevision;
        const auto sourcePath=action=="asset.saveLayout" && instance->contains("packagePath")?pathValue(instance->at("packagePath").get<std::string>()):owner.versionPath(id,sourceRevision);
        auto [base,manifest]=owner.readPackage(sourcePath);
        manifest=runtimeManifest(manifest,base,sourcePath);
        std::map<ObjectId,ObjectId> mapping;
        const auto highwater=owner.stableHighwater(asset);
        auto stable=owner.stableInstance(current,*instance,action=="asset.saveRevision",&mapping,highwater); auto layouts=manifest.at("layouts");
        userEditRestoreBaseValues(stable,*instance,manifest);
        std::string layoutId=stringField(command,"layoutId",instance->value("layoutId",std::string("default")));
        auto layout=std::find_if(layouts.begin(),layouts.end(),[&](const auto& value){return value.at("id")==layoutId;});
        if (action=="asset.saveRevision") {
            base=stable;
            if (layout==layouts.end()) { layoutId="default"; layouts.push_back(layoutJson(stable,layoutId,"기본 레이아웃")); }
            else *layout=layoutJson(stable,layoutId,layout->at("name").get<std::string>());
            // Existing named layouts retain their positions for matching stable
            // elements. New elements inherit this revision's placement.
            for (auto& saved:layouts) {
                Json elements=Json::object();
                for (const auto& object:base.objects) {
                    const auto key=std::to_string(object.id);
                    const auto placement=layoutPlacementJson(object);
                    auto retained=saved.at("elements").value(key,placement);
                    if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic)
                        for (const auto* field:{"width","height","sizeExplicit"}) retained[field]=placement.at(field);
                    elements[key]=std::move(retained);
                }
                saved["elements"]=std::move(elements);
            }
        } else {
            const auto packageObjects=objectIndex(base);
            const auto currentObjects=objectIndex(stable);
            std::set<ObjectId> changed;
            for (const auto& object:stable.objects) {
                const auto found=packageObjects.find(object.id);
                if (found==packageObjects.end() ||
                    withoutPlacement(objectJson(*found->second))!=
                    withoutPlacement(objectJson(object))) changed.insert(object.id);
            }
            for (const auto& object:base.objects) if (!currentObjects.contains(object.id)) changed.insert(object.id);
            std::set<std::pair<ObjectId,ObjectId>> beforeLinks,currentLinks;
            for (const auto& link:base.links) beforeLinks.emplace(link.parent,link.child);
            for (const auto& link:stable.links) currentLinks.emplace(link.parent,link.child);
            if (beforeLinks!=currentLinks) {
                for (const auto& link:beforeLinks) if (!currentLinks.contains(link)) {changed.insert(link.first);changed.insert(link.second);}
                for (const auto& link:currentLinks) if (!beforeLinks.contains(link)) {changed.insert(link.first);changed.insert(link.second);}
            }
            const auto beforeScene=sceneJson(base),currentScene=sceneJson(stable);
            const auto workspace=asset_script::readWorkspace(current);
            const bool commonOptionsChanged=(!workspace.is_null() && workspace.at("assetId")==id &&
                asset_common::assetOptions(workspace.at("scripts"))!=manifest.value("commonOptions",Json::array())) ||
                !instance->value("commonOptionOverrides",Json::object()).empty() ||
                !instance->value("commonOptionExclusions",Json::object()).empty();
            const bool editorLayoutsChanged=!workspace.is_null() && workspace.at("assetId")==id &&
                workspace.value(editor_layouts::workspaceKey,Json{})!=manifest.value(editor_layouts::dataKey,Json{});
            const bool particlesChanged=assetParticleContent(beforeScene)!=assetParticleContent(currentScene) ||
                audioSceneContent(beforeScene)!=audioSceneContent(currentScene);
            if (commonOptionsChanged) for (const auto& object:base.objects) changed.insert(object.id);
            if (!changed.empty() || commonOptionsChanged || particlesChanged || editorLayoutsChanged) return {E_INVALIDARG,
                L"레이아웃에는 배치만 저장할 수 있습니다. 변경한 객체를 에셋 스크립트의 새 개정으로 저장하세요.",{},
                Json::array(),Json::array({{{"kind","layout-non-placement-changes"},{"assetId",id},
                    {"objectIds",std::vector<ObjectId>(changed.begin(),changed.end())},{"commonOptions",commonOptionsChanged},
                    {"objectEditorLayouts",editorLayoutsChanged}}}),
                "failed","LAYOUT_NON_PLACEMENT_CHANGES"};
            layoutId=uuid(); layouts.push_back(layoutJson(stable,layoutId,displayName(command,"새 레이아웃")));
        }
        auto contract=contentContract(manifest);
        std::vector<ObjectId> contractIds;
        for (const auto& element:instance->at("elements").items()) contractIds.push_back(element.value().get<ObjectId>());
        const auto selectedContract=selectionContract(current,selectionScene(current,contractIds));
        contract.origin=content::deriveOrigin({contract.origin,selectedContract.origin});
        contract.requirements=content::mergeRequirements(contract.requirements,selectedContract.requirements);
        auto versionCommand=revisionCommand(manifest,profileReadPath(sourcePath),command);
        auto authoring=asset_script::readWorkspace(current);
        if (!authoring.is_null() && authoring.at("assetId")==id) {
            asset_script::validateWorkspace(current,authoring);
            // Layout saves retain pending file membership and declarations. Only
            // their eventual write paths change; validate the complete target
            // set before creating a new immutable package.
            std::map<ObjectId,ObjectId> runtimeToStable;
            for (const auto& [stableId,runtime]:mapping) runtimeToStable.emplace(runtime,stableId);
            versionCommand["assetScripts"]=asset_script::remapDescriptors(authoring.at("scripts"),runtimeToStable);
            versionCommand[editor_layouts::workspaceKey]=authoring.value(editor_layouts::workspaceKey,Json{});
        } else authoring=nullptr;
        if (versionCommand.contains("assetScripts"))
            versionCommand["assetScripts"]=asset_common::bakeInstanceOptions(versionCommand.at("assetScripts"),*instance);
        Json diagnostics=Json::array();

        const auto descriptor=owner.writeVersion(id,revision,base,layouts,versionCommand,std::move(contract),highwater,&manifest,
            profileReadPath(sourcePath));
        asset["latestRevision"]=revision; storeRevisionDescriptor(asset["revisions"],descriptor);
        ProbeState baseline=base; Json newManifest=manifest; newManifest["layouts"]=layouts; applyLayout(baseline,newManifest,layoutId,root);
        const auto previous=*instance;
        *instance=owner.instanceFor(baseline,mapping,id,revision,layoutId,owner.versionPath(id,revision)); (*instance)["id"]=previous.at("id");
        retainAssetCopyAttachments(previous,*instance);
        (*instance)["userOverrides"]=previous.value("userOverrides",Json::object());
        (*instance)["controlOverrides"]=previous.value("controlOverrides",Json::object());
        (*instance)["nextStableId"]=std::max({instance->at("nextStableId").get<ObjectId>(),previous.value("nextStableId",ObjectId{1}),descriptor.at("nextStableId").get<ObjectId>()});
        if (action=="asset.saveLayout") (*instance)["tombstones"]=previous.value("tombstones",Json::array());
        if (!authoring.is_null()) info[asset_script::workspaceKey]=std::move(authoring);
        auto scene=current;rebaseAuthoringParticleScope(scene,info.dump());rebaseAuthoringAudioScope(scene,info.dump()); setMetadata(scene,info);
        (void)owner.refreshDevelopmentPackPins(id);
        owner.saveCatalog();
        return {S_OK,action=="asset.saveRevision"?L"에셋의 새 버전을 저장했습니다. 다른 적용 인스턴스는 유지됩니다.":L"새 레이아웃을 새 에셋 버전에 저장했습니다.",std::move(scene),Json::array(),std::move(diagnostics)};
    }
#endif
    if (action=="asset.add" || action=="asset.update" || action=="asset.applyLayout") {
        auto& asset=owner.findAsset(id);
        const auto revision=batch?revisionField(batch->manifest,"revision"):
            revisionField(command,"revision",asset.at("latestRevision").get<unsigned>());
        const auto& revisions=asset.at("revisions");
        const auto installed=std::find_if(revisions.begin(),revisions.end(),[&](const Json& row) {
            return revisionField(row,"revision")==revision;
        });
        const bool published=installed!=revisions.end() && installed->contains("publication");
        if (published && action=="asset.add" && (!command.contains("revision") || !command.contains("expectedHash")))
            throw E_INVALIDARG;
        if (published && action=="asset.update" && !batch) denyUnplannedPublicAssetChange();
        const auto sourcePath=batch?batch->packagePath:owner.versionPath(id,revision);
        auto [stable,manifest]=batch?std::pair{batch->package,batch->manifest}:owner.readPackage(sourcePath);
        manifest=runtimeManifest(manifest,stable,sourcePath);
        if ((command.contains("expectedHash") && command.at("expectedHash")!=manifest.at("hash")) ||
            (published && (installed->at("hash")!=manifest.at("hash") ||
                content::toJson(contentContract(*installed))!=content::toJson(contentContract(manifest)))))
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"선택한 에셋 개정이 변경되었습니다. 다시 선택하세요.",
                "stale",Json::array(),"ASSET_ADD_PIN_CHANGED"};
        const auto layoutId=stringField(command,"layoutId","default");
        if (action=="asset.add") {
            const auto admission=placementAdmission(id,revision,manifest);
            if (admission==PlacementAdmission::AlreadyPlaced)
                return {S_OK,L"같은 에셋이 이미 이 장면에 있습니다.",{}};
            if (admission==PlacementAdmission::Upgrade) {
                if (published) denyUnplannedPublicAssetChange();
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
                if (hasVerifiedPublishedAssetPlacement(asset,current)) denyUnplannedPublicAssetChange();
#endif
                auto result=current;
                // The authored anchor supplies defaults for omitted coordinates.
                std::optional<std::pair<double,double>> anchor;
                if (command.contains("x") || command.contains("y")) {
                    applyLayout(stable,manifest,layoutId,root);
                    const auto details=assetDetailSceneContents(manifest.at("assetScripts"));
                    const auto authoredRoots=roots(stable);
                    const auto rootId=std::ranges::find_if(authoredRoots,[&](ObjectId value) {
                        return std::ranges::find(details,value)==details.end();
                    });
                    if (rootId!=authoredRoots.end()) {
                        const auto authored=std::ranges::find(stable.objects,*rootId,&SavedObject::id);
                        anchor.emplace(command.value("x",authored->transform.x),command.value("y",authored->transform.y));
                    }
                }
                owner.addAssetInstance(result,assetPin(id,revision,manifest),uuid(),nullptr,layoutId,anchor,nullptr,true,true);
                auto diagnostics=Json::array();
                owner.normalizeAssetInstances(result,&diagnostics);
                preserveAppState(result,current);
                return {S_OK,L"현재 배치를 최신 에셋 개정으로 통합했습니다.",std::move(result),Json::array(),std::move(diagnostics)};
            }
        }
        applyLayout(stable,manifest,layoutId,root);
        auto result=current; auto info=metadata(current);
        const auto previousDetails=detail_scene::readRegistry(current);
        const auto packageDetails=assetDetailSceneContents(manifest.at("assetScripts"));
        const std::set<ObjectId> packageDetailIds(packageDetails.begin(),packageDetails.end());
        auto* instance=action=="asset.add"?nullptr:owner.selectedInstance(info,selection,id,command);
        if (action!="asset.add" && !instance) throw std::wstring(L"업데이트할 에셋의 적용된 객체를 선택하세요.");
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
        if (instance && !batch && (published || verifiedPublishedAssetRevision(asset,*instance)) &&
            !snapshotPackageMatches(*instance,manifest)) denyUnplannedPublicAssetChange();
#endif
        const bool preserve=instance && action=="asset.update" && stringField(command,"mode","preserve")=="preserve";
        const bool shelfOnly=instance && instance->at("elements").empty();
        const auto galleryLayer=preserve?info.find(gallery_scene::metadataKey):info.end();
        auto* galleryGeometry=galleryLayer==info.end()?nullptr:&galleryLayer->at("geometry");
        const auto activeGalleryGeometry=[galleryGeometry](const SavedObject& object) -> Json* {
            if (!galleryGeometry) return nullptr;
            const auto found=galleryGeometry->find(std::to_string(object.id));
            if (found==galleryGeometry->end() || found->at("applied")!=gallery_scene::shape(object)) return nullptr;
            return &*found;
        };
        const auto stableRoots=roots(stable); if (stableRoots.empty()) throw E_INVALIDARG;
        std::set<ObjectId> mainRoots;
        for (const auto rootId:stableRoots) if (!packageDetailIds.contains(rootId)) mainRoots.insert(rootId);
        const auto primaryRoot=mainRoots.empty()?stableRoots.front():*std::ranges::find_if(stableRoots,
            [&](ObjectId rootId){return mainRoots.contains(rootId);});
        if (action=="asset.applyLayout") {
            const auto previous=*instance;
            const auto priorPath=previous.contains("packagePath")?pathValue(previous.at("packagePath").get<std::string>()):
                owner.versionPath(id,revisionField(previous,"revision"));
            const auto [prior,priorManifest]=owner.readPackage(priorPath);
            const auto script=[&](const ProbeState& scene) {
                Json value={{"objects",Json::object()},{"links",Json::array()}};
                for (const auto& object:scene.objects)
                    value["objects"][std::to_string(object.id)]=withoutPlacement(objectJson(object));
                std::set<std::pair<ObjectId,ObjectId>> links;
                for (const auto& link:scene.links) links.emplace(link.parent,link.child);
                for (const auto& [parent,child]:links) value["links"].push_back({parent,child});
                value["assetParticles"]=assetParticleContent(scene);value["assetAudio"]=audioSceneContent(sceneJson(scene));
                return value;
            };
            if (script(prior)!=script(stable) || assetDetailSceneContents(priorManifest.at("assetScripts"))!=packageDetails ||
                priorManifest.value("commonOptions",Json::array())!=
                manifest.value("commonOptions",Json::array())) return {E_INVALIDARG,
                L"다른 에셋 스크립트의 레이아웃은 적용할 수 없습니다. 에셋 개정을 먼저 업데이트하세요.",{},
                Json::array(),Json::array(),"failed","LAYOUT_SCRIPT_MISMATCH"};
            std::map<ObjectId,ObjectId> mapping;
            for (const auto& element:previous.at("elements").items())
                mapping.emplace(static_cast<ObjectId>(std::stoull(element.key())),element.value().get<ObjectId>());
            ObjectGraph graph; TransformMap local;
            for (const auto& object:current.objects) { graph.add(object.id);local.emplace(object.id,object.transform); }
            for (const auto& link:current.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
            const auto world=resolveTransforms(graph,local); if (!world) throw E_INVALIDARG;
            const auto anchor=std::find_if(stable.objects.begin(),stable.objects.end(),[&](const auto& object){return object.id==primaryRoot;});
            double dx=0,dy=0;
            if (const auto found=mapping.find(anchor->id);found!=mapping.end() && world->contains(found->second)) {
                dx=world->at(found->second).x-anchor->transform.x;
                dy=world->at(found->second).y-anchor->transform.y;
            }
            const std::set<ObjectId> rootIds(stableRoots.begin(),stableRoots.end());
            TransformMap rootWorld;
            for (const auto& object:stable.objects) {
                const auto found=mapping.find(object.id); if (found==mapping.end()) continue;
                const auto target=std::find_if(result.objects.begin(),result.objects.end(),[&](const auto& item){return item.id==found->second;});
                if (target==result.objects.end()) continue;
                auto placement=layoutPlacementJson(object);
                if (mainRoots.contains(object.id)) {
                    placement["x"]=object.transform.x+dx;placement["y"]=object.transform.y+dy;
                }
                applyPlacementJson(*target,placement);
                if (rootIds.contains(object.id)) rootWorld.emplace(target->id,target->transform);
            }
            // Package roots can retain a current parent. Their anchored layout
            // is a world pose; convert it through that parent's final frame.
            TransformMap finalLocal,finalWorld;
            for (const auto& object:result.objects) finalLocal.emplace(object.id,object.transform);
            std::function<void(ObjectId)> resolve=[&](ObjectId objectId) {
                if (finalWorld.contains(objectId)) return;
                auto pose=finalLocal.at(objectId);
                if (const auto fixed=rootWorld.find(objectId);fixed!=rootWorld.end()) pose=fixed->second;
                else if (const auto parent=graph.parent(objectId)) { resolve(*parent);pose=composeTransform(finalWorld.at(*parent),pose); }
                finalWorld.emplace(objectId,std::move(pose));
            };
            for (const auto& object:result.objects) resolve(object.id);
            for (auto& object:result.objects) if (const auto fixed=rootWorld.find(object.id);fixed!=rootWorld.end())
                if (const auto parent=graph.parent(object.id)) object.transform=relativeTransform(fixed->second,finalWorld.at(*parent));
            *instance=owner.instanceFor(stable,mapping,id,revision,layoutId,sourcePath);
            for (const auto* key:{"id","userOverrides","controlOverrides","commonOptionOverrides","commonOptionExclusions","tombstones"})
                if (previous.contains(key)) (*instance)[key]=previous.at(key);
            retainAssetCopyAttachments(previous,*instance);
            (*instance)["nextStableId"]=std::max(instance->at("nextStableId").get<ObjectId>(),previous.value("nextStableId",ObjectId{1}));
                const AssetParticleScope nextParticleScope{instance->at("assetId").template get<std::string>(),instance->value("hash",std::string{})};
            const AssetParticleScope previousParticleScope{previous.at("assetId").template get<std::string>(),previous.value("hash",std::string{})};
            std::vector<AssetParticleDefinition> rebound;
            for (const auto& definition:result.particleDefinitions) if (particleDefinitionInScope(definition,previousParticleScope)) {
                auto value=definition;value.assetId=nextParticleScope.assetId;value.revisionHash=nextParticleScope.revisionHash;rebound.push_back(std::move(value));
            }
            ProbeState reboundState;reboundState.particleDefinitions=std::move(rebound);mergeAssetParticleState(result,reboundState);
            for (const auto& playlist:current.audio.playlists) if (audioPlaylistInScope(playlist,previousParticleScope)) {
                auto value=playlist;value.assetId=nextParticleScope.assetId;value.revisionHash=nextParticleScope.revisionHash;
                reboundState.audio.playlists.push_back(std::move(value));
            }
            mergeAssetAudioState(result,reboundState);
            setMetadata(result,info);pruneAssetParticleScopes(result);pruneAssetAudioScopes(result);
            return {S_OK,L"선택한 레이아웃의 배치를 적용했습니다. 현재 에셋 스크립트는 유지됩니다.",std::move(result)};
        }
        if (action=="asset.add") {
            for (auto& object:stable.objects) {
                object.transform.monitorId.clear();
            }
        }
        Json baselineObjects=Json::object();
        Json baselineLinks=Json::array();
        const auto incomingStable=[batch](ObjectId stableId) {
            if (batch) if (const auto found=batch->stableIds.find(stableId);found!=batch->stableIds.end())
                return found->second;
            return stableId;
        };
        if (instance && instance->contains("baseline")) {
            const auto& priorBaseline=instance->at("baseline");
            const auto comparableBaseline=comparableBaselineScene(priorBaseline);
            baselineLinks=priorBaseline.at("links");
            std::map<ObjectId,ObjectId> incomingIds;
            for (const auto& object:comparableBaseline.at("objects")) {
                const auto stableId=stateUnsigned(object.at("id"));
                incomingIds.emplace(stableId,incomingStable(stableId));
            }
            for (const auto& object:comparableBaseline.at("objects")) {
                const auto original=stateUnsigned(object.at("id"));
                const auto key=std::to_string(incomingStable(original));
                if (baselineObjects.contains(key)) conflict("asset-update-prefab-identity-conflict",original);
                if (!batch || batch->stableIds.empty()) { baselineObjects[key]=object;continue; }
                auto rebound=jsonObject(object); rebound.id=incomingStable(original);
                if (rebound.basic.clickAction) remapObjectAction(*rebound.basic.clickAction,incomingIds,true);
                if (rebound.custom.objectGroup) remapKnownGroupReferences(*rebound.custom.objectGroup,incomingIds);
                remapKnownSlotPresentationReference(rebound.custom.slotPresentation,incomingIds);
                if (rebound.custom.slot) remapSlotItemSizeReference(*rebound.custom.slot,incomingIds);
                if (rebound.custom.indicatorBar) remapKnownBarReferences(*rebound.custom.indicatorBar,incomingIds);
                remapKnownChildSizeReference(rebound.basic.childSize,incomingIds);
                remapKnownHoverTargets(rebound.basic.hoverSend,incomingIds);
                if (rebound.custom.item && rebound.custom.item->tooltip)
                    remapItemTooltipReferences(*rebound.custom.item->tooltip,incomingIds);
                baselineObjects[key]=objectJson(rebound);
            }
            if (batch) for (auto& link:baselineLinks) {
                link["parent"]=incomingStable(stateUnsigned(link.at("parent")));
                link["child"]=incomingStable(stateUnsigned(link.at("child")));
            }
        }
        auto anchor=std::find_if(stable.objects.begin(),stable.objects.end(),[&](const auto& object){return object.id==primaryRoot;});
        double x=command.value("x",anchor->transform.x),y=command.value("y",anchor->transform.y);
        std::map<ObjectId,ObjectId> mapping,reverse;
        std::map<ObjectId,const SavedObject*> currentObjects=objectIndex(current);
        std::optional<TransformMap> currentWorld;
        std::optional<Object> instancePlacement;
        std::vector<ObjectId> attachmentWorldTargets;
        std::set<ObjectId> oldIds,locallyDeleted;
        if (instance) {
            ObjectGraph graph; TransformMap local;
            for (const auto& object:current.objects) {
                graph.add(object.id); local.emplace(object.id,object.transform);
            }
            for (const auto& link:current.links) graph.connect(link.parent,link.child);
            currentWorld=resolveTransforms(graph,local);
            for (const auto& element:instance->at("elements").items()) {
                const auto stableId=incomingStable(stateUnsigned(element.key())),runtime=element.value().get<ObjectId>();
                if (!mapping.emplace(stableId,runtime).second) conflict("asset-update-prefab-identity-conflict",stableId);
                if (batch && batch->draftStableIds.contains(stableId)) continue;
                reverse.emplace(runtime,stableId); oldIds.insert(runtime);
                if (!currentObjects.contains(runtime)) locallyDeleted.insert(stableId);
            }
            auto oldAnchor=mapping.find(primaryRoot);
            if (batch && (oldAnchor==mapping.end() || !currentObjects.contains(oldAnchor->second))) {
                for (const auto stableId:stableRoots) {
                    const auto surviving=mapping.find(stableId);
                    if (surviving==mapping.end() || !currentObjects.contains(surviving->second)) continue;
                    oldAnchor=surviving;
                    anchor=std::ranges::find(stable.objects,stableId,&SavedObject::id);
                    break;
                }
            }
            if (oldAnchor!=mapping.end() && currentObjects.contains(oldAnchor->second)) {
                const auto* object=currentObjects.at(oldAnchor->second);
                instancePlacement=currentWorld?currentWorld->at(object->id):object->transform;
                if (!batch || !batch->preserveRootPlacements) {
                    auto authoredAnchor=*instancePlacement;
                    if (const auto* geometry=activeGalleryGeometry(*object);
                        geometry && baselineObjects.contains(std::to_string(anchor->id))) {
                        // Anchor the incoming layout to the authored position before reapplying the private offset.
                        authoredAnchor=object->transform;
                        authoredAnchor.x-=geometry->at("dx").get<double>();
                        authoredAnchor.y-=geometry->at("dy").get<double>();
                        if (const auto parent=graph.parent(object->id);parent && currentWorld)
                            authoredAnchor=composeTransform(currentWorld->at(*parent),authoredAnchor);
                    }
                    x=authoredAnchor.x; y=authoredAnchor.y;
                }
            }
        }
        auto draftActionReferences=std::map<ObjectId,ObjectId>{};
        if (batch && !batch->draftStableIds.empty()) {
            // Drafts remain outside the package replacement and attachment ownership sets.
            draftActionReferences=reverse;
            for (const auto stableId:batch->draftStableIds) draftActionReferences.emplace(mapping.at(stableId),stableId);
        }
        const auto& actionReferences=draftActionReferences.empty()?reverse:draftActionReferences;
        const double dx=x-anchor->transform.x,dy=y-anchor->transform.y;
        for (auto& object:stable.objects) if (mainRoots.contains(object.id)) { object.transform.x+=dx; object.transform.y+=dy; }
        auto sequence=nextId(current);
        for (const auto& [_,runtime]:mapping) { if (runtime==UINT64_MAX) throw E_INVALIDARG; sequence=std::max(sequence,runtime+1); }
        for (const auto& object:stable.objects) if (!mapping.contains(object.id)) mapping.emplace(object.id,reserveObjectId(sequence));
        result.nextObjectId=sequence;
        const auto baseline=stable;
        std::set<std::wstring> authoredDetailNames;
        for (const auto& object:baseline.objects)
            if (packageDetailIds.contains(object.id)) authoredDetailNames.insert(object.name);
        std::map<ObjectId,LaunchAction> authoredDetailLaunches;
        for (const auto& object:baseline.objects) {
            const auto& action=object.basic.clickAction;
            if (action && action->type==LaunchType::DetailScene && authoredDetailNames.contains(action->path))
                authoredDetailLaunches.emplace(object.id,*action);
        }
        const bool retainLocalBarReferences=preserve || (instance && action=="asset.applyLayout");
        std::set<ObjectId> localBarRuntimeRefs;
        std::set<ObjectId> localBarCellRoots;
        std::map<ObjectId,std::map<SlotGridCell,ObjectId>> adoptedGroupCells;
        std::map<ObjectId,ChildSizeComponent> localExternalChildSizes;
        if (instance && action=="asset.update" && !batch) {
            const auto readVisuals=[](const Json& saved) {
                ImageVisualMap values;
                const auto stored=saved.value("imageVisuals",Json::object());
                if (!stored.is_object()) throw E_INVALIDARG;
                for (const auto& entry:stored.items()) {
                    const auto& value=entry.value();
                    const ImageVisualTransform visual{
                        value.at("offsetX").template get<double>(),value.at("offsetY").template get<double>(),
                        value.at("scale").template get<double>()};
                    if (!visual.valid() || visual.isDefault()) throw E_INVALIDARG;
                    values.emplace(wide(entry.key()),visual);
                }
                return values;
            };
            const auto& prior=instance->at("baseline");
            const auto priorVisuals=readVisuals(prior);
            std::set<std::wstring> priorKeys;
            for (const auto& object:prior.at("objects")) {
                const auto& basic=object.at("components").at("basic");
                if (basic.contains("image")) priorKeys.insert(imageVisualIdentity(wide(basic.at("image").at("path").template get<std::string>())));
            }
            ImageVisualMap peerVisuals;
            for (const auto& peer:info.at("instances")) if (peer.at("id")!=instance->at("id"))
                for (const auto& [key,value]:readVisuals(peer.at("baseline"))) {
                    const auto [found,inserted]=peerVisuals.emplace(key,value);
                    if (!inserted && found->second!=value) throw E_INVALIDARG;
                }
            std::set<std::wstring> incomingKeys;
            for (const auto& object:baseline.objects) if (object.basic.image && !object.basic.image->path.empty())
                incomingKeys.insert(imageVisualIdentity(object.basic.image->path));
            for (const auto& key:incomingKeys) {
                const auto lookup=[&](const ImageVisualMap& values) {
                    const auto found=values.find(key);return found==values.end()?ImageVisualTransform{}:found->second;
                };
                auto value=lookup(baseline.imageVisuals);
                if (const auto peer=peerVisuals.find(key);peer!=peerVisuals.end()) {
                    if (!value.isDefault() && value!=peer->second)
                        throw std::wstring(L"같은 이미지 리소스에 서로 다른 이미지 조정값이 선언되어 에셋을 함께 배치할 수 없습니다.");
                    if (value.isDefault()) value=peer->second;
                }
                const auto local=lookup(current.imageVisuals);
                if (priorKeys.contains(key)) {
                    if (preserve) {
                        const auto before=lookup(priorVisuals);
                        if (local.offsetX!=before.offsetX) value.offsetX=local.offsetX;
                        if (local.offsetY!=before.offsetY) value.offsetY=local.offsetY;
                        if (local.scale!=before.scale) value.scale=local.scale;
                    }
                } else if (current.imageVisuals.contains(key) || peerVisuals.contains(key)) value=local;
                if (value.isDefault()) result.imageVisuals.erase(key);
                else result.imageVisuals[key]=value;
            }
        }
        if (instance) for (const auto& stableId:instance->value("tombstones",Json::array()))
            locallyDeleted.insert(incomingStable(stateUnsigned(stableId)));
        if (shelfOnly)
            for (const auto& object:stable.objects) locallyDeleted.insert(object.id);
        const auto activeGalleryChoice=[&](const SavedObject& object) -> const Json* {
            const auto* choice=gallery_scene::selection(info,object.id);
            if (!choice || !object.basic.image || object.basic.image->path.empty() ||
                choice->at("assetId")!=id || choice->value("missing",false) ||
                choice->at("applied")!=gallery_scene::imagePath(object)) return nullptr;
            return choice;
        };
        std::set<ObjectId> galleryImageTargets,restoredGalleryGeometry;
        if (instance && !batch) {
            const auto replacementObjects=objectIndex(stable);
            for (const auto& [stableId,runtime]:mapping) {
                if (!currentObjects.contains(runtime)) continue;
                const auto key=std::to_string(stableId); const auto found=replacementObjects.find(stableId);
                auto local=*currentObjects.at(runtime); local.id=stableId;
                if (local.basic.clickAction) remapObjectAction(*local.basic.clickAction,reverse,true);
                if (auto* group=(local.custom.objectGroup?&*local.custom.objectGroup:nullptr)) remapKnownGroupReferences(*group,reverse);
                remapKnownSlotPresentationReference(local.custom.slotPresentation,reverse);
                if (local.custom.slot) remapSlotItemSizeReference(*local.custom.slot,reverse);
                if (local.custom.indicatorBar) remapKnownBarReferences(*local.custom.indicatorBar,reverse);
                remapKnownChildSizeReference(local.basic.childSize,reverse);
                remapKnownHoverTargets(local.basic.hoverSend,reverse);
                if (local.custom.item && local.custom.item->tooltip)
                    remapItemTooltipReferences(*local.custom.item->tooltip,reverse);
                if (found==replacementObjects.end() && baselineObjects.contains(key) &&
                    (activeGalleryChoice(*currentObjects.at(runtime)) || objectJson(local)!=baselineObjects.at(key)))
                    conflict("upstream-deleted-user-modified-object",stableId,baselineObjects.at(key),objectJson(local),nullptr);
                if (found==replacementObjects.end() && baselineObjects.contains(key)) {
                    std::optional<ObjectId> beforeParent,currentParent;
                    for (const auto& link:baselineLinks) if (link.at("child")==stableId) { beforeParent=link.at("parent").get<ObjectId>(); break; }
                    for (const auto& link:current.links) if (link.child==runtime) { currentParent=reverse.contains(link.parent)?reverse.at(link.parent):UINT64_MAX-1; break; }
                    if (beforeParent!=currentParent) conflict("upstream-deleted-user-reparented-object",stableId,{{"parent",beforeParent?Json(*beforeParent):Json(nullptr)}},{{"parent",currentParent?Json(*currentParent):Json(nullptr)}},nullptr);
                }
            }
        }
        if (instance) for (auto& object:stable.objects) {
            const auto old=mapping.find(object.id);
            if (old==mapping.end() || !currentObjects.contains(old->second)) {
                // New roots share the same monitor frame as the anchor whose
                // coordinates supplied this instance's placement translation.
                if (instancePlacement && mainRoots.contains(object.id))
                    object.transform.monitorId=instancePlacement->monitorId;
                continue;
            }
            const auto& previous=*currentObjects.at(old->second);
            const auto* galleryChoice=activeGalleryChoice(previous);
            const auto prior=baselineObjects.find(std::to_string(object.id));
            const auto adoptGroup=preserve && previous.custom.objectGroup && !previous.custom.objectGroup->hasAuthoredCells() &&
                object.custom.objectGroup && object.custom.objectGroup->publicPrefab?
                object.custom.objectGroup:std::optional<ObjectGroupComponent>{};
            auto currentObject=previous; currentObject.id=object.id;
            if (currentObject.custom.indicatorBar) for (const auto& cell:currentObject.custom.indicatorBar->cells)
                if (!reverse.contains(cell.cellId)) localBarCellRoots.insert(cell.cellId);
            if (retainLocalBarReferences && currentObject.custom.indicatorBar) {
                const auto local=[&](ObjectId referenceId) { if (referenceId && !reverse.contains(referenceId)) localBarRuntimeRefs.insert(referenceId); };
                for (const auto& cell:currentObject.custom.indicatorBar->cells) {
                    local(cell.cellId);local(cell.emptyImageId);local(cell.filledImageId);
                }
                if (const auto* group=(currentObject.custom.objectGroup?&*currentObject.custom.objectGroup:nullptr)) {
                    local(group->templateId);
                    for (const auto& [_,referenceId]:group->cells) local(referenceId);
                }
            }
            if (retainLocalBarReferences && currentObject.basic.childSize &&
                !reverse.contains(currentObject.basic.childSize->childId))
                localExternalChildSizes.emplace(old->second,*currentObject.basic.childSize);
            if (currentObject.basic.clickAction) remapObjectAction(*currentObject.basic.clickAction,actionReferences,true);
            if (auto* group=(currentObject.custom.objectGroup?&*currentObject.custom.objectGroup:nullptr)) remapKnownGroupReferences(*group,reverse);
            remapKnownSlotPresentationReference(currentObject.custom.slotPresentation,reverse);
            if (currentObject.custom.slot) remapSlotItemSizeReference(*currentObject.custom.slot,reverse);
            if (currentObject.custom.indicatorBar) remapKnownBarReferences(*currentObject.custom.indicatorBar,reverse);
            remapKnownChildSizeReference(currentObject.basic.childSize,reverse);
            remapKnownHoverTargets(currentObject.basic.hoverSend,reverse);
            if (currentObject.custom.item && currentObject.custom.item->tooltip)
                remapItemTooltipReferences(*currentObject.custom.item->tooltip,reverse);
            if (action=="asset.applyLayout") {
                const auto placement=placementJson(object);object=currentObject;applyPlacementJson(object,placement);
            } else if (preserve && prior!=baselineObjects.end()) {
                auto* geometry=activeGalleryGeometry(previous);
                // Merge the authored geometry first, then restore the personal size and its local offset.
                if (galleryChoice) gallery_scene::restoreImageUnderlay(currentObject,*galleryChoice);
                if (geometry) gallery_scene::restoreGeometry(currentObject,*geometry,gallery_scene::GeometryLayer::Base);
                if (currentObject.custom.slot && currentObject.custom.slot->itemSizeLink && currentObject.custom.slot->itemSizeLink->sizeEnabled) {
                    auto& link=*currentObject.custom.slot->itemSizeLink;
                    const auto item=currentObjects.find(previous.custom.slot->itemSizeLink->itemId);
                    if (item!=currentObjects.end()) {
                        const auto* itemGeometry=activeGalleryGeometry(*item->second);
                        if (geometry || itemGeometry) {
                            auto authoredItem=*item->second;
                            if (itemGeometry) gallery_scene::restoreGeometry(authoredItem,*itemGeometry,gallery_scene::GeometryLayer::Base);
                            if (!updateSlotItemSizeRatios(link,currentObject.transform,authoredItem.transform)) throw E_INVALIDARG;
                        }
                    }
                }
                if (batch) {
                    const auto fields=batch->storedFields.find(object.id);
                    object=mergeAssetUpdateObject(*prior,currentObject,object,
                        updateObjectTarget(instance->at("id").get<std::string>(),previous),batch->plan,
                        fields==batch->storedFields.end()?nullptr:&fields->second);
                } else object=mergeObjectOverrides(*prior,currentObject,object);
                if (geometry) {
                    (*geometry)["base"]=gallery_scene::shape(object);
                    gallery_scene::restoreGeometry(object,*geometry,gallery_scene::GeometryLayer::Applied);
                    restoredGalleryGeometry.insert(previous.id);
                }
            }
            if (adoptGroup) {
                const auto& oldGroup=*previous.custom.objectGroup;
                auto nextGroup=oldGroup;
                nextGroup.templateId=adoptGroup->templateId;
                nextGroup.hoverLayout=oldGroup.hoverLayout?oldGroup.hoverLayout:adoptGroup->hoverLayout;
                nextGroup.publicPrefab=adoptGroup->publicPrefab;
                nextGroup.publicPrefab->hoverEnabled=oldGroup.hoverLayout.has_value();
                auto& defaults=nextGroup.publicPrefab->appliedDefaults;
                if (defaults.empty()) throw E_INVALIDARG;
                const auto defaultCell=defaults.begin()->second;
                defaults.clear();
                for (const auto& [cell,_]:oldGroup.cells) defaults.emplace(cell,defaultCell);
                // The legacy map contains live IDs, including personal cells.
                // Restore it after remapping the new package-owned template.
                adoptedGroupCells.emplace(old->second,std::move(nextGroup.cells));
                object.custom.objectGroup=std::move(nextGroup);
            }
            // An explicit selection still owns the path when it equals the old default.
            if (galleryChoice) {
                if (action!="asset.applyLayout")
                    gallery_scene::setImageUnderlay(info.at(gallery_scene::metadataKey).at("images").at(std::to_string(previous.id)),object);
                galleryImageTargets.insert(previous.id);
                gallery_scene::restoreImageOverlay(object,*previous.basic.image,*galleryChoice);
            }
            // Monitor routing belongs to the placed instance,
            // including when its content/layout is deliberately replaced.
            // A child promoted to a root inherits its former root's effective
            // placement, since its local placement fields were ignored before.
            const auto& placement=currentWorld?currentWorld->at(old->second):currentObject.transform;
            object.transform.monitorId=placement.monitorId;
        }
        if (instance && !locallyDeleted.empty()) {
            stable.objects.erase(std::remove_if(stable.objects.begin(),stable.objects.end(),[&](const auto& object){return locallyDeleted.contains(object.id);}),stable.objects.end());
            stable.links.erase(std::remove_if(stable.links.begin(),stable.links.end(),[&](const auto& link){return locallyDeleted.contains(link.parent)||locallyDeleted.contains(link.child);}),stable.links.end());
        }
        auto sceneMapping=mapping;
        if (retainLocalBarReferences && !localBarRuntimeRefs.empty()) {
            std::set<ObjectId> retained;
            for (const auto& object:stable.objects) if (object.custom.indicatorBar) {
                for (const auto& cell:object.custom.indicatorBar->cells) {
                    retained.insert(cell.cellId);if (cell.emptyImageId) retained.insert(cell.emptyImageId);retained.insert(cell.filledImageId);
                }
                if (const auto* group=(object.custom.objectGroup?&*object.custom.objectGroup:nullptr)) {
                    retained.insert(group->templateId);
                    for (const auto& [_,referenceId]:group->cells) retained.insert(referenceId);
                }
            }
            for (const auto referenceId:localBarRuntimeRefs) if (retained.contains(referenceId)) {
                if (sceneMapping.contains(referenceId) || !currentObjects.contains(referenceId) || oldIds.contains(referenceId))
                    conflict("indicator-bar-local-id-conflict",referenceId);
                sceneMapping.emplace(referenceId,referenceId);
            }
        }
        // An authored opener is part of the source declaration being reapplied.
        // Restore it before the source's names are resolved against other scenes.
        for (auto& object:stable.objects)
            if (const auto authored=authoredDetailLaunches.find(object.id);authored!=authoredDetailLaunches.end())
                object.basic.clickAction=authored->second;
        remapScene(stable,sceneMapping);
        for (auto& object:stable.objects)
            if (const auto cells=adoptedGroupCells.find(object.id);cells!=adoptedGroupCells.end())
                object.custom.objectGroup->cells=std::move(cells->second);
        const auto resetBarRemovedIds=instance && action=="asset.update" && !preserve?
            descendants(current,localBarCellRoots):std::set<ObjectId>{};
        const auto replacing=static_cast<std::size_t>(std::count_if(result.objects.begin(),result.objects.end(),[&](const auto& object){return oldIds.contains(object.id);}));
        if (result.objects.size()-replacing+stable.objects.size()>stateLimits::objects) throw std::wstring(L"에셋을 추가하면 객체 한도 4096개를 초과합니다.");
        if (instance) {
            // Preserve attachments to objects outside the replaced instance.
            // Internal parent overrides survive only in preserve mode.
            std::set<ObjectId> surviving; for (const auto& object:stable.objects) surviving.insert(object.id);
            std::vector<ObjectLink> external;
            for (const auto& link:current.links) if (oldIds.contains(link.parent)!=oldIds.contains(link.child) &&
                !resetBarRemovedIds.contains(link.parent) && !resetBarRemovedIds.contains(link.child)) {
                if (link.parent==previousDetails.root) continue;
                if ((!oldIds.contains(link.parent)||surviving.contains(link.parent)) && (!oldIds.contains(link.child)||surviving.contains(link.child))) {
                    external.push_back(link);
                    if (!preserve && !oldIds.contains(link.parent) && currentWorld) {
                        const auto target=std::find_if(stable.objects.begin(),stable.objects.end(),[&](const auto& object){return object.id==link.child;});
                        if (target!=stable.objects.end()) {
                            target->transform=relativeTransform(target->transform,currentWorld->at(link.parent));
                        }
                    }
                } else if (oldIds.contains(link.parent) && !oldIds.contains(link.child) && currentWorld && !localBarCellRoots.contains(link.child)) {
                    const auto child=std::find_if(result.objects.begin(),result.objects.end(),[&](const auto& object){return object.id==link.child;});
                    if (child!=result.objects.end()) {
                        retainItemActive(*child,currentWorld->at(child->id));
                    }
                }
            }
            if (preserve) {
                std::map<ObjectId,ObjectId> oldParents,newParents;
                for (const auto& link:baselineLinks) oldParents.emplace(link.at("child").get<ObjectId>(),link.at("parent").get<ObjectId>());
                // UINT64_MAX denotes no parent; MAX-1 denotes an external
                // parent. They are separate intents even though only internal
                // parents can be represented in a package baseline.
                for (const auto& link:current.links) if (link.parent!=previousDetails.root && reverse.contains(link.child))
                    newParents[reverse.at(link.child)]=reverse.contains(link.parent)?reverse.at(link.parent):UINT64_MAX-1;
                for (const auto& [stableId,runtime]:mapping) {
                    const auto oldParent=oldParents.contains(stableId)?oldParents.at(stableId):UINT64_MAX;
                    const auto currentParent=newParents.contains(stableId)?newParents.at(stableId):UINT64_MAX;
                    if (oldParent==currentParent) continue;
                    if (currentParent<UINT64_MAX-1 && mapping.contains(currentParent) && !surviving.contains(mapping.at(currentParent))) {
                        if (!batch) conflict("upstream-deleted-user-parent",stableId,{{"parent",oldParent}},{{"parent",currentParent}},nullptr);
                        if (surviving.contains(runtime)) updateDefaulted(batch->plan,
                            updateObjectTarget(instance->at("id").get<std::string>(),*currentObjects.at(runtime)),
                            "parent","incompatible-value");
                        continue;
                    }
                    stable.links.erase(std::remove_if(stable.links.begin(),stable.links.end(),[&](const auto& link){return link.child==runtime;}),stable.links.end());
                    if (currentParent<UINT64_MAX-1 && mapping.contains(currentParent) && surviving.contains(runtime) && surviving.contains(mapping.at(currentParent))) stable.links.push_back({mapping.at(currentParent),runtime});
                }
            }
            result.objects.erase(std::remove_if(result.objects.begin(),result.objects.end(),[&](const auto& object){return oldIds.contains(object.id)||resetBarRemovedIds.contains(object.id);}),result.objects.end());
            result.links.erase(std::remove_if(result.links.begin(),result.links.end(),[&](const auto& link){return oldIds.contains(link.parent)||oldIds.contains(link.child)||
                resetBarRemovedIds.contains(link.parent)||resetBarRemovedIds.contains(link.child);}),result.links.end());
            result.links.insert(result.links.end(),external.begin(),external.end());
        }
        mergeAssetParticleState(result,stable);mergeAssetAudioState(result,stable);
        result.objects.insert(result.objects.end(),stable.objects.begin(),stable.objects.end()); result.links.insert(result.links.end(),stable.links.begin(),stable.links.end());
        gallery_scene::restoreLinkedItemGeometry(result,restoredGalleryGeometry);
        if (!localExternalChildSizes.empty()) {
            std::set<std::pair<ObjectId,ObjectId>> directLinks;
            for (const auto& link:result.links) directLinks.emplace(link.parent,link.child);
            for (auto& object:result.objects) if (const auto found=localExternalChildSizes.find(object.id);
                found!=localExternalChildSizes.end() && directLinks.contains({object.id,found->second.childId}))
                object.basic.childSize=found->second;
        }
        if (!batch) detachMissingChildSizeBindings(result);
        if (instance && currentWorld && !batch) {
            auto& attachments=attachmentWorldTargets;
            std::map<ObjectId,ObjectId> parents;
            for (const auto& link:result.links) {
                parents.emplace(link.child,link.parent);
                if (oldIds.contains(link.parent) && !oldIds.contains(link.child) && !localBarCellRoots.contains(link.child) &&
                    currentWorld->contains(link.child)) attachments.push_back(link.child);
            }
            const auto depth=[&](ObjectId nodeId) {
                std::set<ObjectId> visited; std::size_t resultDepth{};
                while (parents.contains(nodeId)) { if (!visited.insert(nodeId).second) throw E_INVALIDARG; nodeId=parents.at(nodeId); ++resultDepth; }
                return resultDepth;
            };
            std::sort(attachments.begin(),attachments.end(),[&](ObjectId a,ObjectId b){return depth(a)<depth(b);});
            for (const auto attachmentId:attachments) {
                ObjectGraph candidateGraph; TransformMap local;
                for (const auto& object:result.objects) { candidateGraph.add(object.id); local.emplace(object.id,object.transform); }
                for (const auto& link:result.links) if (!candidateGraph.connect(link.parent,link.child)) conflict("attachment-parent-conflict",attachmentId);
                const auto world=resolveTransforms(candidateGraph,local); if (!world) conflict("attachment-transform-conflict",attachmentId);
                const auto object=std::find_if(result.objects.begin(),result.objects.end(),[&](const auto& value){return value.id==attachmentId;});
                if (object==result.objects.end()) continue;
                const auto parent=std::find_if(result.objects.begin(),result.objects.end(),[&](const auto& value){return value.id==parents.at(attachmentId);});
                if (object->custom.slot && parent!=result.objects.end() && parent->custom.objectGroup) {
                    const auto& before=currentWorld->at(attachmentId); const auto& after=world->at(attachmentId);
                    const auto almostEqual=[](double a,double b){return std::abs(a-b)<=1e-9*std::max({1.0,std::abs(a),std::abs(b)});};
                    if (!almostEqual(before.x,after.x)||!almostEqual(before.y,after.y)||!almostEqual(before.scale,after.scale))
                        conflict("attachment-layout-conflict",attachmentId,{{"x",before.x},{"y",before.y},{"scale",before.scale}},{{"x",after.x},{"y",after.y},{"scale",after.scale}});
                    continue;
                }
                retainItemActive(*object,relativeTransform(currentWorld->at(attachmentId),world->at(parents.at(attachmentId))));
            }
        }
        // Detect cell loss before the normalizer can remove a subtree. The
        // user resolves these conflicts in the current scene and retries.
        const auto candidateIndex=objectIndex(result);
        for (const auto& group:result.objects) if (!batch && group.custom.objectGroup) {
            const auto* config=&*group.custom.objectGroup;
            std::set<ObjectId> members;
            for (const auto& [cell,member]:config->cells) if (cell.x>=config->countX || cell.y>=config->countY ||
                !candidateIndex.contains(member) || !members.insert(member).second)
                conflict("object-cell-conflict",member,{}, {},objectJson(group));
        }
        result.selectedId=mapping.at(primaryRoot);
        const auto present=[&](ObjectId objectId) {
            return std::any_of(result.objects.begin(),result.objects.end(),[&](const auto& object){return object.id==objectId;});
        };
        if (!present(result.selectedId)) {
            result.selectedId=UINT64_MAX;
            for (const auto& object:stable.objects) if (present(object.id)) {
                result.selectedId=object.id;break;
            }
            if (result.selectedId==UINT64_MAX) result.selectedId=result.objects.empty()?UINT64_MAX:result.objects.front().id;
        }
        std::set<ObjectId> packageIds;
        for (const auto& object:baseline.objects) packageIds.insert(object.id);
        auto packageMapping=mapping;
        std::erase_if(packageMapping,[&](const auto& entry) {
            return !packageIds.contains(entry.first) || !candidateIndex.contains(entry.second);
        });
        if (shelfOnly) packageMapping.clear();
        Json updated=owner.instanceFor(baseline,packageMapping,id,revision,layoutId,sourcePath);
        std::vector<ObjectId> retiredDetails,incomingDetails,incomingObjects;
        detail_scene::NameMapping launchNames;
        for (const auto content:previousDetails.contents) if (oldIds.contains(content)) retiredDetails.push_back(content);
        for (const auto stableId:packageDetails) if (present(mapping.at(stableId))) {
            const auto runtime=mapping.at(stableId);
            const auto authored=std::ranges::find(baseline.objects,stableId,&SavedObject::id);
            auto content=std::ranges::find(result.objects,runtime,&SavedObject::id);
            if (authored==baseline.objects.end() || content==result.objects.end()) throw E_INVALIDARG;
            content->name=authored->name;
            content->transform.active=true;
            incomingDetails.push_back(runtime);
        }
        if (!retiredDetails.empty() || !incomingDetails.empty()) {
            for (const auto& object:stable.objects) incomingObjects.push_back(object.id);
            auto registry=previousDetails;
            std::erase_if(registry.contents,[&](ObjectId content) {
                return oldIds.contains(content) && std::ranges::find(incomingDetails,content)==incomingDetails.end();
            });
            if (registry.root && registry.contents.empty()) {
                detail_scene::model_detail::removeObjects(result,{registry.root,registry.backdrop});
                registry={};
            }
            if (registry.root) {
                for (const auto content:incomingDetails)
                    if (registry.isContent(content)) result.links.push_back({registry.root,content});
            }
            detail_scene::model_detail::writeRegistry(result,registry);
            launchNames=detail_scene::attachIncoming(result,incomingDetails,incomingObjects);
            const auto attached=metadata(result);
            if (const auto field=attached.find(detail_scene::metadataKey);field!=attached.end())
                info[detail_scene::metadataKey]=*field;
            else info.erase(detail_scene::metadataKey);
        }
        std::string updatedIdentity;
        if (instance && batch && batch->preserveRootPlacements) {
            updated["tombstones"]=instance->value("tombstones",Json::array());
            for (const auto& deleted:updated.at("tombstones")) locallyDeleted.erase(stateUnsigned(deleted));
        } else updated["tombstones"]=Json::array();
        if (batch) for (const auto stableId:batch->draftStableIds)
            updated.at("elements")[std::to_string(stableId)]=mapping.at(stableId);
        for (const auto deleted:locallyDeleted) if (batch || packageIds.contains(deleted)) updated["tombstones"].push_back(deleted);
        if (instance) updated["nextStableId"]=std::max(updated.at("nextStableId").get<ObjectId>(),instance->value("nextStableId",ObjectId{1}));
        Json userEditDiagnostics=Json::array();
        if (instance) {
            const auto rebound=owner.remapInstanceControlReferences(*instance,baseline,manifest);
            updated["id"]=instance->at("id");
            retainAssetCopyAttachments(*instance,updated);
            std::set<ObjectId> copies;
            for (const auto& value:updated.value("attachmentIds",Json::array())) copies.insert(stateUnsigned(value));
            auto edits=edit_mode::readSceneEditsFromJson(info);
            const auto& identity=instance->at("id").template get_ref<const std::string&>();
            std::optional<std::pair<ProbeState,Json>> previousPackage;
            bool reboundOrigins=false;
            for (auto& [runtime,origin]:edits.objects) {
                if (origin.instanceId!=identity || origin.source.assetId!=id || !present(runtime)) continue;
                if (!oldIds.contains(runtime)) copies.insert(runtime);
                if (batch || publicDefinitionRecord(manifest,origin.source)) continue;
                const auto* replacement=updatePrefabRecord(manifest,origin.source,revision);
                if (!replacement) conflict("asset-copy-definition-missing",runtime);
                if (!previousPackage) previousPackage=owner.readExactInstancePackage(*instance);
                const auto* original=publicDefinitionRecord(previousPackage->second,origin.source);
                if (!original || !compatibleAssetCopyDefinitions(*original,*replacement))
                    conflict("asset-copy-definition-incompatible",runtime);
                origin.source.revision=revision;
                origin.source.prefabId=replacement->at("prefabId").template get<std::string>();
                reboundOrigins=true;
            }
            if (reboundOrigins) edit_mode::writeSceneEditsToJson(info,edits);
            if (!copies.empty() && playbackScope(*instance)!=playbackScope(updated)) {
                ProbeState copied;
                for (const auto& object:result.objects) if (copies.contains(object.id) &&
                    (object.basic.audioPlayback || object.basic.particlePlayback)) copied.objects.push_back(object);
                selectAssetParticleState(copied,current,copies);
                selectAssetAudioState(copied,current,copies,SelectedAudioScopes::Preserve);
                rebaseAssetCopyPlayback(copied,result,*instance,updated);
                mergeAssetParticleState(result,copied);
                mergeAssetAudioState(result,copied);
                const auto playback=objectIndex(copied);
                for (auto& object:result.objects) if (const auto at=playback.find(object.id);at!=playback.end()) {
                    object.basic.particlePlayback=at->second->basic.particlePlayback;
                    object.basic.audioPlayback=at->second->basic.audioPlayback;
                }
            }
            updated["userOverrides"]=rebound.value("userOverrides",Json::object());
            updated["controlOverrides"]=rebound.value("controlOverrides",Json::object());
            if (!authoredDetailLaunches.empty() || !packageDetailIds.empty())
                for (const auto& control:expandedAssetUserControls(baseline,manifest)) {
                    const auto& field=control.at("field");
                    if (field!="click.target" && field!="active") continue;
                    const auto objectId=stateUnsigned(control.at("target").at("objectId"));
                    if (field=="click.target"?!authoredDetailLaunches.contains(objectId):!packageDetailIds.contains(objectId)) continue;
                    const auto& key=control.at("id").get_ref<const std::string&>();
                    updated.at("userOverrides").erase(key);
                    auto& overrides=updated.at("controlOverrides");
                    if (const auto found=overrides.find(key);found!=overrides.end()) {
                        found->erase("defaultValue");
                        if (found->empty()) overrides.erase(found);
                    }
                }
            detail_scene::rewriteIncomingLaunchOverrides(updated,launchNames);
            if (preserve) for (const auto* field:{"commonOptionOverrides","commonOptionExclusions"})
                updated[field]=instance->value(field,Json::object());
            *instance=std::move(updated);
            updatedIdentity=instance->at("id").get<std::string>();
            asset_common::applyInstance(result,*instance);
            if (batch) batch->settings.push_back({instance->at("id").get<std::string>(),baseline,std::move(galleryImageTargets)});
            else userEditApplyStored(result,*instance,baseline,manifest,galleryImageTargets,&userEditDiagnostics);
        } else info["instances"].push_back(std::move(updated));
        setMetadata(result,info);
        if (action=="asset.add")
            seedPlacedAssetEditOrigins(result,manifest,packageMapping,
                info.at("instances").back().at("id").get_ref<const std::string&>(),id,revision);
        preserveAppState(result,current);
        if (!retiredDetails.empty())
            detail_scene::clearRetiredLaunches(result,current,retiredDetails,incomingObjects,std::span(&updatedIdentity,1));
        if (batch) return {S_OK,L"에셋 인스턴스 후보를 준비했습니다.",std::move(result)};
        pruneAssetParticleScopes(result);pruneAssetAudioScopes(result);
        const auto prepared=prepareSceneCandidate(result); if (FAILED(prepared)) conflict("invalid-composition",UINT64_MAX,{}, {},{{"code",prepared}});
        if (!attachmentWorldTargets.empty() && currentWorld) {
            ObjectGraph graph; TransformMap local;
            for (const auto& object:result.objects) { graph.add(object.id); local.emplace(object.id,object.transform); }
            for (const auto& link:result.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
            const auto world=resolveTransforms(graph,local); if (!world) throw E_INVALIDARG;
            const auto almostEqual=[](double a,double b){return std::abs(a-b)<=1e-9*std::max({1.0,std::abs(a),std::abs(b)});};
            for (const auto attachmentId:attachmentWorldTargets) {
                const auto& before=currentWorld->at(attachmentId); const auto& after=world->at(attachmentId);
                if (!almostEqual(before.x,after.x)||!almostEqual(before.y,after.y)||!almostEqual(before.scale,after.scale))
                    conflict("attachment-layout-conflict",attachmentId,{{"x",before.x},{"y",before.y},{"scale",before.scale}},{{"x",after.x},{"y",after.y},{"scale",after.scale}});
            }
        }
        return {S_OK,action=="asset.add"?L"에셋을 새 인스턴스로 추가했습니다.":action=="asset.applyLayout"?L"선택한 레이아웃을 적용했습니다.":L"에셋 인스턴스를 선택한 버전으로 업데이트했습니다.",std::move(result),Json::array(),std::move(userEditDiagnostics)};
    }
    throw std::wstring(L"지원하지 않는 에셋 작업입니다.");
}
