namespace asset_instance_merge {
using IdMap=std::map<ObjectId,ObjectId>;

[[noreturn]] void incompatible(const Json& instance,const char* reason,ObjectId object=0) {
    Json detail={{"kind","asset-instance-merge-blocked"},{"reason",reason},
        {"assetId",instance.at("assetId")},{"instanceId",instance.at("id")}};
    if (object) detail["objectId"]=stateWireUnsigned(object);
    throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
        L"중복 에셋의 구성이나 참조를 확인할 수 없어 기존 장면을 보존했습니다.",
        "failed",Json::array({std::move(detail)}),"ASSET_INSTANCE_MERGE_BLOCKED"};
}

struct InstanceObjects {
    IdMap ids,parents;
    std::map<ObjectId,const Json*> defaults;
    std::set<ObjectId> tombstones,attachments;

    explicit InstanceObjects(const Json& instance) {
        for (const auto& [stable,object]:instance.at("elements").items())
            ids.emplace(stateUnsigned(stable),stateUnsigned(object));
        const auto& baseline=instance.at("baseline");
        for (const auto& object:baseline.at("objects"))
            defaults.emplace(stateUnsigned(object.at("id")),&object);
        for (const auto& link:baseline.at("links"))
            parents.emplace(stateUnsigned(link.at("child")),stateUnsigned(link.at("parent")));
        for (const auto& stable:instance.value("tombstones",Json::array()))
            tombstones.insert(stateUnsigned(stable));
        for (const auto& object:instance.value("attachmentIds",Json::array()))
            attachments.insert(stateUnsigned(object));
    }
};

ObjectId mappedId(const IdMap& map,ObjectId id) {
    const auto found=map.find(id);
    return found==map.end()?id:found->second;
}

const Json* field(const Json* object,const std::string& key) {
    if (!object || !object->is_object()) return nullptr;
    const auto found=object->find(key);
    return found==object->end()?nullptr:&*found;
}

bool same(const Json* left,const Json* right) {
    return left && right?*left==*right:left==right;
}

// Compare both branches with their own installed defaults. All object-valued
// fields can merge independently. Arrays and scalars are edited as one value.
void mergeFields(Json& winner,const Json* winnerBase,const Json* older,const Json* olderBase) {
    if (!older || !older->is_object() || !winner.is_object()) throw E_INVALIDARG;
    std::set<std::string> keys;
    for (const auto& [key,_]:older->items()) keys.insert(key);
    if (olderBase && olderBase->is_object()) for (const auto& [key,_]:olderBase->items()) keys.insert(key);
    for (const auto& key:keys) {
        auto current=winner.find(key);
        const auto* base=field(winnerBase,key);
        const auto* previous=field(olderBase,key);
        const auto* value=field(older,key);
        if (same(value,previous)) continue;
        if (current!=winner.end() && base && previous && value && current->is_object() &&
            base->is_object() && previous->is_object() && value->is_object()) {
            mergeFields(*current,base,value,previous);
            continue;
        }
        // A field removed from the newer definition cannot be restored from
        // the old default. An independently added field can be carried over.
        if (!base && previous) continue;
        if (!same(current==winner.end()?nullptr:&*current,base)) continue;
        if (value) winner[key]=*value;
        else if (current!=winner.end()) winner.erase(current);
    }
}

Json objectState(SavedObject object,const IdMap& references,ObjectId id) {
    edit_mode::scene_detail::remapClonedObjectReferences(object,references);
    object.id=id;
    auto result=objectJson(object);
    // Insertion assigns managed order labels across the whole live layer.
    // These labels differ from package defaults even without a user edit.
    result.at("transform").erase("loadOrder");
    return result;
}

Json objectBaseline(const InstanceObjects& instance,ObjectId stable,const IdMap& references,ObjectId id) {
    const auto found=instance.defaults.find(stable);
    return found==instance.defaults.end()?Json():objectState(jsonObject(*found->second),references,id);
}

SavedObject mergedObject(Json& next,const Json& current,const Json& latestBase,const Json& older,const Json& olderBase) {
    next.at("components").erase("disabled");
    auto object=jsonObject(next);
    const auto disabled=[](const Json& value,const char* component) {
        const auto& components=value.at("components");
        const auto flags=components.find("disabled");
        return flags!=components.end() && std::ranges::find(*flags,Json(component))!=flags->end();
    };
    for (const auto& component:componentDescriptors) if (hasComponent(object,component.type)) {
        const auto key=component.commandKey;
        const auto keep=disabled(current,key),from=disabled(older,key);
        const auto adopt=keep==disabled(latestBase,key) && from!=disabled(olderBase,key);
        if (adopt?from:keep) object.disabledComponents.insert(component.type);
    }
    if (!validUpdateMsCombination(object)) throw E_INVALIDARG;
    return object;
}

ObjectId parentOf(const IdMap& parents,ObjectId object) {
    const auto found=parents.find(object);
    return found==parents.end()?0:found->second;
}

ObjectId baselineParent(const InstanceObjects& source,ObjectId stable,const IdMap& runtimeIds) {
    return parentOf(runtimeIds,parentOf(source.parents,stable));
}

bool isAllocatedDuplicateName(const detail_scene::Registry& registry,const std::map<ObjectId,const SavedObject*>& objects,
    ObjectId duplicate,ObjectId keeper) {
    const auto& declared=objects.at(keeper)->name;
    detail_scene::Names earlierNames;
    bool keeperRegistered=false;
    for (const auto id:registry.contents) {
        if (id==duplicate) {
            const auto& saved=objects.at(id)->name;
            return keeperRegistered && saved!=declared && detail_scene::allocateName(earlierNames,declared)==saved;
        }
        if (id==keeper) keeperRegistered=true;
        earlierNames.insert(objects.at(id)->name);
    }
    return false;
}

void retainEventBindings(auto& bindings,const IdMap& replacements,const std::set<ObjectId>& removed) {
    std::set<std::pair<ObjectId,PlaybackEvent>> seen;
    for (const auto& binding:bindings)
        if (!removed.contains(binding.objectId)) seen.emplace(binding.objectId,binding.event);
    std::erase_if(bindings,[&](const auto& binding) {
        if (!removed.contains(binding.objectId)) return false;
        const auto target=mappedId(replacements,binding.objectId);
        return removed.contains(target) || !seen.emplace(target,binding.event).second;
    });
    for (auto& binding:bindings) binding.objectId=mappedId(replacements,binding.objectId);
}

void mergeResourceSources(Json& metadata,const auto& before,const auto& after,
    const IdMap& replacements,const std::set<ObjectId>& removed) {
    const auto source=metadata.find(resource_consumers::supplyMetadataKey);
    if (source==metadata.end()) return;
    auto retained=Json::object();
    for (const auto& [key,record]:source->items()) {
        const auto& type=record.at("type").get_ref<const std::string&>();
        const auto object=resource_consumers::supplyObjectId(key,type);
        if (!object || !removed.contains(*object)) retained[key]=record;
    }
    for (const auto& [key,record]:source->items()) {
        const auto& type=record.at("type").get_ref<const std::string&>();
        const auto object=resource_consumers::supplyObjectId(key,type);
        if (!object || !replacements.contains(*object)) continue;
        const auto target=replacements.at(*object);
        if (removed.contains(target)) continue;
        const auto path=[&](const SavedObject& owner) {
            return key.ends_with(":image:indicator-empty")?resource_consumers::indicatorEmptyImage(owner):
                resource_consumers::objectResource(owner,type);
        };
        const auto previous=path(*before.at(*object));
        if (previous.empty() || previous!=path(*after.at(target))) continue;
        const auto destination=std::to_string(target)+key.substr(key.find(':'));
        if (!retained.contains(destination) || previous!=path(*before.at(target))) retained[destination]=record;
    }
    if (retained.empty()) metadata.erase(source);
    else *source=std::move(retained);
}

void mergeCommonOptions(Json& winner,const Json& older,const IdMap& stableIds) {
    const auto& baseline=winner.at("baseline");
    const auto options=baseline.find("commonOptions");
    if (options==baseline.end()) return;
    const auto overrides=older.find("commonOptionOverrides"),excluded=older.find("commonOptionExclusions");
    for (const auto& option:*options) {
        const auto& id=option.at("id").get_ref<const std::string&>();
        if (overrides!=older.end() && overrides->contains(id) &&
            (!winner.contains("commonOptionOverrides") || !winner.at("commonOptionOverrides").contains(id))) {
            winner["commonOptionOverrides"][id]=asset_common::checkedValue(
                option.at("kind").get_ref<const std::string&>(),overrides->at(id),false);
        }
        if (excluded==older.end() || !excluded->contains(id)) continue;
        for (const auto& target:excluded->at(id)) {
            const auto [object,field]=asset_common::targetKey(target);
            if (!stableIds.contains(object)) continue;
            const Json rebased={{"objectId",stableIds.at(object)},{"field",field}};
            if (!asset_common::containsTarget(option.at("targets"),rebased)) continue;
            auto& values=winner["commonOptionExclusions"][id];
            if (values.is_null()) values=Json::array();
            if (!asset_common::containsTarget(values,rebased)) values.push_back(rebased);
        }
    }
}

void mergeResourceScopes(ProbeState& scene,const Json& winner,const Json& older,const std::set<ObjectId>& owned) {
    const AssetParticleScope from{older.at("assetId").get<std::string>(),older.at("hash").get<std::string>()};
    const AssetParticleScope to{winner.at("assetId").get<std::string>(),winner.at("hash").get<std::string>()};
    if (from==to) return;
    std::set<std::string> particles,playlists;
    for (const auto& object:scene.objects) if (owned.contains(object.id)) {
        if (object.basic.particlePlayback && !object.basic.particlePlayback->particleId.empty())
            particles.insert(object.basic.particlePlayback->particleId);
        if (object.basic.audioPlayback && !object.basic.audioPlayback->playlistId.empty())
            playlists.insert(object.basic.audioPlayback->playlistId);
    }
    for (const auto& definition:scene.particleDefinitions)
        if (definition.scope()==to) particles.erase(definition.id);
    for (const auto& playlist:scene.audio.playlists)
        if (audioPlaylistInScope(playlist,to)) playlists.erase(playlist.id);
    std::vector<AssetParticleDefinition> movedParticles;
    for (auto definition:scene.particleDefinitions) if (definition.scope()==from && particles.contains(definition.id)) {
        definition.revisionHash=to.revisionHash;
        movedParticles.push_back(std::move(definition));
    }
    std::vector<AssetAudioPlaylist> movedPlaylists;
    for (auto playlist:scene.audio.playlists) if (audioPlaylistInScope(playlist,from) && playlists.contains(playlist.id)) {
        playlist.revisionHash=to.revisionHash;
        movedPlaylists.push_back(std::move(playlist));
    }
    scene.particleDefinitions.insert(scene.particleDefinitions.end(),movedParticles.begin(),movedParticles.end());
    scene.audio.playlists.insert(scene.audio.playlists.end(),movedPlaylists.begin(),movedPlaylists.end());
}

template<class RemapControl>
void mergePresetBinding(Json& root,const Json& winner,const Json& older,const RemapControl& remap) {
    const auto binding=root.find("presetBinding");
    if (binding==root.end()) return;
    const auto& winnerId=winner.at("id");
    const auto& olderId=older.at("id");
    auto& members=binding->at("members").get_ref<Json::array_t&>();
    if (std::ranges::any_of(members,[&](const Json& row){return row.at("instanceId")==winnerId;})) {
        std::erase_if(members,[&](const Json& row){return row.at("instanceId")==olderId;});
    } else for (auto& row:members) {
        if (row.at("instanceId")==olderId) row["instanceId"]=winnerId;
    }
    const auto settings=binding->find("settings");
    if (settings==binding->end()) return;
    std::set<std::string> retainedControls;
    for (auto& tab:settings->at("tabs")) for (auto& detail:tab.at("details")) for (auto& section:detail.at("sections"))
        for (const auto& item:section.at("items"))
            if (item.at("instanceId")==winnerId) retainedControls.insert(item.at("controlId").get<std::string>());
    for (auto& tab:settings->at("tabs")) for (auto& detail:tab.at("details")) for (auto& section:detail.at("sections")) {
        auto rows=Json::array();
        for (auto& item:section.at("items")) {
            if (item.at("instanceId")==olderId) {
                auto control=remap(item.at("controlId").get_ref<const std::string&>());
                if (!retainedControls.insert(control).second) continue;
                item["controlId"]=std::move(control);
                item["instanceId"]=winnerId;
                if (item.contains("showWhen")) {
                    auto& condition=item.at("showWhen").at("controlId");
                    condition=remap(condition.get_ref<const std::string&>());
                }
            }
            rows.push_back(std::move(item));
        }
        section["items"]=std::move(rows);
    }
    validateHudSettings(*settings);
}

void remapGroupOwnership(ProbeState& scene,edit_mode::SceneEdits& edits,const IdMap& replacements,
    const std::set<ObjectId>& removed) {
    std::set<ObjectId> occupied;
    for (const auto& [_,group]:edits.groups) for (const auto& member:group.members)
        if (const auto* id=std::get_if<ObjectId>(&member);id && !removed.contains(*id)) occupied.insert(*id);
    IdMap members;
    for (const auto& object:scene.objects) members.emplace(object.id,object.id);
    for (const auto& [from,to]:replacements)
        if (!removed.contains(to) && occupied.insert(to).second) members.emplace(from,to);
    edits.groups=edit_mode::remapEditGroups(edits.groups,members);
}

void retainSlotItems(const ProbeState& scene,const Json& older,const detail_scene::Registry& registry,
    const IdMap& beforeParents,IdMap& parents,const IdMap& replacements,const IdMap& authored,
    const std::set<ObjectId>& removed,const std::map<ObjectId,SavedObject*>& objects) {
    std::map<ObjectId,std::vector<ObjectId>> items;
    for (const auto& [child,parent]:parents)
        if (parent && !removed.contains(child) && !removed.contains(parent) &&
            objects.at(child)->custom.item && objects.at(parent)->custom.slot)
            items[parent].push_back(child);
    std::set<ObjectId> authoredIds;
    for (const auto& [_,id]:authored) authoredIds.insert(id);
    ObjectGraph originalGraph;
    std::optional<TransformMap> world;
    for (const auto& [slot,children]:items) {
        if (children.size()<2) continue;
        const auto incumbent=std::ranges::find_if(children,[&](ObjectId id){return parentOf(beforeParents,id)==slot;});
        if (incumbent==children.end()) incompatible(older,"conflicting-slot-items",slot);
        if (!world) {
            TransformMap local;
            for (const auto& object:scene.objects) {
                if (!originalGraph.add(object.id)) throw E_INVALIDARG;
                local.emplace(object.id,object.transform);
            }
            if (!originalGraph.assignLinks(scene.links)) throw E_INVALIDARG;
            world=resolveTransforms(originalGraph,local);
            if (!world) incompatible(older,"unresolved-slot-placement",slot);
        }
        for (const auto item:children) {
            if (item==*incumbent) continue;
            if (authoredIds.contains(item)) incompatible(older,"conflicting-authored-slot-item",item);
            const auto scope=detail_scene::contentAncestor(registry,originalGraph,item);
            const auto parent=scope?mappedId(replacements,*scope):0;
            if (removed.contains(parent)) incompatible(older,"unresolved-slot-placement",item);
            auto& saved=*objects.at(item);
            const auto wasActive=saved.transform.active;
            saved.transform=parent?relativeTransform(world->at(item),world->at(parent)):world->at(item);
            saved.transform.active=wasActive;
            parents[item]=parent;
            auto& link=objects.at(slot)->custom.slot->itemSizeLink;
            if (link && link->itemId==item) link.reset();
        }
    }
}
} // namespace asset_instance_merge

bool LibraryManager::Impl::normalizeAssetInstances(ProbeState& state,Json* diagnostics,
    const std::set<std::string>& preferredOwners,const std::set<ObjectId>& preservedMembers) {
    using namespace asset_instance_merge;
    auto info=metadata(state);
    std::map<std::string,std::vector<std::string>> byAsset;
    for (const auto& instance:info.at("instances"))
        byAsset[instance.at("assetId").get<std::string>()].push_back(instance.at("id").get<std::string>());
    std::erase_if(byAsset,[](const auto& entry){return entry.second.size()<2;});
    if (byAsset.empty()) return false;
    if (info.contains(asset_script::workspaceKey))
        incompatible(info.at("instances").front(),"asset-authoring-workspace");

    auto candidate=state;
    auto reports=Json::array();
    const auto findInstance=[&](const std::string& id)->Json& {
        auto& instances=info.at("instances");
        const auto found=std::ranges::find_if(instances,[&](const Json& instance){return instance.at("id")==id;});
        if (found==instances.end()) throw E_INVALIDARG;
        return *found;
    };
    for (auto& [assetId,ids]:byAsset) {
        profileCancellationPoint();
        const auto rank=[&](const Json& instance) {
            const auto revision=revisionField(instance,"revision");
            // The mutable development head can have several different
            // snapshots at the same revision number. The installed head has
            // precedence over archived hashes. Equal exact pins keep order.
            return assetInstanceOrder(revision,installedDevelopmentHead(catalog,instance,revision));
        };
        std::stable_sort(ids.begin(),ids.end(),[&](const std::string& left,const std::string& right) {
            if (preferredOwners.contains(left)!=preferredOwners.contains(right)) return preferredOwners.contains(left);
            return rank(findInstance(left))>rank(findInstance(right));
        });
        const auto primary=findInstance(ids.front());
        const auto preserveDetail=preferredOwners.contains(ids.front());
        auto [package,manifest]=readExactInstancePackage(primary);
        applyLayout(package,manifest,primary.value("layoutId",std::string("default")),root);
        const auto packageObjects=objectIndex(package);
        IdMap packageParents;
        for (const auto& link:package.links) packageParents.emplace(link.child,link.parent);
        const auto latestRevision=revisionField(primary,"revision");
        const auto controls=expandedAssetUserControls(package,manifest);
        for (std::size_t index=1;index<ids.size();++index) {
            profileCancellationPoint();
            auto older=findInstance(ids[index]);
            auto winner=findInstance(ids.front());
            auto& instances=info.at("instances");
            const InstanceObjects olderObjects(older),winnerObjects(winner);
            const auto olderRevision=revisionField(older,"revision");
            const auto objects=objectIndex(candidate);
            auto edits=edit_mode::readSceneEditsFromJson(info);
            auto registry=detail_scene::readRegistry(info);
            const auto newDefinitions=manifest.find(assetPublicDefinitionsKey);
            std::optional<std::pair<ProbeState,Json>> previousPackage;
            const auto oldPackage=[&]() -> const auto& {
                if (!previousPackage) previousPackage=readExactInstancePackage(older);
                return *previousPackage;
            };
            const auto hasControl=[&](const std::string& id) {
                return std::ranges::any_of(controls,[&](const Json& control){return control.at("id")==id;});
            };
            std::optional<UserControlReferenceRemap> controlRemap;
            const auto remapControl=[&](const std::string& id) {
                if (hasControl(id)) return id;
                if (!controlRemap) {
                    const auto& [old,oldManifest]=oldPackage();
                    controlRemap.emplace(old,oldManifest,package,manifest);
                }
                auto next=controlRemap->id(id);
                if (!hasControl(next)) incompatible(older,"unresolved-control");
                return next;
            };
            const auto mapAuthored=[&](ObjectId stable) -> ObjectId {
                if (packageObjects.contains(stable)) return stable;
                const auto resolve=[&](const Json& entries) {
                    ObjectId match{};
                    for (const auto& record:entries) {
                        if (!record.contains("sourceObjectId") || stateUnsigned(record.at("sourceObjectId"))!=stable ||
                            revisionField(record,"sourceRevision")!=olderRevision) continue;
                        const edit_mode::PrefabSource source{assetId,olderRevision,record.at("prefabId").get<std::string>()};
                        const auto* replacement=updatePrefabRecord(manifest,source,latestRevision);
                        if (!replacement || !replacement->contains("sourceObjectId")) continue;
                        const auto next=stateUnsigned(replacement->at("sourceObjectId"));
                        if (!packageObjects.contains(next) || (match && match!=next))
                            incompatible(older,"ambiguous-stable-object",stable);
                        match=next;
                    }
                    return match;
                };
                // Retained definitions contain the verified old identity.
                if (newDefinitions!=manifest.end()) if (const auto next=resolve(*newDefinitions)) return next;
                const auto& oldManifest=oldPackage().second;
                const auto oldDefs=oldManifest.find(assetPublicDefinitionsKey);
                return oldDefs==oldManifest.end()?0:resolve(*oldDefs);
            };
            IdMap stableIds,runtimeReplacements,winnerIds=winnerObjects.ids,olderStableByRuntime;
            std::set<ObjectId> retired,removedDefaults,definitivelyRemoved;
            std::set<ObjectId> keptAttachments=winnerObjects.attachments;
            keptAttachments.insert(olderObjects.attachments.begin(),olderObjects.attachments.end());
            std::map<ObjectId,std::pair<ObjectId,ObjectId>> matched;
            Json newBaselineObjects=Json::array(),newBaselineLinks=Json::array();
            std::set<ObjectId> adoptedStableIds;
            for (const auto& [stable,runtime]:olderObjects.ids) {
                if (!olderStableByRuntime.emplace(runtime,stable).second) throw E_INVALIDARG;
                if (!objects.contains(runtime) && !olderObjects.tombstones.contains(stable)) continue;
                const auto canonical=mapAuthored(stable);
                if (canonical) stableIds.emplace(stable,canonical);
                if (!objects.contains(runtime)) continue;
                if (!canonical) {
                    if (olderObjects.defaults.contains(stable) && !(preserveDetail && preservedMembers.contains(runtime)))
                        removedDefaults.insert(runtime);
                    keptAttachments.insert(runtime);
                    continue;
                }
                if (winnerObjects.tombstones.contains(canonical)) {
                    if (preserveDetail && preservedMembers.contains(runtime)) keptAttachments.insert(runtime);
                    else definitivelyRemoved.insert(runtime);
                    continue;
                }
                const auto saved=winnerIds.find(canonical);
                if (preserveDetail && preservedMembers.contains(runtime) && saved!=winnerIds.end() && saved->second!=runtime) {
                    // The same definition can have independent placements in
                    // two details. Preserve this one without taking over its
                    // stable definition from the incoming preset.
                    keptAttachments.insert(runtime);
                    continue;
                }
                auto [target,inserted]=winnerIds.try_emplace(canonical,runtime);
                if (!inserted && target->second!=runtime && !objects.contains(target->second))
                    incompatible(older,"missing-primary-object",runtime);
                if (!matched.emplace(runtime,std::pair{stable,canonical}).second ||
                    (target->second!=runtime && !runtimeReplacements.emplace(runtime,target->second).second))
                    incompatible(older,"ambiguous-runtime-object",runtime);
                if (inserted) {
                    winner.at("elements")[std::to_string(canonical)]=runtime;
                    adoptedStableIds.insert(canonical);
                    if (!winnerObjects.defaults.contains(canonical))
                        newBaselineObjects.push_back(objectJson(*packageObjects.at(canonical)));
                } else {
                    retired.insert(runtime);
                }
            }
            std::set<ObjectId> mappedStable;
            for (const auto& [_,target]:stableIds)
                if (!mappedStable.insert(target).second) incompatible(older,"ambiguous-stable-object",target);
            for (const auto& link:package.links)
                if ((adoptedStableIds.contains(link.child) || adoptedStableIds.contains(link.parent)) &&
                    winnerIds.contains(link.child) && winnerIds.contains(link.parent) &&
                    !winnerObjects.parents.contains(link.child))
                    newBaselineLinks.push_back({{"parent",link.parent},{"child",link.child}});
            for (const auto stable:adoptedStableIds) {
                if (preserveDetail && preservedMembers.contains(winnerIds.at(stable))) continue;
                if (winnerObjects.defaults.contains(stable)) continue;
                const auto& object=*packageObjects.at(stable);
                const auto unmapped=[&](ObjectId target) {
                    return target && target<UINT64_MAX-1 &&
                        (!winnerIds.contains(target) || !objects.contains(winnerIds.at(target)));
                };
                if (edit_mode::scene_detail::removalReferenceMatching(object,unmapped) ||
                    (object.custom.slot && object.custom.slot->itemSizeLink && unmapped(object.custom.slot->itemSizeLink->itemId)))
                    incompatible(older,"unresolved-authored-reference",stable);
            }

            IdMap beforeParents,afterParents;
            for (const auto& link:candidate.links) beforeParents.emplace(link.child,link.parent);
            for (const auto& [child,parent]:beforeParents)
                if (!retired.contains(child)) afterParents.emplace(child,mappedId(runtimeReplacements,parent));
            auto olderRefs=olderObjects.ids;
            for (auto& [_,runtime]:olderRefs) runtime=mappedId(runtimeReplacements,runtime);
            IdMap liveReferences;
            for (const auto& [id,_]:objects) liveReferences.emplace(id,mappedId(runtimeReplacements,id));
            auto finalObjects=candidate.objects;
            std::map<ObjectId,SavedObject*> writable;
            for (auto& object:finalObjects) {
                writable.emplace(object.id,&object);
                edit_mode::scene_detail::remapClonedObjectReferences(object,liveReferences);
            }
            std::set<ObjectId> donorImages;
            for (const auto& [runtime,match]:matched) {
                const auto [stable,canonical]=match;
                const auto to=winnerIds.at(canonical);
                if (preserveDetail && preservedMembers.contains(runtime)) continue;
                auto old=objectState(*objects.at(runtime),liveReferences,to);
                auto oldBase=objectBaseline(olderObjects,stable,olderRefs,to);
                auto latestBase=objectBaseline(winnerObjects,canonical,winnerIds,to);
                if (latestBase.is_null()) latestBase=objectState(*packageObjects.at(canonical),winnerIds,to);
                if (oldBase.is_null()) incompatible(older,"missing-object-baseline",runtime);
                const auto current=to==runtime?latestBase:objectState(*objects.at(to),liveReferences,to);
                // Insertion allocates unique detail names after saving the
                // authored baseline. Reproduce that allocation only when the
                // earlier keeper still uses the same declared name.
                if (to!=runtime && oldBase.at("name")==latestBase.at("name") &&
                    current.at("name")==latestBase.at("name") && isAllocatedDuplicateName(registry,objects,runtime,to))
                    oldBase["name"]=old.at("name");
                auto next=current;
                const auto& existingComponents=current.at("components").at("basic");
                mergeFields(next,&latestBase,&old,&oldBase);
                if (!same(field(&next.at("components").at("basic"),"image"),field(&existingComponents,"image")))
                    donorImages.insert(runtime);
                next.at("transform")["loadOrder"]=objects.at(to)->transform.loadOrder;
                *writable.at(to)=mergedObject(next,current,latestBase,old,oldBase);
                const auto oldParent=mappedId(runtimeReplacements,parentOf(beforeParents,runtime));
                auto latestParent=baselineParent(winnerObjects,canonical,winnerIds);
                if (!winnerObjects.defaults.contains(canonical))
                    latestParent=parentOf(winnerIds,parentOf(packageParents,canonical));
                const auto currentParent=to==runtime?latestParent:parentOf(afterParents,to);
                if (oldParent!=baselineParent(olderObjects,stable,olderRefs) && currentParent==latestParent)
                    afterParents[to]=oldParent;
                else if (to==runtime) {
                    if (parentOf(packageParents,canonical) && !latestParent)
                        incompatible(older,"unresolved-authored-parent",runtime);
                    afterParents[to]=latestParent;
                }
            }
            std::set<ObjectId> userGrouped;
            for (const auto& [_,group]:edits.groups) for (const auto& member:group.members)
                if (const auto* id=std::get_if<ObjectId>(&member)) userGrouped.insert(*id);
            // A saved deletion can have no runtime element. Resolve its
            // stable identity before comparing the latest object's edits.
            for (const auto stable:olderObjects.tombstones) {
                const auto found=stableIds.find(stable);
                const auto canonical=found==stableIds.end()?mapAuthored(stable):found->second;
                if (!canonical) continue;
                if (found==stableIds.end() && !mappedStable.insert(canonical).second)
                    incompatible(older,"ambiguous-stable-object",canonical);
                const auto target=winnerObjects.ids.find(canonical);
                if (target==winnerObjects.ids.end()) continue;
                const auto runtime=target->second;
                if (!objects.contains(runtime) || registry.isContent(runtime) || userGrouped.contains(runtime) ||
                    gallery_scene::selection(info,runtime)) continue;
                const auto latest=objectBaseline(winnerObjects,canonical,winnerIds,runtime);
                if (latest.is_null() || latest!=objectState(*objects.at(runtime),liveReferences,runtime) ||
                    parentOf(afterParents,runtime)!=baselineParent(winnerObjects,canonical,winnerIds)) continue;
                definitivelyRemoved.insert(runtime);
                if (!winnerObjects.tombstones.contains(canonical)) winner["tombstones"].push_back(canonical);
            }

            std::erase_if(removedDefaults,[&](ObjectId runtime) {
                const auto stable=olderStableByRuntime.at(runtime);
                return registry.isContent(runtime) || userGrouped.contains(runtime) ||
                    objectBaseline(olderObjects,stable,olderRefs,runtime)!=objectState(*objects.at(runtime),liveReferences,runtime) ||
                    parentOf(afterParents,runtime)!=baselineParent(olderObjects,stable,olderRefs) ||
                    gallery_scene::selection(info,runtime)!=nullptr;
            });
            // An upstream-removed stock object is reusable as a private
            // attachment when a surviving user object still needs it.
            bool changed=false;
            do {
                changed=false;
                for (const auto& object:finalObjects) {
                    if (retired.contains(object.id) || definitivelyRemoved.contains(object.id) ||
                        removedDefaults.contains(object.id)) continue;
                    if (removedDefaults.erase(parentOf(afterParents,object.id))) changed=true;
                    const auto claim=[&](ObjectId id) {
                        if (removedDefaults.erase(id)) changed=true;
                        return false;
                    };
                    (void)edit_mode::scene_detail::removalReferenceMatching(object,claim);
                    if (object.custom.slot && object.custom.slot->itemSizeLink)
                        (void)claim(object.custom.slot->itemSizeLink->itemId);
                }
            } while (changed);
            retired.insert(removedDefaults.begin(),removedDefaults.end());
            retired.insert(definitivelyRemoved.begin(),definitivelyRemoved.end());

            retainSlotItems(candidate,older,registry,beforeParents,afterParents,runtimeReplacements,winnerIds,retired,writable);
            for (const auto& object:finalObjects) if (!retired.contains(object.id)) {
                if (retired.contains(parentOf(afterParents,object.id)) ||
                    edit_mode::scene_detail::referencesRemoval(object,retired) ||
                    (object.custom.slot && object.custom.slot->itemSizeLink &&
                        retired.contains(object.custom.slot->itemSizeLink->itemId)))
                    incompatible(older,"required-reference-unavailable",object.id);
            }
            detail_scene::NameMapping launchNames;
            std::set<ObjectId> details;
            std::vector<ObjectId> retainedDetails;
            for (const auto prior:registry.contents) {
                const auto id=mappedId(runtimeReplacements,prior);
                if (retired.contains(id)) continue;
                if (id!=prior && !registry.isContent(id)) incompatible(older,"incompatible-subscene-target",prior);
                launchNames.emplace(objects.at(prior)->name,writable.at(id)->name);
                if (details.insert(id).second) retainedDetails.push_back(id);
            }
            registry.contents=std::move(retainedDetails);
            mergeResourceSources(info,objects,writable,runtimeReplacements,retired);
            std::erase_if(finalObjects,[&](const SavedObject& object){return retired.contains(object.id);});
            for (auto& object:finalObjects) detail_scene::rewriteIncomingLaunch(object,launchNames);
            for (auto& instance:instances) detail_scene::rewriteIncomingLaunchOverrides(instance,launchNames);
            detail_scene::rewriteIncomingLaunchOverrides(winner,launchNames);
            detail_scene::rewriteIncomingLaunchOverrides(older,launchNames);

            for (const auto* group:{"controlOverrides","userOverrides"}) {
                const auto saved=older.find(group);
                if (saved==older.end() || saved->empty()) continue;
                auto& values=winner[group];
                if (values.is_null()) values=Json::object();
                for (const auto& [key,value]:saved->items()) {
                    const auto destination=remapControl(key);
                    if (!values.contains(destination)) values[destination]=value;
                }
            }
            mergeCommonOptions(winner,older,stableIds);
            mergePresetBinding(info,winner,older,remapControl);
            std::set<ObjectId> owned;
            for (const auto& [_,id]:winnerIds) if (!retired.contains(id)) owned.insert(id);
            for (auto& [id,origin]:edits.objects) {
                if (retired.contains(id)) continue;
                if (origin.instanceId==ids[index]) {
                    origin.instanceId=ids.front();
                    if (!publicDefinitionRecord(manifest,origin.source)) {
                        auto* replacement=updatePrefabRecord(manifest,origin.source,latestRevision);
                        const auto from=olderStableByRuntime.find(id);
                        if (!replacement && newDefinitions!=manifest.end() && from!=olderStableByRuntime.end() &&
                            stableIds.contains(from->second)) {
                            const auto stable=stableIds.at(from->second);
                            for (const auto& record:*newDefinitions) {
                                if (revisionField(record,"sourceRevision")!=latestRevision ||
                                    !record.contains("sourceObjectId") || stateUnsigned(record.at("sourceObjectId"))!=stable) continue;
                                if (replacement) incompatible(older,"ambiguous-public-origin",id);
                                replacement=&record;
                            }
                        }
                        if (!replacement) incompatible(older,"unverified-public-origin",id);
                        origin.source={assetId,latestRevision,replacement->at("prefabId").get<std::string>()};
                    }
                }
                if (origin.instanceId==ids.front()) owned.insert(id);
            }
            std::erase_if(edits.objects,[&](const auto& item){return retired.contains(item.first);});
            std::erase_if(keptAttachments,[&](ObjectId id){return retired.contains(id) || owned.contains(id);});
            owned.insert(keptAttachments.begin(),keptAttachments.end());
            if (keptAttachments.empty()) winner.erase("attachmentIds");
            else winner["attachmentIds"]=keptAttachments;

            auto& baseline=winner.at("baseline");
            for (auto& row:newBaselineObjects) baseline.at("objects").push_back(std::move(row));
            for (auto& row:newBaselineLinks) baseline.at("links").push_back(std::move(row));
            winner["nextStableId"]=std::max(winner.value("nextStableId",ObjectId{1}),older.value("nextStableId",ObjectId{1}));
            for (const auto runtime:donorImages) {
                const auto to=mappedId(runtimeReplacements,runtime);
                const auto found=std::ranges::find(finalObjects,to,&SavedObject::id);
                if (found!=finalObjects.end())
                    gallery_scene::assignObjectLayer(info,*found,gallery_scene::copyObjectLayer(info,*objects.at(runtime)));
            }
            candidate.objects=std::move(finalObjects);
            candidate.links.clear();
            for (const auto& [child,parent]:afterParents)
                if (parent && !retired.contains(child)) candidate.links.push_back({parent,child});
            if (retired.contains(candidate.selectedId)) candidate.selectedId=mappedId(runtimeReplacements,candidate.selectedId);
            if (retired.contains(candidate.selectedId))
                candidate.selectedId=candidate.objects.empty()?UINT64_MAX:candidate.objects.front().id;
            if (candidate.selectedHighlight && retired.contains(*candidate.selectedHighlight)) {
                const auto retained=mappedId(runtimeReplacements,*candidate.selectedHighlight);
                candidate.selectedHighlight=retired.contains(retained)?std::nullopt:std::optional(retained);
            }
            remapGroupOwnership(candidate,edits,runtimeReplacements,retired);
            edit_mode::writeSceneEditsToJson(info,edits);
            mergeResourceScopes(candidate,winner,older,owned);
            retainEventBindings(candidate.audio.events,runtimeReplacements,retired);
            retainEventBindings(candidate.eventBindings,runtimeReplacements,retired);
            findInstance(ids.front())=std::move(winner);
            std::erase_if(instances.get_ref<Json::array_t&>(),[&](const Json& instance){return instance.at("id")==ids[index];});
            setMetadata(candidate,info);
            detail_scene::model_detail::writeRegistry(candidate,registry);
            info=metadata(candidate);
            reports.push_back({{"kind","asset-instance-merged"},{"assetId",assetId},
                {"instanceId",ids.front()},{"retiredInstanceId",ids[index]},
                {"devRevision",manifest.at("devRevision")},{"hash",manifest.at("hash")}});
        }
    }
    finalizeManagedOrders(state,candidate);
    reconcileSceneOwnership(candidate);
    pruneAssetParticleScopes(candidate);
    pruneAssetAudioScopes(candidate);
    edit_mode::validateGroupStructure(candidate,edit_mode::readSceneGroups(candidate.libraryMetadata));
    const auto validation=validateSceneContent(candidate,true);
    if (FAILED(validation))
        throw LibraryFailure{validation,L"이관 결과의 장면 구성이 유효하지 않아 기존 장면을 보존했습니다.",
            "failed",std::move(reports),"ASSET_INSTANCE_MERGE_INVALID"};
    if (diagnostics) for (auto& detail:reports) diagnostics->push_back(std::move(detail));
    state=std::move(candidate);
    return true;
}
