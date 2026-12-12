// Included by the authoring compiler. Installed packages contain ordinary prefabs and layouts.
namespace {
struct AuthoringPrefabVariants {
    Json baseMenu,baseLayouts,baseComponentControls;
    std::map<std::string,Json,std::less<>> overrides;
    asset_gallery::Defaults gallery;
    std::map<Path,std::string> inputs;

    void apply(Json& document) const {
        if (document.at("id")=="component") {
            document["componentControls"]=baseComponentControls;
            return;
        }
        if (document.at("id")!="edit-mode") return;

        auto& menu=document.at("editMode");
        auto& recipes=menu.at("prefabs");
        auto& controls=menu["prefabControls"];
        const auto& baseControls=baseMenu.at("prefabControls");
        for (const auto& [id,variant]:overrides) {
            const auto found=std::ranges::find_if(recipes,[&](const auto& recipe){return recipe.at("id")==id;});
            if (found==recipes.end()) throw E_INVALIDARG;

            auto recipe=templateFor(id);
            recipe["name"]=variant.at("name");
            if (const auto visual=variant.find("image");visual!=variant.end()) {
                const auto& galleryId=visual->at("galleryId").get_ref<const std::string&>();
                const auto* image=gallery.byId(galleryId);
                if (!image || image->highlightOnly || image->isSlotSkin()!=variant.contains("slotTargets")) throw E_INVALIDARG;
                const auto& priorResource=found->at("image").at("path").get_ref<const std::string&>();
                const auto* retained=gallery.prefabImage(id,pathValue(priorResource),image->isSlotSkin());
                // Keep a verified retained skin/resource on the declaration when it still represents this image.
                auto& appearance=recipe.at("image");
                appearance["path"]=retained && retained->id==galleryId?priorResource:image->resourcePath;
                appearance["width"]=visual->at("width");
                appearance["height"]=visual->at("height");
                if (visual->contains("scale")) appearance["scale"]=visual->at("scale");
                else appearance.erase("scale");
            }
            if (const auto targets=variant.find("slotTargets");targets!=variant.end()) {
                auto& slot=recipe.at("slotAppearance");
                slot["hoverReceiver"]=targets->at("hoverReceiver");
                slot["authoredSlots"]=targets->at("authoredSlots");
            }
            (void)edit_mode::detail::parsePrefab(recipe);
            *found=std::move(recipe);
            if (baseControls.contains(id)) controls[id]=baseControls.at(id);
            else controls.erase(id);
        }

        const auto& privateItem=baseMenu.at("slotItemPrefab").get_ref<const std::string&>();
        if (menu.at("slotItemPrefab")!=privateItem) throw E_INVALIDARG;
        const auto item=std::ranges::find_if(recipes,[&](const auto& recipe){return recipe.at("id")==privateItem;});
        if (item==recipes.end()) throw E_INVALIDARG;
        *item=templateFor(privateItem);
        (void)parseAssetMenuDeclaration(menu);
    }

    void applyLayouts(Json& layouts) const {
        auto& local=layouts.at("prefabs");
        for (const auto& [id,_]:overrides) {
            if (baseLayouts.contains(id)) local[id]=baseLayouts.at(id);
            else local.erase(id);
        }
    }

    void verifyInputs() const {
        for (const auto& [path,hash]:inputs)
            if (fileHash(path)!=hash) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }

    std::string inputFingerprint() const {
        Json files=Json::array();
        for (const auto& [path,hash]:inputs) files.push_back({{"path",pathText(path)},{"hash",hash}});
        return textHash(files.dump());
    }

    const Json& templateFor(std::string_view id) const {
        const auto& recipes=baseMenu.at("prefabs");
        const auto found=std::ranges::find_if(recipes,[&](const auto& recipe) {
            return recipe.at("id").template get_ref<const std::string&>()==id;
        });
        if (found==recipes.end()) throw E_INVALIDARG;
        return *found;
    }
};

std::optional<AuthoringPrefabVariants> readAuthoringPrefabVariants(const Path& source,const Json& manifest) {
    const auto declarations=source/L"prefab-variants.json";
    if (!std::filesystem::exists(profile_detail::ioPath(declarations))) return {};
    if (builtin_asset::isId(manifest.at("assetId").get_ref<const std::string&>()) ||
        !mutableDevelopmentHead(developmentContentRevision,manifest)) throw E_ACCESSDENIED;
    for (const auto* id:{"component","edit-mode"})
        if (std::ranges::none_of(manifest.at("scripts"),[&](const auto& script){return script.at("id")==id;})) throw E_INVALIDARG;

    AuthoringPrefabVariants result;
    const auto observe=[&](const Path& root,const Path& path) {
        profile_detail::ordinaryPath(root,path);
        result.inputs.emplace(path,fileHash(path));
    };
    observe(source,declarations);
    const auto document=readJson(declarations);
    if (!document.is_object() || document.size()!=4 || document.at("format")!="WallpaperHUD.AssetPrefabVariants" ||
        exactVersion(document)!=1 || document.at("baseAssetId").get_ref<const std::string&>()!=builtin_asset::id)
        throw E_INVALIDARG;

    const auto base=localContentAssets()/L"builtin-assets/revisions/r1.dev.40";
    const auto baseManifestPath=base/L"manifest.json";
    observe(base,baseManifestPath);
    const auto baseManifest=readJson(baseManifestPath);
    if (baseManifest.at("assetId").get_ref<const std::string&>()!=builtin_asset::id || exactVersion(baseManifest)!=12 ||
        baseManifest.at("devRevision")!="r1.dev.40" ||
        textHash(assetScriptLogical(baseManifest).dump())!=baseManifest.at("hash").get_ref<const std::string&>())
        throw E_INVALIDARG;
    const auto& scripts=baseManifest.at("scripts");
    const auto readScript=[&](const char* id) {
        const auto script=std::ranges::find_if(scripts,[&](const auto& row){return row.at("id")==id;});
        if (script==scripts.end()) throw E_INVALIDARG;
        const auto& relative=script->at("path").get_ref<const std::string&>();
        (void)asset_script::pathKey(relative);
        const auto scriptPath=base/pathValue(relative);
        observe(base,scriptPath);
        auto definitions=readJson(scriptPath);
        if (textHash(definitions.dump())!=script->at("sha256").get_ref<const std::string&>())
            throw HRESULT_FROM_WIN32(ERROR_CRC);
        return definitions;
    };
    observe(base,base/pathValue(editor_layouts::member));
    result.baseLayouts=readObjectEditorLayouts(base,baseManifest).at("prefabs");
    result.baseMenu=readScript("edit-mode").at("editMode");
    result.baseComponentControls=readScript("component").at("componentControls");
    result.gallery=asset_gallery::readPackage(manifest);

    const auto& variants=document.at("variants");
    if (!variants.is_array() || variants.size()+1!=result.baseMenu.at("prefabs").size()) throw E_INVALIDARG;
    for (const auto& variant:variants) {
        const bool image=variant.contains("image"),slot=variant.contains("slotTargets");
        if (!variant.is_object() || variant.size()!=2u+unsigned(image)+unsigned(slot)) throw E_INVALIDARG;
        const auto& id=variant.at("template").get_ref<const std::string&>();
        const auto& recipe=result.templateFor(id);
        if (result.baseMenu.at("slotItemPrefab")==id || image!=recipe.contains("image") ||
            slot!=recipe.contains("slotAppearance")) throw E_INVALIDARG;
        if (image) {
            const auto& visual=variant.at("image");
            if (!visual.is_object() || visual.size()!=3u+unsigned(visual.contains("scale")) ||
                !visual.at("galleryId").is_string() || !visual.contains("width") || !visual.contains("height")) throw E_INVALIDARG;
        }
        if (slot) {
            const auto& targets=variant.at("slotTargets");
            if (!targets.is_object() || targets.size()!=2 || !targets.contains("hoverReceiver") ||
                !targets.contains("authoredSlots")) throw E_INVALIDARG;
        }
        if (!result.overrides.emplace(id,variant).second) throw E_INVALIDARG;
    }
    result.verifyInputs();
    return result;
}
} // namespace
