template<class Library>
LibraryResult PresetManager::execute(Library& owner,const std::string& action,const std::string& id,
    const Json& command,const ProbeState& current) {
    auto& catalog=owner.catalog;
    if (action=="preset.importLocal")
        return owner.importLocalHudPack(pathValue(command.at("path").get<std::string>()));
    if (action=="preset.duplicate")
        return owner.duplicateHudPack(id,command);
    if (action=="preset.changeThumbnail") {
        const auto& pack=owner.findHudPack(id);
        if (command.at("devRevision")!=pack.at("devRevision"))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto revision=revisionField(pack,"latestRevision");
        if (owner.readHudPackManifest(owner.hudPackPath(id,revision)).at("hash")!=command.at("hash"))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto source=pathValue(command.at("path").get<std::string>());
        if (!source.is_absolute() || source.native().find(L'\0')!=std::wstring::npos) throw E_INVALIDARG;
        preset_thumbnail::Encoded preview;
        try {
            preview=preset_thumbnail::prepare(source);
        } catch (HRESULT hr) {
            if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            throw LibraryFailure{hr,L"이미지를 프리셋 썸네일로 처리하지 못했습니다. 기존 썸네일을 유지합니다.",
                "failed",Json::array(),"PRESET_THUMBNAIL_INVALID"};
        }
        profileCancellationPoint();
        profile_detail::write(profileWritePath(preset_thumbnail::path(owner.root,id)),preview.png);
        return {S_OK,L"프리셋 썸네일을 변경했습니다.",{},Json::array(),
            Json::array({{{"kind","preset-thumbnail"},{"lossy",preview.lossy}}})};
    }
    if (action=="preset.save" || action=="preset.saveEmpty" || action=="preset.update") {
        const bool create=action!="preset.update";
        const auto packId=create?uuid():id;
        std::string fallback="새 프리셋";
        std::optional<content::ContentContract> previous;
        constexpr auto revision=developmentContentRevision;
        bool favorite=false;
        if (!create) {
            const auto& cards=catalog.at("presets");
            const auto target=std::find_if(cards.begin(),cards.end(),[&](const Json& card) {
                return card.at("id")==id && !card.value("deleted",false);
            });
            if (target==cards.end())
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"저장 대상 프리셋이 바뀌었습니다. 다시 선택해 주세요.",
                    {},Json::array(),Json::array(),"stale","PRESET_SAVE_TARGET_CHANGED"};
            const auto& existing=owner.findHudPack(id);
            if (!owner.presetWritable(existing)) return {E_ACCESSDENIED,
                L"이 프리셋 개정에는 저장할 수 없습니다.",{},Json::array(),Json::array(),"failed","PRESET_SAVE_TARGET_READ_ONLY"};
            const auto& revisions=existing.at("revisions");
            const auto currentRevision=std::find_if(revisions.begin(),revisions.end(),
                [&](const Json& value){return value.at("devRevision")==existing.at("devRevision");});
            if (currentRevision==revisions.end() || existing.at("devRevision")!=command.value("devRevision",std::string{}) ||
                currentRevision->at("hash")!=command.value("hash",std::string{}))
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"저장 대상 프리셋이 바뀌었습니다. 다시 선택해 주세요.",
                    {},Json::array(),Json::array(),"stale","PRESET_SAVE_TARGET_CHANGED"};
            try {
                if (owner.readHudPackManifest(owner.hudPackPath(id,revision)).at("hash")!=currentRevision->at("hash"))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            } catch (HRESULT code) {
                if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"저장 대상 프리셋이 바뀌었습니다. 다시 선택해 주세요.",
                    {},Json::array(),Json::array(),"stale","PRESET_SAVE_TARGET_CHANGED"};
            } catch (...) {
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"저장 대상 프리셋이 바뀌었습니다. 다시 선택해 주세요.",
                    {},Json::array(),Json::array(),"stale","PRESET_SAVE_TARGET_CHANGED"};
            }
            fallback=existing.at("name").get<std::string>();
            previous=contentContract(existing);
            favorite=existing.value("favorite",false);
        }
        auto packageCommand=command;
        packageCommand["devRevision"]="r1.dev."+std::to_string(revision);
        if (action=="preset.saveEmpty" && !current.objects.empty()) throw E_INVALIDARG;
        const auto empty=ProbeState{};
        const auto& scene=action=="preset.saveEmpty"?empty:current;
        auto name=displayName(command,fallback);
        if (create) name=availablePresetName(catalog.at("presets"),name);
        const auto path=owner.hudPackPath(packId,revision);
        auto descriptor=owner.needsLocalPresetScene(scene)?
            owner.saveLocalHudPackPackage(path,scene,packId,name,packageCommand,previous):
            owner.saveHudPackPackage(path,scene,packId,name,packageCommand,previous);
        descriptor["devRevision"]=packageCommand.at("devRevision");
        descriptor["favorite"]=favorite;
        if (action=="preset.save") {
            const auto thumbnail=command.find("presetThumbnailPng");
            if (thumbnail!=command.end() && thumbnail->is_binary()) {
                const auto& bytes=thumbnail->get_binary();
                auto png=std::string(bytes.begin(),bytes.end());
                preset_thumbnail::validate(png);
                profile_detail::write(profileWritePath(preset_thumbnail::path(owner.root,packId),true),png);
            }
        }
        if (create) catalog["presets"].push_back(std::move(descriptor));
        else owner.findHudPack(id)=std::move(descriptor);
        owner.saveCatalog();
        return {S_OK,scene.objects.empty()?
            L"빈 장면을 프리셋으로 저장했습니다.":L"현재 장면을 프리셋으로 저장했습니다.",{}};
    }
    if (action=="preset.rename" || action=="preset.favorite" || action=="preset.delete") {
        auto& pack=owner.findHudPack(id);
        if (action=="preset.rename") {
            const auto name=displayName(command,pack.at("name").get_ref<const std::string&>());
            if (!validPresetName(wide(name)))
                throw LibraryFailure{E_INVALIDARG,L"프리셋 이름은 UTF-16 코드 단위 256개 이내로 입력하세요.",
                    "invalid",Json::array(),"PRESET_NAME_INVALID"};
            pack["name"]=name;
        }
        if (action=="preset.favorite") pack["favorite"]=command.value("value",!pack.value("favorite",false));
        if (action=="preset.delete") pack["deleted"]=true;
        owner.saveCatalog();
        return {S_OK,action=="preset.delete"?L"프리셋을 목록에서 삭제했습니다.":L"프리셋 정보를 저장했습니다.",{}};
    }
    if (action=="preset.planApply" || action=="preset.apply") {
        const auto& pack=owner.findHudPack(id);
        const auto latest=presetSourceRevision(pack.at("devRevision"));
        const auto requested=command.contains("devRevision")?
            presetSourceRevision(command.at("devRevision")):latest;
        if (std::ranges::none_of(pack.at("revisions"),[&](const Json& row){return revisionField(row,"revision")==requested;}))
            throw std::wstring(L"선택한 프리셋 개정을 찾을 수 없습니다.");
        const auto path=owner.hudPackPath(id,requested);
        if (command.value("requirePublishedPreset",false)) {
            const auto manifest=owner.readHudPackManifest(path);
            const auto* published=owner.publishedPresetDescriptor(manifest);
            if (!published || !command.contains("hash") || manifest.at("hash")!=command.at("hash"))
                return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"검증된 공개 프리셋이 변경되었습니다.",{},
                    Json::array(),Json::array(),"stale","PRESET_PLAN_CHANGED"};
        }
        auto plan=owner.planHudPack(path,current);
        const auto& summary=plan.at("diagnostics").at(0);
        if (action=="preset.planApply") return {S_OK,L"프리셋 적용 계획을 확인했습니다.",{},Json::array(),plan.at("diagnostics")};
        const auto token=stringField(command,"planToken");
        if (!token.empty() && token!=plan.at("planToken").get<std::string>())
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"프리셋 적용 계획이 바뀌었습니다. 다시 확인해 주세요.",
                {},Json::array(),plan.at("diagnostics"),"stale","PRESET_PLAN_CHANGED"};
        const auto intentionalEmpty=summary.at("intentionalEmpty").get<bool>();
        if (!intentionalEmpty && !summary.at("applicablePlacements").get<unsigned>() &&
            !summary.value("applicableLocalObjects",0u) && !summary.value("applicableDetailScenes",0u))
            return {HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"적용할 수 있는 객체가 없습니다. 기존 HUD를 유지합니다.",
                {},Json::array(),plan.at("diagnostics"),"failed","PRESET_NOTHING_APPLICABLE"};
        if (summary.at("requiresConfirmation").get<bool>() && token.empty()) {
            const auto message=intentionalEmpty?L"빈 프리셋을 적용하면 기본 장면이 비워집니다. 적용 내용을 확인해 주세요.":
                plan.contains("publishedDependencies")?L"검증된 공개 프리셋과 적용할 에셋의 정확한 개정을 확인해 주세요.":
                L"일부 객체나 리소스를 그대로 복원할 수 없습니다. 적용 내용을 확인해 주세요.";
            return {HRESULT_FROM_WIN32(ERROR_CANCELLED),message,{},Json::array(),plan.at("diagnostics"),
                "confirmation_required","PRESET_CONFIRM_REQUIRED"};
        }
        auto diagnostics=plan.at("diagnostics");
        auto scene=owner.loadHudPackPackage(path,current,plan,&diagnostics,true);
        return {S_OK,L"프리셋을 적용했습니다.",std::move(scene),
            Json::array(),std::move(diagnostics)};
    }
    throw std::wstring(L"지원하지 않는 프리셋 작업입니다.");
}
