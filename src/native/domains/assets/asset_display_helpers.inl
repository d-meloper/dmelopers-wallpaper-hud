// The installed-prefab and object-library placement paths share the same
// authored display preparation. A plan is built before mutating either scene.
struct AssetDisplayHelpers {
    ProbeState scene;
    std::map<ObjectId,ObjectId> ids;
    std::set<ObjectId> added;
    std::vector<ObjectLink> existingParents;
    ObjectId next{};
};

AssetDisplayHelpers prepareAssetDisplayHelpers(const ProbeState& current,const ProbeState& arranged,
    const std::set<ObjectId>& required,std::map<ObjectId,ObjectId>& runtimeObjects,ObjectId next=0) {
    AssetDisplayHelpers plan;
    if (std::ranges::all_of(required,[&](ObjectId id){return runtimeObjects.contains(id);})) return plan;
    plan.scene=selectionScene(arranged,std::vector<ObjectId>(required.begin(),required.end()));
    const auto rootList=roots(plan.scene);
    const std::set<ObjectId> rootIds(rootList.begin(),rootList.end());
    plan.next=std::max(nextId(current),next);
    for (auto& helper:plan.scene.objects) {
        if (directEditExposure(helper) || (rootIds.contains(helper.id) && (!helper.basic.hoverReceive ||
            !helper.componentEnabled(ComponentType::HoverReceive)))) throw E_ACCESSDENIED;
        if (const auto present=runtimeObjects.find(helper.id);present!=runtimeObjects.end()) {
            plan.ids.emplace(helper.id,present->second);
            continue;
        }
        if (rootIds.contains(helper.id)) helper.transform.active=false;
        const auto live=reserveObjectId(plan.next);
        plan.added.insert(live);
        runtimeObjects.emplace(helper.id,live);
        plan.ids.emplace(helper.id,live);
    }
    if (!std::ranges::all_of(required,[&](ObjectId id){return runtimeObjects.contains(id);}))
        throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (plan.added.size()>stateLimits::objects-current.objects.size()) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    return plan;
}

void extendAssetDisplayBaseline(Json& instance,const AssetDisplayHelpers& plan) {
    if (plan.added.empty()) return;
    auto& baseline=instance.at("baseline");
    auto& elements=instance.at("elements");
    auto& tombstones=instance.at("tombstones");
    auto fragment=sceneJson(plan.scene);
    for (auto& object:fragment.at("objects")) {
        const auto id=stateUnsigned(object.at("id"));
        if (!plan.added.contains(plan.ids.at(id))) continue;
        elements[std::to_string(id)]=plan.ids.at(id);
        tombstones.erase(std::remove_if(tombstones.begin(),tombstones.end(),
            [&](const auto& saved){return stateUnsigned(saved)==id;}),tombstones.end());
        baseline.at("objects").push_back(std::move(object));
    }
    for (auto& link:fragment.at("links")) if (plan.added.contains(plan.ids.at(stateUnsigned(link.at("child")))))
        baseline.at("links").push_back(std::move(link));
    for (const auto& link:plan.existingParents)
        baseline.at("links").push_back({{"parent",link.parent},{"child",link.child}});
    for (auto& [key,visual]:fragment.at("imageVisuals").items())
        if (!baseline.at("imageVisuals").contains(key)) baseline.at("imageVisuals")[key]=std::move(visual);
}

void appendAssetDisplayHelpers(ProbeState& candidate,AssetDisplayHelpers plan) {
    if (plan.added.empty()) return;
    candidate.nextObjectId=std::max(candidate.nextObjectId,plan.next);
    remapScene(plan.scene,plan.ids);
    for (auto& helper:plan.scene.objects) if (plan.added.contains(helper.id)) candidate.objects.push_back(std::move(helper));
    for (auto& link:plan.scene.links) if (plan.added.contains(link.child)) candidate.links.push_back(std::move(link));
    for (const auto& link:plan.existingParents)
        candidate.links.push_back({plan.ids.at(link.parent),plan.ids.at(link.child)});
    for (const auto& [key,visual]:plan.scene.imageVisuals) candidate.imageVisuals.try_emplace(key,visual);
}
