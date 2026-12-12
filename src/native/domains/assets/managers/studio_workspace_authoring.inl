// Included by studio_workspace.inl within hud, after the common studioRevision helper.
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
#error "Wallpaper HUD authoring source cannot be included for the user host."
#endif

namespace {
Json studioWorkspaceContext(const Json& catalog) {
    auto workspace=catalog.value("studioWorkspace",Json::object());
    if (!workspace.is_object() || !workspace.contains("kind"))
        workspace={{"kind","unsaved-preset"},{"id","studio-draft"},{"baseDevRevision",""},
            {"name","미저장 프리셋"},{"baselineHash",""}};
    return workspace;
}
void normalizeStudioWorkspaceObject(SavedObject& object) {
    const auto size=savedObjectSize(object);
    object.transform.width=size.first;object.transform.height=size.second;
    if (object.basic.hoverReceive && hoverReceiveDisplays(object.basic.hoverReceive->kind))
        object.transform.active=false;
}
// An unchanged-record guard only. Canonical comparison below still uses the
// same objectJson projection as the full workspace oracle.
bool sameStudioWorkspaceRecord(const SavedObject& left,const SavedObject& right) {
    if (left.id!=right.id || left.transform!=right.transform || left.name!=right.name ||
        left.disabledComponents!=right.disabledComponents ||
        left.basic.image.has_value()!=right.basic.image.has_value()) return false;
    if (left.basic.image) {
        const auto key=[](const SavedImage& image) {
            return std::tie(image.path,image.width,image.height,image.animationSpeed,image.cropTop,image.cropBottom,
                image.cropLeft,image.cropRight,image.pixelGrid,image.shadow,image.filterMode,image.nineSlice,image.flipX,image.flipY,image.colorFill);
        };
        if (key(*left.basic.image)!=key(*right.basic.image)) return false;
    }
    return left.basic.text==right.basic.text && left.basic.rectangle==right.basic.rectangle &&
        left.basic.outline==right.basic.outline && left.basic.clickAction==right.basic.clickAction &&
        left.basic.childSize==right.basic.childSize && left.basic.editExposure==right.basic.editExposure &&
        left.basic.hoverSend==right.basic.hoverSend && left.basic.hoverReceive==right.basic.hoverReceive &&
        left.basic.animation==right.basic.animation && left.basic.audioPlayback==right.basic.audioPlayback &&
        left.basic.hoverFeedback==right.basic.hoverFeedback &&
        left.basic.particlePlayback==right.basic.particlePlayback &&
        left.custom.slot==right.custom.slot &&
        left.custom.item==right.custom.item && left.custom.objectGroup==right.custom.objectGroup &&
        left.custom.slotPresentation==right.custom.slotPresentation && left.custom.indicatorBar==right.custom.indicatorBar &&
        left.custom.clock==right.custom.clock && left.custom.clockText==right.custom.clockText;
}
Json studioResourceDrafts(const Json& info) {
    Json instances=Json::object();
    const auto selections=info.value("resourceLayerSelections",Json::object());
    if (!selections.is_object() || !selections.contains("instances")) return nullptr;
    for (const auto& instance:selections.at("instances").items()) {
        Json objects=Json::object();
        for (const auto& object:instance.value().value("objects",Json::object()).items())
            if (object.value().contains("image") &&
                object.value().at("image").value("layer",std::string{})=="default-draft")
                objects[object.key()]=object.value().at("image");
        if (!objects.empty()) instances[instance.key()]={{"assetId",instance.value().at("assetId")},{"objects",std::move(objects)}};
    }
    return instances.empty()?Json(nullptr):instances;
}
Json studioWorkspaceProjection(const ProbeState& scene,const std::string& kind) {
    auto canonical=gallery_scene::authoring(scene);
    if (FAILED(resolveObjectOutlines(canonical))) throw E_INVALIDARG;
    for (auto& object:canonical.objects) normalizeStudioWorkspaceObject(object);
    Json value=sceneJson(canonical);
    if (kind!="asset") value["sceneBaseSize"]=scene.responsiveLayout?
        Json{{"width",scene.responsiveLayout->referenceWidth},{"height",scene.responsiveLayout->referenceHeight}}:Json(nullptr);
    value["instances"]=Json::array();
    const auto info=metadata(canonical);
    if (const auto details=info.find(detail_scene::metadataKey);details!=info.end()) value[detail_scene::metadataKey]=*details;
    const auto drafts=studioResourceDrafts(info);if (!drafts.is_null()) value["resourceDrafts"]=drafts;
    const auto resourceLayers=info.value("resourceLayerSelections",Json::object());
    if (resourceLayers.contains("authoredObjects") && !resourceLayers.at("authoredObjects").empty())
        value["resourceAuthoredDrafts"]=resourceLayers.at("authoredObjects");
    if (kind=="asset") value["assetScriptWorkspace"]=asset_script::readWorkspace(scene);
    for (const auto& instance:info.at("instances"))
        value["instances"].push_back({{"id",instance.at("id")},{"assetId",instance.at("assetId")},
            {"revision",instance.at("revision")},{"hash",instance.at("hash")},
            {"elements",instance.at("elements")},{"controlOverrides",instance.value("controlOverrides",Json::object())},
            {"commonOptionOverrides",instance.value("commonOptionOverrides",Json::object())},
            {"commonOptionExclusions",instance.value("commonOptionExclusions",Json::object())}});
    return value;
}
std::string studioWorkspaceFingerprint(const ProbeState& scene,const std::string& kind) {
    return textHash(studioWorkspaceProjection(scene,kind).dump());
}

Path studioOutputPath(const Json& command,const wchar_t* extension,bool directory=false) {
    const auto path=pathValue(command.at("path").get<std::string>());
    if (!path.is_absolute() || path.wstring().find(L'\0')!=std::wstring::npos ||
        (!directory && _wcsicmp(path.extension().c_str(),extension))) throw E_INVALIDARG;
    if (std::filesystem::exists(profile_detail::ioPath(path)))
        throw std::wstring(L"출력 위치가 이미 존재합니다. 새 위치를 지정하세요.");
    return path;
}
} // namespace

struct StudioWorkspaceDirtyProjection::Impl {
    using Text=std::shared_ptr<const std::string>;
    Json context;
    std::string kind,baseline;
    SceneSnapshot::Ref previous;
    std::vector<Text> fragments,clean;
    std::vector<ObjectId> objectIds;
    std::vector<std::size_t> objectSlots;
    std::vector<std::map<std::string,std::size_t>> instanceSlots;
    std::vector<std::string> instanceIds;
    std::map<std::string,std::size_t> rootSlots;
    std::size_t different{};
    bool value{};

    std::size_t append(std::string text) {
        fragments.push_back(std::make_shared<const std::string>(std::move(text)));
        return fragments.size()-1;
    }
    Impl(const ProbeState& scene,Json workspace,SceneSnapshot::Ref accepted):context(std::move(workspace)),
        kind(context.value("kind",std::string("unsaved-preset"))),baseline(context.value("baselineHash",std::string{})),
        previous(std::move(accepted)) {
        context["sceneId"]=scene.sceneId;
        if (kind=="asset") {
            const auto authoring=asset_script::readWorkspace(scene);
            if (!authoring.is_null()) {
                asset_script::validateWorkspace(scene,authoring);
                if (authoring.at("assetId")!=context.at("id")) throw E_INVALIDARG;
            }
        }
        if (baseline.empty()) {value=!scene.objects.empty() || !scene.links.empty();return;}
        const auto projection=studioWorkspaceProjection(scene,kind);
        append("{");bool first=true;
        for (const auto& field:projection.items()) {
            if (!first) append(",");first=false;
            append(Json(field.key()).dump()+":");
            if (field.key()=="objects" || field.key()=="instances") {
                append("[");bool firstItem=true;
                for (const auto& item:field.value()) {
                    if (!firstItem) append(",");firstItem=false;
                    if (field.key()=="objects") {
                        objectIds.push_back(stateUnsigned(item.at("id")));objectSlots.push_back(append(item.dump()));
                    } else {
                        instanceIds.push_back(item.at("id").get<std::string>());
                        instanceSlots.emplace_back();
                        append("{");bool firstProperty=true;
                        for (const auto& property:item.items()) {
                            if (!firstProperty) append(",");firstProperty=false;
                            append(Json(property.key()).dump()+":");
                            const auto slot=append(property.value().dump());
                            if (property.key()=="controlOverrides" || property.key()=="commonOptionOverrides" ||
                                property.key()=="commonOptionExclusions") instanceSlots.back().emplace(property.key(),slot);
                        }
                        append("}");
                    }
                }
                append("]");
            } else rootSlots.emplace(field.key(),append(field.value().dump()));
        }
        append("}");
        Hash hash;for (const auto& part:fragments) hash.add(part->data(),part->size());
        value=hash.finish()!=baseline;
        if (!value) clean=fragments;
    }
    std::optional<bool> update(const SceneSnapshot::Ref& accepted) {
        if (!accepted || accepted->header().sceneId!=context.at("sceneId").get<std::string>() ||
            accepted->generation()<previous->generation()) return {};
        if (accepted==previous) return value;
        const bool hasGallery=accepted->metadataRoot().contains(gallery_scene::metadataKey);
        if (hasGallery || previous->metadataRoot().contains(gallery_scene::metadataKey)) {
            if (baseline.empty()) {
                value=accepted->size()!=0 || !accepted->header().links.empty();
                previous=accepted;
                return value;
            }
            // Personal image applications can also affect linked ancestor poses.
            // The canonical projection is shared with the save path.
            const auto scene=accepted->materialize();
            if (!hasGallery) {
                // Full gallery comparisons did not update the incremental fragments.
                *this=Impl(scene,context,accepted);
                return value;
            }
            value=studioWorkspaceFingerprint(scene,kind)!=baseline;
            previous=accepted;
            return value;
        }
        const auto acceptedMetadata=accepted->libraryMetadata(),previousMetadata=previous->libraryMetadata();
        if (acceptedMetadata!=previousMetadata && studioResourceDrafts(acceptedMetadata.empty()?Json::object():Json::parse(acceptedMetadata))!=
            studioResourceDrafts(previousMetadata.empty()?Json::object():Json::parse(previousMetadata))) return {};
        if (baseline.empty()) {
            value=accepted->size()!=0 || !accepted->header().links.empty();previous=accepted;return value;
        }
        if (accepted->header().particleDefinitions!=previous->header().particleDefinitions ||
            accepted->header().eventBindings!=previous->header().eventBindings || accepted->header().audio!=previous->header().audio) return {};
        if (accepted->size()!=objectIds.size()) return {};
        const auto& root=accepted->metadataRoot();const auto& oldRoot=previous->metadataRoot();
        if (&root!=&oldRoot && root.value(detail_scene::metadataKey,Json{})!=oldRoot.value(detail_scene::metadataKey,Json{})) return {};
        if (kind=="asset" && &root!=&oldRoot) {
            const auto current=root.find(asset_script::workspaceKey),before=oldRoot.find(asset_script::workspaceKey);
            if ((current==root.end())!=(before==oldRoot.end()) ||
                (current!=root.end() && *current!=*before)) return {};
        }
        std::size_t at=0;bool sameOrder=true;
        accepted->forEachObject([&](const SavedObject& object) {
            if (at>=objectIds.size() || object.id!=objectIds[at]) sameOrder=false;
            ++at;
        });
        if (!sameOrder) return {};
        at=0;
        accepted->forEachInstance([&](const Json& instance) {
            if (at>=instanceIds.size() || instance.at("id")!=instanceIds[at]) sameOrder=false;
            ++at;
        });
        if (!sameOrder || at!=instanceIds.size()) return {};
        std::map<std::size_t,Text> updates;
        const auto set=[&](std::size_t slot,std::string text) {
            if (*fragments.at(slot)!=text) updates.emplace(slot,std::make_shared<const std::string>(std::move(text)));
        };
        if (accepted->header().links!=previous->header().links) {
            Json links=Json::array();
            for (const auto& link:accepted->header().links)
                links.push_back({{"parent",link.parent},{"child",link.child}});
            set(rootSlots.at("links"),links.dump());
        }
        if (accepted->imageVisuals()!=previous->imageVisuals()) {
            Json visuals=Json::object();
            for (const auto& [key,visual]:accepted->imageVisuals())
                visuals[narrow(key)]={{"offsetX",visual.offsetX},{"offsetY",visual.offsetY},{"scale",visual.scale}};
            set(rootSlots.at("imageVisuals"),visuals.dump());
        }
        for (std::size_t i=0;i<objectIds.size();++i) {
            if (accepted->pageIdentity(i/SceneSnapshot::pageSize)==previous->pageIdentity(i/SceneSnapshot::pageSize)) continue;
            const auto* current=accepted->object(objectIds[i]);const auto* before=previous->object(objectIds[i]);
            if (!current || !before) return {};
            if (!sameStudioWorkspaceRecord(*current,*before)) {
                auto canonical=*current;normalizeStudioWorkspaceObject(canonical);
                set(objectSlots[i],objectJson(canonical).dump());
            }
        }
        for (std::size_t i=0;i<instanceIds.size();++i) {
            const auto& id=instanceIds[i];const auto* current=accepted->instanceDefinition(id);
            const auto* before=previous->instanceDefinition(id);
            if (!current || !before) return {};
            if (current!=before) for (const auto* field:{"id","assetId","revision","hash","elements"})
                if (current->at(field)!=before->at(field)) return {};
            const auto* options=accepted->instanceOptions(id);const auto* oldOptions=previous->instanceOptions(id);
            if (options!=oldOptions) {
                for (const auto* field:{"controlOverrides","commonOptionOverrides","commonOptionExclusions"}) {
                    const auto overrides=options?options->value(field,Json::object()):Json::object();
                    const auto old=oldOptions?oldOptions->value(field,Json::object()):Json::object();
                    if (overrides!=old) set(instanceSlots[i].at(field),overrides.dump());
                }
            }
        }
        if (kind!="asset") {
            const auto& current=accepted->header().responsiveLayout;const auto& before=previous->header().responsiveLayout;
            if (current.has_value()!=before.has_value() || (current &&
                (current->referenceWidth!=before->referenceWidth || current->referenceHeight!=before->referenceHeight)))
                set(rootSlots.at("sceneBaseSize"),current?Json{{"width",current->referenceWidth},{"height",current->referenceHeight}}.dump():"null");
        }
        if (updates.empty()) {previous=accepted;return value;}
        auto nextDifferent=different;bool nextValue=value;std::vector<Text> promoted;
        if (!clean.empty()) {
            for (const auto& [slot,text]:updates) {
                if (*fragments[slot]!=*clean[slot]) --nextDifferent;
                if (*text!=*clean[slot]) ++nextDifferent;
            }
            nextValue=nextDifferent!=0;
        } else {
            // A reopened, already dirty draft has only its persisted SHA-256,
            // not a clean in-memory snapshot. Stream the cached fragments; do
            // not flatten or re-encode the scene. Once restored clean, future
            // inputs use the constant-time changed-fragment comparison above.
            Hash hash;
            for (std::size_t i=0;i<fragments.size();++i) {
                const auto found=updates.find(i);const auto& text=found==updates.end()?fragments[i]:found->second;
                hash.add(text->data(),text->size());
            }
            nextValue=hash.finish()!=baseline;
            if (!nextValue) {
                promoted=fragments;
                for (const auto& [slot,text]:updates) promoted[slot]=text;
                nextDifferent=0;
            }
        }
        // All allocation, projection and hashing completed before publication.
        for (auto& [slot,text]:updates) fragments[slot]=std::move(text);
        if (!promoted.empty()) clean=std::move(promoted);
        different=nextDifferent;value=nextValue;previous=accepted;return value;
    }
};

StudioWorkspaceDirtyProjection::StudioWorkspaceDirtyProjection(const ProbeState& scene,const Json& workspace)
    :impl_(std::make_unique<Impl>(scene,workspace,SceneSnapshot::fromState(scene))) {}
StudioWorkspaceDirtyProjection::~StudioWorkspaceDirtyProjection()=default;
const Json& StudioWorkspaceDirtyProjection::context() const { return impl_->context; }
std::optional<bool> StudioWorkspaceDirtyProjection::dirty(const SceneSnapshot::Ref& accepted) {
    try {return impl_->update(accepted);} catch (...) {return {};}
}

Json LibraryManager::Impl::studioWorkspaceModel(const ProbeState& scene,bool panelDetails) const {
    auto workspace=studioWorkspaceContext(catalog);
    const auto kind=workspace.value("kind",std::string("unsaved-preset"));
    Json model={{"kind",kind},{"id",workspace.value("id",std::string("studio-draft"))},{"sceneId",scene.sceneId},
        {"baseDevRevision",workspace.value("baseDevRevision",std::string{})},
        {"name",workspace.value("name",std::string("미저장 프리셋"))}};
    if (!panelDetails) return model;
    const auto baseline=workspace.value("baselineHash",std::string{});
    const auto currentHash=studioWorkspaceFingerprint(scene,kind);
    const bool dirty=baseline.empty()?(!scene.objects.empty() || !scene.links.empty()):baseline!=currentHash;
    std::size_t components=0;
    if (kind=="asset") for (const auto& object:scene.objects) {
        const auto value=objectJson(object).at("components");
        components+=value.at("basic").size()+value.at("custom").size();
    }
    Json scripts=Json::array(),instances=Json::array();
    if (kind=="asset") {
        const auto id=workspace.value("id",std::string{});
        const auto authoring=asset_script::readWorkspace(scene);
        if (!authoring.is_null()) {
            asset_script::validateWorkspace(scene,authoring);
            if (authoring.at("assetId")!=id) throw E_INVALIDARG;
            scripts=authoring.at("scripts");
            std::sort(scripts.begin(),scripts.end(),[](const Json& a,const Json& b){return a.at("order").get<unsigned>()<b.at("order").get<unsigned>();});
            const auto info=metadata(scene);
            const auto instance=std::find_if(info.at("instances").begin(),info.at("instances").end(),
                [&](const Json& value){return value.at("assetId")==id;});
            if (instance==info.at("instances").end()) throw E_INVALIDARG;
            for (auto& script:scripts) {
                script["definitionHash"]=textHash(script.dump());
                script["instanceId"]=instance->at("id");
                script["controls"]=Json::array();
                script["diagnostics"]=Json::array();
                const auto controls=userEditCheckedControls(script.at("userControls"),scene,false,&script["diagnostics"]);
                for (const auto& control:controls) {
                    auto shown=userEditResolvedControl(scene,userEditStableMapping(control),control,false,false);
                    if (shown) script["controls"].push_back(std::move(*shown));
                }
            }
        }
    }
    if (kind=="preset" || kind=="unsaved-preset") {
        const auto info=metadata(scene);std::set<ObjectId> actual;
        for (const auto& object:scene.objects) actual.insert(object.id);
        for (const auto& instance:info.at("instances")) {
            const auto assetId=instance.at("assetId").get<std::string>();auto name=assetId;
            for (const auto& asset:catalog.value("assets",Json::array())) if (asset.value("id",std::string{})==assetId) {name=asset.value("name",assetId);break;}
            Json ids=Json::array();bool available=true;std::set<ObjectId> tombstones;
            for (const auto& value:instance.value("tombstones",Json::array())) tombstones.insert(stateUnsigned(value));
            for (const auto& element:instance.at("elements").items()) {
                if (tombstones.contains(static_cast<ObjectId>(std::stoull(element.key())))) continue;
                const auto runtime=stateUnsigned(element.value());
                if (!actual.contains(runtime)) {available=false;continue;}ids.push_back(runtime);
            }
            if (ids.empty()) available=false;
            instances.push_back({{"instanceId",instance.at("id")},{"assetId",assetId},{"name",name},
                {"devRevision",instance.value("devRevision",std::string{})},{"hash",instance.at("hash")},
                {"objectIds",ids},{"available",available}});
        }
    }
    model.update(Json{{"dirty",dirty},{"currentFingerprint",currentHash},
        {"scripts",scripts},{"instances",instances},
        {"scriptSummary",{{"objects",kind=="asset"?scene.objects.size():0},
            {"components",components},{"links",kind=="asset"?scene.links.size():0}}}});
    return model;
}

Json LibraryManager::Impl::refreshDevelopmentPackPins(const std::string&) {
    // Public preset requirements refer to immutable definitions, independent of
    // the exact package selected locally at apply time.
    return Json::array();
}

LibraryResult LibraryManager::Impl::alignDevelopmentRevisions(const ProbeState& current) {
    // Catalog heads are aligned without editing the live scene or its dirty
    // authoring workspace. Historical packages and their exact pins remain.
    (void)current;
    Json changed=Json::array();
    for (auto& asset:catalog.at("assets")) {
        if (builtin_asset::isId(asset.at("id").get_ref<const std::string&>())) continue;
        const auto previous=revisionField(asset,"latestRevision");
        if (previous==developmentContentRevision) continue;
        const auto id=asset.at("id").get<std::string>();
        const auto source=versionPath(id,previous);
        (void)readPackage(source);
        const auto copy=makeStage()/L"asset";
        std::filesystem::copy(profile_detail::ioPath(profileReadPath(source)),profile_detail::ioPath(copy),
            std::filesystem::copy_options::recursive);
        auto manifest=readJson(copy/L"manifest.json");
        manifest["revision"]=developmentContentRevision;
        manifest["devRevision"]="r1.dev.40";
        manifest["createdAt"]=now();
        auto contract=contentContract(manifest);
        if (contract.origin.kind==content::OriginKind::Published) {
            contract.origin=content::deriveOrigin({contract.origin});
            manifest["contentContract"]=content::toJson(contract);
        }
        writeText(copy/L"manifest.json",manifest.dump(2));
        (void)readPackage(copy);
        const auto target=versionPath(id,developmentContentRevision);
        if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(target))) &&
            !mutableDevelopmentHead(developmentContentRevision,readJson(target/L"manifest.json")))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        profileStageDirectory(copy,target,!mutableDevelopmentHead(developmentContentRevision,manifest));
        const auto found=std::find_if(asset.at("revisions").begin(),asset.at("revisions").end(),
            [&](const Json& value){return revisionField(value,"revision")==previous;});
        if (found==asset.at("revisions").end()) throw E_INVALIDARG;
        auto descriptor=*found;
        descriptor["revision"]=developmentContentRevision;
        descriptor["devRevision"]="r1.dev.40";
        descriptor["createdAt"]=manifest.at("createdAt");
        copyContract(manifest,descriptor);
        storeRevisionDescriptor(asset["revisions"],descriptor);
        asset["latestRevision"]=developmentContentRevision;
        changed.push_back({{"kind","asset"},{"id",id},{"from",previous},{"to",developmentContentRevision},
            {"hash",manifest.at("hash")}});
    }
    if (changed.empty()) return {S_OK,L"개발 콘텐츠의 현재 개정이 이미 40입니다.",{}};
    saveCatalog();
    return {S_OK,L"현재 개발 카탈로그의 에셋을 개정 40으로 정렬했습니다.",{},Json::array(),std::move(changed)};
}

LibraryResult LibraryManager::Impl::saveWorkspace(const ProbeState& effective,const Json* requested) {
    const auto projected=gallery_scene::hasLayer(effective)?std::optional(gallery_scene::authoring(effective)):std::nullopt;
    const auto& current=projected?*projected:effective;
    const auto workspace=studioWorkspaceModel(current);
    if (!workspace.at("dirty").get<bool>() && (!requested ||
        (stringField(*requested,"action")=="studio.saveCurrent" &&
            !requested->contains("confirmAssetChangesToken"))))
        return {S_OK,L"저장할 변경이 없습니다.",{}};
    const auto kind=workspace.at("kind").get<std::string>();
    const auto id=workspace.at("id").get<std::string>();
    if (kind=="asset") {
        const auto info=metadata(current);
        for (const auto& instance:info.at("instances")) if (instance.at("assetId")!=id)
            return {E_INVALIDARG,L"에셋 "+wide(id)+L" 장면에 다른 에셋의 인스턴스가 있습니다. 대상 에셋만 남기세요.",{},Json::array(),Json::array(),"failed","WORKSPACE_FOREIGN_ASSET"};
        auto result=AssetManager::execute(*this,"asset.saveSceneRevision",id,
            requested?*requested:Json{{"action","asset.saveSceneRevision"},{"id",id}},current,{});
        if (FAILED(result.code) || !result.scene) return result;
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        persistDefaultAssetResources(*result.scene,current,result.diagnostics);
#endif
        const auto& asset=findAsset(id);
        catalog["studioWorkspace"]={{"kind","asset"},{"id",id},{"name",asset.at("name")},
            {"baseDevRevision","r1.dev."+std::to_string(revisionField(asset,"latestRevision"))},
            {"baselineHash",studioWorkspaceFingerprint(*result.scene,"asset")}};
        saveCatalog();
        return result;
    }
    if (kind!="preset" && kind!="unsaved-preset") throw E_INVALIDARG;
    auto command=requested?*requested:Json::object();
    command["action"]="preset.save";
    command["name"]=displayName(command,workspace.at("name").get<std::string>());
    auto result=PresetManager::execute(*this,"preset.save",{},command,current);
    if (FAILED(result.code)) return result;
    // Saving a portable preset leaves the current scene in charge of its values.
    catalog["studioWorkspace"]["baselineHash"]=studioWorkspaceFingerprint(current,kind);
    catalog["studioWorkspace"].erase("_baselineFingerprintDiagnostics");
    saveCatalog();
    return result;
}

LibraryResult LibraryManager::Impl::applyObjectEditorLayouts(const Json& command,const ProbeState& current) {
    if (command.at("sceneId")!=current.sceneId ||
        stateUnsigned(command.at("expectedGeneration"))!=current.generation) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    const auto& assetId=command.at("assetId").get_ref<const std::string&>();
    if (!safeId(assetId)) throw E_INVALIDARG;
    const auto active=studioWorkspaceModel(current);
    if (active.at("kind")!="asset" || active.at("id")!=assetId || active.at("baseDevRevision")!="r1.dev.40")
        return {E_ACCESSDENIED,L"현재 열려 있는 에셋의 r1.dev.40 작업에만 객체 편집 배치를 적용할 수 있습니다.",
            {},Json::array(),Json::array(),"failed","WORKSPACE_TARGET_MISMATCH"};
    if (revisionField(findAsset(assetId),"latestRevision")!=developmentContentRevision ||
        !canReplaceDevelopmentArtifact(developmentContentRevision,
            readJson(profileReadPath(versionPath(assetId,developmentContentRevision))/L"manifest.json"))) throw E_ACCESSDENIED;
    auto workspace=asset_script::readWorkspace(current);
    asset_script::validateWorkspace(current,workspace);
    if (workspace.at("assetId")!=assetId) throw E_ACCESSDENIED;

    const auto path=pathValue(command.at("path").get<std::string>());
    if (!path.is_absolute() || path.wstring().find(L'\0')!=std::wstring::npos ||
        _wcsicmp(path.extension().c_str(),L".json")) throw E_INVALIDARG;
    auto layouts=readObjectEditorLayoutFile(path);
    std::set<std::string> prefabIds;
    if (const auto* declaration=assetEditModeDeclaration(workspace.at("scripts"))) {
        for (const auto& prefab:parseAssetMenuDeclaration(*declaration).prefabs) prefabIds.insert(prefab.id);
        if (declaration->contains("publicObjects")) for (const auto& object:declaration->at("publicObjects"))
            prefabIds.insert(object.at("prefabId").get<std::string>());
        if (declaration->contains("retainedDefinitions")) for (const auto& retained:declaration->at("retainedDefinitions"))
            if (revisionField(retained,"sourceRevision")==developmentContentRevision)
                prefabIds.insert(retained.at("prefabId").get<std::string>());
    }
    editor_layouts::validate(layouts,objectEditorLayoutField,[&](const std::string& id) {return prefabIds.contains(id);});
    if (layouts.at("prefabs").empty()) {
        if (!workspace.erase(editor_layouts::workspaceKey)) return {S_OK,L"적용된 객체 편집 배치가 없습니다.",{}};
    } else {
        if (workspace.contains(editor_layouts::workspaceKey) && workspace.at(editor_layouts::workspaceKey)==layouts)
            return {S_OK,L"이미 이 객체 편집 배치가 적용되어 있습니다.",{}};
        workspace[editor_layouts::workspaceKey]=std::move(layouts);
    }
    auto candidate=current;
    asset_script::writeWorkspace(candidate,workspace);
    return {S_OK,L"현재 에셋 작업에 객체 편집 배치를 적용했습니다.",std::move(candidate)};
}

LibraryResult LibraryManager::Impl::openWorkspace(const Json& command,const ProbeState& current,bool reload) {
    const auto action=stringField(command,"action");
    const bool blank=action=="studio.openBlankScene";
    const bool asset=action=="asset.openForEditing";
    const auto targetKind=blank?"unsaved-preset":asset?"asset":"preset";
    const auto id=blank?std::string("studio-draft"):stringField(command,"id");
    const auto* target=blank?nullptr:asset?&findAsset(id):&findHudPack(id);
    const auto revision=target?revisionField(*target,"latestRevision"):0u;
    const auto targetName=target?target->at("name").get<std::string>():std::string("새 일반 장면");
    const auto dev=target?"r1.dev."+std::to_string(revision):std::string{};
    const auto active=studioWorkspaceModel(current);
    if (!blank && !reload && active.at("kind")==targetKind && active.at("id")==id && active.at("baseDevRevision")==dev)
        return {S_OK,L"이미 이 대상을 편집 중입니다.",{}};
    const auto decision=stringField(command,"decision");
    if (blank && !decision.empty() && decision!="save" && decision!="discard" && decision!="cancel") throw E_INVALIDARG;
    if (decision=="cancel") return {S_OK,L"대상 전환을 취소했습니다.",{}};
    if (active.at("dirty").get<bool>() && decision.empty())
        return {HRESULT_FROM_WIN32(ERROR_CANCELLED),L"현재 편집 대상이 변경되었습니다. 저장, 버리기 또는 돌아가기를 선택하세요.",
            {},Json::array(),Json::array({{{"kind","workspace-decision"},{"current",active},
                {"target",{{"kind",targetKind},{"id",id},{"devRevision",dev}}}}}),
            "confirmation_required","WORKSPACE_DECISION_REQUIRED"};
    ProbeState base=current;
    if (active.at("dirty").get<bool>() && decision=="save") {
        Json saveRequest{{"action","studio.saveCurrent"}};
        for (const auto* key:{"sceneId","expectedGeneration","confirmAssetChangesToken"})
            if (command.contains(key)) saveRequest[key]=command.at(key);
        auto saved=saveWorkspace(current,&saveRequest);
        if (FAILED(saved.code)) return saved;
        if (saved.scene) base=*saved.scene;
    } else if (active.at("dirty").get<bool>() && decision!="discard") throw E_INVALIDARG;
    ProbeState scene;
    scene.sceneId=blank?newStateIdentity():current.sceneId;scene.generation=current.generation;
    scene.nextObjectId=nextId(base);
    if (asset) {
        const auto [stable,manifest]=readPackage(versionPath(id,revision));
        addAssetInstance(scene,assetPin(id,revision,manifest),uuid());
        const auto info=metadata(scene);const auto& instance=info.at("instances").at(0);
        std::map<ObjectId,ObjectId> objects;
        for (const auto& entry:instance.at("elements").items()) objects.emplace(static_cast<ObjectId>(std::stoull(entry.key())),stateUnsigned(entry.value()));
        Json authoring={{"version",asset_script::workspaceVersion()},{"assetId",id},{"scripts",asset_script::remapDescriptors(manifest.at("assetScripts"),objects)}};
        if (manifest.contains(editor_layouts::dataKey))
            authoring[editor_layouts::workspaceKey]=manifest.at(editor_layouts::dataKey);
        asset_script::validateWorkspace(scene,authoring);asset_script::writeWorkspace(scene,authoring);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        if (revision==developmentContentRevision) applyDevelopmentGalleryDefaults(root,scene,manifest,objects);
#endif
    } else if (!blank) {
        const auto path=hudPackPath(id,revision);
        const auto plan=planHudPack(path,scene);
        const auto& summary=plan.at("diagnostics").at(0);
        if (summary.value("skippedPlacements",0u)>0 || summary.value("skippedDetailReferences",0u)>0 ||
            (!summary.value("applicablePlacements",0u) && !summary.value("applicableLocalObjects",0u) &&
                !summary.value("applicableDetailScenes",0u)))
            return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"프리셋의 모든 에셋을 편집 장면으로 열 수 없습니다. 현재 작업을 유지합니다.",
                {},Json::array(),plan.at("diagnostics"),"failed","WORKSPACE_PACK_INCOMPLETE"};
        scene=loadHudPackPackage(path,scene,plan);
    }
    preserveAppState(scene,current);
    if (FAILED(prepareSceneCandidate(scene))) throw std::wstring(L"선택한 대상을 편집 장면으로 열 수 없습니다. 현재 작업을 유지합니다.");
    catalog["studioWorkspace"]={{"kind",targetKind},{"id",id},{"name",targetName},
        {"baseDevRevision",dev},{"baselineHash",studioWorkspaceFingerprint(scene,targetKind)}};
    saveCatalog();
    return {S_OK,blank?L"빈 일반 장면을 열었습니다.":L"편집 대상을 열었습니다.",std::move(scene)};
}

namespace {
void writeAssetPackageArchive(const Path& path,const Path& directory,const Json& manifest) {
    ZipWriter zip(profile_detail::ioPath(path));
    const auto add=[&](const std::string& relative) {
        zip.addFile(relative,profile_detail::ioPath(profileReadPath(directory/pathValue(relative))));
    };
    add("manifest.json");
    add("scene.bin");
    if (objectEditorLayoutMember(manifest)) add(editor_layouts::member);
    for (const auto& script:manifest.at("scripts")) {
        const auto relative=script.at("path").get<std::string>();
        (void)asset_script::pathKey(relative);
        add(relative);
    }
    for (const auto& resource:manifest.at("resources")) {
        const auto relative=resource.at("path").get<std::string>();
        if (!safePackageName(relative)) throw E_INVALIDARG;
        add(relative);
    }
    zip.finish();
}
} // namespace

LibraryResult LibraryManager::Impl::exportAsset(const Json& command) {
    const auto id=stringField(command,"id");
    const auto& asset=findAsset(id);
    const auto revision=command.contains("devRevision")?studioRevision(command.at("devRevision").get<std::string>()):
        revisionField(asset,"latestRevision");
    const auto path=studioOutputPath(command,L".hudasset");
    const auto directory=versionPath(id,revision);
    const auto [scene,manifest]=readPackage(directory);
    if (manifest.at("assetId")!=id || manifest.at("devRevision")!="r1.dev."+std::to_string(revision)) throw E_INVALIDARG;
    bool registered=false;
    for (const auto& item:asset.at("revisions")) if (revisionField(item,"revision")==revision && item.at("hash")==manifest.at("hash")) registered=true;
    if (!registered) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    std::filesystem::create_directories(profile_detail::ioPath(path.parent_path()));
    const auto temporary=Path(path.wstring()+L".pending-"+wide(uuid()));
    writeAssetPackageArchive(temporary,directory,manifest);
    std::filesystem::rename(profile_detail::ioPath(temporary),profile_detail::ioPath(path));
    return {S_OK,L"에셋의 정확한 개발 개정을 내보냈습니다.",{},Json::array(),
        Json::array({{{"kind","asset-export"},{"file",pathText(path)},{"assetId",id},
            {"devRevision",manifest.at("devRevision")},{"hash",manifest.at("hash")}}})};
}

namespace {
void projectPortableDisplayAliases(ProbeState& scene,const Json& aliases,const ProbeState& authored,
    const Json& asset,Json info);
}

LibraryResult LibraryManager::Impl::exportBundle(const Json& command,const std::string& finalPresetId,unsigned finalPresetRevision) {
    if (command.contains("includeObjectLibrary") && !command.at("includeObjectLibrary").is_boolean()) throw E_INVALIDARG;
    const auto id=stringField(command,"id");
    const auto& pack=findHudPack(id);
    const auto revision=command.contains("devRevision")?studioRevision(command.at("devRevision").get<std::string>()):
        revisionField(pack,"latestRevision");
    const auto path=profile_detail::normalized(studioOutputPath(command,L"",true));
    const auto source=hudPackPath(id,revision);
    const auto manifest=readHudPackManifest(source);
    if (manifest.at("id")!=id || manifest.at("devRevision")!="r1.dev."+std::to_string(revision)) throw E_INVALIDARG;
    bool registered=false;
    for (const auto& item:pack.at("revisions")) if (revisionField(item,"revision")==revision && item.at("hash")==manifest.at("hash")) registered=true;
    if (!registered) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (manifest.contains("localScene")) {
        const auto name=pack.at("name").get<std::string>();
        struct RestoreCatalog {Json& live;Json saved;~RestoreCatalog(){live.swap(saved);}} restore{catalog,catalog};
        ProfileTransaction transaction(root,"preset.projectPublicBundle");
        if (profileCancellationProbe) transaction.cancellation(profileCancellationProbe);
        const ProbeState current;
        auto scene=loadLocalPresetScene(source,manifest,current,nullptr);
        const auto temporaryId=uuid();
        const auto devRevision="r1.dev."+std::to_string(developmentContentRevision);
        Json options={{"action","preset.save"},{"devRevision",devRevision}};
        if (manifest.contains("description")) options["description"]=manifest.at("description");
        const auto temporary=hudPackPath(temporaryId,developmentContentRevision);
        Json objectLibrary=Json::array();
        std::map<std::string,std::string> previews;
        if (command.value("includeObjectLibrary",false)) {
            if (const auto projection=command.find("sharedDisplayProjection");projection!=command.end()) {
                const auto& aliases=projection->at("aliases");
                auto info=metadata(scene);
                if (!projection->is_object() || projection->size()!=2 || projection->at("sourceHash")!=manifest.at("hash") ||
                    !aliases.is_object() || aliases.empty() || aliases.size()>stateLimits::objects || info.at("instances").size()!=1)
                    throw E_INVALIDARG;
                auto pin=info.at("instances").front();
                auto [authored,asset]=readExactInstancePackage(pin);
                projectPortableDisplayAliases(scene,aliases,authored,asset,std::move(info));
            }
            const auto& local=manifest.at("localScene");
            const auto sourceRoot=profile_detail::normalized(pathValue(local.at("sourceRoot").get<std::string>()));
            ZipReader archive(profile_detail::ioPath(profileReadPath(source)));
            const auto sanitizeLaunch=[](SavedObject& object) {
                auto& launch=object.basic.clickAction;
                if (launch && launch->type!=LaunchType::Object && launch->type!=LaunchType::DetailScene)
                    launch=LaunchAction{};
            };
            for (auto& object:scene.objects) sanitizeLaunch(object);
            for (const auto& record:local.at("objectLibrary")) {
                profileCancellationPoint();
                auto [fragment,context]=readLocalPresetItem(archive,record);
                rebaseLocalPresetScene(fragment,sourceRoot);
                Json roots=Json::array(),links=Json::object();
                for (const auto& root:context.at("roots"))
                    roots.push_back("object-"+std::to_string(stateUnsigned(root)));
                for (auto& object:fragment.objects) {
                    sanitizeLaunch(object);
                    auto& launch=object.basic.clickAction;
                    if (!launch || launch->type!=LaunchType::DetailScene) continue;
                    const auto name=narrow(launch->path);
                    links["object-"+std::to_string(object.id)]={{"name",name},
                        {"enabled",object.componentEnabled(ComponentType::ClickAction)}};
                    launch=LaunchAction{};
                }
                const auto itemId=record.at("id").get<std::string>();
                const auto itemName=record.at("name").get<std::string>();
                auto item=saveHudPackPackage({},fragment,itemId,itemName,options,{},nullptr,nullptr,true);
                item["roots"]=std::move(roots);
                item["detailLinks"]=std::move(links);
                if (context.value("useAssetDisplayHelpers",false)) item["useAssetDisplayHelpers"]=true;
                if (record.contains("previewHash")) {
                    auto png=archive.read(localItemFile(record,"preview.png"),128*1024);
                    item["previewHash"]=textHash(png);
                    previews.emplace(presetLibraryPreview(item),std::move(png));
                }
                objectLibrary.push_back(std::move(item));
            }
        }
        auto entry=saveHudPackPackage(temporary,scene,temporaryId,
            validPresetName(wide(name))?name:manifest.at("name").get<std::string>(),options,contentContract(manifest),
            &objectLibrary,&previews);
        catalog.at("presets").push_back(std::move(entry));
        auto thumbnail=preset_thumbnail::read(root,id);
        if (thumbnail.empty() && manifest.contains("thumbnail")) {
            ZipReader original(profile_detail::ioPath(profileReadPath(source)));
            thumbnail=original.read(preset_thumbnail::member,preset_thumbnail::byteLimit);
        }
        if (!thumbnail.empty())
            profile_detail::write(profileWritePath(preset_thumbnail::path(root,temporaryId),true),thumbnail);
        auto projected=command;
        projected["id"]=temporaryId;
        projected["devRevision"]=devRevision;
        auto result=exportBundle(projected,id,revision);
        if (SUCCEEDED(result.code)) appendPresetExportNameWarning(result.diagnostics,name,result.diagnostics.front().at("preset"));
        transaction.rollback();
        return result;
    }
    const auto plan=planHudPack(source,ProbeState{});
    const auto& summary=plan.at("diagnostics").front();
    if (summary.at("skippedPlacements").get<unsigned>() || !summary.at("applicablePlacements").get<unsigned>())
        return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"모든 공개 배치의 정의를 확인해야 내보낼 수 있습니다.",
            {},Json::array(),plan.at("diagnostics"),"failed","BUNDLE_INCOMPLETE"};
    struct BundleStage {
        Path parent,path;
        bool owned{};
        ~BundleStage() {
            if (owned) try {profile_detail::removeOwned(parent,path);} catch (...) {}
        }
    } stage{path.parent_path(),path.parent_path()/pathValue(".hud-bundle-"+uuid()+".pending")};
    profile_detail::ordinaryPath(stage.parent,stage.path);
    std::filesystem::create_directories(profile_detail::ioPath(stage.parent));
    if (!std::filesystem::create_directory(profile_detail::ioPath(stage.path)))
        throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    stage.owned=true;
    const auto presets=stage.path/L"presets";
    std::filesystem::create_directory(profile_detail::ioPath(presets));
    const auto prepared=presets/L"prepared.hudpreset";
    const auto catalogName=pack.at("name").get<std::string>();
    auto artifact=writeHudPackExport(source,manifest,catalogName,prepared);
    const auto& packages=plan.at("packages");
    Json entries=Json::array(),builtin=Json::array();
    std::set<std::string> seen;
    for (const auto& package:packages) {
        profileCancellationPoint();
        const auto assetId=package.at("assetId").get<std::string>();
        if (!seen.insert(assetId).second) throw E_UNEXPECTED;
        const auto assetRevision=revisionField(package,"revision");
        const auto directory=versionPath(assetId,assetRevision);
        if (directory!=pathValue(package.at("sourcePath").get<std::string>()))
            return {HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),L"내보낼 에셋 개정을 라이브러리에 설치해 주세요.",
                {},Json::array(),plan.at("diagnostics"),"failed","BUNDLE_ASSET_NOT_INSTALLED"};
        if (assetId==builtin_asset::id) {
            builtin.push_back({{"assetId",assetId},{"devRevision",package.at("devRevision")},{"hash",package.at("hash")}});
            continue;
        }
        entries.push_back({{"file","assets/"+assetId+"-"+std::to_string(assetRevision)+".hudasset"},
            {"assetId",assetId},{"devRevision",package.at("devRevision")},{"hash",package.at("hash")}});
    }
    auto preparedArtifact=prepared;
    const auto& requestedId=finalPresetId.empty()?id:finalPresetId;
    const auto requestedRevision=finalPresetId.empty()?revision:finalPresetRevision;
    if (artifact.at("id")!=requestedId || revisionField(artifact,"revision")!=requestedRevision) {
        const PresetResourceScratch scratch;
        preparedArtifact=presets/L"projected.hudpreset";
        {
            ZipReader input(profile_detail::ioPath(prepared));
            auto projected=readPresetArchiveManifest(input);
            const auto name=projected.at("name").get<std::string>();
            setCopiedPresetIdentity(projected,requestedId,name,requestedRevision);
            writeCopiedPresetArchive(input,projected,scratch.path,preparedArtifact);
            artifact=std::move(projected);
        }
        std::filesystem::remove(profile_detail::ioPath(prepared));
    }
    auto thumbnail=preset_thumbnail::read(root,id);
    attachPresetExportThumbnail(preparedArtifact,artifact,thumbnail);
    const auto presetFile="presets/"+artifact.at("id").get<std::string>()+"-"+
        std::to_string(revisionField(artifact,"revision"))+narrow(preset_format::packageExtension);
    profile_detail::move(preparedArtifact,stage.path/pathValue(presetFile),false);
    for (const auto& entry:entries) {
        profileCancellationPoint();
        Json assetCommand={{"id",entry.at("assetId")},{"devRevision",entry.at("devRevision")},
            {"path",pathText(stage.path/pathValue(entry.at("file").get<std::string>()))}};
        auto exported=exportAsset(assetCommand);
        if (FAILED(exported.code)) return exported;
        if (exported.diagnostics.at(0).at("hash")!=entry.at("hash"))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    Json descriptor={{"kind","bundle"},{"preset",{{"file",presetFile},{"id",artifact.at("id")},
        {"name",artifact.at("name")},{"devRevision",artifact.at("devRevision")},{"hash",artifact.at("hash")}}},
        {"assets",std::move(entries)}};
    if (!builtin.empty()) descriptor["builtinAssets"]=std::move(builtin);
    LibraryResult result{S_OK,L"프리셋과 고정된 에셋 개정을 내보냈습니다.",{},Json::array(),
        Json::array({std::move(descriptor)})};
    appendPresetExportNameWarning(result.diagnostics,catalogName,artifact);
    profileCancellationPoint();
    profile_detail::move(stage.path,path,false);
    stage.owned=false;
    return result;
}
