// Included by asset_library.cpp inside namespace hud.
void LibraryManager::initializeBuiltinAsset(std::string_view archive,std::string_view receipt) {
    impl_->builtinAssetPin=nullptr;
    if (!impl_->writable) return;
    if (archive.empty() || receipt.empty() || receipt.size()>4096) throw E_INVALIDARG;
    auto pin=Json::parse(receipt);
    if (!pin.is_object() || pin.size()!=3 || pin.at("assetId").get_ref<const std::string&>()!=builtin_asset::id ||
        !isPrefabDigest(pin.at("hash").get_ref<const std::string&>())) throw E_INVALIDARG;
    const auto revision=studioRevision(pin.at("devRevision").get_ref<const std::string&>());
    const auto directory=impl_->versionPath(std::string(builtin_asset::id),revision);
    const auto version=content::wallpaperHudRuntime().hudVersion;

    for (const auto& entry:impl_->catalog.at("assets")) {
        if (entry.at("id").get_ref<const std::string&>()!=builtin_asset::id || entry.value("deleted",false)) continue;
        for (const auto& descriptor:entry.at("revisions")) {
            if (entry.at("latestRevision")!=revision || descriptor.value("builtinAppVersion",std::string{})!=version ||
                descriptor.at("devRevision")!=pin.at("devRevision") ||
                descriptor.at("hash")!=pin.at("hash")) continue;
            profile_detail::ordinaryPath(impl_->root,directory);
            try {
                const auto manifest=impl_->inspectAssetRevision(directory,AssetRevisionStorage::Installed).second;
                if (manifest.at("assetId")==pin.at("assetId") && manifest.at("devRevision")==pin.at("devRevision") &&
                    manifest.at("hash")==pin.at("hash") &&
                    content::toJson(contentContract(descriptor))==content::toJson(contentContract(manifest))) {
                    checkRuntime(manifest);
                    impl_->builtinAssetPin=std::move(pin);
                    return;
                }
            } catch (HRESULT code) {
                if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            } catch (const std::bad_alloc&) { throw; }
              catch (...) { /* The verified embedded package supplies the repair candidate. */ }
            break;
        }
        break;
    }

    auto previousCatalog=impl_->catalog;
    try {
        ProfileTransaction transaction(impl_->root,"app.builtinAsset");
        const auto package=profileScratchDirectory()/L"builtin.hudasset";
        profile_detail::write(package,std::string(archive));
        struct DevelopmentScope {
            bool& value;
            const bool before;
            ~DevelopmentScope() { value=before; }
        } scope{impl_->allowDevelopmentBundleRefresh,impl_->allowDevelopmentBundleRefresh};
#if !defined(HUD_DISTRIBUTION_BUILD) || !HUD_DISTRIBUTION_BUILD
        impl_->allowDevelopmentBundleRefresh=true;
#endif
        (void)impl_->installAssetZip(package,&pin,nullptr,version);
        transaction.prepare();
        transaction.commit();
        impl_->builtinAssetPin=std::move(pin);
    } catch (...) {
        impl_->catalog=std::move(previousCatalog);
        throw;
    }
}

#if defined(HUD_BUILTIN_ASSET_COMPILER) && HUD_BUILTIN_ASSET_COMPILER
void LibraryManager::compileBuiltinAsset(const Path& source,const Path& archive,const Path& receipt) {
    if (!source.is_absolute() || !archive.is_absolute() || !receipt.is_absolute()) throw E_INVALIDARG;
    const auto root=profile_detail::normalized(archive.parent_path());
    if (root!=profile_detail::normalized(receipt.parent_path())) throw E_INVALIDARG;
    struct OwnedBuildStage {
        Path root,directory;
        bool created{};
        ~OwnedBuildStage() {
            if (created) try { profile_detail::removeOwned(root,directory); } catch (...) {}
        }
    } stage{root,root/(L"builtin-compiler-"+wide(uuid()))};
    profile_detail::ordinaryPath(root,stage.directory);
    std::filesystem::create_directories(profile_detail::ioPath(root));
    if (!std::filesystem::create_directory(profile_detail::ioPath(stage.directory)))
        throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    stage.created=true;

    const auto manifestFile=source/L"manifest.json";
    const auto manifestHash=fileHash(manifestFile);
    const auto manifest=readJson(manifestFile);
    if (manifest.at("assetId").get_ref<const std::string&>()!=builtin_asset::id) throw E_INVALIDARG;
    auto scripts=Json::array();
    for (const auto& script:manifest.at("scripts")) {
        const auto relative=script.at("path").get<std::string>();
        (void)asset_script::pathKey(relative);
        scripts.push_back({{"path",relative},{"sha256",fileHash(source/pathValue(relative))}});
    }
    const auto compiled=stage.directory/L"compiled";
    const LibraryManager compiler(stage.directory/L"profile");
    const auto result=compiler.impl_->recompileAssetSource({{"path",pathText(source)},{"output",pathText(compiled)},
        {"expectedManifestSha256",manifestHash},{"expectedScripts",std::move(scripts)}},true);
    if (FAILED(result.code)) throw result.code;

    const auto compiledManifest=readJson(compiled/L"manifest.json");
    const auto package=stage.directory/L"builtin.hudasset";
    const auto pinFile=stage.directory/L"pin.json";
    writeAssetPackageArchive(package,compiled,compiledManifest);
    profile_detail::write(pinFile,Json{{"assetId",compiledManifest.at("assetId")},
        {"devRevision",compiledManifest.at("devRevision")},{"hash",compiledManifest.at("hash")}}.dump(2));
    profile_detail::move(package,archive);
    profile_detail::move(pinFile,receipt);
}
#endif
