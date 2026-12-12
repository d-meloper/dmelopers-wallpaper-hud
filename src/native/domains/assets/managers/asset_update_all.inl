#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#include "../sponge_builtin_prefab_transition.inl"
#endif

struct AssetUpdateBatch {
    struct InstanceSettings {
        std::string id;
        ProbeState baseline;
        std::set<ObjectId> personalImages;
    };

    const ProbeState& package;
    const Json& manifest;
    const Path& packagePath;
    Json& plan;
    bool preserveRootPlacements{};
    std::set<ObjectId> draftStableIds;
    std::map<ObjectId,ObjectId> stableIds;
    std::map<ObjectId,std::vector<Json::json_pointer>> storedFields;
    std::vector<InstanceSettings> settings;
};

namespace {
constexpr char assetUpdatePlanKind[]="asset-update-all-plan";

[[noreturn]] void denyUnplannedPublicAssetChange() {
    throw LibraryFailure{E_ACCESSDENIED,L"공개 에셋의 개정을 바꾸려면 업데이트 계획을 확인하세요.",
        "invalid",Json::array(),"PUBLIC_ASSET_UPDATE_REQUIRED"};
}

#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
const Json* verifiedPublishedAssetRevision(const Json& card,const Json& pin) {
    if (card.at("id")!=pin.at("assetId")) return nullptr;
    const auto& revisions=card.at("revisions");
    const auto found=std::ranges::find_if(revisions,[&](const Json& row) {
        return row.contains("publication") && row.at("devRevision")==pin.at("devRevision") &&
            row.at("hash")==pin.at("hash") && content::toJson(contentContract(row))==content::toJson(contentContract(pin));
    });
    return found==revisions.end()?nullptr:&*found;
}

bool hasVerifiedPublishedAssetPlacement(const Json& card,const ProbeState& scene) {
    const auto placements=metadata(scene);
    return std::ranges::any_of(placements.at("instances"),[&](const Json& instance) {
        return verifiedPublishedAssetRevision(card,instance)!=nullptr;
    });
}
#endif

Json updateObjectTarget(std::string_view instance,const SavedObject& object) {
    return {{"instanceId",instance},{"objectId",stateWireUnsigned(object.id)},{"name",narrow(object.name)}};
}

void updateDefaulted(Json& plan,const Json& target,std::string_view field,std::string_view reason) {
    auto entry=target;
    entry["field"]=field;
    entry["reason"]=reason;
    plan.at("defaulted").push_back(std::move(entry));
}

// Applying a stored override or deactivating a component is still a normal
// edit. A modified value from an upstream-removed component cannot resurrect it.
void mergeUpdateValues(Json& next,const Json& before,const Json& local,const Json& target,Json& plan,
    const std::string& field) {
    if (!before.is_object() || !local.is_object() || !next.is_object()) {
        if (before==local) {
            if (next!=before) updateDefaulted(plan,target,field,"new-default");
        } else next=local;
        return;
    }
    const auto childField=[&](const std::string& key) { return field.empty()?key:field+"."+key; };
    for (const auto& [key,value]:before.items()) {
        const auto saved=local.find(key);
        const auto replacement=next.find(key);
        if (replacement==next.end()) {
            if (saved!=local.end()) updateDefaulted(plan,target,childField(key),*saved!=value?"incompatible-value":"new-default");
        } else if (saved==local.end()) next.erase(replacement);
        else mergeUpdateValues(*replacement,value,*saved,target,plan,childField(key));
    }
    for (const auto& [key,value]:local.items()) if (!before.contains(key))
        next[key]=value;
}

#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
Json projectAssetUpdateScripts(Json scripts,const Json& instance) {
    std::map<ObjectId,ObjectId> mapping;
    const auto tombstones=asset_script::ids(instance.value("tombstones",Json::array()));
    for (const auto& [stable,runtime]:instance.at("elements").items()) {
        const auto id=stateUnsigned(stable);
        if (!tombstones.contains(id)) mapping.emplace(id,stateUnsigned(runtime));
    }
    for (auto& script:scripts) {
        auto& ids=script.at("objectIds").get_ref<Json::array_t&>();
        std::erase_if(ids,[&](const Json& id){return !mapping.contains(stateUnsigned(id));});
        if (const auto contents=script.find(asset_script::detailScenesKey);contents!=script.end()) {
            auto& list=contents->get_ref<Json::array_t&>();
            std::erase_if(list,[&](const Json& id){return !mapping.contains(stateUnsigned(id));});
            if (list.empty()) script.erase(contents);
        }
        auto& controls=script.at("userControls").get_ref<Json::array_t&>();
        std::erase_if(controls,[&](const Json& control) {
            return !mapping.contains(stateUnsigned(control.at("target").at("objectId")));
        });
        if (const auto options=script.find("commonOptions");options!=script.end()) {
            auto& list=options->get_ref<Json::array_t&>();
            const auto missing=[&](const Json& target){return !mapping.contains(asset_common::targetKey(target).first);};
            for (auto& option:list) {
                auto& targets=option.at("targets").get_ref<Json::array_t&>();
                std::erase_if(targets,missing);
                if (const auto excluded=option.find("excludedTargets");excluded!=option.end())
                    std::erase_if(excluded->get_ref<Json::array_t&>(),missing);
            }
            std::erase_if(list,[](const Json& option){return option.at("targets").empty();});
        }
    }
    return asset_script::remapDescriptors(std::move(scripts),mapping);
}

std::map<ObjectId,std::string> assetUpdateScriptOwners(const Json& scripts) {
    std::map<ObjectId,std::string> owners;
    for (const auto& script:scripts) for (const auto& id:script.at("objectIds"))
        owners.emplace(stateUnsigned(id),script.at("id").get_ref<const std::string&>());
    return owners;
}

Json mergeAssetUpdateDeclarationList(const Json& before,const Json& local,const Json& incoming,
    const Json& target,Json& plan,const std::string& path) {
    if (local==before) {
        if (incoming!=before) updateDefaulted(plan,target,path,"new-default");
        return incoming;
    }
    const auto index=[](const Json& values) {
        std::map<std::string,const Json*> byId;
        for (const auto& value:values) byId.emplace(value.at("id").get_ref<const std::string&>(),&value);
        return byId;
    };
    const auto previous=index(before),next=index(incoming);
    auto merged=Json::array();
    std::set<std::string> localIds;
    for (const auto& value:local) {
        const auto& id=value.at("id").get_ref<const std::string&>();
        localIds.insert(id);
        const auto old=previous.find(id),replacement=next.find(id);
        if (old==previous.end() || (replacement==next.end() && *old->second!=value)) merged.push_back(value);
        else if (replacement!=next.end()) {
            auto selected=*replacement->second;
            mergeUpdateValues(selected,*old->second,value,target,plan,path+"."+id);
            merged.push_back(std::move(selected));
        }
    }
    for (const auto& value:incoming) {
        const auto& id=value.at("id").get_ref<const std::string&>();
        if (!previous.contains(id) && !localIds.contains(id)) {
            merged.push_back(value);
            updateDefaulted(plan,target,path+"."+id,"new-default");
        }
    }
    return merged;
}

void mergeAssetUpdateAuthoring(ProbeState& candidate,Json workspace,const Json& oldManifest,
    const Json& manifest,const Json& oldInstance,const Json& instance,Json& plan) {
    const auto beforeScripts=projectAssetUpdateScripts(oldManifest.at("assetScripts"),oldInstance);
    const auto nextScripts=projectAssetUpdateScripts(manifest.at("assetScripts"),instance);
    auto& drafts=workspace.at("scripts");
    const auto beforeOwners=assetUpdateScriptOwners(beforeScripts),nextOwners=assetUpdateScriptOwners(nextScripts);
    const auto localOwners=assetUpdateScriptOwners(drafts);
    const auto registry=detail_scene::readRegistry(candidate);
    std::map<ObjectId,std::string> owners;
    for (const auto& object:candidate.objects) {
        if (object.id==registry.root || object.id==registry.backdrop) continue;
        const auto local=localOwners.find(object.id),before=beforeOwners.find(object.id),next=nextOwners.find(object.id);
        if (local!=localOwners.end() && (before==beforeOwners.end() || local->second!=before->second || next==nextOwners.end()))
            owners.emplace(object.id,local->second);
        else if (next!=nextOwners.end()) owners.emplace(object.id,next->second);
        else throw E_INVALIDARG;
    }
    const auto target=Json{{"instanceId",instance.at("id")}};
    const auto mergeField=[&](Json& draft,const Json& oldSource,const Json& nextSource,const char* field,
        const char* sourceField,std::string path) {
        const auto before=oldSource.value(sourceField,Json());
        auto next=nextSource.value(sourceField,Json());
        if (before==next) return;
        mergeUpdateValues(next,before,draft.value(field,Json()),target,plan,path);
        if (next.is_null()) draft.erase(field);
        else draft[field]=std::move(next);
    };
    const auto findScript=[](const Json& scripts,const std::string& id) {
        return std::ranges::find_if(scripts,[&](const Json& script){return script.at("id")==id;});
    };
    const auto userControls=[](const Json& scripts) {
        auto controls=Json::array();
        for (const auto& script:scripts) for (const auto& control:script.at("userControls")) controls.push_back(control);
        return controls;
    };
    const auto controls=mergeAssetUpdateDeclarationList(userControls(beforeScripts),userControls(drafts),userControls(nextScripts),
        target,plan,"assetScripts.userControls");
    std::set<std::string> requiredScripts;
    for (const auto& [_,owner]:owners) requiredScripts.insert(owner);
    std::erase_if(drafts.get_ref<Json::array_t&>(),[&](const Json& draft) {
        const auto& id=draft.at("id").get_ref<const std::string&>();
        const auto before=findScript(beforeScripts,id);
        return before!=beforeScripts.end() && draft==*before && !requiredScripts.contains(id) &&
            findScript(nextScripts,id)==nextScripts.end();
    });
    unsigned lastOrder{};
    std::map<std::string,std::size_t> draftIndices;
    for (auto& draft:drafts) {
        const auto scriptId=draft.at("id").get<std::string>();
        draftIndices.emplace(scriptId,draftIndices.size());
        lastOrder=std::max(lastOrder,draft.at("order").get<unsigned>());
        const auto before=findScript(beforeScripts,scriptId);
        const auto after=findScript(nextScripts,scriptId);
        if (before==beforeScripts.end() && after!=nextScripts.end()) throw E_INVALIDARG;
        if (before==beforeScripts.end() || after==nextScripts.end()) continue;
        mergeField(draft,*before,*after,"editMode","editMode","assetScripts."+scriptId+".editMode");
        for (const auto* field:{"componentControls","commonOptions"}) {
            const auto incoming=after->value(field,Json::array());
            const auto prior=before->value(field,Json::array());
            if (prior==incoming) continue;
            auto merged=mergeAssetUpdateDeclarationList(prior,draft.value(field,Json::array()),incoming,
                target,plan,"assetScripts."+scriptId+"."+field);
            if (merged.empty() && !after->contains(field)) draft.erase(field);
            else draft[field]=std::move(merged);
        }
    }
    for (auto script:nextScripts) {
        const auto id=script.at("id").get<std::string>();
        if (draftIndices.contains(id) || findScript(beforeScripts,id)!=beforeScripts.end()) continue;
        if (lastOrder==(std::numeric_limits<unsigned>::max)()) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        script["order"]=++lastOrder;
        script["objectIds"]=Json::array();
        script["userControls"]=Json::array();
        draftIndices.emplace(id,drafts.size());
        drafts.push_back(std::move(script));
    }
    std::set<ObjectId> assigned;
    for (auto& draft:drafts) {
        const auto& id=draft.at("id").get_ref<const std::string&>();
        draft["userControls"]=Json::array();
        auto& ids=draft.at("objectIds").get_ref<Json::array_t&>();
        std::erase_if(ids,[&](const Json& value) {
            const auto object=stateUnsigned(value);
            const auto owner=owners.find(object);
            return owner==owners.end() || owner->second!=id || !assigned.insert(object).second;
        });
    }
    for (const auto& script:nextScripts) for (const auto& value:script.at("objectIds")) {
        const auto object=stateUnsigned(value);
        if (!assigned.insert(object).second) continue;
        const auto owner=owners.find(object);
        if (owner==owners.end()) continue;
        const auto draft=draftIndices.find(owner->second);
        if (draft==draftIndices.end()) throw E_INVALIDARG;
        drafts.at(draft->second).at("objectIds").push_back(object);
    }
    for (const auto& control:controls) {
        const auto owner=owners.find(stateUnsigned(control.at("target").at("objectId")));
        if (owner==owners.end()) throw E_INVALIDARG;
        drafts.at(draftIndices.at(owner->second)).at("userControls").push_back(control);
    }
    mergeField(workspace,oldManifest,manifest,editor_layouts::workspaceKey,editor_layouts::dataKey,
        editor_layouts::workspaceKey);
    asset_script::projectDetailSceneDeclarations(drafts,registry);
    asset_script::validateWorkspace(candidate,workspace);
    asset_script::writeWorkspace(candidate,workspace);
}
#endif

SavedObject mergeAssetUpdateObject(const Json& baseline,const SavedObject& current,const SavedObject& replacement,
    const Json& target,Json& plan,const std::vector<Json::json_pointer>* storedFields=nullptr) {
    auto local=objectJson(current);
    if (storedFields) for (const auto& path:*storedFields) {
        if (!local.contains(path)) continue;
        if (baseline.contains(path)) local.at(path)=baseline.at(path);
        else {
            const auto parent=path.parent_pointer();
            if (local.at(parent).is_object()) local.at(parent).erase(path.back());
        }
    }
    auto merged=objectJson(replacement);
    const auto incomingDisabled=merged.at("components").value("disabled",Json::array());
    const auto priorDisabled=baseline.at("components").value("disabled",Json::array());
    const auto localDisabled=local.at("components").value("disabled",Json::array());
    merged.at("components").erase("disabled");
    mergeUpdateValues(merged.at("name"),baseline.at("name"),local.at("name"),target,plan,"name");
    const auto latestPose=merged.at("transform");
    mergeUpdateValues(merged.at("transform"),baseline.at("transform"),local.at("transform"),target,plan,"transform");
    auto validate=[](const Json& object) {
        auto result=jsonObject(object);
        if (!validTransform(result.transform) || (result.basic.image && result.basic.image->nineSlice.enabled &&
            result.basic.image->pixelGrid!=0) || (result.basic.animation && result.custom.indicatorBar &&
            result.custom.indicatorBar->kind==IndicatorBarKind::Air && result.basic.animation->value.animated()))
            throw E_INVALIDARG;
        return result;
    };
    auto resetPose=[&]() {
        merged.at("transform")=latestPose;
        updateDefaulted(plan,target,"transform","incompatible-value");
        return validate(merged);
    };
    SavedObject result;
    try {result=validate(merged);}
    catch (const Json::exception&) {result=resetPose();}
    catch (HRESULT) {result=resetPose();}
    // Validate each changed component against the remaining latest fields. This
    // keeps a rejected override from undoing a valid edit in another component.
    for (const auto* group:{"basic","custom"}) {
        auto& targetGroup=merged.at("components").at(group);
        const auto& priorGroup=baseline.at("components").at(group);
        const auto& localGroup=local.at("components").at(group);
        const auto field=std::string("components.")+group;
        auto mergedGroup=targetGroup;
        mergeUpdateValues(mergedGroup,priorGroup,localGroup,target,plan,field);
        std::set<std::string> components;
        for (const auto& [name,_]:targetGroup.items()) components.insert(name);
        for (const auto& [name,_]:mergedGroup.items()) components.insert(name);
        for (const auto& name:components) {
            if (targetGroup.value(name,Json())==mergedGroup.value(name,Json())) continue;
            const auto upcoming=targetGroup.value(name,Json());
            if (mergedGroup.contains(name)) targetGroup[name]=mergedGroup.at(name);
            else targetGroup.erase(name);
            try {
                result=validate(merged);
            } catch (const Json::exception&) {
                if (upcoming.is_null()) targetGroup.erase(name);
                else targetGroup[name]=upcoming;
                updateDefaulted(plan,target,field+"."+name,"incompatible-value");
            } catch (HRESULT) {
                if (upcoming.is_null()) targetGroup.erase(name);
                else targetGroup[name]=upcoming;
                updateDefaulted(plan,target,field+"."+name,"incompatible-value");
            }
        }
    }
    for (const auto& descriptor:componentDescriptors) {
        if (!hasComponent(result,descriptor.type)) continue;
        const auto has=[&](const Json& disabled) {
            return std::ranges::any_of(disabled,[&](const Json& key){return key==descriptor.commandKey;});
        };
        const bool disabled=has(priorDisabled)==has(localDisabled)?has(incomingDisabled):has(localDisabled);
        if (disabled) result.disabledComponents.insert(descriptor.type);
    }
    return result;
}

std::map<ObjectId,std::vector<Json::json_pointer>> assetUpdateStoredFields(const ProbeState& oldPackage,
    const Json& oldManifest,const Json& previous) {
    std::map<ObjectId,std::vector<Json::json_pointer>> result;
    const auto controls=expandedAssetUserControls(oldPackage,oldManifest);
    const auto user=previous.value("userOverrides",Json::object());
    const auto pack=previous.value("controlOverrides",Json::object());
    for (const auto& control:controls) {
        const auto id=control.at("id").get<std::string>();
        if (!user.contains(id) && (!pack.contains(id) || !pack.at(id).contains("defaultValue"))) continue;
        const auto* field=userEditField(control.at("field").get<std::string>());
        if (field) result[stateUnsigned(control.at("target").at("objectId"))].emplace_back(field->pointer);
    }
    return result;
}

std::vector<Json::json_pointer> incompatiblePrefabUpdateFields(const SavedObject& before,const SavedObject& local,
    const Json& previousControls,const Json& latestControls,const Json& target,Json& plan) {
    std::vector<Json::json_pointer> result;
    for (const auto& control:previousControls) {
        const auto& field=control.at("field").get_ref<const std::string&>();
        const auto* registered=userEditField(field);
        if (!registered || edit_mode::detail::sharedImageField(field)) continue;
        Json localValue,priorValue;
        try {
            localValue=userEditObjectValue(local,field);
            priorValue=userEditObjectValue(before,field);
        } catch (HRESULT) { continue; }
        if (localValue==priorValue) continue;
        const auto match=std::ranges::find_if(latestControls,[&](const Json& option) {
            return option.at("field")==field && option.at("kind")==control.at("kind");
        });
        if (match!=latestControls.end()) {
            try { (void)userEditCanonicalValue(*match,localValue);continue; }
            catch (HRESULT) {}
            catch (const Json::exception&) {}
        }
        result.emplace_back(registered->pointer);
        updateDefaulted(plan,target,field,"incompatible-value");
    }
    return result;
}

const Json* updatePrefabRecord(const Json& manifest,const edit_mode::PrefabSource& source,unsigned revision) {
    const edit_mode::PrefabSource latest{source.assetId,revision,source.prefabId};
    if (const auto* exact=publicDefinitionRecord(manifest,latest)) return exact;
    if (const auto* aliases=assetPreviousPrefabIds(manifest)) {
        if (const auto found=aliases->find(source.prefabId);found!=aliases->end())
            return publicDefinitionRecord(manifest,{source.assetId,revision,found->get<std::string>()});
    }
    return nullptr;
}

void collectAssetUpdateVisuals(const Json& info,ImageVisualMap& defaults,std::set<std::wstring>& keys) {
    for (const auto& instance:info.at("instances")) {
        const auto& baseline=instance.at("baseline");
        for (const auto& object:baseline.at("objects")) {
            const auto& basic=object.at("components").at("basic");
            if (!basic.contains("image")) continue;
            const auto& path=basic.at("image").at("path").get_ref<const std::string&>();
            if (!path.empty()) keys.insert(imageVisualIdentity(wide(path)));
        }
        const auto images=baseline.value("imageVisuals",Json::object());
        if (!images.is_object()) throw E_INVALIDARG;
        for (const auto& [name,data]:images.items()) {
            const auto key=wide(name);
            const ImageVisualTransform visual{
                data.at("offsetX").get<double>(),data.at("offsetY").get<double>(),data.at("scale").get<double>()};
            if (!visual.valid() || visual.isDefault()) throw E_INVALIDARG;
            keys.insert(key);
            const auto [found,inserted]=defaults.emplace(key,visual);
            if (!inserted && found->second!=visual)
                conflict("shared-image-default-conflict",UINT64_MAX,{}, {},{{"instanceId",instance.at("id")}});
        }
    }
}

void mergeAssetUpdateVisuals(const ProbeState& current,ProbeState& candidate,const Json& before,const Json& after) {
    ImageVisualMap oldDefaults,newDefaults;
    std::set<std::wstring> oldKeys,newKeys;
    collectAssetUpdateVisuals(before,oldDefaults,oldKeys);
    collectAssetUpdateVisuals(after,newDefaults,newKeys);
    const auto read=[](const ImageVisualMap& values,const std::wstring& key) {
        const auto found=values.find(key);
        return found==values.end()?ImageVisualTransform{}:found->second;
    };
    for (const auto& key:newKeys) {
        const auto prior=read(oldDefaults,key);
        const auto local=read(current.imageVisuals,key);
        auto next=read(newDefaults,key);
        if (oldKeys.contains(key) || current.imageVisuals.contains(key)) {
            if (local.offsetX!=prior.offsetX) next.offsetX=local.offsetX;
            if (local.offsetY!=prior.offsetY) next.offsetY=local.offsetY;
            if (local.scale!=prior.scale) next.scale=local.scale;
        }
        if (next.isDefault()) candidate.imageVisuals.erase(key);
        else candidate.imageVisuals[key]=next;
    }
}

TransformMap preserveAssetUpdateAttachments(const ProbeState& current,ProbeState& candidate,
    const std::map<ObjectId,std::string>& authoredObjects,const std::set<std::string>& updatingInstances) {
    ObjectGraph priorGraph,finalGraph;
    TransformMap before,after;
    std::map<ObjectId,SavedObject*> live;
    for (const auto& object:current.objects) {
        priorGraph.add(object.id);
        before.emplace(object.id,object.transform);
    }
    for (auto& object:candidate.objects) {
        finalGraph.add(object.id);
        after.emplace(object.id,object.transform);
        live.emplace(object.id,&object);
    }
    for (const auto& link:current.links) if (!priorGraph.connect(link.parent,link.child)) throw E_INVALIDARG;
    for (const auto& link:candidate.links) if (!finalGraph.connect(link.parent,link.child))
        conflict("asset-update-link-conflict",link.child,{}, {},{{"parent",link.parent}});
    // A malformed merged cell map could make the normalizer discard live
    // descendants or recreate cells with different runtime IDs.
    for (const auto& object:candidate.objects) if (object.custom.objectGroup &&
        object.componentEnabled(ComponentType::ObjectGroup)) {
        const auto& group=*object.custom.objectGroup;
        std::set<ObjectId> members;
        for (const auto& [cell,member]:group.cells) {
            if (cell.x>=group.countX || cell.y>=group.countY || finalGraph.parent(member)!=object.id ||
                !members.insert(member).second)
                conflict("object-cell-conflict",member,{}, {},{{"groupId",object.id}});
        }
        const bool templateIsCell=members.contains(group.templateId);
        const bool invalidTemplate=group.hasAuthoredCells()?templateIsCell:(!members.empty() && !templateIsCell);
        if (group.templateId && (finalGraph.parent(group.templateId)!=object.id || invalidTemplate))
            conflict("object-cell-template-conflict",object.id,{}, {},{{"templateId",group.templateId}});
    }
    const auto priorWorld=resolveTransforms(priorGraph,before);
    if (!priorWorld) throw E_INVALIDARG;
    std::set<ObjectId> attachments,updatedAttachments;
    for (const auto& link:current.links) {
        if (!live.contains(link.child)) continue;
        const auto parent=authoredObjects.find(link.parent);
        const auto child=authoredObjects.find(link.child);
        if (parent!=authoredObjects.end() && child!=authoredObjects.end() && parent->second==child->second) continue;
        const bool updatingChild=child!=authoredObjects.end() && updatingInstances.contains(child->second);
        if (updatingChild) updatedAttachments.insert(link.child);
        if (updatingChild || (parent!=authoredObjects.end() && updatingInstances.contains(parent->second)))
            attachments.insert(link.child);
    }
    TransformMap world,managedAttachments;
    std::function<void(ObjectId)> resolve=[&](ObjectId id) {
        if (world.contains(id)) return;
        const auto parent=finalGraph.parent(id);
        if (parent) resolve(*parent);
        auto& pose=after.at(id);
        if (attachments.contains(id)) {
            const auto originalActive=pose.active;
            const auto& desired=priorWorld->at(id);
            const auto* slot=live.at(id)->custom.slot?&*live.at(id)->custom.slot:nullptr;
            if (parent && slot && slot->cell && live.at(*parent)->custom.objectGroup)
                managedAttachments.emplace(id,desired);
            const auto local=parent?relativeTransform(desired,world.at(*parent)):desired;
            if (updatedAttachments.contains(id)) {
                pose.x=local.x; pose.y=local.y;
                pose.scale=local.scale; pose.rotation=local.rotation;
            } else {
                pose=local;
                if (live.at(id)->item()) pose.active=originalActive;
            }
            live.at(id)->transform=pose;
        }
        world.emplace(id,parent?composeTransform(world.at(*parent),pose):pose);
    };
    for (const auto& [id,_]:after) resolve(id);
    return managedAttachments;
}

void validateAssetUpdateAttachmentLayout(const ProbeState& candidate,const TransformMap& attachments) {
    if (attachments.empty()) return;
    ObjectGraph graph;
    TransformMap poses;
    for (const auto& object:candidate.objects) { graph.add(object.id); poses.emplace(object.id,object.transform); }
    for (const auto& link:candidate.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
    const auto world=resolveTransforms(graph,poses);
    if (!world) throw E_INVALIDARG;
    const auto close=[](double a,double b){return std::abs(a-b)<=1e-9*std::max({1.0,std::abs(a),std::abs(b)});};
    for (const auto& [id,before]:attachments) {
        const auto after=world->find(id);
        if (after==world->end()) conflict("attachment-layout-conflict",id);
        if (!close(before.x,after->second.x) || !close(before.y,after->second.y) || !close(before.scale,after->second.scale))
            conflict("attachment-layout-conflict",id,{{"x",before.x},{"y",before.y},{"scale",before.scale}},
                {{"x",after->second.x},{"y",after->second.y},{"scale",after->second.scale}});
    }
}

template<class Library>
SavedObject portableAssetUpdateObject(Library& owner,AssetPublicDefinition definition,const Json& manifest,
    const edit_mode::PrefabSource& source,ObjectId id,const Json& instance) {
    owner.materializePublicDefinition(definition,manifest);
    std::map<ObjectId,ObjectId> stableIds;
    for (const auto& [stable,runtime]:instance.at("elements").items())
        stableIds.emplace(stateUnsigned(stable),stateUnsigned(runtime));
    if (definition.sourceObjectId) {
        auto node=edit_mode::ClipboardNode{source,{},0,0,edit_mode::detail::copyComponents(definition.object),{}};
        if (const auto copy=edit_mode::publicObjectCopy(definition.object)) {
            const auto empty=edit_mode::instantiatePublicObjectCopy(node,id,*copy);
            for (const auto& control:definition.controls) {
                const auto& field=control.at("field").get_ref<const std::string&>();
                const auto* scalar=edit_mode::detail::scalarField(field);
                if (!scalar || edit_mode::detail::sharedImageField(field)) continue;
                try {
                    (void)userEditObjectValue(empty,field);
                    node.fields.scalars.push_back({field,edit_mode::detail::parseScalar(*scalar,
                        userEditObjectValue(definition.object,field))});
                } catch (HRESULT) {}
            }
            auto result=edit_mode::instantiatePublicObjectCopy(node,id,*copy);
            if (copy->tooltip) {
                const auto targets=edit_mode::resolveItemTooltipTargets(*copy->tooltip,[&](ObjectId stable) {
                    const auto found=stableIds.find(stable);
                    return found==stableIds.end()?ObjectId{}:found->second;
                });
                if (targets && result.custom.item) {
                    auto tooltip=result.custom.item->tooltip.value_or(ItemTooltipOptions{});
                    tooltip.displayObjectId=targets->display;
                    tooltip.textObjectId=targets->text;
                    result.custom.item->tooltip=tooltip;
                }
            }
            return result;
        }
        auto result=edit_mode::instantiateClipboardNode(node,id);
        if (result.basic.image && result.basic.image->path.empty() && definition.object.basic.image)
            result.basic.image=definition.object.basic.image;
        return result;
    }
    ProbeState single;
    const auto childSize=definition.object.basic.childSize;
    stableIds[definition.object.id]=id;
    single.objects.push_back(std::move(definition.object));
    remapScene(single,stableIds);
    if (childSize && stableIds.contains(childSize->childId)) {
        auto known=*childSize;
        known.childId=stableIds.at(known.childId);
        single.objects.front().basic.childSize=known;
    }
    return std::move(single.objects.front());
}

struct PortableMoreUpdate {
    ObjectId previous{},next{};
    LaunchAction launch;
};

std::optional<PortableMoreUpdate> portableMoreUpdate(const ProbeState& current,const ProbeState& candidate,
    const Json& previous,const Json& instance,const Json& oldManifest,const Json& manifest) {
    const auto beforePolicy=userEditSpecialPolicy(oldManifest.at("assetScripts"),&previous.at("elements"));
    const auto nextPolicy=userEditSpecialPolicy(manifest.at("assetScripts"),&instance.at("elements"));
    const auto* before=detail_scene::legacyMoreDeclaration(beforePolicy);
    const auto* next=detail_scene::legacyMoreDeclaration(nextPolicy);
    if (!before || !next || before->targetObjectId!=next->targetObjectId) return {};
    if (!userEditSceneLegacyMore(current,previous,&beforePolicy)) return {};
    const auto launch=userEditSceneLegacyMore(candidate,instance,&nextPolicy);
    if (!launch) return {};
    return PortableMoreUpdate{beforePolicy.runtimeObjects.at(before->targetObjectId),
        nextPolicy.runtimeObjects.at(next->targetObjectId),*launch};
}
} // namespace

template<class Library>
LibraryResult AssetManager::updateAll(Library& owner,const std::string& action,const std::string& id,
    const Json& command,const ProbeState& current) {
    const bool planning=action=="asset.planUpdateAll";
    if (stringField(command,"sceneId")!=current.sceneId ||
        stateUnsigned(command.at("expectedGeneration"))!=current.generation)
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"장면이 변경되었습니다. 업데이트를 다시 계획하세요.",
            "stale",Json::array(),"ASSET_UPDATE_ALL_SCENE_CHANGED"};
    const auto& card=owner.findAsset(id);
    auto revision=revisionField(card,"latestRevision");
    const auto selectedPin=command.find("targetPin");
    const Json* publishedTarget=nullptr;
    if (selectedPin!=command.end()) {
        const auto& revisions=card.at("revisions");
        const auto selected=std::find_if(revisions.begin(),revisions.end(),[&](const Json& row) {
            return row.contains("publication") && row.at("devRevision")==selectedPin->at("devRevision");
        });
        if (selected!=revisions.end()) {
            revision=revisionField(*selected,"revision");
            publishedTarget=&*selected;
        }
    }
    const auto packagePath=owner.versionPath(id,revision);
    const auto [package,manifest]=owner.readPackage(packagePath);
    const auto exact=assetPin(id,revision,manifest);
    const auto pin=Json{{"assetId",id},{"devRevision",exact.at("devRevision")},{"hash",exact.at("hash")}};
    if (selectedPin!=command.end()) {
        for (const auto& [key,value]:pin.items()) if (!selectedPin->contains(key) || selectedPin->at(key)!=value)
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"요청한 에셋 개정이 변경되었습니다. 다시 계획하세요.",
                "stale",Json::array(),"ASSET_UPDATE_ALL_PIN_CHANGED"};
        if (selectedPin->contains("contentContract")) checkMatchingContract(*selectedPin,manifest);
    } else if (!planning) throw E_INVALIDARG;
    if (publishedTarget) {
        if (publishedTarget->at("hash")!=manifest.at("hash"))
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"설치한 공개 에셋의 정확한 개정을 확인하지 못했습니다.",
                "stale",Json::array(),"ASSET_UPDATE_ALL_PIN_CHANGED"};
        checkMatchingContract(*publishedTarget,manifest);
    }

    auto plan=Json{{"kind",assetUpdatePlanKind},{"id",id},{"sceneId",current.sceneId},
        {"expectedGeneration",stateWireUnsigned(current.generation)},{"targetPin",pin},
        {"instances",Json::array()},{"objects",Json::array()},{"defaulted",Json::array()},
        {"removed",Json::array()},{"personalized",Json::array()}};
    if (publishedTarget) plan["publicationReceipt"]=publishedPackageReceipt(id,*publishedTarget,"assetId");
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    if (command.contains("expectedInstalledHash")) plan["expectedInstalledHash"]=command.at("expectedInstalledHash");
    if (command.contains("_spongePrefabMigration")) plan["spongePrefabMigration"]=command.at("_spongePrefabMigration");
#endif
    const auto original=metadata(current);
    const auto originalObjects=objectIndex(current);
    std::map<std::string,const Json*> originalInstances;
    std::map<ObjectId,std::string> placedObjects;
    std::map<std::string,std::pair<ProbeState,Json>> originalPackages;
    std::set<std::string> updatingInstances;
    std::set<ObjectId> retainedDrafts;
    auto candidate=current;
    const bool replaceDevelopmentSource=command.contains("expectedInstalledHash");
    const auto authoring=replaceDevelopmentSource?asset_script::readWorkspace(current):Json();
    const bool preserveDraft=!authoring.is_null() && authoring.at("assetId")==id;
    AssetUpdateBatch batch{package,manifest,packagePath,plan,replaceDevelopmentSource,{},{},{},{}};
    auto originalEdits=edit_mode::readSceneEditsFromJson(original);
    const auto getSourcePackage=[&](const std::string& instanceId) -> const auto& {
        const auto found=originalPackages.find(instanceId);
        if (found!=originalPackages.end()) return found->second;
        return originalPackages.emplace(instanceId,owner.readExactInstancePackage(*originalInstances.at(instanceId))).first->second;
    };
    for (const auto& instance:original.at("instances")) {
        if (instance.at("assetId")!=id) continue;
        const auto instanceId=instance.at("id").get<std::string>();
        originalInstances.emplace(instanceId,&instance);
        for (const auto& [_,runtime]:instance.at("elements").items())
            placedObjects.emplace(stateUnsigned(runtime),instanceId);
        if (snapshotPackageMatches(exact,instance)) continue;
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
        if (const auto* publishedSource=verifiedPublishedAssetRevision(card,instance)) {
            if (!publishedTarget) denyUnplannedPublicAssetChange();
            const auto& source=publishedSource->at("publication");
            const auto& target=publishedTarget->at("publication");
            const auto& targetVersion=target.at("packageVersion").get_ref<const std::string&>();
            const auto& sourceVersion=source.at("packageVersion").get_ref<const std::string&>();
            const auto& publisher=target.at("publisherId").get_ref<const std::string&>();
            const auto& package=target.at("packageId").get_ref<const std::string&>();
            const bool samePackage=target.at("publisherId")==source.at("publisherId") && target.at("packageId")==source.at("packageId");
            const bool newer=content::revisionedPublicAsset(publisher,package)?
                revisionField(*publishedTarget,"revision")>revisionField(*publishedSource,"revision"):
                content::compareSemVer(targetVersion,sourceVersion)>0;
            if (!samePackage || !newer)
                throw LibraryFailure{E_ACCESSDENIED,L"이미 사용 중인 공개 에셋은 같은 콘텐츠의 더 최신 개정으로만 업데이트할 수 있습니다.",
                    "invalid",Json::array(),"ASSET_UPDATE_ALL_PUBLIC_VERSION_NOT_NEWER"};
        }
#endif
        updatingInstances.insert(instanceId);
    }
    std::set<ObjectId> authoredObjects;
    for (const auto& instance:original.at("instances"))
        for (const auto& [_,runtime]:instance.at("elements").items()) authoredObjects.insert(stateUnsigned(runtime));

    const auto latestObjects=objectIndex(package);
    for (const auto& [instanceId,previous]:originalInstances) {
        if (!updatingInstances.contains(instanceId)) continue;
        profileCancellationPoint();
        auto instanceTarget=Json{{"instanceId",instanceId},{"devRevision",previous->at("devRevision")},{"hash",previous->at("hash")}};
        plan["instances"].push_back(instanceTarget);
        const auto& [oldPackage,oldManifest]=getSourcePackage(instanceId);
        const auto currentRevision=revisionField(oldManifest,"revision");
        batch.stableIds.clear();
        if (const auto records=oldManifest.find(assetPublicDefinitionsKey);records!=oldManifest.end())
            for (const auto& record:*records) {
                if (!record.contains("sourceObjectId") || revisionField(record,"sourceRevision")!=currentRevision) continue;
                const edit_mode::PrefabSource oldSource{id,currentRevision,record.at("prefabId").get<std::string>()};
                const auto* latest=updatePrefabRecord(manifest,oldSource,revision);
                if (!latest || !latest->contains("sourceObjectId")) continue;
                const auto before=stateUnsigned(record.at("sourceObjectId")),after=stateUnsigned(latest->at("sourceObjectId"));
                if (before!=after && !batch.stableIds.emplace(before,after).second)
                    conflict("asset-update-prefab-identity-conflict",before,{},instanceTarget);
            }
        batch.storedFields.clear();
        for (auto& [stable,fields]:assetUpdateStoredFields(oldPackage,oldManifest,*previous))
            batch.storedFields.emplace(batch.stableIds.contains(stable)?batch.stableIds.at(stable):stable,std::move(fields));
        batch.draftStableIds.clear();
        const auto beforeObjects=preserveDraft?objectIndex(oldPackage):decltype(objectIndex(oldPackage)){};
        for (const auto& [stable,runtime]:previous->at("elements").items()) {
            const auto found=originalObjects.find(stateUnsigned(runtime));
            if (found==originalObjects.end()) continue;
            auto target=updateObjectTarget(instanceId,*found->second);
            const auto stableId=stateUnsigned(stable);
            if (preserveDraft && !beforeObjects.contains(stableId)) {
                if (latestObjects.contains(stableId)) conflict("asset-update-draft-id-conflict",stableId,{}, {},target);
                batch.draftStableIds.insert(stableId);
                retainedDrafts.insert(found->first);
                continue;
            }
            plan["objects"].push_back(target);
            const auto destination=batch.stableIds.contains(stableId)?batch.stableIds.at(stableId):stableId;
            if (!latestObjects.contains(destination)) {
                target["reason"]="default-object-removed";
                plan["removed"].push_back(std::move(target));
            }
        }
        auto layout=previous->value("layoutId",std::string("default"));
        if (std::ranges::none_of(manifest.at("layouts"),[&](const Json& choice){return choice.at("id")==layout;})) {
            updateDefaulted(plan,instanceTarget,"layoutId","layout-unavailable");
            layout="default";
        }
        try {
            auto merged=executeImpl(owner,"asset.update",id,{{"instanceId",instanceId},{"layoutId",layout}},
                candidate,{},&batch);
            if (FAILED(merged.code) || !merged.scene)
                throw LibraryFailure{merged.code,merged.message,"failed",std::move(merged.diagnostics),merged.errorCode};
            candidate=std::move(*merged.scene);
        } catch (CompositionConflict& failure) {
            for (auto& detail:failure.values) detail["instanceId"]=instanceId;
            throw;
        } catch (HRESULT code) {
            throw LibraryFailure{code,L"에셋 인스턴스 후보를 준비하지 못했습니다.","failed",
                Json::array({{{"kind","asset-update-instance-failed"},{"instanceId",instanceId},{"hresult",code}}}),
                "ASSET_UPDATE_ALL_INSTANCE_FAILED"};
        }
    }

    auto finalInfo=metadata(candidate);
    std::map<std::string,Json*> finalInstances;
    for (auto& instance:finalInfo.at("instances"))
        if (instance.at("assetId")==id) finalInstances.emplace(instance.at("id").get<std::string>(),&instance);
    auto edits=originalEdits;
    std::map<ObjectId,SavedObject*> live;
    for (auto& object:candidate.objects) live.emplace(object.id,&object);
    const auto currentDefinitions=manifest.find(assetPublicDefinitionsKey);
    for (const auto& instanceId:updatingInstances) {
        const auto& instance=*finalInstances.at(instanceId);
        for (const auto& [_,runtime]:originalInstances.at(instanceId)->at("elements").items()) {
            const auto objectId=stateUnsigned(runtime);
            if (!retainedDrafts.contains(objectId)) edits.objects.erase(objectId);
        }
        if (currentDefinitions==manifest.end()) continue;
        for (const auto& record:*currentDefinitions) {
            if (!record.contains("sourceObjectId") || revisionField(record,"sourceRevision")!=revision) continue;
            const auto stable=std::to_string(stateUnsigned(record.at("sourceObjectId")));
            const auto link=instance.at("elements").find(stable);
            if (link==instance.at("elements").end()) continue;
            const auto runtime=stateUnsigned(*link);
            if (live.contains(runtime)) edits.objects[runtime]={instanceId,{id,revision,record.at("prefabId").get<std::string>()}};
        }
    }
    std::map<std::string,std::optional<PortableMoreUpdate>> portableMore;
    for (const auto& [runtime,origin]:originalEdits.objects) {
        if (origin.source.assetId!=id || !live.contains(runtime)) continue;
        // Authored objects in the replacing placements are handled by the
        // instance merge above; these are separately created prefab copies.
        if (placedObjects.contains(runtime) && updatingInstances.contains(placedObjects.at(runtime))) continue;
        if (!updatingInstances.contains(origin.instanceId) && origin.source.revision==revision &&
            publicDefinitionRecord(manifest,origin.source)) continue;
        profileCancellationPoint();
        auto target=updateObjectTarget(origin.instanceId,*originalObjects.at(runtime));
        target["prefabId"]=origin.source.prefabId;
        plan["objects"].push_back(target);
        const auto* replacement=updatePrefabRecord(manifest,origin.source,revision);
        const auto located=finalInstances.find(origin.instanceId);
        if (!replacement || located==finalInstances.end() || !originalInstances.contains(origin.instanceId)) {
            target["reason"]="prefab-unavailable";
            plan["personalized"].push_back(std::move(target));
            edits.objects.erase(runtime);
            continue;
        }
        const edit_mode::PrefabSource nextSource{id,revision,replacement->at("prefabId").get<std::string>()};
        const auto& [oldPackage,oldManifest]=getSourcePackage(origin.instanceId);
        const auto old=assetPublicDefinition(oldPackage,oldManifest,origin.source);
        auto next=assetPublicDefinition(package,manifest,nextSource);
        if (!old || !next) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"프리팹의 이전 기본값을 검증할 수 없습니다.","failed",
            Json::array({{{"kind","asset-update-prefab-baseline-missing"},{"target",std::move(target)}}}),
            "ASSET_UPDATE_ALL_ORIGIN_UNVERIFIED"};
        const auto latestControls=next->controls;
        auto before=portableAssetUpdateObject(owner,*old,oldManifest,origin.source,runtime,*originalInstances.at(origin.instanceId));
        auto after=portableAssetUpdateObject(owner,std::move(*next),manifest,nextSource,runtime,*located->second);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        if (replaceDevelopmentSource && nextSource.prefabId==spongePrefabImageId && before.basic.image && after.basic.image &&
            spongePrefabMigrationFloor(oldManifest,manifest)) after.basic.image->path=before.basic.image->path;
#endif
        auto& local=*live.at(runtime);
        // The public instance owns its placed pose even when the prefab's
        // authored default geometry changes.
        const auto placement=placementJson(local);
        applyPlacementJson(before,placement);
        applyPlacementJson(after,placement);
        const auto incompatible=incompatiblePrefabUpdateFields(before,local,old->controls,latestControls,target,plan);
        local=mergeAssetUpdateObject(objectJson(before),local,after,target,plan,&incompatible);
        const auto& originalObject=*originalObjects.at(runtime);
        const auto& originalLaunch=originalObject.basic.clickAction;
        auto& launch=local.basic.clickAction;
        if (!authoredObjects.contains(runtime) && updatingInstances.contains(origin.instanceId) &&
            originalObject.custom.item && local.custom.item && originalLaunch && launch &&
            isObjectAction(*originalLaunch) && isObjectAction(*launch)) {
            const auto [transition,inserted]=portableMore.try_emplace(origin.instanceId);
            if (inserted) transition->second=portableMoreUpdate(current,candidate,*originalInstances.at(origin.instanceId),
                *located->second,oldManifest,manifest);
            const auto oldTarget=parseObjectAction(originalLaunch->path),newTarget=parseObjectAction(launch->path);
            if (const auto& more=transition->second;more && oldTarget && newTarget &&
                oldTarget->id==more->previous && newTarget->id==more->next &&
                oldTarget->mode==ObjectActionMode::Enable && newTarget->mode==ObjectActionMode::Enable) {
                auto converted=more->launch;
                converted.confirmBeforeRun=launch->confirmBeforeRun;
                launch=std::move(converted);
            }
        }
        edits.objects[runtime]={origin.instanceId,nextSource};
    }

    const bool changed=!plan.at("instances").empty() || !plan.at("objects").empty();
    if (changed) {
        const auto assetOwnedIds=[&](const Json& info) {
            std::set<ObjectId> ids;
            for (const auto& instance:info.at("instances")) if (updatingInstances.contains(instance.at("id").get<std::string>()))
                for (const auto& [_,runtime]:instance.at("elements").items()) ids.insert(stateUnsigned(runtime));
            return ids;
        };
        for (const auto runtime:assetOwnedIds(finalInfo)) if (live.contains(runtime) && !originalObjects.contains(runtime)) {
            for (const auto& [instanceId,instance]:finalInstances)
                if (std::ranges::any_of(instance->at("elements"),[&](const Json& value){return stateUnsigned(value)==runtime;})) {
                    plan["objects"].push_back(updateObjectTarget(instanceId,*live.at(runtime)));
                    break;
                }
        }
        mergeAssetUpdateVisuals(current,candidate,original,finalInfo);
        Json storedEditDiagnostics=Json::array();
        UserEditSharedImageValues sharedValues;
        for (const auto& saved:batch.settings) {
            UserEditSharedImageValues instanceValues;
            userEditApplyStored(candidate,*finalInstances.at(saved.id),saved.baseline,manifest,
                saved.personalImages,&storedEditDiagnostics,&instanceValues);
            for (const auto& [key,value]:instanceValues) {
                const auto [found,inserted]=sharedValues.emplace(key,value);
                if (!inserted && found->second!=value)
                    conflict("shared-image-override-conflict",UINT64_MAX,{}, {},{{"instanceId",saved.id},{"field",key.second}});
            }
        }
        for (const auto& detail:storedEditDiagnostics)
            updateDefaulted(plan,{{"instanceId",detail.value("instanceId",std::string{})}},
                detail.value("controlId",std::string{}),"control-incompatible");
        setMetadata(candidate,finalInfo);
        edit_mode::writeSceneEdits(candidate,edits);
        std::set<ObjectId> removed;
        for (const auto& [runtime,_]:originalObjects) if (!live.contains(runtime)) removed.insert(runtime);
        reconcileSceneOwnership(candidate,removed);
        edit_mode::pruneSceneEdits(candidate);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        if (command.contains("expectedInstalledHash") && !updatingInstances.empty()) {
            auto workspace=asset_script::readWorkspace(candidate);
            if (!workspace.is_null() && workspace.at("assetId")==id) {
                if (updatingInstances.size()!=1) throw E_INVALIDARG;
                const auto& instanceId=*updatingInstances.begin();
                mergeAssetUpdateAuthoring(candidate,std::move(workspace),getSourcePackage(instanceId).second,manifest,
                    *originalInstances.at(instanceId),*finalInstances.at(instanceId),plan);
            }
        }
#endif
        detachMissingChildSizeBindings(candidate);
        const auto managedAttachments=preserveAssetUpdateAttachments(current,candidate,placedObjects,updatingInstances);
        pruneAssetParticleScopes(candidate);
        pruneAssetAudioScopes(candidate);
        candidate.selectedId=live.contains(current.selectedId)?current.selectedId:candidate.selectedId;
        const auto code=prepareSceneCandidate(candidate,{},nullptr,SceneInputPolicy::PreservePointerPolicy);
        if (FAILED(code)) throw LibraryFailure{code,L"업데이트한 객체를 현재 장면에 함께 적용할 수 없습니다.","failed",
            Json::array({{{"kind","asset-update-candidate-invalid"},{"targets",plan.at("instances")},{"hresult",code}}}),
            "ASSET_UPDATE_ALL_CANDIDATE_INVALID"};
        validateAssetUpdateAttachmentLayout(candidate,managedAttachments);
    }
    const auto token=textHash(Json{{"plan",plan},{"exactPin",exact}}.dump());
    plan["planToken"]=token;
    if (!planning && stringField(command,"planToken")!=token)
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"업데이트 계획이 변경되었습니다. 다시 확인하세요.",
            "stale",Json::array({plan}),"ASSET_UPDATE_ALL_PLAN_CHANGED"};
    return {S_OK,planning?L"에셋 업데이트 계획을 준비했습니다.":changed?L"현재 장면의 에셋을 모두 업데이트했습니다.":L"현재 장면의 에셋이 최신 상태입니다.",
        !planning && changed?std::optional<ProbeState>{std::move(candidate)}:std::nullopt,
        Json::array(),Json::array({std::move(plan)})};
}
