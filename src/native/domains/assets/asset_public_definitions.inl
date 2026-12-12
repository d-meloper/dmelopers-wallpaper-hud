// Included by asset_library.cpp after the portable scene and control codecs.
inline constexpr const char* assetEditModeCapability="asset-public-definitions";
inline constexpr const char* assetPublicDefinitionsKey="assetPublicDefinitions";
inline constexpr const char* retiredPlacementDefinitionHashesKey="retiredPlacementDefinitionHashes";

struct AssetPublicDefinition {
    SavedObject object;
    std::string hash;
    std::optional<ObjectId> sourceObjectId;
    std::vector<ObjectId> requiredObjects;
    Json controls;
    std::optional<edit_mode::ObjectGroupPrefab> objectGroup;
};

const Json* assetEditModeDeclaration(const Json& descriptors) {
    const Json* declaration=nullptr;
    for (const auto& descriptor:descriptors) if (descriptor.contains("editMode")) {
        if (declaration) throw E_INVALIDARG;
        declaration=&descriptor.at("editMode");
    }
    return declaration;
}

const Json* assetPreviousPrefabIds(const Json& manifest) {
    const auto scripts=manifest.find("assetScripts");
    if (scripts==manifest.end()) return nullptr;
    const auto* declaration=assetEditModeDeclaration(*scripts);
    if (!declaration) return nullptr;
    const auto aliases=declaration->find("previousPrefabIds");
    return aliases==declaration->end()?nullptr:&*aliases;
}

// Exact historical package pins are checked against their original JSON. Drop
// the retired command only from the menu model and freshly authored output.
void normalizeAssetMenuActions(Json& declaration) {
    constexpr auto retiredAction="development-mode";
    for (const auto* name:{"emptyMenu","objectMenu"}) {
        auto& menu=declaration.at(name);
        if (!menu.is_array()) throw E_INVALIDARG;
        const auto retired=std::find(menu.begin(),menu.end(),retiredAction);
        if (retired==menu.end()) continue;
        if (std::find(std::next(retired),menu.end(),retiredAction)!=menu.end()) throw E_INVALIDARG;
        bool previousSeparator=true;
        for (const auto& action:menu) {
            const bool separator=action=="separator";
            if (previousSeparator && separator) throw E_INVALIDARG;
            previousSeparator=separator;
        }
        if (previousSeparator) throw E_INVALIDARG;
        auto remaining=menu.erase(retired);
        if (remaining!=menu.begin() && *std::prev(remaining)=="separator" &&
            (remaining==menu.end() || *remaining=="separator")) menu.erase(std::prev(remaining));
        else if (remaining==menu.begin() && remaining!=menu.end() && *remaining=="separator")
            menu.erase(remaining);
    }
}

edit_mode::Declaration parseAssetMenuDeclaration(const Json& declaration) {
    auto value=declaration;
    value.erase("publicObjects");
    value.erase("retainedDefinitions");
    value.erase("prefabControls");
    value.erase("previousPrefabIds");
    normalizeAssetMenuActions(value);
    return edit_mode::parseDeclaration(value);
}

void declareAuthoredPublicObjects(const ProbeState& scene,Json& descriptors) {
    auto owner=std::find_if(descriptors.begin(),descriptors.end(),
        [](const Json& descriptor){return descriptor.contains("editMode");});
    if (owner==descriptors.end()) {
        if (std::none_of(scene.objects.begin(),scene.objects.end(),
            [](const SavedObject& object){return directEditExposure(object);})) return;
        owner=descriptors.begin();
        if (owner==descriptors.end()) throw E_INVALIDARG;
        (*owner)["editMode"]={{"version",1},{"emptyMenu",Json::array()},{"objectMenu",Json::array()},
            {"anchors",Json::array()},{"prefabs",Json::array()}};
    }
    auto& declaration=owner->at("editMode");
    if (!declaration.contains("publicObjects")) declaration["publicObjects"]=Json::array();
    auto& entries=declaration.at("publicObjects");
    std::set<ObjectId> exposed;
    for (const auto& entry:entries) exposed.insert(stateUnsigned(entry.at("objectId")));
    for (const auto& object:scene.objects)
        if (directEditExposure(object) && exposed.insert(object.id).second)
            entries.push_back({{"objectId",object.id},{"prefabId","object-"+std::to_string(object.id)}});
}

bool isPrefabDigest(std::string_view value) {
    return value.size()==64 && std::all_of(value.begin(),value.end(),[](char c) {
        return (c>='0' && c<='9') || (c>='a' && c<='f');
    });
}

std::vector<ObjectId> definitionDependencies(const SavedObject& object) {
    std::set<ObjectId> dependencies;
    const auto add=[&](ObjectId id){if (id && id!=object.id) dependencies.insert(id);};
    if (object.basic.clickAction && isObjectAction(*object.basic.clickAction)) {
        const auto target=parseObjectAction(object.basic.clickAction->path);
        if (target && target->id!=UINT64_MAX && target->id!=object.id) dependencies.insert(target->id);
    }
    if (object.basic.childSize) add(object.basic.childSize->childId);
    if (object.custom.slot && object.custom.slot->itemSizeLink) add(object.custom.slot->itemSizeLink->itemId);
    if (object.basic.hoverSend) for (const auto id:object.basic.hoverSend->targetIds) add(id);
    if (object.custom.item && object.custom.item->tooltip) {
        add(object.custom.item->tooltip->displayObjectId);
        add(object.custom.item->tooltip->textObjectId);
    }
    if (object.custom.slotPresentation && object.custom.slotPresentation->sourceEnabled &&
        object.custom.slotPresentation->sourceGroupId) add(*object.custom.slotPresentation->sourceGroupId);
    if (object.custom.objectGroup && object.custom.objectGroup->hasAuthoredCells()) {
        add(object.custom.objectGroup->templateId);
        for (const auto& [_,id]:object.custom.objectGroup->cells) add(id);
    }
    if (object.custom.indicatorBar) for (const auto& cell:object.custom.indicatorBar->cells) {
        add(cell.cellId);add(cell.emptyImageId);add(cell.filledImageId);
    }
    return {dependencies.begin(),dependencies.end()};
}

std::vector<std::pair<std::string,std::string>> definitionResources(const SavedObject& object) {
    std::vector<std::pair<std::string,std::string>> result;
    const auto add=[&](const std::wstring& path,const char* kind) {
        if (!path.empty()) result.emplace_back(narrow(path),kind);
    };
    if (object.basic.image) add(object.basic.image->path,"image");
    if (object.basic.text) add(object.basic.text->font.path,"font");
    if (object.basic.audioPlayback) add(object.basic.audioPlayback->path,"audio");
    if (object.custom.indicatorBar) add(object.custom.indicatorBar->emptyImagePath,"image");
    return result;
}

std::string definitionResourceDigest(const Json& manifest,const std::string& path,std::string_view kind) {
    if (!safePackageName(path) || !path.starts_with("resources/")) throw E_INVALIDARG;
    const auto& entries=manifest.at("resources");
    const auto found=std::find_if(entries.begin(),entries.end(),[&](const Json& entry) {
        return entry.at("path")==path && entry.at("kind").get_ref<const std::string&>()==kind;
    });
    if (found==entries.end()) throw E_INVALIDARG;
    const auto digest=found->at("sha256").get<std::string>();
    if (!isPrefabDigest(digest)) throw E_INVALIDARG;
    return digest;
}

Json definitionResourceDigests(const SavedObject& object,const Json& manifest) {
    Json resources=Json::object();
    for (const auto& [path,kind]:definitionResources(object))
        resources[path]=definitionResourceDigest(manifest,path,kind);
    return resources;
}

struct PublicDefinitionContext {
    const ProbeState& scene;
    const Json& manifest;
    const std::map<ObjectId,const Json*>& sourceObjects;
    const Json* legacyPlacements{};
    std::map<ObjectId,const SavedObject*> objects;
    std::map<ObjectId,ObjectId> parents;
    std::map<ObjectId,std::vector<ObjectId>> children;
    std::set<ObjectId> publicObjects;
    mutable std::map<ObjectId,std::string> helperHashes;
};

void usePublishedExposureIdentity(Json& object) {
    auto& basic=object.at("components").at("basic");
    const auto exposure=basic.find(componentJsonKey(ComponentType::EditExposure));
    // Keep the established hash bytes for the enabled exposure marker.
    // This value is a hash projection, not a component declaration.
    if (exposure!=basic.end() && exposure->is_object() && exposure->empty())
        *exposure=Json{{"ignoreSelection",false}};
}

// Older packages remain immutable. Reconstruct only their retired fields
// for exact prefab fingerprint checks, never for scene placement.
void restoreRetiredDefinitionIdentity(Json& target,const Json* source) {
    const Json::json_pointer keep("/transform/keepOnScreen"),tooltip("/components/custom/item/tooltip"),
        tooltipFit("/components/custom/item/tooltip/keepOnScreen"),
        defaults("/components/custom/objectGroup/publicPrefab/appliedDefaults");
    if (source && source->contains(keep)) target[keep]=source->at(keep).get<bool>();
    if (target.contains(tooltip))
        target[tooltipFit]=source && source->contains(tooltipFit)?source->at(tooltipFit).get<bool>():true;
    if (source && source->contains(defaults) && target.contains(defaults)) {
        auto& current=target.at(defaults);
        const auto& previous=source->at(defaults);
        if (current.size()!=previous.size()) throw E_INVALIDARG;
        for (std::size_t i=0;i<current.size();++i)
            for (const auto* key:{"member","item"}) if (current.at(i).at(key).is_object())
                restoreRetiredDefinitionIdentity(current.at(i).at(key),&previous.at(i).at(key));
    }
}

Json definitionObjectJson(const PublicDefinitionContext& context,const SavedObject& object,
    const Json* legacyObject=nullptr) {
    auto value=objectJson(object);
    if (!context.legacyPlacements && !legacyObject) return value;
    if (legacyObject) {
        restoreRetiredDefinitionIdentity(value,legacyObject);
        return value;
    }
    const auto source=context.sourceObjects.find(object.id);
    restoreRetiredDefinitionIdentity(value,source==context.sourceObjects.end()?nullptr:source->second);
    const auto placement=context.legacyPlacements->find(std::to_string(object.id));
    value.at("transform")["keepOnScreen"]=placement!=context.legacyPlacements->end()?
        placement->value("keepOnScreen",true):true;
    return value;
}

Json definitionEffectSemantics(const PublicDefinitionContext& context,const SavedObject& object) {
    Json result=Json::object();
    if (object.basic.particlePlayback) {
        const auto& id=object.basic.particlePlayback->particleId;
        const auto& scene=context.scene;
        result["particleClick"]=std::any_of(scene.eventBindings.begin(),scene.eventBindings.end(),
            [&](const auto& binding){return binding.objectId==object.id && binding.event==PlaybackEvent::Click;});
        if (std::ranges::find(scene.eventBindings,ParticleEventBinding{object.id,PlaybackEvent::DetailSceneOpen})!=scene.eventBindings.end())
            result["particleDetailSceneOpen"]=true;
        if (!id.empty()) {
            const auto found=std::find_if(scene.particleDefinitions.begin(),scene.particleDefinitions.end(),
                [&](const auto& definition){return definition.id==id;});
            if (found==scene.particleDefinitions.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            result["particle"]=assetParticleDefinitionJson(*found,false);
            if (!found->config.imagePath.empty())
                result["particleImageHash"]=definitionResourceDigest(context.manifest,narrow(found->config.imagePath),"image");
        }
    }
    if (object.basic.audioPlayback) {
        const auto& id=object.basic.audioPlayback->playlistId;
        const auto& audio=context.scene.audio;
        result["audioClick"]=std::any_of(audio.events.begin(),audio.events.end(),
            [&](const auto& binding){return binding.objectId==object.id && binding.event==PlaybackEvent::Click;});
        if (std::ranges::find(audio.events,AudioEventBinding{object.id,PlaybackEvent::DetailSceneOpen})!=audio.events.end())
            result["audioDetailSceneOpen"]=true;
        if (!id.empty()) {
            const auto found=std::find_if(audio.playlists.begin(),audio.playlists.end(),
                [&](const auto& playlist){return playlist.id==id;});
            if (found==audio.playlists.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            result["audio"]=audioPlaylistJson(*found,false);
            result["trackHashes"]=Json::array();
            for (const auto& track:found->tracks)
                result["trackHashes"].push_back(definitionResourceDigest(context.manifest,narrow(track),"audio"));
        }
    }
    if (object.basic.image && !object.basic.image->path.empty()) {
        const auto found=context.scene.imageVisuals.find(imageVisualIdentity(object.basic.image->path));
        if (found!=context.scene.imageVisuals.end()) result["imageVisual"]={
            {"offsetX",found->second.offsetX},{"offsetY",found->second.offsetY},{"scale",found->second.scale}};
    }
    return result;
}

std::optional<std::string> definitionAuxiliaryHash(const PublicDefinitionContext& context,
    const SavedObject& object,bool existing) {
    Json payload=definitionEffectSemantics(context,object);
    if (existing) {
        std::set<ObjectId> helpers,expand;
        const auto add=[&](ObjectId id) {
            if (id!=object.id && !context.publicObjects.contains(id) && helpers.insert(id).second) expand.insert(id);
        };
        const auto addChildren=[&](ObjectId id) {
            if (const auto found=context.children.find(id);found!=context.children.end())
                for (const auto child:found->second) add(child);
        };
        for (const auto id:definitionDependencies(object)) add(id);
        addChildren(object.id);
        while (!expand.empty()) {
            const auto id=*expand.begin();expand.erase(expand.begin());
            const auto found=context.objects.find(id);
            if (found==context.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            for (const auto related:definitionDependencies(*found->second)) add(related);
            addChildren(id);
        }
        auto ancestor=context.parents.find(object.id);
        while (ancestor!=context.parents.end() && !context.publicObjects.contains(ancestor->second)) {
            helpers.insert(ancestor->second);
            ancestor=context.parents.find(ancestor->second);
        }
        for (const auto id:helpers) {
            if (!context.helperHashes.contains(id)) {
                const auto& helper=*context.objects.at(id);
                auto declaration=definitionObjectJson(context,helper);
                // A helper's marquee coverage belongs to editing the installed
                // scene. It does not change the public prefab's helper identity.
                declaration.at("transform").erase("blockEditInput");
                usePublishedExposureIdentity(declaration);
                const Json body={{"object",std::move(declaration)},{"resources",definitionResourceDigests(helper,context.manifest)},
                    {"effects",definitionEffectSemantics(context,helper)}};
                context.helperHashes.emplace(id,textHash(body.dump()));
            }
            Json row={{"id",id},{"hash",context.helperHashes.at(id)}};
            if (const auto parent=context.parents.find(id);parent!=context.parents.end()) row["parent"]=parent->second;
            payload["helpers"].push_back(std::move(row));
        }
    }
    if (payload.empty()) return {};
    return textHash(payload.dump());
}

Json publicDefinitionControls(const SavedObject& object,const Json& descriptors,bool existing) {
    Json controls=Json::array();
    std::set<std::string> fields;
    if (existing) for (const auto& descriptor:descriptors) for (const auto& control:descriptor.at("userControls")) {
        if (stateUnsigned(control.at("target").at("objectId"))!=object.id) continue;
        const auto field=control.at("field").get<std::string>();
        if (fields.insert(field).second) controls.push_back(control);
    }
    if (object.custom.objectGroup && object.custom.objectGroup->fixedCells) return controls;
    for (const auto& control:asset_script::assetComponentControls(descriptors)) {
        const auto component=control.at("component").get<std::string>();
        const auto field=control.at("field").get<std::string>();
        const auto type=std::find_if(componentDescriptors.begin(),componentDescriptors.end(),
            [&](const auto& descriptor){return component==descriptor.commandKey;});
        if (type==componentDescriptors.end() || !hasComponent(object,type->type) || !fields.insert(field).second) continue;
        auto copy=control;copy.erase("component");copy["componentTemplate"]=true;
        controls.push_back(std::move(copy));
    }
    return controls;
}

std::string publicDefinitionHash(Json payload) {
    if (auto object=payload.find("object"); object!=payload.end()) {
        object->at("transform").erase("blockEditInput");
        usePublishedExposureIdentity(*object);
    }
    payload.erase("sourceRevision");
    payload.erase("prefabId");
    payload.erase("hash");
    return textHash(payload.dump());
}

void compactRetainedPublicDefinitions(Json& descriptors) {
    for (auto& descriptor:descriptors) if (descriptor.contains("editMode")) {
        auto& declaration=descriptor.at("editMode");
        if (!declaration.contains("retainedDefinitions")) continue;
        auto& retained=declaration.at("retainedDefinitions");
        if (!retained.is_array()) throw E_INVALIDARG;
        std::set<std::string> payloads;
        for (auto& record:retained) if (record.contains("object")) {
            const auto hash=record.at("hash").get<std::string>();
            if (!isPrefabDigest(hash) || publicDefinitionHash(record)!=hash)
                throw HRESULT_FROM_WIN32(ERROR_CRC);
            if (!payloads.insert(hash).second) {
                Json alias={{"sourceRevision",record.at("sourceRevision")},
                    {"prefabId",record.at("prefabId")},{"hash",hash}};
                record=std::move(alias);
            }
        }
    }
}

Json makePublicDefinition(unsigned revision,const std::string& id,const SavedObject& object,
    bool existing,Json controls,const PublicDefinitionContext& context,
    const edit_mode::ObjectGroupPrefab* group=nullptr,const Json* legacyObject=nullptr) {
    Json record={{"sourceRevision",revision},{"prefabId",id},{"object",definitionObjectJson(context,object,legacyObject)},
        {"requiredObjects",definitionDependencies(object)},{"controls",std::move(controls)},
        {"resources",definitionResourceDigests(object,context.manifest)}};
    if (existing) record["sourceObjectId"]=object.id;
    if (group) {
        if (!object.custom.objectGroup || (existing && !object.custom.objectGroup->publicPrefab)) throw E_INVALIDARG;
        record["objectGroup"]={{"prefabs",group->prefabs},{"defaultPrefab",group->defaultPrefab}};
    }
    if (const auto auxiliary=definitionAuxiliaryHash(context,object,existing)) record["auxiliaryHash"]=*auxiliary;
    record["hash"]=publicDefinitionHash(record);
    return record;
}

bool validRetainedPublicRevision(unsigned revision,const Json& record,const PublicDefinitionContext& context) {
    const auto current=revisionField(context.manifest,"revision");
    return revision<current || (revision==current && record.contains("sourceObjectId") &&
        context.publicObjects.contains(stateUnsigned(record.at("sourceObjectId"))));
}

void validateRetainedPublicDefinition(const Json& record,const PublicDefinitionContext& context) {
    if (!record.is_object() || record.size()!=7u+unsigned(record.contains("sourceObjectId"))+
        unsigned(record.contains("auxiliaryHash"))+unsigned(record.contains("objectGroup"))) throw E_INVALIDARG;
    const auto revision=revisionField(record,"sourceRevision");
    if (!validRetainedPublicRevision(revision,record,context) || !safeId(record.at("prefabId").get<std::string>())) throw E_INVALIDARG;
    const auto object=jsonObject(record.at("object"));
    if (!validTransform(object.transform) || !object.transform.monitorId.empty() ||
        (record.contains("sourceObjectId") && stateUnsigned(record.at("sourceObjectId"))!=object.id) ||
        !record.at("controls").is_array() || record.at("controls").size()>asset_script::maxControls) throw E_INVALIDARG;
    std::set<std::string> fields;
    for (const auto& control:record.at("controls")) {
        const auto field=control.at("field").get<std::string>();
        const auto* contract=userEditField(field);
        if (!contract || control.at("kind")!=contract->kind || !fields.insert(field).second) throw E_INVALIDARG;
    }
    const auto group=record.contains("objectGroup")?
        std::optional{edit_mode::detail::parseObjectGroupPrefab(record.at("objectGroup"))}:std::nullopt;
    const auto* legacyObject=context.legacyPlacements?&record.at("object"):nullptr;
    const auto canonical=makePublicDefinition(revision,record.at("prefabId").get<std::string>(),object,
        record.contains("sourceObjectId"),record.at("controls"),context,group?&*group:nullptr,legacyObject);
    if (record!=canonical) throw HRESULT_FROM_WIN32(ERROR_CRC);
}

void applyPrefabControls(Json& controls,const Json& declared,const SavedObject& object) {
    auto checked=userEditCheckedComponentControls(declared,true);
    for (auto& control:checked) {
        const auto& component=control.at("component").get_ref<const std::string&>();
        const auto type=std::find_if(componentDescriptors.begin(),componentDescriptors.end(),
            [&](const auto& descriptor){return component==descriptor.commandKey;});
        if (type==componentDescriptors.end() || !hasComponent(object,type->type)) throw E_INVALIDARG;
        const auto& field=control.at("field");
        controls.erase(std::remove_if(controls.begin(),controls.end(),
            [&](const Json& previous){return previous.at("field")==field;}),controls.end());
        control.erase("component");control["componentTemplate"]=true;
        controls.push_back(std::move(control));
    }
}

std::map<ObjectId,const edit_mode::PrefabDefinition*> assetAuthoredPrefabRecipes(const ProbeState& scene,
    const edit_mode::Declaration& menus) {
    std::map<ObjectId,const edit_mode::PrefabDefinition*> recipes;
    const auto bind=[&](ObjectId id,const edit_mode::PrefabDefinition& prefab) {
        const auto [entry,inserted]=recipes.emplace(id,&prefab);
        if (!inserted && entry->second!=&prefab) throw E_INVALIDARG;
    };
    if (std::ranges::any_of(menus.prefabs,[](const auto& prefab){return !prefab.authoredSlotIds().empty();})) {
        std::set<ObjectId> slots;
        for (const auto& object:scene.objects)
            if (object.custom.slot && object.componentEnabled(ComponentType::Slot)) slots.insert(object.id);
        for (const auto& prefab:menus.prefabs) for (const auto id:prefab.authoredSlotIds()) {
            if (!slots.contains(id)) throw E_INVALIDARG;
            bind(id,prefab);
        }
    }

    const auto groupRecipe=std::ranges::find_if(menus.prefabs,[](const auto& prefab){return prefab.objectGroup.has_value();});
    for (const auto& object:scene.objects) {
        if (!object.custom.objectGroup || !object.custom.objectGroup->publicPrefab) continue;
        const auto& group=*object.custom.objectGroup;
        const auto& prefabId=group.publicPrefab->prefabId;
        if (groupRecipe==menus.prefabs.end() || std::ranges::find(groupRecipe->objectGroup->prefabs,prefabId)==
            groupRecipe->objectGroup->prefabs.end()) throw E_INVALIDARG;
        const auto member=std::ranges::find(menus.prefabs,prefabId,&edit_mode::PrefabDefinition::id);
        if (member==menus.prefabs.end()) throw E_INVALIDARG;
        bind(object.id,*groupRecipe);
        bind(group.templateId,*member);
        for (const auto& [_,id]:group.cells) bind(id,*member);
    }
    return recipes;
}

Json compilePublicAssetDefinitions(const ProbeState& scene,const Json& descriptors,const Json& manifest,
    const std::map<ObjectId,const Json*>& sourceObjects,const Json* legacyPlacements,Json& retiredPlacementHashes) {
    Json definitions=Json::array();
    const auto* declaration=assetEditModeDeclaration(descriptors);
    if (!declaration) return definitions;
    if (!declaration->is_object() || stateUnsigned(declaration->at("version"))!=1) throw E_INVALIDARG;
    const auto revision=revisionField(manifest,"revision");
    PublicDefinitionContext context{scene,manifest,sourceObjects,legacyPlacements};
    for (const auto& object:scene.objects) context.objects.emplace(object.id,&object);
    for (const auto& link:scene.links) {
        context.parents.emplace(link.child,link.parent);
        context.children[link.parent].push_back(link.child);
    }
    const auto menus=parseAssetMenuDeclaration(*declaration);
    for (const auto anchor:menus.anchors) if (!context.objects.contains(anchor)) throw E_INVALIDARG;
    for (const auto& targets:{menus.desktopItemTooltip,menus.detailSceneItemTooltip}) if (targets) {
        const auto display=context.objects.find(targets->display),text=context.objects.find(targets->text);
        if (display==context.objects.end() || text==context.objects.end() || !text->second->basic.text ||
            !text->second->componentEnabled(ComponentType::Text)) throw E_INVALIDARG;
        auto current=targets->text;
        while (current!=targets->display && context.parents.contains(current)) current=context.parents.at(current);
        if (current!=targets->display) throw E_INVALIDARG;
    }
    const auto prefabControls=declaration->value("prefabControls",Json::object());
    if (!prefabControls.is_object() || prefabControls.size()>menus.prefabs.size()) throw E_INVALIDARG;
    for (const auto& [key,_]:prefabControls.items())
        if (std::ranges::find(menus.prefabs,key,&edit_mode::PrefabDefinition::id)==menus.prefabs.end()) throw E_INVALIDARG;
    const auto authoredRecipes=assetAuthoredPrefabRecipes(scene,menus);
    std::set<std::pair<unsigned,std::string>> identities;
    std::map<std::string,std::size_t> payloads;
    const auto append=[&](Json record) {
        if (definitions.size()>=stateLimits::objects ||
            !identities.emplace(revisionField(record,"sourceRevision"),record.at("prefabId").get<std::string>()).second)
            throw E_INVALIDARG;
        for (const auto& target:record.at("requiredObjects")) {
            if (!context.objects.contains(stateUnsigned(target))) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }
        payloads.emplace(record.at("hash").get<std::string>(),definitions.size());
        definitions.push_back(std::move(record));
    };
    if (declaration->contains("publicObjects")) {
        const auto& publicObjects=declaration->at("publicObjects");
        if (!publicObjects.is_array() || publicObjects.size()>context.objects.size()) throw E_INVALIDARG;
        for (const auto& item:publicObjects) {
            if (!item.is_object() || item.size()!=2) throw E_INVALIDARG;
            const auto id=stateUnsigned(item.at("objectId"));
            const auto& prefabId=item.at("prefabId").get_ref<const std::string&>();
            if (!safeId(prefabId) || !context.publicObjects.insert(id).second || !context.objects.contains(id)) throw E_INVALIDARG;
        }
        for (const auto& item:publicObjects) {
            const auto& object=*context.objects.at(stateUnsigned(item.at("objectId")));
            auto controls=publicDefinitionControls(object,descriptors,true);
            const auto inherited=authoredRecipes.find(object.id);
            const edit_mode::ObjectGroupPrefab* group=nullptr;
            if (inherited!=authoredRecipes.end()) {
                const auto& recipe=*inherited->second;
                if (prefabControls.contains(recipe.id)) applyPrefabControls(controls,prefabControls.at(recipe.id),object);
                if (recipe.objectGroup) group=&*recipe.objectGroup;
            }
            append(makePublicDefinition(revision,item.at("prefabId").get<std::string>(),object,true,std::move(controls),context,group));
        }
    }
    const auto gallery=manifest.contains(asset_gallery::manifestField)?
        std::optional{asset_gallery::readPackage(manifest)}:std::nullopt;
    for (const auto& prefab:menus.prefabs) {
        const auto path=prefab.image?wide(prefab.image->path):std::wstring{};
        const asset_gallery::Defaults* skinGallery=nullptr;
        if (prefab.slotAppearance) {
            const auto target=context.objects.find(prefab.slotAppearance->hoverReceiver);
            if (target==context.objects.end() || !target->second->basic.hoverReceive ||
                !target->second->componentEnabled(ComponentType::HoverReceive) ||
                target->second->basic.hoverReceive->kind!=HoverReceiveKind::HoverDisplay ||
                target->second->basic.hoverReceive->mode!=HoverDisplayMode::FollowHoveredObject ||
                !gallery || !gallery->slotSkin(path)) throw E_INVALIDARG;
            for (const auto id:prefab.slotAppearance->authoredSlots) {
                const auto member=context.objects.find(id);
                if (member==context.objects.end() || !member->second->custom.slot ||
                    !member->second->componentEnabled(ComponentType::Slot)) throw E_INVALIDARG;
            }
            skinGallery=&*gallery;
        }
        // Recipe IDs are virtual until placed. Zero cannot alias an authored
        // positive ID used by a component reference.
        auto object=edit_mode::instantiatePrefab(prefab,prefab.slotAppearance?0:1,path,false,skinGallery);
        auto controls=publicDefinitionControls(object,descriptors,false);
        const auto& controlId=prefabControls.contains(prefab.id) || prefab.replacesPrefab.empty()?
            prefab.id:prefab.replacesPrefab;
        if (prefabControls.contains(controlId)) applyPrefabControls(controls,prefabControls.at(controlId),object);
        append(makePublicDefinition(revision,prefab.id,object,false,std::move(controls),context,
            prefab.objectGroup?&*prefab.objectGroup:nullptr));
    }
    if (const auto aliases=declaration->find("previousPrefabIds");aliases!=declaration->end()) {
        if (!aliases->is_object() || aliases->size()>stateLimits::objects) throw E_INVALIDARG;
        for (const auto& [previous,target]:aliases->items()) {
            if (!safeId(previous) || !target.is_string() || identities.contains({revision,previous}) ||
                !identities.contains({revision,target.get_ref<const std::string&>()})) throw E_INVALIDARG;
        }
    }
    if (declaration->contains("retainedDefinitions")) {
        const auto& retained=declaration->at("retainedDefinitions");
        if (!retained.is_array() || retained.size()>stateLimits::objects) throw E_INVALIDARG;
        for (const auto& record:retained) if (record.contains("object")) {
            validateRetainedPublicDefinition(record,context);
            append(record);
        }
        for (const auto& alias:retained) if (!alias.contains("object")) {
            if (!alias.is_object() || alias.size()!=3) throw E_INVALIDARG;
            const auto previous=revisionField(alias,"sourceRevision");
            const auto id=alias.at("prefabId").get<std::string>();
            const auto digest=alias.at("hash").get<std::string>();
            if (!safeId(id) || !isPrefabDigest(digest)) throw E_INVALIDARG;
            const auto payload=payloads.find(digest);
            if (payload==payloads.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            auto record=definitions.at(payload->second);
            if (!validRetainedPublicRevision(previous,record,context)) throw E_INVALIDARG;
            record["sourceRevision"]=previous;
            record["prefabId"]=id;
            append(std::move(record));
        }
    }
    if (context.legacyPlacements && mutableDevelopmentHead(revision,manifest)) {
        context.legacyPlacements=nullptr;
        context.helperHashes.clear();
        for (const auto& record:definitions) {
            auto normalized=record;
            const auto object=jsonObject(record.at("object"));
            normalized["object"]=objectJson(object);
            const auto auxiliary=definitionAuxiliaryHash(context,object,record.contains("sourceObjectId"));
            if (auxiliary) normalized["auxiliaryHash"]=*auxiliary;
            else normalized.erase("auxiliaryHash");
            auto& result=retiredPlacementHashes[record.at("hash").get_ref<const std::string&>()];
            result={{"hash",publicDefinitionHash(normalized)}};
            if (auxiliary) result["auxiliaryHash"]=*auxiliary;
        }
    }
    return definitions;
}

void normalizeRetainedPlacementDefinitions(Json& descriptors,const Json* previous) {
    if (!previous || !previous->contains(retiredPlacementDefinitionHashesKey)) return;
    const auto& hashes=previous->at(retiredPlacementDefinitionHashesKey);
    for (auto& descriptor:descriptors) {
        auto declaration=descriptor.find("editMode");
        if (declaration==descriptor.end() || !declaration->contains("retainedDefinitions")) continue;
        for (auto& record:declaration->at("retainedDefinitions")) {
            const auto hash=hashes.find(record.at("hash").get_ref<const std::string&>());
            if (hash==hashes.end()) continue;
            if (record.contains("object")) {
                discardRetiredPlacementFields(record.at("object"));
                if (hash->contains("auxiliaryHash")) record["auxiliaryHash"]=hash->at("auxiliaryHash");
                else record.erase("auxiliaryHash");
            }
            record["hash"]=hash->at("hash");
        }
    }
}

const Json* publicDefinitionRecord(const Json& manifest,const edit_mode::PrefabSource& source) {
    if (manifest.at("assetId")!=source.assetId || !manifest.contains(assetPublicDefinitionsKey)) return nullptr;
    const auto& definitions=manifest.at(assetPublicDefinitionsKey);
    const auto found=std::find_if(definitions.begin(),definitions.end(),[&](const Json& definition) {
        return definition.at("sourceRevision")==source.revision && definition.at("prefabId")==source.prefabId;
    });
    return found==definitions.end()?nullptr:&*found;
}

std::optional<AssetPublicDefinition> assetPublicDefinition(const ProbeState&,const Json& verifiedManifest,
    const edit_mode::PrefabSource& source) {
    const auto* record=publicDefinitionRecord(verifiedManifest,source);
    if (!record) return {};
    AssetPublicDefinition result{jsonObject(record->at("object")),record->at("hash").get<std::string>(),
        {},record->at("requiredObjects").get<std::vector<ObjectId>>(),record->at("controls"),{}};
    if (const auto group=record->find("objectGroup");group!=record->end())
        result.objectGroup=edit_mode::detail::parseObjectGroupPrefab(*group);
    if (record->contains("sourceObjectId")) result.sourceObjectId=stateUnsigned(record->at("sourceObjectId"));
    return result;
}

void requirePreservedPublicDefinitions(const Json& previous,const Json& candidate,
    const std::set<std::string>* retiredCurrentDefinitions=nullptr,Json* replacedCurrentDefinitions=nullptr) {
    if (!previous.contains(assetPublicDefinitionsKey)) return;
    const auto assetId=previous.at("assetId").get<std::string>();
    if (candidate.at("assetId")!=assetId) throw E_INVALIDARG;
    auto retired=retiredCurrentDefinitions?*retiredCurrentDefinitions:std::set<std::string>{};
    const auto placementHashes=previous.find(retiredPlacementDefinitionHashesKey);
    const bool placementMigration=placementHashes!=previous.end() &&
        !candidate.contains(retiredPlacementDefinitionHashesKey) &&
        mutableDevelopmentHead(revisionField(previous,"revision"),previous) &&
        mutableDevelopmentHead(revisionField(candidate,"revision"),candidate);
    if (!retired.empty() && (!mutableDevelopmentHead(revisionField(previous,"revision"),previous) ||
        !mutableDevelopmentHead(revisionField(candidate,"revision"),candidate))) throw E_ACCESSDENIED;
    for (const auto& old:previous.at(assetPublicDefinitionsKey)) {
        const edit_mode::PrefabSource source{assetId,revisionField(old,"sourceRevision"),old.at("prefabId").get<std::string>()};
        const auto* current=publicDefinitionRecord(candidate,source);
        if (source.revision==developmentContentRevision && retired.erase(source.prefabId)) {
            const auto object=jsonObject(old.at("object"));
            if (!object.custom.slot || !object.componentEnabled(ComponentType::Slot) || current)
                throw E_ACCESSDENIED;
            continue;
        }
        if (!current || current->at("hash")!=old.at("hash")) {
            if (placementMigration && current) {
                const auto proof=placementHashes->find(old.at("hash").get_ref<const std::string&>());
                if (proof!=placementHashes->end() && proof->at("hash")==current->at("hash")) continue;
            }
            if (!replacedCurrentDefinitions || source.revision!=developmentContentRevision)
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            replacedCurrentDefinitions->push_back({{"prefabId",source.prefabId},{"previousHash",old.at("hash")},
                {"replacementHash",current?current->at("hash"):Json(nullptr)}});
        }
    }
    if (!retired.empty()) throw E_ACCESSDENIED;
}
