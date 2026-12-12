// Exact package payloads for instances that still use a replaced development head.
namespace {
bool developmentSnapshotPin(const Json& pin) {
#if defined(HUD_DISTRIBUTION_BUILD) && HUD_DISTRIBUTION_BUILD
    (void)pin; return false;
#else
    if (revisionField(pin,"revision")!=developmentContentRevision || !pin.contains("contentContract")) return false;
    const auto kind=contentContract(pin).origin.kind;
    return kind==content::OriginKind::Local || kind==content::OriginKind::Derived;
#endif
}
bool snapshotPackageMatches(const Json& pin,const Json& manifest) {
    return pin.at("assetId")==manifest.at("assetId") && pin.at("revision")==manifest.at("revision") &&
        (!pin.contains("hash") || pin.at("hash")==manifest.at("hash")) &&
        (!pin.contains("contentContract") || content::toJson(contentContract(pin))==content::toJson(contentContract(manifest)));
}
}

Path LibraryManager::Impl::developmentSnapshotPath(const Json& pin) const {
    const auto id=pin.at("assetId").get<std::string>(),hash=pin.at("hash").get<std::string>();
    if (!safeId(id) || hash.size()!=64 || !std::all_of(hash.begin(),hash.end(),[](char c) {
        return (c>='0' && c<='9') || (c>='a' && c<='f');
    })) throw E_INVALIDARG;
    // Requirements/provenance are intentionally outside the asset logical hash.
    const auto contractHash=textHash(content::toJson(contentContract(pin)).dump());
    return assets/wide(id)/L"versions"/wide(std::to_string(developmentContentRevision)+"-"+hash+"-"+contractHash);
}

void LibraryManager::Impl::preserveDevelopmentPackage(const Path& source,const Json& replacement) {
    if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(source)/L"manifest.json"))) return;
    const auto previous=readJson(source/L"manifest.json");
    if (!developmentSnapshotPin(previous) || snapshotPackageMatches(previous,replacement)) return;
    if (!canReplaceDevelopmentArtifact(developmentContentRevision,previous) ||
        !canReplaceDevelopmentArtifact(developmentContentRevision,replacement)) throw E_INVALIDARG;
    const auto archive=developmentSnapshotPath(previous);
    if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(archive)))) {
        if (!snapshotPackageMatches(previous,readPackage(archive).second)) throw HRESULT_FROM_WIN32(ERROR_CRC);
        return;
    }
    (void)readPackage(source);
    const auto copy=makeStage(),input=profileReadPath(source);
    std::filesystem::copy_file(profile_detail::ioPath(input/L"manifest.json"),profile_detail::ioPath(copy/L"manifest.json"));
    copyAssetScriptFiles(input,copy,previous);
    std::filesystem::copy_file(profile_detail::ioPath(input/L"scene.bin"),profile_detail::ioPath(copy/L"scene.bin"));
    for (const auto& resource:previous.at("resources")) {
        profileCancellationPoint();
        const auto name=resource.at("path").get<std::string>(); if (!safePackageName(name)) throw E_INVALIDARG;
        const auto from=input/pathValue(name),to=copy/pathValue(name);
        if (fileHash(from)!=resource.at("sha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
        std::filesystem::create_directories(profile_detail::ioPath(to.parent_path()));
        std::filesystem::copy_file(profile_detail::ioPath(from),profile_detail::ioPath(to));
    }
    if (!snapshotPackageMatches(previous,readPackage(copy).second)) throw HRESULT_FROM_WIN32(ERROR_CRC);
    profileStageDirectory(copy,archive,true);
}

Path LibraryManager::Impl::snapshotPackagePath(const Json& instance) {
    const auto source=instance.contains("packagePath")?pathValue(instance.at("packagePath").get<std::string>()):
        versionPath(instance.at("assetId").get<std::string>(),revisionField(instance,"revision"));
    const bool development=developmentSnapshotPin(instance);
    Json sourceManifest;
    try {
        sourceManifest=readJson(source/L"manifest.json");
        if (snapshotPackageMatches(instance,sourceManifest)) return source;
    } catch (HRESULT code) {
        if (!development || code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
    } catch (const std::filesystem::filesystem_error&) {
        if (!development) throw;
    } catch (const Json::exception&) {
        if (!development) throw;
    } catch (const std::invalid_argument&) {
        if (!development) throw;
    }
    if (!development) {
        checkMatchingContract(instance,sourceManifest);
        throw HRESULT_FROM_WIN32(ERROR_CRC);
    }
    const auto archive=developmentSnapshotPath(instance);
    if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(archive)))) {
        if (!snapshotPackageMatches(instance,readPackage(archive).second)) throw HRESULT_FROM_WIN32(ERROR_CRC);
        return archive;
    }
    if (sourceManifest.is_object()) checkMatchingContract(instance,sourceManifest);
    throw HRESULT_FROM_WIN32(ERROR_CRC);
}
