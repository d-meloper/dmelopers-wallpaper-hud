// One-time Studio update for the replaced Sponge HUD slot declarations.
namespace {
constexpr auto spongeSlotMigrationAssetId="a2af8693-a441-4d3c-978b-39533db744b1";

struct SpongeSlotMigration {
    edit_mode::PrefabDefinition prefab;
    Json recipe,controls,layout,generalLayout,previous;
    std::map<ObjectId,std::string> authored;
    std::map<std::string,std::optional<ObjectId>> retired;
    std::set<std::string> definitionIds;

    std::string destination(const std::string& old,bool original) const {
        const auto found=retired.find(old);
        if (found==retired.end()) throw E_INVALIDARG;
        return original && found->second?authored.at(*found->second):prefab.id;
    }
};

std::optional<SpongeSlotMigration> planSpongeSlotMigration(const AssetScriptBundle& source,const Json& previous) {
    if (previous.at("assetId")!=spongeSlotMigrationAssetId ||
        !mutableDevelopmentHead(revisionField(previous,"revision"),previous)) return {};
    const auto* incoming=assetEditModeDeclaration(source.descriptors);
    const auto* installed=assetEditModeDeclaration(previous.at("assetScripts"));
    if (!incoming || !installed || !previous.contains(assetPublicDefinitionsKey)) return {};
    const auto menu=parseAssetMenuDeclaration(*incoming);
    const auto oldMenu=parseAssetMenuDeclaration(*installed);
    const auto recipe=std::ranges::find(menu.prefabs,std::string("bubble-slot"),&edit_mode::PrefabDefinition::id);
    if (recipe==menu.prefabs.end() || !recipe->slotAppearance ||
        std::ranges::find(oldMenu.prefabs,recipe->id,&edit_mode::PrefabDefinition::id)!=oldMenu.prefabs.end()) return {};
    const auto legacy=[](std::string_view id) {return id=="slot-object" || id=="editable-slot-object";};
    if (!std::ranges::any_of(oldMenu.prefabs,[&](const auto& row){return legacy(row.id);}))
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    SpongeSlotMigration result;
    result.prefab=*recipe;
    result.previous=previous;
    result.recipe=*std::ranges::find_if(incoming->at("prefabs"),[&](const Json& row){return row.at("id")==recipe->id;});
    result.controls=incoming->at("prefabControls").at(recipe->id);
    const auto& layouts=source.objectEditorLayouts.at("prefabs");
    result.layout=layouts.at(recipe->id);
    const auto existing=previous.find(editor_layouts::dataKey);
    if (const auto general=layouts.find("general-object");general!=layouts.end() &&
        (existing==previous.end() || !existing->at("prefabs").contains("general-object"))) result.generalLayout=*general;
    for (const auto& entry:incoming->at("publicObjects")) {
        const auto id=stateUnsigned(entry.at("objectId"));
        if (std::ranges::find(recipe->slotAppearance->authoredSlots,id)!=recipe->slotAppearance->authoredSlots.end())
            result.authored.emplace(id,entry.at("prefabId").get<std::string>());
    }
    if (result.authored.size()!=recipe->slotAppearance->authoredSlots.size()) throw E_INVALIDARG;
    std::set<ObjectId> targets;
    for (const auto& old:previous.at(assetPublicDefinitionsKey)) {
        if (revisionField(old,"sourceRevision")!=developmentContentRevision) continue;
        const auto id=old.at("prefabId").get<std::string>();
        const auto authored=old.contains("sourceObjectId")?
            std::optional{stateUnsigned(old.at("sourceObjectId"))}:std::nullopt;
        if (authored?!result.authored.contains(*authored):!legacy(id)) continue;
        const auto object=jsonObject(old.at("object"));
        if (!object.custom.slot || !object.componentEnabled(ComponentType::Slot)) throw E_INVALIDARG;
        if (authored) targets.insert(*authored);
        result.retired.emplace(id,authored);
        result.definitionIds.insert(id);
    }
    if (targets.size()!=result.authored.size() || result.retired.empty()) throw E_INVALIDARG;
    return result;
}

void mergeSpongeSlotDeclarations(Json& command,const SpongeSlotMigration& migration,
    const std::map<ObjectId,ObjectId>* runtimeToStable=nullptr) {
    auto& scripts=command.at("assetScripts");
    const auto owner=std::ranges::find_if(scripts,[](const Json& script){return script.contains("editMode");});
    if (owner==scripts.end()) throw E_INVALIDARG;
    auto& editMode=owner->at("editMode");
    auto& recipes=editMode.at("prefabs");
    const auto first=std::ranges::find_if(recipes,[&](const Json& row) {
        const auto found=migration.retired.find(row.at("id").get<std::string>());
        return found!=migration.retired.end() && !found->second;
    });
    if (first==recipes.end()) throw E_INVALIDARG;
    *first=migration.recipe;
    for (auto row=recipes.begin();row!=recipes.end();)
        if (migration.definitionIds.contains(row->at("id").get<std::string>())) row=recipes.erase(row);
        else ++row;
    auto& controls=editMode["prefabControls"];
    if (controls.is_null()) controls=Json::object();
    auto& layouts=command[editor_layouts::workspaceKey];
    if (layouts.is_null()) layouts={{"format","WallpaperHUD.ObjectEditorLayouts"},
        {"version",1},{"prefabs",Json::object()}};
    auto& layoutPrefabs=layouts.at("prefabs");
    for (const auto& [key,source]:migration.retired) {
        if (!source) controls.erase(key);
        const auto previousLayout=layoutPrefabs.find(key);
        if (previousLayout==layoutPrefabs.end()) continue;
        if (source && !layoutPrefabs.contains(migration.authored.at(*source)))
            layoutPrefabs[migration.authored.at(*source)]=*previousLayout;
        if (!source || key!=migration.authored.at(*source)) layoutPrefabs.erase(key);
    }
    controls[migration.prefab.id]=migration.controls;
    if (!layoutPrefabs.contains(migration.prefab.id)) layoutPrefabs[migration.prefab.id]=migration.layout;
    if (!migration.generalLayout.is_null() && !layoutPrefabs.contains("general-object"))
        layoutPrefabs["general-object"]=migration.generalLayout;
    for (auto& entry:editMode.at("publicObjects")) {
        auto id=stateUnsigned(entry.at("objectId"));
        if (runtimeToStable) {
            const auto stable=runtimeToStable->find(id);
            if (stable==runtimeToStable->end()) continue;
            id=stable->second;
        }
        const auto found=migration.authored.find(id);
        if (found!=migration.authored.end()) entry["prefabId"]=found->second;
    }
    if (const auto retained=editMode.find("retainedDefinitions");retained!=editMode.end()) {
        for (auto row=retained->begin();row!=retained->end();)
            if (revisionField(*row,"sourceRevision")==developmentContentRevision &&
                migration.definitionIds.contains(row->at("prefabId").get<std::string>())) row=retained->erase(row);
            else ++row;
        if (retained->empty()) editMode.erase("retainedDefinitions");
    }
}

const asset_gallery::Image* findSpongeSlotSkin(const asset_gallery::Defaults& gallery,const Path& oldPath) {
    if (const auto* skin=gallery.slotSkin(oldPath)) return skin;
    const auto file=oldPath.filename();
    if (!file.empty()) for (const auto& image:gallery.images) {
        if (image.highlightId.empty()) continue;
        const auto* highlight=gallery.byId(image.highlightId);
        if (highlight && file==pathValue(highlight->runtimeFile)) return &image;
    }
    return nullptr;
}

const asset_gallery::Image& spongeSlotSkin(const asset_gallery::Defaults& gallery,const edit_mode::PrefabDefinition& prefab,
    const Path& oldPath) {
    if (const auto* skin=findSpongeSlotSkin(gallery,oldPath)) return *skin;
    const auto* fallback=gallery.slotSkin(pathValue(prefab.image->path));
    if (!fallback) throw E_INVALIDARG;
    return *fallback;
}

const asset_gallery::Image& migrateSpongeSlotSurface(SavedObject& object,const SpongeSlotMigration& migration,
    const asset_gallery::Defaults& gallery,const Path& profileRoot,ObjectId hoverReceiver) {
    if (!object.custom.slot || !object.componentEnabled(ComponentType::Slot)) throw E_INVALIDARG;
    const auto& skin=spongeSlotSkin(gallery,migration.prefab,object.basic.image?Path(object.basic.image->path):Path{});
    const auto density=object.basic.image && object.basic.image->nineSlice.enabled?object.basic.image->nineSlice.borderDensity:1.0;
    if (!object.basic.image) object.basic.image.emplace();
    auto& image=*object.basic.image;
    image.path=asset_resource_paths::retainedImagePath(profileRoot,skin.runtimeFile,skin.sha256).wstring();
    image.width=object.transform.width;
    image.height=object.transform.height;
    image.nineSlice=*skin.nineSlice;
    image.nineSlice.borderDensity=density;
    image.pixelGrid=0;
    object.basic.hoverFeedback=migration.prefab.slotAppearance->feedback;
    if (!object.basic.hoverSend) object.basic.hoverSend.emplace();
    auto& targets=object.basic.hoverSend->targetIds;
    if (std::ranges::find(targets,hoverReceiver)==targets.end()) targets.push_back(hoverReceiver);
    return skin;
}

void clearSpongeSlotResourceChoice(Json& info,const std::string& instance,std::optional<ObjectId> stable,ObjectId runtime) {
    const auto layer=info.find(resource_layers::selectionKey);
    if (layer==info.end()) return;
    if (stable && layer->contains("instances")) {
        auto& instances=layer->at("instances");
        if (const auto owner=instances.find(instance);owner!=instances.end()) {
            auto& objects=owner->at("objects");
            if (const auto entry=objects.find(std::to_string(*stable));entry!=objects.end()) {
                entry->erase("image");
                if (entry->empty()) objects.erase(entry);
            }
            if (objects.empty()) instances.erase(owner);
        }
    }
    if (layer->contains("authoredObjects")) {
        auto& objects=layer->at("authoredObjects");
        if (const auto entry=objects.find(std::to_string(runtime));entry!=objects.end()) {
            if (entry->at("assetId")!=spongeSlotMigrationAssetId) throw E_INVALIDARG;
            objects.erase(entry);
        }
        if (objects.empty()) layer->erase("authoredObjects");
    }
    if (!layer->contains("authoredObjects") && (!layer->contains("instances") || layer->at("instances").empty()))
        info.erase(layer);
}
}
