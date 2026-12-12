namespace {
bool equalPresetOrdinal(const std::wstring& first,const std::wstring& second) {
    return CompareStringOrdinal(first.c_str(),static_cast<int>(first.size()),second.c_str(),
        static_cast<int>(second.size()),TRUE)==CSTR_EQUAL;
}

// Keep immutable history on disk without offering an unreadable preset or
// reserving its display name in the new library.
bool supportedPresetHead(const Json& card) {
    return std::ranges::any_of(card.at("revisions"),[&](const Json& revision) {
        return revision.at("revision")==card.at("latestRevision") &&
            preset_format::supportsPackageVersion(revision.value("packageVersion",0u));
    });
}

std::string availablePresetName(const Json& cards,const std::string& proposed) {
    const auto base=wide(proposed);
    if (!validPresetName(base)) throw E_INVALIDARG;
    std::vector<std::wstring> names;
    for (const auto& card:cards) if (!card.value("deleted",false) && supportedPresetHead(card))
        names.push_back(wide(card.at("name").get_ref<const std::string&>()));
    const auto available=[&](const std::wstring& name) {
        return std::ranges::none_of(names,[&](const auto& other){return equalPresetOrdinal(other,name);});
    };
    if (available(base)) return proposed;
    for (std::size_t number=2;number<=names.size()+2;++number) {
        const auto suffix=L" "+std::to_wstring(number);
        auto candidate=base.substr(0,maxPresetNameUnits-suffix.size());
        if (!candidate.empty() && candidate.back()>=0xd800 && candidate.back()<=0xdbff) candidate.pop_back();
        candidate+=suffix;
        if (available(candidate)) return narrow(candidate);
    }
    throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
}

void setCopiedPresetIdentity(Json& manifest,const std::string& id,const std::string& name,unsigned revision,bool newCopy=false) {
    manifest["id"]=id;
    manifest["name"]=name;
    manifest["revision"]=revision;
    manifest["devRevision"]="r1.dev."+std::to_string(revision);
    if (newCopy) manifest["createdAt"]=now();
    const auto origin=contentContract(manifest).origin;
    if (origin.kind==content::OriginKind::Published) {
        content::ContentContract derived;
        derived.origin=content::deriveOrigin({origin});
        manifest.at("contentContract")["origin"]=content::toJson(derived).at("origin");
    }
    manifest.erase("hash");
    manifest["hash"]=textHash(manifest.dump());
}

void writeCopiedPresetArchive(ZipReader& source,const Json& manifest,const Path& stage,const Path& destination,
    const std::string* thumbnail=nullptr) {
    const auto manifestFile=stage/L"copied-manifest.json";
    const auto payloadFile=profile_detail::ioPath(stage/L"copied-entry");
    writeText(manifestFile,manifest.dump());
    {
        ZipWriter output(profile_detail::ioPath(destination));
        output.addFile("manifest.json",profile_detail::ioPath(manifestFile));
        for (const auto& [path,_]:source.entries()) {
            if (path=="manifest.json" || (thumbnail && path==preset_thumbnail::member)) continue;
            profileCancellationPoint();
            source.extract(path,payloadFile);
            output.addFile(path,payloadFile);
        }
        if (thumbnail) {
            writeText(stage/L"copied-thumbnail.png",*thumbnail);
            output.addFile(preset_thumbnail::member,profile_detail::ioPath(stage/L"copied-thumbnail.png"));
        }
        output.finish();
    }
    ZipReader written(profile_detail::ioPath(destination));
    const auto verified=readPresetArchiveManifest(written);
    if (verified.at("hash")!=manifest.at("hash")) throw HRESULT_FROM_WIN32(ERROR_CRC);
    (void)validatePresetArchive(written,verified);
}

void attachPresetExportThumbnail(const Path& archive,Json& manifest,std::string& thumbnail) {
    if (thumbnail.empty()) return;
    const auto digest=textHash(thumbnail);
    if (manifest.contains("thumbnail") && manifest.at("thumbnail").at("sha256")==digest) return;
    preset_thumbnail::validate(thumbnail);
    const PresetResourceScratch stage;
    const auto pending=archive.parent_path()/pathValue(".hudpreset-"+uuid()+".pending");
    try {
        {
            ZipReader input(profile_detail::ioPath(archive));
            manifest=readPresetArchiveManifest(input);
            manifest["thumbnail"]={{"path",preset_thumbnail::member},{"sha256",digest}};
            setCopiedPresetIdentity(manifest,manifest.at("id").get<std::string>(),
                manifest.at("name").get<std::string>(),revisionField(manifest,"revision"));
            writeCopiedPresetArchive(input,manifest,stage.path,pending,&thumbnail);
        }
        profile_detail::move(pending,archive,true);
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(profile_detail::ioPath(pending),ignored);
        throw;
    }
}

Json presetRegistrationResult(const char* kind,const char* status,const Json& card,const Json& version) {
    return Json::array({{{"kind",kind},{"status",status},{"id",card.at("id")},{"name",card.at("name")},
        {"devRevision",version.at("devRevision")}}});
}

void appendPresetExportNameWarning(Json& diagnostics,const std::string& catalogName,const Json& exported) {
    const auto& name=exported.at("name").get_ref<const std::string&>();
    if (catalogName==name) return;
    diagnostics.push_back({{"kind","safe-skip"},{"warningCode","PRESET_EXPORT_CATALOG_NAME_INVALID"},
        {"name",name},{"message","목록의 프리셋 이름이 파일에서 허용되지 않아 원본 이름으로 내보냈습니다. "+name}});
}
}

LibraryResult LibraryManager::Impl::importLocalHudPack(const Path& path) {
    if (!path.is_absolute() || _wcsicmp(path.extension().c_str(),preset_format::packageExtension)) throw E_INVALIDARG;
    profileCancellationPoint();
    const auto stage=makeStage();
    const auto original=stage/L"import.hudpreset";
    std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(path)),profile_detail::ioPath(original));
    auto manifest=[&] {
        ZipReader zip(profile_detail::ioPath(original));
        auto verified=readPresetArchiveManifest(zip);
        (void)validatePresetArchive(zip,verified);
        return verified;
    }();
    const auto sourceId=manifest.at("id").get<std::string>();
    const auto sourceHash=manifest.at("hash").get<std::string>();
    const auto revision=revisionField(manifest,"revision");
    const auto& cards=catalog.at("presets");
    for (const auto& card:cards) {
        if (card.value("deleted",false)) continue;
        for (const auto& version:card.at("revisions")) {
            const auto captured=version.find("importSourceHash");
            if (version.at("hash")!=sourceHash && (captured==version.end() || *captured!=sourceHash)) continue;
            const auto saved=hudPackPath(card.at("id").get_ref<const std::string&>(),revisionField(version,"revision"));
            const auto readable=profile_detail::ioPath(profileReadPath(saved));
            if (!std::filesystem::is_regular_file(readable)) continue;
            (void)readHudPackManifest(saved);
            return {S_OK,L"동일한 프리셋 원본이 이미 등록되어 있습니다.",{},Json::array(),
                presetRegistrationResult("preset-import","duplicate",card,version)};
        }
    }

    const auto sourceName=manifest.at("name").get<std::string>();
    const auto name=availablePresetName(cards,sourceName);
    const auto idTaken=std::ranges::any_of(cards,[&](const auto& card) {
        return equalPresetOrdinal(wide(card.at("id").template get_ref<const std::string&>()),wide(sourceId));
    });
    const auto occupied=std::filesystem::exists(profile_detail::ioPath(profileReadPath(hudPackPath(sourceId,revision))));
    const bool collision=name!=sourceName || idTaken || occupied;
    const auto id=collision?uuid():sourceId;
    if (manifest.contains("thumbnail")) {
        ZipReader source(profile_detail::ioPath(original));
        const auto preview=source.read(preset_thumbnail::member,preset_thumbnail::byteLimit);
        profile_detail::write(profileWritePath(preset_thumbnail::path(root,id)),preview);
    }
    const auto target=hudPackPath(id,revision);
    const auto destination=profileWritePath(target,true);
    if (collision) {
        setCopiedPresetIdentity(manifest,id,name,revision);
        {
            ZipReader source(profile_detail::ioPath(original));
            writeCopiedPresetArchive(source,manifest,stage,destination);
        }
        const auto retained=profileWritePath(target.parent_path().parent_path()/L"original.hudpreset",true);
        profile_detail::move(original,retained,false);
    } else {
        profile_detail::move(original,destination,false);
    }
    auto version=publicPresetDescriptor(manifest,target);
    version["importSourceHash"]=sourceHash;
    auto card=publicPresetCatalogEntry(manifest,version);
    auto resultDiagnostics=presetRegistrationResult("preset-import","imported",card,version);
    catalog.at("presets").push_back(std::move(card));
    saveCatalog();
    return {S_OK,L"로컬 프리셋을 라이브러리에 등록했습니다.",{},Json::array(),std::move(resultDiagnostics)};
}

LibraryResult LibraryManager::Impl::duplicateHudPack(const std::string& id,const Json& command) {
    const auto& existing=findHudPack(id);
    const auto revision=command.contains("devRevision")?presetSourceRevision(command.at("devRevision")):
        revisionField(existing,"latestRevision");
    const auto sourcePath=hudPackPath(id,revision);
    const auto registered=readHudPackManifest(sourcePath);
    const auto stage=makeStage();
    const auto archive=stage/L"duplicate-source.hudpreset";
    std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(sourcePath)),profile_detail::ioPath(archive));
    if (fileHash(archive)!=registered.at("_fileHash").get_ref<const std::string&>()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    ZipReader source(profile_detail::ioPath(archive));
    auto manifest=readPresetArchiveManifest(source);
    const auto& cards=catalog.at("presets");
    const auto name=availablePresetName(cards,displayName(command,existing.at("name").get<std::string>()));
    const auto copyId=uuid();
    const auto target=hudPackPath(copyId,developmentContentRevision);
    const auto thumbnail=preset_thumbnail::read(root,id);
    if (!thumbnail.empty()) profile_detail::write(profileWritePath(preset_thumbnail::path(root,copyId)),thumbnail);
    setCopiedPresetIdentity(manifest,copyId,name,developmentContentRevision,true);
    writeCopiedPresetArchive(source,manifest,stage,profileWritePath(target,true));
    const auto version=publicPresetDescriptor(manifest,target);
    auto card=publicPresetCatalogEntry(manifest,version);
    auto resultDiagnostics=presetRegistrationResult("preset-duplicate","duplicated",card,version);
    catalog.at("presets").push_back(std::move(card));
    saveCatalog();
    return {S_OK,L"프리셋을 별도 항목으로 복제했습니다.",{},Json::array(),std::move(resultDiagnostics)};
}
