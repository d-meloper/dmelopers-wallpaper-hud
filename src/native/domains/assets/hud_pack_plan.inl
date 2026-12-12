// Preset planning verifies source and installed candidates without changing the profile.
std::string hudPackPathState(const Path& path) {
    const auto readable=profile_detail::ioPath(profileReadPath(path));
    if (!std::filesystem::exists(readable)) return "missing";
    if (std::filesystem::is_regular_file(readable)) return fileHash(path);
    if (!std::filesystem::is_directory(readable)) return "unsupported-entry";
    std::vector<std::pair<std::string,std::string>> entries;
    for (const auto& entry:std::filesystem::recursive_directory_iterator(readable)) {
        if (entries.size()>=4096) throw E_INVALIDARG;
        const auto relative=entry.path().lexically_relative(readable).generic_wstring();
        if (!entry.is_regular_file() || entry.is_symlink()) entries.emplace_back(narrow(relative),"unsupported-entry");
        else entries.emplace_back(narrow(relative),fileHash(path/Path(relative)));
    }
    std::sort(entries.begin(),entries.end());
    Json files=Json::array();
    for (const auto& [name,hash]:entries) files.push_back({{"path",name},{"sha256",hash}});
    return textHash(files.dump());
}

namespace {
using PresetRequirement=std::pair<std::string,unsigned>;
constexpr std::size_t maxPresetNameUnits=256;

bool validPresetName(const std::wstring& name) {
    return !name.empty() && name.size()<=maxPresetNameUnits && validTextString(name);
}

std::string hudPackPlanPathIdentity(const std::string& source) {
    std::error_code error;
    const auto path=std::filesystem::weakly_canonical(profile_detail::ioPath(pathValue(source)),error);
    return error?source:pathText(profile_detail::logicalPath(path));
}

unsigned presetSourceRevision(const Json& value) {
    const auto revision=value.get<std::string>();
    constexpr std::string_view prefix="r1.dev.";
    if (!revision.starts_with(prefix) || revision.size()<=prefix.size()) throw E_INVALIDARG;
    const auto parsed=revisionField(Json{{"revision",revision.substr(prefix.size())}},"revision");
    if (revision!="r1.dev."+std::to_string(parsed)) throw E_INVALIDARG;
    return parsed;
}
edit_mode::PrefabSource presetOrigin(const Json& value) {
    if (!value.is_object()) throw E_INVALIDARG;
    const auto asset=value.at("assetId").get<std::string>();
    const auto revision=presetSourceRevision(value.at("sourceRevision"));
    const auto prefab=value.at("prefabId").get<std::string>();
    if (!safeId(asset) || !safeId(prefab)) throw E_INVALIDARG;
    return {asset,revision,prefab};
}
PresetRequirement presetRequirement(const Json& value) {
    if (!value.is_object()) throw E_INVALIDARG;
    const auto asset=value.at("assetId").get<std::string>();
    if (!safeId(asset)) throw E_INVALIDARG;
    return {asset,presetSourceRevision(value.at("sourceRevision"))};
}
bool presetDigest(std::string_view value) {
    return value.size()==64 && std::all_of(value.begin(),value.end(),[](char ch){
        return (ch>='0' && ch<='9') || (ch>='a' && ch<='f');
    });
}
std::map<std::string,std::pair<std::string,std::uint64_t>> localPresetMembers(const Json& manifest);
const Json& presetArchiveResources(const Json& manifest) {
    return manifest.at("custom");
}
const Json& presetResourceSelections(const Json& placement) {
    static const auto empty=Json::object();
    const auto found=placement.find("resourceSelections");
    return found==placement.end()?empty:*found;
}
Json presetKnownFields(const Json& value,std::initializer_list<const char*> fields) {
    if (!value.is_object()) throw E_INVALIDARG;
    Json result=Json::object();
    for (const auto* field:fields) if (value.contains(field)) result[field]=value.at(field);
    return result;
}
void applyPresetPlacement(SavedObject& object,const Json& transform) {
    if (!transform.is_object() || transform.contains("keepOnScreen")) throw E_INVALIDARG;
    Json supported=Json::object();
    for (const auto* field:placementFieldNames) supported[field]=transform.at(field);
    applyPlacementJson(object,supported);
}
std::vector<edit_mode::PublicField> parsePresetPublicScalars(const Json& values) {
    if (!values.is_array() || values.size()>stateLimits::objects) throw E_INVALIDARG;
    Json supported=Json::array();
    std::set<std::string> names;
    for (const auto& value:values) {
        if (!value.is_object()) throw E_INVALIDARG;
        const auto& field=value.at("field").get_ref<const std::string&>();
        if (field.empty() || field.size()>128 || !value.contains("value") || !names.insert(field).second)
            throw E_INVALIDARG;
        if (edit_mode::detail::scalarField(field))
            supported.push_back(presetKnownFields(value,{"field","value"}));
    }
    return edit_mode::parsePublicFields(supported);
}
bool restorePresetPublicLaunch(edit_mode::PublicFields& fields,const Json& value) {
    if (!value.is_object()) throw E_INVALIDARG;
    const auto& type=value.at("type").get_ref<const std::string&>();
    if (!safeId(type)) throw E_INVALIDARG;
    if (type=="specialAction") edit_mode::restorePublicLaunch(fields,presetKnownFields(value,{"type","actionId"}));
    else if (type=="application") edit_mode::restorePublicLaunch(fields,presetKnownFields(value,{"type","path","shellId"}));
    else if (type=="file" || type=="folder" || type=="url")
        edit_mode::restorePublicLaunch(fields,presetKnownFields(value,{"type","path"}));
    else return false;
    return true;
}
bool presetAllowsField(const AssetPublicDefinition& definition,std::string_view field) {
    return std::any_of(definition.controls.begin(),definition.controls.end(),
        [&](const Json& control){return control.at("field").get_ref<const std::string&>()==field;});
}
bool presetDeclaresAppearance(const Json& manifest) {
    const auto capabilities=contentContract(manifest).requirements.requiredCapabilities;
    return std::ranges::find(capabilities,content::presetAppearanceOverridesCapability)!=capabilities.end();
}
bool presetAllowsAppearance(const AssetPublicDefinition& definition) {
    const auto& object=definition.object;
    const bool exposedItem=object.custom.item && object.componentEnabled(ComponentType::Item) && slotItemEditExposure(object);
    return object.basic.image && (directEditExposure(object) || exposedItem) &&
        !(object.custom.objectGroup && object.custom.objectGroup->fixedCells) &&
        !(object.custom.slot && object.custom.slot->cell);
}
std::string_view presetShadowKey(const ImageShadowField& field) {
    return field.name.substr(std::string_view("image.shadow.").size());
}
Json capturePresetAppearance(const SavedObject& object,const SavedObject& base) {
    Json patch=Json::object();
    if (!object.basic.image || !base.basic.image) return patch;
    const auto& image=*object.basic.image;
    for (const auto& field:imageShadowFields) {
        const auto value=imageShadowValue(image.shadow,field.property);
        if (value==imageShadowValue(base.basic.image->shadow,field.property)) continue;
        patch["imageShadow"][std::string(presetShadowKey(field))]=std::visit([](auto entry) -> Json {
            if constexpr (std::is_same_v<decltype(entry),ImageShadowType>)
                return entry==ImageShadowType::Floor?"floor":"original";
            else return entry;
        },value);
    }
    if (object.basic.outline && base.basic.outline) {
        const auto& outline=*object.basic.outline;
        const auto& previous=*base.basic.outline;
        if (outline.enabled!=previous.enabled) patch["outline"]["enabled"]=outline.enabled;
        if (outline.options.explicitOptions!=previous.options.explicitOptions)
            patch["outline"]["explicitOptions"]=outline.options.explicitOptions;
        if (outline.options.value.color!=previous.options.value.color)
            patch["outline"]["color"]=outline.options.value.color;
        if (outline.options.value.width!=previous.options.value.width)
            patch["outline"]["width"]=outline.options.value.width;
    }
    return patch;
}
void applyPresetAppearance(SavedObject& object,const Json& patch) {
    if (!object.basic.image || !patch.is_object() || patch.empty() ||
        patch.size()!=patch.contains("imageShadow")+patch.contains("outline")) throw E_INVALIDARG;
    if (const auto shadow=patch.find("imageShadow");shadow!=patch.end()) {
        if (!shadow->is_object() || shadow->empty()) throw E_INVALIDARG;
        for (const auto& [key,value]:shadow->items()) {
            const auto field=std::ranges::find_if(imageShadowFields,[&](const auto& candidate) {
                return presetShadowKey(candidate)==key;
            });
            if (field==imageShadowFields.end() || !applyImageShadowPatch(object.basic.image->shadow,
                parseImageShadowPatch(field->property,value))) throw E_INVALIDARG;
        }
    }
    if (const auto delta=patch.find("outline");delta!=patch.end()) {
        if (!object.basic.outline || !delta->is_object() || delta->empty()) throw E_INVALIDARG;
        auto& outline=*object.basic.outline;
        for (const auto& [key,value]:delta->items()) {
            if (key=="enabled" && value.is_boolean()) outline.enabled=value.get<bool>();
            else if (key=="explicitOptions" && value.is_boolean()) outline.options.explicitOptions=value.get<bool>();
            else if (key=="color") outline.options.value.color=asset_common::checkedValue("color",value,false).get<std::uint32_t>();
            else if (key=="width") outline.options.value.width=asset_common::checkedValue("number",value,false).get<double>();
            else throw E_INVALIDARG;
        }
        outline.resolved=outline.options.value;
    }
}
bool presetAllowsSlotDragSetting(const AssetPublicDefinition& definition) {
    return !definition.sourceObjectId && definition.object.custom.slot && definition.object.componentEnabled(ComponentType::Slot) &&
        !presetAllowsField(definition,"dragEnabled");
}
bool presetAllowsSlotItemSizeLink(const AssetPublicDefinition& definition) {
    return definition.object.custom.slot && definition.object.componentEnabled(ComponentType::Slot);
}
SlotItemSizeLink readPresetSlotItemSizeLink(const Json& value,ObjectId itemId) {
    if (!value.is_object() || !safeId(value.at("itemPlacementId").get<std::string>())) throw E_INVALIDARG;
    return readSlotItemRatios(presetKnownFields(value,{"itemPlacementId","widthRatio","heightRatio","xRatio","yRatio","sizeEnabled"}),itemId);
}
template<class ResolvePlacement>
ObjectGroupComponent readPresetObjectGroup(const Json& value,ResolvePlacement&& resolve) {
    const auto positiveCount=[](const Json& count) {
        if (!count.is_number_unsigned() || count.get<std::uint64_t>()>=stateLimits::objects) throw E_INVALIDARG;
        return count.get<unsigned>();
    };
    if (!value.is_object() || !value.at("cells").is_array() ||
        !value.at("dragEnabled").is_boolean()) throw E_INVALIDARG;
    const auto& hover=value.at("hoverLayout");
    if (!hover.is_object() || !hover.at("enabled").is_boolean() ||
        !hover.at("radius").is_number_unsigned() ||
        hover.at("radius").get<std::uint64_t>()>(std::numeric_limits<unsigned>::max)()) throw E_INVALIDARG;
    ObjectGroupComponent group;
    group.countX=positiveCount(value.at("countX"));
    group.countY=positiveCount(value.at("countY"));
    group.spaceX=value.at("spaceX").get<double>();
    group.spaceY=value.at("spaceY").get<double>();
    group.cellWidth=value.at("cellWidth").get<double>();
    group.cellHeight=value.at("cellHeight").get<double>();
    group.publicPrefab.emplace();
    auto& settings=*group.publicPrefab;
    settings.prefabId=value.at("prefabId").get<std::string>();
    if (settings.prefabId!="image-object" && settings.prefabId!="general-object" && settings.prefabId!="bubble-slot")
        throw E_INVALIDARG;
    settings.hoverEnabled=hover.at("enabled").get<bool>();
    group.hoverLayout=SlotHoverLayoutSettings{hover.at("radius").get<unsigned>(),hover.at("extraSpacing").get<double>()};
    const auto count=std::uint64_t(group.countX)*group.countY;
    if (count>=stateLimits::objects || count!=value.at("cells").size()) throw E_INVALIDARG;
    group.templateId=resolve(value.at("templatePlacementId"));
    std::set<ObjectId> members{group.templateId};
    for (const auto& row:value.at("cells")) {
        if (!row.is_object()) throw E_INVALIDARG;
        const SlotGridCell cell{positiveCount(row.at("x")),positiveCount(row.at("y"))};
        const auto id=resolve(row.at("placementId"));
        if (cell.x>=group.countX || cell.y>=group.countY || !members.insert(id).second ||
            !group.cells.emplace(cell,id).second) throw E_INVALIDARG;
        const auto& item=row.at("defaultItemPlacementId");
        const auto& baseline=row.at("defaults");
        if (!item.is_null() && baseline.at("item").is_null()) throw E_INVALIDARG;
        const ObjectId itemId=item.is_null()?
            (baseline.at("item").is_null()?ObjectId{}:missingPublicGroupItem):resolve(item);
        settings.appliedDefaults.emplace(cell,jsonPublicObjectGroupBaseline(presetKnownFields(baseline,{"member","item"}),itemId));
    }
    if (!group.valid()) throw E_INVALIDARG;
    return group;
}

Json readPresetArchiveManifest(ZipReader& zip) {
    if (!zip.contains("manifest.json")) throw E_INVALIDARG;
    auto manifest=Json::parse(zip.read("manifest.json"));
    if (manifest.value("format",std::string{})!=preset_format::packageManifest) throw E_INVALIDARG;
    if (!preset_format::supportsPackageVersion(exactVersion(manifest)))
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
            L"지원하지 않는 프리셋 형식입니다. 최신 버전에서 저장한 파일을 선택해주세요.","incompatible",
            Json::array(),"PRESET_FORMAT_UNSUPPORTED"};
    const auto hash=manifest.at("hash").get<std::string>();
    manifest.erase("hash");
    if (!presetDigest(hash) || textHash(manifest.dump())!=hash) throw HRESULT_FROM_WIN32(ERROR_CRC);
    const auto id=manifest.at("id").get<std::string>();
    const auto revision=revisionField(manifest,"revision");
    if (!safeId(id) || manifest.at("devRevision")!="r1.dev."+std::to_string(revision)) throw E_INVALIDARG;
    manifest["hash"]=hash;
    return manifest;
}
content::RuntimeRequirements presetRuntimeRequirements(const Json& manifest) {
    const auto& runtime=manifest.at("runtime");
    if (!runtime.is_object() || !runtime.at("engine").is_string() || !runtime.at("version").is_number_integer())
        throw E_INVALIDARG;
    const auto api=runtime.at("version").get<std::uint64_t>();
    if (!api || api>UINT_MAX) throw E_INVALIDARG;
    auto requirements=contentContract(manifest).requirements;
    if (!safeId(runtime.at("engine").get<std::string>()) || runtime.at("engine")!=requirements.engine ||
        api!=requirements.apiVersion) throw E_INVALIDARG;
    return requirements;
}
void requirePresetExecution(const Json& manifest) {
    auto host=content::wallpaperHudRuntime();
    host.compatibilityPolicy=content::CompatibilityPolicy::StrictRelease;
    const auto compatibility=content::checkCompatibility(presetRuntimeRequirements(manifest),host);
    if (compatibility.compatible) return;
    throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
        L"프리셋에 현재 지원하지 않는 실행 기능이 필요합니다: "+wide(compatibility.reason),"incompatible",
        Json::array({{{"kind","unsupported-requirements"},{"reason",compatibility.reason},
            {"compatibility",content::compatibilityJson(compatibility)}}}),"PRESET_UNSUPPORTED_REQUIREMENT"};
}
std::vector<std::string> presetRequiredPlacements(const Json& placement) {
    std::vector<std::string> result;
    for (const auto& required:placement.at("required")) result.push_back(required.get<std::string>());
    const auto& parent=placement.at("parent");
    if (parent.is_object() && parent.contains("placementId"))
        result.push_back(parent.at("placementId").get<std::string>());
    if (const auto group=placement.find("objectGroup");group!=placement.end()) {
        result.push_back(group->at("templatePlacementId").get<std::string>());
        for (const auto& cell:group->at("cells")) {
            result.push_back(cell.at("placementId").get<std::string>());
            const auto& item=cell.at("defaultItemPlacementId");
            if (!item.is_null()) result.push_back(item.get<std::string>());
        }
    }
    return result;
}
std::map<std::string,ObjectId> presetGroupPlacementIds(const Json& placements) {
    std::map<std::string,ObjectId> ids;
    ObjectId next=1;
    for (const auto& placement:placements) {
        if (!ids.emplace(placement.at("id").get<std::string>(),next++).second) throw E_INVALIDARG;
    }
    return ids;
}
edit_mode::EditGroups readPresetEditGroups(const Json& manifest,const std::map<std::string,ObjectId>& ids) {
    if (!manifest.contains("editGroups")) return {};
    auto rows=manifest.at("editGroups");
    if (!rows.is_array() || rows.empty() || rows.size()>stateLimits::objects) throw E_INVALIDARG;
    for (auto& row:rows) {
        if (!row.is_object() || !row.at("members").is_array()) throw E_INVALIDARG;
        row=presetKnownFields(row,{"id","dragEnabled","members"});
        for (auto& member:row.at("members")) {
            if (!member.is_object() || member.contains("objectId") ||
                member.contains("placementId")==member.contains("groupId")) throw E_INVALIDARG;
            if (member.contains("placementId")) {
                const auto found=ids.find(member.at("placementId").get<std::string>());
                if (found==ids.end()) throw E_INVALIDARG;
                member={{"objectId",found->second}};
            } else member=presetKnownFields(member,{"groupId"});
        }
    }
    return edit_mode::readEditGroups(rows);
}
void validatePresetEditGroups(const Json& manifest,const std::map<std::string,const Json*>& placements) {
    const auto capabilities=contentContract(manifest).requirements.requiredCapabilities;
    const bool declaresGroups=std::find(capabilities.begin(),capabilities.end(),content::objectEditGroupsCapability)!=capabilities.end();
    if (declaresGroups!=manifest.contains("editGroups")) throw E_INVALIDARG;
    if (!declaresGroups) return;
    const auto ids=presetGroupPlacementIds(manifest.at("placements"));
    const auto groups=readPresetEditGroups(manifest,ids);
    const edit_mode::EditGroupIndex index(groups);
    std::map<ObjectId,Json> objectBoundaries;
    for (const auto& [id,placement]:placements) {
        const auto& parent=placement->at("parent");
        const auto& pose=placement->at("transform");
        const bool desktopRoot=parent.is_null() && pose.at("position")==static_cast<unsigned>(ObjectPosition::Desktop);
        const auto boundaryParent=parent.is_null()?parent:presetKnownFields(parent,{"placementId","internalObjectId"});
        objectBoundaries.emplace(ids.at(id),Json::array({placement->at("instanceId"),boundaryParent,pose.at("position"),
            pose.at("sortingLayer"),parent.is_null()?pose.at("monitorId"):Json(nullptr),
            desktopRoot?pose.at("behindDesktopIcons"):Json(nullptr)}));
    }
    std::map<edit_mode::EditGroupId,Json> boundaries;
    for (const auto& id:index.bottomUp()) {
        const Json* boundary=nullptr;
        for (const auto& unit:groups.at(id).members) {
            const auto* object=std::get_if<ObjectId>(&unit);
            const auto& next=object?objectBoundaries.at(*object):boundaries.at(std::get<edit_mode::EditGroupId>(unit));
            if (boundary && *boundary!=next) throw E_ACCESSDENIED;
            boundary=&next;
        }
        boundaries.emplace(id,*boundary);
    }
}
using PresetResourceRequirement=std::tuple<std::string,std::string,std::string>;
PresetResourceRequirement presetResourceRequirement(const Json& value) {
    if (!value.is_object()) throw E_INVALIDARG;
    const auto asset=value.at("assetId").get<std::string>();
    const auto type=value.at("type").get<std::string>();
    const auto name=value.at("name").get<std::string>();
    if (!safeId(asset) || !safeId(type)) throw E_INVALIDARG;
    return {asset,type,asset_resource_repository::normalizeName(name)};
}
bool isPresetRuntimeResourceType(std::string_view type) {
    return asset_resource_repository::supportedType(type);
}
bool presetCaseLess(std::wstring_view left,std::wstring_view right) {
    const auto result=CompareStringOrdinal(left.data(),static_cast<int>(left.size()),
        right.data(),static_cast<int>(right.size()),TRUE);
    if (!result) throw E_INVALIDARG;
    return result==CSTR_LESS_THAN;
}
void validatePresetResourcePath(const std::string& path) {
    if (!path.starts_with("custom/") || !safePackageName(path)) throw E_INVALIDARG;
    const auto decoded=wide(path);
    if (!validTextString(decoded) || decoded.find_first_of(L"<>\"|?*")!=std::wstring::npos ||
        std::ranges::any_of(decoded,[](wchar_t ch){return ch<32;})) throw E_INVALIDARG;
    for (std::size_t start=0;start<decoded.size();) {
        const auto end=decoded.find(L'/',start);
        const auto part=std::wstring_view(decoded).substr(start,end==decoded.npos?decoded.npos:end-start);
        auto stem=part.substr(0,part.find(L'.'));
        while (!stem.empty() && stem.back()==L' ') stem.remove_suffix(1);
        const auto equals=[&](auto expected) {
            return !stem.empty() && !presetCaseLess(stem,expected) && !presetCaseLess(expected,stem);
        };
        if (equals(L"CON") || equals(L"PRN") || equals(L"AUX") || equals(L"NUL") || equals(L"CONIN$") ||
            equals(L"CONOUT$")) throw E_INVALIDARG;
        if (stem.size()==4 && std::wstring_view(L"123456789¹²³").find(stem[3])!=std::wstring_view::npos) {
            stem.remove_suffix(1);
            if (equals(L"COM") || equals(L"LPT")) throw E_INVALIDARG;
        }
        if (end==decoded.npos) break;
        start=end+1;
    }
}
void validatePresetResourceSelections(const Json& manifest,const std::map<std::string,std::string>& memberAssets) {
    const auto& requirements=manifest.at("resourceRequirements");
    if (!requirements.is_array() || requirements.size()>UINT16_MAX) throw E_INVALIDARG;
    std::set<PresetResourceRequirement> supplies;
    for (const auto& row:requirements)
        if (!supplies.insert(presetResourceRequirement(row)).second) throw E_INVALIDARG;
    std::map<std::string,std::string> customTypes;
    std::set<std::wstring,decltype(&presetCaseLess)> files(&presetCaseLess),dirs(&presetCaseLess);
    for (const auto& custom:presetArchiveResources(manifest)) {
        if (!custom.is_object()) throw E_INVALIDARG;
        const auto& type=custom.at("type").get_ref<const std::string&>();
        const auto& name=custom.at("name").get_ref<const std::string&>();
        const auto& path=custom.at("path").get_ref<const std::string&>();
        const auto decodedName=wide(name);
        if (!safeId(type) || decodedName.empty() || decodedName.size()>stateLimits::stringUnits || !validTextString(decodedName) ||
            !presetDigest(custom.at("sha256").get_ref<const std::string&>())) throw E_INVALIDARG;
        validatePresetResourcePath(path);
        const auto file=wide(path);
        if (isPresetRuntimeResourceType(type)) {
            const auto& runtimeFile=custom.at("runtimeFile").get_ref<const std::string&>();
            if (pathValue(path).filename()!=pathValue(runtimeFile) || !custom_resources::validName(name)) throw E_INVALIDARG;
            (void)custom_resources::runtimeKey(type,runtimeFile,custom.at("sha256").get_ref<const std::string&>());
            if (custom.contains("favorite") && !custom.at("favorite").is_boolean()) throw E_INVALIDARG;
            if (custom.contains("folderId")) {
                const auto& folder=custom.at("folderId").get_ref<const std::string&>();
                if (folder!="custom" && !custom_resources::validFolderId(folder)) throw E_INVALIDARG;
            }
            if (custom.contains("folderName")) {
                if (!custom.contains("folderId")) throw E_INVALIDARG;
                const auto& label=custom.at("folderName").get_ref<const std::string&>();
                if (label.size()>256 || label.find_first_not_of(' ')==label.npos ||
                    std::ranges::any_of(label,[](unsigned char ch){return ch<32 || ch==127;}) ||
                    !validTextString(wide(label))) throw E_INVALIDARG;
            }
        }
        if (dirs.contains(file) || !files.insert(file).second) throw E_INVALIDARG;
        for (auto slash=file.find(L'/');slash!=file.npos;slash=file.find(L'/',slash+1)) {
            const auto parent=file.substr(0,slash);
            if (files.contains(parent)) throw E_INVALIDARG;
            dirs.insert(parent);
        }
        customTypes.emplace(path,type);
    }
    const auto validateReference=[&](const std::string& type,const Json& reference) {
        if (!safeId(type) || !reference.is_object() || reference.at("type")!=type ||
            (reference.contains("required") && !reference.at("required").is_boolean())) throw E_INVALIDARG;
        const auto& source=reference.at("source").get_ref<const std::string&>();
        if (source=="asset") {
            if (!supplies.contains(presetResourceRequirement(reference))) throw E_INVALIDARG;
        } else if (source=="custom") {
            const auto found=customTypes.find(reference.at("path").get_ref<const std::string&>());
            if (found==customTypes.end() || found->second!=type) throw E_INVALIDARG;
        } else if (!safeId(source) || isPresetRuntimeResourceType(type)) throw E_INVALIDARG;
        if (type=="font") {
            if (reference.contains("faceIndex")) {
                const auto& face=reference.at("faceIndex");
                if (!face.is_number_integer() || face.get<std::uint64_t>()>UINT16_MAX) throw E_INVALIDARG;
            }
            if (reference.contains("family")) {
                const auto family=wide(reference.at("family").get<std::string>());
                if (family.empty() || !validTextString(family)) throw E_INVALIDARG;
            }
        }
    };
    for (const auto& placement:manifest.at("placements")) {
        const auto& selections=presetResourceSelections(placement);
        if (!selections.is_object()) throw E_INVALIDARG;
        for (const auto& [slot,reference]:selections.items())
            validateReference(slot=="indicator-empty"?"image":slot,reference);
    }
    if (const auto rows=manifest.find("scopedResourceSelections");rows!=manifest.end()) {
        if (!rows->is_array() || rows->size()>UINT16_MAX) throw E_INVALIDARG;
        std::set<std::tuple<std::string,std::string,std::string,unsigned>> unique;
        for (const auto& row:*rows) {
            if (!row.is_object()) throw E_INVALIDARG;
            const auto& instance=row.at("instanceId").get_ref<const std::string&>();
            const auto& target=row.at("target").get_ref<const std::string&>();
            const auto& id=row.at("id").get_ref<const std::string&>();
            if (!memberAssets.contains(instance) || !safeId(target) || !validParticleId(id)) throw E_INVALIDARG;
            const auto& reference=row.at("selection");
            const auto& type=reference.at("type").get_ref<const std::string&>();
            unsigned index{};
            if (target=="playlist-track") {
                const auto& track=row.at("trackIndex");
                if (!validAudioId(id) || type!="audio" || !track.is_number_integer() || track.get<std::uint64_t>()>=256)
                    throw E_INVALIDARG;
                index=track.get<unsigned>();
            } else if (target=="particle-image" && type!="image") throw E_INVALIDARG;
            if (!unique.emplace(instance,target,id,index).second) throw E_INVALIDARG;
            validateReference(type,reference);
        }
    }
}
#include "preset_detail_scenes.inl"

bool presetHasDuplicateAssets(const Json& instances) {
    std::set<std::string_view> assets;
    return std::ranges::any_of(instances,[&](const Json& instance) {
        return !assets.emplace(instance.at("assetId").get_ref<const std::string&>()).second;
    });
}

std::string presetLibraryPreview(const Json& item) {
    return "object-library/"+item.at("id").get_ref<const std::string&>()+".png";
}

void validatePresetStructure(const Json& manifest);

std::vector<std::string> presetPlacementCapabilities(const Json& placements,bool groups) {
    std::vector<std::string> result;
    const auto any=[&](auto predicate){return std::ranges::any_of(placements,predicate);};
    if (groups) result.emplace_back(content::objectEditGroupsCapability);
    if (any([](const auto& object){return object.contains("objectGroup");}))
        result.emplace_back(content::publicObjectGroupPrefabCapability);
    if (any([](const auto& object){return object.contains("slotItemSizeLink");}))
        result.emplace_back(content::slotItemSizeRatiosCapability);
    for (const auto& [key,capability]:{std::pair{"xRatio",content::slotItemPositionRatiosCapability},
            std::pair{"sizeEnabled",content::slotItemIndependentPositionCapability}}) {
        if (any([&](const auto& object) {
            const auto link=object.find("slotItemSizeLink");
            return link!=object.end() && link->contains(key);
        })) result.emplace_back(capability);
    }
    return result;
}
bool hasPresetAppearance(const Json& objects) {
    return std::ranges::any_of(objects,[](const Json& object){return object.at("publicValues").contains("appearance");});
}

// Only the in-memory planning view needs the common placement reader's fields.
// A shelf item on disk is an ordered object list with no nested package.
Json presetLibraryPlanInput(const Json& parent,const Json& item) {
    const auto& objects=item.at("objects");
    if (!objects.is_array() || objects.empty() || objects.size()>stateLimits::objects) throw E_INVALIDARG;
    Json placements=objects;
    std::set<PresetRequirement> dependencies;
    std::int64_t order=0;
    for (auto& object:placements) {
        auto& transform=object.at("transform");
        if (!transform.is_object() || transform.contains("sortingLayer") || transform.contains("loadOrder"))
            throw E_INVALIDARG;
        const auto layer=object.value("highlight",false)?SortingLayer::DesktopHighlight:SortingLayer::Desktop;
        transform["sortingLayer"]=static_cast<unsigned>(layer);
        transform["loadOrder"]=order++;
        object.erase("highlight");
        const auto source=presetOrigin(object.at("source"));
        dependencies.emplace(source.assetId,source.revision);
    }
    Json requirements=Json::array();
    for (const auto& [asset,revision]:dependencies)
        requirements.push_back({{"assetId",asset},{"sourceRevision","r1.dev."+std::to_string(revision)}});
    content::ContentContract contract;
    auto& capabilities=contract.requirements.requiredCapabilities;
    capabilities=presetPlacementCapabilities(placements,item.contains("editGroups"));
    capabilities.emplace_back(content::presetV6Capability);
    capabilities.emplace_back(content::detailScenesCapability);
    if (hasPresetAppearance(placements)) capabilities.emplace_back(content::presetAppearanceOverridesCapability);
    auto view=presetKnownFields(parent,{"version","format","revision","devRevision","hash","runtime"});
    view["id"]=item.at("id");
    view["name"]=item.at("name");
    view["contentContract"]=content::toJson(contract);
    view["assetRequirements"]=std::move(requirements);
    view["instances"]=item.at("instances");
    view["placements"]=std::move(placements);
    // Shelf items never own scenes. Omitting this field would instantiate
    // every detail supplied by the asset before resolving the item's links.
    view[presetDetailScenesKey]={{"sections",Json::array()},{"launches",Json::array()}};
    view["sceneBaseSize"]=nullptr;
    view["controlOverrides"]=item.value("controlOverrides",Json::object());
    view["resourceRequirements"]=item.value("resourceRequirements",Json::array());
    view["custom"]=Json::array();
    for (const auto* field:{"editGroups","scopedResourceSelections"})
        if (item.contains(field)) view[field]=item.at(field);
    return view;
}

void validatePortablePresetLibrary(const Json& manifest) {
    const auto& capabilities=contentContract(manifest).requirements.requiredCapabilities;
    const auto items=manifest.find("objectLibrary");
    const bool declared=std::ranges::find(capabilities,content::presetObjectLibraryCapability)!=capabilities.end();
    if (declared!=(items!=manifest.end())) throw E_INVALIDARG;
    if (!declared) return;
    if (manifest.contains("localScene") || !items->is_array() ||
        items->empty() || items->size()>stateLimits::objects) throw E_INVALIDARG;
    const bool appearanceDeclared=
        std::ranges::find(capabilities,content::presetAppearanceOverridesCapability)!=capabilities.end();
    std::set<std::string> ids;
    std::set<PresetRequirement> dependencies;
    for (const auto& requirement:manifest.at("assetRequirements"))
        dependencies.insert(presetRequirement(requirement));
    std::set<std::string> details;
    if (const auto scenes=manifest.find(presetDetailScenesKey);scenes!=manifest.end())
        for (const auto& section:scenes->at("sections")) details.insert(section.at("name").get<std::string>());
    for (const auto& item:*items) {
        profileCancellationPoint();
        const auto& id=item.at("id").get_ref<const std::string&>();
        const auto& name=item.at("name").get_ref<const std::string&>();
        const auto& roots=item.at("roots");
        const auto& links=item.at("detailLinks");
        const auto expected=6u+item.contains("previewHash")+item.contains("useAssetDisplayHelpers")+
            item.contains("editGroups")+item.contains("controlOverrides")+item.contains("resourceRequirements")+
            item.contains("scopedResourceSelections");
        if (!item.is_object() || item.size()!=expected ||
            (item.contains("useAssetDisplayHelpers") && !item.at("useAssetDisplayHelpers").is_boolean()) ||
            !safeId(id) || !ids.insert(id).second || !object_library::Store::validStoredName(name) ||
            !roots.is_array() || roots.empty() || !links.is_object()) throw E_INVALIDARG;
        if (item.contains("previewHash") && !presetDigest(item.at("previewHash").get_ref<const std::string&>()))
            throw E_INVALIDARG;
        const auto recipe=presetLibraryPlanInput(manifest,item);
        if (!appearanceDeclared && presetDeclaresAppearance(recipe)) throw E_INVALIDARG;
        validatePresetStructure(recipe);
        for (const auto& requirement:recipe.at("assetRequirements"))
            if (!dependencies.contains(presetRequirement(requirement))) throw E_INVALIDARG;
        std::map<std::string_view,const Json*> placements;
        for (const auto& placement:recipe.at("placements")) {
            const auto& values=placement.at("publicValues");
            if (values.contains("launch") && !values.at("launch").is_null() &&
                values.at("launch").at("type")!="specialAction") throw E_ACCESSDENIED;
            placements.emplace(placement.at("id").get_ref<const std::string&>(),&placement);
        }
        std::set<std::string_view> selection;
        for (const auto& root:roots) {
            const auto& key=root.get_ref<const std::string&>();
            const auto placement=placements.find(key);
            if (placement==placements.end() || !placement->second->at("parent").is_null() ||
                !selection.insert(key).second) throw E_INVALIDARG;
        }
        for (const auto& [key,link]:links.items())
            if (!placements.contains(key) || !link.is_object() || link.size()!=2 ||
                !details.contains(link.at("name").get<std::string>()) || !link.at("enabled").is_boolean())
                throw E_INVALIDARG;
    }
}

void validatePresetStructure(const Json& manifest) {
    (void)localPresetMembers(manifest);
    validatePortablePresetLibrary(manifest);
    const auto& requirements=manifest.at("assetRequirements");
    const auto& members=manifest.at("instances");
    const auto& placements=manifest.at("placements");
    const auto& controls=manifest.at("controlOverrides");
    const auto& resources=presetArchiveResources(manifest);
    const auto capabilities=contentContract(manifest).requirements.requiredCapabilities;
    if (!preset_format::isPackageManifest(manifest.at("format").get_ref<const std::string&>(),exactVersion(manifest)) ||
        std::ranges::find(capabilities,content::presetV6Capability)==capabilities.end() ||
        manifest.contains("resources")) throw E_INVALIDARG;
    const bool appearanceDeclared=presetDeclaresAppearance(manifest);
    if (!requirements.is_array() || !members.is_array() || !placements.is_array() || !controls.is_object() ||
        !resources.is_array() || placements.size()>stateLimits::objects || members.size()>stateLimits::objects ||
        requirements.size()>stateLimits::objects || resources.size()>UINT16_MAX-2u) throw E_INVALIDARG;
    // The writer represents repeated placements through one owner per asset.
    if (presetHasDuplicateAssets(members) || manifest.contains("layoutMode") || manifest.contains("layout") ||
        manifest.contains("assetPins")) throw E_INVALIDARG;
    const auto name=wide(manifest.at("name").get<std::string>());
    if (!validPresetName(name)) throw E_INVALIDARG;
    const auto& base=manifest.at("sceneBaseSize");
    if (!base.is_null()) {
        if (!base.is_object()) throw E_INVALIDARG;
        const ResponsiveLayout size{base.at("width").get<double>(),base.at("height").get<double>()};
        if (!size.valid()) throw E_INVALIDARG;
    }
    std::map<std::string,std::string> memberAssets;
    for (const auto& member:members) {
        if (!member.is_object()) throw E_INVALIDARG;
        const auto instance=member.at("instanceId").get<std::string>(),asset=member.at("assetId").get<std::string>();
        if (!safeId(instance) || !safeId(asset) || !memberAssets.emplace(instance,asset).second) throw E_INVALIDARG;
    }
    for (const auto& entry:controls.items())
        if (!memberAssets.contains(entry.key()) || !entry.value().is_object()) throw E_INVALIDARG;
    std::map<std::string,const Json*> ids;
    std::set<std::tuple<std::string,unsigned,std::string>> originalBindings;
    std::set<std::string> referencedMembers;
    std::set<PresetRequirement> derivedRequirements;
    for (const auto& placement:placements) {
        if (!placement.is_object() || !placement.at("locked").is_boolean() ||
            !placement.at("bindOriginal").is_boolean()) throw E_INVALIDARG;
        if (placement.contains("slotDragEnabled") &&
            (placement.at("bindOriginal").get<bool>() || !placement.at("slotDragEnabled").is_boolean())) throw E_INVALIDARG;
        const auto id=placement.at("id").get<std::string>(),instance=placement.at("instanceId").get<std::string>();
        if (const auto link=placement.find("slotItemSizeLink");link!=placement.end())
            (void)readPresetSlotItemSizeLink(*link,0);
        const auto source=presetOrigin(placement.at("source"));
        const auto number=presetSourceRevision(placement.at("source").at("sourceRevision"));
        const auto objectName=wide(placement.at("name").get<std::string>());
        if (!safeId(id) || !ids.emplace(id,&placement).second || !memberAssets.contains(instance) ||
            memberAssets.at(instance)!=source.assetId || objectName.size()>256 || !validTextString(objectName)) throw E_INVALIDARG;
        if (placement.at("bindOriginal").get<bool>() && !originalBindings.emplace(instance,number,source.prefabId).second)
            throw E_INVALIDARG;
        referencedMembers.insert(instance);
        derivedRequirements.emplace(source.assetId,number);
        const auto& required=placement.at("required");
        const auto& parent=placement.at("parent");
        if (!required.is_array() || required.size()>stateLimits::objects) throw E_INVALIDARG;
        std::set<std::string> uniqueRequirements;
        for (const auto& dependency:required) {
            const auto item=dependency.get<std::string>();
            if (!safeId(item) || id==item || !uniqueRequirements.insert(item).second) throw E_INVALIDARG;
        }
        if (!parent.is_null()) {
            if (!parent.is_object() || parent.contains("placementId")==parent.contains("internalObjectId")) throw E_INVALIDARG;
            if (parent.contains("placementId")) {
                const auto item=parent.at("placementId").get<std::string>();
                if (!safeId(item) || item==id) throw E_INVALIDARG;
            } else {
                (void)stateUnsigned(parent.at("internalObjectId"));
            }
        }
        const auto& transform=placement.at("transform");
        SavedObject probe{};
        applyPresetPlacement(probe,transform);
        if (!validTransform(probe.transform)) throw E_INVALIDARG;
        const auto& values=placement.at("publicValues");
        if (!values.is_object()) throw E_INVALIDARG;
        (void)parsePresetPublicScalars(values.at("scalars"));
        if (const auto appearance=values.find("appearance");appearance!=values.end()) {
            if (!appearanceDeclared) throw E_INVALIDARG;
            probe.basic.image.emplace();
            probe.basic.outline.emplace();
            applyPresetAppearance(probe,*appearance);
        }
        if (values.contains("image") && (!values.at("image").is_null() ||
            presetResourceSelections(placement).contains("image"))) throw E_INVALIDARG;
        if (values.contains("launch")) {
            edit_mode::PublicFields publicFields;
            (void)restorePresetPublicLaunch(publicFields,values.at("launch"));
        }
        if (values.contains("confirmLaunch") && (!values.contains("launch") || !values.at("confirmLaunch").is_boolean()))
            throw E_INVALIDARG;
    }
    validatePresetDetailScenes(manifest,memberAssets,ids,referencedMembers,derivedRequirements);
    if (referencedMembers.size()!=memberAssets.size()) throw E_INVALIDARG;
    std::set<PresetRequirement> declaredRequirements;
    for (const auto& requirement:requirements)
        if (!declaredRequirements.insert(presetRequirement(requirement)).second) throw E_INVALIDARG;
    if (declaredRequirements!=derivedRequirements) throw E_INVALIDARG;
    // Parent links form a hierarchy. Required non-parent relations may be mutual.
    const auto portableIds=presetGroupPlacementIds(placements);
    const auto directChild=[&](const Json& placement,const std::string& parentId,const Json& childRef,
        bool allowOriginal=false) -> const Json& {
        const auto childId=childRef.get<std::string>();
        const auto child=ids.find(childId);
        if (child==ids.end() || child->second->at("instanceId")!=placement.at("instanceId")) throw E_INVALIDARG;
        const auto& parent=child->second->at("parent");
        if (!parent.is_object() || parent.value("placementId",std::string{})!=parentId ||
            (!allowOriginal && child->second->at("bindOriginal").get<bool>()) ||
            child->second->contains("objectGroup")) throw E_INVALIDARG;
        return *child->second;
    };
    std::set<std::string> completed;
    for (const auto& [id,placement]:ids) {
        for (const auto& dependency:presetRequiredPlacements(*placement))
            if (!ids.contains(dependency)) throw E_INVALIDARG;
        if (const auto group=placement->find("objectGroup");group!=placement->end()) {
            const bool authored=placement->at("bindOriginal").get<bool>();
            const auto decoded=readPresetObjectGroup(*group,[&](const Json& key) {
                const auto found=portableIds.find(key.get<std::string>());
                if (found==portableIds.end()) throw E_INVALIDARG;
                return found->second;
            });
            const auto& prefab=decoded.publicPrefab->prefabId;
            const auto checkRecipe=[&](const Json& member) {
                if (!member.at("bindOriginal").get<bool>() && member.at("source").at("prefabId")!=prefab)
                    throw E_INVALIDARG;
            };
            const auto& target=directChild(*placement,id,group->at("templatePlacementId"),authored);
            checkRecipe(target);
            if (target.at("transform").at("active")!=false) throw E_INVALIDARG;
            for (const auto& cell:group->at("cells")) {
                const auto& member=directChild(*placement,id,cell.at("placementId"),authored);
                checkRecipe(member);
                const auto& item=cell.at("defaultItemPlacementId");
                if (!item.is_null()) {
                    if (prefab!="bubble-slot") throw E_INVALIDARG;
                    (void)directChild(member,cell.at("placementId").get<std::string>(),item);
                }
            }
        }
        if (const auto link=placement->find("slotItemSizeLink");link!=placement->end()) {
            const auto target=ids.find(link->at("itemPlacementId").get<std::string>());
            if (target==ids.end()) throw E_INVALIDARG;
            const auto& parent=target->second->at("parent");
            if (!parent.is_object() || parent.value("placementId",std::string{})!=id) throw E_INVALIDARG;
        }
        auto node=id;
        std::set<std::string> chain;
        while (ids.contains(node) && !completed.contains(node)) {
            if (!chain.insert(node).second) throw E_INVALIDARG;
            const auto& parent=ids.at(node)->at("parent");
            if (!parent.is_object() || !parent.contains("placementId")) break;
            node=parent.at("placementId").get<std::string>();
        }
        completed.insert(chain.begin(),chain.end());
    }
    (void)presetRuntimeRequirements(manifest);
    validatePresetResourceSelections(manifest,memberAssets);
    const auto required=presetPlacementCapabilities(placements,manifest.contains("editGroups"));
    for (const auto* capability:{content::slotItemSizeRatiosCapability,content::slotItemPositionRatiosCapability,
            content::slotItemIndependentPositionCapability,content::publicObjectGroupPrefabCapability}) {
        if ((std::ranges::find(required,capability)!=required.end())!=
            (std::ranges::find(capabilities,capability)!=capabilities.end())) throw E_INVALIDARG;
    }
    validatePresetEditGroups(manifest,ids);
}
template<class Project>
Json presetProjectRows(const Json& rows,Project project) {
    if (!rows.is_array()) throw E_INVALIDARG;
    Json supported=Json::array();
    for (const auto& row:rows) supported.push_back(project(row));
    return supported;
}
Json presetSettingsProjection(const Json& settings) {
    auto result=presetKnownFields(settings,{"format","version","tabs"});
    if (result.at("format")!=preset_format::settingsManifest) throw E_INVALIDARG;
    if (exactVersion(result)!=1) return nullptr;
    const auto localized=[](const Json& text){return presetKnownFields(text,{"ko","en"});};
    const auto itemProjection=[&](const Json& item) {
        auto value=presetKnownFields(item,{"instanceId","controlId","label","description","showWhen"});
        for (const auto* label:{"label","description"})
            if (value.contains(label)) value[label]=localized(value.at(label));
        if (value.contains("showWhen"))
            value["showWhen"]=presetKnownFields(value.at("showWhen"),{"controlId","equals"});
        return value;
    };
    const auto sectionProjection=[&](const Json& section) {
        auto value=presetKnownFields(section,{"id","title","items"});
        value["title"]=localized(section.at("title"));
        value["items"]=presetProjectRows(section.at("items"),itemProjection);
        return value;
    };
    const auto detailProjection=[&](const Json& detail) {
        auto value=presetKnownFields(detail,{"id","label","sections"});
        value["label"]=localized(detail.at("label"));
        value["sections"]=presetProjectRows(detail.at("sections"),sectionProjection);
        return value;
    };
    result["tabs"]=presetProjectRows(settings.at("tabs"),[&](const Json& tab) {
        auto value=presetKnownFields(tab,{"id","label","details"});
        value["label"]=localized(tab.at("label"));
        value["details"]=presetProjectRows(tab.at("details"),detailProjection);
        return value;
    });
    validateHudSettings(result);
    return result;
}
Json validatePresetArchive(ZipReader& zip,const Json& manifest) {
    validatePresetStructure(manifest);
    const auto& resources=presetArchiveResources(manifest);
    std::set<std::string> expected{"manifest.json"};
    if (const auto thumbnail=manifest.find("thumbnail");thumbnail!=manifest.end()) {
        if (!thumbnail->is_object() || thumbnail->size()!=2 ||
            thumbnail->at("path")!=preset_thumbnail::member) throw E_INVALIDARG;
        const auto& digest=thumbnail->at("sha256").get_ref<const std::string&>();
        auto preview=zip.read(preset_thumbnail::member,preset_thumbnail::byteLimit);
        if (!presetDigest(digest) || textHash(preview)!=digest) throw HRESULT_FROM_WIN32(ERROR_CRC);
        preset_thumbnail::validate(preview);
        expected.insert(preset_thumbnail::member);
    }
    for (const auto& [name,record]:localPresetMembers(manifest)) {
        if (!expected.insert(name).second || !zip.contains(name) ||
            !zip.entries().at(name).size || zip.entries().at(name).size>record.second)
            throw E_INVALIDARG;
        Hash hash;
        zip.readChunks(name,[&](const char* data,std::size_t size) {
            profileCancellationPoint();
            hash.add(data,size);
        });
        if (hash.finish()!=record.first) throw HRESULT_FROM_WIN32(ERROR_CRC);
    }
    if (const auto items=manifest.find("objectLibrary");items!=manifest.end()) {
        for (const auto& item:*items) if (item.contains("previewHash")) {
            const auto name=presetLibraryPreview(item);
            auto preview=zip.read(name,128*1024);
            if (textHash(preview)!=item.at("previewHash").get_ref<const std::string&>())
                throw HRESULT_FROM_WIN32(ERROR_CRC);
            preset_thumbnail::validate(preview);
            if (!expected.insert(name).second) throw E_INVALIDARG;
        }
    }
    for (const auto& resource:resources) expected.insert(resource.at("path").get<std::string>());
    Json settings=nullptr;
    if (manifest.contains("settings")) {
        const auto& entry=manifest.at("settings");
        if (!entry.is_object() || entry.at("path")!="settings.json") throw E_INVALIDARG;
        const auto digest=entry.at("sha256").get<std::string>();
        const auto bytes=zip.read("settings.json",hudSettingsByteLimit);
        if (!presetDigest(digest) || textHash(bytes)!=digest) throw HRESULT_FROM_WIN32(ERROR_CRC);
        (void)wide(bytes);
        settings=presetSettingsProjection(Json::parse(bytes));
        expected.insert("settings.json");
    }
    if (zip.entries().size()!=expected.size()) throw E_INVALIDARG;
    for (const auto& path:expected) if (!zip.contains(path)) throw E_INVALIDARG;
    for (const auto& resource:resources) {
        profileCancellationPoint();
        const auto& name=resource.at("path").get_ref<const std::string&>();
        if (isPresetRuntimeResourceType(resource.at("type").get_ref<const std::string&>()) &&
            !zip.entries().at(name).size) throw E_INVALIDARG;
        Hash hash;
        zip.readChunks(name,[&](const char* data,std::size_t size) {
            profileCancellationPoint();
            hash.add(data,size);
        });
        if (hash.finish()!=resource.at("sha256").get_ref<const std::string&>())
            throw HRESULT_FROM_WIN32(ERROR_CRC);
    }
    return settings;
}
}

Json LibraryManager::Impl::readHudPackManifest(const Path& path) {
    profileCancellationPoint();
    const auto storedPath=profileReadPath(path);
    profile_detail::ordinaryPath(root,profile_detail::normalized(storedPath));
    const auto readable=profile_detail::ioPath(storedPath);
    if (!std::filesystem::exists(readable))
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
            L"등록된 프리셋 파일을 찾을 수 없습니다.","missing",Json::array(),"PRESET_PACKAGE_MISSING"};
    const auto archiveHash=fileHash(path);
    ZipReader zip(readable);
    auto manifest=readPresetArchiveManifest(zip);
    const auto id=manifest.at("id").get<std::string>();
    const auto revision=revisionField(manifest,"revision");
    if (path!=hudPackPath(id,revision)) throw E_INVALIDARG;
    const auto& registered=findHudPack(id);
    const auto known=std::find_if(registered.at("revisions").begin(),registered.at("revisions").end(),
        [&](const Json& item){return revisionField(item,"revision")==revision;});
    if (known==registered.at("revisions").end() || known->at("hash")!=manifest.at("hash"))
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (known->contains("publication")) {
        if (known->at("publication").at("archiveSha256").get_ref<const std::string&>()!=archiveHash ||
            content::toJson(contentContract(*known))!=content::toJson(contentContract(manifest)))
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_CRC),L"설치한 공개 프리셋이 검증된 원본과 일치하지 않습니다.",
                "invalid",Json::array(),"PUBLIC_PRESET_ARCHIVE_CHANGED"};
        validatePublishedPresetDependencies(manifest,known->at("publicDependencies"));
    }
    auto settings=validatePresetArchive(zip,manifest);
    if (!settings.is_null()) manifest["_settings"]=std::move(settings);
    else manifest.erase("_settings");
    if (fileHash(path)!=archiveHash) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    manifest["_fileHash"]=archiveHash;
    return manifest;
}

const Json* LibraryManager::Impl::publishedPresetDescriptor(const Json& manifest) {
    const auto& revisions=findHudPack(manifest.at("id").get_ref<const std::string&>()).at("revisions");
    const auto found=std::find_if(revisions.begin(),revisions.end(),[&](const Json& row) {
        return row.contains("publication") && row.at("devRevision")==manifest.at("devRevision") && row.at("hash")==manifest.at("hash");
    });
    return found==revisions.end()?nullptr:&*found;
}

const Json* LibraryManager::Impl::installedPublishedDependency(const Json& dependency) const {
    for (const auto& asset:catalog.at("assets")) if (asset.at("id")==dependency.at("assetId")) {
        for (const auto& revision:asset.at("revisions")) {
            if (!revision.contains("publication") || revision.at("devRevision")!=dependency.at("devRevision") ||
                revision.at("hash")!=dependency.at("hash") || revisionField(revision,"revision")!=revisionField(dependency,"revision"))
                continue;
            const auto& publication=revision.at("publication");
            if (publication.at("publisherId")==dependency.at("publisherId") && publication.at("packageId")==dependency.at("packageId") &&
                publication.at("packageVersion")==dependency.at("packageVersion")) return &revision;
        }
        break;
    }
    return nullptr;
}

void LibraryManager::Impl::requirePublishedPresetDependencies(const Json& published) const {
    Json missing=Json::array();
    std::set<std::string> assetIds;
    for (const auto& dependency:published.at("publicDependencies")) {
        const auto& id=dependency.at("assetId").get_ref<const std::string&>();
        if (!assetIds.insert(id).second)
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                L"현재 장면은 같은 에셋의 서로 다른 공개 개정을 함께 배치할 수 없습니다.",
                "incompatible",Json::array(),"PRESET_PUBLIC_DEPENDENCIES_UNSUPPORTED"};
        if (!installedPublishedDependency(dependency) ||
            !std::filesystem::is_directory(profile_detail::ioPath(profileReadPath(versionPath(id,revisionField(dependency,"revision")))))) {
            auto row=dependency;
            row["kind"]="preset-public-dependency";
            row["status"]="missing";
            missing.push_back(std::move(row));
        }
    }
    if (!missing.empty()) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_FOUND),
        L"이 공개 프리셋에 필요한 정확한 에셋 개정을 먼저 설치하세요.","missing",
        std::move(missing),"PRESET_PUBLIC_DEPENDENCY_MISSING"};
}

std::pair<ProbeState,Json> LibraryManager::Impl::inspectAssetRevision(const Path& directory,AssetRevisionStorage storage) {
    profileCancellationPoint();
    const auto source=profileReadPath(directory);
    auto manifest=readJson(source/L"manifest.json");
    const auto assetVersion=exactVersion(manifest);
    if (manifest.value("format",std::string{})!="WallpaperHUD.Asset" ||
        assetVersion!=12 || manifest.contains(assetPublicDefinitionsKey) || manifest.value("legacyGroupFields",true) ||
        manifest.value("scene",std::string{})!="scene.bin") throw E_INVALIDARG;
    const auto revision=revisionField(manifest,"revision");
    if (manifest.value("devRevision",std::string{})!="r1.dev."+std::to_string(revision) ||
        !manifest.at("layouts").is_array() ||
        std::count_if(manifest.at("layouts").begin(),manifest.at("layouts").end(),
            [](const Json& layout){return stringField(layout,"id")=="default";})!=1) throw E_INVALIDARG;
    Json files=Json::array({{{"path","manifest.json"},{"sha256",fileHash(source/L"manifest.json")}}});
    const auto bundle=compileAssetScripts(source,manifest);
    if (!bundle.objectEditorLayouts.is_null())
        files.push_back({{"path",editor_layouts::member},{"sha256",fileHash(source/pathValue(editor_layouts::member))}});
    auto [scene,hasBinary]=readAssetRevisionScene(source,manifest,bundle.scene,storage);
    for (const auto& script:manifest.at("scripts")) {
        const auto relative=script.at("path").get<std::string>();
        files.push_back({{"path",relative},{"sha256",fileHash(source/pathValue(relative))}});
    }
    if (hasBinary) files.push_back({{"path","scene.bin"},{"sha256",fileHash(source/L"scene.bin")}});
    if (textHash(assetScriptLogical(manifest).dump())!=manifest.at("hash").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
    manifest=enrichScriptManifest(std::move(manifest),bundle);
    validateAssetLayouts(scene,manifest.at("layouts"));

    if (const auto code=validateSceneCandidate(scene);FAILED(code)) throw code;
    std::map<std::string,Path> verifiedImages;
    for (const auto& resource:manifest.at("resources")) {
        const auto relative=resource.at("path").get<std::string>();
        if (!safePackageName(relative)) throw E_INVALIDARG;
        const auto digest=fileHash(source/pathValue(relative));
        if (digest!=resource.at("sha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
        files.push_back({{"path",relative},{"sha256",digest}});
        if (resource.value("kind",std::string{})=="image") verifiedImages.emplace(relative,source/pathValue(relative));
    }
    // Strict file controls need absolute verified files. Validate a temporary
    // projection without materializing resources or changing portable identity.
    auto validationScene=scene;
    for (auto& object:validationScene.objects) if (object.basic.image && !object.basic.image->path.empty()) {
        const auto found=verifiedImages.find(narrow(object.basic.image->path));
        if (found==verifiedImages.end()) throw E_INVALIDARG;
        object.basic.image->path=found->second.wstring();
    }
    userEditCheckedControls(manifest.at("userControls"),validationScene,true);
    manifest["_fileState"]=textHash(files.dump());
    return {std::move(scene),std::move(manifest)};
}

#include "preset_resource_application.inl"

Json LibraryManager::Impl::planHudPack(const Path& path,const ProbeState& current,bool includeProjectSources,
    bool* unresolvedReadFailure,const std::map<std::string,Json>* bundlePins,const VerifiedPresetRecipe* libraryRecipe,
    const std::set<std::string>* omittedExportItems) {
    if (unresolvedReadFailure) *unresolvedReadFailure=false;
    Json manifest;
    try {
        if (libraryRecipe) {
            manifest=libraryRecipe->manifest;
            manifest["_fileHash"]=libraryRecipe->archiveHash;
        } else manifest=readHudPackManifest(path);
        requirePresetExecution(manifest);
    }
    catch (const LibraryFailure&) {throw;}
    catch (HRESULT code) {
        if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
        throw LibraryFailure{code,L"프리셋 파일의 형식이나 해시를 확인할 수 없습니다.","invalid",
            Json::array(),"PRESET_INVALID_PACKAGE"};
    }
    catch (const std::wstring& message) {
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),message,"incompatible",
            Json::array(),"PRESET_UNSUPPORTED_REQUIREMENT"};
    }
    catch (...) {
        throw LibraryFailure{E_INVALIDARG,L"프리셋 파일의 형식이나 내용을 읽을 수 없습니다.","invalid",
            Json::array(),"PRESET_INVALID_PACKAGE"};
    }

    const auto* published=libraryRecipe?nullptr:publishedPresetDescriptor(manifest);
    if (manifest.contains("localScene")) return planLocalPresetScene(std::move(manifest),path,current);
    std::map<std::string,const Json*> exactDependencies;
    if (published) {
        requirePublishedPresetDependencies(*published);
        for (const auto& dependency:published->at("publicDependencies")) {
            const auto& id=dependency.at("assetId").get_ref<const std::string&>();
            exactDependencies.emplace(id,&dependency);
        }
    }

    const auto resourceUses=presetResourceUses(root,manifest);
    const auto allowDevelopmentAliases=mutableDevelopmentHead(revisionField(manifest,"revision"),manifest);
    struct Selection {
        Json package;
        std::set<std::string> supported;
        Json definitions=Json::object();
        std::map<std::string,std::string> prefabAliases;
        Json originalIds=Json::object();
        std::map<std::string,std::vector<ObjectId>> inheritedOriginals;
        std::set<ObjectId> publicBases;
        std::map<ObjectId,std::vector<ObjectId>> helperDependencies;
        std::map<std::string,std::vector<ObjectId>> requiredObjects;
        std::set<std::size_t> resourceTargets;
        std::set<ObjectId> detailObjects;
    };
    struct RevisionPath {
        unsigned revision{};
        Path source;
        AssetRevisionStorage storage{};
    };
    using RevisionPaths=std::map<unsigned,RevisionPath,std::greater<>>;
    std::map<std::string,std::vector<const Json*>> byAsset;
    std::map<std::string,std::vector<const Json*>> byInstance;
    std::map<std::string,bool> eligible;
    for (const auto& placement:manifest.at("placements")) {
        const auto& id=placement.at("id").get_ref<const std::string&>();
        byAsset[placement.at("source").at("assetId").get<std::string>()].push_back(&placement);
        byInstance[placement.at("instanceId").get<std::string>()].push_back(&placement);
        eligible[id]=true;
    }
    std::map<std::string,std::string> detailMemberAssets;
    std::map<std::string,std::map<ObjectId,unsigned>> detailRequirements;
    const auto savedDetails=manifest.find(presetDetailScenesKey);
    if (savedDetails!=manifest.end()) {
        for (const auto& member:manifest.at("instances"))
            detailMemberAssets.emplace(member.at("instanceId").get<std::string>(),member.at("assetId").get<std::string>());
        visitPresetDetailReferences(*savedDetails,[&](const PresetDetailReference& ref) {
            if (ref.instance.empty()) return;
            const auto& asset=detailMemberAssets.at(ref.instance);
            auto& revision=detailRequirements[asset][ref.stable];
            revision=std::max(revision,ref.revision);
            byAsset.try_emplace(asset);
        });
    }
    std::map<std::string,Selection> selections;
    const auto libraryItems=manifest.find("objectLibrary");
    // Keep only the selected installed revision for each parent asset. Each
    // recipe still evaluates its own definitions, resources and placement IDs.
    std::map<Path,std::pair<ProbeState,Json>> inspectedRecipePackages;
    std::map<std::string,std::pair<std::size_t,bool>> resourceBlocks;
    Json considered=Json::array();
    Path sourceRoot;
    if (includeProjectSources && !published) {
        try {sourceRoot=localContentAssets();}
        catch (const std::wstring&) { /* Git source is optional. */ }
    }
    const auto privateRevisionPaths=[&](const std::string& asset) {
        RevisionPaths paths;
        std::error_code ec;
        const auto addPaths=[&](const Path& revisions,AssetRevisionStorage storage) {
            const auto readable=profile_detail::ioPath(profileReadPath(revisions));
            std::vector<Path> names;
            if (std::filesystem::is_directory(readable,ec))
                for (const auto& entry:std::filesystem::directory_iterator(readable)) names.push_back(entry.path().filename());
            std::sort(names.begin(),names.end());
            for (const auto& name:names) {
                const auto item=revisions/name;
                const auto state=profile_detail::ioPath(profileReadPath(item));
                if (!std::filesystem::is_directory(state,ec) || std::filesystem::is_symlink(state,ec)) continue;
                unsigned revision{};
                try {
                    revision=storage==AssetRevisionStorage::Installed?
                        revisionField(Json{{"revision",pathText(name)}},"revision"):presetSourceRevision(pathText(name));
                }
                catch (...) {continue;}
                if (storage==AssetRevisionStorage::Source) {
                    try {
                        const auto metadata=readJson(item/L"manifest.json");
                        if (metadata.value("assetId",std::string{})!=asset) continue;
                    } catch (...) {continue;}
                }
                paths.try_emplace(revision,RevisionPath{revision,item,storage});
            }
        };
        // The installed path is authoritative for a revision if it already exists.
        addPaths(versionPath(asset,1).parent_path(),AssetRevisionStorage::Installed);
        if (!builtin_asset::isId(asset) && !sourceRoot.empty() &&
            std::filesystem::is_directory(profile_detail::ioPath(profileReadPath(sourceRoot)),ec)) {
            std::vector<Path> sourceNames;
            for (const auto& entry:std::filesystem::directory_iterator(profile_detail::ioPath(profileReadPath(sourceRoot))))
                if (entry.is_directory()) sourceNames.push_back(entry.path().filename());
            std::sort(sourceNames.begin(),sourceNames.end());
            for (const auto& name:sourceNames) addPaths(sourceRoot/name/L"revisions",AssetRevisionStorage::Source);
        }
        // Transactions stage replacements before publishing a directory entry.
        // Catalog-declared registered IDs must also be included in the read view.
        for (const auto& entry:catalog.at("assets")) if (entry.value("id",std::string{})==asset)
            for (const auto& rev:entry.at("revisions")) {
                const auto number=revisionField(rev,"revision");
                const auto installed=versionPath(asset,number);
                if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(installed)),ec))
                    paths.insert_or_assign(number,RevisionPath{number,installed,AssetRevisionStorage::Installed});
            }
        return paths;
    };
    for (const auto& [asset,placements]:byAsset) {
        const auto detailRequired=detailRequirements.find(asset);
        const auto detailCount=detailRequired==detailRequirements.end()?0:detailRequired->second.size();
        const auto* bundlePin=bundlePins && !published?&bundlePins->at(asset):nullptr;
        const auto bundleRevision=bundlePin?presetSourceRevision(bundlePin->at("devRevision")):0;
        auto paths=published?RevisionPaths{}:privateRevisionPaths(asset);
        if (published) {
            const auto revision=revisionField(*exactDependencies.at(asset),"revision");
            const auto installed=versionPath(asset,revision);
            profile_detail::ordinaryPath(root,profile_detail::normalized(profileReadPath(installed)));
            paths.emplace(revision,RevisionPath{revision,installed,AssetRevisionStorage::Installed});
        }
        std::map<unsigned,Json> verifiedHistory;
        const auto verifyHistory=[&](unsigned number) -> const Json& {
            if (verifiedHistory.contains(number)) return verifiedHistory.at(number);
            const auto found=paths.find(number);
            const auto [cached,_]=verifiedHistory.emplace(number,nullptr);
            if (found==paths.end()) return cached->second;
            try {
                auto indexed=inspectAssetRevision(found->second.source,found->second.storage).second;
                if (indexed.at("assetId")==asset && revisionField(indexed,"revision")==number)
                    cached->second=std::move(indexed);
            } catch (HRESULT code) {
                if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            } catch (...) { /* A missing or damaged exact source does not refute retained history. */ }
            return cached->second;
        };
        auto& best=selections[asset];
        bool readFailure=false;
        std::optional<Path> retainedSource;
        for (const auto& [revision,source]:paths) {
            // Earlier revisions remain available to verifyHistory.
            if (bundlePin && (revision!=bundleRevision || source.storage!=AssetRevisionStorage::Installed)) continue;
            profileCancellationPoint();
            Json check{{"assetId",asset},{"revision",revision},{"path",pathText(source.source)}};
            try {
                const std::pair<ProbeState,Json>* verifiedPackage=nullptr;
                if (libraryRecipe && source.storage==AssetRevisionStorage::Installed) {
                    const auto cached=libraryRecipe->installedPackages.find(source.source);
                    if (cached!=libraryRecipe->installedPackages.end()) verifiedPackage=&cached->second;
                }
                std::optional<std::pair<ProbeState,Json>> inspected;
                if (!verifiedPackage) verifiedPackage=&inspected.emplace(inspectAssetRevision(source.source,source.storage));
                const auto& [stable,verified]=*verifiedPackage;
                if (verified.at("assetId")!=asset || revisionField(verified,"revision")!=revision) throw E_INVALIDARG;
                check["fileState"]=verified.at("_fileState");
                checkRuntime(verified);
                requireCompatible(sceneRequirements(stable,true));
                const Json* installed=nullptr;
                if (source.storage==AssetRevisionStorage::Installed)
                    for (const auto& entry:catalog.at("assets")) if (entry.value("id",std::string{})==asset)
                        for (const auto& installedRevision:entry.at("revisions"))
                            if (revisionField(installedRevision,"revision")==revision) {
                                if (installedRevision.at("hash")!=verified.at("hash")) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                                installed=&installedRevision;
                            }
                if (builtin_asset::isId(asset) && (!installed || installed->value("builtinAppVersion",std::string{}).empty()))
                    throw E_ACCESSDENIED;
                if (bundlePin && (!installed || verified.at("devRevision")!=bundlePin->at("devRevision") ||
                    verified.at("hash")!=bundlePin->at("hash"))) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                if (installed && installed->contains("publication")) checkMatchingContract(*installed,verified);
                else requirePreviousAssetDefinitions(asset,revision,verified);
                if (published && (!installed || installedPublishedDependency(*exactDependencies.at(asset))!=installed))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);

                Selection candidate;
                candidate.package={{"assetId",asset},{"revision",revision},{"devRevision",verified.at("devRevision")},
                    {"hash",verified.at("hash")},{"sourcePath",check.at("path")},{"fileState",check.at("fileState")}};
                copyContract(verified,candidate.package);
                if (published) candidate.package["publicationReceipt"]=publishedPackageReceipt(asset,*installed,"assetId");
                const auto stableObjects=objectIndex(stable);
                const auto specialPolicy=userEditSpecialPolicy(verified.at("assetScripts"));
                const auto authoredDetails=assetDetailSceneContents(verified.at("assetScripts"));
                const auto* legacyMore=detail_scene::legacyMoreDetailDeclaration(specialPolicy,authoredDetails);
                if (verified.contains(assetPublicDefinitionsKey))
                    for (const auto& definition:verified.at(assetPublicDefinitionsKey)) if (definition.contains("sourceObjectId"))
                        candidate.publicBases.insert(stateUnsigned(definition.at("sourceObjectId")));
                if (detailRequired!=detailRequirements.end())
                    for (const auto& [stableId,minimum]:detailRequired->second)
                        if (revision>=minimum && stableObjects.contains(stableId) && !candidate.publicBases.contains(stableId))
                            candidate.detailObjects.insert(stableId);
                for (const auto& object:stable.objects) {
                    auto dependencies=definitionDependencies(object);
                    if (object.custom.objectGroup) {
                        const auto& group=*object.custom.objectGroup;
                        if (group.templateId) dependencies.push_back(group.templateId);
                        for (const auto& [_,cell]:group.cells) if (cell) dependencies.push_back(cell);
                    }
                    candidate.helperDependencies.emplace(object.id,std::move(dependencies));
                }
                for (const auto& link:stable.links)
                    candidate.helperDependencies[link.child].push_back(link.parent);
                std::set<std::pair<std::string,ObjectId>> originalBindings;
                const auto* aliases=allowDevelopmentAliases && mutableDevelopmentHead(revision,verified)?
                    assetPreviousPrefabIds(verified):nullptr;
                for (const auto* placement:placements) {
                    auto origin=presetOrigin(placement->at("source"));
                    const auto id=placement->at("id").get<std::string>();
                    // Source provenance never points at a newer object than
                    // the installed package being considered.
                    if (origin.revision>revision) continue;
                    const bool original=placement->at("bindOriginal").get<bool>();
                    auto definition=assetPublicDefinition(stable,verified,origin);
                    bool aliased=false;
                    // A mutable development head may explicitly replace a creation recipe.
                    // Historical definitions and authored original bindings keep their exact keys.
                    if (!definition && aliases && origin.revision==revision && !original) {
                        const auto replacement=aliases->find(origin.prefabId);
                        if (replacement!=aliases->end()) {
                            origin.prefabId=replacement->get<std::string>();
                            definition=assetPublicDefinition(stable,verified,origin);
                            if (definition && definition->sourceObjectId) continue;
                            aliased=true;
                        }
                    }
                    if (!definition) continue;
                    if (origin.revision<revision) {
                        const auto& previous=verifyHistory(origin.revision);
                        if (!previous.is_null()) {
                            check["history"][std::to_string(origin.revision)]=previous.at("_fileState");
                            const auto* known=publicDefinitionRecord(previous,origin);
                            if (known && known->at("hash")!=definition->hash) continue;
                        }
                    }
                    const auto group=placement->find("objectGroup");
                    const auto& stored=definition->object.custom.objectGroup;
                    const bool authored=original && definition->sourceObjectId && stored && stored->hasAuthoredCells();
                    if ((group!=placement->end() && !definition->objectGroup) ||
                        (group==placement->end() && definition->objectGroup && !authored)) continue;
                    if (group!=placement->end() && definition->objectGroup &&
                        std::ranges::find(definition->objectGroup->prefabs,group->at("prefabId").get_ref<const std::string&>())==
                            definition->objectGroup->prefabs.end()) continue;
                    if (placement->contains("slotDragEnabled") && !presetAllowsSlotDragSetting(*definition)) continue;
                    if (placement->contains("slotItemSizeLink") && !presetAllowsSlotItemSizeLink(*definition)) continue;
                    auto dependencies=original || !definition->sourceObjectId?
                        definition->requiredObjects:std::vector<ObjectId>{};
                    const auto& parent=placement->at("parent");
                    if (parent.is_object() && parent.contains("internalObjectId"))
                        dependencies.push_back(stateUnsigned(parent.at("internalObjectId")));
                    auto complete=true;
                    for (const auto dependency:dependencies)
                        if (!stableObjects.contains(dependency)) {complete=false;break;}
                    if (original)
                        complete=complete && definition->sourceObjectId && stableObjects.contains(*definition->sourceObjectId);
                    if (!complete) continue;
                    if (original &&
                        !originalBindings.emplace(placement->at("instanceId").get<std::string>(),*definition->sourceObjectId).second)
                        throw E_INVALIDARG;
                    auto probe=definition->object;
                    applyPresetPlacement(probe,placement->at("transform"));
                    const auto& values=placement->at("publicValues");
                    const auto scalars=parsePresetPublicScalars(values.at("scalars"));
                    if (std::any_of(scalars.begin(),scalars.end(),[&](const auto& value){
                        return !presetAllowsField(*definition,value.field);
                    })) continue;
                    if (values.contains("image") && !presetAllowsField(*definition,"image.path")) continue;
                    if (const auto appearance=values.find("appearance");appearance!=values.end()) {
                        if (!presetAllowsAppearance(*definition) ||
                            (appearance->contains("outline") && !probe.basic.outline)) continue;
                        applyPresetAppearance(probe,*appearance);
                    }
                    edit_mode::PublicFields launch;
                    const auto supportedLaunch=values.contains("launch") &&
                        restorePresetPublicLaunch(launch,values.at("launch"));
                    if (supportedLaunch && values.contains("confirmLaunch") &&
                        !presetAllowsField(*definition,"click.confirm")) continue;
                    if (supportedLaunch && !presetAllowsField(*definition,"click.target") &&
                        !(presetAllowsField(*definition,"click.path") && launch.launch &&
                            std::holds_alternative<edit_mode::FileTarget>(*launch.launch))) continue;
                    if (launch.specialLaunch) {
                        const auto* action=edit_mode::findSpecialLaunchAction(specialPolicy,*launch.specialLaunch);
                        if (*launch.specialLaunch==detail_scene::legacyMoreActionId && legacyMore &&
                            presetKeepsAuthoredDetail(savedDetails==manifest.end()?nullptr:&*savedDetails,
                                placement->at("instanceId").get_ref<const std::string&>(),legacyMore->targetObjectId))
                            action=legacyMore;
                        if (!action || !stableObjects.contains(action->targetObjectId)) continue;
                        if (std::ranges::find(dependencies,action->targetObjectId)==dependencies.end())
                            dependencies.push_back(action->targetObjectId);
                    }
                    const auto checkResources=[&](const auto& owners,const auto& key,const auto& target) {
                        const auto found=owners.find(key);
                        if (found==owners.end()) return true;
                        bool complete=true;
                        for (const auto index:found->second) {
                            const auto& use=resourceUses.all[index];
                            const bool supported=use.supported && target(use);
                            if (supported) candidate.resourceTargets.insert(index);
                            if (use.required && !(supported && use.available())) {
                                auto [blocked,inserted]=resourceBlocks.try_emplace(id,index,supported);
                                if (!inserted && !blocked->second.second && supported)
                                    blocked->second={index,true};
                                complete=false;
                            }
                        }
                        return complete;
                    };
                    const bool resourcesForObject=checkResources(resourceUses.placements,id,[&](const auto& use) {
                        return presetResourceObjectTarget(use,*definition,original);
                    });
                    const bool resourcesForInstance=checkResources(resourceUses.scopes,asset,[&](const auto& use) {
                        return presetResourceScopeTarget(use,stable);
                    });
                    if (!resourcesForObject || !resourcesForInstance) continue;
                    candidate.supported.insert(id);
                    candidate.definitions[id]=definition->hash;
                    if (aliased) candidate.prefabAliases.emplace(id,std::move(origin.prefabId));
                    candidate.requiredObjects.emplace(id,std::move(dependencies));
                    if (original)
                        candidate.originalIds[id]=stateWireUnsigned(*definition->sourceObjectId);
                    if (authored && group==placement->end()) {
                        auto& members=candidate.inheritedOriginals[id];
                        members.push_back(stored->templateId);
                        for (const auto& [_,member]:stored->cells) members.push_back(member);
                    }
                }
                if (std::pair{candidate.supported.size(),candidate.detailObjects.size()}>
                    std::pair{best.supported.size(),best.detailObjects.size()}) {
                    best=std::move(candidate);
                    if (libraryItems!=manifest.end()) {
                        if (retainedSource) inspectedRecipePackages.erase(*retainedSource);
                        retainedSource.reset();
                        if (inspected && source.storage==AssetRevisionStorage::Installed) {
                            inspectedRecipePackages.emplace(source.source,std::move(*inspected));
                            retainedSource=source.source;
                        }
                    }
                }
            } catch (HRESULT code) {
                if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
                readFailure=readFailure || code==E_FAIL || code==E_ACCESSDENIED ||
                    code==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || code==HRESULT_FROM_WIN32(ERROR_LOCK_VIOLATION);
            } catch (const std::filesystem::filesystem_error& error) {
                readFailure=readFailure || error.code()==std::errc::permission_denied || error.code()==std::errc::io_error ||
                    error.code().value()==ERROR_SHARING_VIOLATION || error.code().value()==ERROR_LOCK_VIOLATION;
            } catch (...) { /* Corrupt or incompatible candidates are unavailable. */ }
            if (!check.contains("fileState")) {
                try {check["fileState"]=hudPackPathState(source.source);}
                catch (...) {check["fileState"]="unreadable";}
            }
            considered.push_back(std::move(check));
            if (best.supported.size()==placements.size() && best.detailObjects.size()==detailCount) break;
        }
        if (unresolvedReadFailure && readFailure && best.supported.size()!=placements.size())
            *unresolvedReadFailure=true;
    }

    std::map<std::string,std::pair<std::string,std::string>> reasons;
    const char* assetMissing="PRESET_DEFINITION_UNAVAILABLE";
    const char* dependencyMissing="PRESET_REQUIRED_PLACEMENT_MISSING";
    for (const auto& placement:manifest.at("placements")) {
        const auto id=placement.at("id").get<std::string>();
        const auto asset=placement.at("source").at("assetId").get<std::string>();
        if (!selections.at(asset).supported.contains(id)) {
            eligible[id]=false;
            if (resourceBlocks.contains(id))
                reasons[id]={"PRESET_REQUIRED_RESOURCE_UNAVAILABLE","이 배치에 필요한 리소스를 적용할 수 없습니다."};
            else reasons[id]={assetMissing,"필요한 프리팹 정의가 검증된 로컬 에셋에 없습니다."};
        }
    }
    bool changed;
    do {
        changed=false;
        for (const auto& placement:manifest.at("placements")) {
            const auto id=placement.at("id").get<std::string>();
            if (!eligible.at(id)) continue;
            for (const auto& dependency:presetRequiredPlacements(placement)) {
                if (const auto found=eligible.find(dependency);found!=eligible.end() && found->second) continue;
                eligible[id]=false;
                reasons[id]={dependencyMissing,"부모 또는 필수 배치 "+dependency+"를 적용할 수 없습니다."};
                changed=true;
                break;
            }
        }
        for (const auto& [_,placements]:byInstance) {
            const auto asset=placements.front()->at("source").at("assetId").get<std::string>();
            const auto& selected=selections.at(asset);
            auto unavailable=selected.publicBases;
            auto retainedOriginals=std::set<ObjectId>{};
            for (const auto* placement:placements) {
                const auto id=placement->at("id").get<std::string>();
                if (!eligible.at(id) || !selected.originalIds.contains(id)) continue;
                const auto original=stateUnsigned(selected.originalIds.at(id));
                retainedOriginals.insert(original);
                unavailable.erase(original);
                if (const auto inherited=selected.inheritedOriginals.find(id);
                    inherited!=selected.inheritedOriginals.end()) for (const auto member:inherited->second) {
                    retainedOriginals.insert(member);
                    unavailable.erase(member);
                }
            }
            bool propagated;
            do {
                propagated=false;
                for (const auto& [id,dependencies]:selected.helperDependencies) {
                    if (retainedOriginals.contains(id) || unavailable.contains(id)) continue;
                    if (std::any_of(dependencies.begin(),dependencies.end(),
                        [&](ObjectId target){return unavailable.contains(target);}))
                        propagated=unavailable.insert(id).second || propagated;
                }
            } while (propagated);
            for (const auto* placement:placements) {
                const auto id=placement->at("id").get<std::string>();
                if (!eligible.at(id)) continue;
                const auto& dependencies=selected.requiredObjects.at(id);
                if (std::none_of(dependencies.begin(),dependencies.end(),
                    [&](ObjectId target){return unavailable.contains(target);})) continue;
                eligible[id]=false;
                reasons[id]={"PRESET_REQUIRED_ASSET_OBJECT_MISSING","이 배치에 필요한 에셋 내부 객체를 복원할 수 없습니다."};
                changed=true;
            }
        }
    } while (changed);

    Json applications=Json::array(),packages=Json::array(),rows=Json::array();
    std::set<std::string> used;
    std::map<std::string,std::string> selectedInstances;
    std::map<std::string,std::string> survivingScopeInstances;
    unsigned skipped=0;
    for (const auto& placement:manifest.at("placements")) {
        const auto id=placement.at("id").get<std::string>();
        const auto asset=placement.at("source").at("assetId").get<std::string>();
        const auto& selection=selections.at(asset);
        const auto apply=eligible.at(id);
        Json row{{"kind","preset-placement"},{"placementId",id},{"name",placement.at("name")},
            {"assetId",asset},{"requiredRevision",placement.at("source").at("sourceRevision")},
            {"selectedRevision",selection.package.is_object()?selection.package.at("devRevision"):Json(nullptr)},
            {"status",apply?"applicable":"skipped"}};
        if (apply) {
            auto decision=placement;
            decision["definitionHash"]=selection.definitions.at(id);
            if (const auto alias=selection.prefabAliases.find(id);alias!=selection.prefabAliases.end()) {
                decision["source"]["prefabId"]=alias->second;
                row["resolvedPrefabId"]=alias->second;
            }
            if (selection.originalIds.contains(id)) decision["sourceObjectId"]=selection.originalIds.at(id);
            applications.push_back(std::move(decision));
            if (used.insert(asset).second) packages.push_back(selection.package);
            const auto& instance=placement.at("instanceId").get_ref<const std::string&>();
            selectedInstances.try_emplace(instance,asset);
            survivingScopeInstances.try_emplace(asset,instance);
        } else {
            ++skipped;
            const auto& [code,message]=reasons.at(id);
            row["warningCode"]=code;
            row["message"]=message;
        }
        rows.push_back(std::move(row));
    }
    Json detailPlan;
    unsigned skippedDetails=0;
    if (savedDetails!=manifest.end()) {
        detailPlan=*savedDetails;
        const auto available=[&](const Json& value) {
            const auto ref=readPresetDetailReference(value);
            if (!ref.placement.empty()) {
                if (eligible.at(ref.placement)) return true;
            } else {
                const auto& asset=detailMemberAssets.at(ref.instance);
                const auto& selection=selections.at(asset);
                if (selection.detailObjects.contains(ref.stable)) {
                    if (used.insert(asset).second) packages.push_back(selection.package);
                    selectedInstances.try_emplace(ref.instance,asset);
                    survivingScopeInstances.try_emplace(asset,ref.instance);
                    return true;
                }
            }
            ++skippedDetails;
            return false;
        };
        for (auto& section:detailPlan.at("sections")) {
            auto& source=section.at("source");
            if (!source.is_null() && !available(source)) source=nullptr;
            auto& children=section.at("children").get_ref<Json::array_t&>();
            std::erase_if(children,[&](const auto& child){return !available(child);});
        }
        auto& launches=detailPlan.at("launches").get_ref<Json::array_t&>();
        std::erase_if(launches,[&](const auto& launch){return !available(launch.at("object"));});
    }
    std::map<std::size_t,bool> blockedResources;
    for (const auto& [id,block]:resourceBlocks)
        if (reasons.contains(id) && reasons.at(id).first=="PRESET_REQUIRED_RESOURCE_UNAVAILABLE")
            blockedResources[block.first]=blockedResources[block.first] || block.second;
    std::vector<std::pair<std::size_t,std::string>> resourceApplications;
    std::set<std::string> wanted;
    Json resourceDiagnostics=Json::array();
    for (std::size_t index=0;index<resourceUses.all.size();++index) {
        const auto& use=resourceUses.all[index];
        const bool applies=use.scope?survivingScopeInstances.contains(use.scopeAssetId):eligible.at(use.placementId);
        if (!applies && !blockedResources.contains(index)) continue;
        const bool hasTarget=applies?
            selections.at(use.scope?use.scopeAssetId:selectedInstances.at(use.instanceId)).resourceTargets.contains(index):
            blockedResources.at(index);
        if (!hasTarget || !use.available()) {
            resourceDiagnostics.push_back(presetResourceDiagnostic(use,hasTarget));
            continue;
        }
        resourceApplications.emplace_back(index,use.scope?survivingScopeInstances.at(use.scopeAssetId):use.instanceId);
        if (use.resolveFromArchive()) wanted.insert(use.selection->at("path").get<std::string>());
    }
    const auto custom=presetCustomBindings(root,path,manifest,wanted,false);
    Json resourceDecisions=Json::array();
    for (const auto& [index,instance]:resourceApplications)
        resourceDecisions.push_back(presetResourceDecision(resourceUses.all[index],custom,instance));
    if (!wanted.empty() && fileHash(path)!=manifest.at("_fileHash").get_ref<const std::string&>())
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"프리셋 파일이 바뀌었습니다. 다시 확인해 주세요.",
            "stale",Json::array(),"PRESET_PLAN_CHANGED"};
    // Hash the resolved spelling of logical paths. Package reads and reports
    // still use the original paths, including the transaction's read view.
    for (auto& source:considered) source["path"]=hudPackPlanPathIdentity(source.at("path").get_ref<const std::string&>());
    auto identityPackages=packages;
    for (auto& package:identityPackages)
        package["sourcePath"]=hudPackPlanPathIdentity(package.at("sourcePath").get_ref<const std::string&>());
    Json identity{{"sceneId",current.sceneId},{"generation",stateWireUnsigned(current.generation)},
        {"presetFile",manifest.at("_fileHash")},{"sources",std::move(considered)},
        {"packages",std::move(identityPackages)},{"placements",applications},{"rows",rows},
        {"resourceDecisions",resourceDecisions},{"resourceDiagnostics",resourceDiagnostics}};
    if (published) identity["publishedDependencies"]=published->at("publicDependencies");
    if (!detailPlan.is_null()) identity[presetDetailScenesKey]=detailPlan;
    Json libraryPlans=Json::array();
    if (libraryItems!=manifest.end()) {
        const auto& archiveHash=manifest.at("_fileHash").get_ref<const std::string&>();
        std::map<std::string,Json> pins;
        for (const auto& package:packages) pins.emplace(package.at("assetId").get<std::string>(),package);
        for (const auto& item:*libraryItems) {
            // The archive and every recipe were validated on read. Resolve only
            // exported cards, keeping plan indices aligned with their records.
            if (omittedExportItems && omittedExportItems->contains(item.at("id").get_ref<const std::string&>())) {
                profileCancellationPoint();
                identity["objectLibrary"].push_back(nullptr);
                libraryPlans.push_back(nullptr);
                continue;
            }
            const auto input=presetLibraryPlanInput(manifest,item);
            const VerifiedPresetRecipe recipe{input,archiveHash,inspectedRecipePackages};
            auto itemPlan=planHudPack(path,ProbeState{},includeProjectSources,nullptr,&pins,&recipe);
            const auto& summary=itemPlan.at("diagnostics").front();
            if (summary.at("requiresConfirmation").get<bool>() || summary.at("skippedPlacements").get<unsigned>() ||
                summary.value("skippedDetailReferences",0u)) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                    L"프리셋에 포함된 객체 보관함의 정확한 구성을 확인할 수 없습니다.","incompatible",
                    Json::array({{{"kind","preset-object-library"},{"name",item.at("name")}}}),"PRESET_OBJECT_LIBRARY_UNAVAILABLE"};
            identity["objectLibrary"].push_back(itemPlan.at("planToken"));
            libraryPlans.push_back(std::move(itemPlan));
        }
        if (fileHash(path)!=archiveHash)
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"프리셋 파일이 바뀌었습니다. 다시 확인해 주세요.",
                "stale",Json::array(),"PRESET_PLAN_CHANGED"};
    }
    const auto token=textHash(identity.dump());
    const auto applicableDetails=detailPlan.is_null()?0:detailPlan.at("sections").size();
    const auto intentionalEmpty=manifest.at("placements").empty() && !applicableDetails;
    Json diagnostics=Json::array({{{"kind","preset-plan"},{"planToken",token},
        {"intentionalEmpty",intentionalEmpty},{"requiresConfirmation",published || intentionalEmpty || skipped>0 || skippedDetails>0 || !resourceDiagnostics.empty()},
        {"applicablePlacements",applications.size()},{"skippedPlacements",skipped},
        {"applicableInstances",applications.size()},{"skippedInstances",skipped},{"recoveredOverrides",0}}});
    if (!libraryPlans.empty()) diagnostics.at(0)["applicableObjectLibraryItems"]=libraryPlans.size();
    if (!detailPlan.is_null()) {
        diagnostics.at(0)["applicableDetailScenes"]=applicableDetails;
        diagnostics.at(0)["skippedDetailReferences"]=skippedDetails;
    }
    for (auto& row:rows) diagnostics.push_back(std::move(row));
    for (auto& row:resourceDiagnostics) diagnostics.push_back(std::move(row));
    if (published) {
        diagnostics.at(0)["publishedDependencies"]=published->at("publicDependencies");
        if (skipped || skippedDetails || !identity.at("resourceDiagnostics").empty())
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                L"현재 설치에서 공개 프리셋의 정확한 구성을 적용할 수 없습니다. 기존 장면을 유지합니다.",
                "incompatible",std::move(diagnostics),"PRESET_PUBLIC_DEPENDENCY_UNAVAILABLE"};
    }
    Json result={{"manifest",std::move(manifest)},{"planToken",token},{"packages",std::move(packages)},
        {"placements",std::move(applications)},{"resourceDecisions",std::move(resourceDecisions)},
        {"diagnostics",std::move(diagnostics)}};
    if (!detailPlan.is_null()) result[presetDetailScenesKey]=std::move(detailPlan);
    if (!libraryPlans.empty()) result["objectLibraryPlans"]=std::move(libraryPlans);
    if (published) result["publishedDependencies"]=published->at("publicDependencies");
    return result;
}
