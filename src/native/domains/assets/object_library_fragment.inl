// Included by asset_library.cpp inside namespace hud.
namespace object_library {

struct Fragment {
    ProbeState scene;
    Json context;
    std::size_t memberCount{};
    bool grouped{};
};

struct Placement {
    Point localPoint;
    std::wstring monitorId;
    std::optional<ObjectId> parent;
};

struct Insertion {
    ProbeState scene;
    std::set<ObjectId> selection;
    bool omittedSceneLinks{};
    bool retainedSharedImageVisuals{};
    std::optional<ProbeState> migratedFragment;
};

using VerifyInstance=std::function<std::pair<ProbeState,Json>(Json&)>;
using PreferredInstance=std::function<std::optional<Json>(const Json&)>;
using UpgradeInstance=std::function<void(ProbeState&,const Json&,const Json&)>;

namespace fragment_detail {
using edit_mode::scene_detail::SceneIndex;

using HelperBundle=std::set<ObjectId>;
using HelperIds=std::map<ObjectId,ObjectId>;
constexpr char sharedHelpersKey[]="sharedDisplayHelpers";

bool hasDisplayLinks(const ProbeState& scene) {
    return std::ranges::any_of(scene.objects,[](const SavedObject& object) {
        return (object.basic.hoverSend && !object.basic.hoverSend->targetIds.empty()) ||
            (object.custom.item && object.custom.item->tooltip &&
                (object.custom.item->tooltip->displayObjectId || object.custom.item->tooltip->textObjectId));
    });
}

std::vector<HelperBundle> declaredDisplayHelpers(const ProbeState& arranged,const Json& manifest) {
    const auto* declaration=assetEditModeDeclaration(manifest.at("assetScripts"));
    if (!declaration) return {};
    const auto menus=parseAssetMenuDeclaration(*declaration);
    std::set<HelperBundle> bundles;
    const SceneIndex index(arranged);
    const auto add=[&](ObjectId root,ObjectId text) {
        const auto* object=index.find(root);
        if (!object || !object->basic.hoverReceive || !hoverReceiveDisplays(object->basic.hoverReceive->kind) ||
            !object->componentEnabled(ComponentType::HoverReceive)) return;
        auto members=descendants(arranged,{root});
        if (text) {
            const auto* label=index.find(text);
            if (!members.contains(text) || !label || !label->basic.text || !label->componentEnabled(ComponentType::Text))
                return;
        }
        // Only passive display graphs can be exchanged as a unit.
        const auto outside=[&](ObjectId id) { return id && !members.contains(id); };
        if (std::ranges::any_of(members,[&](ObjectId id) {
            const auto& helper=*index.objects.at(id);
            return directEditExposure(helper) || helper.basic.clickAction || helper.basic.audioPlayback ||
                helper.basic.particlePlayback || edit_mode::scene_detail::removalReferenceMatching(helper,outside);
        })) return;
        bundles.insert(std::move(members));
    };
    for (const auto& tooltip:{menus.desktopItemTooltip,menus.detailSceneItemTooltip})
        if (tooltip) add(tooltip->display,tooltip->text);
    for (const auto& prefab:menus.prefabs) if (prefab.slotAppearance)
        add(prefab.slotAppearance->hoverReceiver,0);
    return {bundles.begin(),bundles.end()};
}

HelperIds instanceObjectIds(const Json& instance) {
    HelperIds ids;
    for (const auto& [key,value]:instance.at("elements").items()) ids.emplace(stateUnsigned(Json(key)),stateUnsigned(value));
    return ids;
}

bool sameDisplayHelper(const SavedObject& expected,const SavedObject& actual,const HelperIds& ids,
    const ImageVisualMap& expectedVisuals,const ImageVisualMap& actualVisuals) {
    if (asset_instance_merge::objectState(expected,ids,actual.id)!=asset_instance_merge::objectState(actual,{},actual.id))
        return false;
    if (!expected.basic.image) return true;
    return imageVisualFor(expectedVisuals,expected.basic.image->path)==imageVisualFor(actualVisuals,actual.basic.image->path);
}

bool matchesDisplayBundle(const ProbeState& arranged,const ProbeState& actual,const HelperBundle& bundle,
    const HelperIds& ids,const SceneIndex& authored,const SceneIndex& live) {
    for (const auto stable:bundle) {
        const auto found=ids.find(stable);
        if (found==ids.end()) return false;
        const auto* object=live.find(found->second);
        if (!object || !sameDisplayHelper(*authored.objects.at(stable),*object,ids,arranged.imageVisuals,actual.imageVisuals))
            return false;
        if (const auto parent=authored.graph.parent(stable);parent && bundle.contains(*parent)) {
            const auto mapped=ids.find(*parent);
            if (mapped==ids.end() || live.graph.parent(found->second)!=mapped->second) return false;
        }
        const auto expectedChildren=authored.graph.children(stable),actualChildren=live.graph.children(found->second);
        if (actualChildren.size()!=expectedChildren.size() || std::ranges::any_of(expectedChildren,[&](ObjectId child) {
            const auto mapped=ids.find(child);
            return mapped==ids.end() || std::ranges::find(actualChildren,mapped->second)==actualChildren.end();
        })) return false;
    }
    return true;
}

bool matchesDisplayBundle(const ProbeState& arranged,const ProbeState& actual,const HelperBundle& bundle,
    const HelperIds& ids) {
    return matchesDisplayBundle(arranged,actual,bundle,ids,SceneIndex(arranged),SceneIndex(actual));
}

// A second detail from the same preset can retain its passive helpers as
// attachments. The instance's primary stable IDs still belong to the original
// detail. Only reuse a unique, complete copy of the verified display graph.
edit_mode::DetailTooltips verifiedDetailTooltips(const ProbeState& scene,const Json& instance,
    const ProbeState& package,const Json& manifest,const edit_mode::Declaration& declaration,const Path& profileRoot) {
    const auto& tooltip=declaration.detailSceneItemTooltip;
    const auto attached=instance.find("attachmentIds");
    if (!tooltip || attached==instance.end()) return {};
    std::set<ObjectId> attachments;
    for (const auto& id:*attached) attachments.insert(stateUnsigned(id));
    const auto receiver=[&](const SavedObject& object) {
        return object.basic.hoverReceive && hoverReceiveDisplays(object.basic.hoverReceive->kind) &&
            attachments.contains(object.id);
    };
    if (std::ranges::none_of(scene.objects,receiver)) return {};
    const auto details=detail_scene::readRegistry(scene);
    if (details.contents.empty()) return {};
    auto arranged=package;
    applyLayout(arranged,manifest,instance.value("layoutId",std::string("default")),profileRoot);
    const auto bundles=declaredDisplayHelpers(arranged,manifest);
    const auto bundle=std::ranges::find_if(bundles,[&](const auto& ids) {
        return ids.contains(tooltip->display) && ids.contains(tooltip->text);
    });
    if (bundle==bundles.end()) return {};
    const SceneIndex authored(arranged),live(scene);
    const auto primary=instanceObjectIds(instance);
    const auto original=primary.find(tooltip->display);
    edit_mode::DetailTooltips result;
    std::set<ObjectId> ambiguous;
    for (const auto& object:scene.objects) {
        if (!receiver(object)) continue;
        const auto detail=detail_scene::contentAncestor(details,live.graph,object.id);
        if (!detail || ambiguous.contains(*detail) || (original!=primary.end() &&
            detail_scene::contentAncestor(details,live.graph,original->second)==detail)) continue;
        HelperIds ids;
        std::vector<std::pair<ObjectId,ObjectId>> pending{{tooltip->display,object.id}};
        for (std::size_t i=0;i<pending.size();++i) {
            const auto [stable,runtime]=pending[i];
            if (!attachments.contains(runtime)) break;
            const auto source=authored.graph.children(stable),target=live.graph.children(runtime);
            if (source.size()!=target.size()) break;
            ids.emplace(stable,runtime);
            for (std::size_t child=0;child<source.size();++child) pending.emplace_back(source[child],target[child]);
        }
        if (ids.size()!=bundle->size() || !matchesDisplayBundle(arranged,scene,*bundle,ids,authored,live)) continue;
        if (!result.emplace(*detail,edit_mode::ItemTooltipTargets{object.id,ids.at(tooltip->text)}).second) {
            result.erase(*detail);
            ambiguous.insert(*detail);
        }
    }
    return result;
}

bool usedOnlyAsDisplay(const ProbeState& scene,const HelperBundle& runtime,const std::set<ObjectId>& protectedIds) {
    if (std::ranges::any_of(runtime,[&](ObjectId id){return protectedIds.contains(id);})) return false;
    bool used=false;
    const auto target=[&](ObjectId id){return runtime.contains(id);};
    for (const auto& object:scene.objects) {
        if (runtime.contains(object.id)) continue;
        if (object.basic.hoverSend && std::ranges::any_of(object.basic.hoverSend->targetIds,target)) used=true;
        if (object.custom.item && object.custom.item->tooltip) {
            const auto& tooltip=*object.custom.item->tooltip;
            const bool display=target(tooltip.displayObjectId),text=target(tooltip.textObjectId);
            if (display!=text && tooltip.displayObjectId && tooltip.textObjectId) return false;
            used|=display || text;
        }
        auto nonDisplay=object;
        nonDisplay.basic.hoverSend.reset();
        if (nonDisplay.custom.item) nonDisplay.custom.item->tooltip.reset();
        if (edit_mode::scene_detail::removalReferenceMatching(nonDisplay,target) ||
            (object.custom.slot && object.custom.slot->itemSizeLink && target(object.custom.slot->itemSizeLink->itemId)))
            return false;
    }
    const auto groups=edit_mode::readSceneGroups(scene.libraryMetadata);
    for (const auto& [_,group]:groups) for (const auto& member:group.members)
        if (const auto* id=std::get_if<ObjectId>(&member);id && target(*id)) return false;
    return used;
}

Json sharedDisplayReference(const Json& instance,const std::vector<HelperIds>& bundles) {
    if (bundles.empty()) return Json();
    auto rows=Json::array();
    for (const auto& bundle:bundles) {
        auto members=Json::object();
        for (const auto& [stable,runtime]:bundle) members[std::to_string(stable)]=stateWireUnsigned(runtime);
        rows.push_back(std::move(members));
    }
    return {{"assetId",instance.at("assetId")},{"revision",instance.at("revision")},{"hash",instance.at("hash")},
        {"bundles",std::move(rows)}};
}

std::vector<HelperIds> findSharedDisplayReferences(const ProbeState& scene,const std::set<ObjectId>& selected,
    const ProbeState& arranged,const Json& manifest,const Json& instance) {
    std::vector<HelperIds> result;
    const auto elements=instanceObjectIds(instance);
    const auto protectedIds=descendants(scene,selected);
    const SceneIndex savedIndex(scene);
    for (const auto& bundle:declaredDisplayHelpers(arranged,manifest)) {
        auto detached=selectionScene(arranged,std::vector<ObjectId>(bundle.begin(),bundle.end()));
        // A shelf item has no destination yet. Compare the display role here,
        // retaining the full live-layer comparison when binding the actual helper.
        for (auto& helper:detached.objects) {
            const auto from=elements.find(helper.id);
            const auto* actual=from==elements.end()?nullptr:savedIndex.find(from->second);
            if (actual && item_detail::isHighlight(helper.transform.sortingLayer)==
                item_detail::isHighlight(actual->transform.sortingLayer))
                helper.transform.sortingLayer=actual->transform.sortingLayer;
        }
        if (!matchesDisplayBundle(detached,scene,bundle,elements,SceneIndex(detached),savedIndex)) continue;
        HelperBundle runtime;
        HelperIds verified;
        for (const auto stable:bundle) {
            const auto id=elements.at(stable);
            runtime.insert(id);
            verified.emplace(stable,id);
        }
        if (usedOnlyAsDisplay(scene,runtime,protectedIds)) result.push_back(std::move(verified));
    }
    return result;
}

HelperIds resolveSharedDisplayReferences(const ProbeState& before,const Json& destination,
    const ProbeState& sourceArranged,const ProbeState& destinationArranged,const Json& destinationManifest,
    const std::vector<HelperIds>& captured,std::optional<ObjectId> placementParent,AssetDisplayHelpers& prepared,
    ObjectId next) {
    if (captured.empty()) return {};
    const SceneIndex source(sourceArranged), target(destinationArranged);
    const auto declared=declaredDisplayHelpers(destinationArranged,destinationManifest);
    const auto details=detail_scene::readRegistry(before);
    const SceneIndex live(before);
    auto runtime=instanceObjectIds(destination);
    auto resolved=HelperIds{};
    std::set<ObjectId> required;
    std::map<ObjectId,ObjectId> existingParents;
    std::vector<const HelperIds*> reusable;
    for (const auto& saved:captured) {
        HelperBundle bundle;
        for (const auto& [stable,_]:saved) bundle.insert(stable);
        if (std::ranges::find(declared,bundle)==declared.end()) continue;
        const auto equivalent=std::ranges::all_of(bundle,[&](ObjectId stable) {
            return sameDisplayHelper(*source.objects.at(stable),*target.objects.at(stable),{},
                sourceArranged.imageVisuals,destinationArranged.imageVisuals);
        });
        if (!equivalent) continue;
        const bool installed=std::ranges::any_of(bundle,[&](ObjectId stable){return runtime.contains(stable);});
        if (installed && !matchesDisplayBundle(destinationArranged,before,bundle,runtime)) continue;
        const bool tooltip=std::ranges::any_of(bundle,[&](ObjectId stable) {
            const auto& object=*target.objects.at(stable);
            return object.basic.hoverReceive && object.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay;
        });
        if (tooltip && installed) {
            // Tooltip rendering requires both ends to be in the Item's detail
            // scene. A different scene can still use its captured display graph.
            if (std::ranges::any_of(bundle,[&](ObjectId stable) {
                return detail_scene::contentAncestor(details,live.graph,runtime.at(stable))!=placementParent;
            })) continue;
        }
        // A partially present graph may contain a customized member. Use the
        // saved copy unless the entire graph was absent or was verified above.
        if (!installed) {
            std::map<ObjectId,ObjectId> bundleParents;
            if (tooltip && std::ranges::any_of(bundle,[&](ObjectId child) {
                const auto parent=target.graph.parent(child);
                if (!parent) return placementParent.has_value();
                if (bundle.contains(*parent)) return false;
                const auto found=runtime.find(*parent);
                if (found==runtime.end() || detail_scene::contentAncestor(details,live.graph,found->second)!=placementParent ||
                    !live.graph.contains(found->second)) return true;
                bundleParents.emplace(child,*parent);
                return false;
            })) continue;
            existingParents.merge(bundleParents);
            required.insert(bundle.begin(),bundle.end());
        }
        reusable.push_back(&saved);
    }
    if (!required.empty()) {
        prepared=prepareAssetDisplayHelpers(before,destinationArranged,required,runtime,next);
        for (const auto& [child,parent]:existingParents) {
            const auto helper=std::ranges::find(prepared.scene.objects,child,&SavedObject::id);
            if (helper==prepared.scene.objects.end()) throw E_UNEXPECTED;
            helper->transform=target.objects.at(child)->transform;
            helper->transform.active=false;
            prepared.existingParents.push_back({parent,child});
            prepared.ids.emplace(parent,runtime.at(parent));
        }
    }
    for (const auto* bundle:reusable) for (const auto& [stable,from]:*bundle) resolved.emplace(from,runtime.at(stable));
    return resolved;
}

// A fragment keeps only its selected graph and the helpers referenced by it.
// Resolve this closure before selectionScene prunes any absent references.
std::set<ObjectId> includeOwnedHelpers(const SceneIndex& scene,const edit_mode::SceneScope& scope,
    const detail_scene::Registry& details,const std::set<ObjectId>& roots,bool english) {
    std::set<ObjectId> included;
    std::vector<ObjectId> pending(roots.begin(),roots.end());
    while (!pending.empty()) {
        const auto id=pending.back();
        pending.pop_back();
        if (!included.insert(id).second) continue;
        const auto* object=scene.find(id);
        const auto foundOwner=scope.owners.find(id);
        if (!object || details.isStructural(id) || foundOwner==scope.owners.end() || foundOwner->second.empty())
            throw std::wstring(english?L"A linked object cannot be saved with this selection.":
                L"선택과 함께 저장할 수 없는 객체 연결이 있습니다.");
        const auto children=scene.graph.children(id);
        pending.insert(pending.end(),children.begin(),children.end());
        if (object->basic.hoverSend) {
            const auto& targets=object->basic.hoverSend->targetIds;
            pending.insert(pending.end(),targets.begin(),targets.end());
        }
        if (object->custom.item && object->custom.item->tooltip) {
            const auto& tooltip=*object->custom.item->tooltip;
            for (const auto target:{tooltip.displayObjectId,tooltip.textObjectId})
                if (target) pending.push_back(target);
        }
    }
    const auto outside=[&](ObjectId id) { return id && !included.contains(id); };
    for (const auto id:included) {
        const auto& object=*scene.objects.at(id);
        if (edit_mode::scene_detail::removalReferenceMatching(object,outside) ||
            (object.custom.slot && object.custom.slot->itemSizeLink && outside(object.custom.slot->itemSizeLink->itemId)))
            throw std::wstring(english?L"A required object or action points outside the selection.":
                L"선택 밖의 객체에 연결된 동작이나 구조를 함께 저장할 수 없습니다.");
    }
    return included;
}

Json selectedInstances(const Json& source,const ProbeState& selected,
    const std::set<ObjectId>& ids,const edit_mode::SceneEdits& edits,const UserEditBindingPlan& bindings) {
    std::set<std::string> owners;
    for (const auto id:ids) {
        const auto found=bindings.editModeOwners.find(id);
        if (found==bindings.editModeOwners.end() || !bindings.verifiedInstances.contains(found->second))
            throw E_ACCESSDENIED;
        owners.insert(found->second);
    }
    auto result=Json::array();
    for (const auto& sourceInstance:source.at("instances")) {
        const auto& instanceId=sourceInstance.at("id").get_ref<const std::string&>();
        if (!owners.erase(instanceId)) continue;
        auto instance=sourceInstance;
        if (auto attached=instance.find("attachmentIds");attached!=instance.end()) {
            attached->erase(std::remove_if(attached->begin(),attached->end(),[&](const Json& value) {
                return !ids.contains(stateUnsigned(value));
            }),attached->end());
            if (attached->empty()) instance.erase(attached);
        }
        auto& elements=instance.at("elements");
        std::set<ObjectId> stable;
        auto tombstones=instance.at("tombstones").get<std::set<ObjectId>>();
        for (auto it=elements.begin();it!=elements.end();) {
            const auto stableId=stateUnsigned(Json(it.key()));
            if (ids.contains(stateUnsigned(it.value()))) {
                stable.insert(stableId);
                ++it;
            } else {
                tombstones.insert(stableId);
                it=elements.erase(it);
            }
        }
        auto& baseline=instance.at("baseline");
        auto objects=Json::array();
        std::set<std::string> imageKeys;
        for (const auto& row:baseline.at("objects")) {
            const auto stableId=stateUnsigned(row.at("id"));
            if (!stable.contains(stableId)) {
                tombstones.insert(stableId);
                continue;
            }
            const auto object=jsonObject(row);
            if (object.basic.image && !object.basic.image->path.empty())
                imageKeys.insert(narrow(imageVisualIdentity(object.basic.image->path)));
            objects.push_back(row);
        }
        instance["tombstones"]=tombstones;
        baseline["objects"]=std::move(objects);
        auto links=Json::array();
        for (const auto& link:baseline.at("links"))
            if (stable.contains(stateUnsigned(link.at("parent"))) && stable.contains(stateUnsigned(link.at("child"))))
                links.push_back(link);
        baseline["links"]=std::move(links);
        auto& visuals=baseline.at("imageVisuals");
        for (auto it=visuals.begin();it!=visuals.end();)
            if (imageKeys.contains(it.key())) ++it;
            else it=visuals.erase(it);
        for (const auto* field:{"placementGroups","eventBindings","audioEvents"}) baseline.erase(field);
        if (selected.particleDefinitions.empty()) baseline.erase("particleDefinitions");
        if (selected.audio.playlists.empty()) baseline.erase("audioPlaylists");
        // Scene-owned objects retain recipe provenance even if none of the
        // selected objects are members of the installed authored layout.
        if (elements.empty() && !instance.contains("attachmentIds") && std::ranges::none_of(edits.objects,[&](const auto& item) {
            return item.second.instanceId==instanceId;
        })) throw E_ACCESSDENIED;
        for (const auto* key:{"controlOverrides","userOverrides"}) {
            const auto overrides=instance.find(key);
            if (overrides==instance.end()) continue;
            for (auto it=overrides->begin();it!=overrides->end();) {
                const auto binding=bindings.editorBindings.find({instanceId,it.key()});
                if (binding!=bindings.editorBindings.end() && ids.contains(binding->second.objectId)) ++it;
                else it=overrides->erase(it);
            }
        }
        result.push_back(std::move(instance));
    }
    if (!owners.empty()) throw E_ACCESSDENIED;
    return result;
}

std::set<Path> resourceFiles(const ProbeState& scene) {
    std::vector<std::wstring> paths;
    for (const auto& object:scene.objects) appendObjectResourcePaths(object,paths);
    for (const auto& playlist:scene.audio.playlists) for (const auto& path:playlist.tracks) paths.push_back(path);
    for (const auto& definition:scene.particleDefinitions)
        if (!definition.config.imagePath.empty()) paths.push_back(definition.config.imagePath);
    if (!scene.libraryMetadata.empty())
        appendPersonalGalleryUnderlayPaths(parseSceneLibraryMetadata(scene.libraryMetadata),paths);
    std::set<Path> result;
    for (const auto& path:paths) {
        if (!Path(path).is_absolute()) throw E_INVALIDARG;
        result.insert(profile_detail::normalized(path));
    }
    return result;
}

Json captureResources(const ProbeState& scene,const Path& profileRoot,bool english) {
    const auto root=profile_detail::normalized(profileRoot);
    auto result=Json::object();
    for (const auto& path:resourceFiles(scene)) {
        profileCancellationPoint();
        profile_detail::ordinaryPath(root,path);
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path))))
            throw std::wstring(english?L"An image, font, or audio file used by this object could not be found.":
                L"보관할 객체의 이미지, 글꼴 또는 오디오 파일을 찾을 수 없습니다.");
        result[narrow(path.lexically_relative(root).generic_wstring())]=fileHash(path);
    }
    return result;
}

void verifyResources(const ProbeState& scene,const Json& saved,const Path& profileRoot,bool english) {
    const auto paths=resourceFiles(scene);
    if (!saved.is_object() || saved.size()!=paths.size()) throw E_INVALIDARG;
    const auto root=profile_detail::normalized(profileRoot);
    for (const auto& path:paths) {
        profileCancellationPoint();
        profile_detail::ordinaryPath(root,path);
        const auto key=narrow(path.lexically_relative(root).generic_wstring());
        if (!saved.contains(key)) throw E_INVALIDARG;
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path))) ||
            fileHash(path)!=saved.at(key).get_ref<const std::string&>())
            throw std::wstring(english?L"A resource used by the saved item is missing or has changed.":
                L"보관한 항목에 필요한 리소스가 없거나 변경되었습니다.");
    }
}

Json detailReferences(const ProbeState& source,const Json& info,const detail_scene::Registry& registry,
    const ProbeState& selected) {
    auto result=Json::object();
    for (const auto& object:selected.objects) {
        const auto& action=object.basic.clickAction;
        if (!action || action->type!=LaunchType::DetailScene) continue;
        const auto name=narrow(action->path);
        if (result.contains(name)) continue;
        auto reference=Json::object();
        if (const auto target=detail_scene::findContent(registry,source,action->path)) {
            reference["id"]=*target;
            for (const auto& instance:info.at("instances")) for (const auto& [stable,runtime]:instance.at("elements").items())
                if (stateUnsigned(runtime)==*target)
                    reference["asset"]={{"id",instance.at("assetId")},{"revision",instance.at("revision")},
                        {"hash",instance.at("hash")},{"stable",stable}};
        }
        result[name]=std::move(reference);
    }
    return result;
}

detail_scene::NameMapping resolveDetailReferences(const Json& context,const ProbeState& before,
    const Json& info,const detail_scene::Registry& registry,const SceneIndex& index,const std::set<std::string>& verifiedOwners) {
    detail_scene::NameMapping result;
    const auto& references=context.at("detailReferences");
    if (!references.is_object() || references.size()>stateLimits::objects) throw E_INVALIDARG;
    const auto sameScene=context.at("sourceSceneId")==before.sceneId;
    for (const auto& [raw,reference]:references.items()) {
        const auto name=wide(raw);
        if (!detail_scene::validName(name) || !reference.is_object()) throw E_INVALIDARG;
        std::optional<ObjectId> target;
        if (sameScene && reference.contains("id")) {
            const auto id=stateUnsigned(reference.at("id"));
            if (registry.isContent(id)) target=id;
        }
        if (!target && reference.contains("asset")) {
            const auto& asset=reference.at("asset");
            const auto& stable=asset.at("stable").get_ref<const std::string&>();
            for (const auto& instance:info.at("instances")) {
                if (instance.at("assetId")!=asset.at("id")) continue;
                const bool exact=instance.at("revision")==asset.at("revision") && instance.at("hash")==asset.at("hash");
                const bool migrated=verifiedOwners.contains(instance.at("id").get_ref<const std::string&>()) &&
                    revisionField(instance,"revision")>=revisionField(asset,"revision");
                if (!exact && !migrated) continue;
                const auto& elements=instance.at("elements");
                if (!elements.contains(stable)) continue;
                const auto id=stateUnsigned(elements.at(stable));
                if (!registry.isContent(id)) continue;
                if (target) { target.reset(); break; }
                target=id;
            }
        }
        result.emplace(name,target?index.objects.at(*target)->name:std::wstring{});
    }
    return result;
}

void mergeObjectSources(Json& target,const Json& incoming) {
    const auto supply=incoming.find(resource_consumers::supplyMetadataKey);
    if (supply==incoming.end()) return;
    for (const auto& [slot,record]:supply->items()) {
        if (!resource_consumers::supplyObjectId(slot,record.at("type").get_ref<const std::string&>())) continue;
        target[resource_consumers::supplyMetadataKey][slot]=record;
    }
}

bool newerInstalledPin(const Json& preferred,const Json& placed) {
    const auto revision=revisionField(preferred,"revision");
    const auto current=revisionField(placed,"revision");
    return revision>current || (revision==current && preferred.at("hash")!=placed.at("hash") &&
        mutableDevelopmentHead(revision,preferred) && mutableDevelopmentHead(current,placed));
}

edit_mode::SceneEdits migrateCopyOrigins(const ProbeState& stored,const edit_mode::SceneEdits& source,const Json& captured,
    const Json& destination,const std::pair<ProbeState,Json>& package,const VerifyInstance& verifyInstance,bool english,
    const std::set<ObjectId>* members=nullptr) {
    const auto& [stable,manifest]=package;
    auto edits=source;
    std::optional<std::pair<ProbeState,Json>> original;
    const auto from=captured.at("id").get_ref<const std::string&>();
    const auto to=destination.at("id").get_ref<const std::string&>();
    const auto revision=revisionField(manifest,"revision");
    const auto incompatible=[english] {
        return std::wstring(english?L"The active asset does not support this saved object's definition.":
            L"현재 에셋 개정에서 보관 항목의 객체 정의를 확인할 수 없습니다.");
    };
    for (auto& [_,origin]:edits.objects) {
        if (origin.instanceId!=from || origin.source.assetId!=captured.at("assetId").get_ref<const std::string&>())
            throw E_INVALIDARG;
        if (!publicDefinitionRecord(manifest,origin.source)) {
            const auto* replacement=updatePrefabRecord(manifest,origin.source,revision);
            if (replacement && !original) {
                auto identity=captured;
                original=verifyInstance(identity);
            }
            const auto* previous=original?publicDefinitionRecord(original->second,origin.source):nullptr;
            if (!previous || !replacement || !compatibleAssetCopyDefinitions(*previous,*replacement)) throw incompatible();
            origin.source.revision=revision;
            origin.source.prefabId=replacement->at("prefabId").get<std::string>();
        }
        origin.instanceId=to;
    }

    // Once copied, an authored group is a regular recipe placement. Give its
    // managed slot copies the same verified recipe as independently added cells.
    std::optional<edit_mode::Declaration> menus;
    std::map<ObjectId,const edit_mode::PrefabDefinition*> authoredRecipes;
    for (const auto& object:stored.objects) if (object.custom.objectGroup && object.custom.objectGroup->publicPrefab &&
        (!members || members->contains(object.id))) {
        const auto& group=*object.custom.objectGroup;
        const auto at=edits.objects.find(object.id);
        if (at==edits.objects.end()) throw incompatible();
        auto& origin=at->second;
        const auto* record=publicDefinitionRecord(manifest,origin.source);
        if (record && record->contains("sourceObjectId")) {
            if (!menus) {
                const auto* declared=assetEditModeDeclaration(manifest.at("assetScripts"));
                if (!declared) throw incompatible();
                menus=parseAssetMenuDeclaration(*declared);
                authoredRecipes=assetAuthoredPrefabRecipes(stable,*menus);
            }
            const auto recipe=authoredRecipes.find(stateUnsigned(record->at("sourceObjectId")));
            if (recipe==authoredRecipes.end() || !recipe->second->objectGroup) throw incompatible();
            origin.source={origin.source.assetId,revision,recipe->second->id};
        }
        const auto groupDefinition=assetPublicDefinition(stable,manifest,origin.source);
        const auto& memberPrefab=group.publicPrefab->prefabId;
        if (!groupDefinition || !groupDefinition->objectGroup ||
            std::ranges::find(groupDefinition->objectGroup->prefabs,memberPrefab)==groupDefinition->objectGroup->prefabs.end())
            throw incompatible();
        const edit_mode::PrefabSource memberSource{origin.source.assetId,origin.source.revision,memberPrefab};
        const auto memberDefinition=assetPublicDefinition(stable,manifest,memberSource);
        if (!memberDefinition || memberDefinition->sourceObjectId) throw incompatible();
        const auto& shape=memberDefinition->object.custom;
        const auto bindMember=[&](ObjectId id) {
            if (members && !members->contains(id)) throw incompatible();
            const auto member=std::ranges::find(stored.objects,id,&SavedObject::id);
            if (member==stored.objects.end() || member->custom.slot.has_value()!=shape.slot.has_value() ||
                member->custom.item.has_value()!=shape.item.has_value()) throw incompatible();
            edits.objects.insert_or_assign(id,edit_mode::ObjectOrigin{to,memberSource});
        };
        bindMember(group.templateId);
        for (const auto& [_,member]:group.cells) bindMember(member);
    }
    return edits;
}

Json shelfInstance(Json target,const ProbeState& stored,const edit_mode::SceneEdits& edits,bool create,
    const std::set<ObjectId>* members=nullptr) {
    target["elements"]=Json::object();
    target.erase("attachmentIds");
    if (create) {
        // The instance declares ownership and a package pin. Its authored
        // originals weren't placed by this insertion.
        auto tombstones=target.at("tombstones").get<std::set<ObjectId>>();
        auto& baseline=target.at("baseline");
        for (const auto& object:baseline.at("objects")) tombstones.insert(stateUnsigned(object.at("id")));
        target["tombstones"]=std::move(tombstones);
        baseline["objects"]=Json::array();
        baseline["links"]=Json::array();
        baseline["imageVisuals"]=Json::object();
        for (const auto* key:{"placementGroups","eventBindings","audioEvents","particleDefinitions","audioPlaylists"})
            baseline.erase(key);
        for (const auto* key:{"controlOverrides","userOverrides","commonOptionOverrides","commonOptionExclusions"})
            target.erase(key);
    }
    for (const auto& object:stored.objects)
        if ((!members || members->contains(object.id)) && !edits.objects.contains(object.id))
            target["attachmentIds"].push_back(object.id);
    return target;
}

Point selectionCentre(const ProbeState& scene,const std::set<ObjectId>& selection) {
    const SceneIndex index(scene);
    const auto selectedTree=descendants(scene,selection);
    std::vector<ObjectId> ids(selectedTree.begin(),selectedTree.end());
    const auto world=resolveTransformPaths(index.graph,ids,[&](ObjectId id,const Object*) -> std::optional<Object> {
        return index.objects.at(id)->transform;
    });
    if (!world) throw E_INVALIDARG;
    std::optional<BoundsRect> bounds;
    for (const auto id:ids) {
        const auto& object=*index.objects.at(id);
        const auto& pose=world->at(id);
        if (!pose.active || (!object.basic.image && !object.basic.text && !object.basic.rectangle && !object.custom.clockText))
            continue;
        const auto [width,height]=savedObjectSize(object);
        bounds=unionBounds(bounds,transformBounds(BoundsRect{-width/2,-height/2,width/2,height/2},pose));
    }
    if (!bounds) for (const auto id:selection) {
        const auto& pose=world->at(id);
        bounds=unionBounds(bounds,BoundsRect{pose.x,pose.y,pose.x,pose.y});
    }
    if (!bounds) throw E_INVALIDARG;
    return {(bounds->left+bounds->right)/2,(bounds->top+bounds->bottom)/2};
}

edit_mode::EditGroups freshGroupIds(const edit_mode::EditGroups& groups) {
    std::map<edit_mode::EditGroupId,edit_mode::EditGroupId> mapping;
    for (const auto& [id,_]:groups) mapping.emplace(id,newStateIdentity());
    edit_mode::EditGroups result;
    for (const auto& [id,group]:groups) {
        auto copy=group;
        for (auto& member:copy.members)
            if (auto* nested=std::get_if<edit_mode::EditGroupId>(&member)) *nested=mapping.at(*nested);
        result.emplace(mapping.at(id),std::move(copy));
    }
    return result;
}
} // namespace fragment_detail

bool annotateSharedHelpers(const ProbeState& scene,Json& context,const VerifyInstance& verifyInstance,const Path& profileRoot) {
    using namespace fragment_detail;
    if (!hasDisplayLinks(scene) && !context.contains(sharedHelpersKey)) return false;
    const auto info=metadata(scene);
    const auto& instances=info.at("instances");
    if (instances.empty() || !context.at("roots").is_array()) throw E_INVALIDARG;
    std::set<ObjectId> selected;
    for (const auto& id:context.at("roots")) selected.insert(stateUnsigned(id));
    auto references=Json::array();
    for (const auto& prior:instances) {
        auto source=prior;
        auto [arranged,manifest]=verifyInstance(source);
        applyLayout(arranged,manifest,source.at("layoutId").get<std::string>(),profileRoot);
        auto reference=sharedDisplayReference(prior,findSharedDisplayReferences(scene,selected,arranged,manifest,prior));
        if (!reference.is_null()) references.push_back(std::move(reference));
    }
    const auto existing=context.find(sharedHelpersKey);
    if (references.empty()) {
        if (existing==context.end()) return false;
        context.erase(existing);
    } else {
        if (instances.size()==1) {
            auto reference=std::move(references.front());
            references=std::move(reference);
        }
        if (existing!=context.end() && *existing==references) return false;
        context[sharedHelpersKey]=std::move(references);
    }
    return true;
}

Fragment captureFragment(const ProbeState& source,const UserEditBindingPlan& bindings,
    const std::vector<ObjectId>& selection,const VerifyInstance& verifyInstance,const Path& profileRoot,bool english=false) {
    using namespace fragment_detail;
    if (selection.empty() || selection.size()>stateLimits::objects || bindings.sceneId!=source.sceneId)
        throw E_INVALIDARG;
    const auto sourceInfo=metadata(source);
    const SceneIndex index(source);
    edit_mode::SceneScope scope{source.sceneId,bindings.editModeOwners,{},bindings.editWorkspaceMembers};
    for (const auto& object:source.objects) if (userEditObjectExposed(bindings,object)) scope.exposed.insert(object.id);
    const std::set<ObjectId> requested(selection.begin(),selection.end());
    auto targets=edit_mode::normalizeCommandTargets(index.graph,scope,requested,[&](ObjectId id){return index.find(id);});
    const auto groups=edit_mode::readSceneGroupsFromJson(sourceInfo);
    const edit_mode::EditGroupIndex groupIndex(groups);
    targets=edit_mode::outerEditSelection(groups,groupIndex,targets);
    if (targets.empty()) throw E_INVALIDARG;
    for (const auto id:targets) {
        const auto* object=index.find(id);
        const auto parent=index.graph.parent(id);
        const auto* parentObject=parent?index.find(*parent):nullptr;
        const auto* parentGrid=parentObject && parentObject->custom.objectGroup?
            &*parentObject->custom.objectGroup:nullptr;
        const bool managedCell=parentGrid && parentGrid->hasAuthoredCells() &&
            (parentGrid->templateId==id || std::ranges::any_of(parentGrid->cells,[&](const auto& cell) {
                return cell.second==id;
            }));
        if (!object || !scope.exposed.contains(id) || !bindings.editModeSources.contains(id) ||
            bindings.studioDraftSources.contains(id) || managedCell ||
            (object->custom.objectGroup && (!object->custom.objectGroup->publicPrefab || object->custom.objectGroup->fixedCells)) ||
            (object->custom.slot && object->custom.slot->cell))
            throw std::wstring(english?L"This selection includes an object or protected structure that cannot be saved.":
                L"선택한 객체 또는 보호된 구성은 객체 보관함에 저장할 수 없습니다.");
    }
    const auto units=edit_mode::selectedEditUnits(groups,groupIndex,targets);
    const ProbeState* groupedSource=&source;
    edit_mode::SceneChange grouped;
    if (units.size()>1) {
        grouped=edit_mode::groupObjects(source,scope,targets);
        if (grouped.code==E_ACCESSDENIED)
            throw std::wstring(english?L"Objects in a group must share a parent, monitor, and display surface.":
                L"같은 부모, 모니터, 표시 영역에 있는 객체만 한 그룹으로 저장할 수 있습니다.");
        if (FAILED(grouped.code) || !grouped.candidate) throw grouped.code;
        groupedSource=&*grouped.candidate;
    }
    const auto detailRegistry=detail_scene::readRegistry(sourceInfo);
    const auto included=includeOwnedHelpers(index,scope,detailRegistry,targets,english);
    if (std::ranges::any_of(included,[&](ObjectId id){return bindings.studioDraftSources.contains(id);}))
        throw std::wstring(english?L"Save the asset first to include its new objects.":
            L"새 객체를 포함하려면 에셋을 먼저 저장하세요.");
    auto fragment=selectionScene(*groupedSource,std::vector<ObjectId>(targets.begin(),targets.end()));
    if (fragment.objects.size()!=included.size()) throw E_INVALIDARG;
    const SceneIndex fragmentIndex(fragment);
    for (const auto id:targets)
        if (fragmentIndex.graph.parent(id))
            throw std::wstring(english?L"Save the selected object together with its parent structure.":
                L"선택한 객체의 상위 구조를 함께 저장해야 합니다.");

    std::map<ObjectId,ObjectId> identity;
    for (const auto id:included) identity.emplace(id,id);
    edit_mode::SceneEdits edits;
    for (const auto id:included)
        if (const auto origin=bindings.editModeSources.find(id);origin!=bindings.editModeSources.end())
            edits.objects.emplace(id,origin->second);
    edits.groups=edit_mode::remapEditGroups(edit_mode::readSceneGroups(groupedSource->libraryMetadata),identity);
    auto info=Json{{"version",2},{"instances",selectedInstances(sourceInfo,fragment,included,edits,bindings)}};
    for (const auto id:included) {
        const auto& original=*index.objects.at(id);
        const auto& copied=*fragmentIndex.objects.at(id);
        gallery_scene::assignObjectLayer(info,copied,gallery_scene::copyObjectLayer(sourceInfo,original));
    }
    if (sourceInfo.contains(resource_consumers::supplyMetadataKey)) {
        auto supply=Json{{resource_consumers::supplyMetadataKey,sourceInfo.at(resource_consumers::supplyMetadataKey)}};
        resource_consumers::remapObjectSources(supply,identity);
        mergeObjectSources(info,supply);
    }
    edit_mode::writeSceneEditsToJson(info,edits);
    setMetadata(fragment,info);
    fragment.selectedId=*targets.begin();
    edit_mode::validateGroupStructure(fragment,edits.groups);
    if (const auto hr=validateSceneContent(fragment,true);FAILED(hr)) throw hr;
    auto context=Json{{"version",1},{"sourceSceneId",source.sceneId},{"roots",targets},
        {"detailReferences",detailReferences(source,sourceInfo,detailRegistry,fragment)},
        {"resources",captureResources(fragment,profileRoot,english)}};
    (void)annotateSharedHelpers(fragment,context,verifyInstance,profileRoot);
    const bool isGroup=targets.size()>1;
    return {std::move(fragment),std::move(context),targets.size(),isGroup};
}

Insertion insertFragment(const ProbeState& requestedBefore,ProbeState stored,const Json& context,const Placement& placement,
    const VerifyInstance& verifyInstance,const PreferredInstance& preferredInstance,const UpgradeInstance& upgradeInstance,
    const Path& profileRoot,bool english=false) {
    using namespace fragment_detail;
    if (stored.objects.empty() || exactVersion(context)!=1 || !std::isfinite(placement.localPoint.x) ||
        !std::isfinite(placement.localPoint.y) || placement.monitorId.size()>stateLimits::stringUnits)
        throw E_INVALIDARG;
    const auto& savedRoots=context.at("roots");
    if (!savedRoots.is_array() || savedRoots.empty() || savedRoots.size()>stored.objects.size()) throw E_INVALIDARG;
    const SceneIndex storedIndex(stored);
    std::set<ObjectId> selection;
    for (const auto& row:savedRoots) {
        const auto id=stateUnsigned(row);
        if (!storedIndex.graph.contains(id) || storedIndex.graph.parent(id) || !selection.insert(id).second) throw E_INVALIDARG;
    }
    auto before=requestedBefore;
    auto beforeInfo=metadata(before);
    if (beforeInfo.contains(asset_script::workspaceKey)) throw E_ACCESSDENIED;
    auto storedInfo=metadata(stored);
    auto storedEdits=edit_mode::readSceneEditsFromJson(storedInfo);
    const auto capturedInstances=storedInfo.at("instances");
    if (capturedInstances.empty()) throw E_INVALIDARG;
    const bool singleSource=capturedInstances.size()==1;
    const auto activeInstance=[&](const Json& captured) -> Json* {
        Json* found=nullptr;
        for (auto& instance:beforeInfo.at("instances")) if (instance.at("assetId")==captured.at("assetId")) {
            if (found) throw E_INVALIDARG;
            found=&instance;
        }
        return found;
    };
    std::optional<Json> preferred;
    if (singleSource) {
        const auto& captured=capturedInstances.front();
        auto* active=activeInstance(captured);
        preferred=preferredInstance(captured);
        if (active && !preferred && revisionField(captured,"revision")>revisionField(*active,"revision"))
            throw std::wstring(english?L"Install the saved item's asset version before adding it to this scene.":
                L"이 장면에 추가하려면 보관 항목에 사용된 에셋 개정을 먼저 설치하세요.");
        if (active && preferred && newerInstalledPin(*preferred,*active)) {
            const auto identity=active->at("id");
            upgradeInstance(before,*active,*preferred);
            beforeInfo=metadata(before);
            active=activeInstance(captured);
            if (!active || active->at("id")!=identity || active->at("hash")!=preferred->at("hash"))
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        }
    }
    struct SourcePlacement {
        const Json* captured;
        Json destination;
        bool reuseActive{};
        std::set<ObjectId> members;
        AssetDisplayHelpers sharedHelpers;
        AssetDisplayHelpers tooltipHelpers;
    };
    std::vector<SourcePlacement> sources;
    std::map<std::string,std::size_t> sourcesById;
    std::map<ObjectId,std::size_t> objectSources;
    const auto addSource=[&](ObjectId id,std::size_t source) {
        const auto [found,added]=objectSources.emplace(id,source);
        if ((!added && found->second!=source) || !storedIndex.graph.contains(id)) throw E_INVALIDARG;
        sources.at(source).members.insert(id);
    };
    for (const auto& captured:capturedInstances) {
        const auto index=sources.size();
        if (!sourcesById.emplace(captured.at("id").get<std::string>(),index).second) throw E_INVALIDARG;
        auto* active=activeInstance(captured);
        if (!singleSource && active && (active->at("revision")!=captured.at("revision") ||
            active->at("hash")!=captured.at("hash"))) active=nullptr;
        auto destination=active?*active:preferred && newerInstalledPin(*preferred,captured)?*preferred:captured;
        if (!active) {
            destination["id"]=newStateIdentity();
            destination["elements"]=Json::object();
        }
        sources.push_back({&captured,std::move(destination),active!=nullptr});
        for (const auto& [_,id]:captured.at("elements").items()) addSource(stateUnsigned(id),index);
        if (const auto attachments=captured.find("attachmentIds");attachments!=captured.end())
            for (const auto& id:*attachments) addSource(stateUnsigned(id),index);
    }
    std::vector<edit_mode::SceneEdits> perSourceEdits(sources.size());
    for (const auto& [id,origin]:storedEdits.objects) {
        const auto found=sourcesById.find(origin.instanceId);
        if (found==sourcesById.end()) throw E_INVALIDARG;
        addSource(id,found->second);
        perSourceEdits[found->second].objects.emplace(id,origin);
    }
    if (singleSource) {
        // Older single-source shelf entries may have implicit attachments.
        for (const auto& object:stored.objects) addSource(object.id,0);
    }
    if (objectSources.size()!=stored.objects.size() ||
        std::ranges::any_of(sources,[](const auto& source){return source.members.empty();})) throw E_INVALIDARG;
    try { verifyResources(stored,context.at("resources"),profileRoot,english); }
    catch (const std::wstring&) {
        if (!singleSource || sources.front().destination.at("hash")==capturedInstances.front().at("hash")) throw;
        auto original=capturedInstances.front();
        (void)verifyInstance(original);
        verifyResources(stored,context.at("resources"),profileRoot,english);
    }
    const auto selectedUnits=edit_mode::selectedEditUnits(storedEdits.groups,
        edit_mode::EditGroupIndex(storedEdits.groups),selection);
    if (selectedUnits.size()!=1) throw E_INVALIDARG;
    const SceneIndex beforeIndex(before);
    const auto detailRegistry=detail_scene::readRegistry(beforeInfo);
    if (placement.parent && !detailRegistry.isContent(*placement.parent))
        throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    Insertion result{before};
    std::set<std::string> verifiedOwners;
    edit_mode::SceneEdits resolvedEdits;
    std::map<ObjectId,edit_mode::ItemTooltipTargets> unboundTooltips;
    HelperIds ids;
    auto next=nextId(before);
    const bool displayLinks=hasDisplayLinks(stored);
    const bool useAssetDisplayHelpers=context.value("useAssetDisplayHelpers",false);
    for (std::size_t index=0;index<sources.size();++index) {
        auto& source=sources[index];
        const auto& captured=*source.captured;
        auto& destination=source.destination;
        auto package=verifyInstance(destination);
        if (source.reuseActive) {
            (*activeInstance(captured))["packagePath"]=destination.at("packagePath");
            verifiedOwners.insert(destination.at("id").get<std::string>());
        }
        auto edits=migrateCopyOrigins(stored,perSourceEdits[index],captured,destination,package,verifyInstance,english,&source.members);
        resolvedEdits.objects.merge(edits.objects);
        if (!edits.objects.empty()) throw E_INVALIDARG;
        std::vector<HelperIds> shared;
        if (displayLinks) {
            auto destinationArranged=package.first;
            applyLayout(destinationArranged,package.second,destination.at("layoutId").get<std::string>(),profileRoot);
            auto sourceArranged=destinationArranged;
            const Json* sourceManifest=&package.second;
            std::optional<std::pair<ProbeState,Json>> previous;
            if (destination.at("hash")!=captured.at("hash") || destination.at("revision")!=captured.at("revision")) {
                auto source=captured;
                try {
                    previous=verifyInstance(source);
                    sourceArranged=std::move(previous->first);
                    sourceManifest=&previous->second;
                } catch (const LibraryFailure& failure) {
                    // A newer prefab may still admit the captured object. Keep
                    // its original display graph if its own package is gone.
                    if (failure.code!=HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) &&
                        failure.code!=HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) throw;
                    sourceManifest=nullptr;
                }
            }
            if (sourceManifest) {
                if (previous || destination.at("layoutId")!=captured.at("layoutId"))
                    applyLayout(sourceArranged,*sourceManifest,captured.at("layoutId").get<std::string>(),profileRoot);
                shared=findSharedDisplayReferences(stored,selection,sourceArranged,*sourceManifest,captured);
                auto aliases=resolveSharedDisplayReferences(before,destination,sourceArranged,destinationArranged,package.second,
                    shared,placement.parent,source.sharedHelpers,next);
                ids.merge(aliases);
                if (!aliases.empty()) throw E_INVALIDARG;
                next=std::max(next,source.sharedHelpers.next);
            }
        }
        std::vector<ObjectId> items;
        if (useAssetDisplayHelpers) for (const auto id:source.members) {
            const auto* object=storedIndex.objects.at(id);
            if (!object->custom.item || !object->componentEnabled(ComponentType::Item) || !object->custom.item->tooltip) continue;
            const auto& tooltip=*object->custom.item->tooltip;
            if (tooltip.enabled && !tooltip.displayObjectId && !tooltip.textObjectId) items.push_back(id);
        }
        if (!items.empty()) {
            const auto unavailable=[&] {
                throw std::wstring(english?L"The asset's shared tooltip is not available in this scene.":
                    L"이 장면에서 에셋의 공용 말풍선을 사용할 수 없습니다.");
            };
            const auto* script=assetEditModeDeclaration(package.second.at("assetScripts"));
            if (!script) unavailable();
            const auto declaration=parseAssetMenuDeclaration(*script);
            const auto& tooltip=placement.parent?declaration.detailSceneItemTooltip:declaration.desktopItemTooltip;
            if (!tooltip) unavailable();
            const std::set<ObjectId> required{tooltip->display,tooltip->text};
            auto runtime=instanceObjectIds(destination);
            runtime.insert(source.sharedHelpers.ids.begin(),source.sharedHelpers.ids.end());
            if (placement.parent && source.reuseActive) {
                const auto local=verifiedDetailTooltips(before,destination,package.first,package.second,declaration,profileRoot);
                if (const auto copy=local.find(*placement.parent);copy!=local.end()) {
                    runtime[tooltip->display]=copy->second.display;
                    runtime[tooltip->text]=copy->second.text;
                }
            }
            for (const auto stable:required) {
                const auto found=runtime.find(stable);
                if (found==runtime.end()) {
                    if (placement.parent) unavailable();
                    continue;
                }
                if (beforeIndex.graph.contains(found->second) &&
                    detail_scene::contentAncestor(detailRegistry,beforeIndex.graph,found->second)!=placement.parent)
                    unavailable();
            }
            if (!std::ranges::all_of(required,[&](ObjectId id){return runtime.contains(id);})) {
                auto arranged=package.first;
                applyLayout(arranged,package.second,destination.at("layoutId").get<std::string>(),profileRoot);
                source.tooltipHelpers=prepareAssetDisplayHelpers(before,arranged,required,runtime,next);
                next=std::max(next,source.tooltipHelpers.next);
            }
            const edit_mode::ItemTooltipTargets targets{runtime.at(tooltip->display),runtime.at(tooltip->text)};
            for (const auto id:items) unboundTooltips.emplace(id,targets);
        }
        if (singleSource && newerInstalledPin(destination,captured) && shared.empty() && !context.contains(sharedHelpersKey)) {
            auto migrated=stored;
            auto migratedInfo=storedInfo;
            auto shelf=shelfInstance(destination,migrated,resolvedEdits,true);
            shelf["id"]=captured.at("id");
            migratedInfo["instances"]=Json::array({std::move(shelf)});
            auto edits=resolvedEdits;
            edits.groups=storedEdits.groups;
            for (auto& [_,origin]:edits.objects) origin.instanceId=captured.at("id").get<std::string>();
            edit_mode::writeSceneEditsToJson(migratedInfo,edits);
            rebaseAssetCopyPlayback(migrated,ProbeState{},captured,destination);
            setMetadata(migrated,migratedInfo);
            result.migratedFragment=std::move(migrated);
        }
    }
    const auto detailNames=resolveDetailReferences(context,before,beforeInfo,detailRegistry,beforeIndex,verifiedOwners);
    resolvedEdits.groups=freshGroupIds(storedEdits.groups);
    const auto reused=[&](ObjectId id){return ids.contains(id);};
    if (!ids.empty()) {
        for (const auto& [id,_]:ids) resolvedEdits.objects.erase(id);
        std::erase_if(stored.objects,[&](const auto& object){return reused(object.id);});
        std::erase_if(stored.links,[&](const auto& link){return reused(link.parent) || reused(link.child);});
        std::erase_if(stored.audio.events,[&](const auto& event){return reused(event.objectId);});
        std::erase_if(stored.eventBindings,[&](const auto& event){return reused(event.objectId);});
        HelperIds remaining;
        for (const auto& object:stored.objects) remaining.emplace(object.id,object.id);
        gallery_scene::remapObjects(storedInfo,remaining);
        resource_consumers::remapObjectSources(storedInfo,remaining);
    }
    auto incomingInstances=Json::array();
    std::map<std::pair<std::string,std::string>,std::set<ObjectId>> playbackMembers;
    for (const auto& source:sources) {
        const auto key=std::pair(source.captured->at("assetId").get<std::string>(),source.captured->at("hash").get<std::string>());
        playbackMembers[key].insert(source.members.begin(),source.members.end());
        if (source.reuseActive) {
            auto& active=*activeInstance(*source.captured);
            extendAssetDisplayBaseline(active,source.sharedHelpers);
            extendAssetDisplayBaseline(active,source.tooltipHelpers);
        }
        incomingInstances.push_back(shelfInstance(source.destination,stored,resolvedEdits,!source.reuseActive,&source.members));
    }
    for (const auto& source:sources) {
        const auto key=std::pair(source.captured->at("assetId").get<std::string>(),source.captured->at("hash").get<std::string>());
        const auto found=playbackMembers.find(key);
        if (found==playbackMembers.end()) continue;
        rebaseAssetCopyPlayback(stored,before,*source.captured,source.destination,&found->second);
        playbackMembers.erase(found);
    }
    storedInfo["instances"]=std::move(incomingInstances);
    edit_mode::writeSceneEditsToJson(storedInfo,resolvedEdits);
    setMetadata(stored,storedInfo);

    auto& candidate=result.scene;
    candidate.nextObjectId=std::max(candidate.nextObjectId,next);
    auto count=stored.objects.size();
    for (const auto& source:sources) count+=source.sharedHelpers.added.size()+source.tooltipHelpers.added.size();
    detail_scene::model_detail::makeRoomForObjects(candidate,count);
    std::optional<Object> parentPose;
    if (placement.parent) {
        const auto poses=resolveTransformPaths(beforeIndex.graph,std::span(&*placement.parent,1),
            [&](ObjectId id,const Object*) -> std::optional<Object> {return beforeIndex.objects.at(id)->transform;});
        if (!poses) throw E_INVALIDARG;
        parentPose=poses->at(*placement.parent);
    }
    const auto centre=selectionCentre(stored,selection);
    const auto layer=parentPose?parentPose->sortingLayer:edit_mode::Placement{}.sortingLayer;
    const auto highlight=layer==SortingLayer::Inventory || layer==SortingLayer::InventoryHighlight?
        SortingLayer::InventoryHighlight:SortingLayer::DesktopHighlight;
    std::set<ObjectId> rootIds;
    for (auto& object:stored.objects) {
        const auto fresh=reserveObjectId(candidate.nextObjectId);
        const bool root=!storedIndex.graph.parent(object.id);
        if (!ids.emplace(object.id,fresh).second) throw E_INVALIDARG;
        if (selection.contains(object.id)) result.selection.insert(fresh);
        // Keep the item's internal paint order until finalizeManagedOrders
        // allocates fresh labels in the same layer as a newly created object.
        object.transform.sortingLayer=item_detail::isHighlight(object.transform.sortingLayer)?highlight:layer;
        if (root) {
            rootIds.insert(fresh);
            auto& pose=object.transform;
            pose.x+=placement.localPoint.x-centre.x;
            pose.y+=placement.localPoint.y-centre.y;
            pose.monitorId=placement.monitorId;
            if (parentPose) pose=relativeTransform(pose,*parentPose);
        }
        auto& action=object.basic.clickAction;
        if (action && action->type==LaunchType::DetailScene) {
            const auto target=detailNames.find(action->path);
            if (target!=detailNames.end() && !target->second.empty()) action->path=target->second;
            else {
                action.reset();
                object.disabledComponents.erase(ComponentType::ClickAction);
                result.omittedSceneLinks=true;
            }
        }
    }
    remapScene(stored,ids);
    const auto incoming=metadata(stored);
    for (std::size_t index=0;index<sources.size();++index) {
        const auto& source=sources[index];
        auto copyOwner=incoming.at("instances").at(index);
        if (source.reuseActive) {
            auto& instances=beforeInfo.at("instances");
            const auto active=std::ranges::find_if(instances,[&](const auto& instance) {
                return instance.at("id")==copyOwner.at("id");
            });
            if (active==instances.end()) throw E_INVALIDARG;
            if (const auto attached=copyOwner.find("attachmentIds");attached!=copyOwner.end())
                for (const auto& id:*attached) (*active)["attachmentIds"].push_back(id);
        } else {
            extendAssetDisplayBaseline(copyOwner,source.sharedHelpers);
            extendAssetDisplayBaseline(copyOwner,source.tooltipHelpers);
            beforeInfo.at("instances").push_back(std::move(copyOwner));
        }
    }
    auto edits=edit_mode::readSceneEditsFromJson(beforeInfo);
    auto addedEdits=edit_mode::readSceneEditsFromJson(incoming);
    edits.objects.merge(addedEdits.objects);
    edits.groups.merge(addedEdits.groups);
    if (!addedEdits.objects.empty() || !addedEdits.groups.empty()) throw E_INVALIDARG;
    edit_mode::writeSceneEditsToJson(beforeInfo,edits);
    mergeObjectSources(beforeInfo,incoming);
    std::set<std::wstring> existingImages;
    for (const auto& object:before.objects) if (object.basic.image && !object.basic.image->path.empty())
        existingImages.insert(imageVisualIdentity(object.basic.image->path));
    for (const auto& object:stored.objects) {
        gallery_scene::assignObjectLayer(beforeInfo,object,gallery_scene::copyObjectLayer(incoming,object));
        if (!object.basic.image || object.basic.image->path.empty()) continue;
        const auto& path=object.basic.image->path;
        const auto key=imageVisualIdentity(path);
        const auto visual=imageVisualFor(stored.imageVisuals,path);
        if (existingImages.contains(key)) {
            if (imageVisualFor(before.imageVisuals,path)!=visual) result.retainedSharedImageVisuals=true;
        } else if (!visual.isDefault()) candidate.imageVisuals.try_emplace(key,visual);
    }
    for (auto& source:sources) {
        appendAssetDisplayHelpers(candidate,std::move(source.sharedHelpers));
        appendAssetDisplayHelpers(candidate,std::move(source.tooltipHelpers));
    }
    setMetadata(candidate,beforeInfo);
    candidate.objects.insert(candidate.objects.end(),
        std::make_move_iterator(stored.objects.begin()),std::make_move_iterator(stored.objects.end()));
    candidate.links.insert(candidate.links.end(),stored.links.begin(),stored.links.end());
    if (placement.parent) for (const auto id:rootIds) candidate.links.push_back({*placement.parent,id});
    if (!unboundTooltips.empty()) {
        std::map<ObjectId,edit_mode::ItemTooltipTargets> bindings;
        for (const auto& [id,targets]:unboundTooltips) bindings.emplace(ids.at(id),targets);
        edit_mode::bindAuthoredItemTooltips(candidate,bindings);
        for (const auto& object:candidate.objects) if (const auto found=bindings.find(object.id);found!=bindings.end()) {
            const auto& tooltip=object.custom.item->tooltip;
            if (!tooltip || tooltip->displayObjectId!=found->second.display || tooltip->textObjectId!=found->second.text)
                throw E_ACCESSDENIED;
        }
    }
    mergeAssetParticleState(candidate,stored);
    mergeAssetAudioState(candidate,stored);
    finalizeManagedOrders(before,candidate);
    edit_mode::validateGroupStructure(candidate,edits.groups);
    if (const auto hr=validateSceneContent(candidate,false);FAILED(hr)) throw hr;
    return result;
}
} // namespace object_library
