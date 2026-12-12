// Portable detail-scene references share the preset's placement and asset namespaces.
constexpr auto presetDetailScenesKey="detailScenes";

struct PresetDetailReference {
    std::string placement,instance;
    ObjectId stable{};
    unsigned revision{};

    auto identity() const { return std::tuple{placement,instance,stable}; }
};

PresetDetailReference readPresetDetailReference(const Json& value) {
    if (!value.is_object()) throw E_INVALIDARG;
    if (value.size()==1 && value.contains("placementId")) {
        const auto placement=value.at("placementId").get<std::string>();
        if (!safeId(placement)) throw E_INVALIDARG;
        return {placement};
    }
    if (value.size()!=3) throw E_INVALIDARG;
    const auto instance=value.at("instanceId").get<std::string>();
    const auto stable=stateUnsigned(value.at("internalObjectId"));
    if (!safeId(instance) || !stable || stable>=UINT64_MAX-1) throw E_INVALIDARG;
    return {std::string{},instance,stable,presetSourceRevision(value.at("sourceRevision"))};
}

bool presetKeepsAuthoredDetail(const Json* exactDetails,std::string_view instanceId,ObjectId stableId) {
    if (!exactDetails) return true;
    return std::ranges::any_of(exactDetails->at("sections"),[&](const Json& section) {
        const auto& source=section.at("source");
        if (source.is_null()) return false;
        const auto reference=readPresetDetailReference(source);
        return reference.instance==instanceId && reference.stable==stableId;
    });
}

template<class Visit>
void visitPresetDetailReferences(const Json& value,Visit visit) {
    for (const auto& section:value.at("sections")) {
        if (!section.at("source").is_null()) visit(readPresetDetailReference(section.at("source")));
        for (const auto& child:section.at("children")) visit(readPresetDetailReference(child));
    }
    for (const auto& launch:value.at("launches")) visit(readPresetDetailReference(launch.at("object")));
}

void validatePresetDetailScenes(const Json& manifest,const std::map<std::string,std::string>& memberAssets,
    const std::map<std::string,const Json*>& placements,std::set<std::string>& members,std::set<PresetRequirement>& requirements) {
    const auto field=manifest.find(presetDetailScenesKey);
    const auto capabilities=contentContract(manifest).requirements.requiredCapabilities;
    const bool declares=std::ranges::find(capabilities,content::detailScenesCapability)!=capabilities.end();
    const bool declaresEntrance=std::ranges::find(capabilities,content::detailSceneAutomaticEntranceCapability)!=capabilities.end();
    const bool declaresEffectSettings=
        std::ranges::find(capabilities,content::detailSceneOpenEffectSettingsCapability)!=capabilities.end();
    if (declares!=(field!=manifest.end()) || (declaresEntrance && !declares) ||
        (declaresEffectSettings && !declares && !manifest.contains("localScene"))) throw E_INVALIDARG;
    if (!declares) return;
    if (!field->is_object() || field->size()!=2) throw E_INVALIDARG;
    const auto& sections=field->at("sections");
    const auto& launches=field->at("launches");
    if (!sections.is_array() || sections.size()>stateLimits::objects-2 ||
        !launches.is_array() || launches.size()>stateLimits::objects) throw E_INVALIDARG;
    const auto reference=[&](const Json& value,bool direct) {
        const auto ref=readPresetDetailReference(value);
        if (!ref.placement.empty()) {
            const auto found=placements.find(ref.placement);
            if (found==placements.end() || (direct && !found->second->at("parent").is_null())) throw E_INVALIDARG;
        } else {
            const auto found=memberAssets.find(ref.instance);
            if (found==memberAssets.end()) throw E_INVALIDARG;
            members.insert(ref.instance);
            requirements.emplace(found->second,ref.revision);
        }
        return ref.identity();
    };
    detail_scene::Names names;
    std::set<std::tuple<std::string,std::string,ObjectId>> attached,bound;
    bool hasAutomaticEntrance=false;
    bool hasDisabledOpenEffect=false;
    for (const auto& section:sections) {
        if (!section.is_object()) throw E_INVALIDARG;
        const auto automatic=section.find("automaticEntrance");
        const auto effect=section.find("openEffectEnabled");
        if (section.size()!=3u+(automatic!=section.end())+(effect!=section.end()) || !section.at("children").is_array() ||
            section.at("children").size()>stateLimits::objects) throw E_INVALIDARG;
        if (effect!=section.end()) {
            if (!effect->is_boolean()) throw E_INVALIDARG;
            hasDisabledOpenEffect|=!effect->get<bool>();
        }
        auto name=wide(section.at("name").get_ref<const std::string&>());
        if (!detail_scene::validName(name) || !names.insert(std::move(name)).second) throw E_INVALIDARG;
        const auto& source=section.at("source");
        if (automatic!=section.end()) {
            if (!automatic->is_boolean() || !automatic->get<bool>() || !source.is_null()) throw E_INVALIDARG;
            hasAutomaticEntrance=true;
        }
        if (!source.is_null() && !attached.insert(reference(source,true)).second) throw E_INVALIDARG;
        for (const auto& child:section.at("children"))
            if (!attached.insert(reference(child,true)).second) throw E_INVALIDARG;
        if (attached.size()>stateLimits::objects) throw E_INVALIDARG;
    }
    if (hasAutomaticEntrance!=declaresEntrance || hasDisabledOpenEffect!=declaresEffectSettings) throw E_INVALIDARG;
    for (const auto& launch:launches) {
        if (!launch.is_object() || launch.size()!=3 || !launch.at("enabled").is_boolean() ||
            !detail_scene::validName(wide(launch.at("name").get_ref<const std::string&>())) ||
            !bound.insert(reference(launch.at("object"),false)).second) throw E_INVALIDARG;
    }
}
