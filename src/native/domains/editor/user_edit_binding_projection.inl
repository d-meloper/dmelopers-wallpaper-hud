// Compiled with the common binding owner in asset_library.cpp.
namespace {
const char* retainedObjectBindingDifference(const SavedObject& previous,const SavedObject& current) {
    if (&previous==&current) return nullptr;
    if (previous.disabledComponents!=current.disabledComponents ||
        (previous.custom.slot && current.custom.slot && previous.custom.slot->cell!=current.custom.slot->cell) ||
        std::ranges::any_of(componentDescriptors,[&](const auto& descriptor) {
            return hasComponent(previous,descriptor.type)!=hasComponent(current,descriptor.type);
        })) return "object-components";
    if (current.basic.clickAction && previous.basic.clickAction->type!=current.basic.clickAction->type)
        return "click-action";
    if (current.custom.slotPresentation) {
        auto old=*previous.custom.slotPresentation;
        old.sourceEnabled=current.custom.slotPresentation->sourceEnabled;
        if (old!=*current.custom.slotPresentation) return "slot-presentation";
    }
    return nullptr;
}

bool sameBindingProperties(const Json& before,const Json& after,std::initializer_list<std::string_view> ignored) {
    const auto matches=[&](const Json& left,const Json& right) {
        for (const auto& item:left.items()) {
            if (std::ranges::find(ignored,std::string_view(item.key()))!=ignored.end()) continue;
            const auto found=right.find(item.key());
            if (found==right.end() || *found!=item.value()) return false;
        }
        return true;
    };
    return matches(before,after) && matches(after,before);
}

bool samePortableWorkspace(const SceneSnapshot& before,const SceneSnapshot& after) {
    const auto& old=before.metadataRoot();
    const auto& next=after.metadataRoot();
    const auto oldPack=old.find("presetBinding"),newPack=next.find("presetBinding");
    if ((oldPack==old.end())!=(newPack==next.end()) || (oldPack!=old.end() && *oldPack!=*newPack)) return false;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    const auto oldWorkspace=old.find(asset_script::workspaceKey),newWorkspace=next.find(asset_script::workspaceKey);
    if (oldWorkspace==old.end() || newWorkspace==next.end())
        return oldWorkspace==old.end() && newWorkspace==next.end();
    if (!sameBindingProperties(*oldWorkspace,*newWorkspace,{"scripts"})) return false;
    const auto& oldScripts=oldWorkspace->at("scripts");
    const auto& newScripts=newWorkspace->at("scripts");
    if (oldScripts.size()!=newScripts.size()) return false;
    const auto retainedIds=[](const Json& script,const SceneSnapshot& peer) {
        std::set<ObjectId> ids;
        for (const auto& id:script.at("objectIds"))
            if (const auto objectId=stateUnsigned(id);peer.object(objectId)) ids.insert(objectId);
        return ids;
    };
    for (std::size_t i=0;i<oldScripts.size();++i) {
        const auto& oldScript=oldScripts.at(i);
        const auto& newScript=newScripts.at(i);
        if (!sameBindingProperties(oldScript,newScript,{"objectIds"}) ||
            retainedIds(oldScript,after)!=retainedIds(newScript,before)) return false;
    }
#endif
    return true;
}

bool samePortableInstances(const SceneSnapshot& before,const SceneSnapshot& after) {
    std::size_t oldCount{},nextCount{};
    bool same=true;
    const auto retainedMapping=[](const Json& old,const Json& next,const SceneSnapshot& peer) {
        for (const auto& element:old.items()) if (peer.object(stateUnsigned(element.value()))) {
            const auto mapping=next.find(element.key());
            if (mapping==next.end() || *mapping!=element.value()) return false;
        }
        return true;
    };
    before.forEachInstance([&](const Json& old) {
        ++oldCount;
        if (!same) return;
        const auto& id=old.at("id").get_ref<const std::string&>();
        const auto* next=after.instanceDefinition(id);
        const auto* oldOptions=before.instanceOptions(id);
        const auto* nextOptions=after.instanceOptions(id);
        same=next && oldOptions && nextOptions && *oldOptions==*nextOptions &&
            sameBindingProperties(old,*next,{"elements","tombstones","nextStableId"}) &&
            retainedMapping(old.at("elements"),next->at("elements"),after) &&
            retainedMapping(next->at("elements"),old.at("elements"),before);
    });
    after.forEachInstance([&](const Json&) { ++nextCount; });
    return same && oldCount==nextCount;
}

bool completePortablePublicGroupGrid(const ObjectGroupComponent& group) {
    return group.publicPrefab && group.valid() && group.cells.size()==std::uint64_t(group.countX)*group.countY &&
        group.cells.size()==group.publicPrefab->appliedDefaults.size();
}

bool dependsOnPublicGroupCells(const SceneSnapshot& snapshot,ObjectId rootId) {
    // A presentation binding can depend on the cell map of its source or destination.
    bool dependent=false;
    snapshot.forEachObject([&](const SavedObject& object) {
        if (object.custom.slotPresentation && (object.id==rootId || object.custom.slotPresentation->sourceGroupId==rootId))
            dependent=true;
    });
    return dependent;
}

bool samePortablePublicGroupCount(const UserEditBindingPlan& plan,const SceneSnapshot& smaller,
    const SceneSnapshot& larger,ObjectId rootId,const std::set<ObjectId>& changed) {
    const auto oldGroup=objectEditorPublicGroup(plan,smaller,rootId);
    const auto newGroup=objectEditorPublicGroup(plan,larger,rootId);
    if (!oldGroup || !newGroup) return false;
    const auto& old=*oldGroup->group;
    const auto& next=*newGroup->group;
    const bool widthChanged=old.countX!=next.countX;
    const bool heightChanged=old.countY!=next.countY;
    if (widthChanged==heightChanged || old.countX>next.countX || old.countY>next.countY ||
        old.spaceX!=next.spaceX || old.spaceY!=next.spaceY || old.cellWidth!=next.cellWidth || old.cellHeight!=next.cellHeight ||
        old.templateId!=next.templateId || old.publicPrefab->prefabId!=next.publicPrefab->prefabId ||
        old.publicPrefab->hoverEnabled!=next.publicPrefab->hoverEnabled || old.hoverLayout!=next.hoverLayout) return false;
    if (!completePortablePublicGroupGrid(old) || !completePortablePublicGroupGrid(next) ||
        dependsOnPublicGroupCells(larger,rootId)) return false;

    const auto& templateOrigin=plan.editModeSources.at(next.templateId);
    const auto verified=plan.verifiedInstances.find(templateOrigin.instanceId);
    if (verified==plan.verifiedInstances.end() || !verified->second) return false;
    std::set<ObjectId> edgeCells;
    for (const auto& [cell,id]:next.cells) {
        const auto baseline=next.publicPrefab->appliedDefaults.find(cell);
        if (cell.x>=next.countX || cell.y>=next.countY || id==next.templateId || baseline==next.publicPrefab->appliedDefaults.end()) return false;
        if (cell.x<old.countX && cell.y<old.countY) {
            if (changed.contains(id) || !old.cells.contains(cell) || old.cells.at(cell)!=id ||
                !old.publicPrefab->appliedDefaults.contains(cell) || old.publicPrefab->appliedDefaults.at(cell)!=baseline->second) return false;
            continue;
        }
        if (!changed.contains(id) || !edgeCells.insert(id).second) return false;
        const auto& source=larger.editModeEdits().objects.at(id);
        const auto* member=larger.object(id);
        if (!member || !directEditExposure(*member) || member->custom.objectGroup ||
            (member->custom.slot && member->custom.slot->cell!=cell) ||
            source.instanceId!=templateOrigin.instanceId || source.source.assetId!=templateOrigin.source.assetId ||
            source.source.revision!=templateOrigin.source.revision || newGroup->policy->prefabFor(source.source.prefabId)!=next.publicPrefab->prefabId)
            return false;
    }
    std::map<ObjectId,ObjectId> parents;
    for (const auto& link:larger.header().links) {
        if (changed.contains(link.child)) {
            if (!parents.emplace(link.child,link.parent).second) return false;
        }
        else if (changed.contains(link.parent)) return false;
    }
    std::set<ObjectId> occupiedCells;
    for (const auto id:changed) {
        const auto parent=parents.find(id);
        if (parent==parents.end()) return false;
        if (edgeCells.contains(id)) {
            if (parent->second!=rootId) return false;
        } else {
            const auto* slot=larger.object(parent->second);
            const auto* item=larger.object(id);
            if (!edgeCells.contains(parent->second) || !slot || !slot->custom.slot || !slot->componentEnabled(ComponentType::Slot) ||
                !item || !item->custom.item || !item->componentEnabled(ComponentType::Item) ||
                !occupiedCells.insert(parent->second).second) return false;
            const auto& source=larger.editModeEdits().objects.at(id);
            if (source.instanceId!=templateOrigin.instanceId || source.source.assetId!=templateOrigin.source.assetId ||
                !verified->second->definitions.contains({source.source.revision,source.source.prefabId})) return false;
        }
    }
    return true;
}

bool completePortablePublicGroupMembers(const SceneSnapshot& snapshot,ObjectId rootId,
    const ObjectGroupComponent& group,const std::set<ObjectId>& changed,const edit_mode::ObjectOrigin& rootOrigin,
    const edit_mode::InstancePolicy& policy,const UserEditVerifiedInstance& verified) {
    const auto& origins=snapshot.editModeEdits().objects;
    const auto belongsToGroup=[&](ObjectId id) {
        const auto origin=origins.find(id);
        return origin!=origins.end() && origin->second.instanceId==rootOrigin.instanceId &&
            origin->second.source.assetId==policy.assetId &&
            verified.definitions.contains({origin->second.source.revision,origin->second.source.prefabId});
    };
    const auto matchesPrefab=[&](ObjectId id) {
        const auto* member=snapshot.object(id);
        return changed.contains(id) && member && !member->custom.objectGroup && directEditExposure(*member) &&
            belongsToGroup(id) && policy.prefabFor(origins.at(id).source.prefabId)==group.publicPrefab->prefabId;
    };
    if (!matchesPrefab(group.templateId)) return false;
    const auto& defaults=*snapshot.object(group.templateId);
    if (defaults.transform.active || (defaults.custom.slot && defaults.custom.slot->cell)) return false;
    std::set<ObjectId> members{group.templateId};
    for (const auto& [cell,id]:group.cells) {
        if (cell.x>=group.countX || cell.y>=group.countY || !group.publicPrefab->appliedDefaults.contains(cell) ||
            !members.insert(id).second || !matchesPrefab(id)) return false;
        const auto& member=*snapshot.object(id);
        if (bool(member.custom.slot)!=bool(defaults.custom.slot) || (member.custom.slot && member.custom.slot->cell!=cell))
            return false;
    }
    std::map<ObjectId,ObjectId> parents;
    for (const auto& link:snapshot.header().links) {
        if (changed.contains(link.child)) {
            if (!parents.emplace(link.child,link.parent).second) return false;
        } else if (changed.contains(link.parent)) return false;
    }
    std::set<ObjectId> occupiedSlots;
    for (const auto id:changed) {
        const auto parent=parents.find(id);
        if (parent==parents.end()) return false;
        if (members.contains(id)) {
            if (parent->second!=rootId) return false;
            continue;
        }
        const auto* slot=snapshot.object(parent->second);
        const auto* item=snapshot.object(id);
        if (!members.contains(parent->second) || !slot || !slot->custom.slot ||
            !item || !item->custom.item || item->custom.slot || item->custom.objectGroup ||
            !occupiedSlots.insert(parent->second).second || !belongsToGroup(id)) return false;
    }
    return true;
}

bool samePortablePublicGroupReplacement(const UserEditBindingPlan& plan,const SceneSnapshot& before,
    const SceneSnapshot& after,ObjectId rootId,const std::set<ObjectId>& removed,const std::set<ObjectId>& added) {
    const auto previous=objectEditorPublicGroup(plan,before,rootId);
    const auto* nextRoot=after.object(rootId);
    if (!previous || !nextRoot || !nextRoot->custom.objectGroup) return false;
    const auto& old=*previous->group;
    const auto& next=*nextRoot->custom.objectGroup;
    if (!completePortablePublicGroupGrid(old) || !completePortablePublicGroupGrid(next) ||
        old.publicPrefab->prefabId==next.publicPrefab->prefabId || old.countX!=next.countX || old.countY!=next.countY ||
        old.spaceX!=next.spaceX || old.spaceY!=next.spaceY || dependsOnPublicGroupCells(before,rootId) ||
        dependsOnPublicGroupCells(after,rootId)) return false;
    const auto& rootOrigin=plan.editModeSources.at(rootId);
    const auto verified=plan.verifiedInstances.find(rootOrigin.instanceId);
    return verified!=plan.verifiedInstances.end() && verified->second &&
        completePortablePublicGroupMembers(before,rootId,old,removed,rootOrigin,*previous->policy,*verified->second) &&
        completePortablePublicGroupMembers(after,rootId,next,added,rootOrigin,*previous->policy,*verified->second);
}

// A prefab conversion can preserve the runtime object while retiring its
// old prefab's edit authority. Accept only retained portable source owners.
bool canRebindPortablePrefab(const UserEditBindingPlan& plan,const SavedObject& before,const SavedObject& after,
    const edit_mode::ObjectOrigin& oldOrigin,const edit_mode::ObjectOrigin& newOrigin) {
    const auto id=after.id;
    const auto& [owner,source]=oldOrigin;
    if (oldOrigin==newOrigin || owner!=newOrigin.instanceId || source.assetId!=newOrigin.source.assetId ||
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        plan.studioDraftSources.contains(id) ||
#endif
        !plan.editWorkspaceMembers.contains(id) ||
        plan.editModeOwners.at(id)!=owner || plan.editModeSources.at(id)!=oldOrigin)
        return false;
    const auto& verifiedOwner=plan.verifiedInstances.at(owner);
    const auto& policyOwner=plan.editModePolicies.at(owner);
    if (!verifiedOwner || !policyOwner) return false;
    const auto& verified=*verifiedOwner;
    const auto& policy=*policyOwner;
    if (source.assetId!=verified.assetId || policy.authoredPrefabs.contains(source.prefabId) ||
        policy.authoredPrefabs.contains(newOrigin.source.prefabId)) return false;
    const auto valid=[&](const SavedObject& object,const edit_mode::PrefabSource& candidate) {
        const auto definition=verified.definitions.find({candidate.revision,candidate.prefabId});
        return directEditExposure(object) &&
            definition!=verified.definitions.end() && !definition->second.authoredSource;
    };
    return valid(before,source) && valid(after,newOrigin.source);
}

bool canReplaceRetainedPrefabBindings(const UserEditBindingPlan& plan,const SceneSnapshot& before,
    const std::set<ObjectId>& retained,[[maybe_unused]] std::string_view authoringOwner) {
    // The retained stable mappings have already been compared in both directions.
    bool hasStableTarget=false;
    before.forEachInstance([&](const Json& instance) {
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (instance.at("id").get_ref<const std::string&>()==authoringOwner) return;
#endif
        if (!hasStableTarget) hasStableTarget=std::ranges::any_of(instance.at("elements"),
            [&](const Json& mapped) { return retained.contains(stateUnsigned(mapped)); });
    });
    if (hasStableTarget) return false;
    const auto generated=[&](const auto& entry) {
        const auto& binding=entry.second;
        if (!retained.contains(binding.objectId)) return true;
        if (binding.instanceId!=plan.editModeOwners.at(binding.objectId) || binding.packAuthoring) return false;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (!binding.declaration.value("componentTemplate",false))
            return binding.assetAuthoring && binding.instanceId==authoringOwner &&
                binding.field!="slotPresentation.sourceEnabled";
        if (binding.controlId.starts_with("public-"+std::to_string(binding.objectId)+"-")) return true;
        return binding.assetAuthoring && std::ranges::any_of(
            plan.verifiedInstances.at(binding.instanceId)->componentTemplates,[&](const Json& control) {
                return componentControlForObject(control,binding.objectId)==binding.declaration;
            });
#else
        return binding.declaration.value("componentTemplate",false) &&
            binding.controlId.starts_with("public-"+std::to_string(binding.objectId)+"-");
#endif
    };
    return std::ranges::all_of(plan.controls,generated) && std::ranges::all_of(plan.editorBindings,generated);
}

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
bool projectAuthoringPrefabPolicy(UserEditBindingPlan& plan,const SceneSnapshot& before,
    const SceneSnapshot& after,const std::string& owner) {
    const auto& current=*plan.editModePolicies.at(owner);
    const auto& verified=*plan.verifiedInstances.at(owner);
    const auto& elements=after.instanceDefinition(owner)->at("elements");
    bool foreignMappingChanged=false;
    before.forEachInstance([&](const Json& instance) {
        const auto& id=instance.at("id").get_ref<const std::string&>();
        if (id!=owner && after.instanceDefinition(id)->at("elements")!=instance.at("elements"))
            foreignMappingChanged=true;
    });
    if (foreignMappingChanged) return false;
    std::map<ObjectId,ObjectId> runtimeObjects;
    for (const auto& [stable,runtime]:elements.items())
        if (const auto id=stateUnsigned(runtime);after.object(id)) runtimeObjects.emplace(stateUnsigned(Json(stable)),id);
    if (runtimeObjects==current.runtimeObjects) return true;
    const auto changed=[&](ObjectId stable) {
        const auto old=current.runtimeObjects.find(stable);
        const auto next=runtimeObjects.find(stable);
        return old==current.runtimeObjects.end()?next!=runtimeObjects.end():
            next==runtimeObjects.end() || old->second!=next->second;
    };
    // Pinned declarations with their own binding state still use the package compiler.
    const auto& declaration=current.declaration;
    if (std::ranges::any_of(declaration.anchors,changed) ||
        std::ranges::any_of(declaration.prefabs,[&](const auto& prefab) {
            return (prefab.slotAppearance && changed(prefab.slotAppearance->hoverReceiver)) ||
                std::ranges::any_of(prefab.authoredSlotIds(),changed);
        }) ||
        std::ranges::any_of(declaration.specialActions,[&](const auto& action) {
            return changed(action.targetObjectId) || std::ranges::any_of(action.menuObjects,changed);
        }) ||
        std::ranges::any_of(verified.definitions,[&](const auto& definition) {
            return definition.first.first==verified.revision && definition.second.authoredSource &&
                changed(*definition.second.authoredSource);
        })) return false;
    auto updated=std::make_shared<edit_mode::InstancePolicy>(current);
    updated->runtimeObjects=std::move(runtimeObjects);
    plan.editModePolicies.at(owner)=std::move(updated);
    return true;
}
#endif

bool completePortablePrefabEndpoint(const SceneSnapshot& snapshot,ObjectId root,
    const std::set<ObjectId>& changed,const edit_mode::InstancePolicy& policy,const UserEditVerifiedInstance& verified,
    const std::string& owner,std::optional<ObjectId>& parent) {
    const auto& origins=snapshot.editModeEdits().objects;
    const auto& object=*snapshot.object(root);
    const auto family=policy.prefabPresentationFor(origins.at(root).source.prefabId);
    if (const auto& group=object.custom.objectGroup) {
        const auto recipe=std::ranges::find(policy.declaration.prefabs,family,&edit_mode::PrefabDefinition::id);
        if (!changed.contains(root) || recipe==policy.declaration.prefabs.end() || !recipe->objectGroup ||
            !group->hoverLayout || group->fixedCells || !object.componentEnabled(ComponentType::ObjectGroup) ||
            !completePortablePublicGroupGrid(*group) || dependsOnPublicGroupCells(snapshot,root) ||
            std::ranges::find(recipe->objectGroup->prefabs,group->publicPrefab->prefabId)==recipe->objectGroup->prefabs.end())
            return false;
        auto members=changed;
        members.erase(root);
        for (const auto& link:snapshot.header().links) {
            if (link.parent==root && !members.contains(link.child)) return false;
            if (link.child!=root) continue;
            const auto* candidate=snapshot.object(link.parent);
            if (parent || !candidate || candidate->custom.slot || candidate->custom.objectGroup || members.contains(link.parent))
                return false;
            parent=link.parent;
        }
        return completePortablePublicGroupMembers(snapshot,root,*group,members,origins.at(root),policy,verified);
    }
    const bool slot=family=="bubble-slot";
    if ((family!="image-object" && family!="general-object" && !slot) || !object.basic.image ||
        bool(object.custom.slot)!=slot || bool(object.custom.item)!=(family=="general-object") ||
        object.custom.slotPresentation || (slot && object.custom.slot->cell) ||
        !changed.contains(root) || changed.size()>2) return false;
    ObjectId item{};
    for (const auto& link:snapshot.header().links) {
        if (link.child==root) {
            const auto* candidate=snapshot.object(link.parent);
            if (parent || !candidate || candidate->custom.slot || candidate->custom.objectGroup) return false;
            parent=link.parent;
        } else if (link.parent==root) {
            if (!slot || item || !changed.contains(link.child)) return false;
            item=link.child;
        } else if (changed.contains(link.parent) || changed.contains(link.child)) return false;
    }
    if (!item) return changed.size()==1;
    const auto* child=snapshot.object(item);
    const auto& origin=origins.at(item);
    const auto definition=verified.definitions.find({origin.source.revision,origin.source.prefabId});
    return changed.size()==2 && child && child->custom.item && !child->custom.slot && !child->custom.objectGroup &&
        origin.instanceId==owner && origin.source.assetId==policy.assetId &&
        definition!=verified.definitions.end() && !definition->second.authoredSource;
}

bool samePortableRootPrefabReplacement(const UserEditBindingPlan& plan,const SceneSnapshot& before,
    const SceneSnapshot& after,ObjectId root,const std::set<ObjectId>& removed,const std::set<ObjectId>& added,
    std::optional<ObjectId>& retainedItem) {
    const auto& owner=plan.editModeOwners.at(root);
    const auto& policy=*plan.editModePolicies.at(owner);
    const auto& verified=*plan.verifiedInstances.at(owner);
    const auto& oldGroup=before.object(root)->custom.objectGroup;
    const auto& newGroup=after.object(root)->custom.objectGroup;
    if (oldGroup && newGroup) return false;
    auto previous=removed,next=added;
    if (oldGroup || newGroup) {
        const auto& grouped=oldGroup?before:after;
        const auto& standalone=oldGroup?after:before;
        const auto& group=oldGroup?*oldGroup:*newGroup;
        // Unwrapping into the same Slot type can keep the template's Item and move its parent.
        if (standalone.object(root)->custom.slot) for (const auto& link:grouped.header().links) {
            if (link.parent!=group.templateId ||
                std::ranges::find(standalone.header().links,ObjectLink{root,link.child})==standalone.header().links.end())
                continue;
            if (retainedItem) return false;
            retainedItem=link.child;
            previous.insert(link.child);
            next.insert(link.child);
        }
    }
    std::optional<ObjectId> oldParent,newParent;
    return completePortablePrefabEndpoint(before,root,previous,policy,verified,owner,oldParent) &&
        completePortablePrefabEndpoint(after,root,next,policy,verified,owner,newParent) && oldParent==newParent;
}

struct SlotItemOriginChange {
    ObjectId item{};
    bool detaching{};
    edit_mode::ObjectOrigin authored,standalone;
    std::string authoredControlsPrefab;
};

std::optional<SlotItemOriginChange> slotItemOriginChange(const UserEditBindingPlan& plan,
    const SceneSnapshot& before,const SceneSnapshot& after) {
    if (before.size()!=after.size() || after.generation()<=before.generation() ||
        before.editModeEdits().groups!=after.editModeEdits().groups || before.imageVisuals()!=after.imageVisuals() ||
        !sameBindingProperties(before.metadataRoot(),after.metadataRoot(),{"instances","editMode"})) return {};
    const auto& old=before.editModeEdits().objects;
    const auto& next=after.editModeEdits().objects;
    if (old.size()>next.size()+1 || next.size()>old.size()+1) return {};
    ObjectId item{};
    const auto checkItem=[&](const auto& left,const auto& right) {
        for (const auto& [id,origin]:left) {
            const auto match=right.find(id);
            if (match!=right.end() && match->second==origin) continue;
            if (item && item!=id) return false;
            item=id;
        }
        return true;
    };
    if (!checkItem(old,next) || !checkItem(next,old)) return {};
    if (!item || !plan.editWorkspaceMembers.contains(item) || plan.studioDraftSources.contains(item)) return {};
    const auto& owner=plan.editModeOwners.at(item);
    const auto stored=plan.verifiedInstances.find(owner);
    const auto bound=plan.editModePolicies.find(owner);
    const auto* claimed=before.instanceDefinition(owner);
    if (stored==plan.verifiedInstances.end() || !stored->second || bound==plan.editModePolicies.end() || !bound->second || !claimed) return {};
    const auto& verified=*stored->second;
    const auto& policy=*bound->second;
    const auto& declaration=*claimed;
    const auto matchesVerifiedPin=[](const UserEditVerifiedInstance& instance,const Json& claim) {
        return !instance.packageRoot.empty() && isPrefabDigest(instance.packageHash) &&
            claim.at("assetId")==instance.assetId && claim.at("hash")==instance.packageHash &&
            revisionField(claim,"revision")==instance.revision &&
            textHash(content::toJson(contentContract(claim)).dump())==instance.packageContractHash;
    };
    // Authoring can reuse the exact installed definitions when its script
    // workspace and the retained objects' ownership are unchanged.
    if ((!plan.editorAuthoringInstance.empty() && plan.editorAuthoringInstance!=owner) ||
        verified.assetAuthoring!=(plan.editorAuthoringInstance==owner) ||
        verified.assetId!=policy.assetId || verified.revision!=policy.revision ||
        !matchesVerifiedPin(verified,declaration)) return {};
    for (const auto& [id,origin]:old) {
        if (const auto source=plan.editModeSources.find(id);source!=plan.editModeSources.end()) {
            if (source->second!=origin) return {};
            continue;
        }
        // The full compiler ignores a stored prefab alias with no exact
        // definition. An unchanged sibling with that alias gains no controls.
        const auto siblingOwner=plan.editModeOwners.find(id);
        if (id==item || siblingOwner==plan.editModeOwners.end() || siblingOwner->second!=origin.instanceId) return {};
        const auto siblingDefinition=plan.verifiedInstances.find(origin.instanceId);
        const auto* siblingClaim=before.instanceDefinition(origin.instanceId);
        if (siblingDefinition==plan.verifiedInstances.end() || !siblingDefinition->second || !siblingClaim) return {};
        const auto& sibling=*siblingDefinition->second;
        if (origin.source.assetId!=sibling.assetId ||
            sibling.definitions.contains({origin.source.revision,origin.source.prefabId})) return {};
        if (origin.instanceId!=owner) {
            const auto siblingPolicy=plan.editModePolicies.find(origin.instanceId);
            if (siblingPolicy==plan.editModePolicies.end() || !siblingPolicy->second ||
                siblingPolicy->second->assetId!=sibling.assetId || siblingPolicy->second->revision!=sibling.revision ||
                !matchesVerifiedPin(sibling,*siblingClaim)) return {};
            const auto& runtimeObjects=siblingPolicy->second->runtimeObjects;
            std::size_t liveMappings{};
            bool includesSibling=false;
            for (const auto& [stable,runtime]:siblingClaim->at("elements").items()) {
                const auto objectId=stateUnsigned(runtime);
                if (!before.object(objectId)) continue;
                const auto mapped=runtimeObjects.find(stateUnsigned(Json(stable)));
                if (mapped==runtimeObjects.end() || mapped->second!=objectId) return {};
                ++liveMappings;
                includesSibling|=objectId==id;
            }
            if (!includesSibling || liveMappings!=runtimeObjects.size()) return {};
        }
    }
    const auto* recipe=edit_mode::standaloneLaunchRecipe(policy.declaration);
    if (!recipe) return {};
    edit_mode::ObjectOrigin standalone{owner,{verified.assetId,verified.revision,recipe->id}};
    const auto portable=verified.definitions.find({standalone.source.revision,standalone.source.prefabId});
    if (portable==verified.definitions.end() || portable->second.authoredSource) return {};
    const auto hasStandalone=[&](const auto& origins) {
        const auto found=origins.find(item);
        return found!=origins.end() && found->second==standalone;
    };
    const bool detaching=hasStandalone(next);
    if (detaching==hasStandalone(old)) return {};
    const auto& attached=detaching?before:after;
    const auto& detached=detaching?after:before;
    const auto& attachedOrigins=attached.editModeEdits().objects;

    // Restore an authored definition only through its verified stable-to-runtime
    // mapping. An origin string supplied by the changed scene is insufficient.
    const auto stable=std::ranges::find_if(policy.runtimeObjects,[item](const auto& pair){return pair.second==item;});
    if (stable==policy.runtimeObjects.end() ||
        stateUnsigned(declaration.at("elements").at(std::to_string(stable->first)))!=item) return {};
    const auto& implicit=verified.authoredDefinitions.at(stable->first);
    const auto storedAuthored=attachedOrigins.find(item);
    const bool hasStoredAuthored=storedAuthored!=attachedOrigins.end();
    const auto authored=hasStoredAuthored?storedAuthored->second:
        edit_mode::ObjectOrigin{owner,{verified.assetId,verified.revision,implicit.sourcePrefab}};
    const auto authoredDefinition=verified.definitions.find({authored.source.revision,authored.source.prefabId});
    if (authored.instanceId!=owner || authored.source.assetId!=verified.assetId || authored.source.revision!=verified.revision ||
        authoredDefinition==verified.definitions.end() || authoredDefinition->second.authoredSource!=stable->first ||
        plan.editModeSources.at(item)!=(detaching?authored:standalone)) return {};
    const auto authoredControls=!hasStoredAuthored?implicit.controlsPrefab:
        policy.authoredPrefabs.contains(authored.source.prefabId)?authored.source.prefabId:std::string{};

    bool sameInstances=true;
    before.forEachInstance([&](const Json& instance) {
        const auto* other=after.instanceDefinition(instance.at("id").get_ref<const std::string&>());
        if (!other || !sameBindingProperties(instance,*other,{"nextStableId"})) sameInstances=false;
    });
    if (!sameInstances) return {};

    ObjectId slot{},detachedParent{};
    std::vector<ObjectLink> attachedLinks,detachedLinks;
    for (const auto& link:attached.header().links) {
        if (link.child!=item) attachedLinks.push_back(link);
        else if (slot) return {};
        else slot=link.parent;
    }
    for (const auto& link:detached.header().links) {
        if (link.child!=item) detachedLinks.push_back(link);
        else if (detachedParent) return {};
        else detachedParent=link.parent;
    }
    if (!slot || slot==item || attachedLinks!=detachedLinks || plan.editModeOwners.at(slot)!=owner) return {};
    const auto registry=detail_scene::readRegistry(attached.metadataRoot());
    ObjectId detailParent{};
    if (registry.root) {
        ObjectGraph graph;
        attached.forEachObject([&](const SavedObject& object){graph.add(object.id);});
        if (!graph.assignLinks(attached.header().links)) return {};
        detailParent=detail_scene::contentAncestor(registry,graph,slot).value_or(0);
    }
    if (detachedParent!=detailParent) return {};

    const auto* oldSlot=attached.object(slot);
    const auto* newSlot=detached.object(slot);
    const auto* oldItem=attached.object(item);
    const auto* newItem=detached.object(item);
    if (!oldSlot || !newSlot || !oldSlot->custom.slot || !newSlot->custom.slot ||
        !oldSlot->componentEnabled(ComponentType::Slot) || !oldItem || !newItem || !oldItem->custom.item ||
        !oldItem->componentEnabled(ComponentType::Item) || !slotItemEditExposure(*oldItem) || !directEditExposure(*newItem)) return {};
    // Adding an exposure component could change the draft's component controls.
    if (verified.assetAuthoring && !directEditExposure(*oldItem)) return {};
    auto expectedSlot=*oldSlot;
    if (expectedSlot.custom.slot->itemSizeLink && expectedSlot.custom.slot->itemSizeLink->itemId==item)
        expectedSlot.custom.slot->itemSizeLink.reset();
    if (expectedSlot.basic.childSize && expectedSlot.basic.childSize->childId==item)
        expectedSlot.basic.childSize->childId=0;
    auto expectedItem=*oldItem;
    if (!expectedItem.basic.editExposure) expectedItem.basic.editExposure.emplace();
    expectedItem.transform=newItem->transform;
    if (!sameSavedObject(expectedSlot,*newSlot) || !sameSavedObject(expectedItem,*newItem)) return {};

    bool unchanged=true;
    attached.forEachObject([&](const SavedObject& object) {
        if (!unchanged || object.id==item || object.id==slot) return;
        const auto* existing=detached.object(object.id);
        unchanged=existing && (&object==existing || sameSavedObject(object,*existing));
    });
    if (!unchanged) return {};
    return SlotItemOriginChange{item,detaching,authored,std::move(standalone),authoredControls};
}

std::shared_ptr<const UserEditBindingPlan> projectSlotItemOriginChange(const UserEditBindingPlan& current,
    const SceneSnapshot& before,const SceneSnapshot& after,const ProbeState& candidate) try {
    const auto change=slotItemOriginChange(current,before,after);
    if (!change) return {};
    const auto& origin=change->detaching?change->standalone:change->authored;
    const auto& owner=origin.instanceId;
    auto plan=std::make_shared<UserEditBindingPlan>(current);
    // Stable-map options are separate from the generated editor-only rows.
    for (const auto& [key,binding]:current.editorBindings) {
        if (binding.objectId!=change->item || !binding.portablePrefabRow) continue;
        if (key.first!=owner || binding.instanceId!=owner) return {};
        plan->controls.erase(key);
        plan->editorBindings.erase(key);
        const auto field=plan->objectControls.find({binding.objectId,binding.field});
        if (field!=plan->objectControls.end()) {
            std::erase(field->second,key);
            if (field->second.empty()) plan->objectControls.erase(field);
        }
    }
    plan->editModeSources.at(change->item)=origin;
    const auto& controlsPrefab=change->detaching?origin.source.prefabId:change->authoredControlsPrefab;
    if (!controlsPrefab.empty()) {
        const auto& instance=*current.verifiedInstances.at(owner);
        const auto& definition=instance.definitions.at({origin.source.revision,controlsPrefab});
        const auto* definitionOwner=after.instanceDefinition(owner);
        if (!definitionOwner) return {};
        appendPortableEditorBindings(*plan,candidate,*definitionOwner,change->item,definition.controls,instance.assetAuthoring);
    }
    // Retaining the same runtime ID cannot let work admitted under its prior
    // prefab authority finish against these new rows.
    plan->token=textHash(current.token+":"+std::to_string(after.generation()));
    plan->sceneGeneration=after.generation();
    plan->locallyProjected=true;
    return plan;
} catch (...) { return {}; }
}

const char* userEditObjectBindingDifference(const SavedObject& previous,const SavedObject& current) {
    if (&previous!=&current && previous.custom.objectGroup!=current.custom.objectGroup) return "object-components";
    return retainedObjectBindingDifference(previous,current);
}

std::shared_ptr<const UserEditBindingPlan> projectPortableEditBindings(const UserEditBindingPlan& current,
    const SceneSnapshot& before,const SceneSnapshot& after,const ProbeState& candidate) try {
    if (current.sceneId!=before.header().sceneId || current.sceneId!=after.header().sceneId ||
        candidate.sceneId!=current.sceneId || candidate.generation!=after.generation() ||
        !samePortableWorkspace(before,after) || !samePortableInstances(before,after)) return {};
    if (auto slotItem=projectSlotItemOriginChange(current,before,after,candidate)) return slotItem;
    std::set<ObjectId> removed,rebound;
    std::vector<const SavedObject*> added;
    std::optional<ObjectId> changedGroup;
    bool same=true;
    before.forEachObject([&](const SavedObject& object) {
        if (!after.object(object.id)) removed.insert(object.id);
    });
    after.forEachObject([&](const SavedObject& object) {
        const auto* old=before.object(object.id);
        if (!old) added.push_back(&object);
        else if (same && old!=&object) {
            const auto oldOrigin=before.editModeEdits().objects.find(object.id);
            const auto newOrigin=after.editModeEdits().objects.find(object.id);
            if (oldOrigin!=before.editModeEdits().objects.end() && newOrigin!=after.editModeEdits().objects.end() &&
                canRebindPortablePrefab(current,*old,object,oldOrigin->second,newOrigin->second)) {
                rebound.insert(object.id);
                removed.insert(object.id);
                added.push_back(&object);
            } else if (retainedObjectBindingDifference(*old,object)) same=false;
            else if (old->custom.objectGroup!=object.custom.objectGroup) {
                if (changedGroup) same=false;
                else changedGroup=object.id;
            }
        }
    });
    if (!same || (removed.empty() && added.empty())) return {};
    const bool replacingGroup=changedGroup && !removed.empty() && !added.empty();
    std::set<ObjectId> additions;
    std::optional<ObjectId> replacementRoot,retainedItem;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    const Json* authoringScripts=nullptr;
    std::string authoringOwner;
#else
    constexpr std::string_view authoringOwner;
#endif
    if (replacingGroup || !rebound.empty()) {
        for (const auto* object:added) additions.insert(object->id);
        if (replacingGroup) {
            if (!samePortablePublicGroupReplacement(current,before,after,*changedGroup,removed,additions)) return {};
            replacementRoot=changedGroup;
        } else {
            if (rebound.size()!=1 ||
                !samePortableRootPrefabReplacement(current,before,after,*rebound.begin(),removed,additions,retainedItem)) return {};
            replacementRoot=*rebound.begin();
        }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        const auto& owner=current.editModeOwners.at(*replacementRoot);
        const auto workspace=after.metadataRoot().find(asset_script::workspaceKey);
        const auto& verified=*current.verifiedInstances.at(owner);
        if (owner==current.editorAuthoringInstance && verified.assetAuthoring &&
            workspace!=after.metadataRoot().end() && workspace->at("assetId")==verified.assetId) {
            auto replaced=removed;
            replaced.insert(additions.begin(),additions.end());
            if (retainedItem) replaced.insert(*retainedItem);
            if (std::ranges::any_of(asset_script::objectRemovalReferences(*workspace,replaced),[&](const auto& reference) {
                return reference.kind!=asset_script::ObjectRemovalReferenceKind::UserControl ||
                    !additions.contains(reference.objectId);
            })) return {};
            authoringOwner=owner;
            authoringScripts=&workspace->at("scripts");
        }
#endif
        if (!rebound.empty() && !canReplaceRetainedPrefabBindings(current,before,rebound,authoringOwner)) return {};
    } else if (before.size()==after.size()) return {};
    else if (changedGroup) {
        const bool growing=removed.empty();
        auto changed=removed;
        for (const auto* object:added) changed.insert(object->id);
        if (!samePortablePublicGroupCount(current,growing?before:after,growing?after:before,*changedGroup,changed)) return {};
    }
    const auto linksBetweenRetained=[retainedItem](const SceneSnapshot& snapshot,const SceneSnapshot& peer) {
        std::set<ObjectLink> retained;
        for (const auto& link:snapshot.header().links)
            if (link.child!=retainedItem && peer.object(link.parent) && peer.object(link.child)) retained.insert(link);
        return retained;
    };
    if (linksBetweenRetained(before,after)!=linksBetweenRetained(after,before)) return {};
    for (const auto& [id,origin]:before.editModeEdits().objects) if (!removed.contains(id)) {
        const auto found=after.editModeEdits().objects.find(id);
        if (found==after.editModeEdits().objects.end() || found->second!=origin) return {};
    }
    for (const auto& [id,origin]:after.editModeEdits().objects) if (before.object(id) && !rebound.contains(id)) {
        const auto found=before.editModeEdits().objects.find(id);
        if (found==before.editModeEdits().objects.end() || found->second!=origin) return {};
    }
    auto plan=std::make_shared<UserEditBindingPlan>(current);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    const auto& policyOwner=authoringScripts?authoringOwner:plan->editorAuthoringInstance;
    if ((authoringScripts || (!policyOwner.empty() && plan->editModePolicies.contains(policyOwner))) &&
        !projectAuthoringPrefabPolicy(*plan,before,after,policyOwner)) return {};
    std::multimap<ObjectId,Json> authoringRows;
    if (authoringScripts) {
        auto authoringControls=expandedAssetUserControls(candidate,
            Json{{"userControls",scriptOptions(*authoringScripts,"userControls")},{"assetScripts",*authoringScripts}},nullptr,&additions);
        for (auto& control:authoringControls) {
            const auto id=stateUnsigned(control.at("target").at("objectId"));
            if (additions.contains(id)) authoringRows.emplace(id,std::move(control));
        }
    }
#endif
    const auto retired=[&](const auto& entry) { return removed.contains(entry.second.objectId); };
    std::erase_if(plan->controls,retired);
    std::erase_if(plan->editorBindings,retired);
    std::erase_if(plan->objectControls,[&](const auto& entry) { return removed.contains(entry.first.first); });
    for (const auto id:removed) {
        plan->editWorkspaceMembers.erase(id);plan->editModeOwners.erase(id);
        plan->editModeSources.erase(id);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        plan->studioDraftSources.erase(id);
#endif
    }
    for (const auto* object:added) {
        const auto id=object->id;
        const auto origin=after.editModeEdits().objects.find(id);
        if (origin==after.editModeEdits().objects.end()) return {};
        const auto& [instanceId,source]=origin->second;
        const auto verified=plan->verifiedInstances.find(instanceId);
        if (verified==plan->verifiedInstances.end() || verified->second->assetId!=source.assetId) return {};
        const auto& instance=*verified->second;
        const auto definition=instance.definitions.find({source.revision,source.prefabId});
        if (definition==instance.definitions.end()) return {};
        const auto* definitionOwner=after.instanceDefinition(instanceId);
        if (!definitionOwner) return {};
        if (definition->second.authoredSource && source.revision==instance.revision) {
            const auto& elements=definitionOwner->at("elements");
            const auto mapping=elements.find(std::to_string(*definition->second.authoredSource));
            if (mapping!=elements.end() && stateUnsigned(*mapping)==id) return {};
        }
        bool validOwner=true;
        after.forEachInstance([&](const Json& declared) {
            if (declared.at("id")==instanceId) return;
            for (const auto& element:declared.at("elements"))
                if (stateUnsigned(element)==id) validOwner=false;
        });
        if (!validOwner) return {};
        plan->editWorkspaceMembers.insert(id);
        plan->editModeOwners.insert_or_assign(id,instanceId);
        plan->editModeSources.insert_or_assign(id,origin->second);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        const auto appendAuthoringRow=[&](const Json& concrete) {
            try {
                (void)appendEditorBinding(*plan,candidate,*definitionOwner,userEditStableMapping(concrete),concrete,true,false);
            } catch (const std::bad_alloc&) { throw; }
              catch (...) { /* The complete compile also omits unavailable fields. */ }
        };
        if (authoringScripts && instanceId==authoringOwner) {
            const auto [first,last]=authoringRows.equal_range(id);
            for (auto it=first;it!=last;++it) appendAuthoringRow(it->second);
        } else if (instance.assetAuthoring) {
            for (const auto& control:instance.componentTemplates)
                if (componentControlApplies(*object,control)) appendAuthoringRow(componentControlForObject(control,id));
        }
        const bool assetAuthoring=instance.assetAuthoring;
#else
        constexpr bool assetAuthoring=false;
#endif
        appendPortableEditorBindings(*plan,candidate,*definitionOwner,id,definition->second.controls,assetAuthoring);
    }
    if (replacementRoot && after.object(*replacementRoot)->custom.objectGroup &&
        !objectEditorPublicGroup(*plan,after,*replacementRoot)) return {};
    plan->sceneGeneration=after.generation();
    plan->locallyProjected=true;
    return plan;
} catch (...) { return {}; }

bool sameUserEditBindingAuthority(const UserEditBindingPlan& left,const UserEditBindingPlan& right) {
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    if (left.editorAuthoringInstance!=right.editorAuthoringInstance || left.studioDraftSources!=right.studioDraftSources)
        return false;
#endif
    if (left.sceneId!=right.sceneId || left.verifiedInstances.size()!=right.verifiedInstances.size() ||
        left.editModePolicies.size()!=right.editModePolicies.size() ||
        left.editWorkspaceMembers!=right.editWorkspaceMembers || left.editModeSources!=right.editModeSources ||
        left.editModeOwners!=right.editModeOwners ||
        left.editorComponentsByInstance!=right.editorComponentsByInstance || left.controls!=right.controls ||
        left.editorBindings!=right.editorBindings || left.objectControls!=right.objectControls) return false;
    for (const auto& [id,verified]:left.verifiedInstances) {
        const auto found=right.verifiedInstances.find(id);
        if (found==right.verifiedInstances.end() || verified->assetId!=found->second->assetId ||
            verified->revision!=found->second->revision || verified->packageHash!=found->second->packageHash ||
            verified->packageContractHash!=found->second->packageContractHash ||
            verified->packageRoot!=found->second->packageRoot ||
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            verified->assetAuthoring!=found->second->assetAuthoring ||
#endif
            verified->prefabEditorLayouts!=found->second->prefabEditorLayouts ||
            verified->authoredDefinitions!=found->second->authoredDefinitions ||
            verified->componentTemplates!=found->second->componentTemplates) return false;
    }
    for (const auto& [id,policy]:left.editModePolicies) {
        const auto found=right.editModePolicies.find(id);
        // The exact package also supplies recipes, source definitions and resources.
        if (!left.verifiedInstances.contains(id) || found==right.editModePolicies.end() ||
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            policy->creationScript!=found->second->creationScript ||
#endif
            policy->anchors!=found->second->anchors ||
            policy->runtimeObjects!=found->second->runtimeObjects ||
            !std::ranges::equal(policy->detailTooltips,found->second->detailTooltips,[](const auto& a,const auto& b) {
                return a.first==b.first && a.second.display==b.second.display && a.second.text==b.second.text;
            }) ||
            policy->menuPrefabDependencies!=found->second->menuPrefabDependencies) return false;
    }
    return true;
}
