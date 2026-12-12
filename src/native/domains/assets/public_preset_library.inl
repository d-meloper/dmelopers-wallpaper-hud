// Included by asset_library.cpp after the preset plan reader.
namespace {
Json presetSourceJson(const edit_mode::PrefabSource& source) {
    return {{"assetId",source.assetId},{"sourceRevision","r1.dev."+std::to_string(source.revision)},
        {"prefabId",source.prefabId}};
}
Json writePresetObjectGroup(const ObjectGroupComponent& group,bool dragEnabled,const std::map<ObjectId,std::string>& placements,
    const std::map<ObjectId,ObjectId>& parents) {
    if (!group.publicPrefab || !group.hoverLayout || !group.valid()) throw E_INVALIDARG;
    const auto& settings=*group.publicPrefab;
    Json cells=Json::array();
    for (const auto& [cell,id]:group.cells) {
        const auto& baseline=settings.appliedDefaults.at(cell);
        Json item=nullptr;
        if (const auto parent=parents.find(baseline.itemId);
            parent!=parents.end() && parent->second==id && placements.contains(baseline.itemId))
            item=placements.at(baseline.itemId);
        cells.push_back({{"x",cell.x},{"y",cell.y},{"placementId",placements.at(id)},
            {"defaults",publicObjectGroupBaselineJson(baseline)},{"defaultItemPlacementId",std::move(item)}});
    }
    return {{"prefabId",settings.prefabId},{"templatePlacementId",placements.at(group.templateId)},{"dragEnabled",dragEnabled},
        {"countX",group.countX},{"countY",group.countY},{"spaceX",group.spaceX},{"spaceY",group.spaceY},
        {"cellWidth",group.cellWidth},{"cellHeight",group.cellHeight},{"cells",std::move(cells)},
        {"hoverLayout",{{"enabled",settings.hoverEnabled},{"radius",group.hoverLayout->radius},
            {"extraSpacing",group.hoverLayout->extraSpacing}}}};
}
edit_mode::PublicFields presetPublicFields(const Json& values,const AssetPublicDefinition& definition) {
    edit_mode::PublicFields result;
    result.scalars=parsePresetPublicScalars(values.at("scalars"));
    for (const auto& field:result.scalars) if (!presetAllowsField(definition,field.field)) throw E_ACCESSDENIED;
    if (values.contains("image")) {
        if (!presetAllowsField(definition,"image.path")) throw E_ACCESSDENIED;
        if (!values.at("image").is_null()) throw E_INVALIDARG;
        result.clearImage=true;
    }
    if (values.contains("launch") && restorePresetPublicLaunch(result,values.at("launch"))) {
        if (!presetAllowsField(definition,"click.target") &&
            !(result.launch && presetAllowsField(definition,"click.path") &&
                std::holds_alternative<edit_mode::FileTarget>(*result.launch)))
            throw E_ACCESSDENIED;
    }
    if (values.contains("confirmLaunch") && (result.launch || result.specialLaunch)) {
        if (!presetAllowsField(definition,"click.confirm")) throw E_ACCESSDENIED;
        result.confirmLaunch=values.at("confirmLaunch").get<bool>();
    }
    return result;
}
struct PresetImageOverrides {
    struct Value {
        double number{};
        bool placement{};
    };
    std::map<std::pair<std::wstring,std::string>,std::map<std::string,Value>> values;

    static void reject(const std::wstring& key,const std::string& field,
        const std::string& first,const std::string& second) {
        conflict("shared-image-override-conflict",UINT64_MAX,{},{{"imageKey",narrow(key)},
            {"field",field},{"instanceIds",Json::array({first,second})}});
    }
    void record(const std::wstring& key,const std::string& field,const std::string& instanceId,
        double number,bool placement) {
        const auto [entry,inserted]=values[{key,field}].try_emplace(instanceId,Value{number,placement});
        if (inserted) return;
        if (placement && !entry->second.placement) entry->second={number,true};
        else if (entry->second.number!=number) reject(key,field,instanceId,instanceId);
    }
    void reconcile(ProbeState& scene,const Json& instances) const {
        struct Member {
            std::string_view asset;
            std::size_t order{};
        };
        std::map<std::string_view,Member> memberOrder;
        for (std::size_t i=0;i<instances.size();++i) {
            const auto& row=instances[i];
            memberOrder.emplace(row.at("id").get_ref<const std::string&>(),
                Member{row.at("assetId").get_ref<const std::string&>(),i});
        }
        for (const auto& [key,members]:values) {
            std::map<std::string_view,decltype(members.begin())> winners;
            for (auto candidate=members.begin();candidate!=members.end();++candidate) {
                const auto& rank=memberOrder.at(candidate->first);
                const auto [row,inserted]=winners.emplace(rank.asset,candidate);
                if (!inserted && rank.order<memberOrder.at(row->second->first).order) row->second=candidate;
            }
            const auto& [first,value]=*winners.begin()->second;
            for (const auto& [_,winner]:winners)
                if (winner->second.number!=value.number) reject(key.first,key.second,first,winner->first);
            auto visual=imageVisualFor(scene.imageVisuals,key.first);
            if (key.second=="image.offsetX") visual.offsetX=value.number;
            else if (key.second=="image.offsetY") visual.offsetY=value.number;
            else if (key.second=="image.scale") visual.scale=value.number;
            if (!visual.valid()) throw E_INVALIDARG;
            if (visual.isDefault()) scene.imageVisuals.erase(key.first);
            else scene.imageVisuals[key.first]=visual;
        }
    }
};
struct PresetLegacyMoreDefault {
    std::string instanceId;
    Json control;
};
void applyPresetControlDefaults(ProbeState& scene,const Json& instance,const ProbeState& stable,
    const Json& manifest,const edit_mode::InstancePolicy& policy,Json* diagnostics,PresetImageOverrides& imageOverrides,
    bool deferLegacyMore,std::vector<PresetLegacyMoreDefault>& legacyMoreDefaults) {
    if (!instance.contains("controlOverrides") || instance.at("controlOverrides").empty()) return;
    const auto controls=expandedAssetUserControls(stable,manifest,diagnostics);
    const auto& instanceId=instance.at("id").get_ref<const std::string&>();
    const auto& overrides=instance.at("controlOverrides");
    for (const auto& [id,declared]:overrides.items()) {
        if (!declared.contains("defaultValue")) continue;
        profileCancellationPoint();
        const auto control=std::find_if(controls.begin(),controls.end(),
            [&](const Json& candidate){return candidate.at("id")==id;});
        try {
            if (control==controls.end()) throw E_INVALIDARG;
            const auto normalized=userEditCanonicalOverride(declared,*control);
            const auto& value=normalized.at("defaultValue");
            if (deferLegacyMore && control->at("field")=="click.target" && detail_scene::isLegacyMoreLaunch(value)) {
                // Resolve this stored value after its detail roots and names
                // have been installed in the same preset candidate.
                legacyMoreDefaults.push_back({instanceId,*control});
                continue;
            }
            auto candidate=scene;
            userEditApply(candidate,instance,*control,value,&policy);
            edit_mode::scene_detail::prepareWithMembers(candidate);
            const auto& field=control->at("field").get_ref<const std::string&>();
            if (edit_mode::detail::sharedImageField(field)) {
                const auto* object=userEditObject(candidate,instance,*control);
                imageOverrides.record(imageVisualIdentity(object->basic.image->path),field,instanceId,value.get<double>(),false);
            }
            scene=std::move(candidate);
        } catch (const CompositionConflict&) {
            throw;
        } catch (...) {
            userEditWarning(diagnostics,"USER_EDIT_PACK_CONTROL_SKIPPED",instanceId,id,
                "프리셋의 편집 기본값을 적용할 수 없어 건너뛰었습니다.");
        }
    }
}
void applyPresetFields(ProbeState& scene,SavedObject& object,const edit_mode::PublicFields& fields,
    const std::string& instanceId,PresetImageOverrides& overrides,const edit_mode::InstancePolicy* policy,bool deferLegacyMore) {
    edit_mode::applyPublicFields(object,fields);
    if (fields.specialLaunch && (!deferLegacyMore || *fields.specialLaunch!=detail_scene::legacyMoreActionId)) {
        userEditAssignLaunch(object,userEditLaunchAction(edit_mode::publicLaunchJson(fields),policy,
            [&](ObjectId,ObjectId id) {return userEditSceneHasObject(scene,id);}));
        if (fields.confirmLaunch) object.basic.clickAction->confirmBeforeRun=*fields.confirmLaunch;
    }
    if (!object.basic.image || object.basic.image->path.empty()) return;
    const auto key=imageVisualIdentity(object.basic.image->path);
    auto visual=imageVisualFor(scene.imageVisuals,object.basic.image->path);
    for (const auto& field:fields.scalars) {
        if (!edit_mode::detail::sharedImageField(field.field)) continue;
        overrides.record(key,field.field,instanceId,std::get<double>(field.value),true);
        if (field.field=="image.offsetX") visual.offsetX=std::get<double>(field.value);
        else if (field.field=="image.offsetY") visual.offsetY=std::get<double>(field.value);
        else if (field.field=="image.scale") visual.scale=std::get<double>(field.value);
    }
    if (!visual.valid()) throw E_INVALIDARG;
    if (visual.isDefault()) scene.imageVisuals.erase(key);
    else scene.imageVisuals[key]=visual;
}
Json presetBinding(const Json& manifest,Json members) {
    Json binding{{"id",manifest.at("id")},{"devRevision",manifest.at("devRevision")},
        {"hash",manifest.at("hash")},{"name",manifest.at("name")},{"members",std::move(members)}};
    if (manifest.contains("_settings")) binding["settings"]=manifest.at("_settings");
    return binding;
}

}

ProbeState LibraryManager::Impl::loadHudPackPackage(const Path& path,const ProbeState& current,const Json& plan,
    Json* applyDiagnostics,bool mergeDetails,std::map<std::string,ObjectId>* recipePlacementIds,
    PlacementPackages* verifiedRecipePackages,PortablePresetLibraryExport* libraryExport) {
    profileCancellationPoint();
    const auto stale=[&]() {
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"프리셋 또는 로컬 에셋이 변경되었습니다. 다시 확인해 주세요.","stale",
            plan.at("diagnostics"),"PRESET_PLAN_CHANGED"};
    };
    const auto& manifest=plan.at("manifest");
    if (fileHash(path)!=manifest.at("_fileHash").get<std::string>()) stale();
    if (manifest.contains("localScene")) {
        if (applyDiagnostics) *applyDiagnostics=plan.at("diagnostics");
        return loadLocalPresetScene(path,manifest,current,applyDiagnostics,mergeDetails);
    }
    // Embedded recipes share the verified parent archive and are never registered independently.
    const auto* published=recipePlacementIds?nullptr:publishedPresetDescriptor(manifest);
    if (static_cast<bool>(published)!=plan.contains("publishedDependencies") ||
        (published && published->at("publicDependencies")!=plan.at("publishedDependencies"))) stale();
    const auto& placements=plan.at("placements");
    if (placements.empty() && !manifest.at("placements").empty() &&
        !plan.at("diagnostics").at(0).value("applicableDetailScenes",0u)) throw E_INVALIDARG;
    if (applyDiagnostics) *applyDiagnostics=plan.at("diagnostics");
    const auto& resourceDecisions=plan.at("resourceDecisions");
    PresetResourceBindings resourceBindings;
    if (!preparePresetResourceBindings(root,path,manifest,resourceDecisions,resourceBindings)) stale();
    std::optional<PlacementPackages> recipePackages;
    if (auto* transaction=activeProfileTransaction(); transaction && (mergeDetails || libraryExport) && plan.contains("objectLibraryPlans"))
        verifiedRecipePackages=&recipePackages.emplace(*transaction);
    std::map<std::string,std::pair<ProbeState,Json>> packages;
    std::map<std::string,const Json*> selected;
    for (const auto& package:plan.at("packages")) {
        const auto assetId=package.at("assetId").get<std::string>();
        const auto revision=revisionField(package,"revision");
        const auto destination=versionPath(assetId,revision);
        const auto source=pathValue(package.at("sourcePath").get<std::string>());
        const auto storage=source==destination?AssetRevisionStorage::Installed:AssetRevisionStorage::Source;
        if (published) {
            if (storage!=AssetRevisionStorage::Installed) stale();
            profile_detail::ordinaryPath(root,profile_detail::normalized(profileReadPath(source)));
            const auto& dependencies=published->at("publicDependencies");
            const auto exact=std::find_if(dependencies.begin(),dependencies.end(),[&](const Json& row) {
                return row.at("assetId").get_ref<const std::string&>()==assetId &&
                    row.at("devRevision")==package.at("devRevision") && row.at("hash")==package.at("hash");
            });
            const auto* installed=exact==dependencies.end()?nullptr:installedPublishedDependency(*exact);
            if (!installed || publishedPackageReceipt(assetId,*installed,"assetId")!=package.at("publicationReceipt")) stale();
        }
        const auto verified=inspectAssetRevision(source,storage).second;
        if (verified.at("_fileState")!=package.at("fileState") || verified.at("hash")!=package.at("hash")) stale();
        bool registered=false;
        for (const auto& asset:catalog["assets"]) if (asset.value("id",std::string{})==assetId)
            for (const auto& saved:asset.at("revisions")) if (revisionField(saved,"revision")==revision &&
                saved.at("hash")==package.at("hash")) registered=true;
        if (published) {
            if (!registered) stale();
            checkMatchingContract(package,verified);
        } else if (!registered || source!=destination) installAssetDirectory(source,&package);
        auto materialized=recipePlacementIds && verifiedRecipePackages?
            readExactInstancePackage(package,nullptr,verifiedRecipePackages):readPackage(destination);
        if (!recipePlacementIds) retainPlacementPackage(verifiedRecipePackages,destination,materialized);
        packages.emplace(assetId,std::move(materialized));
        selected.emplace(assetId,&package);
    }
    ProbeState scene;
    scene.sceneId=uuid();scene.generation=current.generation;scene.nextObjectId=nextId(current);
    if (const auto& base=manifest.at("sceneBaseSize");!base.is_null())
        scene.responsiveLayout=ResponsiveLayout{base.at("width").get<double>(),base.at("height").get<double>()};
    std::map<std::string,std::vector<const Json*>> byInstance;
    std::map<std::string,const Json*> byPlacementId;
    for (const auto& placement:placements) {
        byInstance[placement.at("instanceId").get<std::string>()].push_back(&placement);
        byPlacementId.emplace(placement.at("id").get<std::string>(),&placement);
    }
    Json members=Json::array();
    const auto details=plan.find(presetDetailScenesKey);
    const bool exactDetails=details!=plan.end();
    std::set<std::string> detailInstances;
    if (exactDetails) visitPresetDetailReferences(*details,[&](const PresetDetailReference& ref) {
        if (!ref.instance.empty()) detailInstances.insert(ref.instance);
    });
    for (const auto& member:manifest.at("instances")) {
        const auto instanceId=member.at("instanceId").get<std::string>();
        if (!byInstance.contains(instanceId) && !detailInstances.contains(instanceId)) continue;
        addAssetInstance(scene,*selected.at(member.at("assetId").get<std::string>()),instanceId,
            nullptr,"default",std::nullopt,nullptr,!exactDetails);
        members.push_back(member);
    }
    auto info=metadata(scene);
    const auto implicitDetails=detail_scene::readRegistry(scene);
    std::map<ObjectId,std::wstring> implicitDetailNames;
    if (implicitDetails.root) {
        const auto objects=objectIndex(scene);
        for (const auto content:implicitDetails.contents) implicitDetailNames.emplace(content,objects.at(content)->name);
    }
    std::map<std::string,std::map<ObjectId,ObjectId>> detailAssetObjects;
    std::map<ObjectId,detail_scene::NameMapping> inheritedLaunchNames;
    auto edits=edit_mode::SceneEdits{};
    std::map<std::string,ObjectId> ids;
    std::set<ObjectId> removed,publicRuntime,inheritedGroupObjects;
    std::map<ObjectId,SavedObject> replacements;
    std::map<ObjectId,edit_mode::PublicFields> publicFields;
    std::map<ObjectId,edit_mode::ItemTooltipTargets> authoredTooltips;
    std::map<ObjectId,const Json*> slotSizeLinks,objectGroups,appearanceOverrides;
    std::vector<ObjectId> publicOrder;
    PresetImageOverrides imageOverrides;
    for (auto& instance:info.at("instances")) {
        const auto instanceId=instance.at("id").get<std::string>(),asset=instance.at("assetId").get<std::string>();
        const auto& [stable,verified]=packages.at(asset);
        const auto galleryDefaults=verified.contains(asset_gallery::manifestField)?
            std::optional{asset_gallery::readPackage(verified)}:std::nullopt;
        auto& elements=instance.at("elements");
        std::map<ObjectId,ObjectId> stableIds;
        for (const auto& [id,runtime]:elements.items()) stableIds.emplace(stateUnsigned(id),stateUnsigned(runtime));
        if (exactDetails) detailAssetObjects.emplace(instanceId,stableIds);
        detail_scene::NameMapping namesFromAsset;
        if (implicitDetails.root) {
            const auto before=objectIndex(stable),after=objectIndex(scene);
            for (const auto stableId:assetDetailSceneContents(verified.at("assetScripts"))) {
                const auto runtime=stableIds.at(stableId);
                namesFromAsset.emplace(before.at(stableId)->name,after.at(runtime)->name);
            }
        }
        for (const auto& definition:verified.at(assetPublicDefinitionsKey)) {
            if (!definition.contains("sourceObjectId")) continue;
            const auto objectId=stateUnsigned(definition.at("sourceObjectId"));
            if (stableIds.contains(objectId)) removed.insert(stableIds.at(objectId));
        }
        for (const auto* placement:byInstance[instanceId]) {
            const auto source=presetOrigin(placement->at("source"));
            auto definition=assetPublicDefinition(stable,verified,source);
            if (!definition || definition->hash!=placement->at("definitionHash").get_ref<const std::string&>()) stale();
            materializePublicDefinition(*definition,verified);
            const auto original=placement->at("bindOriginal").get<bool>();
            const auto id=original?
                stableIds.at(stateUnsigned(placement->at("sourceObjectId"))):reserveObjectId(scene.nextObjectId);
            if (original) removed.erase(id);
            const auto group=placement->find("objectGroup");
            const auto& storedGroup=definition->object.custom.objectGroup;
            const bool authoredGroup=original && definition->sourceObjectId && storedGroup && storedGroup->hasAuthoredCells();
            if ((group!=placement->end() && !definition->objectGroup) ||
                (group==placement->end() && definition->objectGroup && !authoredGroup)) stale();
            if (authoredGroup && group==placement->end()) {
                // An original placement can inherit its package's group. Its
                // managed members belong to that placement even when omitted.
                const auto& authored=*definition->object.custom.objectGroup;
                const auto retain=[&](ObjectId stableId) {
                    const auto runtime=stableIds.at(stableId);
                    removed.erase(runtime);
                    inheritedGroupObjects.insert(runtime);
                };
                retain(authored.templateId);
                for (const auto& [_,member]:authored.cells) retain(member);
            }
            if (group!=placement->end()) {
                const auto& prefab=group->at("prefabId").get_ref<const std::string&>();
                const auto& allowed=definition->objectGroup->prefabs;
                if ((!original && definition->sourceObjectId) || std::ranges::find(allowed,prefab)==allowed.end()) stale();
                if (original) {
                    const auto& authored=*definition->object.custom.objectGroup;
                    const auto checkOriginal=[&](const Json& reference,ObjectId expected) {
                        const auto& child=*byPlacementId.at(reference.get<std::string>());
                        if (child.at("bindOriginal").get<bool>() && (!expected || !authored.publicPrefab ||
                            authored.publicPrefab->prefabId!=prefab || stateUnsigned(child.at("sourceObjectId"))!=expected)) stale();
                    };
                    checkOriginal(group->at("templatePlacementId"),authored.templateId);
                    for (const auto& cell:group->at("cells")) {
                        const SlotGridCell position{cell.at("x").get<unsigned>(),cell.at("y").get<unsigned>()};
                        const auto found=authored.cells.find(position);
                        checkOriginal(cell.at("placementId"),found==authored.cells.end()?0:found->second);
                    }
                }
                objectGroups.emplace(id,&*group);
            }
            if (const auto sizeLink=placement->find("slotItemSizeLink");sizeLink!=placement->end()) {
                if (!presetAllowsSlotItemSizeLink(*definition)) stale();
                slotSizeLinks.emplace(id,&*sizeLink);
            }
            const auto& values=placement->at("publicValues");
            if (const auto appearance=values.find("appearance");appearance!=values.end()) {
                if (!presetAllowsAppearance(*definition)) stale();
                appearanceOverrides.emplace(id,&*appearance);
            }
            auto fields=presetPublicFields(values,*definition);
            SavedObject object;
            if (definition->sourceObjectId && !original) {
                // Clipboard duplicates own only the approved set of components.
                auto node=edit_mode::ClipboardNode{source,{},0,0,edit_mode::detail::copyComponents(definition->object),{}};
                if (const auto authored=edit_mode::publicObjectCopy(definition->object)) {
                    object=edit_mode::instantiatePublicObjectCopy(node,id,*authored);
                    const auto targets=authored->tooltip?edit_mode::resolveItemTooltipTargets(*authored->tooltip,[&](ObjectId stable) -> ObjectId {
                        const auto found=stableIds.find(stable);
                        return found==stableIds.end()?0:found->second;
                    }):std::nullopt;
                    if (targets) authoredTooltips.emplace(id,*targets);
                } else {
                    object=edit_mode::instantiateClipboardNode(node,id);
                    if (object.basic.image && object.basic.image->path.empty() && definition->object.basic.image)
                        object.basic.image=definition->object.basic.image;
                }
            } else {
                ProbeState one;
                one.objects.push_back(std::move(definition->object));
                const auto nativeId=one.objects.front().id;
                const auto child=one.objects.front().basic.childSize?
                    one.objects.front().basic.childSize->childId:ObjectId{};
                auto mapping=stableIds;
                mapping[nativeId]=id;
                remapScene(one,mapping);
                object=std::move(one.objects.front());
                // The complete hierarchy is attached below. The single-object
                // remap naturally sees no link, so remap this known target here.
                if (child && object.basic.childSize) object.basic.childSize->childId=mapping.at(child);
            }
            if (galleryDefaults && !definition->sourceObjectId)
                asset_gallery::applyNineSliceDefault(object,*galleryDefaults);
            applyPresetPlacement(object,placement->at("transform"));
            if (const auto slotDrag=placement->find("slotDragEnabled");slotDrag!=placement->end()) {
                if (original || !presetAllowsSlotDragSetting(*definition)) stale();
                object.transform.dragEnabled=slotDrag->get<bool>();
            }
            if (fields.clearImage || fields.image) {
                edit_mode::PublicFields image;
                image.clearImage=fields.clearImage;
                image.image=std::move(fields.image);
                fields.clearImage=false;
                fields.image.reset();
                edit_mode::applyPublicFields(object,image,galleryDefaults?&*galleryDefaults:nullptr);
            }
            publicFields.emplace(id,std::move(fields));
            const auto key=placement->at("id").get<std::string>();
            if (!ids.emplace(key,id).second || !replacements.emplace(id,std::move(object)).second) throw E_INVALIDARG;
            if (!namesFromAsset.empty()) inheritedLaunchNames.emplace(id,namesFromAsset);
            publicRuntime.insert(id);
            edits.objects.emplace(id,edit_mode::ObjectOrigin{instanceId,source});
        }
        if (const auto& overrides=manifest.at("controlOverrides");overrides.contains(instanceId))
            instance["controlOverrides"]=overrides.at(instanceId);
        detail_scene::rewriteIncomingLaunchOverrides(instance,namesFromAsset);
    }
    if (!inheritedGroupObjects.empty()) {
        auto initialEdits=edit_mode::readSceneEdits(scene.libraryMetadata);
        for (const auto id:inheritedGroupObjects)
            if (const auto source=initialEdits.objects.find(id);source!=initialEdits.objects.end())
                edits.objects.try_emplace(id,std::move(source->second));
    }
    for (const auto& placement:placements) publicOrder.push_back(ids.at(placement.at("id").get<std::string>()));
    const auto detailObject=[&](const Json& value) {
        const auto ref=readPresetDetailReference(value);
        return ref.placement.empty()?detailAssetObjects.at(ref.instance).at(ref.stable):ids.at(ref.placement);
    };
    std::set<ObjectId> savedDetailChildren;
    if (exactDetails) {
        std::set<ObjectId> savedContents;
        for (const auto& section:details->at("sections")) {
            if (!section.at("source").is_null()) savedContents.insert(detailObject(section.at("source")));
            for (const auto& child:section.at("children")) savedDetailChildren.insert(detailObject(child));
        }
        for (const auto& link:scene.links)
            if (savedContents.contains(link.parent) && !savedDetailChildren.contains(link.child) && !publicRuntime.contains(link.child))
                removed.insert(link.child);
        for (const auto& instance:info.at("instances")) {
            const auto& [_,verified]=packages.at(instance.at("assetId").get<std::string>());
            const auto& stableToRuntime=detailAssetObjects.at(instance.at("id").get<std::string>());
            for (const auto source:assetDetailSceneContents(verified.at("assetScripts"))) {
                const auto id=stableToRuntime.at(source);
                if (!savedContents.contains(id)) removed.insert(id);
            }
        }
        for (const auto child:savedDetailChildren) removed.erase(child);
    }
    // Helpers whose hierarchy or native target was omitted cannot come alive
    // independently. Claimed public placements have their own saved parents.
    bool changed;
    do {
        changed=false;
        for (const auto& edge:scene.links)
            if (removed.contains(edge.parent) && !publicRuntime.contains(edge.child) &&
                !savedDetailChildren.contains(edge.child) && removed.insert(edge.child).second)
                changed=true;
        for (const auto& object:scene.objects)
            if (!publicRuntime.contains(object.id) && !removed.contains(object.id) &&
                edit_mode::scene_detail::referencesRemoval(object,removed) && removed.insert(object.id).second) changed=true;
    } while (changed);
    std::erase_if(scene.links,[&](const auto& edge){
        const bool detailContent=implicitDetails.root && edge.parent==implicitDetails.root && implicitDetails.isContent(edge.child);
        return removed.contains(edge.child) || removed.contains(edge.parent) || (publicRuntime.contains(edge.child) && !detailContent);
    });
    std::erase_if(scene.objects,[&](const auto& object){return removed.contains(object.id);});
    for (auto& object:scene.objects) if (const auto found=replacements.find(object.id);found!=replacements.end()) {
        object=std::move(found->second);
        replacements.erase(found);
    }
    for (const auto id:publicOrder) if (const auto found=replacements.find(id);found!=replacements.end())
        scene.objects.push_back(std::move(found->second));
    for (auto& instance:info.at("instances")) {
        auto& elements=instance.at("elements");
        for (auto it=elements.begin();it!=elements.end();) {
            if (removed.contains(stateUnsigned(it.value()))) it=elements.erase(it);
            else ++it;
        }
    }
    for (const auto& placement:placements) {
        const auto& parent=placement.at("parent");
        if (parent.is_null()) continue;
        const auto child=ids.at(placement.at("id").get<std::string>());
        ObjectId parentId{};
        if (parent.contains("placementId")) parentId=ids.at(parent.at("placementId").get<std::string>());
        else {
            const auto instance=std::find_if(info.at("instances").begin(),info.at("instances").end(),
                [&](const Json& item){return item.at("id")==placement.at("instanceId");});
            if (instance==info.at("instances").end()) throw E_INVALIDARG;
            parentId=stateUnsigned(instance->at("elements").at(std::to_string(stateUnsigned(parent.at("internalObjectId")))));
        }
        scene.links.push_back({parentId,child});
    }
    const auto restoredObjects=objectIndex(scene);
    for (auto& object:scene.objects) if (const auto group=objectGroups.find(object.id);group!=objectGroups.end()) {
        if (!object.custom.objectGroup) throw E_INVALIDARG;
        object.custom.objectGroup=readPresetObjectGroup(*group->second,[&](const Json& key) {
            return ids.at(key.get<std::string>());
        });
        for (const auto& [cell,baseline]:object.custom.objectGroup->publicPrefab->appliedDefaults) {
            if (!baseline.itemId || baseline.itemId==missingPublicGroupItem) continue;
            const auto* item=restoredObjects.at(baseline.itemId);
            if (!item->custom.item || !item->componentEnabled(ComponentType::Item)) stale();
        }
        object.transform.leftClickAllowed=true;
        object.transform.dragAllowed=true;
        object.transform.dragEnabled=group->second->at("dragEnabled").get<bool>();
        object.transform.rightClickAllowed=true;
    }
    detachMissingChildSizeBindings(scene);
    reconcileSceneSlotItemSizeLinks(scene);
    std::erase_if(scene.audio.events,[&](const auto& event){return removed.contains(event.objectId);});
    std::erase_if(scene.eventBindings,[&](const auto& event){return removed.contains(event.objectId);});
    info["presetBinding"]=presetBinding(manifest,std::move(members));
    setMetadata(scene,info);
    std::map<std::string,edit_mode::InstancePolicy> specialPolicies;
    std::map<std::string,asset_gallery::Defaults> resourceGalleryDefaults;
    std::vector<PresetLegacyMoreDefault> legacyMoreDefaults;
    std::set<std::string> legacyMoreInstances;
    for (const auto& instance:info.at("instances")) {
        const auto& [stable,verified]=packages.at(instance.at("assetId").get_ref<const std::string&>());
        const auto& instanceId=instance.at("id").get_ref<const std::string&>();
        const auto& scripts=verified.at("assetScripts");
        auto policy=userEditSpecialPolicy(scripts,&instance.at("elements"));
        const auto authoredDetails=assetDetailSceneContents(scripts);
        const auto* legacyMore=detail_scene::legacyMoreDetailDeclaration(policy,authoredDetails);
        const bool deferLegacyMore=legacyMore &&
            presetKeepsAuthoredDetail(exactDetails?&*details:nullptr,instanceId,legacyMore->targetObjectId);
        if (deferLegacyMore) legacyMoreInstances.insert(instanceId);
        applyPresetControlDefaults(scene,instance,stable,verified,policy,applyDiagnostics,imageOverrides,
            deferLegacyMore,legacyMoreDefaults);
        specialPolicies.emplace(instanceId,std::move(policy));
        if (!resourceDecisions.empty() && verified.contains(asset_gallery::manifestField))
            resourceGalleryDefaults.emplace(instanceId,asset_gallery::readPackage(verified));
    }
    std::map<ObjectId,std::vector<const Json*>> objectResourceDecisions;
    for (const auto& decision:resourceDecisions) {
        const auto& placement=decision.at("placementId").get_ref<const std::string&>();
        if (!placement.empty()) objectResourceDecisions[ids.at(placement)].push_back(&decision);
    }
    auto resourceInfo=metadata(scene);
    std::vector<asset_common::TargetKey> appearanceOutlineEdits;
    for (auto& object:scene.objects) {
        if (const auto link=slotSizeLinks.find(object.id);link!=slotSizeLinks.end()) {
            const auto item=ids.find(link->second->at("itemPlacementId").get<std::string>());
            if (item!=ids.end()) {
                if (!object.custom.slot) throw E_INVALIDARG;
                object.custom.slot->itemSizeLink=readPresetSlotItemSizeLink(*link->second,item->second);
            }
        }
        const auto field=publicFields.find(object.id);
        if (field!=publicFields.end()) {
            const auto& instanceId=edits.objects.at(object.id).instanceId;
            if (const auto decisions=objectResourceDecisions.find(object.id);decisions!=objectResourceDecisions.end()) {
                const auto gallery=resourceGalleryDefaults.find(instanceId);
                applyPresetObjectResources(object,decisions->second,gallery==resourceGalleryDefaults.end()?nullptr:&gallery->second,
                    resourceInfo,resourceBindings);
            }
            applyPresetFields(scene,object,field->second,instanceId,imageOverrides,&specialPolicies.at(instanceId),
                legacyMoreInstances.contains(instanceId));
            if (const auto found=appearanceOverrides.find(object.id);found!=appearanceOverrides.end()) {
                const auto& patch=*found->second;
                applyPresetAppearance(object,patch);
                if (const auto outline=patch.find("outline");outline!=patch.end()) {
                    if (outline->contains("color")) appearanceOutlineEdits.emplace_back(object.id,"outline.color");
                    if (outline->contains("width")) appearanceOutlineEdits.emplace_back(object.id,"outline.width");
                }
            }
        }
    }
    if (!resourceDecisions.empty()) {
        applyPresetScopedResources(scene,resourceDecisions,resourceInfo,resourceBindings);
        setMetadata(scene,resourceInfo);
    }
    asset_common::excludeFields(scene,appearanceOutlineEdits);
    if (manifest.contains("editGroups")) {
        const auto placementIds=presetGroupPlacementIds(manifest.at("placements"));
        const auto portableGroups=readPresetEditGroups(manifest,placementIds);
        std::map<ObjectId,ObjectId> runtimeIds;
        for (const auto& [placement,id]:ids) runtimeIds.emplace(placementIds.at(placement),id);
        edits.groups=edit_mode::remapEditGroups(portableGroups,runtimeIds);
        edit_mode::SceneScope scope;
        scope.sceneId=scene.sceneId;
        for (const auto& object:scene.objects) if (const auto found=edits.objects.find(object.id);found!=edits.objects.end()) {
            scope.owners.emplace(object.id,found->second.instanceId);
            scope.members.insert(object.id);
            if (directEditExposure(object)) scope.exposed.insert(object.id);
        }
        edit_mode::validateGroupMembership(scene,scope,edits.groups);
    }
    edit_mode::writeSceneEdits(scene,edits);
    edit_mode::bindAuthoredItemTooltips(scene,authoredTooltips);
    const auto legacyPlacement=[&](ObjectId id,const edit_mode::PublicFields& fields) {
        return fields.specialLaunch && *fields.specialLaunch==detail_scene::legacyMoreActionId &&
            legacyMoreInstances.contains(edits.objects.at(id).instanceId);
    };
    const bool legacyMore=!legacyMoreDefaults.empty() || std::ranges::any_of(publicFields,[&](const auto& entry) {
        return legacyPlacement(entry.first,entry.second);
    });
    std::set<ObjectId> explicitDetailLaunches;
    if (exactDetails) {
        const auto& sections=details->at("sections");
        std::vector<ObjectId> contentIds,sourceObjects,automaticContents,disabledOpenEffects;
        const auto fresh=std::ranges::count_if(sections,[](const auto& section){return section.at("source").is_null();});
        detail_scene::model_detail::makeRoomForObjects(scene,static_cast<std::size_t>(fresh));
        for (auto& object:scene.objects) {
            sourceObjects.push_back(object.id);
            if (object.basic.clickAction && object.basic.clickAction->type==LaunchType::DetailScene) {
                *object.basic.clickAction=LaunchAction{};
            }
        }
        std::map<ObjectId,ObjectId> detailParents;
        for (const auto& section:sections) {
            const auto name=wide(section.at("name").get_ref<const std::string&>());
            const auto& source=section.at("source");
            ObjectId contentId;
            if (source.is_null()) {
                auto root=detail_scene::model_detail::structuralObject(scene,name);
                contentId=root.id;
                scene.objects.push_back(std::move(root));
                sourceObjects.push_back(contentId);
            } else {
                contentId=detailObject(source);
                const auto root=std::ranges::find(scene.objects,contentId,&SavedObject::id);
                if (root==scene.objects.end()) throw E_INVALIDARG;
                root->name=name;
                root->transform.active=true;
            }
            contentIds.push_back(contentId);
            if (section.value("automaticEntrance",false)) automaticContents.push_back(contentId);
            if (!section.value("openEffectEnabled",true)) disabledOpenEffects.push_back(contentId);
            detailParents.emplace(contentId,ObjectId{});
            for (const auto& child:section.at("children"))
                if (!detailParents.emplace(detailObject(child),contentId).second) throw E_INVALIDARG;
        }
        std::erase_if(scene.links,[&](const auto& link){return detailParents.contains(link.child);});
        for (const auto& [child,parent]:detailParents) if (parent) scene.links.push_back({parent,child});
        for (const auto& row:details->at("launches")) {
            const auto object=std::ranges::find(scene.objects,detailObject(row.at("object")),&SavedObject::id);
            if (object==scene.objects.end()) throw E_INVALIDARG;
            object->basic.clickAction=detail_scene::makeLaunch(wide(row.at("name").get_ref<const std::string&>()));
            if (legacyMore) explicitDetailLaunches.insert(object->id);
            if (row.at("enabled").get<bool>()) object->disabledComponents.erase(ComponentType::ClickAction);
            else object->disabledComponents.insert(ComponentType::ClickAction);
        }
        detail_scene::attachIncoming(scene,contentIds,sourceObjects,automaticContents,disabledOpenEffects);
    } else if (implicitDetails.root) {
        for (auto& object:scene.objects) {
            if (const auto found=implicitDetailNames.find(object.id);found!=implicitDetailNames.end()) {
                object.name=found->second;
                object.transform.active=true;
            }
            if (const auto found=inheritedLaunchNames.find(object.id);found!=inheritedLaunchNames.end())
                detail_scene::rewriteIncomingLaunch(object,found->second);
        }
        detail_scene::attachIncoming(scene,{},{});
    }
    if (legacyMore) {
        auto currentInfo=metadata(scene);
        auto& instances=currentInfo.at("instances");
        const auto instanceFor=[&](const std::string& id) -> Json& {
            const auto found=std::ranges::find_if(instances,[&](const Json& instance) {return instance.at("id")==id;});
            if (found==instances.end()) throw E_ACCESSDENIED;
            return *found;
        };
        bool normalizedDefaults=false;
        for (const auto& saved:legacyMoreDefaults) {
            const auto id=saved.control.at("id").get<std::string>();
            try {
                auto& instance=instanceFor(saved.instanceId);
                const auto& policy=specialPolicies.at(saved.instanceId);
                const auto action=userEditSceneLegacyMore(scene,instance,&policy);
                if (!action) throw E_ACCESSDENIED;
                const auto* object=userEditObject(scene,instance,saved.control);
                const auto placement=publicFields.find(object->id);
                const bool placementLaunch=placement!=publicFields.end() && (placement->second.launch ||
                    placement->second.specialLaunch || placement->second.detailSceneLaunch || placement->second.clearLaunch);
                const auto value=detail_scene::launchValue(action->path);
                if (!placementLaunch && !explicitDetailLaunches.contains(object->id))
                    userEditApply(scene,instance,saved.control,value,&policy);
                instance["controlOverrides"][id]["defaultValue"]=value;
                normalizedDefaults=true;
            } catch (...) {
                userEditWarning(applyDiagnostics,"USER_EDIT_PACK_CONTROL_SKIPPED",saved.instanceId,id,
                    "저장된 실행 대상의 하위 장면을 확인할 수 없어 건너뛰었습니다.");
            }
        }
        if (normalizedDefaults) setMetadata(scene,currentInfo);
        for (const auto& [id,fields]:publicFields) if (legacyPlacement(id,fields) && !explicitDetailLaunches.contains(id)) {
            const auto& owner=edits.objects.at(id).instanceId;
            const auto action=userEditSceneLegacyMore(scene,instanceFor(owner),&specialPolicies.at(owner));
            const auto object=std::ranges::find(scene.objects,id,&SavedObject::id);
            if (!action || object==scene.objects.end()) throw E_ACCESSDENIED;
            userEditAssignLaunch(*object,*action);
            if (fields.confirmLaunch) object->basic.clickAction->confirmBeforeRun=*fields.confirmLaunch;
        }
    }
    std::map<std::string,edit_mode::InstancePolicy> itemTooltipPolicies;
    for (const auto& instance:info.at("instances")) {
        const auto& package=packages.at(instance.at("assetId").get<std::string>()).second;
        const auto* menu=assetEditModeDeclaration(package.at("assetScripts"));
        if (!menu || !menu->contains("itemTooltipTargets")) continue;
        edit_mode::InstancePolicy policy;
        policy.declaration=parseAssetMenuDeclaration(*menu);
        for (const auto& [stable,runtime]:instance.at("elements").items())
            policy.runtimeObjects.emplace(stateUnsigned(Json(stable)),stateUnsigned(runtime));
        itemTooltipPolicies.emplace(instance.at("id").get<std::string>(),std::move(policy));
    }
    if (!itemTooltipPolicies.empty()) {
        const auto registry=detail_scene::readRegistry(scene);
        const edit_mode::scene_detail::SceneIndex index(scene);
        std::map<ObjectId,edit_mode::ItemTooltipTargets> tooltips;
        for (auto& object:scene.objects) {
            if (!object.custom.item) continue;
            const auto origin=edits.objects.find(object.id);
            if (origin==edits.objects.end() || origin->second.source.prefabId!=edit_mode::launchPrefabId) continue;
            const auto policy=itemTooltipPolicies.find(origin->second.instanceId);
            if (policy==itemTooltipPolicies.end()) continue;
            const auto& settings=object.custom.item->tooltip;
            if (settings && (settings->displayObjectId || settings->textObjectId)) continue;
            if (const auto targets=edit_mode::itemTooltipForPlacement(policy->second,registry,index.graph,index.graph.parent(object.id))) {
                if (!settings) object.custom.item->tooltip=ItemTooltipOptions{true};
                tooltips.emplace(object.id,*targets);
            }
        }
        edit_mode::bindAuthoredItemTooltips(scene,tooltips);
    }
    imageOverrides.reconcile(scene,info.at("instances"));
    pruneAssetParticleScopes(scene);pruneAssetAudioScopes(scene);
    pruneImageVisuals(scene);projectImageVisuals(scene);
    preserveAppState(scene,current);
    scene.selectedId=publicOrder.empty()?UINT64_MAX:publicOrder.front();
    normalizeAssetInstances(scene,applyDiagnostics);
    requireCompatible(sceneRequirements(scene,true));
    edit_mode::scene_detail::prepareWithMembers(scene);
    if (mergeDetails || libraryExport) {
        std::map<std::string,ObjectId> detailTargets;
        const bool hasRecipes=plan.contains("objectLibraryPlans");
        if (hasRecipes) {
            const auto registry=detail_scene::readRegistry(scene);
            const auto objects=objectIndex(scene);
            for (const auto id:registry.contents) detailTargets.emplace(narrow(objects.at(id)->name),id);
        }
        if (mergeDetails) {
            const auto merged=mergePresetDetails(scene,current,applyDiagnostics);
            for (auto& [_,id]:detailTargets)
                if (const auto target=merged.targets.find(id);target!=merged.targets.end()) id=target->second;
        }
        if (hasRecipes)
            mergePortablePresetLibrary(path,plan,scene,detailTargets,applyDiagnostics,verifiedRecipePackages,libraryExport);
    }
    if (fileHash(path)!=manifest.at("_fileHash").get_ref<const std::string&>()) stale();
    if (recipePlacementIds) *recipePlacementIds=std::move(ids);
    else if (libraryExport) libraryExport->placementIds=std::move(ids);
    return scene;
}


namespace {
bool canWritePublicPreset(unsigned revision,const Json& artifact) {
    return revision==developmentContentRevision &&
        contentContract(artifact).origin.kind!=content::OriginKind::Published;
}
Json publicPresetDescriptor(const Json& manifest,const Path& target) {
    Json revision={{"revision",manifest.at("revision")},{"devRevision",manifest.at("devRevision")},
        {"hash",manifest.at("hash")},{"file",pathText(target)},{"createdAt",manifest.at("createdAt")},
        {"packageVersion",manifest.at("version")},{"assetPins",Json::array()},
        {"assetRequirements",manifest.at("assetRequirements")},{"previewPath",""}};
    revision["resourceRequirements"]=manifest.at("resourceRequirements");
    if (manifest.contains("localScene")) revision["assetPins"]=manifest.at("localScene").at("assetPins");
    if (manifest.contains("contentContract")) revision["contentContract"]=manifest.at("contentContract");
    return revision;
}
Json publicPresetCatalogEntry(const Json& manifest,const Json& descriptor) {
    Json entry={{"id",manifest.at("id")},{"name",manifest.at("name")},{"favorite",false},{"deleted",false},
        {"latestRevision",manifest.at("revision")},{"devRevision",manifest.at("devRevision")},
        {"revisions",Json::array({descriptor})},{"file",descriptor.at("file")},{"assetPins",Json::array()},
        {"assetRequirements",manifest.at("assetRequirements")},{"updatedAt",manifest.at("createdAt")},{"previewPath",""}};
    if (descriptor.contains("resourceRequirements")) entry["resourceRequirements"]=descriptor.at("resourceRequirements");
    if (descriptor.contains("contentContract")) entry["contentContract"]=descriptor.at("contentContract");
    return entry;
}
}

bool LibraryManager::Impl::presetWritable(const Json& card) {
    const auto revision=revisionField(card,"latestRevision");
    const auto& versions=card.at("revisions");
    const auto item=std::find_if(versions.begin(),versions.end(),[&](const Json& version){
        return revisionField(version,"revision")==revision;
    });
    return item!=versions.end() && preset_format::supportsPackageVersion(item->value("packageVersion",0u)) &&
        canWritePublicPreset(revision,*item);
}

namespace {
class PresetResourceCapture {
public:
    PresetResourceCapture(const Path& root,const Path& stage,const Json& sceneMetadata)
        : root_(root),stage_(stage),sceneMetadata_(sceneMetadata) {}

    Json capture(ObjectId objectId,std::string_view type,std::wstring_view path,std::string_view preferredAsset,
        std::string_view member={}) {
        if (!index_) index_.emplace(root_);
        const auto selection=index_->capture(sceneMetadata_,objectId,type,Path(path),preferredAsset,member);
        if (!selection) throw LibraryFailure{E_ACCESSDENIED,
            L"프리셋에 사용하는 관리 리소스의 출처를 확인할 수 없습니다.","failed",
            Json::array({{{"kind","preset-resource"},{"objectId",stateWireUnsigned(objectId)},{"resourceType",type}}}),
            "PRESET_UNVERIFIED_RESOURCE"};
        if (!selection->assetId.empty()) {
            Json requirement{{"assetId",selection->assetId},{"type",selection->type},{"name",selection->name}};
            const auto key=presetResourceRequirement(requirement);
            const auto [found,added]=supplies_.emplace(key,selection->name);
            if (added) requirements.push_back(std::move(requirement));
            return {{"source","asset"},{"assetId",selection->assetId},{"type",selection->type},{"name",found->second}};
        }
        const auto relative="custom/"+selection->type+"/"+selection->sha256+"/"+selection->runtimeFile;
        const auto [found,added]=payloads_.try_emplace(std::make_pair(selection->type,selection->sha256),relative);
        if (added) {
            validatePresetResourcePath(relative);
            const auto stored=stage_/pathValue(relative);
            std::filesystem::create_directories(profile_detail::ioPath(stored.parent_path()));
            std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(selection->payload)),profile_detail::ioPath(stored));
            if (fileHash(stored)!=selection->sha256) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            Json descriptor{{"path",relative},{"type",selection->type},{"name",selection->name},
                {"sha256",selection->sha256},{"runtimeFile",selection->runtimeFile}};
            addImageLayout(*selection,descriptor);
            custom.push_back(std::move(descriptor));
        }
        return {{"source","custom"},{"type",selection->type},{"path",found->second}};
    }

    Json requirements=Json::array(),custom=Json::array();

private:
    void addImageLayout(const resource_consumers::Selection& selection,Json& descriptor) {
        if (selection.type!="image") return;
        if (!imageLayout_) imageLayout_=custom_resources::readImageLayout(root_);
        const auto key=custom_resources::imageKey(custom_resources::entry(root_,selection.type,selection.name,
            selection.sha256,selection.runtimeFile));
        const auto& favorites=imageLayout_->at("favorites");
        if (std::ranges::any_of(favorites,[&](const Json& value) {
            return value.get_ref<const std::string&>()==key;
        }))
            descriptor["favorite"]=true;
        const auto& assigned=imageLayout_->at("folders");
        const auto folder=assigned.find(key);
        if (folder==assigned.end() || *folder=="custom") return;
        const auto& customFolders=imageLayout_->at("customFolders");
        const auto folderId=folder->get<std::string>();
        if (!customFolders.contains(folderId)) return;
        descriptor["folderId"]=folderId;
        const auto& names=imageLayout_->at("folderNames");
        descriptor["folderName"]=names.contains(folderId)?names.at(folderId):customFolders.at(folderId);
    }

    const Path& root_;
    const Path& stage_;
    const Json& sceneMetadata_;
    std::optional<resource_consumers::CaptureIndex> index_;
    std::optional<Json> imageLayout_;
    std::map<PresetResourceRequirement,std::string> supplies_;
    std::map<std::pair<std::string,std::string>,std::string> payloads_;
};

Json presetInstanceControls(const Json& instance,const UserEditBindingPlan& bindings) {
    auto controls=instance.value("controlOverrides",Json::object());
    const auto& instanceId=instance.at("id").get_ref<const std::string&>();
    if (const auto values=instance.find("userOverrides");values!=instance.end()) {
        for (const auto& [id,value]:values->items()) {
            const auto binding=bindings.controls.find({instanceId,id});
            if (binding!=bindings.controls.end() && binding->second.declaration.value("sceneOption",false)) {
                const auto normalized=userEditCanonicalOverride({{"defaultValue",value}},binding->second.declaration);
                controls[id]["defaultValue"]=normalized.at("defaultValue");
            }
        }
    }
    return controls;
}

bool samePresetRuntimePath(std::wstring_view current,std::wstring_view baseline) {
    if (current.empty() || baseline.empty()) return current==baseline;
    return profile_detail::same(profile_detail::normalized(Path(current)),profile_detail::normalized(Path(baseline)));
}
bool hasPresetResourceSource(const Json& scene,ObjectId objectId,std::string_view type,std::string_view member={}) {
    const auto supply=scene.find(resource_consumers::supplyMetadataKey);
    return supply!=scene.end() && supply->contains(resource_consumers::supplySlot(objectId,type,member));
}
}

Json LibraryManager::Impl::saveHudPackPackage(const Path& target,const ProbeState& input,const std::string& id,
    const std::string& name,const Json& command,const std::optional<content::ContentContract>& previous,
    const Json* objectLibrary,const std::map<std::string,std::string>* libraryPreviews,bool libraryItem) {
    profileCancellationPoint();
    const auto& dev=command.at("devRevision");
    const auto revision=presetSourceRevision(dev);
    if (revision!=developmentContentRevision) throw E_INVALIDARG;
    auto sceneInfo=metadata(input);
    std::optional<ProbeState> normalized;
    if (presetHasDuplicateAssets(sceneInfo.at("instances"))) {
        normalized.emplace(input);
        normalizeAssetInstances(*normalized);
        sceneInfo=metadata(*normalized);
    }
    const auto& current=normalized?*normalized:input;
    const auto detailRegistry=detail_scene::readRegistry(sceneInfo);
    const auto edits=edit_mode::readSceneEdits(current.libraryMetadata);
    const auto bindings=compileUserEditBindings(current);
    const auto snapshot=SceneSnapshot::fromState(current);
    std::map<std::string,const Json*> instances;
    std::map<ObjectId,std::pair<std::string,ObjectId>> stableIds;
    for (const auto& instance:sceneInfo.at("instances")) {
        const auto instanceId=instance.at("id").get<std::string>();
        instances.emplace(instanceId,&instance);
        for (const auto& [id,saved]:instance.at("elements").items())
            stableIds.emplace(stateUnsigned(saved),std::pair{instanceId,stateUnsigned(id)});
    }
    struct PlacementSource {
        edit_mode::ObjectOrigin origin;
        AssetPublicDefinition definition;
        bool original{};
    };
    std::map<ObjectId,PlacementSource> sources;
    std::map<std::string,std::pair<ProbeState,Json>> verified;
    Json diagnostics=Json::array();
    auto contract=contentContract(sceneInfo);
    std::vector<content::ContentOrigin> origins{contract.origin};
    if (previous) origins.push_back(previous->origin);
    for (const auto& object:current.objects) {
        if (detailRegistry.isStructural(object.id) && !stableIds.contains(object.id)) continue;
        const auto explicitOrigin=edits.objects.find(object.id);
        const auto preparedOrigin=bindings->editModeSources.find(object.id);
        const bool exposedItem=object.custom.item && object.componentEnabled(ComponentType::Item) &&
            bindings->editWorkspaceMembers.contains(object.id) && slotItemEditExposure(object);
        if (explicitOrigin==edits.objects.end() && preparedOrigin==bindings->editModeSources.end() &&
            !directEditExposure(object) && !exposedItem) continue;
        const auto report=[&]() {
            diagnostics.push_back({{"kind","preset-save-unverified-origin"},{"objectId",stateWireUnsigned(object.id)},
                {"name",narrow(object.name)},{"message","이 공개 객체의 에셋·개정·프리팹 출처를 검증할 수 없습니다."}});
        };
        if (explicitOrigin==edits.objects.end() && preparedOrigin==bindings->editModeSources.end()) {
            report();continue;
        }
        const auto& origin=explicitOrigin!=edits.objects.end()?explicitOrigin->second:preparedOrigin->second;
        try {
            if (!edit_mode::validOrigin(origin) || !instances.contains(origin.instanceId)) throw E_INVALIDARG;
            const auto& instance=*instances.at(origin.instanceId);
            if (instance.at("assetId")!=origin.source.assetId) throw E_INVALIDARG;
            if (!verified.contains(origin.instanceId)) {
                const auto source=snapshotPackagePath(instance);
                auto package=inspectAssetRevision(source,AssetRevisionStorage::Installed);
                if (package.second.at("assetId")!=origin.source.assetId || instance.at("hash")!=package.second.at("hash"))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                const auto dependencyContract=contentContract(package.second);
                origins.push_back(dependencyContract.origin);
                verified.emplace(origin.instanceId,std::move(package));
            }
            const auto& [stable,package]=verified.at(origin.instanceId);
            auto definition=assetPublicDefinition(stable,package,origin.source);
            if (!definition) throw E_INVALIDARG;
            const auto* group=object.custom.objectGroup && object.custom.objectGroup->publicPrefab?
                &*object.custom.objectGroup->publicPrefab:nullptr;
            if (definition->objectGroup.has_value()!=bool(group)) throw E_INVALIDARG;
            if (group && std::ranges::find(definition->objectGroup->prefabs,group->prefabId)==
                definition->objectGroup->prefabs.end()) throw E_INVALIDARG;
            const auto runtime=stableIds.find(object.id);
            const auto original=runtime!=stableIds.end() && definition->sourceObjectId &&
                runtime->second.first==origin.instanceId && runtime->second.second==*definition->sourceObjectId;
            sources.emplace(object.id,PlacementSource{origin,std::move(*definition),original});
        } catch (HRESULT code) {
            if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            report();
        } catch (...) {report();}
    }
    for (const auto& instance:sceneInfo.at("instances")) {
        const auto attached=instance.find("attachmentIds");
        if (attached==instance.end()) continue;
        for (const auto& id:*attached) {
            const auto object=stateUnsigned(id);
            if (sources.contains(object)) continue;
            diagnostics.push_back({{"kind","preset-save-unverified-origin"},{"objectId",stateWireUnsigned(object)},
                {"message","이 객체 보관함 구성원의 독립 연결을 프리셋으로 복원할 수 없습니다."}});
        }
    }
    if (!diagnostics.empty())
        throw LibraryFailure{E_INVALIDARG,L"출처를 검증하지 못한 공개 객체가 있어 프리셋을 저장하지 않았습니다.",
            "failed",std::move(diagnostics),"PRESET_UNVERIFIED_ORIGIN"};
    if (sources.empty() && !current.objects.empty() && !detailRegistry.root)
        throw LibraryFailure{E_INVALIDARG,L"현재 장면에 프리셋으로 저장할 수 있는 공개 객체가 없습니다.",
            "failed",Json::array(),"PRESET_NO_PUBLIC_PLACEMENTS"};
    const auto stage=makeStage();
    PresetResourceCapture captured(root,stage,sceneInfo);
    std::map<ObjectId,std::string> names;
    for (const auto& [object,_]:sources) names.emplace(object,"object-"+std::to_string(object));
    std::map<ObjectId,ObjectId> parents;
    for (const auto& edge:current.links) parents.emplace(edge.child,edge.parent);
    Json placements=Json::array(),members=Json::array(),controls=Json::object();
    std::map<ObjectId,std::wstring> publicDetailLaunches;
    std::set<std::string> usedMembers;
    std::set<PresetRequirement> requirements;
    const auto addMember=[&](const std::string& instanceId,const std::string& assetId) {
        if (!usedMembers.insert(instanceId).second) return;
        members.push_back({{"instanceId",instanceId},{"assetId",assetId}});
        auto overrides=presetInstanceControls(*instances.at(instanceId),*bindings);
        if (!overrides.empty()) controls[instanceId]=std::move(overrides);
    };
    for (const auto& object:current.objects) {
        const auto source=sources.find(object.id);
        if (source==sources.end()) continue;
        profileCancellationPoint();
        const auto& [origin,definition,original]=source->second;
        addMember(origin.instanceId,origin.source.assetId);
        requirements.emplace(origin.source.assetId,origin.source.revision);
        auto base=definition;
        materializePublicDefinition(base,verified.at(origin.instanceId).second);
        const auto appearance=presetAllowsAppearance(base)?
            capturePresetAppearance(object,base.object):Json::object();
        auto fields=edit_mode::readPublicFields(*bindings,*snapshot,object.id,origin.instanceId,true);
        if (!object.componentEnabled(ComponentType::ClickAction)) fields.specialLaunch.reset();
        std::erase_if(fields.scalars,[&](const auto& field){return !presetAllowsField(definition,field.field);});
        if (const auto outline=appearance.find("outline");outline!=appearance.end())
            std::erase_if(fields.scalars,[&](const auto& field) {
                return (field.field=="outline.color" && outline->contains("color")) ||
                    (field.field=="outline.width" && outline->contains("width"));
            });
        Json values={{"scalars",edit_mode::publicFieldsJson(fields.scalars)}};
        if (!appearance.empty()) values["appearance"]=appearance;
        if (fields.detailSceneLaunch && presetAllowsField(definition,"click.target"))
            publicDetailLaunches.emplace(object.id,std::move(*fields.detailSceneLaunch));
        if (((fields.launch || fields.specialLaunch) && presetAllowsField(definition,"click.target")) ||
            (fields.launch && presetAllowsField(definition,"click.path") &&
                std::holds_alternative<edit_mode::FileTarget>(*fields.launch))) {
            values["launch"]=edit_mode::publicLaunchJson(fields);
            if (fields.confirmLaunch && presetAllowsField(definition,"click.confirm")) values["confirmLaunch"]=*fields.confirmLaunch;
        }
        if (fields.clearImage && presetAllowsField(definition,"image.path"))
            values["image"]=nullptr;
        Json selections=Json::object();
        if (object.basic.image && object.basic.image->colorFill!=
                (base.object.basic.image?base.object.basic.image->colorFill:ImageColorFill{}))
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                L"객체별 색상 채우기를 공개 프리셋으로 옮길 수 없습니다. 로컬 프리셋 파일로 내보내거나 에셋 정의에 적용해 주세요.",
                "failed",Json::array({{{"kind","preset-image-color-fill"},{"objectId",stateWireUnsigned(object.id)},
                    {"name",narrow(object.name)}}}),"PRESET_BUNDLE_COLOR_FILL_UNSUPPORTED"};
        for (const std::string_view type:{"image","audio","font"}) {
            const auto path=resource_consumers::objectResource(object,type);
            if (path.empty()) continue;
            const auto baseline=resource_consumers::objectResource(base.object,type);
            const auto* personalImage=type=="image"?gallery_scene::selection(sceneInfo,object.id):nullptr;
            const bool hasSelection=(personalImage && !personalImage->value("missing",false)) ||
                hasPresetResourceSource(sceneInfo,object.id,type);
            const bool differentFace=type=="font" && base.object.basic.text &&
                (object.basic.text->font.family!=base.object.basic.text->font.family ||
                    object.basic.text->font.faceIndex!=base.object.basic.text->font.faceIndex);
            if (!hasSelection && !differentFace && samePresetRuntimePath(path,baseline)) continue;
            auto selection=captured.capture(object.id,type,path,origin.source.assetId);
            if (type=="font") {
                selection["family"]=narrow(object.basic.text->font.family);
                selection["faceIndex"]=object.basic.text->font.faceIndex;
            }
            selections[std::string(type)]=std::move(selection);
        }
        const auto indicator=resource_consumers::indicatorEmptyImage(object);
        if (!indicator.empty()) {
            const auto member=presetIndicatorSupplySlot(object.id);
            if (hasPresetResourceSource(sceneInfo,object.id,"image",member) ||
                !samePresetRuntimePath(indicator,resource_consumers::indicatorEmptyImage(base.object)))
                selections["indicator-empty"]=captured.capture(object.id,"image",indicator,origin.source.assetId,member);
        }
        Json parent=nullptr;
        if (const auto found=parents.find(object.id);found!=parents.end() && !detailRegistry.isStructural(found->second)) {
            if (names.contains(found->second)) parent={{"placementId",names.at(found->second)}};
            else if (const auto internal=stableIds.find(found->second);
                internal!=stableIds.end() && internal->second.first==origin.instanceId)
                parent={{"internalObjectId",stateWireUnsigned(internal->second.second)}};
            else throw LibraryFailure{E_INVALIDARG,L"저장할 수 없는 부모 연결이 있습니다.","failed",
                Json::array({{{"kind","preset-save-unverified-origin"},{"objectId",stateWireUnsigned(object.id)},
                    {"name",narrow(object.name)},{"message","공개 배치나 에셋 내부 객체를 부모로 지정해야 합니다."}}}),
                "PRESET_UNVERIFIED_ORIGIN"};
        }
        Json required=Json::array();
        for (auto dependency:definitionDependencies(object))
            if (names.contains(dependency)) required.push_back(names.at(dependency));
        placements.push_back({{"id",names.at(object.id)},{"name",narrow(object.name)},
            {"instanceId",origin.instanceId},{"source",presetSourceJson(origin.source)},{"parent",std::move(parent)},
            {"required",std::move(required)},{"transform",placementJson(object)},{"locked",false},
            {"publicValues",std::move(values)},{"bindOriginal",original}});
        if (!selections.empty()) placements.back()["resourceSelections"]=std::move(selections);
        if (object.custom.objectGroup && object.custom.objectGroup->publicPrefab)
            placements.back()["objectGroup"]=writePresetObjectGroup(*object.custom.objectGroup,object.transform.dragEnabled,names,parents);
        if (!original && presetAllowsSlotDragSetting(definition) && object.transform.dragEnabled!=definition.object.transform.dragEnabled)
            placements.back()["slotDragEnabled"]=object.transform.dragEnabled;
        if (object.custom.slot && object.custom.slot->itemSizeLink) {
            const auto& link=*object.custom.slot->itemSizeLink;
            const auto item=names.find(link.itemId);
            if (!presetAllowsSlotItemSizeLink(definition) || item==names.end()) throw E_ACCESSDENIED;
            auto ratios=slotItemRatiosJson(link);
            ratios["itemPlacementId"]=item->second;
            placements.back()["slotItemSizeLink"]=std::move(ratios);
        }
    }
    Json detailSections=Json::array(),detailLaunches=Json::array();
    const auto detailReference=[&](ObjectId id) -> Json {
        if (const auto publicId=names.find(id);publicId!=names.end()) return {{"placementId",publicId->second}};
        const auto internal=stableIds.find(id);
        if (internal==stableIds.end()) throw E_ACCESSDENIED;
        const auto& [instanceId,stableId]=internal->second;
        const auto& instance=*instances.at(instanceId);
        const auto assetId=instance.at("assetId").get<std::string>();
        if (!verified.contains(instanceId)) {
            auto package=inspectAssetRevision(snapshotPackagePath(instance),AssetRevisionStorage::Installed);
            if (package.second.at("assetId")!=assetId || package.second.at("hash")!=instance.at("hash"))
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            origins.push_back(contentContract(package.second).origin);
            verified.emplace(instanceId,std::move(package));
        }
        if (std::ranges::none_of(verified.at(instanceId).first.objects,[&](const auto& object){return object.id==stableId;}))
            throw E_ACCESSDENIED;
        const auto revision=revisionField(instance,"revision");
        requirements.emplace(assetId,revision);
        addMember(instanceId,assetId);
        return {{"instanceId",instanceId},{"internalObjectId",stateWireUnsigned(stableId)},
            {"sourceRevision","r1.dev."+std::to_string(revision)}};
    };
    for (const auto content:detailRegistry.contents) {
        const auto* object=snapshot->object(content);
        if (!object) throw E_INVALIDARG;
        Json children=Json::array();
        for (const auto& link:current.links) if (link.parent==content) children.push_back(detailReference(link.child));
        detailSections.push_back({{"name",narrow(object->name)},
            {"source",stableIds.contains(content)?detailReference(content):Json(nullptr)},{"children",std::move(children)}});
        if (detailRegistry.automaticEntrance.contains(content)) detailSections.back()["automaticEntrance"]=true;
        if (!detailRegistry.openEffectEnabled(content)) detailSections.back()["openEffectEnabled"]=false;
    }
    for (const auto& object:current.objects) {
        const auto& launch=object.basic.clickAction;
        const std::wstring* launchName;
        if (launch && launch->type==LaunchType::DetailScene) launchName=&launch->path;
        else if (const auto projected=publicDetailLaunches.find(object.id);projected!=publicDetailLaunches.end())
            launchName=&projected->second;
        else continue;
        detailLaunches.push_back({{"object",detailReference(object.id)},{"name",narrow(*launchName)},
            {"enabled",object.componentEnabled(ComponentType::ClickAction)}});
    }
    const bool hasDetailSnapshot=detailRegistry.root || !detailLaunches.empty() || std::ranges::any_of(verified,[](const auto& entry) {
        return !assetDetailSceneContents(entry.second.second.at("assetScripts")).empty();
    });
    std::map<std::string,std::set<std::string>> playlistsUsed,particlesUsed;
    for (const auto& object:current.objects) {
        std::string instanceId;
        if (const auto source=sources.find(object.id);source!=sources.end()) instanceId=source->second.origin.instanceId;
        else if (const auto stable=stableIds.find(object.id);stable!=stableIds.end()) instanceId=stable->second.first;
        if (!usedMembers.contains(instanceId)) continue;
        if (const auto& audio=object.basic.audioPlayback;audio && !audio->playlistId.empty() &&
            object.componentEnabled(ComponentType::AudioPlayback)) playlistsUsed[instanceId].insert(audio->playlistId);
        if (const auto& particle=object.basic.particlePlayback;particle && !particle->particleId.empty() &&
            object.componentEnabled(ComponentType::ParticlePlayback)) particlesUsed[instanceId].insert(particle->particleId);
    }
    const auto baselinePath=[&](const Json& manifest,std::string_view type,std::wstring_view path) -> std::wstring {
        if (path.empty() || Path(path).is_absolute()) return std::wstring(path);
        const auto relative=narrow(std::wstring(path));
        const auto& resources=manifest.at("resources");
        const auto entry=std::ranges::find_if(resources,[&](const Json& value) {
            return value.at("kind").get_ref<const std::string&>()==type &&
                value.at("path").get_ref<const std::string&>()==relative;
        });
        if (entry==resources.end()) throw E_INVALIDARG;
        const auto& file=entry->at("runtimeFile").get_ref<const std::string&>();
        return wide(type=="audio"?audioRuntimePath(file):runtimePath(file));
    };
    using ScopedKey=std::tuple<std::string,std::string,std::string,std::size_t>;
    std::map<ScopedKey,Json> scopedOverrides;
    const auto addScoped=[&](const AssetParticleScope& scope,const std::string& instanceId,const std::string& target,
        const std::string& id,std::size_t trackIndex,Json selection) {
        const auto key=ScopedKey{scope.assetId,target,id,trackIndex};
        const auto found=scopedOverrides.find(key);
        if (found!=scopedOverrides.end()) {
            if (found->second.at("selection")!=selection)
                throw LibraryFailure{E_INVALIDARG,L"동일 에셋 정의에 서로 다른 리소스 선택이 있어 프리셋을 저장하지 않았습니다.",
                    "failed",Json::array({{{"kind","preset-resource"},{"assetId",scope.assetId},{"target",target},{"id",id}}}),
                    "PRESET_RESOURCE_SCOPE_CONFLICT"};
            return;
        }
        Json row{{"instanceId",instanceId},{"target",target},{"id",id},{"selection",std::move(selection)}};
        if (target=="playlist-track") row["trackIndex"]=trackIndex;
        scopedOverrides.emplace(std::move(key),std::move(row));
    };
    for (const auto& instanceId:usedMembers) {
        const auto& instance=*instances.at(instanceId);
        const AssetParticleScope scope{instance.at("assetId").get<std::string>(),instance.at("hash").get<std::string>()};
        const auto& [stable,package]=verified.at(instanceId);
        if (const auto used=playlistsUsed.find(instanceId);used!=playlistsUsed.end()) {
            for (const auto& playlist:current.audio.playlists) {
                if (!audioPlaylistInScope(playlist,scope) || !used->second.contains(playlist.id)) continue;
                const auto baseline=std::ranges::find(stable.audio.playlists,playlist.id,&AssetAudioPlaylist::id);
                if (baseline==stable.audio.playlists.end()) continue;
                for (std::size_t track=0;track<playlist.tracks.size();++track) {
                    const auto& path=playlist.tracks[track];
                    const auto slot=presetScopedSupplySlot(scope.assetId,scope.revisionHash,"playlist-track",playlist.id,track);
                    if (!hasPresetResourceSource(sceneInfo,0,"audio",slot) && track<baseline->tracks.size() &&
                        samePresetRuntimePath(path,baselinePath(package,"audio",baseline->tracks[track]))) continue;
                    addScoped(scope,instanceId,"playlist-track",playlist.id,track,captured.capture(0,"audio",path,scope.assetId,slot));
                }
            }
        }
        if (const auto used=particlesUsed.find(instanceId);used!=particlesUsed.end()) {
            for (const auto& particle:current.particleDefinitions) {
                if (!particleDefinitionInScope(particle,scope) || !used->second.contains(particle.id)) continue;
                const auto baseline=std::ranges::find(stable.particleDefinitions,particle.id,&AssetParticleDefinition::id);
                if (baseline==stable.particleDefinitions.end() || particle.config.imagePath.empty()) continue;
                const auto slot=presetScopedSupplySlot(scope.assetId,scope.revisionHash,"particle-image",particle.id,0);
                if (!hasPresetResourceSource(sceneInfo,0,"image",slot) &&
                    samePresetRuntimePath(particle.config.imagePath,baselinePath(package,"image",baseline->config.imagePath))) continue;
                addScoped(scope,instanceId,"particle-image",particle.id,0,
                    captured.capture(0,"image",particle.config.imagePath,scope.assetId,slot));
            }
        }
    }
    Json scoped=Json::array();
    for (auto& entry:scopedOverrides) scoped.push_back(std::move(entry.second));
    Json required=Json::array();
    for (const auto& [asset,source]:requirements) required.push_back({{"assetId",asset},{"sourceRevision","r1.dev."+std::to_string(source)}});
    contract.origin=content::deriveOrigin(origins);
    contract.requirements={};
    auto& capabilities=contract.requirements.requiredCapabilities;
    capabilities=presetPlacementCapabilities(placements,!edits.groups.empty());
    capabilities.emplace_back(content::presetV6Capability);
    if (objectLibrary && !objectLibrary->empty()) capabilities.emplace_back(content::presetObjectLibraryCapability);
    if (hasPresetAppearance(placements) || (objectLibrary && std::ranges::any_of(*objectLibrary,[](const auto& item) {
            return hasPresetAppearance(item.at("objects"));
        }))) capabilities.emplace_back(content::presetAppearanceOverridesCapability);
    if (hasDetailSnapshot) capabilities.emplace_back(content::detailScenesCapability);
    if (!detailRegistry.automaticEntrance.empty())
        capabilities.emplace_back(content::detailSceneAutomaticEntranceCapability);
    if (!detailRegistry.disabledOpenEffectIds.empty())
        capabilities.emplace_back(content::detailSceneOpenEffectSettingsCapability);
    auto groups=edit_mode::editGroupsJson(edits.groups);
    if (!groups.empty()) {
        for (auto& row:groups)
            for (auto& member:row.at("members")) if (member.contains("objectId")) {
                const auto id=stateUnsigned(member.at("objectId"));
                const auto found=names.find(id);
                if (found==names.end()) throw E_ACCESSDENIED;
                member={{"placementId",found->second}};
            }
    }
    if (libraryItem) {
        if (!captured.custom.empty()) throw LibraryFailure{E_ACCESSDENIED,
            L"보관함 객체의 리소스를 검증된 에셋에 연결해 주세요.","failed",
            Json::array({{{"kind","preset-object-library"},{"name",name}}}),"PRESET_OBJECT_LIBRARY_PRIVATE_RESOURCE"};
        if (!detailSections.empty() || !detailLaunches.empty()) throw E_INVALIDARG;
        std::stable_sort(placements.begin(),placements.end(),[](const Json& a,const Json& b) {
            const auto key=[](const Json& value) {
                const auto& pose=value.at("transform");
                return std::pair{sortingLayerPriority(static_cast<SortingLayer>(pose.at("sortingLayer").get<unsigned>())),
                    pose.at("loadOrder").get<std::int64_t>()};
            };
            return key(a)<key(b);
        });
        for (auto& object:placements) {
            auto& pose=object.at("transform");
            const auto layer=static_cast<SortingLayer>(pose.at("sortingLayer").get<unsigned>());
            if (layer==SortingLayer::DesktopHighlight || layer==SortingLayer::InventoryHighlight)
                object["highlight"]=true;
            pose.erase("sortingLayer");
            pose.erase("loadOrder");
        }
        Json item={{"id",id},{"name",name},{"instances",std::move(members)},{"objects",std::move(placements)}};
        if (!controls.empty()) item["controlOverrides"]=std::move(controls);
        if (!groups.empty()) item["editGroups"]=std::move(groups);
        if (!scoped.empty()) item["scopedResourceSelections"]=std::move(scoped);
        if (!captured.requirements.empty()) item["resourceRequirements"]=std::move(captured.requirements);
        return item;
    }
    Json base=nullptr;
    if (current.responsiveLayout) base={{"width",current.responsiveLayout->referenceWidth},
        {"height",current.responsiveLayout->referenceHeight}};
    Json manifest={{"format",preset_format::packageManifest},{"version",preset_format::packageVersion},
        {"id",id},{"name",name},{"revision",revision},{"devRevision",dev},{"createdAt",now()},
        {"runtime",{{"engine","wallpaper-hud"},{"version",1}}},{"assetRequirements",std::move(required)},
        {"instances",std::move(members)},{"placements",std::move(placements)},{"sceneBaseSize",std::move(base)},
        {"controlOverrides",std::move(controls)},{"custom",std::move(captured.custom)},
        {"resourceRequirements",std::move(captured.requirements)},
        {"contentContract",content::toJson(contract)}};
    if (!scoped.empty()) manifest["scopedResourceSelections"]=std::move(scoped);
    if (hasDetailSnapshot) manifest[presetDetailScenesKey]={{"sections",std::move(detailSections)},
        {"launches",std::move(detailLaunches)}};
    if (!groups.empty()) manifest["editGroups"]=std::move(groups);
    if (objectLibrary && !objectLibrary->empty()) manifest["objectLibrary"]=*objectLibrary;
    if (command.contains("description")) manifest["description"]=command.at("description").get<std::string>();
    std::string settingsBytes;
    if (sceneInfo.contains("presetBinding") && sceneInfo.at("presetBinding").contains("settings")) {
        const auto& settings=sceneInfo.at("presetBinding").at("settings");
        (void)presetSettingsProjection(settings);
        settingsBytes=settings.dump(2);
        if (settingsBytes.size()>hudSettingsByteLimit) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        manifest["settings"]={{"path","settings.json"},{"sha256",textHash(settingsBytes)}};
    }
    if (presetHasDuplicateAssets(manifest.at("instances"))) throw E_UNEXPECTED;
    validatePresetStructure(manifest);
    requirePresetExecution(manifest);
    manifest["hash"]=textHash(manifest.dump());
    writeText(stage/L"manifest.json",manifest.dump(2));
    if (!settingsBytes.empty()) writeText(stage/L"settings.json",settingsBytes);
    const auto readable=profile_detail::ioPath(profileReadPath(target));
    const bool replace=std::filesystem::exists(readable);
    if (replace && (stringField(command,"action")!="preset.update" ||
        !canWritePublicPreset(revision,readHudPackManifest(target)))) throw E_ACCESSDENIED;
    const auto temporary=profileWritePath(target,!replace);
    {
        ZipWriter zip(profile_detail::ioPath(temporary));
        zip.addFile("manifest.json",profile_detail::ioPath(stage/L"manifest.json"));
        if (!settingsBytes.empty()) zip.addFile("settings.json",profile_detail::ioPath(stage/L"settings.json"));
        for (const auto& resource:presetArchiveResources(manifest)) {
            const auto relative=resource.at("path").get<std::string>();
            zip.addFile(relative,profile_detail::ioPath(stage/pathValue(relative)));
        }
        if (libraryPreviews) for (const auto& [member,data]:*libraryPreviews) {
            const auto preview=stage/L"object-library-preview.png";
            writeText(preview,data);
            zip.addFile(member,profile_detail::ioPath(preview));
        }
        zip.finish();
    }
    auto descriptor=publicPresetDescriptor(manifest,target);
    auto entry=publicPresetCatalogEntry(manifest,descriptor);
    for (const auto& existing:catalog.at("presets")) if (existing.at("id")==id) {
        entry["revisions"]=existing.at("revisions");
        auto& all=entry.at("revisions");
        const auto found=std::find_if(all.begin(),all.end(),[&](const Json& version){return revisionField(version,"revision")==revision;});
        if (found==all.end()) all.push_back(descriptor);
        else *found=descriptor;
        break;
    }
    return entry;
}

#include "public_preset_registration.inl"

Json LibraryManager::Impl::writeHudPackExport(const Path& source,const Json& manifest,const std::string& catalogName,const Path& pending) {
    const auto& name=validPresetName(wide(catalogName))?catalogName:manifest.at("name").get_ref<const std::string&>();
    const auto copyVerified=[](const Path& from,const Json& expected,const Path& to) {
        profileCancellationPoint();
        std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(from)),profile_detail::ioPath(to));
        if (fileHash(to)!=expected.at("_fileHash").get_ref<const std::string&>())
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    };
    if (manifest.at("name")==name) {
        copyVerified(source,manifest,pending);
        return manifest;
    }
    const PresetResourceScratch stage;
    const auto archive=stage.path/L"export-source.hudpreset";
    copyVerified(source,manifest,archive);
    ZipReader input(profile_detail::ioPath(archive));
    auto exported=readPresetArchiveManifest(input);
    setCopiedPresetIdentity(exported,manifest.at("id").get_ref<const std::string&>(),name,revisionField(manifest,"revision"));
    writeCopiedPresetArchive(input,exported,stage.path,pending);
    return exported;
}

bool LibraryManager::Impl::importHudPackZip(const Path& path,const std::string& restoreDeletedHash,const Json* published) {
    if (!path.is_absolute() || _wcsicmp(path.extension().c_str(),preset_format::packageExtension)) throw E_INVALIDARG;
    if (published && !restoreDeletedHash.empty()) throw E_INVALIDARG;
    const auto scratch=makeStage()/L"import.hudpreset";
    std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(path)),profile_detail::ioPath(scratch));
    const auto manifest=[&] {
        ZipReader zip(profile_detail::ioPath(scratch));
        auto verified=readPresetArchiveManifest(zip);
        (void)validatePresetArchive(zip,verified);
        return verified;
    }();
    const auto id=manifest.at("id").get<std::string>();
    const auto revision=revisionField(manifest,"revision");
    if (published) {
        if (published->at("presetId").get_ref<const std::string&>()!=id || revisionField(*published,"revision")!=revision ||
            published->at("devRevision")!=manifest.at("devRevision") || published->at("hash")!=manifest.at("hash") ||
            fileHash(scratch)!=published->at("publication").at("archiveSha256").get_ref<const std::string&>())
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_CRC),L"검증된 공개 프리셋의 파일이나 개정이 일치하지 않습니다.",
                "invalid",Json::array(),"PUBLIC_PRESET_ARCHIVE_CHANGED"};
        checkMatchingContract(*published,manifest);
        requirePresetExecution(manifest);
        validatePublishedPresetDependencies(manifest,published->at("publicDependencies"));
    }
    const auto target=hudPackPath(id,revision);
    Json* entry=nullptr;
    for (auto& candidate:catalog["presets"]) if (candidate.at("id")==id) {entry=&candidate;break;}
    const auto headRevision=entry?revisionField(*entry,"latestRevision"):0;
    // A retired head has no selectable package. Compare versions only
    // among readable presets, even if an older format used a higher number.
    const bool comparableHead=entry && supportedPresetHead(*entry);
    bool promotesHead=!comparableHead || revision>=headRevision;
    if (published && comparableHead) {
        const auto& revisions=entry->at("revisions");
        const auto head=std::ranges::find_if(revisions,[&](const Json& row){return revisionField(row,"revision")==headRevision;});
        if (head!=revisions.end() && head->contains("publication"))
            promotesHead=content::compareSemVer(published->at("publication").at("packageVersion").get_ref<const std::string&>(),
                head->at("publication").at("packageVersion").get_ref<const std::string&>())>=0;
    }
    const auto restoreThumbnail=[&] {
        if (!manifest.contains("thumbnail") || !promotesHead) return;
        const auto thumbnail=preset_thumbnail::path(root,id);
        profile_detail::ordinaryPath(root,thumbnail);
        if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(thumbnail)))) return;
        ZipReader zip(profile_detail::ioPath(scratch));
        auto preview=zip.read(preset_thumbnail::member,preset_thumbnail::byteLimit);
        profile_detail::write(profileWritePath(thumbnail,true),preview);
    };
    const bool deleted=entry && entry->value("deleted",false);
    if (deleted && restoreDeletedHash.empty() && !published) throw E_ACCESSDENIED;
    if (!restoreDeletedHash.empty()) {
        if (!deleted || revisionField(*entry,"latestRevision")!=revision ||
            !mutableDevelopmentHead(revision,*entry) || !mutableDevelopmentHead(revision,manifest))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto& revisions=entry->at("revisions");
        if (std::none_of(revisions.begin(),revisions.end(),[&](const Json& saved) {
            return revisionField(saved,"revision")==revision && saved.at("hash")==restoreDeletedHash;
        })) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    const auto existingPath=profileReadPath(target);
    const auto existing=profile_detail::ioPath(existingPath);
    const bool replace=std::filesystem::is_regular_file(existing);
    if (replace && deleted && !published) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    auto writeArchive=!replace;
    if (published) {
        if (std::filesystem::exists(existing)) {
            profile_detail::ordinaryPath(root,profile_detail::normalized(existingPath));
            if (!replace || fileHash(target)!=published->at("publication").at("archiveSha256").get_ref<const std::string&>())
                throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),
                    L"같은 프리셋 개정에 검증된 공개 파일과 다른 로컬 파일이 있습니다.",
                    "conflict",Json::array(),"PUBLIC_PRESET_LOCAL_CONFLICT"};
        }
        if (entry) for (const auto& saved:entry->at("revisions")) if (revisionField(saved,"revision")==revision) {
            if (saved.at("hash")!=manifest.at("hash") ||
                content::toJson(contentContract(saved))!=content::toJson(contentContract(manifest)) ||
                (saved.contains("publication") && (saved.at("publication")!=published->at("publication") ||
                    saved.at("publicDependencies")!=published->at("publicDependencies"))))
                throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),
                    L"이 프리셋 개정의 기존 등록 정보가 검증된 공개 파일과 다릅니다.",
                    "conflict",Json::array(),"PUBLIC_PRESET_VERSION_CONFLICT"};
            if (replace && !deleted && saved.contains("publication") && (!promotesHead || revision==headRevision)) {
                restoreThumbnail();
                return false;
            }
            break;
        }
    } else if (replace) {
        ZipReader previousZip(existing);
        const auto previousManifest=Json::parse(previousZip.read("manifest.json"));
        if (previousManifest.at("id")!=id || previousManifest.at("devRevision")!=manifest.at("devRevision"))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto same=previousManifest.at("hash")==manifest.at("hash");
        writeArchive=!same;
        if (same) {
            try {
                const auto verified=readPresetArchiveManifest(previousZip);
                (void)validatePresetArchive(previousZip,verified);
            } catch (HRESULT code) {
                if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
                writeArchive=true;
            } catch (const Json::exception&) {writeArchive=true;}
            if (!writeArchive && entry)
                for (const auto& saved:entry->at("revisions")) if (revisionField(saved,"revision")==revision &&
                    saved.at("hash")==manifest.at("hash")) {
                    restoreThumbnail();
                    return false;
                }
        }
        if (writeArchive && (!preset_format::isPackageManifest(previousManifest.value("format",std::string{}),exactVersion(previousManifest)) ||
            !canReplaceDevelopmentArtifact(revision,manifest) || !canReplaceDevelopmentArtifact(revision,previousManifest)))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    restoreThumbnail();
    if (writeArchive) {
        const auto destination=profileWritePath(target,!replace);
        profile_detail::move(scratch,destination,replace);
    }
    auto descriptor=publicPresetDescriptor(manifest,target);
    if (published) {
        descriptor["publication"]=published->at("publication");
        descriptor["publicDependencies"]=published->at("publicDependencies");
    }
    if (entry) {
        auto& revisions=entry->at("revisions");
        const auto found=std::find_if(revisions.begin(),revisions.end(),[&](const Json& item){return revisionField(item,"revision")==revision;});
        if (found==revisions.end()) revisions.push_back(descriptor);
        else *found=descriptor;
        if (promotesHead) {
            const auto favorited=entry->value("favorite",false);
            auto all=std::move(revisions);
            *entry=publicPresetCatalogEntry(manifest,descriptor);
            (*entry)["revisions"]=std::move(all);
            (*entry)["favorite"]=favorited;
        }
        if (published) (*entry)["deleted"]=false;
    } else catalog["presets"].push_back(publicPresetCatalogEntry(manifest,descriptor));
    saveCatalog();
    return true;
}

bool LibraryManager::Impl::importPublicPresetSource(const Path& directory,const std::string& restoreDeletedHash) {
    if (!directory.is_absolute()) throw E_INVALIDARG;
    const auto manifest=readJson(directory/L"manifest.json");
    if (!preset_format::isPackageManifest(manifest.value("format",std::string{}),exactVersion(manifest))) throw E_INVALIDARG;
    validatePresetStructure(manifest);
    const auto stage=makeStage()/(std::wstring(L"source")+preset_format::packageExtension);
    {
        ZipWriter zip(profile_detail::ioPath(stage));
        zip.addFile("manifest.json",profile_detail::ioPath(directory/L"manifest.json"));
        if (manifest.contains("settings")) zip.addFile("settings.json",profile_detail::ioPath(directory/L"settings.json"));
        if (manifest.contains("thumbnail"))
            zip.addFile(preset_thumbnail::member,profile_detail::ioPath(directory/L"thumbnail.png"));
        if (const auto items=manifest.find("objectLibrary");items!=manifest.end()) {
            for (const auto& item:*items) if (item.contains("previewHash")) {
                const auto member=presetLibraryPreview(item);
                zip.addFile(member,profile_detail::ioPath(directory/pathValue(member)));
            }
        }
        for (const auto& resource:presetArchiveResources(manifest)) {
            const auto relative=resource.at("path").get<std::string>();
            zip.addFile(relative,profile_detail::ioPath(directory/pathValue(relative)));
        }
        zip.finish();
    }
    return importHudPackZip(stage,restoreDeletedHash);
}
