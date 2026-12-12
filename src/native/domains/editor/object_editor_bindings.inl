// Included by asset_library.cpp in namespace hud, after the scalar evaluator.
namespace {
bool externalLaunchUrl(std::wstring_view path) {
    const auto startsWith=[path](std::wstring_view prefix) {
        return path.size()>=prefix.size() && std::equal(prefix.begin(),prefix.end(),path.begin(),[](wchar_t expected,wchar_t actual) {
            if (actual>=L'A' && actual<=L'Z') actual=static_cast<wchar_t>(actual+(L'a'-L'A'));
            return expected==actual;
        });
    };
    const std::size_t start=startsWith(L"https://")?8:startsWith(L"http://")?7:0;
    return start && path.size()>start && path[start]!=L'/' && path[start]!=L'?' &&
        path[start]!=L'#' && path[start]!=L':' &&
        std::none_of(path.begin(),path.end(),[](wchar_t c){ return c<=L' ' || c==0x7f; });
}
}

LaunchAction externalLaunchTargetAction(const nlohmann::json& input) {
    if (!input.is_object() || !input.contains("type") || !input.contains("path")) throw E_INVALIDARG;
    for (const auto& entry:input.items())
        if (entry.key()!="type" && entry.key()!="path" && entry.key()!="shellId") throw E_INVALIDARG;
    const auto kind=input.at("type").get<std::string>();
    const auto path=input.at("path").get<std::string>();
    if (path.size()>stateLimits::stringUnits*2 || path.find('\0')!=path.npos) throw E_INVALIDARG;
    LaunchAction action; action.path=wide(path);
    if (action.path.empty() || action.path.size()>stateLimits::stringUnits || !validTextString(action.path)) throw E_INVALIDARG;
    if (kind=="application") {
        action.type=LaunchType::Application;
        if (!input.contains("shellId") || !input["shellId"].is_array() ||
            input["shellId"].size()>stateLimits::pidlBytes) throw E_INVALIDARG;
        for (const auto& byte:input["shellId"]) {
            if ((!byte.is_number_integer() && !byte.is_number_unsigned()) || byte.get<std::int64_t>()<0 ||
                byte.get<std::uint64_t>()>255) throw E_INVALIDARG;
            action.shellId.push_back(byte.get<unsigned char>());
        }
        if (!validLaunchPidl(action.shellId)) throw E_INVALIDARG;
    } else {
        if (input.contains("shellId")) throw E_INVALIDARG;
        if (kind=="file" || kind=="folder") {
            action.type=kind=="file"?LaunchType::File:LaunchType::Folder;
            if (!pathValue(path).is_absolute()) throw E_INVALIDARG;
        } else if (kind=="url") {
            action.type=LaunchType::Text;
            if (!externalLaunchUrl(action.path)) throw E_INVALIDARG;
        } else throw E_INVALIDARG;
    }
    if (!validClickAction(action) || isObjectAction(action)) throw E_INVALIDARG;
    return action;
}

nlohmann::json externalLaunchTargetValue(const LaunchAction& action) {
    auto value=externalLaunchTargetSnapshotValue(action);
    (void)externalLaunchTargetAction(value);
    return value;
}

nlohmann::json externalLaunchTargetSnapshotValue(const LaunchAction& action) {
    if (userEditUnsetLaunchTarget(action)) return nullptr;
    if (isObjectActionPath(action.path)) throw E_INVALIDARG;
    const char* type=nullptr;
    switch (action.type) {
    case LaunchType::File:type="file";break;
    case LaunchType::Folder:type="folder";break;
    case LaunchType::Application:type="application";break;
    case LaunchType::Text:
        // Text also carries private command strings. Only a URL has a public type.
        if (!externalLaunchUrl(action.path)) throw E_INVALIDARG;
        type="url";break;
    default:throw E_INVALIDARG;
    }
    nlohmann::json value={{"type",type},{"path",narrow(action.path)}};
    if (action.type==LaunchType::Application) value["shellId"]=action.shellId;
    return value;
}

bool userEditObjectExposed(const UserEditBindingPlan& plan,const SavedObject& object) {
    return directEditExposure(object) && plan.editWorkspaceMembers.contains(object.id);
}

bool userEditObjectExposed(const UserEditBindingPlan& plan,const SceneObject& object) {
    return directEditExposure(object) && plan.editWorkspaceMembers.contains(object.id);
}

const UserEditBindingPlan::EditorComponentKeys& UserEditBindingPlan::editorComponentsFor(ObjectId id) const {
    static const EditorComponentKeys empty;
    if (!editWorkspaceMembers.contains(id)) return empty;
    const auto owner=editModeOwners.find(id);
    const auto& instance=owner==editModeOwners.end()?editorAuthoringInstance:owner->second;
    const auto types=editorComponentsByInstance.find(instance);
    return types==editorComponentsByInstance.end()?empty:types->second;
}

namespace {
bool objectEditorStandaloneItem(const SceneSnapshot& snapshot,ObjectId id) {
    const auto* object=snapshot.object(id);
    if (!object || !object->custom.item || !object->componentEnabled(ComponentType::Item) ||
        object->custom.slot || !directEditExposure(*object)) return false;
    const auto& links=snapshot.header().links;
    const auto link=std::ranges::find(links,id,&ObjectLink::child);
    if (link==links.end()) return true;
    const auto* parent=snapshot.object(link->parent);
    return parent && (!parent->custom.slot || !parent->componentEnabled(ComponentType::Slot));
}
}

const nlohmann::json* UserEditBindingPlan::editorLayoutFor(const SceneSnapshot& snapshot,ObjectId id,bool requireEditor) const {
    if (sceneId!=snapshot.header().sceneId) return nullptr;
    const auto origin=editModeSources.find(id);
    if (origin==editModeSources.end()) return nullptr;
    const auto verified=verifiedInstances.find(origin->second.instanceId);
    if (verified==verifiedInstances.end()) return nullptr;
    const auto& instance=*verified->second;
    const auto& prefab=origin->second.source;
    // A current package can retain an older prefab for replay without owning its layout.
    if (instance.assetId!=prefab.assetId || instance.revision!=prefab.revision) return nullptr;
    const auto policy=editModePolicies.find(origin->second.instanceId);
    const auto recipeId=policy==editModePolicies.end()?std::string_view(prefab.prefabId):
        policy->second->prefabPresentationFor(prefab.prefabId);
    auto declared=instance.prefabEditorLayouts.find(prefab.prefabId);
    if (declared==instance.prefabEditorLayouts.end()) declared=instance.prefabEditorLayouts.find(recipeId);
    if (declared==instance.prefabEditorLayouts.end()) return nullptr;
    if (!requireEditor) return &*declared;
    const auto editor=declared->find("editor");
    return editor!=declared->end() && editor->is_array() && !editor->empty()?&*declared:nullptr;
}

namespace {
template<class Parent>
std::map<ObjectId,ObjectId> linkedObjectEditorSlots(const SceneSnapshot& snapshot,ObjectId groupId,const Parent& parent) {
    const auto* group=snapshot.object(groupId);
    if (!group || !group->custom.objectGroup || !group->custom.slotPresentation ||
        !group->componentEnabled(ComponentType::ObjectGroup) || !group->componentEnabled(ComponentType::SlotPresentation) ||
        !group->custom.slotPresentation->valid() || !group->custom.slotPresentation->sourceEnabled ||
        !group->custom.slotPresentation->sourceGroupId ||
        *group->custom.slotPresentation->sourceGroupId==groupId) return {};
    const auto sourceGroupId=*group->custom.slotPresentation->sourceGroupId;
    const auto* source=snapshot.object(sourceGroupId);
    if (!source || !source->custom.objectGroup || !source->componentEnabled(ComponentType::ObjectGroup)) return {};
    std::map<ObjectId,ObjectId> linked;
    for (const auto& [cell,displayId]:group->custom.objectGroup->cells) {
        const auto found=source->custom.objectGroup->cells.find(cell);
        if (found==source->custom.objectGroup->cells.end() || parent(displayId)!=groupId ||
            parent(found->second)!=sourceGroupId) return {};
        const auto* display=snapshot.object(displayId),*origin=snapshot.object(found->second);
        if (!display || !origin || !hasComponent(*display,ComponentType::Slot) ||
            !hasComponent(*origin,ComponentType::Slot) || !display->componentEnabled(ComponentType::Slot) ||
            !origin->componentEnabled(ComponentType::Slot)) return {};
        linked.emplace(displayId,found->second);
    }
    return linked;
}
}

ObjectId objectEditorContentSlot(const SceneSnapshot& snapshot,ObjectId slotId) {
    const auto* slot=snapshot.object(slotId);
    if (!slot || !hasComponent(*slot,ComponentType::Slot) || !slot->componentEnabled(ComponentType::Slot)) return slotId;
    const auto parent=[&](ObjectId child)->std::optional<ObjectId> {
        for (const auto& link:snapshot.header().links) if (link.child==child) return link.parent;
        return {};
    };
    const auto groupId=parent(slotId);
    if (!groupId) return slotId;
    const auto links=linkedObjectEditorSlots(snapshot,*groupId,parent);
    const auto linked=links.find(slotId);
    return linked==links.end()?slotId:linked->second;
}

std::optional<ObjectId> objectEditorSlotItem(const SceneSnapshot& snapshot,ObjectId contentSlotId) {
    const auto* slot=snapshot.object(contentSlotId);
    if (!slot || !hasComponent(*slot,ComponentType::Slot) || !slot->componentEnabled(ComponentType::Slot)) return {};
    for (const auto& link:snapshot.header().links) if (link.parent==contentSlotId) {
        const auto* child=snapshot.object(link.child);
        if (child && hasComponent(*child,ComponentType::Item) && child->componentEnabled(ComponentType::Item))
            return link.child;
    }
    return {};
}

bool objectEditorItemAllowed(const UserEditBindingPlan& plan,const SavedObject& item) {
    return plan.editWorkspaceMembers.contains(item.id) && slotItemEditExposure(item);
}

bool objectEditorScopedChild(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,const SavedObject& item) {
    if (!item.custom.item || !item.componentEnabled(ComponentType::Item) || selectsDirectSlotItem(item)) return false;
    const auto& links=snapshot.header().links;
    const auto parent=std::ranges::find(links,item.id,&ObjectLink::child);
    if (parent==links.end() || !objectEditorUsesSlot(plan,snapshot,parent->parent)) return false;
    const auto* slot=snapshot.object(parent->parent);
    return slot && slot->custom.slot && slot->componentEnabled(ComponentType::Slot);
}

namespace {
bool objectEditorVerifiedPrefab(const UserEditBindingPlan& plan,const edit_mode::ObjectOrigin& origin,
    const edit_mode::InstancePolicy& policy) {
    if (origin.source.assetId!=policy.assetId) return false;
    if (origin.source.revision==policy.revision) return true;
    const auto instance=plan.verifiedInstances.find(origin.instanceId);
    return instance!=plan.verifiedInstances.end() && instance->second &&
        instance->second->definitions.contains({origin.source.revision,origin.source.prefabId});
}
}

const edit_mode::PrefabDefinition* UserEditBindingPlan::editorPrefabFor(ObjectId id) const {
    const auto origin=editModeSources.find(id);
    if (origin==editModeSources.end()) return nullptr;
    const auto owner=editModePolicies.find(origin->second.instanceId);
    if (owner==editModePolicies.end() || !owner->second ||
        !objectEditorVerifiedPrefab(*this,origin->second,*owner->second)) return nullptr;
    const auto& policy=*owner->second;
    const auto& prefabs=policy.declaration.prefabs;
    const auto recipe=std::ranges::find(prefabs,policy.prefabPresentationFor(origin->second.source.prefabId),&edit_mode::PrefabDefinition::id);
    return recipe==prefabs.end()?nullptr:&*recipe;
}

std::optional<ObjectEditorPublicGroup> objectEditorPublicGroup(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,ObjectId id) {
    const auto* root=snapshot.object(id);
    if (!root || plan.sceneId!=snapshot.header().sceneId || !userEditObjectExposed(plan,*root) ||
        !root->custom.objectGroup || !root->custom.objectGroup->publicPrefab || !root->custom.objectGroup->hoverLayout ||
        !root->componentEnabled(ComponentType::ObjectGroup)) return {};
    const auto origin=plan.editModeSources.find(id);
    if (origin==plan.editModeSources.end()) return {};
    const auto owner=plan.editModePolicies.find(origin->second.instanceId);
    if (owner==plan.editModePolicies.end() || !owner->second) return {};
    const auto& policy=*owner->second;
    const auto* recipe=plan.editorPrefabFor(id);
    if (!recipe || !recipe->objectGroup) return {};
    const auto& group=*root->custom.objectGroup;
    const auto& ids=recipe->objectGroup->prefabs;
    if (std::ranges::find(ids,group.publicPrefab->prefabId)==ids.end()) return {};
    const auto member=plan.editModeSources.find(group.templateId);
    const auto* defaults=snapshot.object(group.templateId);
    if (!defaults || defaults->transform.active || defaults->custom.objectGroup || !userEditObjectExposed(plan,*defaults) ||
        member==plan.editModeSources.end() || member->second.instanceId!=origin->second.instanceId ||
        !objectEditorVerifiedPrefab(plan,member->second,policy) ||
        policy.prefabFor(member->second.source.prefabId)!=group.publicPrefab->prefabId) return {};
    return ObjectEditorPublicGroup{&group,&policy,recipe};
}

// Existing plain placements could expose checked fields without recording the
// authored root and template origins. Supply them only to an admitted count candidate.
std::map<ObjectId,edit_mode::ObjectOrigin> objectEditorVerifiedGroupOriginAdditions(
    const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,ObjectId root) {
    const auto group=objectEditorPublicGroup(plan,snapshot,root);
    if (!group) throw E_ACCESSDENIED;
    const auto templateId=group->group->templateId;
    const auto& saved=snapshot.editModeEdits();
    if (saved.objects.contains(root) && saved.objects.contains(templateId)) return {};

    const auto& owner=plan.editModeSources.at(root).instanceId;
    const auto* claim=snapshot.instanceDefinition(owner);
    const auto bound=plan.verifiedInstances.find(owner);
    if (group->group->fixedCells || !plan.editorAuthoringInstance.empty() || !claim ||
        bound==plan.verifiedInstances.end() || !bound->second) throw E_ACCESSDENIED;
    const auto& verified=*bound->second;
    if (verified.assetAuthoring || verified.packageRoot.empty() || !isPrefabDigest(verified.packageHash) ||
        claim->at("assetId")!=verified.assetId || claim->at("hash")!=verified.packageHash ||
        revisionField(*claim,"revision")!=verified.revision ||
        textHash(content::toJson(contentContract(*claim)).dump())!=verified.packageContractHash ||
        std::ranges::find(snapshot.header().links,ObjectLink{root,templateId})==snapshot.header().links.end())
        throw E_ACCESSDENIED;

    std::map<ObjectId,edit_mode::ObjectOrigin> additions;
    for (const auto id:{root,templateId}) {
        const auto entry=plan.editModeSources.find(id);
        const auto ownerEntry=plan.editModeOwners.find(id);
        if (entry==plan.editModeSources.end() || ownerEntry==plan.editModeOwners.end() || ownerEntry->second!=owner ||
            plan.studioDraftSources.contains(id)) throw E_ACCESSDENIED;
        const auto& origin=entry->second;
        if (origin.instanceId!=owner || origin.source.assetId!=verified.assetId ||
            origin.source.revision!=verified.revision) throw E_ACCESSDENIED;
        std::optional<ObjectId> stableId;
        snapshot.forEachInstance([&](const auto& instance) {
            for (const auto& [stable,runtime]:instance.at("elements").items()) if (stateUnsigned(runtime)==id) {
                if (stableId || instance.at("id")!=owner) throw E_ACCESSDENIED;
                stableId=stateUnsigned(Json(stable));
            }
        });
        if (!stableId) throw E_ACCESSDENIED;
        const auto authored=verified.authoredDefinitions.find(*stableId);
        const auto definition=verified.definitions.find({origin.source.revision,origin.source.prefabId});
        if (authored==verified.authoredDefinitions.end() || authored->second.sourcePrefab!=origin.source.prefabId ||
            definition==verified.definitions.end() || definition->second.authoredSource!=stableId) throw E_ACCESSDENIED;
        const auto existing=saved.objects.find(id);
        if (existing==saved.objects.end()) additions.emplace(id,origin);
        else if (existing->second!=origin) throw E_ACCESSDENIED;
    }
    return additions;
}

bool objectEditorPublicGroupDefaultTarget(const SceneSnapshot& snapshot,ObjectId templateId,ObjectId targetId) {
    if (targetId==templateId) return true;
    const auto* target=snapshot.object(targetId);
    return target && target->custom.item && std::ranges::find(snapshot.header().links,
        ObjectLink{templateId,targetId})!=snapshot.header().links.end();
}

bool objectEditorUsesSlot(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,ObjectId id) {
    if (plan.usesSlotEditor(id)) return true;
    const auto origin=plan.editModeSources.find(id);
    if (origin==plan.editModeSources.end() || origin->second.source.prefabId!="bubble-slot") return false;
    const auto& links=snapshot.header().links;
    const auto parent=std::ranges::find(links,id,&ObjectLink::child);
    if (parent==links.end()) return false;
    const auto context=objectEditorPublicGroup(plan,snapshot,parent->parent);
    if (!context || context->group->publicPrefab->prefabId!="bubble-slot" ||
        !objectEditorVerifiedPrefab(plan,origin->second,*context->policy)) return false;
    const auto rootOrigin=plan.editModeSources.find(parent->parent);
    if (rootOrigin==plan.editModeSources.end() || origin->second.instanceId!=rootOrigin->second.instanceId) return false;
    return context->group->templateId==id || std::ranges::any_of(context->group->cells,[&](const auto& cell) {
        return cell.second==id;
    });
}

namespace {
bool objectEditorManagedPublicCell(const SceneSnapshot& snapshot,std::optional<ObjectId> parent,ObjectId id) {
    const auto* root=parent?snapshot.object(*parent):nullptr;
    if (!root || !root->custom.objectGroup || !root->custom.objectGroup->hasAuthoredCells() ||
        !root->componentEnabled(ComponentType::ObjectGroup)) return false;
    const auto& cells=root->custom.objectGroup->cells;
    const auto* object=snapshot.object(id);
    if (object && object->custom.slot && object->custom.slot->cell) {
        const auto cell=cells.find(*object->custom.slot->cell);
        return cell!=cells.end() && cell->second==id;
    }
    return std::ranges::any_of(cells,[&](const auto& cell) {return cell.second==id;});
}

bool objectEditorLayoutGroupHasField(std::string_view group,std::string_view field) {
    if (group=="transform.position") return field=="object.x" || field=="object.y";
    if (group=="transform.size") return field=="object.width" || field=="object.height" ||
        field=="object.imageSizePercent" || field=="object.sizeRatio";
    if (group=="item.launch") return field=="item.name" || field=="click.target";
    const bool adjustment=std::ranges::find(editor_layouts::adjustmentFields,field)!=editor_layouts::adjustmentFields.end();
    if (group=="image.adjustment") return adjustment;
    return group=="image.basic" && field.starts_with("image.") && !adjustment && field!=imageNineSliceBorderDensityField;
}

bool objectEditorHiddenEntries(const nlohmann::json& entries,std::string_view field,std::string_view target,
    bool parentHidden=false) {
    for (const auto& entry:entries) {
        const bool hidden=parentHidden || entry.value("hidden",false);
        if (hidden && entry.value("target",std::string{})==target &&
            (entry.value("field",std::string{})==field ||
                objectEditorLayoutGroupHasField(entry.value("group",std::string{}),field) ||
                (field=="image.path" && entry.value("action",std::string{})=="image.preview"))) return true;
        for (const auto* container:{"row","transform"}) {
            const auto nested=entry.find(container);
            if (nested!=entry.end() && objectEditorHiddenEntries(*nested,field,target,hidden)) return true;
        }
    }
    return false;
}

bool objectEditorLayoutHidesField(const nlohmann::json& layout,std::string_view field,std::string_view target) {
    const auto editor=layout.find("editor");
    if (editor!=layout.end() && std::ranges::any_of(*editor,[&](const auto& section) {
        return objectEditorHiddenEntries(section.at("items"),field,target);
    })) return true;
    const auto adjustment=layout.find("imageAdjustment");
    return adjustment!=layout.end() &&
        std::ranges::find(editor_layouts::adjustmentFields,field)!=editor_layouts::adjustmentFields.end() &&
        std::ranges::any_of(*adjustment,[&](const auto& section) {
            return objectEditorHiddenEntries(section.at("items"),field,{});
        });
}
}

bool objectEditorFieldHidden(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,ObjectId layoutId,
    std::string_view field,std::string_view target) {
    const auto* layout=plan.editorLayoutFor(snapshot,layoutId,false);
    return layout && objectEditorLayoutHidesField(*layout,field,target);
}

ObjectEditorSelection resolveObjectEditorSelection(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& ids,bool groupMembers) {
    ObjectEditorSelection resolved;
    if (ids.empty() || plan.sceneId!=snapshot.header().sceneId) return resolved;
    const auto canEdit=[&](ObjectId id) {
        const auto* object=snapshot.object(id);
        return object && userEditObjectExposed(plan,*object);
    };
    if (!std::ranges::all_of(ids,canEdit)) return resolved;
    resolved.allGroups=ids.size()>1 && std::ranges::all_of(ids,[&](ObjectId id) {
        const auto group=objectEditorPublicGroup(plan,snapshot,id);
        return group && !group->group->fixedCells;
    });
    if (resolved.allGroups && !groupMembers) {
        resolved.displayIds=ids;
        resolved.valid=true;
        return resolved;
    }
    if (groupMembers && !resolved.allGroups) return {};
    const bool usesRelatedTargets=groupMembers || std::ranges::any_of(ids,[&](ObjectId id) {
        const auto& object=*snapshot.object(id);
        return (object.custom.slot && object.componentEnabled(ComponentType::Slot)) ||
            (object.custom.item && object.componentEnabled(ComponentType::Item));
    });
    std::map<ObjectId,ObjectId> parents;
    for (const auto& link:snapshot.header().links)
        if (usesRelatedTargets || ids.contains(link.child)) parents.emplace(link.child,link.parent);
    const auto parent=[&](ObjectId child)->std::optional<ObjectId> {
        const auto found=parents.find(child);
        return found==parents.end()?std::nullopt:std::optional(found->second);
    };
    if (groupMembers) {
        for (const auto root:ids) {
            const auto& group=*snapshot.object(root)->custom.objectGroup;
            for (const auto& [_,cell]:group.cells) {
                const auto* object=snapshot.object(cell);
                if (!object || cell==group.templateId || parent(cell)!=root) return {};
                if (userEditObjectExposed(plan,*object)) resolved.displayIds.insert(cell);
            }
        }
    } else {
        for (const auto id:ids) {
            const auto& object=*snapshot.object(id);
            const auto slot=ids.size()>1 && object.custom.item && object.componentEnabled(ComponentType::Item)?
                parent(id):std::nullopt;
            const auto* slotObject=slot?snapshot.object(*slot):nullptr;
            if (slotObject && slotObject->custom.slot && slotObject->componentEnabled(ComponentType::Slot) &&
                objectEditorManagedPublicCell(snapshot,parent(*slot),*slot) && objectEditorUsesSlot(plan,snapshot,*slot)) {
                if (!canEdit(*slot)) return {};
                resolved.displayIds.insert(*slot);
            } else {
                if (objectEditorScopedChild(plan,snapshot,object)) return {};
                resolved.displayIds.insert(id);
            }
        }
    }
    if (resolved.displayIds.empty()) return {};

    std::set<ObjectId> checkedGroups;
    std::map<ObjectId,ObjectId> linkedSlots;
    std::set<ObjectId> contentIds;
    for (const auto id:resolved.displayIds) {
        const auto& object=*snapshot.object(id);
        const auto group=parent(id);
        resolved.publicCells|=objectEditorManagedPublicCell(snapshot,group,id);
        if (!object.custom.slot || !object.componentEnabled(ComponentType::Slot)) continue;
        if (objectEditorUsesSlot(plan,snapshot,id)) resolved.slotIds.insert(id);
        if (group && checkedGroups.insert(*group).second)
            linkedSlots.merge(linkedObjectEditorSlots(snapshot,*group,parent));
        const auto link=linkedSlots.find(id);
        const auto contentId=link==linkedSlots.end()?id:link->second;
        resolved.slotContents[id].slot=contentId;
        contentIds.insert(contentId);
    }
    std::map<ObjectId,std::optional<ObjectId>> occupants;
    if (!contentIds.empty()) for (const auto& link:snapshot.header().links) {
        if (!contentIds.contains(link.parent)) continue;
        const auto* child=snapshot.object(link.child);
        if (!child || !child->custom.item) continue;
        auto& occupant=occupants[link.parent];
        if (child->componentEnabled(ComponentType::Item) && !occupant) occupant=child->id;
    }
    for (auto& [id,content]:resolved.slotContents) {
        if (const auto found=occupants.find(content.slot);found!=occupants.end()) {
            content.item=found->second;
            content.occupied=true;
        }
        if (content.item) {
            const auto* child=snapshot.object(*content.item);
            content.itemEditable=child && canEdit(content.slot) && objectEditorItemAllowed(plan,*child);
            resolved.itemIds.insert(*content.item);
            resolved.itemSlotIds.insert(id);
        }
        if (content.occupied && !content.itemEditable) resolved.itemsEditable=false;
    }
    resolved.scopedSlots=resolved.slotIds.size()==resolved.displayIds.size();
    resolved.valid=true;
    return resolved;
}

namespace {
struct ObjectEditorFieldQuery {
    std::string_view field,target;
};

nlohmann::json projectObjectEditor(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& selection,bool groupMembers,const ObjectEditorFieldQuery* query=nullptr) {
    using Json=nlohmann::json;
    const bool common=groupMembers || selection.size()>1;
    Json result={{"rows",Json::array()},{"emptyView",""},{"selectionCount",selection.size()},{"itemIds",Json::array()},
        {"canReorder",false},{"orderAvailable",false},{"editGroupId",nullptr},{"mode",common?"common":"single"}};
    if (selection.empty()) return result;
    const auto resolved=resolveObjectEditorSelection(plan,snapshot,selection,groupMembers);
    if (!resolved.valid) {
        result["emptyView"]="readOnly";
        return result;
    }
    const auto& ids=resolved.displayIds;
    if (groupMembers) result["selectionCount"]=ids.size();
    if (resolved.allGroups && !groupMembers) return result;
    const auto* selected=!common?snapshot.object(*ids.begin()):nullptr;
    if (selected && selected->custom.objectGroup && selected->custom.objectGroup->fixedCells) return result;
    if (selected && selected->custom.objectGroup && selected->custom.objectGroup->publicPrefab) {
        const auto context=objectEditorPublicGroup(plan,snapshot,selected->id);
        if (!context) {
            result["emptyView"]="readOnly";
            return result;
        }
        const auto& group=*context->group;
        auto model=projectObjectEditor(plan,snapshot,{group.templateId},false,query);
        if (query) return model;
        model.erase("componentTargetId");
        model["canReorder"]=model["orderAvailable"]=false;
        model["objectGroupPrefab"]={{"prefabId",group.publicPrefab->prefabId},{"options",Json::array()}};
        auto& rows=model["rows"];
        const auto appendNumber=[&](std::string_view field,Json value,bool count=false) {
            Json row={{"field",field},{"group","objectGroup"},{"kind","number"},{"value",std::move(value)},
                {"mixed",false},{"targets",Json::array()},{"disabled",false},{"step",1},{"integer",true}};
            if (count) {
                row["min"]=1;
                row["max"]=stateLimits::objects;
                row["groupCountPreview"]=true;
            }
            rows.push_back(std::move(row));
        };
        appendNumber("objectGroup.countX",group.countX,true);
        appendNumber("objectGroup.countY",group.countY,true);
        appendNumber("objectGroup.spaceX",group.spaceX);
        appendNumber("objectGroup.spaceY",group.spaceY);
        return model;
    }
    const bool publicCells=resolved.publicCells;
    const auto& groups=snapshot.editModeEdits().groups;
    const auto& groupIndex=snapshot.editGroupIndex();
    const auto units=edit_mode::selectedEditUnits(groups,groupIndex,ids);
    const auto* editGroup=units.size()==1?std::get_if<edit_mode::EditGroupId>(&*units.begin()):nullptr;
    if (editGroup) result["editGroupId"]=*editGroup;
    const bool hasGroupMember=std::ranges::any_of(ids,[&](ObjectId id) {
        if (groupIndex.parent(id)) return true;
        return std::ranges::any_of(snapshot.header().links,[&](const ObjectLink& link) {
            if (link.child!=id || !groupIndex.parent(link.parent)) return false;
            const auto* object=snapshot.object(id);
            const auto* parent=snapshot.object(link.parent);
            return object && object->custom.item && object->componentEnabled(ComponentType::Item) &&
                parent && parent->custom.slot && parent->componentEnabled(ComponentType::Slot);
        });
    });
    const bool groupedCommon=common && (hasGroupMember || publicCells || groupMembers);
    result["groupedCommon"]=groupedCommon;
    std::set<ObjectId> effectiveIds;
    const bool scoped=resolved.scopedSlots;
    if (scoped) result["slotEditor"]=true;
    for (const auto id:ids) {
        const auto slot=resolved.slotContents.find(id);
        if (slot!=resolved.slotContents.end()) {
            const auto& content=slot->second;
            result["itemIds"].push_back(content.item?Json(stateWireUnsigned(*content.item)):Json(nullptr));
            if (!common) {
                const auto* contentObject=snapshot.object(content.slot);
                result["slotId"]=stateWireUnsigned(id);
                result["contentSlotId"]=stateWireUnsigned(content.slot);
                result["itemId"]=content.item?Json(stateWireUnsigned(*content.item)):Json(nullptr);
                result["slotEmpty"]=!content.occupied;
                result["canCreateItem"]=!content.occupied && contentObject && userEditObjectExposed(plan,*contentObject);
                if (!content.occupied) result["emptyView"]="slot";
            }
            effectiveIds.insert(!common && content.itemEditable?*content.item:id);
        } else {
            result["itemIds"].push_back(nullptr);
            effectiveIds.insert(id);
        }
    }
    if (!common) result["componentTargetId"]=stateWireUnsigned(*effectiveIds.begin());
    result["canReorder"]=result["orderAvailable"]=!groupMembers && !publicCells && (!hasGroupMember || common);
    if (resolved.slotContents.size()==ids.size() && !groupedCommon) result["customEditor"]="slot-item";
    else if (selected && objectEditorStandaloneItem(snapshot,selected->id)) result["customEditor"]="launch-object";
    const bool imagePrefab=std::ranges::any_of(ids,[&](ObjectId id) {
        const auto* prefab=plan.editorPrefabFor(id);
        return prefab && prefab->id=="image-object";
    });
    std::optional<Json> detailSceneNames;
    const auto launchSceneNames=[&]() -> const Json& {
        if (!detailSceneNames) {
            detailSceneNames=Json::array();
            const auto registry=detail_scene::readRegistry(snapshot);
            for (const auto& name:detail_scene::orderedNames(registry,snapshot))
                detailSceneNames->push_back(narrow(name));
        }
        return *detailSceneNames;
    };
    const auto appendRows=[&](const std::set<ObjectId>& effectiveIds,std::string_view target) {
      if (effectiveIds.empty() || (query && query->target!=target)) return;
      std::map<std::string_view,std::map<ObjectId,std::vector<const UserEditBinding*>>> fields;
      for (const auto& [_,binding]:plan.editorBindings) {
          const std::string_view field=binding.field;
          if ((query && query->field!=field) || !effectiveIds.contains(binding.objectId)) continue;
          if (target=="slot" && field!="image.path") continue;
          if (field=="click.target") {
              const auto* object=snapshot.object(binding.objectId);
              if (imagePrefab || (object && object->custom.slot)) continue;
          }
          if (field=="object.orderInLayer" || field=="orderInLayer") continue; // Managed ordering uses intent actions.
          if (publicCells && (field=="leftClickAllowed" || field=="rightClickAllowed" || field=="dragAllowed" ||
              field=="dragEnabled" || field=="active")) continue;
          if (hasGroupMember && (field=="x" || field=="y" || field=="position" || field=="sortingLayer" ||
              field=="monitorId" || field=="behindDesktopIcons" || field=="leftClickAllowed")) continue;
          fields[field][binding.objectId].push_back(&binding);
      }
      std::set<const Json*> layouts;
      if (common && !fields.empty()) for (const auto id:target=="item"?resolved.itemSlotIds:ids)
          if (const auto* layout=plan.editorLayoutFor(snapshot,id,false)) layouts.insert(layout);
      for (const auto& [field,byObject]:fields) try {
        if (byObject.size()!=effectiveIds.size()) continue;
        if (std::ranges::any_of(layouts,[&](const Json* layout) {
            return objectEditorLayoutHidesField(*layout,field,target);
        })) continue;
        std::vector<const UserEditBinding*> bindings;
        for (const auto& [_,entries]:byObject) bindings.insert(bindings.end(),entries.begin(),entries.end());
        const auto& firstDeclaration=bindings.front()->declaration;
        if (common && std::ranges::any_of(bindings,[&](const UserEditBinding* binding) {
            return !binding->editable || binding->declaration.at("kind")!=firstDeclaration.at("kind") ||
                binding->declaration.value("options",Json())!=firstDeclaration.value("options",Json());
        })) continue;
        if (groupedCommon && edit_mode::detail::sharedImageField(field)) {
            std::set<std::wstring> paths;
            for (const auto id:effectiveIds) {
                const auto* object=snapshot.object(id);
                if (object && object->basic.image && !object->basic.image->path.empty())
                    paths.insert(imageVisualIdentity(object->basic.image->path));
            }
            bool outside=false;
            snapshot.forEachObject([&](const SavedObject& object) {
                if (!effectiveIds.contains(object.id) && object.basic.image && !object.basic.image->path.empty() &&
                    paths.contains(imageVisualIdentity(object.basic.image->path))) outside=true;
            });
            if (outside) continue;
        }
        std::string group;
        if (field.starts_with("image.")) group="image";
        else if (field.starts_with("item.") || field.starts_with("click.")) group="item";
        else if (field.starts_with("text.")) group="text";
        else if (field.starts_with("rectangle.")) group="rectangle";
        else {
            group=firstDeclaration.value("group",std::string{});
            if (group.rfind("object-editor/",0)==0) group=group.substr(14);
            if (group.empty()) group="general";
        }
        Json row={{"field",field},{"group",group},{"kind",firstDeclaration.at("kind")},
            {"label",firstDeclaration.value("label",std::string(field))},{"order",firstDeclaration.value("order",0)},
            {"value",nullptr},{"mixed",false},{"targets",Json::array()},{"disabled",false},{"reason",""}};
        if (field=="updateMs") row["integer"]=true;
        if (!target.empty()) row["target"]=target;
        if (firstDeclaration.contains("options")) row["options"]=firstDeclaration.at("options");
        bool first=true;
        Json value;
        bool portableLaunchOnly=false;
        std::optional<double> minimum,maximum,step;
        if (field=="text.fontSize") maximum=4096;
        if (field=="rectangle.opacity") {minimum=0;maximum=1;}
        for (const auto* binding:bindings) {
            Json current;
            current=userEditBindingValue(*binding,snapshot,&plan);
            if (field=="click.target") portableLaunchOnly|=binding->packAuthoring;
            if (first) {value=current;first=false;}
            else if (current!=value) row["mixed"]=true;
            row["targets"].push_back({{"instanceId",binding->instanceId},{"controlId",binding->controlId}});
            if (!binding->editable) {row["disabled"]=true;row["reason"]=binding->reason;}
            if (field=="dragAllowed") {
                const auto* owner=snapshot.object(binding->objectId);
                if (!owner || !owner->transform.leftClickAllowed) {
                    row["disabled"]=true;row["reason"]="좌클릭을 허용한 객체만 드래그를 허용할 수 있습니다.";
                }
            }
            const auto& declaration=binding->declaration;
            if (declaration.contains("min")) {
                const auto next=declaration["min"].get<double>();minimum=minimum?std::max(*minimum,next):next;
            }
            if (declaration.contains("max")) {
                const auto next=declaration["max"].get<double>();maximum=maximum?std::min(*maximum,next):next;
            }
            if (declaration.contains("step")) {
                const auto next=declaration["step"].get<double>();step=step?std::max(*step,next):next;
            }
        }
        if (minimum && maximum && *minimum>*maximum) {
            if (common) continue;
            row["disabled"]=true;row["reason"]="선택한 객체의 공개 범위가 서로 겹치지 않습니다.";
        }
        if (minimum) row["min"]=*minimum;
        if (maximum) row["max"]=*maximum;
        if (step) row["step"]=*step;
        const bool launch=row.at("kind")=="launchTarget" && field=="click.target";
        if (portableLaunchOnly) row["portableLaunchOnly"]=true;
        if (common && row.at("disabled").get<bool>()) continue;
        if (launch && !row.at("disabled").get<bool>()) row["detailSceneNames"]=launchSceneNames();
        if (field=="item.name") row["maxLength"]=256;
        if (!row["mixed"].get<bool>()) row["value"]=std::move(value);
        result["rows"].push_back(std::move(row));
      } catch (...) { /* A missing component removes its field from the intersection. */ }
    };
    if (scoped) {
        appendRows(ids,"slot");
        if (resolved.itemsEditable) appendRows(resolved.itemIds,"item");
    } else appendRows(effectiveIds,{});
    if (query) return result;
    const auto rank=[](const std::string& group){
        if (group=="image") return 0;
        if (group=="item") return 1;
        if (group=="text") return 2;
        if (group=="rectangle") return 3;
        return 4;
    };
    std::sort(result["rows"].begin(),result["rows"].end(),[&](const Json& a,const Json& b){
        const auto ag=a.at("group").get<std::string>(),bg=b.at("group").get<std::string>();
        return std::tuple(rank(ag),ag,a.value("order",0),a.at("field").get<std::string>(),a.value("target",std::string{}))<
            std::tuple(rank(bg),bg,b.value("order",0),b.at("field").get<std::string>(),b.value("target",std::string{}));
    });
    return result;
}

UserEditPatch objectEditorBatchRejection(HRESULT code) {
    UserEditPatch result;
    result.code=code;
    result.message=L"선택한 모든 객체에 이 값을 적용할 수 없습니다. 마지막 정상 값을 유지합니다.";
    return result;
}
}

nlohmann::json objectEditorModel(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& ids,bool groupMembers) {
    return projectObjectEditor(plan,snapshot,ids,groupMembers);
}

nlohmann::json objectEditorField(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& ids,std::string_view field,std::string_view target,bool groupMembers) {
    const ObjectEditorFieldQuery query{field,target};
    auto model=projectObjectEditor(plan,snapshot,ids,groupMembers,&query);
    auto& rows=model.at("rows");
    return rows.empty()?nlohmann::json():std::move(rows.front());
}

UserEditPatch evaluateObjectEditorField(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const nlohmann::json& row,const nlohmann::json& value) {
    using Json=nlohmann::json;
    UserEditPatch result;
    try {
        if (row.is_null() || row.value("disabled",false)) throw E_ACCESSDENIED;
        const auto& targets=row.at("targets");
        if (plan.sceneId!=snapshot.header().sceneId || !targets.is_array() || targets.empty() || targets.size()>4096)
            throw E_INVALIDARG;
        std::set<std::pair<std::string,std::string>> keys;
        const auto& field=row.at("field").get_ref<const std::string&>();
        // Validate every permission and constraint before constructing a candidate.
        for (const auto& target:targets) {
            if (!target.is_object() || target.size()!=2) throw E_INVALIDARG;
            const auto key=std::make_pair(target.at("instanceId").get<std::string>(),target.at("controlId").get<std::string>());
            if (!keys.insert(key).second) throw E_INVALIDARG;
            const auto found=plan.controls.find(key);
            if (found==plan.controls.end() || !found->second.editable) throw E_ACCESSDENIED;
            const auto& binding=found->second;
            if (field!=binding.field) throw E_INVALIDARG;
            const auto* object=snapshot.object(binding.objectId);
            if (!object) throw E_ACCESSDENIED;
            (void)userEditCanonicalValue(binding.declaration,value);
        }
        std::map<ObjectId,SavedObject> replacements;
        std::set<std::string> changedInstances;
        std::map<std::pair<std::string,std::string>,Json> values;
        SceneSnapshot::Ref staged;
        const SceneSnapshot* current=&snapshot;
        for (const auto& key:keys) {
            auto part=evaluateUserEditBinding(plan,*current,key.first,key.second,value,true);
            if (FAILED(part.code)) throw part.code;
            result.value=part.value;
            result.requiresImagePreparation|=part.requiresImagePreparation;
            result.requiresTextPreparation|=part.requiresTextPreparation;
            for (const auto& object:part.objects) replacements.insert_or_assign(object.id,object);
            for (const auto& control:part.values) values[{control.instanceId,control.controlId}]=control.value;
            if (part.changesInstance) changedInstances.insert(part.instanceId);
            if (part.libraryMetadata) {
                staged=current->patch({},part.libraryMetadata,snapshot.generation());current=staged.get();
                result.libraryMetadata=part.libraryMetadata;
            }
            staged=part.changesInstance?current->patchObjectsAndOptions(part.objects,part.instanceId,
                std::move(part.instance),snapshot.generation()):current->patch(part.objects,std::nullopt,snapshot.generation());
            if (part.imageVisuals) {
                staged=staged->withImageVisuals(*part.imageVisuals,snapshot.generation());
                result.imageVisuals=*part.imageVisuals;
            }
            current=staged.get();
        }
        for (auto& [_,object]:replacements) result.objects.push_back(std::move(object));
        for (const auto& id:changedInstances) result.instances.emplace_back(id,*current->instanceOptions(id));
        for (auto& [key,currentValue]:values) result.values.push_back({key.first,key.second,std::move(currentValue)});
        result.changesInstance=!result.instances.empty();
        if (result.instances.size()==1) {result.instanceId=result.instances[0].first;result.instance=result.instances[0].second;}
        return result;
    } catch (HRESULT code) {return objectEditorBatchRejection(code);}
    catch (...) {return objectEditorBatchRejection(E_INVALIDARG);}
}

UserEditPatch evaluateUserEditBatch(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const nlohmann::json& targets,const nlohmann::json& value,const std::set<ObjectId>& selectionIds,
    std::string_view editorTarget,bool groupMembers) {
    try {
        if (!targets.is_array() || targets.empty() || targets.size()>4096) throw E_INVALIDARG;
        const auto& first=targets.front();
        const auto found=plan.controls.find({first.at("instanceId").get<std::string>(),first.at("controlId").get<std::string>()});
        if (found==plan.controls.end()) throw E_ACCESSDENIED;
        const auto row=objectEditorField(plan,snapshot,selectionIds,found->second.field,editorTarget,groupMembers);
        if (row.is_null()) throw E_ACCESSDENIED;
        if (row.at("targets")!=targets) {
            auto expected=row.at("targets").get<nlohmann::json::array_t>();
            auto admitted=targets.get<nlohmann::json::array_t>();
            std::sort(expected.begin(),expected.end());
            std::sort(admitted.begin(),admitted.end());
            if (expected!=admitted) throw E_ACCESSDENIED;
        }
        return evaluateObjectEditorField(plan,snapshot,row,value);
    } catch (HRESULT code) {return objectEditorBatchRejection(code);}
    catch (...) {return objectEditorBatchRejection(E_INVALIDARG);}
}
