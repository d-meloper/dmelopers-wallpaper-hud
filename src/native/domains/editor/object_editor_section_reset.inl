// Included after the section paste planner and ObjectEditor field planners.
namespace {
using SectionResetJson=nlohmann::json;

bool sectionResetCanWrite(const SectionResetJson& row) {
    return !row.value("disabled",false);
}

std::optional<LaunchAction> sectionResetLaunch(const SceneSnapshot& snapshot,std::string_view instanceId,
    std::optional<LaunchAction> launch) {
    if (!launch || launch->type!=LaunchType::DetailScene) return launch;
    const auto* instance=snapshot.instanceDefinition(instanceId);
    if (!instance) return {};
    const auto registry=detail_scene::readRegistry(snapshot);
    const auto& elements=instance->at("elements");
    const auto authoredName=libraryUtf8(launch->path);
    // The verified baseline keeps the authored name. Resolve it through this
    // instance so a colliding or retired detail cannot bind to another asset.
    for (const auto& authored:instance->at("baseline").at("objects")) {
        if (authored.value("name",std::string{})!=authoredName) continue;
        const auto mapped=elements.find(std::to_string(stateUnsigned(authored.at("id"))));
        if (mapped==elements.end()) continue;
        const auto id=stateUnsigned(*mapped);
        if (!registry.isContent(id)) continue;
        if (const auto* current=snapshot.object(id)) {
            launch->path=current->name;
            return launch;
        }
    }
    return {};
}

bool sectionResetRejected(HRESULT code) {
    return code==E_ACCESSDENIED || code==E_INVALIDARG || code==E_BOUNDS ||
        code==HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

struct SectionResetStage {
    SceneSnapshot::Ref snapshot;
    std::set<ObjectId> affected;

    void apply(const ObjectGraph& graph,UserEditPatch patch,bool query) {
        if (FAILED(patch.code)) throw patch.code;
        for (auto& object:patch.objects) normalizeObjectTransform(object.transform);
        if (!query && patch.requiresTextPreparation) sectionPastePrepareGeometry(*snapshot,graph,patch);
        sectionPasteValidateObjectChanges(*snapshot,graph,patch.objects);
        for (const auto& object:patch.objects) affected.insert(object.id);
        snapshot=sectionPasteApplyPatch(snapshot,std::move(patch));
    }

    void transform(const ObjectGraph& graph,const std::set<ObjectId>& targets,
        const SceneTransformEditRequest& request,bool query) {
        auto change=planSceneTransformEdit(*snapshot,graph,targets,request);
        UserEditPatch patch;
        patch.objects=std::move(change.objects);
        apply(graph,std::move(patch),query);
    }
};

struct SectionResetSizeRows {
    bool width{},height{},ratio{},percent{};
    std::size_t count() const { return std::size_t(width)+height+ratio+percent; }
    bool bothAxes() const { return ratio || percent || (width && height); }
};

struct SectionResetImageStyle {
    bool shadow{},outline{},colorFill{};
};

UserEditPatch sectionResetImageStyle(const SceneSnapshot& snapshot,ObjectId id,
    const std::optional<ObjectEditorResetDefaults>& defaults,SectionResetImageStyle scope,bool query) {
    UserEditPatch patch;
    const auto* previous=snapshot.object(id);
    if (!previous) throw E_ACCESSDENIED;
    if (!previous->basic.image || !previous->componentEnabled(ComponentType::Image)) return patch;
    auto object=*previous;
    bool changed=false;
    if (scope.shadow) {
        const auto shadow=defaults && defaults->shadow && !defaults->shadow->hasDefaultSettings()?
            *defaults->shadow:objectEditorDefaultImageShadow();
        if (!shadow.valid()) throw E_INVALIDARG;
        changed=shadow!=object.basic.image->shadow;
        object.basic.image->shadow=shadow;
    }
    if (scope.colorFill) {
        const auto fill=defaults && defaults->colorFill?*defaults->colorFill:ImageColorFill{};
        changed|=fill!=object.basic.image->colorFill;
        object.basic.image->colorFill=fill;
    }
    if (scope.outline && object.componentEnabled(ComponentType::Outline)) {
        auto outline=defaults && defaults->outline?*defaults->outline:OutlineComponent{};
        if (!outline.options.value.valid()) throw E_INVALIDARG;
        outline.resolved=outline.options.value;
        const auto current=object.basic.outline.value_or(OutlineComponent{});
        if (outline!=current) {
            std::vector<asset_common::TargetKey> excluded;
            if (outline.options.value.color!=current.options.value.color) excluded.emplace_back(id,"outline.color");
            if (outline.options.value.width!=current.options.value.width) excluded.emplace_back(id,"outline.width");
            if (!query && !excluded.empty()) {
                ProbeState metadata;
                metadata.libraryMetadata=snapshot.libraryMetadata();
                asset_common::excludeFields(metadata,excluded);
                if (metadata.libraryMetadata!=snapshot.libraryMetadata())
                    patch.libraryMetadata=std::move(metadata.libraryMetadata);
            }
            object.basic.outline=outline;
            changed=true;
        }
    }
    if (changed) patch.objects.push_back(std::move(object));
    return patch;
}

std::wstring sectionResetObjectName(const SavedObject* object,ObjectId id,bool english) {
    const auto number=std::to_wstring(id);
    if (!object) return (english?L"object #":L"객체 #")+number;
    const auto& name=object->name;
    if (name.empty() && object->custom.item && !object->custom.item->name.empty())
        return L"‘"+object->custom.item->name+L"’ (#"+number+L")";
    return name.empty()?(english?L"object #":L"객체 #")+number:L"‘"+name+L"’ (#"+number+L")";
}

bool sectionResetGroupField(std::string_view field) {
    return field=="objectGroup.prefabType" || sectionPasteGridField(field);
}

SectionResetJson sectionResetConvertedGroupRows(const UserEditBindingPlan& bindings,const SceneSnapshot& snapshot,
    const ObjectGraph& graph,const std::set<ObjectId>& ids,const SectionResetJson& before) {
    auto editor=objectEditorModel(bindings,snapshot,ids);
    auto rows=std::move(editor.at("rows"));
    std::erase_if(rows.get_ref<SectionResetJson::array_t&>(),[](const auto& row) {
        return sectionResetGroupField(row.at("field").template get_ref<const std::string&>());
    });
    for (const auto& row:before) {
        const auto& field=row.at("field").get_ref<const std::string&>();
        if (!row.contains("target") && !row.value("groupTargetTransform",false) && !sectionPasteSizeField(field) &&
            std::ranges::any_of(objectEditorTransformFields,[&](const auto& transform) { return transform.field==field; }))
            rows.push_back(row);
    }
    const auto appendTarget=[&](std::string_view target) {
        const auto targets=objectEditorTransformTargets(bindings,snapshot,ids,target,true);
        auto transforms=objectEditorTransformRows(bindings,snapshot,graph,targets,target,true);
        for (auto& row:transforms) {
            const auto& field=row.at("field").get_ref<const std::string&>();
            if ((field=="object.x" || field=="object.y") && !row.value("positionPercent",false)) continue;
            if (!sectionPasteSizeField(field)) row["groupTargetTransform"]=true;
            rows.push_back(std::move(row));
        }
    };
    if (editor.value("slotEditor",false)) {
        const auto slot=objectEditorDefaultsTarget(bindings,snapshot,*ids.begin());
        const auto* link=activeSlotItemSizeLink(snapshot,graph,slot);
        if ((link && link->sizeEnabled) || objectEditorCanLinkSlotItemSize(bindings,snapshot,graph,slot))
            rows.push_back({{"field",slotItemSizeLinkedField},{"target","item"}});
        appendTarget("slot");
        appendTarget("item");
    } else appendTarget({});
    return rows;
}

std::vector<ObjectId> sectionResetParentFirst(const ObjectGraph& graph,const std::set<ObjectId>& targets) {
    std::vector<std::pair<std::size_t,ObjectId>> depths;
    depths.reserve(targets.size());
    for (const auto id:targets) {
        std::size_t depth{};
        for (auto parent=graph.parent(id);parent;parent=graph.parent(*parent)) ++depth;
        depths.emplace_back(depth,id);
    }
    std::ranges::sort(depths);
    std::vector<ObjectId> result;
    result.reserve(depths.size());
    for (const auto& [_,id]:depths) result.push_back(id);
    return result;
}
}

ObjectEditorSectionChangePlan Probe::planObjectEditorSectionReset(const nlohmann::json& command,
    const nlohmann::json& rows) try {
    ObjectEditorSectionChangePlan plan;
    const auto before=sceneHistory_.acceptedSnapshot();
    if (!before || !userEditBindings_ || objectEditorIds_.empty() || !editModeChangeReady() || sceneHistory_.hasPreview())
        return plan;
    auto bindings=userEditBindings_;
    std::optional<PublicObjectGroupSession> gridSession;
    std::optional<ObjectGraph> stagedGraph;
    const auto graph=[&]() -> const ObjectGraph& { return stagedGraph?*stagedGraph:sceneManager_.graph(); };
    const auto surface=command.at("surface").get_ref<const std::string&>();
    const bool query=command.at("action")=="objectEditor.sectionClipboard.query";
    const bool whole=command.at("action")=="objectEditor.sectionClipboard.resetObject";
    const auto english=objectEditorEnglish(appSettings_);
    const auto selected=objectEditorIds_.size()==1?std::optional(*objectEditorIds_.begin()):std::nullopt;
    SectionResetStage staged{before,{}};
    std::map<ObjectId,std::optional<ObjectEditorResetDefaults>> defaults;
    const auto prefab=[&](ObjectId id) -> const std::optional<ObjectEditorResetDefaults>& {
        if (const auto found=defaults.find(id);found!=defaults.end()) return found->second;
        return defaults.emplace(id,objectEditorPrefabResetDefaults(*bindings,*staged.snapshot,id,english)).first->second;
    };
    const auto record=[&](std::size_t count,auto&& evaluate) {
        evaluate();
        plan.applicable+=count;
    };
    const auto blocked=[](const std::wstring& reason) {
        ObjectEditorSectionChangePlan rejected;
        rejected.rejectionReason=libraryUtf8(reason);
        return rejected;
    };

    if (surface=="imageAdjustment") {
        const auto adjustment=objectEditorAdjustmentTarget(command);
        if (!adjustment) return plan;
        const auto target=command.value("target",std::string{});
        auto matches=SectionResetJson::array();
        std::optional<ImageVisualTransform> declared;
        if (const auto split=adjustment->galleryKey.find(':');split!=std::string::npos) {
            const auto asset=std::string_view(adjustment->galleryKey).substr(0,split);
            bool ambiguous=false;
            for (const auto& [instance,verified]:bindings->verifiedInstances) {
                if (verified->assetId!=asset) continue;
                const auto visual=objectEditorAuthoredImageVisual(*bindings,*before,instance,adjustment->imageKey);
                if (!visual) continue;
                if (declared && *declared!=*visual) { ambiguous=true; break; }
                declared=visual;
            }
            if (ambiguous) declared.reset();
        }
        for (const auto& row:rows) {
            if (!sectionResetCanWrite(row)) continue;
            const std::string_view field=row.at("field").get_ref<const std::string&>();
            const auto property=std::ranges::find_if(galleryAdjustmentFields,[&](const auto& entry) {return field==entry.name;});
            if (property==std::end(galleryAdjustmentFields)) return {};
            const auto fallback=ImageVisualTransform{}.*(property->value);
            const auto value=declared?(*declared).*(property->value):fallback;
            matches.push_back({{"field",field},{"target",target},{"row",row},
                {"value",galleryAdjustmentValueAllowed(row,value)?value:fallback}});
        }
        auto result=planObjectEditorSectionImagePaste(command,matches);
        if (result.skipped) return {};
        result.skipped+=rows.size()-matches.size();
        return result;
    }

    bool holdEditor=false;
    bool convertedType=false;
    const auto installGroupChange=[&](ProbeState candidate,std::set<ObjectId> affected,bool rebind) {
        auto replacement=SceneSnapshot::fromState(candidate);
        if (rebind) {
            auto projected=projectPortableEditBindings(*bindings,*staged.snapshot,*replacement,candidate);
            if (!projected) throw E_INVALIDARG;
            bindings=std::move(projected);
            defaults.clear();
        }
        stagedGraph=std::move(edit_mode::scene_detail::SceneIndex(candidate).graph);
        staged.snapshot=std::move(replacement);
        staged.affected.merge(affected);
        holdEditor=true;
    };
    if (surface=="editor" && std::ranges::any_of(rows,[](const auto& row) {
        return sectionResetCanWrite(row) && sectionResetGroupField(row.at("field").template get_ref<const std::string&>());
    })) {
        if (!selected || selectionManager_.ids()!=objectEditorIds_) return {};
        const auto root=objectEditorPublicGroup(*bindings,*staged.snapshot,*selected);
        if (!root) return {};
        const auto& declaration=prefab(*selected);
        const auto initial=declaration && declaration->grid?*declaration->grid:
            ObjectEditorResetDefaults::Grid{public_group_edit::initialCountX,public_group_edit::initialCountY,
                public_group_edit::initialSpaceX,public_group_edit::initialSpaceY};
        const auto& old=*root->group;
        auto grid=ObjectEditorResetDefaults::Grid{old.countX,old.countY,old.spaceX,old.spaceY};
        auto type=old.publicPrefab->prefabId;
        for (const auto& row:rows) {
            if (!sectionResetCanWrite(row)) continue;
            const auto& field=row.at("field").get_ref<const std::string&>();
            if (field=="objectGroup.prefabType") type=declaration && declaration->groupPrefab?*declaration->groupPrefab:
                root->recipe->objectGroup->defaultPrefab;
            else if (field=="objectGroup.countX") grid.countX=initial.countX;
            else if (field=="objectGroup.countY") grid.countY=initial.countY;
            else if (field=="objectGroup.spaceX") grid.spaceX=initial.spaceX;
            else if (field=="objectGroup.spaceY") grid.spaceY=initial.spaceY;
            else continue;
            ++plan.applicable;
        }
        const bool resize=grid.countX!=old.countX || grid.countY!=old.countY ||
            grid.spaceX!=old.spaceX || grid.spaceY!=old.spaceY;
        if (type!=old.publicPrefab->prefabId) {
            const auto* recipe=editModeGroupMemberRecipe(*root->policy,*root->recipe->objectGroup,type);
            const auto origin=before->editModeEdits().objects.find(*selected);
            const auto destinationName=recipe?recipe->name.text(english):libraryWide(type);
            const auto groupName=sectionResetObjectName(before->object(*selected),*selected,english);
            const auto typeFailure=[&](std::wstring_view reason) {
                return blocked((english?L"Cannot reset the target type of "+groupName+L" to ‘"+destinationName+L"’. ":
                    groupName+L"의 대상 유형을 ‘"+destinationName+L"’(으)로 초기화할 수 없습니다. ")+std::wstring(reason));
            };
            if (!recipe) return typeFailure(english?L"The default type is unavailable in this asset.":
                L"이 에셋에서 기본 대상 유형의 정의를 찾을 수 없습니다.");
            if (origin==before->editModeEdits().objects.end()) return typeFailure(english?
                L"The group's edit ownership could not be verified.":L"묶음의 편집 소유권을 확인할 수 없습니다.");
            const edit_mode::ObjectOrigin destination{origin->second.instanceId,
                {root->policy->assetId,root->policy->revision,recipe->id}};
            edit_mode::SceneChange change;
            try {
                auto content=edit_mode::preparePrefabConversionContent(*root->policy,*recipe,english);
                gridSession=sceneHistory_.objectGroupSession();
                change=edit_mode::convertScenePrefab(staged.snapshot->materialize(),editModeSceneScope(),*selected,
                    destination,std::move(content),{},{},true,SceneCandidateEncoding::DeferToCommit,&*gridSession);
            } catch (HRESULT code) {
                if (!sectionResetRejected(code)) throw;
                return typeFailure(english?L"The default type's image or other required data could not be prepared.":
                    L"기본 대상 유형의 이미지 또는 필수 자료를 준비할 수 없습니다.");
            }
            if (FAILED(change.code)) {
                if (!sectionResetRejected(change.code)) throw change.code;
                return typeFailure(english?L"The current cells and their connections could not be carried over to this type.":
                    L"현재 칸의 구조나 필수 연결을 기본 대상 유형으로 옮길 수 없습니다.");
            }
            if (change.candidate) {
                const bool remaining=whole || std::ranges::any_of(rows,[](const auto& row) {
                    return objectEditorCanResetField(row) &&
                        !sectionResetGroupField(row.at("field").template get_ref<const std::string&>());
                });
                try { installGroupChange(std::move(*change.candidate),std::move(change.affected),remaining); }
                catch (HRESULT code) {
                    if (!sectionResetRejected(code)) throw;
                    return typeFailure(english?L"Edit permissions for the converted cells could not be verified.":
                        L"변환된 칸의 편집 권한을 확인할 수 없습니다.");
                }
                convertedType=true;
            }
        }
        if (resize) {
            auto current=staged.snapshot->materialize();
            auto candidate=current;
            if (!gridSession) gridSession=sceneHistory_.objectGroupSession();
            auto change=resizePublicObjectGroup(candidate,*selected,grid.countX,grid.countY,grid.spaceX,grid.spaceY,&*gridSession);
            reconcilePublicObjectGroupStructure(current,candidate,*selected,change);
            edit_mode::scene_detail::prepareWithMembers(candidate,SceneCandidateEncoding::DeferToCommit);
            std::set<ObjectId> affected{*selected};
            change.includeAffected(affected);
            installGroupChange(std::move(candidate),std::move(affected),false);
        }
    }

    const auto contentBefore=staged.snapshot;
    const auto root=selected?objectEditorPublicGroup(*bindings,*contentBefore,*selected):std::nullopt;
    auto structureAffected=std::exchange(staged.affected,{});
    std::set<std::string> resetSizeTargets;
    if (surface=="imageStyle") {
        const auto target=command.value("target",std::string{});
        const auto& binding=objectEditorImageStyleBindings_.at(objectEditorTargetIndex(target));
        if (!objectEditorVisible() || !binding || binding->version!=objectEditorVersion_ ||
            command.at("imageStyleToken")!=binding->token || !std::ranges::all_of(binding->targets,[&](const auto& source) {
                return objectEditorImageStyleTarget(*before,source.id)==source;
            })) return plan;
        SectionResetImageStyle scope;
        for (const auto& row:rows) {
            if (!sectionResetCanWrite(row) || row.value("target",std::string{})!=target) { ++plan.skipped; continue; }
            const std::string_view field=row.at("field").get_ref<const std::string&>();
            if (std::ranges::find(imageShadowFields,field,&ImageShadowField::name)!=imageShadowFields.end()) scope.shadow=true;
            else if (std::ranges::find(imageOutlineFields,field)!=imageOutlineFields.end()) scope.outline=true;
            else if (std::ranges::find(imageColorFillFields,field)!=imageColorFillFields.end()) scope.colorFill=true;
            else return {};
            ++plan.applicable;
        }
        if (scope.shadow || scope.outline || scope.colorFill) for (const auto& source:binding->targets)
            staged.apply(graph(),sectionResetImageStyle(*staged.snapshot,source.id,prefab(source.id),scope,query),query);
    } else {
        if (surface!="editor" && surface!="imagePreview") return plan;
        const auto converted=whole && convertedType?sectionResetConvertedGroupRows(
            *bindings,*staged.snapshot,graph(),objectEditorIds_,rows):SectionResetJson();
        const auto& resetRows=converted.is_null()?rows:converted;
        using Scope=std::pair<std::string,bool>;
        std::map<Scope,SectionResetSizeRows> sizes;
        std::vector<const SectionResetJson*> positions;
        const auto resetProperty=[&](const SectionResetJson& admitted) {
            const std::string_view field=admitted.at("field").get_ref<const std::string&>();
            const auto target=admitted.value("target",std::string{});
            const auto groupTarget=admitted.value("groupTargetTransform",false);
            record(1,[&] {
                if (const auto transform=std::ranges::find_if(objectEditorTransformFields,[&](const auto& entry) {return field==entry.field;});
                    transform!=std::end(objectEditorTransformFields)) {
                    const auto ids=sectionPasteConfiguredTargets(*bindings,*staged.snapshot,objectEditorIds_,target,false,groupTarget,objectEditorGroupMembers_);
                    if (transform->property==ProjectProperty::Scale &&
                        (!target.empty() || objectEditorIncludesPublicGroup(*staged.snapshot,ids))) throw E_ACCESSDENIED;
                    SceneTransformEditRequest request;
                    request.field=transform->property;
                    const bool position=sceneTransformPositionField(*request.field);
                    request.localSpace=groupTarget || objectEditorUsesLocalItemTransform(*staged.snapshot,graph(),ids,target);
                    request.slotPositionPercent=position && objectEditorPositionSlot(*staged.snapshot,graph(),ids,target).has_value();
                    if (position && request.slotPositionPercent!=admitted.value("positionPercent",false)) throw E_ACCESSDENIED;
                    SectionResetStage next{staged.snapshot,{}};
                    for (const auto id:sectionResetParentFirst(graph(),ids)) {
                        if (position) {
                            request.value=0;
                            if (!request.localSpace && !request.slotPositionPercent) {
                                const auto world=readSceneTransformPaths(*next.snapshot,graph(),std::span(&id,1));
                                if (!world) throw E_INVALIDARG;
                                const auto monitor=screen_.forMonitor(world->at(id).monitorId);
                                request.value=wholeObjectUnit((*request.field==ProjectProperty::X?monitor.width():monitor.height())/2);
                            }
                        } else if (*request.field==ProjectProperty::Rotation) {
                            const auto& declaration=prefab(id);
                            request.value=declaration?declaration->rotation:Object{}.rotation;
                            if (const auto parent=graph().parent(id);parent && !request.localSpace) {
                                const auto world=readSceneTransformPaths(*next.snapshot,graph(),std::span(&*parent,1));
                                if (!world) throw E_INVALIDARG;
                                request.value+=world->at(*parent).rotation;
                            }
                            request.value=wholeObjectUnit(request.value);
                        } else {
                            const auto& declaration=prefab(id);
                            request.value=declaration?declaration->scale:Object{}.scale;
                        }
                        next.transform(graph(),{id},request,query);
                    }
                    staged.snapshot=std::move(next.snapshot);
                    staged.affected.merge(next.affected);
                    return;
                }

                if (field==slotItemSizeLinkedField || field==imageNineSliceBorderDensityField) {
                    if (!selected) throw E_ACCESSDENIED;
                    const auto id=objectEditorDefaultsTarget(*bindings,*staged.snapshot,*selected);
                    const auto* slot=staged.snapshot->object(id);
                    if (!slot || !objectEditorUsesSlot(*bindings,*staged.snapshot,id)) throw E_ACCESSDENIED;
                    UserEditPatch patch;
                    if (field==slotItemSizeLinkedField) {
                        if (target!="item") throw E_ACCESSDENIED;
                        const auto* current=activeSlotItemSizeLink(*staged.snapshot,graph(),id);
                        if ((current && current->sizeEnabled) ||
                            !objectEditorCanLinkSlotItemSize(*bindings,*staged.snapshot,graph(),id)) return;
                        patch.objects.push_back(planSlotItemSizeLink(*staged.snapshot,graph(),id,true));
                    } else {
                        if (surface!="imagePreview" || target!="slot" || !objectEditorSlotNineSliceImage(*slot))
                            throw E_ACCESSDENIED;
                        auto density=objectEditorAuthoredBorderDensity(*bindings,*before,id).value_or(ImageNineSlice{}.borderDensity);
                        const auto owner=bindings->editModeOwners.find(id);
                        if (owner!=bindings->editModeOwners.end()) {
                            const auto verified=bindings->verifiedInstances.find(owner->second);
                            if (verified!=bindings->verifiedInstances.end() && verified->second->galleryDefaults) {
                                if (const auto* slice=verified->second->galleryDefaults->nineSliceForImage(slot->basic.image->path))
                                    density=slice->borderDensity;
                            }
                        }
                        auto updated=*slot;
                        auto& slice=updated.basic.image->nineSlice;
                        if (slice.borderDensity==density) return;
                        if (density>slotBorderDensityMax || !applyImageNineSlicePatch(slice,{ImageNineSliceProperty::BorderDensity,density}))
                            throw E_INVALIDARG;
                        if (!query) patch.libraryMetadata=gallery_scene::libraryMetadataWithUpdatedNineSlice(*staged.snapshot,*slot,slice);
                        patch.objects.push_back(std::move(updated));
                    }
                    staged.apply(graph(),std::move(patch),query);
                    return;
                }

                const auto row=objectEditorField(*bindings,*staged.snapshot,objectEditorIds_,field,target,objectEditorGroupMembers_);
                if (row.is_null() || row.value("disabled",false) || row.at("targets")!=admitted.at("targets")) throw E_ACCESSDENIED;
                SectionResetStage next{staged.snapshot,{}};
                for (const auto& key:row.at("targets")) {
                    const auto instance=key.at("instanceId").get<std::string>();
                    const auto control=key.at("controlId").get<std::string>();
                    const auto found=bindings->controls.find({instance,control});
                    if (found==bindings->controls.end() || !found->second.editable || found->second.field!=field) throw E_ACCESSDENIED;
                    const auto& binding=found->second;
                    const auto* object=next.snapshot->object(binding.objectId);
                    if (!object) throw E_ACCESSDENIED;
                    const auto& declaration=prefab(object->id);
                    SectionResetJson value;
                    if (declaration) {
                        const auto entry=declaration->fields.find(std::string(field));
                        if (entry!=declaration->fields.end()) value=*entry;
                    }
                    if (value.is_null()) value=objectEditorCommonResetValue(*object,field);
                    if (field=="item.tooltip.enabled" && object->custom.item) {
                        const auto& tooltip=object->custom.item->tooltip;
                        // The runtime shows an enabled tooltip once the item has a name.
                        value=tooltip && tooltip->displayObjectId && tooltip->textObjectId;
                    }
                    auto exactImage=SavedImage{};
                    std::optional<ObjectEditorRefreshedImageDefault> refreshed;
                    if (field=="image.path" && declaration && declaration->imageNineSlice && value.is_string()) {
                        exactImage.path=profile_detail::path(value.get_ref<const std::string&>()).wstring();
                        exactImage.nineSlice=*declaration->imageNineSlice;
                        refreshed=objectEditorRefreshedImageDefault(*bindings,*next.snapshot,instance,object->id,exactImage);
                    }
                    if (refreshed) value=profile_detail::utf8(refreshed->path);
                    if (value.is_null() && field!="click.target") throw E_ACCESSDENIED;
                    auto launch=declaration && field=="click.target"?
                        sectionResetLaunch(*next.snapshot,instance,declaration->launch):std::nullopt;
                    if (declaration && field=="click.target" && declaration->launch && !launch) throw E_ACCESSDENIED;
                    auto patch=evaluateObjectEditorResetBinding(*bindings,*next.snapshot,binding,value,launch,bool(declaration));
                    if (FAILED(patch.code)) throw patch.code;
                    if (refreshed) {
                        auto restored=patch.objects.empty()?*object:patch.objects.front();
                        if (!restored.basic.image) throw E_INVALIDARG;
                        auto& slice=restored.basic.image->nineSlice;
                        slice=refreshed->nineSlice;
                        if (slice.enabled && object->basic.image && object->basic.image->nineSlice.enabled)
                            slice.borderDensity=object->basic.image->nineSlice.borderDensity;
                        auto metadata=SectionResetJson::parse(patch.libraryMetadata?*patch.libraryMetadata:
                            next.snapshot->serializeLibraryMetadata(next.snapshot->metadataRoot()));
                        const auto beforeMetadata=metadata;
                        resource_layers::clearImageSelections(metadata,{binding.objectId});
                        resource_layers::recordRefreshedImageReset(metadata,restored,exactImage,*refreshed);
                        if (metadata!=beforeMetadata) patch.libraryMetadata=metadata.dump();
                        if (!patch.objects.empty()) patch.objects.front()=std::move(restored);
                        else if (object->basic.image && slice!=object->basic.image->nineSlice)
                            patch.objects.push_back(std::move(restored));
                    } else if (field=="image.path" && !patch.objects.empty()) {
                        const auto owner=bindings->verifiedInstances.find(instance);
                        if (owner!=bindings->verifiedInstances.end() && owner->second->galleryDefaults) {
                            const auto* previousImage=object->basic.image?&*object->basic.image:nullptr;
                            for (auto& changed:patch.objects) {
                                asset_gallery::applyNineSliceDefault(changed,*owner->second->galleryDefaults,previousImage);
                                if (changed.basic.image && changed.basic.image->nineSlice.enabled &&
                                    previousImage && previousImage->nineSlice.enabled)
                                    changed.basic.image->nineSlice.borderDensity=previousImage->nineSlice.borderDensity;
                            }
                        }
                        auto metadata=SectionResetJson::parse(patch.libraryMetadata?*patch.libraryMetadata:
                            next.snapshot->serializeLibraryMetadata(next.snapshot->metadataRoot()));
                        if (resource_layers::clearImageSelections(metadata,{binding.objectId}))
                            patch.libraryMetadata=metadata.dump();
                    }
                    next.apply(graph(),std::move(patch),query);
                    if (field=="image.path")
                        next.apply(graph(),sectionResetImageStyle(*next.snapshot,binding.objectId,declaration,{true,true},query),query);
                }
                staged.snapshot=std::move(next.snapshot);
                staged.affected.merge(next.affected);
            });
        };

        // Image details and geometry use the restored image source.
        for (const auto& row:resetRows)
            if (row.at("field")=="image.path" && sectionResetCanWrite(row)) resetProperty(row);
        for (const auto& row:resetRows) {
            if (!sectionResetCanWrite(row)) { ++plan.skipped; continue; }
            const auto& field=row.at("field").get_ref<const std::string&>();
            if (field=="image.path" || sectionResetGroupField(field) ||
                (surface=="editor" && !objectEditorCanResetField(row))) continue;
            if (sectionPasteSizeField(field)) {
                auto& fields=sizes[{row.value("target",std::string{}),row.value("groupTargetTransform",false)}];
                if (field=="object.width") fields.width=true;
                else if (field=="object.height") fields.height=true;
                else if (field==objectEditorSizeRatioField) fields.ratio=true;
                else fields.percent=true;
                continue;
            }
            if (field=="object.x" || field=="object.y") { positions.push_back(&row); continue; }
            resetProperty(row);
        }

        const auto resetSize=[&](ObjectId id) {
            const auto [width,height]=objectEditorDefaultSize(*bindings,*staged.snapshot,id);
            return SceneObjectSize{wholeObjectSize(width),wholeObjectSize(height)};
        };
        const auto itemSize=sizes.find({"item",false});
        const auto slotSize=sizes.find({"slot",false});
        if (itemSize!=sizes.end() && slotSize!=sizes.end() && itemSize->second.bothAxes() && slotSize->second.bothAxes()) {
            const auto items=sectionPasteConfiguredTargets(*bindings,*staged.snapshot,objectEditorIds_,"item",true,false,objectEditorGroupMembers_);
            const auto slots=sectionPasteConfiguredTargets(*bindings,*staged.snapshot,objectEditorIds_,"slot",true,false,objectEditorGroupMembers_);
            if (slots.size()==1 && items.size()==1) {
                const auto slot=*slots.begin(),item=*items.begin();
                const auto* link=activeSlotItemSizeLink(*staged.snapshot,graph(),slot);
                if (link && link->sizeEnabled && link->itemId==item) {
                    // A linked resize with both targets selected retains both requested sizes.
                    SceneTransformEditRequest request;
                    request.localSpace=true;
                    request.resizeLinkedSlot=objectEditorCanDriveSlotSize(*bindings,*staged.snapshot,graph(),slot,"slot");
                    request.sizes={{slot,resetSize(slot)},{item,resetSize(item)}};
                    staged.transform(graph(),{slot,item},request,query);
                    plan.applicable+=itemSize->second.count()+slotSize->second.count();
                    if (!query) {
                        resetSizeTargets.insert("slot");
                        resetSizeTargets.insert("item");
                    }
                    sizes.erase(itemSize);
                    sizes.erase(slotSize);
                }
            }
        }

        for (const auto& [scope,fields]:sizes) {
            const auto& [target,groupTarget]=scope;
            record(fields.count(),[&] {
                const auto ids=sectionPasteConfiguredTargets(*bindings,*staged.snapshot,objectEditorIds_,target,true,groupTarget,objectEditorGroupMembers_);
                SceneTransformEditRequest request;
                request.localSpace=groupTarget || root.has_value() || target=="item" ||
                    objectEditorUsesLocalItemTransform(*staged.snapshot,graph(),ids,target);
                request.resizeLinkedSlot=target=="slot" && std::ranges::all_of(ids,[&](ObjectId id) {
                    return objectEditorCanDriveSlotSize(*bindings,*staged.snapshot,graph(),id,target);
                });
                if (fields.bothAxes()) {
                    for (const auto id:ids) request.sizes.emplace(id,resetSize(id));
                    staged.transform(graph(),ids,request,query);
                    if (!query && (fields.ratio || fields.percent)) resetSizeTargets.insert(target);
                } else {
                    SectionResetStage next{staged.snapshot,{}};
                    request.field=fields.width?ProjectProperty::Width:ProjectProperty::Height;
                    for (const auto id:ids) {
                        const auto [width,height]=resetSize(id);
                        request.value=fields.width?width:height;
                        next.transform(graph(),{id},request,query);
                    }
                    staged.snapshot=std::move(next.snapshot);
                    staged.affected.merge(next.affected);
                }
            });
        }
        for (const auto* row:positions) {
            resetProperty(*row);
        }
    }

    if (query) return plan;
    if (staged.snapshot!=before) {
        auto candidate=staged.snapshot->materialize();
        const bool propagate=root && std::ranges::any_of(staged.affected,[&](ObjectId id) {
            return objectEditorPublicGroupDefaultTarget(*contentBefore,root->group->templateId,id);
        });
        if (propagate) {
            const auto original=contentBefore->materialize();
            auto change=resetPublicObjectGroup(candidate,*selected);
            reconcilePublicObjectGroupStructure(original,candidate,*selected,change);
            holdEditor=holdEditor || !change.createdObjects.empty() || !change.removedObjects.empty();
            change.includeAffected(staged.affected);
            staged.affected.insert(*selected);
            edit_mode::scene_detail::prepareWithMembers(candidate,SceneCandidateEncoding::DeferToCommit);
        }
        staged.affected.merge(structureAffected);
        plan.change.candidate=std::move(candidate);
        plan.change.affected=std::move(staged.affected);
        plan.change.holdObjectEditor=holdEditor;
        plan.change.groupSession=std::move(gridSession);
    }
    if (!resetSizeTargets.empty()) plan.publishSizes=[this,session=objectEditorSession_,version=objectEditorVersion_,
        targets=std::move(resetSizeTargets)] {
        if (session!=objectEditorSession_ || version!=objectEditorVersion_) return;
        for (const auto& target:targets) objectEditorSizeBases_.at(objectEditorTargetIndex(target)).states.clear();
    };
    return plan;
} catch (HRESULT code) {
    if (!sectionResetRejected(code)) throw;
    return {};
} catch (const SectionResetJson::exception&) { return {}; }
