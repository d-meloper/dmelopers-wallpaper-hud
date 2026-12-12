namespace {
unsigned studioRevision(const std::string& value) {
    constexpr std::string_view prefix="r1.dev.";
    if (value.rfind(prefix,0)!=0 || value.size()<=prefix.size()) throw E_INVALIDARG;
    unsigned revision=0;
    for (std::size_t index=prefix.size();index<value.size();++index) {
        const auto digit=value[index];
        if (digit<'0' || digit>'9' || revision>(1000000u-static_cast<unsigned>(digit-'0'))/10u) throw E_INVALIDARG;
        revision=revision*10u+static_cast<unsigned>(digit-'0');
    }
    if (!revision || value!="r1.dev."+std::to_string(revision)) throw E_INVALIDARG;
    return revision;
}
} // namespace

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
#include "native/domains/assets/managers/studio_workspace_authoring.inl"
#endif

LibraryResult LibraryManager::Impl::applyBundledPack(const Json& command,const ProbeState& current) {
    const auto path=pathValue(command.at("path").get<std::string>());
    if (!path.is_absolute() || path.filename()!=L"bundle.json") throw E_INVALIDARG;
    const auto bundle=readJson(path);
    if (bundle.value("format",std::string{})!="WallpaperHUD.Bundle" || exactVersion(bundle)!=preset_format::bundleVersion) throw E_INVALIDARG;
    const auto buildId=bundle.at("buildId").get<std::string>();
    if (buildId.empty() || buildId.size()>256) throw E_INVALIDARG;
    const auto bundleHash=fileHash(path);
    if (catalog.value("appliedBundleBuildId",std::string{})==buildId) {
        if (catalog.value("appliedBundleHash",std::string{})!=bundleHash)
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        return {S_OK,L"이 빌드의 프리셋은 이미 적용했습니다. 현재 사용자 편집을 유지합니다.",{}};
    }
    const auto sourceFile=[&](const std::string& relative) {
        if (!safePackageName(relative)) throw E_INVALIDARG;
        return path.parent_path()/pathValue(relative);
    };
    const auto& pack=bundle.at("preset");
    const auto packId=pack.at("id").get<std::string>();
    const auto revision=studioRevision(pack.at("devRevision").get<std::string>());
    const auto packSource=sourceFile(pack.at("file").get<std::string>());
    if (!safeId(packId) || _wcsicmp(packSource.extension().c_str(),preset_format::packageExtension)) throw E_INVALIDARG;
    // Establish the same-composition scope before installing any mutable 40.
    // This validates incoming identity without treating an arbitrary user import
    // as permission to replace a registered development artifact.
    ZipReader incomingZip(profile_detail::ioPath(profileReadPath(packSource)));
    auto incoming=readPresetArchiveManifest(incomingZip);
    if (incoming.at("id").get<std::string>()!=packId ||
        incoming.at("devRevision").get<std::string>()!=pack.at("devRevision").get<std::string>() ||
        revisionField(incoming,"revision")!=revision || incoming.at("hash")!=pack.at("hash")) throw E_INVALIDARG;
    auto settings=validatePresetArchive(incomingZip,incoming);
    if (!settings.is_null()) incoming["_settings"]=std::move(settings);
    Json members=Json::array();
    for (const auto& reference:incoming.at("instances"))
        members.push_back({{"instanceId",reference.at("instanceId")},{"assetId",reference.at("assetId")}});
    const auto memberPairs=[](const Json& values) {
        if (!values.is_array()) throw E_INVALIDARG;
        std::set<std::pair<std::string,std::string>> pairs;
        std::set<std::string> instances;
        for (const auto& value:values) {
            const auto instance=value.at("instanceId").get<std::string>();
            const auto asset=value.at("assetId").get<std::string>();
            if (!safeId(instance) || !safeId(asset) || !instances.insert(instance).second) throw E_INVALIDARG;
            pairs.emplace(instance,asset);
        }
        return pairs;
    };
    const auto before=metadata(current);
    bool preserve=false;
    if (before.contains("presetBinding") && before["presetBinding"].is_object()) {
        const auto& binding=before.at("presetBinding");
        if (binding.value("id",std::string{})==packId &&
            binding.value("devRevision",std::string{})==incoming.at("devRevision").get<std::string>())
            preserve=memberPairs(binding.at("members"))==memberPairs(members);
    }
    bool allowRefresh=false;
#if !defined(HUD_DISTRIBUTION_BUILD) || !HUD_DISTRIBUTION_BUILD
    allowRefresh=preserve && revision==developmentContentRevision;
#endif
    struct BundleRefreshScope {
        bool& flag; bool previous;
        BundleRefreshScope(bool& value,bool allow):flag(value),previous(value) {flag=allow;}
        ~BundleRefreshScope() {flag=previous;}
    } refreshScope(allowDevelopmentBundleRefresh,allowRefresh);
    std::map<std::string,Json> expectedPins;
    std::set<std::string> bundledAssets,requiredAssets;
    for (const auto& requirement:incoming.at("assetRequirements"))
        requiredAssets.insert(requirement.at("assetId").get<std::string>());
    const auto& assets=bundle.at("assets");
    if (!assets.is_array()) throw E_INVALIDARG;
    for (const auto& entry:assets) {
        const auto assetId=entry.at("assetId").get<std::string>();
        const auto dev=entry.at("devRevision").get<std::string>();
        studioRevision(dev);
        const auto source=sourceFile(entry.at("file").get<std::string>());
        if (!safeId(assetId) || assetId==builtin_asset::id || !bundledAssets.insert(assetId).second || !requiredAssets.contains(assetId) ||
            _wcsicmp(source.extension().c_str(),L".hudasset")) throw E_INVALIDARG;
        Json expected={{"assetId",assetId},{"devRevision",dev},{"hash",entry.at("hash")}};
        installAssetZip(source,&expected);
        expectedPins.emplace(assetId,std::move(expected));
    }
    const auto builtin=bundle.find("builtinAssets");
    if (builtin!=bundle.end()) {
        if (!builtin->is_array() || builtin->size()!=1) throw E_INVALIDARG;
        const auto& pin=builtin->front();
        const std::string assetId(builtin_asset::id);
        if (!pin.is_object() || pin.size()!=3 || pin.at("assetId")!=assetId ||
            !isPrefabDigest(pin.at("hash").get_ref<const std::string&>()) ||
            !requiredAssets.contains(assetId) || !bundledAssets.insert(assetId).second) throw E_INVALIDARG;
        if (builtinAssetPin!=pin) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto number=studioRevision(pin.at("devRevision").get<std::string>());
        const auto& card=findAsset(assetId);
        if (!std::ranges::any_of(card.at("revisions"),[&](const Json& saved) {
            return revisionField(saved,"revision")==number && saved.at("hash")==pin.at("hash") &&
                !saved.value("builtinAppVersion",std::string{}).empty();
        })) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        expectedPins.emplace(assetId,pin);
    }
    if (bundledAssets!=requiredAssets) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    importHudPackZip(packSource);
    const auto saved=readHudPackManifest(hudPackPath(packId,revision));
    if (saved.at("id")!=packId || saved.at("devRevision")!=pack.at("devRevision") || saved.at("hash")!=pack.at("hash"))
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    const auto source=hudPackPath(packId,revision);
    const auto plan=planHudPack(source,current,true,nullptr,&expectedPins);
    const auto& summary=plan.at("diagnostics").at(0);
    if (summary.value("skippedPlacements",0u)>0 || !summary.value("applicablePlacements",0u))
        return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"묶음의 일부 에셋을 적용할 수 없어 기존 장면을 유지합니다.",
            {},Json::array(),plan.at("diagnostics"),"failed","BUNDLE_INCOMPLETE"};
    const auto& packages=plan.at("packages");
    if (packages.size()!=expectedPins.size() || std::ranges::any_of(packages,[&](const Json& candidate) {
        const auto pin=expectedPins.find(candidate.at("assetId").get_ref<const std::string&>());
        return pin==expectedPins.end() || candidate.at("devRevision")!=pin->second.at("devRevision") ||
            candidate.at("hash")!=pin->second.at("hash");
    })) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    auto bundleDiagnostics=plan.at("diagnostics");
    ProbeState scene;
    if (preserve) {
        // A rebuild of the same preset composition updates content through the
        // existing three-way instance merge, rather than reapplying its layout.
        scene=current;
        for (const auto& member:members) {
            const auto instanceId=member.at("instanceId").get<std::string>();
            for (const auto& instance:before.at("instances")) {
                if (instance.value("id",std::string{})!=instanceId) continue;
                if (instance.at("assetId")!=member.at("assetId")) throw E_INVALIDARG;
                if (builtin!=bundle.end()) {
                    const auto& pin=builtin->front();
                    if (instance.at("assetId")==pin.at("assetId") &&
                        (instance.at("devRevision")!=pin.at("devRevision") || instance.at("hash")!=pin.at("hash")))
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                }
            }
        }
        // Refresh every surviving instance of a changed bundled 40, including
        // user-added duplicates. Otherwise its stored hash would point at the
        // replaced directory and its public bindings would become unavailable.
        for (const auto& instance:before.at("instances")) {
            const auto instanceId=instance.at("id").get<std::string>();
            const auto assetId=instance.at("assetId").get<std::string>();
            const auto pin=expectedPins.find(assetId);
            if (pin==expectedPins.end() || builtin_asset::isId(assetId) ||
                pin->second.at("devRevision")!=instance.value("devRevision",std::string{}) ||
                studioRevision(pin->second.at("devRevision").get<std::string>())!=developmentContentRevision ||
                instance.value("hash",std::string{})==pin->second.at("hash").get<std::string>()) continue;
            Json update={{"action","asset.update"},{"id",assetId},{"instanceId",instanceId},
                {"revision",developmentContentRevision},{"mode","preserve"},
                {"layoutId",instance.value("layoutId",std::string("default"))}};
            auto refreshed=AssetManager::execute(*this,"asset.update",assetId,update,scene,{});
            if (FAILED(refreshed.code)) return refreshed;
            if (!refreshed.scene) throw E_UNEXPECTED;
            if (refreshed.diagnostics.is_array())
                for (const auto& value:refreshed.diagnostics) bundleDiagnostics.push_back(value);
            scene=std::move(*refreshed.scene);
        }
        auto info=metadata(scene);
        info["presetBinding"]=presetBinding(incoming,std::move(members));
        setMetadata(scene,info);
    } else if (plan.contains("objectLibraryPlans")) {
        scene=loadHudPackPackage(source,current,plan,&bundleDiagnostics,true);
    } else scene=loadHudPackPackage(source,current,plan);
    catalog["appliedBundleBuildId"]=buildId;
    catalog["appliedBundleHash"]=bundleHash;
    saveCatalog();
    return {S_OK,preserve?L"기존 사용자 값과 배치를 유지하며 같은 프리셋의 내용을 갱신했습니다.":
        L"이 빌드의 프리셋을 처음 실행에서 한 번 적용했습니다.",std::move(scene),Json::array(),std::move(bundleDiagnostics)};
}
