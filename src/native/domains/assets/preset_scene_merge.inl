namespace preset_detail_merge {

using Ids=std::map<ObjectId,ObjectId>;

struct Result {
    Ids targets;
    detail_scene::NameMapping names;
};

struct CanonicalScene {
    std::vector<ObjectId> objects;
    Json contents;
    std::vector<std::wstring> launchTargets;
    struct Member { ObjectId section; std::size_t position; };
    std::vector<Member> objectTargets;
};

std::map<ObjectId,std::string> assetAnchors(const Json& info,bool exact=true) {
    std::map<ObjectId,std::string> result;
    for (const auto& instance:info.at("instances")) for (const auto& [stable,runtime]:instance.at("elements").items())
        result.emplace(stateUnsigned(runtime),(exact?Json::array({instance.at("assetId"),revisionField(instance,"revision"),
            instance.at("hash"),stable}):Json::array({"asset",instance.at("assetId"),stable})).dump());
    return result;
}

std::string presetId(const Json& metadata) {
    const auto binding=metadata.find("presetBinding");
    return binding==metadata.end()?std::string{}:binding->at("id").get<std::string>();
}

std::map<ObjectId,std::string> sectionKeys(const Json& info,const detail_scene::Registry& registry,
    const std::map<ObjectId,const SavedObject*>& objects,bool localSnapshot) {
    const auto definitions=localSnapshot?std::map<ObjectId,std::string>{}:assetAnchors(info,false);
    std::map<ObjectId,std::string> result;
    std::set<std::string> seen;
    for (const auto id:registry.contents) {
        const auto definition=definitions.find(id);
        auto key=localSnapshot?Json::array({"local",id}).dump():
            definition!=definitions.end() && !seen.contains(definition->second)?definition->second:
            Json::array({"name",narrow(objects.at(id)->name)}).dump();
        seen.insert(key);
        result.emplace(id,std::move(key));
    }
    return result;
}

void writeOrigins(ProbeState& scene,Json origins,const std::string& preset,
    const std::map<ObjectId,std::string>& keys,const Ids& targets) {
    auto info=metadata(scene);
    for (const auto& [id,key]:keys) origins[preset][key]=targets.at(id);
    if (origins.empty()) info.erase(detail_scene::presetOriginsKey);
    else info[detail_scene::presetOriginsKey]=std::move(origins);
    setMetadata(scene,info);
}

std::string ownerPin(const Json& instance) {
    return Json::array({instance.at("assetId"),revisionField(instance,"revision"),instance.at("hash")}).dump();
}

std::map<ObjectId,std::string> ownerPins(const Json& info) {
    std::map<ObjectId,std::string> pins;
    std::map<std::string,std::string> instances;
    for (const auto& instance:info.at("instances")) {
        const auto pin=ownerPin(instance);
        instances.emplace(instance.at("id").get<std::string>(),pin);
        for (const auto& [_,runtime]:instance.at("elements").items()) pins.emplace(stateUnsigned(runtime),pin);
        if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end())
            for (const auto& runtime:*attachments) pins.emplace(stateUnsigned(runtime),pin);
    }
    const auto edits=edit_mode::readSceneEditsFromJson(info);
    for (const auto& [object,origin]:edits.objects)
        if (const auto owner=instances.find(origin.instanceId);owner!=instances.end()) pins.try_emplace(object,owner->second);
    return pins;
}

template<class Visit>
void visitReferences(const SavedObject& object,Visit&& visit) {
    (void)edit_mode::scene_detail::removalReferenceMatching(object,[&](ObjectId id) {
        if (id && id<UINT64_MAX-1) visit(id);
        return false;
    });
    if (object.custom.slot && object.custom.slot->itemSizeLink) visit(object.custom.slot->itemSizeLink->itemId);
}

ProbeState retainObjects(const ProbeState& source,const std::set<ObjectId>& selected) {
    ProbeState fragment;
    for (const auto& object:source.objects) if (selected.contains(object.id)) {
        fragment.objects.push_back(object);
        if (object.basic.image) {
            const auto key=imageVisualIdentity(object.basic.image->path);
            if (const auto visual=source.imageVisuals.find(key);visual!=source.imageVisuals.end())
                fragment.imageVisuals.emplace(key,visual->second);
        }
    }
    for (const auto& link:source.links)
        if (selected.contains(link.parent) && selected.contains(link.child)) fragment.links.push_back(link);
    selectAssetAudioState(fragment,source,selected,SelectedAudioScopes::Preserve);
    for (const auto& binding:source.eventBindings) if (selected.contains(binding.objectId)) fragment.eventBindings.push_back(binding);
    for (const auto& object:fragment.objects) if (object.basic.particlePlayback) {
        const auto* definition=findAssetParticleDefinition(source,assetParticleContext(source,object.id),
            object.basic.particlePlayback->particleId);
        if (definition && std::ranges::find(fragment.particleDefinitions,*definition)==fragment.particleDefinitions.end())
            fragment.particleDefinitions.push_back(*definition);
    }
    return fragment;
}

std::set<ObjectId> retainDisplayHelpers(const ProbeState& current,
    const std::map<ObjectId,std::string>& oldPins,const std::map<ObjectId,std::string>& exactAnchors,
    const std::map<std::string,ObjectId>& incomingAnchors,std::set<ObjectId>& retained) {
    std::set<ObjectId> helperRoots;
    if (retained.empty()) return helperRoots;
    const edit_mode::scene_detail::SceneIndex index(current);
    std::vector<ObjectId> pending(retained.begin(),retained.end());
    for (std::size_t i=0;i<pending.size();++i) {
        const auto& object=*index.objects.at(pending[i]);
        const auto owner=oldPins.find(object.id);
        if (owner==oldPins.end()) continue;
        std::vector<ObjectId> helpers;
        if (object.basic.hoverSend) helpers=object.basic.hoverSend->targetIds;
        if (object.custom.item && object.custom.item->tooltip) {
            const auto& tooltip=*object.custom.item->tooltip;
            helpers.push_back(tooltip.displayObjectId);
            helpers.push_back(tooltip.textObjectId);
        }
        for (const auto helper:helpers) {
            if (!helper || retained.contains(helper)) continue;
            const auto anchor=exactAnchors.find(helper);
            if (anchor==exactAnchors.end() || incomingAnchors.contains(anchor->second)) continue;
            auto root=helper;
            while (index.graph.parent(root) && !retained.contains(root)) {
                const auto& data=*index.objects.at(root);
                if (data.basic.hoverReceive && data.componentEnabled(ComponentType::HoverReceive)) break;
                root=*index.graph.parent(root);
            }
            const auto& display=*index.objects.at(root);
            if (retained.contains(root) || !display.basic.hoverReceive || !display.componentEnabled(ComponentType::HoverReceive))
                continue;
            const auto children=SlotManager::sceneSubtree(index.graph,root);
            if (!std::ranges::all_of(children,[&](ObjectId id) {
                const auto pin=oldPins.find(id);
                return pin!=oldPins.end() && pin->second==owner->second && !directEditExposure(*index.objects.at(id));
            })) continue;
            helperRoots.insert(root);
            for (const auto id:children) if (retained.insert(id).second) pending.push_back(id);
        }
    }
    return helperRoots;
}

Json canonicalGroups(const edit_mode::EditGroups& groups,const Ids& objects) {
    const auto remapped=edit_mode::remapEditGroups(groups,objects);
    const edit_mode::EditGroupIndex index(remapped);
    auto ordered=index.bottomUp();
    std::map<edit_mode::EditGroupId,ObjectId> firstMember;
    for (const auto& id:ordered) {
        ObjectId first=UINT64_MAX;
        for (const auto& member:remapped.at(id).members) {
            const auto* object=std::get_if<ObjectId>(&member);
            first=std::min(first,object?*object:firstMember.at(std::get<edit_mode::EditGroupId>(member)));
        }
        firstMember.emplace(id,first);
    }
    // Copied groups receive new IDs. Use relative members and retain
    // child-before-parent order when a group shares its first leaf with a parent.
    std::stable_sort(ordered.begin(),ordered.end(),[&](const auto& left,const auto& right) {
        return firstMember.at(left)<firstMember.at(right);
    });
    std::map<edit_mode::EditGroupId,std::size_t> groupIds;
    for (const auto& id:ordered) groupIds.emplace(id,groupIds.size());
    auto rows=Json::array();
    for (const auto& id:ordered) {
        const auto& group=remapped.at(id);
        auto members=Json::array();
        for (const auto& member:group.members)
            if (const auto* object=std::get_if<ObjectId>(&member)) members.push_back({{"objectId",*object}});
            else members.push_back({{"groupId",groupIds.at(std::get<edit_mode::EditGroupId>(member))}});
        rows.push_back({group.dragEnabled,std::move(members)});
    }
    return rows;
}

CanonicalScene canonical(const ProbeState& scene,const Json& info,const std::map<ObjectId,std::string>& anchors,
    const std::map<ObjectId,std::string>& owners,ObjectId root,bool automatic,bool openEffectEnabled,
    const std::set<ObjectId>& selected,
    const std::map<ObjectId,CanonicalScene::Member>& members) {
    auto copy=retainObjects(scene,selected);
    auto edits=edit_mode::readSceneEditsFromJson(info);
    auto attributes=Json::array();
    auto external=std::map<std::string,ObjectId>{};
    CanonicalScene result;
    Ids ids;
    for (auto& object:copy.objects) {
        result.objects.push_back(object.id);
        ids.emplace(object.id,static_cast<ObjectId>(result.objects.size()));
        auto owned=Json::object();
        if (const auto found=owners.find(object.id);found!=owners.end()) owned["owner"]=found->second;
        if (const auto found=edits.objects.find(object.id);found!=edits.objects.end()) owned["origin"]={
            found->second.source.assetId,found->second.source.revision,found->second.source.prefabId};
        attributes.push_back({std::move(owned),gallery_scene::copyObjectLayer(info,object)});
        visitReferences(object,[&](ObjectId target) {
            if (selected.contains(target)) return;
            // Object IDs in sibling details change on import. Give each
            // reference a local slot and compare its actual destination below.
            if (const auto member=members.find(target);member!=members.end()) {
                if (ids.emplace(target,selected.size()+result.objectTargets.size()+1).second)
                    result.objectTargets.push_back(member->second);
                return;
            }
            const auto anchor=anchors.find(target);
            if (anchor==anchors.end()) throw E_ACCESSDENIED;
            external.emplace(anchor->second,target);
        });
        if (object.id==root) object.name.clear();
        if (const auto& action=object.basic.clickAction;action && action->type==LaunchType::DetailScene) {
            result.launchTargets.push_back(action->path);
            object.basic.clickAction->path=L"@subscene";
        }
    }
    for (const auto& [_,runtime]:external) ids.emplace(runtime,static_cast<ObjectId>(ids.size()+1));
    // Native order keys are allocated independently per sorting layer. Their
    // relative numeric values across layers are not part of the arrangement.
    for (const auto& [_,order]:managed_order_detail::layers(copy))
        for (std::size_t rank=0;rank<order.size();++rank)
            copy.objects[order[rank]].transform.loadOrder=static_cast<std::int64_t>(rank);
    remapScene(copy,ids);
    std::ranges::sort(copy.links,{},[](const auto& link) { return std::pair{link.parent,link.child}; });
    auto externalPins=Json::array();
    for (const auto& [key,_]:external) externalPins.push_back(key);
    // Relative object IDs and paint order are portable. Group structure, event
    // definitions, and source bindings still take part in the equality check.
    Ids retained;
    for (const auto id:result.objects) retained.emplace(id,ids.at(id));
    auto groups=canonicalGroups(edits.groups,retained);
    auto supplies=Json::object();
    if (const auto found=info.find(resource_consumers::supplyMetadataKey);found!=info.end()) {
        auto selectedSupply=Json{{resource_consumers::supplyMetadataKey,*found}};
        resource_consumers::remapObjectSources(selectedSupply,retained);
        const auto references=selectedSupply.find(resource_consumers::supplyMetadataKey);
        if (references!=selectedSupply.end()) for (const auto& [slot,record]:references->items())
            if (const auto id=resource_consumers::supplyObjectId(slot,record.at("type").get_ref<const std::string&>());
                id && *id<=result.objects.size()) supplies[slot]=record;
    }
    result.contents=Json::array({automatic,openEffectEnabled,sceneJson(copy),std::move(attributes),std::move(externalPins),
        std::move(groups),std::move(supplies)});
    return result;
}

bool matchingName(std::wstring_view source,std::wstring_view existing) {
    if (source==existing) return true;
    const auto first=detail_scene::model_detail::numberedName(source);
    const auto other=detail_scene::model_detail::numberedName(existing);
    return other.next>first.next && detail_scene::model_detail::withOrdinal(first.base,other.next-1)==existing;
}

using CanonicalScenes=std::map<ObjectId,CanonicalScene>;
using NamedScenes=std::map<std::wstring,ObjectId,std::less<>>;

CanonicalScenes collectScenes(const ProbeState& scene,const Json& info,const std::map<ObjectId,std::string>& anchors,
    const std::map<ObjectId,std::string>& owners,const detail_scene::Registry& registry,NamedScenes& names) {
    CanonicalScenes result;
    if (registry.contents.empty()) return result;
    const edit_mode::scene_detail::SceneIndex index(scene);
    std::map<ObjectId,std::set<ObjectId>> sections;
    std::map<ObjectId,CanonicalScene::Member> members;
    for (const auto id:registry.contents) {
        profileCancellationPoint();
        names.emplace(index.objects.at(id)->name,id);
        auto& section=sections[id];
        section=SlotManager::sceneSubtree(index.graph,id);
        for (const auto object:section) members.emplace(object,CanonicalScene::Member{id,0});
    }
    // Keep the same per-section order as retainObjects, independent of IDs.
    std::map<ObjectId,std::size_t> positions;
    for (const auto& object:scene.objects)
        if (auto found=members.find(object.id);found!=members.end())
            found->second.position=positions[found->second.section]++;
    for (const auto id:registry.contents) {
        profileCancellationPoint();
        try {
            result.emplace(id,canonical(scene,info,anchors,owners,id,registry.automaticEntrance.contains(id),
                registry.openEffectEnabled(id),sections.at(id),members));
        } catch (HRESULT code) {
            if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
            // An unproved match remains a separate scene.
        }
    }
    return result;
}

template<class Match>
bool equivalentTargets(const CanonicalScene& incoming,const CanonicalScene& current,
    const NamedScenes& incomingNames,const NamedScenes& currentNames,Match matches) {
    if (incoming.launchTargets.size()!=current.launchTargets.size() ||
        incoming.objectTargets.size()!=current.objectTargets.size()) return false;
    for (std::size_t i=0;i<incoming.objectTargets.size();++i) {
        const auto& first=incoming.objectTargets[i];
        const auto& second=current.objectTargets[i];
        if (first.position!=second.position || !matches(first.section,second.section)) return false;
    }
    for (std::size_t i=0;i<incoming.launchTargets.size();++i) {
        const auto& first=incoming.launchTargets[i];
        const auto& second=current.launchTargets[i];
        const auto source=incomingNames.find(first);
        const auto target=currentNames.find(second);
        if (source==incomingNames.end() || target==currentNames.end()) {
            if (source!=incomingNames.end() || target!=currentNames.end() || first!=second) return false;
        } else if (!matches(source->second,target->second)) return false;
    }
    return true;
}

Ids reusableScenes(const CanonicalScenes& incoming,const CanonicalScenes& current,
    const NamedScenes& incomingNames,const NamedScenes& currentNames,
    const detail_scene::Registry& ordered,const std::map<ObjectId,const SavedObject*>& incomingObjects,
    const std::map<ObjectId,const SavedObject*>& currentObjects,const Ids& previous) {
    std::map<ObjectId,std::set<ObjectId>> possible;
    for (const auto& [id,scene]:incoming) {
        auto& targets=possible[id];
        for (const auto& [oldId,oldScene]:current)
            if (matchingName(incomingObjects.at(id)->name,currentObjects.at(oldId)->name) && scene.contents==oldScene.contents)
                targets.insert(oldId);
    }
    Ids chosen;
    std::set<ObjectId> used;
    // Test the required links together before preferring an exact name.
    // Choosing exact names independently can discard an already matched cycle.
    const auto choose=[&](ObjectId id,ObjectId oldId) {
        Ids pending;
        std::set<ObjectId> claimed;
        std::vector<std::pair<ObjectId,ObjectId>> required{{id,oldId}};
        for (std::size_t i=0;i<required.size();++i) {
            profileCancellationPoint();
            const auto [source,target]=required[i];
            if (const auto known=chosen.find(source);known!=chosen.end()) {
                if (known->second!=target) return false;
                continue;
            }
            const auto [entry,inserted]=pending.try_emplace(source,target);
            if (!inserted) {
                if (entry->second!=target) return false;
                continue;
            }
            const auto candidates=possible.find(source);
            if (candidates==possible.end() || !candidates->second.contains(target) ||
                used.contains(target) || !claimed.insert(target).second) return false;
            if (!equivalentTargets(incoming.at(source),current.at(target),incomingNames,currentNames,
                [&](ObjectId linkedSource,ObjectId linkedTarget) {
                    required.emplace_back(linkedSource,linkedTarget);
                    return true;
                })) return false;
        }
        chosen.merge(pending);
        used.merge(claimed);
        return true;
    };
    // Reserve equivalent exact names across the whole input before a sibling
    // without an exact match can claim another section's numbered name.
    for (const auto id:ordered.contents) {
        if (chosen.contains(id)) continue;
        const auto exact=currentNames.find(incomingObjects.at(id)->name);
        if (exact!=currentNames.end()) choose(id,exact->second);
    }
    for (const auto id:ordered.contents) {
        if (chosen.contains(id)) continue;
        const auto candidates=possible.find(id);
        if (candidates==possible.end()) continue;
        const auto exact=currentNames.find(incomingObjects.at(id)->name);
        // An earlier import is only a preference among equivalent copies.
        const auto preferred=previous.find(id);
        if (preferred!=previous.end() && (exact==currentNames.end() || preferred->second!=exact->second) &&
            candidates->second.contains(preferred->second) && choose(id,preferred->second)) continue;
        for (const auto target:candidates->second)
            if ((exact==currentNames.end() || target!=exact->second) &&
                (preferred==previous.end() || target!=preferred->second) && choose(id,target)) break;
    }
    return chosen;
}

void mergeGroupMembership(edit_mode::SceneEdits& target,edit_mode::SceneEdits incoming) {
    for (const auto& [id,origin]:incoming.objects) {
        const auto [found,inserted]=target.objects.try_emplace(id,origin);
        if (!inserted && found->second!=origin) throw E_ACCESSDENIED;
    }
    std::vector<edit_mode::EditGroupId> collisions;
    for (const auto& [id,group]:incoming.groups)
        if (target.groups.contains(id) && target.groups.at(id)!=group) collisions.push_back(id);
    for (const auto& id:collisions) {
        const auto fresh=uuid();
        for (auto& [_,parent]:incoming.groups) for (auto& member:parent.members)
            if (const auto* nested=std::get_if<edit_mode::EditGroupId>(&member);nested && *nested==id) member=fresh;
        auto extracted=incoming.groups.extract(id);
        extracted.key()=fresh;
        incoming.groups.insert(std::move(extracted));
    }
    for (const auto& [id,group]:incoming.groups) {
        const auto [found,inserted]=target.groups.try_emplace(id,group);
        if (!inserted && found->second!=group) throw E_ACCESSDENIED;
    }
}

void mergeOwner(Json& target,const Json& kept) {
    if (revisionField(target,"revision")!=revisionField(kept,"revision") || target.at("hash")!=kept.at("hash") ||
        !sameContentOrigin(target,kept)) throw E_ACCESSDENIED;
    auto& elements=target.at("elements");
    auto& baseline=target.at("baseline");
    const auto& previous=kept.at("baseline");
    const auto attach=[&](const Json& id) {
        auto& attachments=target["attachmentIds"];
        if (attachments.is_null()) attachments=Json::array();
        if (std::ranges::find(attachments,id)==attachments.end()) attachments.push_back(id);
    };
    for (const auto& [stable,runtime]:kept.at("elements").items()) {
        if (elements.contains(stable)) {
            // One exact authored object owns a stable ID. An independently
            // edited preset copy can stay as a private member of this owner.
            if (elements.at(stable)!=runtime) {
                const auto incoming=elements.at(stable);
                elements[stable]=runtime;
                attach(incoming);
            }
            continue;
        }
        elements[stable]=runtime;
        const auto stableId=stateUnsigned(Json(stable));
        const auto object=std::ranges::find_if(previous.at("objects"),[&](const Json& value) {
            return stateUnsigned(value.at("id"))==stableId;
        });
        if (object==previous.at("objects").end()) throw E_INVALIDARG;
        const auto& objects=baseline.at("objects");
        if (std::ranges::none_of(objects,[&](const auto& value) {return stateUnsigned(value.at("id"))==stableId;}))
            baseline.at("objects").push_back(*object);
        auto& tombstones=target.at("tombstones");
        std::erase(tombstones.get_ref<Json::array_t&>(),Json(stableId));
    }
    auto& links=baseline.at("links");
    for (const auto& link:previous.at("links"))
        if (elements.contains(std::to_string(stateUnsigned(link.at("parent")))) &&
            elements.contains(std::to_string(stateUnsigned(link.at("child")))) &&
            std::ranges::none_of(links,[&](const auto& value) {return value.at("child")==link.at("child");}))
            links.push_back(link);
    if (const auto attachments=kept.find("attachmentIds");attachments!=kept.end())
        for (const auto& id:*attachments) attach(id);
    target["nextStableId"]=std::max(target.at("nextStableId").get<ObjectId>(),kept.at("nextStableId").get<ObjectId>());
}

void omitReplacedDetailMembership(Json& info,const std::set<ObjectId>& omitted,const ProbeState& incoming) {
    if (omitted.empty()) return;
    auto edits=edit_mode::readSceneEditsFromJson(info);
    Ids remaining;
    for (const auto& object:incoming.objects)
        if (!omitted.contains(object.id)) remaining.emplace(object.id,object.id);
    std::erase_if(edits.objects,[&](const auto& row) {return omitted.contains(row.first);});
    edits.groups=edit_mode::remapEditGroups(edits.groups,remaining);
    edit_mode::writeSceneEditsToJson(info,edits);
    for (auto& instance:info.at("instances")) {
        std::erase_if(instance.at("elements").get_ref<Json::object_t&>(),[&](const auto& row) {
            return omitted.contains(stateUnsigned(row.second));
        });
        if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end()) {
            std::erase_if(attachments->get_ref<Json::array_t&>(),[&](const auto& id) {return omitted.contains(stateUnsigned(id));});
            if (attachments->empty()) instance.erase(attachments);
        }
    }
    gallery_scene::remapObjects(info,remaining);
    resource_consumers::remapObjectSources(info,remaining);
}

} // namespace preset_detail_merge

preset_detail_merge::Result LibraryManager::Impl::mergePresetDetails(ProbeState& incoming,const ProbeState& current,
    Json* diagnostics,bool localSnapshot) try {
    using namespace preset_detail_merge;
    auto info=metadata(incoming);
    const auto oldInfo=metadata(current);
    const auto old=detail_scene::readRegistry(oldInfo);
    const auto added=detail_scene::readRegistry(info);
    const auto newObjects=objectIndex(incoming);
    const auto inputPreset=presetId(info);
    if (!safeId(inputPreset)) throw E_INVALIDARG;
    const auto keys=sectionKeys(info,added,newObjects,localSnapshot);
    auto origins=oldInfo.value(detail_scene::presetOriginsKey,Json::object());
    if (!origins.is_object()) origins=Json::object();
    if (!old.root) {
        Result result;
        for (const auto id:added.contents) result.targets.emplace(id,id);
        writeOrigins(incoming,Json::object(),inputPreset,keys,result.targets);
        if (diagnostics) diagnostics->push_back({{"kind","preset-detail-scenes-merge"},{"retained",0},
            {"reused",0},{"added",added.contents.size()}});
        return result;
    }
    const auto currentBindings=compileUserEditBindings(current);
    const auto oldObjects=objectIndex(current);
    const auto oldOwners=ownerPins(oldInfo),newOwners=ownerPins(info);
    const auto exactOldAnchors=assetAnchors(oldInfo), newAnchors=assetAnchors(info);
    auto retained=descendants(current,{old.root});
    std::optional<decltype(assetAnchors(oldInfo))> developmentAnchors;
    std::set<std::string> changedDevelopmentOwners;
    // Shared references follow the verified asset lineage. A retained detail
    // still needs separate evidence before it can stand in for an incoming one.
    if (mutableDevelopmentHead(developmentContentRevision)) {
        std::set<std::string> requiredOwnerPins;
        const auto requireOwner=[&](ObjectId id) {
            if (const auto owner=oldOwners.find(id);owner!=oldOwners.end()) requiredOwnerPins.insert(owner->second);
        };
        for (const auto id:retained) {
            requireOwner(id);
            visitReferences(*oldObjects.at(id),requireOwner);
        }
        for (const auto& instance:info.at("instances")) {
            const auto previous=std::ranges::find_if(oldInfo.at("instances"),[&](const Json& row) {
                return row.at("assetId")==instance.at("assetId");
            });
            if (previous==oldInfo.at("instances").end() || instance.at("hash")==previous->at("hash") ||
                !requiredOwnerPins.contains(ownerPin(*previous)) ||
                !mutableDevelopmentHead(revisionField(instance,"revision"),instance) ||
                !mutableDevelopmentHead(revisionField(*previous,"revision"),*previous) ||
                !sameContentOrigin(instance,*previous)) continue;
            (void)readExactInstancePackage(instance);
            (void)readExactInstancePackage(*previous);
            changedDevelopmentOwners.insert(instance.at("assetId").get<std::string>());
            if (!developmentAnchors) developmentAnchors=exactOldAnchors;
            for (const auto& [stable,runtime]:previous->at("elements").items()) {
                const auto saved=instance.at("elements").find(stable);
                if (saved!=instance.at("elements").end())
                    developmentAnchors->at(stateUnsigned(runtime))=newAnchors.at(stateUnsigned(*saved));
            }
        }
    }
    const auto& oldAnchors=developmentAnchors?*developmentAnchors:exactOldAnchors;
    Ids previous;
    if (const auto known=origins.find(inputPreset);known!=origins.end() && known->is_object()) {
        for (const auto& [id,key]:keys)
            if (const auto target=known->find(key);target!=known->end() && target->is_number_unsigned()) {
                const auto oldId=target->get<ObjectId>();
                if (old.isContent(oldId)) previous.emplace(id,oldId);
            }
    }
    NamedScenes existingNames, candidateNames;
    const auto existing=collectScenes(current,oldInfo,exactOldAnchors,oldOwners,old,existingNames);
    const auto candidates=collectScenes(incoming,info,newAnchors,newOwners,added,candidateNames);

    Result result;
    Ids remapped;
    std::set<ObjectId> omitted;
    const auto reused=reusableScenes(candidates,existing,candidateNames,existingNames,added,newObjects,oldObjects,previous);
    for (const auto& [id,oldId]:reused) {
        result.targets.emplace(id,oldId);
        result.names.emplace(newObjects.at(id)->name,oldObjects.at(oldId)->name);
        const auto& contents=candidates.at(id).objects;
        const auto& match=existing.at(oldId).objects;
        for (std::size_t i=0;i<contents.size();++i) {
            remapped.emplace(contents[i],match[i]);
            omitted.insert(contents[i]);
        }
    }
    omitReplacedDetailMembership(info,omitted,incoming);
    detail_scene::Names occupied;
    for (const auto& [name,_]:existingNames) occupied.insert(name);
    std::vector<std::wstring> newNames;
    for (const auto id:added.contents) if (!omitted.contains(id)) newNames.push_back(newObjects.at(id)->name);
    const auto assigned=detail_scene::allocateIncomingNames(occupied,newNames);
    result.names.insert(assigned.begin(),assigned.end());
    if (added.root) {
        remapped.emplace(added.root,old.root);
        remapped.emplace(added.backdrop,old.backdrop);
        omitted.insert({added.root,added.backdrop});
    }
    incoming.nextObjectId=std::max(nextId(current),nextId(incoming));
    for (const auto& object:incoming.objects)
        if (!omitted.contains(object.id)) remapped.emplace(object.id,reserveObjectId(incoming.nextObjectId));
    for (const auto id:added.contents) result.targets.try_emplace(id,remapped.at(id));
    if (!current.sceneId.empty()) incoming.sceneId=current.sceneId;

    std::map<std::string,ObjectId> incomingAnchors;
    for (const auto& [id,stable]:newAnchors)
        if (const auto target=remapped.find(id);target!=remapped.end()) incomingAnchors.emplace(stable,target->second);
    const auto helperRoots=retainDisplayHelpers(current,oldOwners,oldAnchors,incomingAnchors,retained);
    auto preserved=retainObjects(current,retained);
    if (!helperRoots.empty()) {
        const edit_mode::scene_detail::SceneIndex index(current);
        TransformMap local;
        for (const auto& object:current.objects) local.emplace(object.id,object.transform);
        const auto world=resolveTransforms(index.graph,local);
        if (!world) throw E_INVALIDARG;
        for (auto& object:preserved.objects) if (helperRoots.contains(object.id) &&
            std::ranges::none_of(preserved.links,[&](const auto& link) {return link.child==object.id;})) {
            object.transform=world->at(object.id);
            object.transform.active=false;
        }
    }
    Ids externalReferences;
    for (const auto& object:preserved.objects) visitReferences(object,[&](ObjectId target) {
        if (retained.contains(target) || !oldObjects.contains(target)) return;
        const auto anchor=oldAnchors.find(target);
        if (anchor==oldAnchors.end() || !incomingAnchors.contains(anchor->second)) throw E_ACCESSDENIED;
        externalReferences.emplace(target,incomingAnchors.at(anchor->second));
    });
    for (auto& object:preserved.objects) edit_mode::scene_detail::remapClonedObjectReferences(object,externalReferences);

    info.erase(detail_scene::presetOriginsKey);
    setMetadata(incoming,info);
    std::erase_if(incoming.objects,[&](const auto& object) {return omitted.contains(object.id);});
    std::erase_if(incoming.links,[&](const auto& link) {
        return omitted.contains(link.child) || (omitted.contains(link.parent) && link.parent!=added.root);
    });
    std::erase_if(incoming.eventBindings,[&](const auto& event) {return omitted.contains(event.objectId);});
    std::erase_if(incoming.audio.events,[&](const auto& event) {return omitted.contains(event.objectId);});
    remapScene(incoming,remapped);
    info=metadata(incoming);
    auto incomingEdits=edit_mode::readSceneEditsFromJson(info);
    for (auto& instance:info.at("instances")) detail_scene::rewriteIncomingLaunchOverrides(instance,result.names);
    auto oldEdits=edit_mode::readSceneEditsFromJson(oldInfo);
    Ids retainedIdentity;
    for (const auto id:retained) retainedIdentity.emplace(id,id);
    std::erase_if(oldEdits.objects,[&](const auto& item) {return !retained.contains(item.first);});
    oldEdits.groups=edit_mode::remapEditGroups(oldEdits.groups,retainedIdentity);
    std::set<std::string> editOwners;
    for (const auto& [_,origin]:oldEdits.objects) editOwners.insert(origin.instanceId);
    auto& instances=info.at("instances");
    std::set<std::string> developmentKeepers;
    for (auto instance:oldInfo.at("instances")) {
        std::erase_if(instance.at("elements").get_ref<Json::object_t&>(),[&](const auto& value) {
            return !retained.contains(stateUnsigned(value.second));
        });
        if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end()) {
            std::erase_if(attachments->get_ref<Json::array_t&>(),[&](const auto& id) {return !retained.contains(stateUnsigned(id));});
            if (attachments->empty()) instance.erase(attachments);
        }
        const auto owner=instance.at("id").get<std::string>();
        if (instance.at("elements").empty() && !instance.contains("attachmentIds") && !editOwners.contains(owner)) continue;
        const auto belongsToKept=[&](const std::string& key) {
            if (!currentBindings) return false;
            const auto binding=currentBindings->editorBindings.find({owner,key});
            return binding!=currentBindings->editorBindings.end() && retained.contains(binding->second.objectId);
        };
        const auto found=std::ranges::find_if(instances,[&](const Json& row) {return row.at("assetId")==instance.at("assetId");});
        const auto reconcile=found!=instances.end() && changedDevelopmentOwners.contains(instance.at("assetId").get_ref<const std::string&>());
        for (const auto* key:{"userOverrides","controlOverrides"}) {
            if (found!=instances.end() && found->contains(key) && !reconcile)
                std::erase_if(found->at(key).get_ref<Json::object_t&>(),[&](const auto& row) {return belongsToKept(row.first);});
            if (instance.contains(key)) {
                auto& overrides=instance.at(key).get_ref<Json::object_t&>();
                std::erase_if(overrides,[&](const auto& row) {return !belongsToKept(row.first);});
                if (found!=instances.end() && !reconcile) for (const auto& [id,value]:overrides) (*found)[key][id]=value;
            }
        }
        if (found==instances.end()) {
            if (std::ranges::any_of(instances,[&](const Json& row) {return row.at("id")==owner;})) throw E_ACCESSDENIED;
            instances.push_back(std::move(instance));
        } else if (reconcile) {
            // Keep each exact pin separate until the existing asset merge has
            // reconciled the retained object's provenance and scoped resources.
            const auto donor=uuid();
            instance["id"]=donor;
            // The donor contains only retained objects. Scene-wide overrides
            // and deletions from its replaced main scene cannot affect the preset.
            instance["tombstones"]=Json::array();
            instance.erase("commonOptionOverrides");
            instance.erase("commonOptionExclusions");
            for (auto& [_,origin]:oldEdits.objects) if (origin.instanceId==owner) origin.instanceId=donor;
            developmentKeepers.insert(found->at("id").get<std::string>());
            instances.push_back(std::move(instance));
        } else {
            for (auto& [_,origin]:oldEdits.objects) if (origin.instanceId==owner) origin.instanceId=found->at("id").get<std::string>();
            mergeOwner(*found,instance);
        }
    }
    mergeGroupMembership(incomingEdits,std::move(oldEdits));
    edit_mode::writeSceneEditsToJson(info,incomingEdits);
    for (const auto& object:preserved.objects)
        gallery_scene::assignObjectLayer(info,object,gallery_scene::copyObjectLayer(oldInfo,object));
    if (const auto supplies=oldInfo.find(resource_consumers::supplyMetadataKey);supplies!=oldInfo.end())
        for (const auto& [slot,record]:supplies->items())
            if (const auto owner=resource_consumers::supplyObjectId(slot,record.at("type").get_ref<const std::string&>());
                owner && retained.contains(*owner)) info[resource_consumers::supplyMetadataKey][slot]=record;
    for (const auto& [key,visual]:preserved.imageVisuals) {
        const auto [found,inserted]=incoming.imageVisuals.try_emplace(key,visual);
        if (!inserted && found->second!=visual) throw E_ACCESSDENIED;
    }
    mergeAssetAudioState(incoming,preserved);
    mergeAssetParticleState(incoming,preserved);
    std::vector<ObjectId> sourceObjects,contents,automatic,disabledOpenEffects;
    std::map<ObjectId,LaunchAction> sourceLaunches;
    for (const auto& object:incoming.objects) {
        sourceObjects.push_back(object.id);
        if (object.basic.clickAction && object.basic.clickAction->type==LaunchType::DetailScene)
            sourceLaunches.emplace(object.id,*object.basic.clickAction);
    }
    for (const auto id:added.contents) if (!omitted.contains(id)) {
        contents.push_back(remapped.at(id));
        if (added.automaticEntrance.contains(id)) automatic.push_back(remapped.at(id));
        if (!added.openEffectEnabled(id)) disabledOpenEffects.push_back(remapped.at(id));
    }
    incoming.objects.insert(incoming.objects.end(),std::make_move_iterator(preserved.objects.begin()),
        std::make_move_iterator(preserved.objects.end()));
    incoming.links.insert(incoming.links.end(),preserved.links.begin(),preserved.links.end());
    detail_scene::model_detail::updateRegistryMetadata(info,old);
    setMetadata(incoming,info);
    detail_scene::attachIncoming(incoming,contents,sourceObjects,automatic,disabledOpenEffects);
    writeOrigins(incoming,std::move(origins),inputPreset,keys,result.targets);
    for (auto& object:incoming.objects)
        if (const auto launch=sourceLaunches.find(object.id);launch!=sourceLaunches.end()) {
            object.basic.clickAction=launch->second;
            detail_scene::rewriteIncomingLaunch(object,result.names);
        }
    if (!developmentKeepers.empty()) normalizeAssetInstances(incoming,diagnostics,developmentKeepers,retained);
    pruneImageVisuals(incoming);
    projectImageVisuals(incoming);
    requireCompatible(sceneRequirements(incoming,true));
    edit_mode::scene_detail::prepareWithMembers(incoming);
    if (diagnostics) diagnostics->push_back({{"kind","preset-detail-scenes-merge"},{"retained",old.contents.size()},
        {"reused",reused.size()},{"added",contents.size()}});
    return result;
} catch (HRESULT code) {
    if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
    throw LibraryFailure{code,L"하위 장면의 구성이나 연결을 보존할 수 없어 기존 장면을 유지했습니다.",
        "failed",Json::array(),"PRESET_DETAIL_SCENES_MERGE_FAILED"};
}
