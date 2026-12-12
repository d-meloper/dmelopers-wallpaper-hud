// Internal Studio authoring; no public control or settings-window adapter.
#include "asset_prefab_variants.inl"

LibraryResult LibraryManager::Impl::setAssetCommonOption(const Json& command,const ProbeState& current) {
    if (command.at("sceneId")!=current.sceneId || stateUnsigned(command.at("expectedGeneration"))!=current.generation)
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    auto scene=current;
    const auto optionId=command.at("optionId").get<std::string>();
    const auto instanceId=command.at("instanceId").get<std::string>();
    auto info=metadata(scene);
    auto& instances=info.at("instances");
    auto instance=std::find_if(instances.begin(),instances.end(),[&](const Json& value){return value.at("id")==instanceId;});
    if (instance==instances.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    const auto active=catalog.value("studioWorkspace",Json::object());
    if (active.value("kind",std::string{})=="asset") {
        if (active.at("id")!=instance->at("assetId")) throw E_ACCESSDENIED;
        auto workspace=asset_script::readWorkspace(scene);
        asset_script::validateWorkspace(scene,workspace);
        bool found=false;
        for (auto& script:workspace.at("scripts")) if (script.contains("commonOptions"))
            for (auto& option:script.at("commonOptions")) if (option.at("id")==optionId) {
                option["defaultValue"]=asset_common::checkedValue(option.at("kind").get<std::string>(),command.at("value"));
                found=true;
            }
        if (!found) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        asset_script::writeWorkspace(scene,workspace);
        asset_common::applyDefaults(scene,workspace.at("scripts"));
    } else {
        const auto& definitions=instance->at("baseline").at("commonOptions");
        const auto option=std::find_if(definitions.begin(),definitions.end(),[&](const Json& value){return value.at("id")==optionId;});
        if (option==definitions.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        (*instance)["commonOptionOverrides"][optionId]=asset_common::checkedValue(option->at("kind").get<std::string>(),command.at("value"));
        asset_common::applyInstance(scene,*instance);
        setMetadata(scene,info);
    }
    if (const auto hr=prepareSceneCandidate(scene);FAILED(hr)) throw hr;
    return {S_OK,L"에셋 내부 공통 옵션을 변경했습니다.",std::move(scene)};
}

LibraryResult LibraryManager::Impl::recompileAssetSource(const Json& command,bool builtinCompiler) {
    const auto source=profileReadPath(pathValue(command.at("path").get<std::string>()));
    const auto output=profile_detail::normalized(pathValue(command.at("output").get<std::string>()));
    if (!source.is_absolute() || !output.is_absolute() ||
        std::filesystem::exists(profile_detail::ioPath(output))) throw E_INVALIDARG;
    const auto sourceText=profile_detail::normalized(source).wstring(),outputText=output.wstring();
    if (outputText.size()>=sourceText.size() &&
        CompareStringOrdinal(outputText.c_str(),static_cast<int>(sourceText.size()),sourceText.c_str(),static_cast<int>(sourceText.size()),TRUE)==CSTR_EQUAL &&
        (outputText.size()==sourceText.size() || outputText[sourceText.size()]==L'\\')) throw E_INVALIDARG;
    const auto manifestPath=source/L"manifest.json";
    if (fileHash(manifestPath)!=command.at("expectedManifestSha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    auto manifest=readJson(manifestPath);
    const auto assetId=manifest.at("assetId").get_ref<const std::string&>();
    if (builtin_asset::isId(assetId)!=builtinCompiler || (builtinCompiler && assetId!=builtin_asset::id)) throw E_ACCESSDENIED;
    if (manifest.value("format",std::string{})!="WallpaperHUD.Asset" || exactVersion(manifest)!=12 ||
        manifest.at("devRevision")!="r1.dev.40" || revisionField(manifest,"revision")!=developmentContentRevision ||
        (builtinCompiler?contentContract(manifest).origin.kind!=content::OriginKind::Local:
            !canReplaceDevelopmentArtifact(developmentContentRevision,manifest))) throw E_INVALIDARG;
    const auto& expected=command.at("expectedScripts");
    if (!expected.is_array() || expected.empty() || expected.size()!=manifest.at("scripts").size()) throw E_INVALIDARG;
    std::map<std::string,std::string> rawHashes;
    for (const auto& entry:expected) {
        if (!entry.is_object() || entry.size()!=2) throw E_INVALIDARG;
        const auto relative=entry.at("path").get<std::string>();(void)asset_script::pathKey(relative);
        if (!rawHashes.emplace(relative,entry.at("sha256").get<std::string>()).second) throw E_INVALIDARG;
    }
    validateAssetScriptInventory(source,manifest.at("scripts"));
    auto objectEditorLayouts=readObjectEditorLayouts(source,manifest);
    const auto variants=readAuthoringPrefabVariants(source,manifest);
    if (variants) {
        variants->applyLayouts(objectEditorLayouts);
        manifest.at(editor_layouts::manifestKey)["sha256"]=textHash(objectEditorLayouts.dump());
    }
    std::filesystem::create_directories(profile_detail::ioPath(output));
    if (!objectEditorLayouts.is_null()) writeText(output/pathValue(editor_layouts::member),objectEditorLayouts.dump());
    Json sourceDocuments=Json::array();
    for (auto& entry:manifest.at("scripts")) {
        const auto relative=entry.at("path").get<std::string>();
        if (!rawHashes.contains(relative) || fileHash(source/pathValue(relative))!=rawHashes.at(relative))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        auto document=readJson(source/pathValue(relative));
        if (variants) variants->apply(document);
        sourceDocuments.push_back(document);
        entry["sha256"]=textHash(document.dump());
        writeText(output/pathValue(relative),document.dump(2));
        if (fileHash(source/pathValue(relative))!=rawHashes.at(relative)) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    for (const auto& resource:manifest.at("resources")) {
        const auto relative=resource.at("path").get<std::string>();
        if (!safePackageName(relative)) throw E_INVALIDARG;
        const auto input=source/pathValue(relative),target=output/pathValue(relative);
        if (fileHash(input)!=resource.at("sha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
        std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
        std::filesystem::copy_file(profile_detail::ioPath(input),profile_detail::ioPath(target));
        if (fileHash(target)!=resource.at("sha256").get<std::string>() || fileHash(input)!=resource.at("sha256").get<std::string>())
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    if (fileHash(manifestPath)!=command.at("expectedManifestSha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (variants) variants->verifyInputs();
    auto contract=contentContract(manifest);
    std::erase(contract.requirements.requiredCapabilities,content::editInputBlockingCapability);
    addAscrtRequirement(contract);addUserControlsRequirement(contract);
    addScriptOptionRequirements(contract,sourceDocuments);
    manifest["contentContract"]=content::toJson(contract);
    const bool hasSourceDefinitions=std::any_of(sourceDocuments.begin(),sourceDocuments.end(),[](const Json& document) {
        const auto declaration=document.find("editMode");
        return declaration!=document.end() && (!declaration->value("publicObjects",Json::array()).empty() ||
            !declaration->value("retainedDefinitions",Json::array()).empty());
    });
    auto definitionSource=manifest.value(publicDefinitionTransformSourceField,Json::object());
    normalizeAssetLayoutTransforms(manifest.at("layouts"),hasSourceDefinitions?&definitionSource:nullptr);
    if (!definitionSource.empty()) {
        manifest[publicDefinitionTransformSourceField]=std::move(definitionSource);
        setDefinitionTransformSourceRequirement(contract,true);
        manifest["contentContract"]=content::toJson(contract);
    }
    // The native particle/audio declarations bind their scope while compiling.
    // Requirements are metadata; the logical script hash is already final.
    manifest["hash"]=textHash(assetScriptLogical(manifest).dump());
    const auto bundle=compileAssetScripts(output,manifest);
    contract.requirements=content::mergeRequirements(contract.requirements,sceneRequirements(bundle.scene,true));
    manifest["contentContract"]=content::toJson(contract);checkRuntime(manifest);
    const auto normalizedScene=normalizedAssetPackageScene(bundle.scene);
    writeSceneFile(output/L"scene.bin",normalizedScene);
    writeText(output/L"manifest.json",manifest.dump(2));
    const auto verified=readPackage(output);
    auto baseline=sceneJson(normalizedScene);
    baseline["commonOptions"]=asset_common::assetOptions(bundle.descriptors);
    return {S_OK,L"별도 출력에 에셋 소스를 다시 컴파일했습니다.",{},Json::array(),Json::array({{
        {"kind","asset-common-source-recompiled"},{"assetId",manifest.at("assetId")},
        {"devRevision",manifest.at("devRevision")},{"hash",verified.second.at("hash")},
        {"output",pathText(output)},{"baseline",std::move(baseline)},
        {"assetPublicDefinitions",bundle.publicDefinitions},
        {"assetScripts",bundle.descriptors},{"contentContract",manifest.at("contentContract")}}})};
}
