// Included inside namespace hud::object_library. The object's array position
// is its relative paint order. The destination owns all scene order labels.
constexpr unsigned itemVersion=2;
constexpr char itemFormat[]="WallpaperHUD.ObjectLibraryItem";

namespace item_detail {
bool isHighlight(SortingLayer layer) {
    return layer==SortingLayer::DesktopHighlight || layer==SortingLayer::InventoryHighlight;
}

std::set<ObjectId> selectedRoots(const Json& context,std::size_t count) {
    const auto& roots=context.at("roots");
    if (exactVersion(context)!=1 || !roots.is_array() || roots.empty() || roots.size()>count ||
        !context.at("resources").is_object() || !context.at("detailReferences").is_object() ||
        !context.at("sourceSceneId").is_string() || context.dump().size()>stateLimits::metadataBytes)
        throw E_INVALIDARG;
    std::set<ObjectId> selected;
    for (const auto& root:roots) if (!selected.emplace(stateUnsigned(root)).second) throw E_INVALIDARG;
    return selected;
}

// Authoring commands accept only the three editable fields. A private item
// also carries the scope used to resolve playback in its verified package.
template<class Parse>
auto scopedDefinition(const Json& definition,Parse parse) {
    auto body=definition;
    for (const auto* field:{"assetId","revisionHash","scriptId"}) body.erase(field);
    auto result=parse(body);
    result.assetId=definition.at("assetId").get<std::string>();
    result.revisionHash=definition.at("revisionHash").get<std::string>();
    result.scriptId=definition.at("scriptId").get<std::string>();
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}

void readPlayback(const Json& item,ProbeState& scene) {
    const auto read=[&](const char* key,std::size_t limit,auto append) {
        const auto rows=item.find(key);
        if (rows==item.end()) return;
        if (!rows->is_array() || rows->size()>limit) throw E_INVALIDARG;
        for (const auto& row:*rows) append(row);
    };
    read("particleDefinitions",stateLimits::objects,[&](const Json& row) {
        scene.particleDefinitions.push_back(scopedDefinition(row,jsonAssetParticleDefinition));
    });
    read("audioPlaylists",stateLimits::objects,[&](const Json& row) {
        scene.audio.playlists.push_back(scopedDefinition(row,jsonAudioPlaylist));
    });
    read("eventBindings",stateLimits::links,[&](const Json& row) {
        if (row.at("action")=="audio.play") scene.audio.events.push_back(jsonAudioEvent(row));
        else scene.eventBindings.push_back(jsonParticleEventBinding(row));
    });
}
} // namespace item_detail

Json encodeItem(const ProbeState& scene,const Json& context) {
    const auto selected=item_detail::selectedRoots(context,scene.objects.size());
    const auto members=descendants(scene,selected);
    auto item=sceneJson(scene);
    item["format"]=itemFormat;
    item["version"]=itemVersion;
    item["context"]=context;
    item["metadata"]=metadata(scene);
    std::vector<std::size_t> order(scene.objects.size());
    std::iota(order.begin(),order.end(),std::size_t{});
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b) {
        return sortingLess(scene.objects[a].transform,scene.objects[b].transform);
    });
    auto& objects=item.at("objects");
    auto ordered=Json::array();
    for (const auto index:order) {
        auto& object=objects.at(index);
        auto& transform=object.at("transform");
        transform.erase("sortingLayer");
        transform.erase("loadOrder");
        // Only an auxiliary display graph can be a highlight. Explicitly
        // selected objects and their children always become ordinary members.
        const auto& source=scene.objects[index];
        if (!members.contains(source.id) && item_detail::isHighlight(source.transform.sortingLayer))
            object["highlight"]=true;
        ordered.push_back(std::move(object));
    }
    objects=std::move(ordered);
    return item;
}

StoredItem decodeItem(const Json& item) {
    if (item.at("format")!=itemFormat || exactVersion(item)!=itemVersion)
        throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto& objects=item.at("objects");
    const auto& links=item.at("links");
    const auto& visuals=item.at("imageVisuals");
    if (!objects.is_array() || objects.empty() || objects.size()>stateLimits::objects ||
        !links.is_array() || links.size()>stateLimits::links ||
        !visuals.is_object() || visuals.size()>stateLimits::objects) throw E_INVALIDARG;
    StoredItem result;
    auto& scene=result.scene;
    result.context=item.at("context");
    const auto selected=item_detail::selectedRoots(result.context,objects.size());
    scene.selectedId=*selected.begin();
    scene.objects.reserve(objects.size());
    for (auto object:objects) {
        auto& transform=object.at("transform");
        if (!transform.is_object() || transform.contains("sortingLayer") || transform.contains("loadOrder"))
            throw E_INVALIDARG;
        // Materialize only a local ordering for the existing component readers.
        transform["sortingLayer"]=static_cast<unsigned>(object.value("highlight",false)?
            SortingLayer::DesktopHighlight:SortingLayer::Desktop);
        transform["loadOrder"]=scene.objects.size();
        scene.objects.push_back(jsonObject(object));
    }
    for (const auto& link:links)
        scene.links.push_back({stateUnsigned(link.at("parent")),stateUnsigned(link.at("child"))});
    for (const auto& [key,value]:visuals.items())
        scene.imageVisuals.emplace(wide(key),ImageVisualTransform{value.at("offsetX").get<double>(),
            value.at("offsetY").get<double>(),value.at("scale").get<double>()});
    item_detail::readPlayback(item,scene);
    const auto& info=item.at("metadata");
    setMetadata(scene,info);
    initializeSceneIdentity(scene,&info);
    projectImageVisuals(scene);
    if (const auto hr=resolveObjectOutlines(scene);FAILED(hr)) throw hr;
    validateSavedObjects(scene);
    ObjectGraph graph;
    if (const auto hr=validateSceneContent(scene,true,&graph,&info);FAILED(hr)) throw hr;
    for (const auto id:selected) if (!graph.contains(id) || graph.parent(id)) throw E_INVALIDARG;
    const auto members=descendants(scene,selected);
    for (const auto& object:scene.objects)
        if (members.contains(object.id) && item_detail::isHighlight(object.transform.sortingLayer)) throw E_INVALIDARG;
    edit_mode::validateGroupStructure(scene,edit_mode::readSceneGroupsFromJson(info));
    return result;
}
