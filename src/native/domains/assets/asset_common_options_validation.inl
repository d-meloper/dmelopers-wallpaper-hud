// Included after LibraryManager::Impl and the normal asset/preset/pack readers.
// The execute wrapper must classify this internal action as read-only: this
// handler owns rollback-only transactions and never returns a replacement scene.
LibraryResult LibraryManager::Impl::validatePreparedCommonOptions(const Json& command,const ProbeState& current) {
    Json report={{"kind","prepared-common-options-validation"},{"version",1},{"ready",false},
        {"rollbackOnly",true},{"profileBytesAndEntriesUnchanged",false},
        {"counts",{{"assets",0u},{"presets",0u},{"scenes",0u}}},
        {"readCounts",{{"directPackageReads",0u},{"assetInstalls",0u},{"presetImports",0u},
            {"presetManifestReads",0u},{"presetPlans",0u},{"sceneReads",0u}}},
        {"assets",Json::array()},{"presets",Json::array()},{"scenes",Json::array()},
        {"inputs",Json::object()},{"rollbackUnits",0u}};
    report["profileInventoryExclusions"]=Json::array({"logs","runtime.lock"});
    HRESULT failure=S_OK;
    std::wstring message;
    const auto count=[&](const char* key,const char* field) {
        auto& value=report.at(key).at(field);value=value.get<unsigned>()+1;
    };
    // Hash the supplied file itself, not a staged transaction read-view alias.
    const auto rawHash=[](const Path& path) {
        std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
        if (!input) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        Hash hash;std::array<char,65536> bytes{};
        while (input) {
            input.read(bytes.data(),bytes.size());hash.add(bytes.data(),static_cast<std::size_t>(input.gcount()));
        }
        if (!input.eof()) throw E_FAIL;
        return hash.finish();
    };
    const auto tree=[&](const Path& directory,bool includeDirectories) {
        if (!std::filesystem::is_directory(profile_detail::ioPath(directory))) throw E_INVALIDARG;
        std::map<std::string,Json> entries;
        for (const auto& entry:std::filesystem::recursive_directory_iterator(profile_detail::ioPath(directory))) {
            profileCancellationPoint();
            const auto path=profile_detail::normalized(entry.path());profile_detail::ordinaryPath(directory,path);
            const auto relativePath=path.lexically_relative(profile_detail::normalized(directory));
            // Logs can flush during this read; the host also holds runtime.lock
            // exclusively. Neither is saved scene/catalog content.
            if (directory==root && relativePath.begin()!=relativePath.end() &&
                (*relativePath.begin()==L"logs" || relativePath==Path(L"runtime.lock"))) continue;
            const auto relative=pathText(relativePath);
            if (entry.is_regular_file()) entries.emplace(relative,Json{{"path",relative},{"sha256",rawHash(path)}});
            else if (entry.is_directory()) {
                if (includeDirectories) entries.emplace(relative,Json{{"path",relative},{"directory",true}});
            } else throw E_ACCESSDENIED;
            if (entries.size()>stateLimits::objects*16ull) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        }
        Json result=Json::array();for (auto& [_,entry]:entries) result.push_back(std::move(entry));
        return result;
    };
    const auto identity=[](const ProbeState& scene) {
        Json instances=Json::array();
        const auto info=metadata(scene);
        for (const auto& instance:info.at("instances"))
            instances.push_back({{"id",instance.at("id")},{"assetId",instance.at("assetId")},
                {"devRevision",instance.at("devRevision")},{"hash",instance.at("hash")},
                {"objects",instance.at("elements").size()}});
        return Json{{"sceneId",scene.sceneId},{"generation",stateWireUnsigned(scene.generation)},
            {"objects",scene.objects.size()},{"instances",std::move(instances)}};
    };
    std::map<std::string,std::vector<Path>> paths;
    struct PreparedAsset {Path path;Json manifest;};
    std::vector<PreparedAsset> verifiedAssets;
    const auto rollbackOnly=[&](auto&& work) {
        const auto before=tree(root,true);
        auto savedCatalog=catalog,savedDiagnostics=diagnostics;
        auto savedError=loadError;const auto savedWritable=writable;
        const auto savedRefresh=allowDevelopmentBundleRefresh;
        std::exception_ptr pending;
        {
            ProfileTransaction verification(root,newStateIdentity());
            try {work();} catch (...) {pending=std::current_exception();}
            try {verification.rollback();} catch (...) {pending=std::current_exception();}
        }
        catalog.swap(savedCatalog);diagnostics.swap(savedDiagnostics);loadError.swap(savedError);
        writable=savedWritable;allowDevelopmentBundleRefresh=savedRefresh;
        // Normal readers can create resource-parent directories before staging a
        // file. Remove only newly-created empty directories in this marked,
        // isolated profile; no file or pre-existing directory is removed.
        const auto afterRollback=tree(root,true);
        std::set<std::string> oldDirectories;
        for (const auto& entry:before) if (entry.value("directory",false)) oldDirectories.insert(entry.at("path").get<std::string>());
        std::vector<Path> newDirectories;
        for (const auto& entry:afterRollback) if (entry.value("directory",false) &&
            !oldDirectories.contains(entry.at("path").get<std::string>()))
            newDirectories.push_back(root/pathValue(entry.at("path").get<std::string>()));
        std::sort(newDirectories.begin(),newDirectories.end(),[](const Path& a,const Path& b) {
            return std::distance(a.begin(),a.end())>std::distance(b.begin(),b.end());
        });
        for (const auto& directory:newDirectories) {
            profile_detail::ordinaryPath(root,directory);
            std::error_code error;std::filesystem::remove(profile_detail::ioPath(directory),error);
            if (error && error!=std::errc::directory_not_empty) throw HRESULT_FROM_WIN32(error.value());
        }
        if (tree(root,true)!=before) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        if (pending) std::rethrow_exception(pending);
        report["rollbackUnits"]=report.at("rollbackUnits").get<unsigned>()+1;
    };
    try {
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
        throw E_ACCESSDENIED;
#endif
        if (activeProfileTransaction()) throw E_UNEXPECTED;
        const auto info=metadata(current);
        if (!current.objects.empty() || !info.at("instances").empty() || !writable ||
            !catalog.at("assets").empty() || !catalog.at("presets").empty() ||
            catalog.contains("studioWorkspace"))
            throw E_ACCESSDENIED;
        const auto marker=root/L".common-options-validation.json";
        profile_detail::ordinaryPath(root,marker);
        const auto marked=readJson(marker);
        if (marked.value("format",std::string{})!="WallpaperHUD.PreparedCommonOptionsValidation" || exactVersion(marked)!=1)
            throw E_ACCESSDENIED;
        for (const auto& directory:{assets,hudPacks})
            if (std::filesystem::exists(profile_detail::ioPath(directory)) &&
                (!std::filesystem::is_directory(profile_detail::ioPath(directory)) || !std::filesystem::is_empty(profile_detail::ioPath(directory))))
                throw E_ACCESSDENIED;
        const auto operations=root/L".transactions";
        if (std::filesystem::exists(profile_detail::ioPath(operations)) &&
            (!std::filesystem::is_directory(profile_detail::ioPath(operations)) || !std::filesystem::is_empty(profile_detail::ioPath(operations))))
            throw E_ACCESSDENIED;
        const auto originalProfile=tree(root,true);
        report["profileRoot"]=pathText(root);
        report["profileBeforeHash"]=textHash(originalProfile.dump());
        std::size_t requested{};
        if (command.contains("snapshots")) throw E_INVALIDARG;
        for (const auto* category:{"assets","presets","scenes"}) {
            const auto supplied=command.value(category,Json::array());
            if (!supplied.is_array() || supplied.size()>stateLimits::objects) throw E_INVALIDARG;
            report["inputs"][category]=Json::array();
            std::set<std::wstring> unique;
            for (const auto& input:supplied) {
                auto path=pathValue(input.get<std::string>());
                if (!path.is_absolute()) throw E_INVALIDARG;
                path=profile_detail::normalized(path);
                auto key=path.wstring();std::transform(key.begin(),key.end(),key.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
                if (!unique.insert(std::move(key)).second) throw E_INVALIDARG;
                Json descriptor={{"path",pathText(path)}};
                if (std::string_view(category)=="assets") {
                    descriptor["files"]=tree(path,false);descriptor["rawTreeHash"]=textHash(descriptor.at("files").dump());
                    descriptor["manifestSha256"]=rawHash(path/L"manifest.json");
                } else {
                    if (!std::filesystem::is_regular_file(profile_detail::ioPath(path))) throw E_INVALIDARG;
                    descriptor["sha256"]=rawHash(path);
                }
                paths[category].push_back(path);report["inputs"][category].push_back(std::move(descriptor));++requested;
            }
        }
        if (!requested) throw E_INVALIDARG;
        for (std::size_t index=0;index<paths["assets"].size();++index) {
            const auto& source=paths.at("assets")[index];
            rollbackOnly([&] {
                const auto scratch=makeStage();
                for (const auto& file:report.at("inputs").at("assets").at(index).at("files")) {
                    const auto relative=pathValue(file.at("path").get<std::string>());
                    const auto input=source/relative,output=scratch/relative;
                    profile_detail::ordinaryPath(source,input);profile_detail::ordinaryPath(scratch,output);
                    std::filesystem::create_directories(profile_detail::ioPath(output.parent_path()));
                    std::filesystem::copy_file(profile_detail::ioPath(input),profile_detail::ioPath(output));
                }
                const auto declared=readJson(scratch/L"manifest.json");
                if (!std::filesystem::is_regular_file(profile_detail::ioPath(scratch/L"scene.bin"))) {
                    const auto bundle=compileAssetScripts(scratch,declared);writeSceneFile(scratch/L"scene.bin",bundle.scene);
                }
                const auto verified=readPackage(scratch);count("readCounts","directPackageReads");
                auto entry=report.at("inputs").at("assets").at(index);
                entry["assetId"]=verified.second.at("assetId");entry["devRevision"]=verified.second.at("devRevision");
                entry["hash"]=verified.second.at("hash");entry["native"]=identity(verified.first);
                entry["commonOptions"]=verified.second.value("commonOptions",Json::array()).size();
                report["assets"].push_back(std::move(entry));count("counts","assets");
                verifiedAssets.push_back({source,verified.second});
            });
        }
        for (std::size_t index=0;index<paths["presets"].size();++index) {
            const auto& source=paths.at("presets")[index];
            rollbackOnly([&] {
                ZipReader input(profile_detail::ioPath(source));
                const auto declared=readPresetArchiveManifest(input);
                importHudPackZip(source);count("readCounts","presetImports");
                const auto installedPath=hudPackPath(declared.at("id").get<std::string>(),revisionField(declared,"revision"));
                const auto manifest=readHudPackManifest(installedPath);count("readCounts","presetManifestReads");
                std::set<std::string> requiredAssets;
                for (const auto& requirement:manifest.at("assetRequirements"))
                    requiredAssets.insert(presetRequirement(requirement).first);
                std::map<PresetRequirement,const PreparedAsset*> candidates;
                for (const auto& asset:verifiedAssets) {
                    const auto& id=asset.manifest.at("assetId").get_ref<const std::string&>();
                    if (!requiredAssets.contains(id)) continue;
                    const auto revision=revisionField(asset.manifest,"revision");
                    const auto [entry,added]=candidates.emplace(PresetRequirement{id,revision},&asset);
                    if (added) continue;
                    const auto& previous=entry->second->manifest;
                    if (previous.at("hash")==asset.manifest.at("hash") &&
                        content::toJson(contentContract(previous))==content::toJson(contentContract(asset.manifest))) continue;
                    throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                        L"동일한 에셋 개정의 서로 다른 준비본을 하나의 프리셋에 사용할 수 없습니다.","failed",
                        Json::array({{{"kind","prepared-asset-revision-conflict"},{"assetId",id},{"revision",revision}}}),{}};
                }
                for (const auto& [_,asset]:candidates) {
                    installAssetDirectory(asset->path,&asset->manifest);
                    count("readCounts","assetInstalls");
                }
                ProbeState empty;initializeSceneIdentity(empty);
                const auto plan=planHudPack(installedPath,empty,false);count("readCounts","presetPlans");
                const auto& nativeDiagnostics=plan.at("diagnostics");
                if (nativeDiagnostics.at(0).at("skippedPlacements")!=0u)
                    throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_FOUND),
                        L"준비된 에셋만으로 적용할 수 없는 프리셋 배치가 있습니다.","failed",nativeDiagnostics,{}};
                auto entry=report.at("inputs").at("presets").at(index);
                entry["id"]=manifest.at("id");entry["hash"]=manifest.at("hash");entry["devRevision"]=manifest.at("devRevision");
                entry["packages"]=plan.at("packages");entry["placements"]=plan.at("placements").size();entry["nativeDiagnostics"]=nativeDiagnostics;
                report["presets"].push_back(std::move(entry));count("counts","presets");
            });
        }
        for (std::size_t index=0;index<paths["scenes"].size();++index) {
            const auto loaded=readSceneFile(paths.at("scenes")[index]);count("readCounts","sceneReads");
            auto entry=report.at("inputs").at("scenes").at(index);entry["native"]=identity(loaded);
            report["scenes"].push_back(std::move(entry));count("counts","scenes");
        }
        for (const auto& [category,selected]:paths) for (std::size_t index=0;index<selected.size();++index) {
            const auto& before=report.at("inputs").at(category).at(index);
            if (category=="assets") {
                if (tree(selected[index],false)!=before.at("files")) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            } else if (rawHash(selected[index])!=before.at("sha256").get<std::string>())
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        }
        const auto finalProfile=tree(root,true);
        if (originalProfile!=finalProfile) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        report["profileAfterHash"]=textHash(finalProfile.dump());report["profileBytesAndEntriesUnchanged"]=true;
        report["ready"]=true;
    } catch (const LibraryFailure& error) {failure=error.code;message=error.message;report["nativeFailureDiagnostics"]=error.diagnostics;}
      catch (HRESULT code) {failure=code;}
      catch (const std::filesystem::filesystem_error& error) {failure=HRESULT_FROM_WIN32(error.code().value());}
      catch (const std::bad_alloc&) {failure=E_OUTOFMEMORY;}
      catch (const std::wstring& error) {failure=E_INVALIDARG;message=error;}
      catch (...) {failure=E_INVALIDARG;}
    if (FAILED(failure)) {
        report["ready"]=false;report["hresult"]=static_cast<std::int32_t>(failure);
        if (message.empty()) message=L"격리된 준비 자료를 native reader로 해석하거나 원상 복구하지 못했습니다.";
        return {failure,std::move(message),{},Json::array(),Json::array({std::move(report)}),"failed","COMMON_OPTIONS_PREPARED_VALIDATION_FAILED"};
    }
    return {S_OK,L"준비 자료를 native 경로로 해석하고 임시 프로필 변경을 원상 복구했습니다.",{},
        Json::array(),Json::array({std::move(report)})};
}
