// Included after the private scene/option adapters in asset_library.cpp.
struct AssetScriptBundle {
    ProbeState scene;
    Json descriptors=Json::array(),index=Json::array();
    Json publicDefinitions=Json::array();
    Json retiredPlacementHashes=Json::object();
    Json objectEditorLayouts;
};
constexpr auto assetDetailScenesKey=asset_script::detailScenesKey;

std::vector<ObjectId> assetDetailSceneContents(const Json& descriptors) {
    std::vector<ObjectId> result;
    std::set<ObjectId> declared;
    for (const auto& descriptor:descriptors) {
        const auto field=descriptor.find(assetDetailScenesKey);
        if (field==descriptor.end()) continue;
        if (!field->is_array() || field->empty() || field->size()>stateLimits::objects-result.size())
            throw E_INVALIDARG;
        const auto owned=asset_script::ids(descriptor.at("objectIds"));
        for (const auto& value:*field) {
            const auto id=stateUnsigned(value);
            if (!owned.contains(id) || !declared.insert(id).second) throw E_INVALIDARG;
            result.push_back(id);
        }
    }
    return result;
}

void validateAssetDetailScenes(const ProbeState& scene,const Json& descriptors) {
    const auto contents=assetDetailSceneContents(descriptors);
    if (contents.empty()) return;
    const std::set<ObjectId> contentIds(contents.begin(),contents.end());
    std::set<std::wstring> names;
    for (const auto& object:scene.objects) if (contentIds.contains(object.id) &&
        (!detail_scene::validName(object.name) || !names.insert(object.name).second)) throw E_INVALIDARG;
    if (names.size()!=contents.size() || std::ranges::any_of(scene.links,[&](const auto& link){
        return contentIds.contains(link.child);
    })) throw E_INVALIDARG;
}
const Json* objectEditorLayoutMember(const Json& manifest) {
    const auto found=manifest.find(editor_layouts::manifestKey);
    if (found==manifest.end()) return nullptr;
    if (!editor_layouts::hasOnly(*found,{"path","sha256"}) || found->size()!=2 ||
        found->at("path")!=editor_layouts::member ||
        !isPrefabDigest(found->at("sha256").get_ref<const std::string&>())) throw E_INVALIDARG;
    return &*found;
}
Json readObjectEditorLayoutFile(const Path& path) {
    const auto readable=profileReadPath(path);
    const auto attributes=GetFileAttributesW(profile_detail::ioPath(readable).c_str());
    if (attributes==INVALID_FILE_ATTRIBUTES ||
        (attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))) throw E_INVALIDARG;
    return editor_layouts::parse(readText(readable,editor_layouts::maxBytes));
}
void checkObjectEditorLayoutArchiveMember(const ZipReader& zip,const Json& manifest,const std::string& member) {
    if (bool(objectEditorLayoutMember(manifest))!=zip.contains(member)) throw E_INVALIDARG;
    if (zip.contains(member) && zip.entries().at(member).size>editor_layouts::maxBytes)
        throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
}
Json readObjectEditorLayouts(const Path& directory,const Json& manifest) {
    if (manifest.contains(editor_layouts::dataKey)) throw E_INVALIDARG;
    const auto path=directory/pathValue(editor_layouts::member);
    const auto* entry=objectEditorLayoutMember(manifest);
    const auto capabilities=contentContract(manifest).requirements.requiredCapabilities;
    const bool supported=std::ranges::find(capabilities,content::assetObjectEditorLayoutsCapability)!=capabilities.end();
    if (supported!=bool(entry)) throw E_INVALIDARG;
    for (const auto& resource:manifest.at("resources"))
        if (profile_detail::same(wide(resource.at("path").get<std::string>()),wide(editor_layouts::member))) throw E_INVALIDARG;
    if (!entry) {
        if (GetFileAttributesW(profile_detail::ioPath(path).c_str())!=INVALID_FILE_ATTRIBUTES) throw E_INVALIDARG;
        return nullptr;
    }
    auto document=readObjectEditorLayoutFile(path);
    if (textHash(document.dump())!=entry->at("sha256").get_ref<const std::string&>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
    return document;
}
bool objectEditorLayoutField(const std::string& key) { return userEditField(key)!=nullptr; }
void validateObjectEditorLayoutPrefabs(const Json& layouts,const Json& definitions,unsigned revision) {
    editor_layouts::validate(layouts,objectEditorLayoutField,[&](const std::string& id) {
        return std::ranges::any_of(definitions,[&](const auto& definition) {
            return definition.at("prefabId")==id && revisionField(definition,"sourceRevision")==revision;
        });
    });
}
void setObjectEditorLayoutRequirement(content::ContentContract& contract,bool declared) {
    auto& capabilities=contract.requirements.requiredCapabilities;
    std::erase(capabilities,content::assetObjectEditorLayoutsCapability);
    if (declared) capabilities.push_back(content::assetObjectEditorLayoutsCapability);
}
void validateAssetScriptInventory(const Path& directory,const Json& entries) {
    std::set<std::wstring> expected;
    for (const auto& entry:entries) if (!expected.insert(asset_script::pathKey(entry.at("path").get<std::string>())).second) throw E_INVALIDARG;
    if (std::filesystem::exists(profile_detail::ioPath(directory/L"objects.json"))) throw E_INVALIDARG;
    const auto scripts=directory/L"scripts";
    if (!std::filesystem::is_directory(profile_detail::ioPath(scripts))) throw E_INVALIDARG;
    const auto rootAttributes=GetFileAttributesW(profile_detail::ioPath(scripts).c_str());
    if (rootAttributes==INVALID_FILE_ATTRIBUTES || (rootAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) throw E_INVALIDARG;
    std::set<std::wstring> actual;
    for (const auto& file:std::filesystem::recursive_directory_iterator(profile_detail::ioPath(scripts))) {
        profileCancellationPoint();
        const auto attributes=GetFileAttributesW(file.path().c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES || (attributes&FILE_ATTRIBUTE_REPARSE_POINT)) throw E_INVALIDARG;
        if (file.is_directory()) continue;
        if (!file.is_regular_file()) throw E_INVALIDARG;
        const auto logical=profile_detail::normalized(file.path());
        const auto key=asset_script::pathKey(narrow(logical.lexically_relative(profile_detail::normalized(directory)).generic_wstring()));
        if (!expected.contains(key) || !actual.insert(key).second) throw E_INVALIDARG;
    }
    if (actual!=expected) throw E_INVALIDARG;
}
Json canonicalAssetScene(const ProbeState& scene) {
    auto value=sceneJson(scene);
    std::sort(value["objects"].begin(),value["objects"].end(),[](const Json& a,const Json& b){return stateUnsigned(a.at("id"))<stateUnsigned(b.at("id"));});
    std::sort(value["links"].begin(),value["links"].end(),[](const Json& a,const Json& b){
        return std::pair(stateUnsigned(a.at("parent")),stateUnsigned(a.at("child")))<std::pair(stateUnsigned(b.at("parent")),stateUnsigned(b.at("child")));
    });
    if (value.contains("audioPlaylists")) std::sort(value["audioPlaylists"].begin(),value["audioPlaylists"].end(),
        [](const Json& a,const Json& b) { return a.at("id").get<std::string>()<b.at("id").get<std::string>(); });
    if (value.contains("particleDefinitions")) std::sort(value["particleDefinitions"].begin(),value["particleDefinitions"].end(),
        [](const Json& a,const Json& b) { return a.at("id").get<std::string>()<b.at("id").get<std::string>(); });
    if (value.contains("eventBindings")) std::stable_sort(value["eventBindings"].begin(),value["eventBindings"].end(),
        [](const Json& a,const Json& b) {
            return std::pair(stateUnsigned(a.at("objectId")),std::string_view(a.at("event").get_ref<const std::string&>())) <
                std::pair(stateUnsigned(b.at("objectId")),std::string_view(b.at("event").get_ref<const std::string&>()));
        });
    return value;
}
bool sameAssetObjectOrder(const ProbeState& left,const ProbeState& right) {
    return left.objects.size()==right.objects.size() && std::equal(left.objects.begin(),left.objects.end(),right.objects.begin(),
        [](const SavedObject& a,const SavedObject& b){return a.id==b.id;});
}
Json assetObjectOrder(const ProbeState& scene) {
    Json result=Json::array();for (const auto& object:scene.objects) result.push_back(object.id);return result;
}
void applyAssetObjectOrder(ProbeState& scene,const Json& order,const std::set<ObjectId>& objects) {
    if (asset_script::ids(order)!=objects) throw E_INVALIDARG;
    std::map<ObjectId,std::size_t> indices;
    for (std::size_t index=0;index<scene.objects.size();++index) indices.emplace(scene.objects[index].id,index);
    std::vector<SavedObject> ordered;ordered.reserve(scene.objects.size());
    for (const auto& id:order) ordered.push_back(std::move(scene.objects.at(indices.at(id.get<ObjectId>()))));
    scene.objects=std::move(ordered);
}
void addAssetObjectOrderRequirement(content::ContentContract& contract) {
    auto& capabilities=contract.requirements.requiredCapabilities;
    if (std::find(capabilities.begin(),capabilities.end(),"asset-object-order")==capabilities.end())
        capabilities.push_back("asset-object-order");
}
void addAscrtRequirement(content::ContentContract& contract) {
    auto& capabilities=contract.requirements.requiredCapabilities;
    if (std::find(capabilities.begin(),capabilities.end(),asset_script::ascrtCapability)==capabilities.end())
        capabilities.push_back(asset_script::ascrtCapability);
}
void addUserControlsRequirement(content::ContentContract& contract) {
    auto& capabilities=contract.requirements.requiredCapabilities;
    if (std::find(capabilities.begin(),capabilities.end(),asset_script::userControlsCapability)==capabilities.end())
        capabilities.push_back(asset_script::userControlsCapability);
}
void addScriptOptionRequirements(content::ContentContract& contract,const Json& descriptors) {
    auto& capabilities=contract.requirements.requiredCapabilities;
    const auto add=[&](const char* capability) {
        if (std::find(capabilities.begin(),capabilities.end(),capability)==capabilities.end()) capabilities.push_back(capability);
    };
    for (const auto& descriptor:descriptors) {
        if (descriptor.contains(assetDetailScenesKey)) add(content::detailScenesCapability);
        if (descriptor.contains("objects")) for (const auto& object:descriptor.at("objects")) {
            if (object.at("transform").value("blockEditInput",false))
                add(content::editInputBlockingCapability);
            const auto& basic=object.at("components").at("basic");
            if (const auto launch=basic.find("clickAction");launch!=basic.end() &&
                launch->at("type")==static_cast<unsigned>(LaunchType::DetailScene)) add(content::detailScenesCapability);
            if (const auto exposure=basic.find("editExposure");exposure!=basic.end() && exposure->value("selectInSlot",false))
                add(content::directSlotItemEditSelectionCapability);
            const auto& custom=object.at("components").at("custom");
            if (const auto group=custom.find("objectGroup");group!=custom.end()) {
                if (group->value("fixedCells",false)) add(content::fixedObjectGroupCellsCapability);
                if (const auto hover=group->find("hoverLayout");hover!=group->end() && hover->value("grid",false)) {
                    add(content::slotHoverLayoutCapability);
                    add(content::slotGridHoverLayoutCapability);
                }
            }
        }
        if (const auto menu=descriptor.find("editMode");menu!=descriptor.end()) {
            add(assetEditModeCapability);
            if (menu->contains("specialActions")) add(content::assetSpecialActionsCapability);
            if (menu->contains("itemTooltipTargets")) add(content::assetItemTooltipTargetsCapability);
            if (edit_mode::usesSharedSlotItemPrefab(*menu)) add(content::sharedSlotItemPrefabCapability);
            const auto declaration=parseAssetMenuDeclaration(*menu);
            if (std::ranges::any_of(declaration.prefabs,[](const auto& prefab) {
                return prefab.image && prefab.image->shadow && !prefab.image->shadow->hasDefaultSettings();
            })) add("image-shadow");
            if (std::ranges::any_of(menu->at("prefabs"),[](const auto& prefab){return prefab.contains("authoredSlots");}))
                add(content::authoredSlotEditorBindingsCapability);
            const auto retained=menu->find("retainedDefinitions");
            if (std::ranges::any_of(declaration.prefabs,[](const auto& prefab){return prefab.objectGroup.has_value();}) ||
                (retained!=menu->end() && std::ranges::any_of(*retained,[](const auto& record){return record.contains("objectGroup");})))
                add(content::publicObjectGroupPrefabCapability);
        }
        if (!asset_common::options(descriptor).empty()) add(asset_script::commonOptionsCapability);
        if (!asset_script::componentControls(descriptor).empty()) add(asset_script::componentControlsCapability);
        for (const auto& control:descriptor.at("userControls")) {
            const auto field=control.value("field",std::string{});
            if (field=="item.name") add(asset_script::itemNameCapability);
            if (field.starts_with("item.tooltip.")) add(content::itemTooltipCapability);
            if (field.starts_with("hoverFeedback.")) add(content::hoverFeedbackCapability);
            if (field.starts_with("hoverFeedback.press") || field.starts_with("hoverFeedback.click")) add(content::mouseEmphasisPressCapability);
            if (field=="click.target") add(asset_script::launchTargetCapability);
            if (field=="image.offsetX" || field=="image.offsetY" || field=="image.scale") add(asset_script::sharedImageVisualCapability);
        }
        for (const auto& control:asset_script::componentControls(descriptor)) {
            const auto field=control.value("field",std::string{});
            if (field=="item.name") add(asset_script::itemNameCapability);
            if (field.starts_with("item.tooltip.")) add(content::itemTooltipCapability);
            if (field.starts_with("hoverFeedback.")) add(content::hoverFeedbackCapability);
            if (field.starts_with("hoverFeedback.press") || field.starts_with("hoverFeedback.click")) add(content::mouseEmphasisPressCapability);
            if (field=="click.target") add(asset_script::launchTargetCapability);
            if (field=="image.offsetX" || field=="image.offsetY" || field=="image.scale") add(asset_script::sharedImageVisualCapability);
        }
    }
}
void setGalleryRequirement(content::ContentContract& contract,bool declared,bool slotSkins=false) {
    auto& capabilities=contract.requirements.requiredCapabilities;
    if (!declared) std::erase(capabilities,content::assetImageGalleryCapability);
    else if (std::find(capabilities.begin(),capabilities.end(),content::assetImageGalleryCapability)==capabilities.end())
        capabilities.push_back(content::assetImageGalleryCapability);
    std::erase(capabilities,content::assetSlotSkinsCapability);
    if (declared && slotSkins) capabilities.push_back(content::assetSlotSkinsCapability);
}
Json assetScriptLogical(const Json& manifest) {
    Json result={{"scripts",manifest.at("scripts")},{"layouts",manifest.at("layouts")},
        {"runtime",manifest.at("runtime")},{"resources",manifest.at("resources")},
        {"nextStableId",manifest.at("nextStableId")},{"objectOrder",manifest.at("objectOrder")}};
    if (manifest.contains(asset_gallery::manifestField))
        result[asset_gallery::manifestField]=manifest.at(asset_gallery::manifestField);
    if (manifest.contains(publicDefinitionTransformSourceField))
        result[publicDefinitionTransformSourceField]=manifest.at(publicDefinitionTransformSourceField);
    if (const auto* layout=objectEditorLayoutMember(manifest)) result[editor_layouts::manifestKey]=*layout;
    return result;
}
Json scriptOptions(const Json& descriptors,const char* key) {
    Json result=Json::array();
    for (const auto& descriptor:descriptors) for (const auto& option:descriptor.at(key)) result.push_back(option);
    return result;
}
void replaceScriptUserControls(Json& descriptors,Json controls) {
    std::map<ObjectId,std::size_t> objects;
    for (std::size_t index=0;index<descriptors.size();++index) {
        auto& script=descriptors.at(index);
        for (const auto id:asset_script::ids(script.at("objectIds"))) if (!objects.emplace(id,index).second) throw E_INVALIDARG;
        script["userControls"]=Json::array();
    }
    for (auto& control:controls) {
        auto& target=control.at("target");
        if (!target.is_object() || target.size()!=1 || !target.contains("objectId")) throw E_INVALIDARG;
        const auto id=stateUnsigned(target.at("objectId"));
        const auto owner=objects.find(id);if (owner==objects.end()) throw E_INVALIDARG;
        target["objectId"]=id;
        descriptors.at(owner->second)["userControls"].push_back(std::move(control));
    }
}
const Json* checkedPublicDefinitionTransformSource(const Json& manifest,const Json& defaultElements) {
    const auto found=manifest.find(publicDefinitionTransformSourceField);
    if (found==manifest.end()) return nullptr;
    if (!found->is_object() || found->empty() || found->size()>defaultElements.size() ||
        found->size()>stateLimits::objects) throw E_INVALIDARG;
    for (const auto& [id,fields]:found->items()) {
        if (!defaultElements.contains(id) || !fields.is_object() || fields.empty() ||
            fields.size()>std::size(wholePlacementFields)) throw E_INVALIDARG;
        for (const auto& [field,value]:fields.items()) {
            if (std::none_of(std::begin(wholePlacementFields),std::end(wholePlacementFields),
                [&](const auto* key){return field==key;})) throw E_INVALIDARG;
            const auto normalized=wholeAssetPlacementValue(value,field);
            if (value==normalized || defaultElements.at(id).at(field)!=normalized) throw E_INVALIDARG;
        }
    }
    return &*found;
}

SavedObject assetObjectWithPlacement(Json object,const Json& placement) {
    auto& transform=object.at("transform");
    for (const auto* field:placementFieldNames) if (transform.contains(field)) throw E_INVALIDARG;
    for (const auto& [field,value]:placement.items()) transform[field]=value;
    transform["monitorId"]="";
    auto& basic=object.at("components").at("basic");
    for (const auto* kind:{"image","rectangle","text"}) if (basic.contains(kind)) {
        auto& component=basic.at(kind);
        if (!component.contains("width")) component["width"]=transform.at("width");
        if (!component.contains("height")) component["height"]=transform.at("height");
    }
    return jsonObject(object);
}

std::map<ObjectId,Json> assetSlotPrefabComponents(const Json* declaration,const asset_gallery::Defaults* gallery) {
    std::map<ObjectId,Json> result;
    if (!declaration) return result;
    for (const auto& prefab:parseAssetMenuDeclaration(*declaration).prefabs) if (prefab.slotAppearance) {
        if (!gallery || !gallery->slotSkin(pathValue(prefab.image->path))) throw E_INVALIDARG;
        const auto object=edit_mode::instantiatePrefab(prefab,1,wide(prefab.image->path),false,gallery);
        const auto components=withoutPlacement(objectJson(object)).at("components");
        for (const auto id:prefab.slotAppearance->authoredSlots) result.emplace(id,components);
    }
    return result;
}

void materializeAssetSlotComponents(Json& declared,const Json& defaults) {
    auto& components=declared.at("components");
    for (const auto* type:{"basic","custom"}) {
        auto& authored=components.at(type);
        if (!authored.is_object()) throw E_INVALIDARG;
        for (const auto& [key,value]:defaults.at(type).items())
            if (!authored.contains(key)) authored[key]=value;
    }
}

void removeInheritedSlotComponents(Json& declared,const Json& defaults) {
    auto& components=declared.at("components");
    for (const auto* type:{"basic","custom"}) {
        auto& authored=components.at(type);
        for (const auto& [key,value]:defaults.at(type).items()) {
            const auto found=authored.find(key);
            if (found==authored.end()) throw E_INVALIDARG;
            if (*found==value) authored.erase(found);
        }
    }
}

void extendAuthoredSlotPrefabs(Json& descriptors,const ProbeState& scene) {
    const auto owner=std::ranges::find_if(descriptors,[](const Json& script){return script.contains("editMode");});
    if (owner==descriptors.end()) return;
    for (auto& prefab:owner->at("editMode").at("prefabs")) {
        const auto appearance=prefab.find("slotAppearance");
        if (appearance==prefab.end()) continue;
        auto& authored=appearance->at("authoredSlots");
        std::set<ObjectId> members;
        for (const auto& id:authored) members.insert(stateUnsigned(id));
        for (const auto& object:scene.objects) {
            if (!object.custom.objectGroup || !members.contains(object.custom.objectGroup->templateId)) continue;
            for (const auto& [_,cell]:object.custom.objectGroup->cells)
                if (members.insert(cell).second) authored.push_back(cell);
        }
    }
}

AssetScriptBundle compileAssetScripts(const Path& directory,const Json& manifest,
    SceneInputPolicy sourcePolicy=SceneInputPolicy::AssetSource) {
    AssetScriptBundle bundle;
    const auto& entries=manifest.at("scripts");
    if (!entries.is_array() || entries.empty() || entries.size()>asset_script::maxScripts) throw E_INVALIDARG;
    const auto capabilities=contentContract(manifest).requirements.requiredCapabilities;
    const auto require=[&](const char* capability) {
        if (std::find(capabilities.begin(),capabilities.end(),capability)==capabilities.end()) throw E_INVALIDARG;
    };
    for (const auto* capability:{asset_script::ascrtCapability,asset_script::userControlsCapability,
        "asset-object-order","paint-order-input"}) require(capability);
    std::optional<asset_gallery::Defaults> gallery;
    if (manifest.contains(asset_gallery::manifestField)) {
        require(content::assetImageGalleryCapability);
        gallery=asset_gallery::readPackage(manifest);
        if (gallery->hasSlotSkins()) require(content::assetSlotSkinsCapability);
    }
    bundle.objectEditorLayouts=readObjectEditorLayouts(directory,manifest);
    validateAssetScriptInventory(directory,entries);
    const Json* defaultLayout=nullptr;
    for (const auto& layout:manifest.at("layouts")) if (layout.value("id",std::string{})=="default") {
        if (defaultLayout) throw E_INVALIDARG;defaultLayout=&layout;
    }
    if (!defaultLayout) throw E_INVALIDARG;
    const auto& defaultElements=defaultLayout->at("elements");
    const auto* legacyPlacements=std::ranges::any_of(defaultElements,
        [](const Json& placement){return placement.contains("keepOnScreen");})?&defaultElements:nullptr;
    const auto* definitionSource=checkedPublicDefinitionTransformSource(manifest,defaultElements);
    if (definitionSource) require(content::publicDefinitionTransformCapability);
    std::map<ObjectId,SavedObject> definitionObjects;
    std::set<std::wstring> paths;std::set<std::string> identities;std::set<unsigned> orders;
    std::size_t totalBytes=0;std::set<ObjectId> objectIds;
    auto sorted=entries;
    for (const auto& entry:sorted) {
        if (!entry.is_object() || entry.size()!=4 || !asset_script::safeId(entry.at("id").get<std::string>()) ||
            !identities.insert(entry.at("id").get<std::string>()).second ||
            !paths.insert(asset_script::pathKey(entry.at("path").get<std::string>())).second ||
            !entry.at("order").is_number_unsigned() || !orders.insert(entry.at("order").get<unsigned>()).second) throw E_INVALIDARG;
    }
    std::sort(sorted.begin(),sorted.end(),[](const Json& a,const Json& b){return a.at("order").get<unsigned>()<b.at("order").get<unsigned>();});
    std::vector<Json> documents;
    documents.reserve(sorted.size());
    const Json* menu=nullptr;
    for (const auto& entry:sorted) {
        const auto path=entry.at("path").get<std::string>();
        const auto text=readText(directory/pathValue(path));
        totalBytes+=text.size();if (totalBytes>stateLimits::textBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        const auto& document=documents.emplace_back(Json::parse(text));
        if (document.contains("editMode")) {
            if (menu) throw E_INVALIDARG;
            menu=&document.at("editMode");
        }
    }
    if (menu && std::ranges::any_of(menu->at("prefabs"),[](const auto& prefab){return prefab.contains("authoredSlots");}))
        require(content::authoredSlotEditorBindingsCapability);

    const auto slotPrefabs=assetSlotPrefabComponents(menu,gallery?&*gallery:nullptr);
    std::map<ObjectId,const Json*> definitionSources;
    for (std::size_t index=0;index<sorted.size();++index) {
        const auto& entry=sorted[index];
        const auto& document=documents[index];
        const auto path=entry.at("path").get<std::string>();
        const auto version=exactVersion(document);
        if (version!=asset_script::scriptFormatVersion) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        const auto expectedFields=6u+unsigned(document.contains("componentControls"))+unsigned(document.contains(assetDetailScenesKey))+
            unsigned(document.contains("imageVisuals"))+unsigned(document.contains("particleDefinitions"))+unsigned(document.contains("eventBindings"))+
            unsigned(document.contains("audioPlaylists"))+unsigned(document.contains("commonOptions"))+unsigned(document.contains("editMode"));
        if (!document.is_object() || document.size()!=expectedFields || document.at("format")!="WallpaperHUD.AssetScript" ||
            document.at("id")!=entry.at("id") ||
            textHash(document.dump())!=entry.at("sha256").get<std::string>() ||
            !document.at("objects").is_array() || !document.at("links").is_array() || document.contains("sharedVariables") ||
            !asset_script::imageVisuals(document).is_array() || asset_script::imageVisuals(document).size()>stateLimits::objects ||
            document.contains("studioOptions")) throw E_INVALIDARG;
        if (document.contains("componentControls") && !document.at("componentControls").empty()) require(asset_script::componentControlsCapability);
        if (!asset_script::imageVisuals(document).empty()) require(asset_script::sharedImageVisualCapability);
        if (!asset_common::options(document).empty()) require(asset_script::commonOptionsCapability);
        if (document.contains(assetDetailScenesKey)) require(content::detailScenesCapability);
        if (const auto menu=document.find("editMode");menu!=document.end()) {
            require(assetEditModeCapability);
            if (menu->contains("specialActions")) require(content::assetSpecialActionsCapability);
            if (menu->contains("itemTooltipTargets")) require(content::assetItemTooltipTargetsCapability);
            if (edit_mode::usesSharedSlotItemPrefab(*menu)) require(content::sharedSlotItemPrefabCapability);
        }
        if (!assetParticleDeclarations(document).empty() || std::any_of(assetParticleEventDeclarations(document).begin(),assetParticleEventDeclarations(document).end(),
            [](const Json& event){return event.value("action",std::string{})=="particle.play";})) require(asset_script::assetParticlesCapability);
        if (document.contains("audioPlaylists") || std::any_of(assetParticleEventDeclarations(document).begin(),assetParticleEventDeclarations(document).end(),
            [](const Json& event){return event.value("action",std::string{})=="audio.play";})) require("audio-playlists");
        for (const auto& control:document.at("userControls")) {
            const auto field=control.value("field",std::string{});
            if (field=="item.name") require(asset_script::itemNameCapability);
            if (field.starts_with("item.tooltip.")) require(content::itemTooltipCapability);
            if (field.starts_with("hoverFeedback.")) require(content::hoverFeedbackCapability);
            if (field.starts_with("hoverFeedback.press") || field.starts_with("hoverFeedback.click")) require(content::mouseEmphasisPressCapability);
            if (field=="click.target") require(asset_script::launchTargetCapability);
            if (field=="image.offsetX" || field=="image.offsetY" || field=="image.scale")
                require(asset_script::sharedImageVisualCapability);
        }
        for (const auto& control:asset_script::componentControls(document)) {
            const auto field=control.value("field",std::string{});
            if (field=="item.name") require(asset_script::itemNameCapability);
            if (field.starts_with("item.tooltip.")) require(content::itemTooltipCapability);
            if (field.starts_with("hoverFeedback.")) require(content::hoverFeedbackCapability);
            if (field.starts_with("hoverFeedback.press") || field.starts_with("hoverFeedback.click")) require(content::mouseEmphasisPressCapability);
            if (field=="click.target") require(asset_script::launchTargetCapability);
            if (field=="image.offsetX" || field=="image.offsetY" || field=="image.scale")
                require(asset_script::sharedImageVisualCapability);
        }
        Json descriptor={{"id",entry.at("id")},{"path",path},{"order",entry.at("order")},
            {"objectIds",Json::array()},
            {"userControls",document.at("userControls")}};
        if (document.contains("commonOptions")) descriptor["commonOptions"]=document.at("commonOptions");
        if (document.contains("componentControls")) descriptor["componentControls"]=userEditCheckedComponentControls(document.at("componentControls"),true);
        if (document.contains("editMode")) descriptor["editMode"]=document.at("editMode");
        if (document.contains(assetDetailScenesKey)) descriptor[assetDetailScenesKey]=document.at(assetDetailScenesKey);
        for (const auto& visualEntry:asset_script::imageVisuals(document)) {
            if (!visualEntry.is_object() || visualEntry.size()!=4 || !visualEntry.contains("imageKey") ||
                !visualEntry.at("imageKey").is_string()) throw E_INVALIDARG;
            const auto key=visualEntry.at("imageKey").get<std::string>();
            if (!asset_script::validManagedImageVisualKey(key)) throw E_INVALIDARG;
            const ImageVisualTransform visual{visualEntry.at("offsetX").get<double>(),visualEntry.at("offsetY").get<double>(),
                visualEntry.at("scale").get<double>()};
            if (!visual.valid() || visual.isDefault() || !bundle.scene.imageVisuals.emplace(asset_script::wide(key),visual).second) throw E_INVALIDARG;
        }
        std::set<ObjectId> owned;
        for (const auto& row:document.at("objects")) {
            auto declared=row;
            const auto id=stateUnsigned(declared.at("id"));
            if (legacyPlacements) definitionSources.emplace(id,&row);
            if (const auto defaults=slotPrefabs.find(id);defaults!=slotPrefabs.end())
                materializeAssetSlotComponents(declared,defaults->second);
            if (!objectIds.insert(id).second || bundle.scene.objects.size()>=stateLimits::objects) throw E_INVALIDARG;
            const auto key=std::to_string(id);
            const auto& placement=defaultElements.at(key);
            auto parsed=assetObjectWithPlacement(declared,placement);
            if (parsed.basic.clickAction && parsed.basic.clickAction->type==LaunchType::DetailScene)
                require(content::detailScenesCapability);
            if (definitionSource && definitionSource->contains(key)) {
                auto originalPlacement=placement;
                originalPlacement.update(definitionSource->at(key));
                definitionObjects.emplace(id,assetObjectWithPlacement(declared,originalPlacement));
            }
            if (!parsed.transform.transparentClickThrough) require(content::transparentClickThroughCapability);
            if (parsed.basic.inputGroup) require("input-group");
            if (parsed.basic.editExposure) require(asset_script::editExposureCapability);
            if (parsed.basic.editExposure && parsed.basic.editExposure->selectInSlot)
                require(content::directSlotItemEditSelectionCapability);
            if (parsed.transform.blockEditInput)
                require(content::editInputBlockingCapability);
            if (parsed.basic.outline && declared.at("components").at("basic").at(componentJsonKey(ComponentType::Outline)).contains("widthUnit"))
                require("relative-outline");
            if (parsed.basic.hoverFeedback) require(content::mouseEmphasisPressCapability);
            if (parsed.custom.objectGroup && parsed.custom.objectGroup->hoverLayout) require(content::slotHoverLayoutCapability);
            if (parsed.custom.objectGroup && parsed.custom.objectGroup->publicPrefab) require(content::publicObjectGroupPrefabCapability);
            if (const auto& group=parsed.custom.objectGroup) {
                if (group->fixedCells) require(content::fixedObjectGroupCellsCapability);
                if (group->hoverLayout && group->hoverLayout->grid) require(content::slotGridHoverLayoutCapability);
            }
            if (parsed.custom.slot && parsed.custom.slot->itemSizeLink) {
                require(content::slotItemSizeRatiosCapability);
                if (parsed.custom.slot->itemSizeLink->positionRatios) require(content::slotItemPositionRatiosCapability);
                if (!parsed.custom.slot->itemSizeLink->sizeEnabled) require(content::slotItemIndependentPositionCapability);
            }
            auto canonicalDeclared=declared;
            discardRetiredPlacementFields(canonicalDeclared);
            if (parsed.basic.outline) {
                // Normalize only the typed reader's missing default in the
                // comparison view; preserve the original script/hash bytes.
                auto& outline=canonicalDeclared.at("components").at("basic").at(componentJsonKey(ComponentType::Outline));
                if (!outline.contains("widthUnit")) outline["widthUnit"]="percent";
            }
            if (parsed.basic.hoverFeedback)
                canonicalDeclared.at("components").at("basic").at(componentJsonKey(ComponentType::HoverFeedback))=
                    hoverFeedbackJson(*parsed.basic.hoverFeedback);
            if (parsed.basic.editExposure)
                canonicalDeclared.at("components").at("basic").at(componentJsonKey(ComponentType::EditExposure))=
                    editExposureJson(*parsed.basic.editExposure);
            if (parsed.custom.item && parsed.custom.item->tooltip)
                canonicalDeclared.at("components").at("custom").at(componentJsonKey(ComponentType::Item))["tooltip"]=itemTooltipJson(*parsed.custom.item->tooltip);
            if (parsed.basic.animation) {
                auto& animation=canonicalDeclared.at("components").at("basic").at("animation");
                if (parsed.basic.animation->showStartScale==defaultShowStartScale) animation.erase("showStartScale");
                if (parsed.basic.animation->releaseEndScale==defaultReleaseEndScale) animation.erase("releaseEndScale");
                if (parsed.basic.animation->clips.empty()) animation.erase("clips");
                else animation["clips"]=animationClipsJson(parsed.basic.animation->clips);
            }
            if (withoutPlacement(objectJson(parsed))!=canonicalDeclared) throw E_INVALIDARG;
            bundle.scene.objects.push_back(std::move(parsed));descriptor["objectIds"].push_back(id);owned.insert(id);
        }
        for (const auto& link:document.at("links")) {
            if (!link.is_object() || link.size()!=2) throw E_INVALIDARG;
            const auto parent=stateUnsigned(link.at("parent")),child=stateUnsigned(link.at("child"));
            if (!owned.contains(child) || bundle.scene.links.size()>=stateLimits::links) throw E_INVALIDARG;
            bundle.scene.links.push_back({parent,child});
        }
        readAssetParticleDeclarations(bundle.scene,document,entry.at("id").get<std::string>(),owned);
        bundle.descriptors.push_back(std::move(descriptor));
    }
    asset_script::validateDescriptors(bundle.descriptors,objectIds);
    validateAssetDetailScenes(bundle.scene,bundle.descriptors);
    for (const auto& [id,_]:slotPrefabs) if (!objectIds.contains(id)) throw E_INVALIDARG;
    {
        std::set<std::wstring> referenced;
        for (const auto& object:bundle.scene.objects) if (object.basic.image && !object.basic.image->path.empty())
            referenced.insert(imageVisualIdentity(object.basic.image->path));
        for (const auto& [key,_]:bundle.scene.imageVisuals) if (!referenced.contains(key)) throw E_INVALIDARG;
    }
    applyAssetObjectOrder(bundle.scene,manifest.at("objectOrder"),objectIds);
    bundle.scene.nextObjectId=stateUnsigned(manifest.at("nextStableId"));
    for (const auto id:objectIds) if (id>=bundle.scene.nextObjectId) throw E_INVALIDARG;
    bundle.scene.selectedId=bundle.scene.objects.empty()?UINT64_MAX:bundle.scene.objects.front().id;
    initializeSceneIdentity(bundle.scene);
    if (definitionSource) {
        if (definitionObjects.size()!=definitionSource->size()) throw E_INVALIDARG;
        auto definitionScene=bundle.scene;
        for (auto& object:definitionScene.objects)
            if (const auto found=definitionObjects.find(object.id);found!=definitionObjects.end())
                object=std::move(found->second);
        applyAssetCommonDefaults(definitionScene,bundle.descriptors);
        if (const auto hr=prepareSceneCandidate(definitionScene,{},nullptr,sourcePolicy);FAILED(hr)) throw hr;
        bundle.publicDefinitions=compilePublicAssetDefinitions(definitionScene,bundle.descriptors,manifest,definitionSources,
            legacyPlacements,bundle.retiredPlacementHashes);
        if (bundle.publicDefinitions.empty()) throw E_INVALIDARG;
    }
    applyAssetCommonDefaults(bundle.scene,bundle.descriptors);
    // Compilation is also the immutable input/hash comparison path. Runtime
    // package reads normalize only after script/binary semantics and hashes match.
    if (const auto hr=prepareSceneCandidate(bundle.scene,{},nullptr,sourcePolicy);FAILED(hr)) throw hr;
    validateAssetLayouts(bundle.scene,manifest.at("layouts"));
    if (!definitionSource)
        bundle.publicDefinitions=compilePublicAssetDefinitions(bundle.scene,bundle.descriptors,manifest,definitionSources,
            legacyPlacements,bundle.retiredPlacementHashes);
    if (std::ranges::any_of(bundle.publicDefinitions,[](const auto& record){return record.contains("objectGroup");}))
        require(content::publicObjectGroupPrefabCapability);
    if (!bundle.objectEditorLayouts.is_null()) {
        validateObjectEditorLayoutPrefabs(bundle.objectEditorLayouts,bundle.publicDefinitions,revisionField(manifest,"revision"));
        if (bundle.objectEditorLayouts.at("prefabs").empty()) throw E_INVALIDARG;
    }
    bundle.index=std::move(sorted);
    return bundle;
}
AssetScriptBundle writeAssetScripts(const Path& directory,const ProbeState& scene,Json descriptors,
    const asset_gallery::Defaults* gallery=nullptr) {
    AssetScriptBundle bundle;
    for (auto& descriptor:descriptors) if (descriptor.contains("componentControls"))
        descriptor["componentControls"]=userEditCheckedComponentControls(descriptor.at("componentControls"),true);
    for (auto& descriptor:descriptors) if (descriptor.contains("editMode"))
        normalizeAssetMenuActions(descriptor.at("editMode"));
    std::set<ObjectId> objectIds;
    for (const auto& object:scene.objects) objectIds.insert(object.id);
    asset_script::validateDescriptors(descriptors,objectIds);
    std::sort(descriptors.begin(),descriptors.end(),[](const Json& a,const Json& b){return a.at("order").get<unsigned>()<b.at("order").get<unsigned>();});
    validateAssetDetailScenes(scene,descriptors);
    const auto visualOwner=std::find_if(descriptors.begin(),descriptors.end(),[](const Json& descriptor){return descriptor.at("id")=="component";});
    const auto visualOwnerId=(visualOwner==descriptors.end()?descriptors.begin():visualOwner)->at("id").get<std::string>();
    const auto slotPrefabs=assetSlotPrefabComponents(assetEditModeDeclaration(descriptors),gallery);
    const auto canonical=canonicalAssetScene(scene);std::size_t totalBytes=0;
    for (const auto& descriptor:descriptors) {
        const auto owned=asset_script::ids(descriptor.at("objectIds"));
        Json document={{"format","WallpaperHUD.AssetScript"},{"version",asset_script::workspaceVersion()},{"id",descriptor.at("id")},
            {"objects",Json::array()},{"links",Json::array()},
            {"userControls",descriptor.at("userControls")}};
        if (descriptor.contains("commonOptions")) document["commonOptions"]=descriptor.at("commonOptions");
        if (descriptor.contains("componentControls")) document["componentControls"]=descriptor.at("componentControls");
        if (descriptor.contains("editMode")) document["editMode"]=descriptor.at("editMode");
        if (descriptor.contains(assetDetailScenesKey)) document[assetDetailScenesKey]=descriptor.at(assetDetailScenesKey);
        if (descriptor.at("id")==visualOwnerId && !scene.imageVisuals.empty()) {
            document["imageVisuals"]=Json::array();
            for (const auto& [key,visual]:scene.imageVisuals) {
                const auto imageKey=narrow(key);
                if (!asset_script::validManagedImageVisualKey(imageKey) || !visual.valid() || visual.isDefault()) throw E_INVALIDARG;
                document["imageVisuals"].push_back({{"imageKey",imageKey},{"offsetX",visual.offsetX},
                    {"offsetY",visual.offsetY},{"scale",visual.scale}});
            }
        }
        for (const auto& object:canonical.at("objects")) {
            const auto id=stateUnsigned(object.at("id"));
            if (!owned.contains(id)) continue;
            auto row=withoutPlacement(object);
            if (const auto defaults=slotPrefabs.find(id);defaults!=slotPrefabs.end())
                removeInheritedSlotComponents(row,defaults->second);
            document["objects"].push_back(std::move(row));
        }
        for (const auto& link:canonical.at("links")) if (owned.contains(stateUnsigned(link.at("child")))) document["links"].push_back(link);
        writeAssetParticleDeclarations(document,scene,descriptor.at("id").get<std::string>(),owned);
        const auto text=document.dump(2);totalBytes+=text.size();if (totalBytes>stateLimits::textBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        const auto path=descriptor.at("path").get<std::string>();writeText(directory/pathValue(path),text);
        bundle.index.push_back({{"id",descriptor.at("id")},{"path",path},{"order",descriptor.at("order")},{"sha256",textHash(document.dump())}});
    }
    bundle.descriptors=std::move(descriptors);return bundle;
}
Json enrichScriptManifest(Json manifest,const Json& descriptors) {
    manifest["assetScripts"]=descriptors;
    manifest["userControls"]=scriptOptions(descriptors,"userControls");
    manifest["commonOptions"]=asset_common::assetOptions(descriptors);
    return manifest;
}
Json enrichScriptManifest(Json manifest,const AssetScriptBundle& bundle) {
    auto result=enrichScriptManifest(std::move(manifest),bundle.descriptors);
    if (!bundle.publicDefinitions.empty()) result[assetPublicDefinitionsKey]=bundle.publicDefinitions;
    if (!bundle.retiredPlacementHashes.empty()) result[retiredPlacementDefinitionHashesKey]=bundle.retiredPlacementHashes;
    if (!bundle.objectEditorLayouts.is_null()) result[editor_layouts::dataKey]=bundle.objectEditorLayouts;
    return result;
}
void copyAssetScriptFiles(const Path& source,const Path& destination,const Json& manifest) {
    if (exactVersion(manifest)!=12) return;
    if (!readObjectEditorLayouts(source,manifest).is_null()) {
        const auto member=pathValue(editor_layouts::member);
        std::filesystem::copy_file(profile_detail::ioPath(source/member),profile_detail::ioPath(destination/member));
    }
    for (const auto& script:manifest.at("scripts")) {
        const auto relative=script.at("path").get<std::string>();(void)asset_script::pathKey(relative);
        const auto target=destination/pathValue(relative);
        std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
        std::filesystem::copy_file(profile_detail::ioPath(source/pathValue(relative)),profile_detail::ioPath(target));
    }
}
