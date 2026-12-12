// Included after the ObjectEditor controller and its field planners.
namespace {
using SectionPasteJson=nlohmann::json;

std::string_view sectionPasteField(const SectionPasteJson& match) {
    return match.at("field").get_ref<const std::string&>();
}

bool sectionPasteGridField(std::string_view field) {
    return field=="objectGroup.countX" || field=="objectGroup.countY" ||
        field=="objectGroup.spaceX" || field=="objectGroup.spaceY";
}

bool sectionPasteSizeField(std::string_view field) {
    return field=="object.width" || field=="object.height" ||
        field==objectEditorSizeRatioField || field==objectEditorSizePercentField;
}

double sectionPasteNumber(const SectionPasteJson& value) {
    if (!value.is_number()) throw E_INVALIDARG;
    const auto number=value.get<double>();
    if (!std::isfinite(number)) throw E_INVALIDARG;
    return number;
}

std::optional<std::string> sectionClipboardImageStorageKey(const std::filesystem::path& root,
    const std::filesystem::path& path) {
    if (root.empty() || !path.is_absolute() || path.native().find(L'\0')!=std::wstring::npos) return {};
    std::error_code error;
    if (!std::filesystem::is_regular_file(profile_detail::ioPath(path),error)) return {};
    try {
        if (auto retained=asset_resource_paths::retainedImageCacheKey(root,path)) return retained;
        if (auto managed=managedImageKey(root/L"images",path)) {
            profile_detail::ordinaryPath(root,path);
            return "profile-image:"+*managed;
        }
    } catch (HRESULT) {}
    return {};
}

bool sectionClipboardGallerySourceCurrent(const std::filesystem::path& root,
    const std::filesystem::path& path,const SectionPasteJson& source) {
    const auto& key=source.at("galleryKey").get_ref<const std::string&>();
    const auto& owner=source.at("galleryAssetId").get_ref<const std::string&>();
    try {
        if (owner==gallery_profile::currentOwner) {
            const auto item=custom_resources::identify(root,"image",path);
            return item && custom_resources::imageKey(*item)==key;
        }
        return std::ranges::any_of(asset_resource_repository::list(root),[&](const auto& item) {
            return item.kind=="image" && item.galleryVisible && item.assetId==owner &&
                profile_detail::same(item.path,path) &&
                gallery_profile::qualify(owner,item.galleryImageId.empty()?item.normalizedName:item.galleryImageId)==key;
        });
    } catch (HRESULT) { return false; }
      catch (const SectionPasteJson::exception&) { return false; }
}

double sectionPasteGridInput(std::string_view field,const SectionPasteJson& value) {
    const auto number=sectionPasteNumber(value);
    if (number!=std::trunc(number) ||
        ((field=="objectGroup.countX" || field=="objectGroup.countY")&&(number<1 || number>stateLimits::objects)))
        throw E_BOUNDS;
    return number;
}

SceneSnapshot::Ref sectionPasteApplyPatch(const SceneSnapshot::Ref& before,UserEditPatch&& patch) {
    auto next=before;
    if (!patch.objects.empty() || patch.libraryMetadata)
        next=next->patch(patch.objects,std::move(patch.libraryMetadata),before->generation());
    for (auto& [id,options]:patch.instances)
        next=next->patchObjectsAndOptions({},id,std::move(options),before->generation());
    if (patch.changesInstance && patch.instances.empty())
        next=next->patchObjectsAndOptions({},patch.instanceId,std::move(patch.instance),before->generation());
    if (patch.imageVisuals)
        next=next->withImageVisuals(std::move(*patch.imageVisuals),before->generation());
    return next;
}

void sectionPasteValidateObjectChanges(const SceneSnapshot& before,const ObjectGraph& graph,
    const std::vector<SavedObject>& objects) {
    if (objects.empty()) return;
    std::map<ObjectId,const SavedObject*> replacements;
    std::vector<ObjectId> changed;
    for (const auto& object:objects) {
        const auto* previous=before.object(object.id);
        if (!previous || !replacements.emplace(object.id,&object).second) throw E_INVALIDARG;
        if (before.editGroupIndex().parent(object.id)) {
            const auto& pose=object.transform;
            const auto& old=previous->transform;
            if (!directEditExposure(object) || !pose.leftClickAllowed || pose.position!=old.position ||
                pose.sortingLayer!=old.sortingLayer || pose.monitorId!=old.monitorId ||
                pose.behindDesktopIcons!=old.behindDesktopIcons) throw E_ACCESSDENIED;
        }
        changed.push_back(object.id);
    }
    const auto world=resolveTransformPaths(graph,changed,[&](ObjectId id,const Object*) -> std::optional<Object> {
        if (const auto found=replacements.find(id);found!=replacements.end()) return found->second->transform;
        if (const auto* object=before.object(id)) return object->transform;
        return std::nullopt;
    });
    if (!world) throw E_INVALIDARG;
    validateAffectedSceneTransformPaths(before,graph,*world,objects);
}

std::set<ObjectId> sectionPasteConfiguredTargets(const UserEditBindingPlan& bindings,const SceneSnapshot& snapshot,
    const std::set<ObjectId>& editSelection,std::string_view target,bool size,bool groupTarget,bool groupMembers) {
    const bool group=editSelection.size()==1 && objectEditorPublicGroup(bindings,snapshot,*editSelection.begin());
    if (group && !groupTarget && !size && !target.empty()) throw E_ACCESSDENIED;
    if (groupTarget && !group) throw E_ACCESSDENIED;
    const auto targets=objectEditorTransformTargets(bindings,snapshot,editSelection,target,size || groupTarget,groupMembers);
    if (targets.empty() || std::ranges::any_of(targets,[&](auto id) {
        const auto* object=snapshot.object(id);
        return !object || (target=="item"?!objectEditorItemAllowed(bindings,*object):!userEditObjectExposed(bindings,*object));
    })) throw E_ACCESSDENIED;
    return targets;
}

void sectionPastePrepareGeometry(const SceneSnapshot& snapshot,const ObjectGraph& graph,UserEditPatch& patch,
    const UserEditImageResize* imageResize=nullptr) {
    // Prepare only the changed text and any fixed-text ancestor discovered by
    // the ordinary ObjectEditor geometry planner.
    std::map<ObjectId,SceneObject> prepared;
    const auto needsLayout=[&](const SavedObject& saved) {
        if (!saved.basic.text) return false;
        const auto cached=prepared.find(saved.id);
        return cached==prepared.end() || cached->second.basic.text!=saved.basic.text;
    };
    for (;;) {
        for (const auto& saved:patch.objects) {
            if (!needsLayout(saved)) continue;
            auto live=restoreObject(saved);
            std::wstring error;
            if (const auto code=prepareObjectText(live,error,false,true);FAILED(code)) throw code;
            prepared.insert_or_assign(saved.id,std::move(live));
        }
        std::vector<SceneObject> layouts;
        layouts.reserve(prepared.size());
        for (const auto& [_,object]:prepared) layouts.push_back(object);
        const auto code=prepareUserEditGeometry(snapshot,patch,layouts,graph,imageResize);
        if (code==E_PENDING && std::ranges::any_of(patch.objects,needsLayout)) continue;
        if (FAILED(code)) throw code;
        return;
    }
}
}

ObjectEditorSectionChangePlan Probe::planObjectEditorSectionPaste(const nlohmann::json& command,
    const nlohmann::json& matches,const SceneEditSystem::Images* preparedImages) {
    const auto surface=command.value("surface",std::string{});
    if (surface!="editor" && surface!="imagePreview")
        return planObjectEditorSectionImagePaste(command,matches);
    ObjectEditorSectionChangePlan plan;
    const auto before=sceneHistory_.acceptedSnapshot();
    if (!before || !userEditBindings_ || objectEditorIds_.empty() || !editModeChangeReady() ||
        sceneHistory_.hasPreview()) return plan;
    const bool query=command.at("action")=="objectEditor.sectionClipboard.query";
    auto staged=before;
    auto bindings=userEditBindings_;
    std::optional<PublicObjectGroupSession> gridSession;
    std::optional<ObjectGraph> stagedGraph;
    const auto graph=[&]() -> const ObjectGraph& { return stagedGraph?*stagedGraph:sceneManager_.graph(); };
    std::set<ObjectId> affected;
    struct SizeProjection {
        std::string target;
        std::vector<ObjectEditorSizeSource> sources;
        ObjectEditorSizeStates states;
    };
    std::vector<SizeProjection> sizeProjections;
    const auto selected=objectEditorIds_.size()==1?std::optional(*objectEditorIds_.begin()):std::nullopt;
    auto root=selected?objectEditorPublicGroup(*bindings,*before,*selected):std::nullopt;
    bool topologyChanged=false;
    const auto profileRoot=stateFile_.empty()?std::filesystem::path(favoritesPath()).parent_path():
        std::filesystem::path(stateFile_).parent_path();

    const auto record=[&](std::size_t count,auto evaluate) {
        try { evaluate(); plan.applicable+=count; }
        catch (HRESULT) { plan.skipped+=count; }
        catch (const SectionPasteJson::exception&) { plan.skipped+=count; }
    };
    const auto install=[&](edit_mode::SceneChange change) {
        if (FAILED(change.code)) throw change.code;
        if (!change.candidate) return;
        auto& candidate=*change.candidate;
        auto replacement=SceneSnapshot::fromState(candidate);
        const bool newGraph=candidate.links!=staged->header().links || candidate.objects.size()!=staged->size() ||
            std::ranges::any_of(candidate.objects,[&](const auto& object) { return !staged->object(object.id); });
        if (newGraph) stagedGraph=std::move(edit_mode::scene_detail::SceneIndex(candidate).graph);
        if (auto projected=projectPortableEditBindings(*bindings,*staged,*replacement,candidate))
            bindings=std::move(projected);
        affected.merge(change.affected);
        staged=std::move(replacement);
        topologyChanged=true;
    };
    const auto apply=[&](UserEditPatch patch,bool propagateDefaults,const UserEditImageResize* imageResize=nullptr) {
        if (FAILED(patch.code)) throw patch.code;
        for (auto& object:patch.objects) normalizeObjectTransform(object.transform);
        if (!query && (patch.requiresTextPreparation || imageResize))
            sectionPastePrepareGeometry(*staged,graph(),patch,imageResize);
        sectionPasteValidateObjectChanges(*staged,graph(),patch.objects);
        std::set<ObjectId> changed;
        for (const auto& object:patch.objects) changed.insert(object.id);
        auto next=sectionPasteApplyPatch(staged,std::move(patch));
        if (propagateDefaults && root && !changed.empty() && std::ranges::any_of(changed,[&](ObjectId id) {
            return objectEditorPublicGroupDefaultTarget(*staged,root->group->templateId,id);
        })) {
            auto candidate=next->materialize();
            auto change=resetPublicObjectGroup(candidate,*selected);
            reconcilePublicObjectGroupStructure(staged->materialize(),candidate,*selected,change);
            change.includeAffected(changed);
            edit_mode::scene_detail::prepareWithMembers(candidate,SceneCandidateEncoding::DeferToCommit);
            install({S_OK,std::move(candidate),std::move(changed)});
        } else {
            affected.merge(changed);
            staged=std::move(next);
        }
    };

    // A single resize consumes both dimensions and spacings, so intermediate
    // grid sizes never remove a cell that the final shape would retain.
    auto grid=std::vector<const SectionPasteJson*>{};
    for (const auto& match:matches) {
        const auto field=sectionPasteField(match);
        if (sectionPasteGridField(field)) grid.push_back(&match);
        if (field!="objectGroup.prefabType") continue;
        record(1,[&] {
            if (!root || !selected || selectionManager_.ids()!=objectEditorIds_) throw E_ACCESSDENIED;
            const auto& value=match.at("value").get_ref<const std::string&>();
            if (value==root->group->publicPrefab->prefabId) return;
            const auto* recipe=editModeGroupMemberRecipe(*root->policy,*root->recipe->objectGroup,value);
            if (!recipe) throw E_ACCESSDENIED;
            const auto& origin=staged->editModeEdits().objects.at(*selected);
            const auto destination=edit_mode::ObjectOrigin{origin.instanceId,
                {root->policy->assetId,root->policy->revision,recipe->id}};
            auto content=edit_mode::preparePrefabConversionContent(*root->policy,*recipe,objectEditorEnglish(appSettings_));
            auto nextGridSession=sceneHistory_.objectGroupSession();
            install(edit_mode::convertScenePrefab(staged->materialize(),editModeSceneScope(),*selected,destination,
                std::move(content),{},{},true,SceneCandidateEncoding::DeferToCommit,&nextGridSession));
            gridSession=std::move(nextGridSession);
            root=objectEditorPublicGroup(*bindings,*staged,*selected);
        });
        if (query && plan.canApply()) return plan;
    }
    if (!grid.empty()) {
        std::vector<std::pair<std::string_view,double>> values;
        for (const auto* match:grid) {
            const auto name=sectionPasteField(*match);
            try { values.emplace_back(name,sectionPasteGridInput(name,match->at("value"))); }
            catch (HRESULT) { ++plan.skipped; }
        }
        if (!values.empty()) record(values.size(),[&] {
            if (!selected || !objectEditorPublicGroup(*userEditBindings_,*before,*selected) ||
                selectionManager_.ids()!=objectEditorIds_) throw E_ACCESSDENIED;
            const auto* object=staged->object(*selected);
            if (!object || !object->custom.objectGroup || !object->custom.objectGroup->publicPrefab) throw E_ACCESSDENIED;
            const auto& old=*object->custom.objectGroup;
            auto countX=old.countX,countY=old.countY;
            auto spaceX=old.spaceX,spaceY=old.spaceY;
            for (const auto& [field,value]:values) {
                if (field=="objectGroup.countX") countX=static_cast<unsigned>(value);
                else if (field=="objectGroup.countY") countY=static_cast<unsigned>(value);
                else if (field=="objectGroup.spaceX") spaceX=value;
                else spaceY=value;
            }
            if (countX==old.countX && countY==old.countY && spaceX==old.spaceX && spaceY==old.spaceY) return;
            auto candidate=staged->materialize();
            auto nextGridSession=gridSession?*gridSession:sceneHistory_.objectGroupSession();
            auto change=resizePublicObjectGroup(candidate,*selected,countX,countY,spaceX,spaceY,&nextGridSession);
            reconcilePublicObjectGroupStructure(staged->materialize(),candidate,*selected,change);
            std::set<ObjectId> changed{*selected};change.includeAffected(changed);
            edit_mode::scene_detail::prepareWithMembers(candidate,SceneCandidateEncoding::DeferToCommit);
            install({S_OK,std::move(candidate),std::move(changed)});
            gridSession=std::move(nextGridSession);
        });
        if (selected) root=objectEditorPublicGroup(*bindings,*staged,*selected);
        if (query && plan.canApply()) return plan;
    }

    std::map<std::pair<std::string,bool>,std::vector<const SectionPasteJson*>> sizes;
    for (const auto& match:matches) {
        const auto field=sectionPasteField(match);
        if (field=="objectGroup.prefabType" || sectionPasteGridField(field)) continue;
        const auto target=match.value("target",std::string{});
        const auto groupTarget=match.value("groupTargetTransform",false);
        if (sectionPasteSizeField(field)) {
            sizes[{target,groupTarget}].push_back(&match);
            continue;
        }
        record(1,[&] {
            const auto& value=match.at("value");
            const auto& admitted=match.at("row");
            if (const auto transform=std::ranges::find_if(objectEditorTransformFields,
                [&](const auto& entry) { return field==entry.field; });transform!=std::end(objectEditorTransformFields)) {
                const auto targets=sectionPasteConfiguredTargets(*bindings,*staged,objectEditorIds_,target,false,groupTarget,objectEditorGroupMembers_);
                if (transform->property==ProjectProperty::Scale &&
                    (!target.empty() || objectEditorIncludesPublicGroup(*staged,targets))) throw E_ACCESSDENIED;
                SceneTransformEditRequest request;
                request.field=transform->property;
                request.value=sectionPasteNumber(value);
                request.localSpace=groupTarget || objectEditorUsesLocalItemTransform(*staged,graph(),targets,target);
                request.slotPositionPercent=sceneTransformPositionField(*request.field) &&
                    objectEditorPositionSlot(*staged,graph(),targets,target).has_value();
                if (sceneTransformPositionField(*request.field) &&
                    request.slotPositionPercent!=admitted.value("positionPercent",false)) throw E_ACCESSDENIED;
                auto transformPlan=planSceneTransformEdit(*staged,graph(),targets,request);
                UserEditPatch patch; patch.objects=std::move(transformPlan.objects);
                apply(std::move(patch),groupTarget);
                return;
            }
            if (field==slotItemSizeLinkedField || field==imageNineSliceBorderDensityField) {
                if (!selected) throw E_ACCESSDENIED;
                const auto id=objectEditorDefaultsTarget(*bindings,*staged,*selected);
                if (!objectEditorUsesSlot(*bindings,*staged,id)) throw E_ACCESSDENIED;
                UserEditPatch patch;
                if (field==slotItemSizeLinkedField) {
                    if (target!="item" || !value.is_boolean()) throw E_INVALIDARG;
                    const auto enabled=value.get<bool>();
                    if (enabled && !objectEditorCanLinkSlotItemSize(*bindings,*staged,graph(),id)) throw E_ACCESSDENIED;
                    const auto* link=activeSlotItemSizeLink(*staged,graph(),id);
                    if (enabled==(link && link->sizeEnabled)) return;
                    patch.objects.push_back(planSlotItemSizeLink(*staged,graph(),id,enabled));
                } else {
                    if (target!="slot") throw E_ACCESSDENIED;
                    const auto* slot=staged->object(id);
                    if (!slot || !objectEditorSlotNineSliceImage(*slot)) throw E_ACCESSDENIED;
                    const auto density=sectionPasteNumber(value);
                    if (density<0 || density>slotBorderDensityMax) throw E_BOUNDS;
                    auto updated=*slot;
                    auto& slice=updated.basic.image->nineSlice;
                    if (slice.borderDensity==density) return;
                    if (!applyImageNineSlicePatch(slice,{ImageNineSliceProperty::BorderDensity,density})) throw E_INVALIDARG;
                    patch.libraryMetadata=gallery_scene::libraryMetadataWithUpdatedNineSlice(*staged,*slot,slice);
                    patch.objects.push_back(std::move(updated));
                }
                apply(std::move(patch),true);
                return;
            }

            auto row=objectEditorField(*bindings,*staged,objectEditorIds_,field,target,objectEditorGroupMembers_);
            if (row.is_null() || row.value("disabled",false) || row.at("targets")!=admitted.at("targets")) throw E_ACCESSDENIED;
            if (!row.value("mixed",false) && row.at("value")==value) return;
            auto patch=evaluateObjectEditorField(*bindings,*staged,row,value);
            if (FAILED(patch.code)) throw patch.code;
            std::optional<UserEditImageResize> imageResize;
            bool deferImageGeometry=false;
            if (field=="image.path") {
                const auto defaults=objectEditorGalleryDefaults(row);
                const bool slotOnly=defaults && objectEditorUsesSlotImageGallery(row,*defaults);
                const auto& encoded=value.get_ref<const std::string&>();
                SectionPasteJson intent={{"value",value},{"targets",row.at("targets")}};
                std::set<ObjectId> targets;
                if (!resource_layers::imageField(*bindings,intent,targets)) throw E_ACCESSDENIED;
                SectionPasteJson gallerySource;
                const asset_gallery::Image* skin{};
                if (!encoded.empty()) {
                    const auto path=profile_detail::path(encoded);
                    const auto storageKey=sectionClipboardImageStorageKey(profileRoot,path);
                    const auto source=match.find("clipboardImageSource");
                    if (!storageKey || source==match.end() || source->at("storageKey")!=*storageKey)
                        throw E_ACCESSDENIED;
                    if (slotOnly) {
                        skin=defaults->slotSkin(path);
                        if (!skin) throw E_ACCESSDENIED;
                        gallerySource={{"galleryKey",gallery_profile::qualify(defaults->assetId,skin->id)},
                            {"galleryAssetId",defaults->assetId}};
                    } else if (source->contains("gallery") &&
                        sectionClipboardGallerySourceCurrent(profileRoot,path,source->at("gallery"))) {
                        gallerySource=source->at("gallery");
                    }
                    intent["sourceImage"]=source->at("provenance");
                    if (defaults) for (auto& object:patch.objects) {
                        const auto* previous=staged->object(object.id);
                        if (previous)
                            asset_gallery::applyNineSliceDefault(object,*defaults,
                                previous->basic.image?&*previous->basic.image:nullptr);
                    }
                    const bool differentImage=std::ranges::any_of(patch.objects,[&](const SavedObject& object) {
                        const auto* previous=staged->object(object.id);
                        return targets.contains(object.id) && previous && object.basic.image &&
                            !sceneSlotForItem(*staged,graph(),object.id) &&
                            (!previous->basic.image || previous->basic.image->path!=object.basic.image->path);
                    });
                    if (!query && differentImage) {
                        if (preparedImages) {
                            const auto image=preparedImages->find(path.wstring());
                            if (image==preparedImages->end() || !image->second || isMissingResourceImage(*image->second))
                                throw E_FAIL;
                            imageResize=UserEditImageResize{targets,image->second->originalWidth(),image->second->originalHeight()};
                        } else deferImageGeometry=true;
                    }
                } else if (slotOnly) throw E_ACCESSDENIED;
                if (imageResize && !gallerySource.is_null()) {
                    for (auto& object:patch.objects) normalizeObjectTransform(object.transform);
                    sectionPastePrepareGeometry(*staged,graph(),patch,&*imageResize);
                    imageResize.reset();
                }
                auto metadata=SectionPasteJson::parse(patch.libraryMetadata && !patch.libraryMetadata->empty()?
                    *patch.libraryMetadata:staged->serializeLibraryMetadata(staged->metadataRoot()));
                if (!gallerySource.is_null()) {
                    resource_layers::clearResourceImageSelections(metadata,targets);
                    gallery_scene::record(metadata,patch.objects,targets,gallerySource,[&](ObjectId id) { return staged->object(id); });
                    patch.libraryMetadata=metadata.dump();
                } else if (resource_layers::recordImageSelection(metadata,targets,intent,resource_layers::studioHost))
                    patch.libraryMetadata=metadata.dump();
            }
            apply(std::move(patch),true,imageResize?&*imageResize:nullptr);
            plan.needsImageGeometry|=deferImageGeometry;
        });
        if (selected) root=objectEditorPublicGroup(*bindings,*staged,*selected);
        if (query && plan.canApply()) return plan;
    }

    for (const auto& [scope,entries]:sizes) {
        const auto& [target,groupTarget]=scope;
        const SectionPasteJson* ratio{}, *percent{}, *width{}, *height{};
        for (const auto* entry:entries) {
            const auto field=sectionPasteField(*entry);
            if (field==objectEditorSizeRatioField) ratio=entry;
            else if (field==objectEditorSizePercentField) percent=entry;
            else if (field=="object.width") width=entry;
            else height=entry;
        }
        std::optional<SceneObjectSize> requestedRatio;
        std::optional<double> requestedScale,requestedWidth,requestedHeight;
        const auto sizedValue=[&](const SectionPasteJson* match,auto parse) {
            if (!match) return;
            try { parse(match->at("value")); }
            catch (HRESULT) { ++plan.skipped; }
            catch (const SectionPasteJson::exception&) { ++plan.skipped; }
        };
        sizedValue(ratio,[&](const auto& value) {
            const SceneObjectSize shape{sectionPasteNumber(value.at("width")),sectionPasteNumber(value.at("height"))};
            if (!resize_geometry::valid(shape) || std::min(shape.first,shape.second)<0.01) throw E_BOUNDS;
            requestedRatio=shape;
        });
        sizedValue(percent,[&](const auto& value) {
            const auto number=sectionPasteNumber(value);
            if (number<0 || number>objectEditorSizePercentMax || number!=std::trunc(number)) throw E_BOUNDS;
            requestedScale=number/100;
        });
        sizedValue(width,[&](const auto& value) {
            const auto number=sectionPasteNumber(value);
            if (!validSceneTransformInput(ProjectProperty::Width,number)) throw E_BOUNDS;
            requestedWidth=number;
        });
        sizedValue(height,[&](const auto& value) {
            const auto number=sectionPasteNumber(value);
            if (!validSceneTransformInput(ProjectProperty::Height,number)) throw E_BOUNDS;
            requestedHeight=number;
        });
        const auto count=std::size_t(bool(requestedWidth))+bool(requestedHeight)+bool(requestedRatio)+bool(requestedScale);
        if (!count) continue;
        record(count,[&] {
            const auto targets=sectionPasteConfiguredTargets(*bindings,*staged,objectEditorIds_,target,true,groupTarget,objectEditorGroupMembers_);
            SceneTransformEditRequest request;
            request.resizeLinkedSlot=target=="slot" && std::ranges::all_of(targets,[&](ObjectId id) {
                return objectEditorCanDriveSlotSize(*bindings,*staged,graph(),id,target) &&
                    canEditSceneTransformSize(*staged,graph(),*staged->object(id),true);
            });
            std::optional<SizeProjection> sizeProjection;
            request.localSpace=groupTarget || root.has_value() || target=="item" ||
                objectEditorUsesLocalItemTransform(*staged,graph(),targets,target);
            if (requestedRatio || requestedScale) {
                auto sources=objectEditorSizeSources(*bindings,*staged,graph(),targets,target);
                if (sources.empty()) throw E_ACCESSDENIED;
                auto basis=objectEditorSizeBases_.at(objectEditorTargetIndex(target));
                const bool sameSources=basis.sources==sources;
                if (!sameSources) basis.rebind(sources);
                basis.synchronize(objectEditorSizes(*staged,targets));
                for (const auto& source:sources) {
                    auto& state=basis.states.at(source.target);
                    const auto ratio=requestedRatio.value_or(state.ratio);
                    const auto scale=requestedScale.value_or(state.scale);
                    const auto size=ratio==state.ratio && scale==state.scale?std::optional(state.size):
                        resize_geometry::scaledSizeForAreaReference(source.size,ratio,scale);
                    if (!size) throw E_BOUNDS;
                    state={*size,ratio,scale};
                    request.sizes.emplace(source.target,*size);
                }
                sizeProjection=SizeProjection{target,std::move(sources),std::move(basis.states)};
            } else if (requestedWidth && requestedHeight) {
                for (const auto id:targets) request.sizes.emplace(id,SceneObjectSize{*requestedWidth,*requestedHeight});
            } else {
                request.field=requestedWidth?ProjectProperty::Width:ProjectProperty::Height;
                request.value=requestedWidth?*requestedWidth:*requestedHeight;
            }
            auto transformPlan=planSceneTransformEdit(*staged,graph(),targets,request);
            UserEditPatch patch; patch.objects=std::move(transformPlan.objects);
            // Keep the approved size pair together. The final scene candidate
            // prepares text and ChildSize dependencies for these transforms.
            apply(std::move(patch),root.has_value());
            if (sizeProjection) sizeProjections.push_back(std::move(*sizeProjection));
        });
        if (selected) root=objectEditorPublicGroup(*bindings,*staged,*selected);
        if (query && plan.canApply()) return plan;
    }

    if (staged!=before) {
        plan.change.candidate=staged->materialize();
        plan.matches=matches;
        plan.change.affected=std::move(affected);
        plan.change.holdObjectEditor=topologyChanged;
        plan.change.groupSession=std::move(gridSession);
    }
    if (!sizeProjections.empty()) plan.publishSizes=[this,session=objectEditorSession_,version=objectEditorVersion_,
        projections=std::move(sizeProjections)]() mutable {
        const auto accepted=sceneHistory_.acceptedSnapshot();
        if (!accepted || !userEditBindings_ || session!=objectEditorSession_ || version!=objectEditorVersion_) return;
        for (auto& projection:projections) {
            const auto targets=objectEditorTransformTargets(*userEditBindings_,*accepted,objectEditorIds_,projection.target,true,objectEditorGroupMembers_);
            if (objectEditorSizeSources(*userEditBindings_,*accepted,sceneManager_.graph(),targets,projection.target)!=projection.sources ||
                std::ranges::any_of(projection.states,[&](const auto& entry) {
                    const auto* object=accepted->object(entry.first);
                    return !object || entry.second.size!=SceneObjectSize{object->transform.width,object->transform.height};
                })) continue;
            auto& basis=objectEditorSizeBases_.at(objectEditorTargetIndex(projection.target));
            basis.rebind(std::move(projection.sources));
            basis.states=std::move(projection.states);
        }
    };
    return plan;
}

void Probe::applyObjectEditorSectionChange(nlohmann::json command,ObjectEditorSectionChangePlan plan,
    std::function<void(HRESULT,std::size_t,std::size_t)> complete) {
    if (!objectEditorSectionClipboardCurrent(command) || !editModeChangeReady()) {
        complete(HRESULT_FROM_WIN32(ERROR_CANCELLED),0,plan.skipped);
        return;
    }
    const bool repaintOnFailure=plan.change.candidate && command.value("surface",std::string{})=="imageStyle" &&
        activeObjectEditorImageStylePreview();
    struct Receipt {
        std::size_t applied,skipped;
        std::function<void()> publishSizes;
    };
    const auto receipt=std::make_shared<Receipt>(Receipt{plan.applicable,plan.skipped,std::move(plan.publishSizes)});
    const auto finish=[this,receipt,repaintOnFailure,complete](HRESULT code) {
        try {
            if (SUCCEEDED(code)) {
                if (receipt->publishSizes) receipt->publishSizes();
                refreshObjectEditor(true);
            } else if (repaintOnFailure && stateReady_ && !closing_ && !closeRequested_ && !restoring_)
                synchronizeScene(SceneSync::EditorPreview);
        } catch (...) {}
        complete(code,SUCCEEDED(code)?receipt->applied:0,receipt->skipped);
    };
    if (!plan.change.candidate) {
        finish(plan.canApply()?S_OK:E_ACCESSDENIED);
        return;
    }
    if (command.value("surface",std::string{})=="imageStyle") clearObjectEditorImageStylePreview(false);
    const auto& action=command.at("action");
    const bool itemAction=action=="objectEditor.sectionClipboard.deleteItem" || action=="objectEditor.sectionClipboard.ejectItem";
    const auto itemTarget=itemAction?objectEditorSectionSlotItemTarget(command):std::nullopt;
    plan.change.stillCurrent=[this,command,itemAction,itemTarget] {
        return itemAction?itemTarget && objectEditorSectionSlotItemTarget(command)==itemTarget:
            objectEditorSectionClipboardCurrent(command);
    };
    if (command.at("action")=="objectEditor.sectionClipboard.paste" && !plan.matches.empty()) {
        const auto matched=plan.matches.size();
        const auto inspected=plan.applicable+plan.skipped;
        const auto excluded=inspected>matched?inspected-matched:0;
        if (plan.needsImageGeometry) {
            plan.change.finalizePreparedImages=[this,command,matches=plan.matches,receipt,excluded](
                edit_mode::SceneChange& pending,const SceneEditSystem::Images& images) {
                auto ready=planObjectEditorSectionPaste(command,matches,&images);
                receipt->applied=ready.applicable;
                receipt->skipped=ready.skipped+excluded;
                receipt->publishSizes=std::move(ready.publishSizes);
                if (!ready.canApply()) return E_ACCESSDENIED;
                pending.candidate=ready.change.candidate?std::move(*ready.change.candidate):
                    sceneHistory_.acceptedSnapshot()->materialize();
                pending.affected=std::move(ready.change.affected);
                pending.groupSession=std::move(ready.change.groupSession);
                pending.holdObjectEditor=ready.change.holdObjectEditor;
                return S_OK;
            };
        }
        plan.change.imagePreparationFailed=[this,command,complete,finish,excluded,
            matches=std::move(plan.matches)](const std::wstring& failedPath) mutable {
            ObjectEditorSectionChangePlan retry;
            try {
                auto& entries=matches.get_ref<nlohmann::json::array_t&>();
                auto removed=std::erase_if(entries,[&](const auto& entry) {
                    return sectionPasteField(entry)=="image.path" && entry.at("value").is_string() &&
                        profile_detail::path(entry.at("value").template get_ref<const std::string&>()).wstring()==failedPath;
                });
                if (!removed) removed=std::erase_if(entries,[](const auto& entry) {
                    const auto field=sectionPasteField(entry);
                    return sectionPasteGridField(field) || field=="objectGroup.prefabType";
                });
                if (!removed) throw E_FAIL;
                retry=planObjectEditorSectionPaste(command,matches);
                retry.skipped+=excluded+removed;
            } catch (HRESULT code) {finish(code);return;}
              catch (...) {finish(E_FAIL);return;}
            if (!retry.canApply()) {finish(E_FAIL);return;}
            applyObjectEditorSectionChange(command,std::move(retry),complete);
        };
    }
    plan.change.completion=finish;
    HRESULT code;
    try { code=prepareEditModeChange(std::move(plan.change)); }
    catch (HRESULT failure) { if (pendingEditModeChange_) return; code=failure; }
    catch (...) { if (pendingEditModeChange_) return; code=E_FAIL; }
    if (FAILED(code) || !pendingEditModeChange_) finish(code);
}
