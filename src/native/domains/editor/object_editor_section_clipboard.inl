// ObjectEditor owns section clipboard values independently of canvas object copy.
namespace {
using SectionClipboardKey=std::tuple<std::string_view,std::string_view,bool>;

std::string_view sectionClipboardTarget(const nlohmann::json& row) {
    const auto target=row.find("target");
    return target==row.end()?std::string_view{}:target->get_ref<const std::string&>();
}

SectionClipboardKey sectionClipboardKey(const nlohmann::json& row) {
    std::string_view field=row.at("field").get_ref<const std::string&>();
    if (field==imageOutlineColor) field="outline.color";
    if (field==imageOutlineWidth) field="outline.width";
    return {field,row.at("kind").get_ref<const std::string&>(),row.value("positionPercent",false)};
}

bool sectionClipboardCanCopy(const nlohmann::json& row) {
    const auto value=row.find("value");
    if (value==row.end() || value->is_null() || row.value("mixed",false)) return false;
    return row.at("field")!="image.path" || *value=="" || row.contains("clipboardImageSource");
}

nlohmann::json sectionClipboardImageSource(const SceneSnapshot& snapshot,const UserEditBindingPlan& bindings,
    const nlohmann::json& row,const std::filesystem::path& profileRoot) {
    using nlohmann::json;
    if (row.at("field")!="image.path" || row.value("mixed",false) || !row.at("value").is_string() || row.at("value")=="")
        return nullptr;
    const auto path=profile_detail::path(row.at("value").get_ref<const std::string&>());
    const auto storageKey=sectionClipboardImageStorageKey(profileRoot,path);
    if (!storageKey) return nullptr;
    const auto targets=objectEditorPreviewTargets(bindings,row);
    if (targets.empty()) return nullptr;

    std::optional<json> commonGallery;
    bool mixedGallery=false;
    for (const auto id:targets) {
        const auto* object=snapshot.object(id);
        if (!object || !object->basic.image || !profile_detail::same(object->basic.image->path,path)) return nullptr;
        json gallery;
        if (const auto* choice=gallery_scene::selection(snapshot.metadataRoot(),id);
            choice && choice->at("applied")==row.at("value") && !choice->value("missing",false)) {
            gallery={{"galleryKey",choice->at("key")},{"galleryAssetId",choice->at("assetId")}};
        }
        if (!commonGallery) commonGallery=std::move(gallery);
        else if (*commonGallery!=gallery) mixedGallery=true;
    }
    json source={{"storageKey",*storageKey}};
    if (!mixedGallery && commonGallery && !commonGallery->is_null()) source["gallery"]=std::move(*commonGallery);
    return source;
}

nlohmann::json sectionClipboardMatches(const nlohmann::json& rows,const nlohmann::json& values) {
    using nlohmann::json;
    struct Property {
        std::vector<const json*> sources,destinations;
    };
    std::map<SectionClipboardKey,Property> properties;
    for (const auto& value:values) properties[sectionClipboardKey(value)].sources.push_back(&value);
    for (const auto& row:rows) {
        if (const auto found=properties.find(sectionClipboardKey(row));found!=properties.end())
            found->second.destinations.push_back(&row);
    }

    auto matches=json::array();
    for (const auto& row:rows) {
        if (row.value("disabled",false)) continue;
        const auto property=properties.find(sectionClipboardKey(row));
        if (property==properties.end()) continue;
        const auto& [sources,destinations]=property->second;
        const auto target=sectionClipboardTarget(row);
        const auto sameTarget=[target](const json* field) {return sectionClipboardTarget(*field)==target;};
        const json* source=nullptr;
        if (sources.size()==1 && destinations.size()==1) source=sources.front();
        else if (std::ranges::count_if(sources,sameTarget)==1 && std::ranges::count_if(destinations,sameTarget)==1)
            source=*std::ranges::find_if(sources,sameTarget);
        if (!source) continue;
        json entry={{"field",row.at("field")},{"row",row},{"value",source->at("value")}};
        if (!target.empty()) entry["target"]=target;
        if (row.value("groupTargetTransform",false)) entry["groupTargetTransform"]=true;
        if (source->contains("clipboardImageSource")) entry["clipboardImageSource"]=source->at("clipboardImageSource");
        matches.push_back(std::move(entry));
    }
    return matches;
}
}

void Probe::clearObjectEditorSectionClipboard() {
    const bool hadPins=objectEditorSectionClipboard_ && !objectEditorSectionClipboard_->imagePins.empty();
    objectEditorSectionClipboard_.reset();
    if (hadPins && !closing_) refreshAssetPins();
}

bool Probe::objectEditorSectionClipboardCurrent(const nlohmann::json& command) const {
    if (objectEditorPending_ || !objectEditorVisible() || !objectEditorInputCurrent(command) ||
        objectEditorDisplayIds()!=objectEditorIds_ ||
        stateUnsigned(command.at("expectedGeneration"))!=workspaceGeneration_ ||
        sceneHistory_.acceptedGeneration()!=workspaceGeneration_) return false;
    const auto& selection=command.at("selectionIds");
    if (!selection.is_array() || !std::ranges::equal(selection,objectEditorIds_,
        [](const nlohmann::json& wire,ObjectId id) { return stateUnsigned(wire)==id; })) return false;
    if (command.at("action")=="objectEditor.sectionClipboard.paste" &&
        (sceneHistory_.hasPreview() || !objectEditorSectionClipboard_ || objectEditorSectionClipboard_->scene!=workspaceSceneId_ ||
            objectEditorSectionClipboard_->epoch!=workspaceEpoch_ ||
            command.value("clipboardRevision",std::string{})!=objectEditorSectionClipboard_->revision)) return false;

    const auto& surface=command.at("surface");
    if (command.at("action")=="objectEditor.sectionClipboard.resetObject")
        return surface=="editor" && !command.contains("target") && objectEditorIds_.size()==1;
    if (surface=="editor") return !command.contains("target");
    if (surface=="imageAdjustment") return objectEditorAdjustmentTarget(command).has_value();
    if (surface=="imageStyle" || surface=="imagePreview") {
        const auto target=sectionClipboardTarget(command);
        const auto& binding=objectEditorImageStyleBindings_.at(objectEditorTargetIndex(target));
        return binding && binding->version==objectEditorVersion_ && command.at("imageStyleToken")==binding->token;
    }
    return false;
}

nlohmann::json Probe::objectEditorSectionRows(const nlohmann::json& command) {
    using nlohmann::json;
    const bool resetObject=command.at("action")=="objectEditor.sectionClipboard.resetObject";
    const auto& requestedFields=command.at("fields");
    if (!requestedFields.is_array() || requestedFields.size()>stateLimits::objects ||
        (resetObject && !requestedFields.empty())) throw E_INVALIDARG;
    auto result=json::array();
    if (requestedFields.empty() && !resetObject) return result;

    const auto& surface=command.at("surface");
    const bool imageStyle=surface=="imageStyle";
    const bool imageAdjustment=surface=="imageAdjustment";
    const bool imagePreview=surface=="imagePreview";
    const auto target=sectionClipboardTarget(command);
    auto editor=objectEditorProjection();
    const auto& snapshot=*sceneHistory_.acceptedSnapshot();
    auto resetFields=json::array();
    if (resetObject) {
        if (!editor.value("canResetObject",false)) return result;
        for (const auto* key:{"rows","transformRows","groupTargetTransformRows"}) {
            const auto rows=editor.find(key);
            if (rows==editor.end()) continue;
            for (const auto& row:*rows) {
                if (!objectEditorCanResetField(row)) continue;
                json field={{"field",row.at("field")}};
                if (!sectionClipboardTarget(row).empty()) field["target"]=row.at("target");
                if (row.value("groupTargetTransform",false)) field["groupTargetTransform"]=true;
                resetFields.push_back(std::move(field));
            }
        }
        if (editor.contains("objectGroupPrefab")) resetFields.push_back({{"field","objectGroup.prefabType"}});
    }
    const auto& fields=resetObject?resetFields:requestedFields;
    const auto findRow=[](const json& rows,std::string_view field,std::string_view role,bool groupTarget=false) -> const json* {
        const auto found=std::ranges::find_if(rows,[&](const json& row) {
            return objectEditorRowMatches(row,field,role) && row.value("groupTargetTransform",false)==groupTarget;
        });
        return found==rows.end()?nullptr:&*found;
    };

    const json* styleRows=nullptr;
    if (imageStyle) {
        projectObjectEditorImageStyle(editor);
        const auto* image=findRow(editor.at("rows"),"image.path",target);
        if (!image || !image->contains("imageStyleRows") || image->at("imageStyleToken")!=command.at("imageStyleToken"))
            throw E_ACCESSDENIED;
        styleRows=&image->at("imageStyleRows");
    }
    const auto adjustment=imageAdjustment?objectEditorAdjustmentTarget(command):std::nullopt;
    if (imageAdjustment && !adjustment) throw E_ACCESSDENIED;
    ImageVisualTransform visual;
    if (adjustment) {
        const auto saved=snapshot.imageVisuals().find(adjustment->imageKey);
        if (saved!=snapshot.imageVisuals().end()) visual=saved->second;
    }

    std::set<std::tuple<std::string_view,std::string_view,bool>> seen;
    std::array<std::optional<bool>,3> currentRoles{};
    for (const auto& descriptor:fields) {
        const auto& field=descriptor.at("field").get_ref<const std::string&>();
        const auto role=sectionClipboardTarget(descriptor);
        const auto groupTarget=descriptor.value("groupTargetTransform",false);
        if (field.empty() || field.size()>128 || field.find('/')!=field.npos ||
            (descriptor.contains("target") && role.empty())) throw E_INVALIDARG;
        const auto roleIndex=objectEditorTargetIndex(role);
        if (!seen.emplace(field,role,groupTarget).second) continue;
        if ((imageStyle || imageAdjustment || imagePreview) && (groupTarget || role!=target)) continue;
        if (imagePreview && field!="image.path" && (role!="slot" || field!=imageNineSliceBorderDensityField)) continue;
        if (!role.empty() && !currentRoles.at(roleIndex)) {
            auto scoped=command;
            scoped["target"]=role;
            currentRoles.at(roleIndex)=objectEditorInputCurrent(scoped);
        }
        if (currentRoles.at(roleIndex)==false) continue;

        json row;
        if (styleRows) {
            if (const auto* found=findRow(*styleRows,field,{})) row=*found;
        } else if (adjustment) {
            const auto property=std::ranges::find_if(galleryAdjustmentFields,[&](const auto& candidate) {
                return field==candidate.name;
            });
            const auto* control=galleryAdjustmentRow(editor,field,role);
            if (property!=std::end(galleryAdjustmentFields) && control &&
                galleryAdjustmentAllowed(*userEditBindings_,snapshot,editor,*control,adjustment->imageKey)) {
                row=*control;
                row["value"]=visual.*(property->value);
                row["mixed"]=false;
            }
        } else if (field=="objectGroup.prefabType" && role.empty() && !groupTarget) {
            const auto group=editor.find("objectGroupPrefab");
            if (group!=editor.end() && !group->at("options").empty()) {
                auto options=group->at("options");
                for (auto& option:options) option["value"]=option.at("id");
                row={{"field",field},{"kind","select"},{"value",group->at("prefabId")},{"options",std::move(options)}};
            }
        } else if (groupTarget) {
            const auto transform=editor.find("groupTargetTransformRows");
            if (transform!=editor.end())
                if (const auto* found=findRow(*transform,field,role,true)) row=*found;
        } else if (!isGalleryAdjustmentField(field)) {
            if (const auto* control=findRow(editor.at("rows"),field,role)) row=*control;
            else if (const auto* transform=findRow(editor.at("transformRows"),field,role)) row=*transform;
        }
        if (row.is_null()) continue;
        if (!role.empty()) row["target"]=role;
        result.push_back(std::move(row));
    }
    return result;
}

bool Probe::objectEditorSectionClipboardCommand(const nlohmann::json& command,std::string_view action) {
    using nlohmann::json;
    const bool query=action=="objectEditor.sectionClipboard.query";
    const bool copy=action=="objectEditor.sectionClipboard.copy";
    const bool paste=action=="objectEditor.sectionClipboard.paste";
    const bool resetObject=action=="objectEditor.sectionClipboard.resetObject";
    const bool reset=resetObject || action=="objectEditor.sectionClipboard.reset";
    const bool deleteItem=action=="objectEditor.sectionClipboard.deleteItem";
    const bool ejectItem=action=="objectEditor.sectionClipboard.ejectItem";
    if (!query && !copy && !paste && !reset && !deleteItem && !ejectItem) return false;
    if (!command.contains("sequence") || !command.at("sequence").is_string() ||
        !command.contains("clientId") || !command.at("clientId").is_string()) return true;
    const auto sequence=command.at("sequence").get<std::string>();
    const auto client=command.at("clientId").get<std::string>();
    if (sequence.empty() || sequence.size()>20 || client.size()>128 || !validRequestIdentity(client)) return true;
    const bool english=objectEditorEnglish(appSettings_);
    const auto post=[this,client,sequence](json response) {
        if (!objectEditorWindow_) return;
        response["kind"]="objectEditorSectionClipboard";
        response["clientId"]=client;
        response["sequence"]=sequence;
        objectEditorWindow_->postEvent(std::move(response));
    };
    const auto failureMessage=resetObject?(english?"Could not reset the object.":"객체를 초기화하지 못했습니다."):reset
        ?(english?"Could not reset properties.":"속성을 초기화하지 못했습니다.")
        :deleteItem?(english?"Could not delete the launch object.":"실행 객체를 삭제하지 못했습니다.")
        :ejectItem?(english?"Could not eject the launch object.":"실행 객체를 꺼내지 못했습니다.")
        :(english?"Could not paste properties.":"속성을 붙여넣지 못했습니다.");
    try {
        if (!stateUnsigned(command.at("sequence"))) throw E_INVALIDARG;
        if (!objectEditorSectionClipboardCurrent(command) || !editModeChangeReady(query || copy)) {
            post({{"status","canceled"}});
            return true;
        }
        auto rows=deleteItem || ejectItem?json::array():objectEditorSectionRows(command);
        if ((query || copy) && userEditBindings_) {
            const auto& snapshot=*sceneHistory_.acceptedSnapshot();
            const auto profileRoot=stateFile_.empty()?std::filesystem::path(favoritesPath()).parent_path():
                std::filesystem::path(stateFile_).parent_path();
            for (auto& row:rows) {
                auto source=sectionClipboardImageSource(snapshot,*userEditBindings_,row,profileRoot);
                if (!source.is_null()) row["clipboardImageSource"]=std::move(source);
            }
        }
        const auto canCopy=std::ranges::any_of(rows,sectionClipboardCanCopy);
        if (copy) {
            ObjectEditorSectionClipboard next{workspaceSceneId_,newStateIdentity(),workspaceEpoch_};
            for (const auto& row:rows) {
                if (!sectionClipboardCanCopy(row)) continue;
                json value={{"field",row.at("field")},{"kind",row.at("kind")},{"value",row.at("value")}};
                if (row.contains("target")) value["target"]=row.at("target");
                if (row.value("positionPercent",false)) value["positionPercent"]=true;
                if (auto source=row.find("clipboardImageSource");source!=row.end()) {
                    const auto path=profile_detail::path(row.at("value").get_ref<const std::string&>());
                    try {
                        auto lease=leaseImageAsset(path);
                        auto image=*source;
                        image["provenance"]=resource_layers::deferredImageSource(path,imageAssetOriginalName(path));
                        next.imagePins.push_back(path.wstring());
                        next.imageLeases.push_back(std::move(lease));
                        value["clipboardImageSource"]=std::move(image);
                    } catch (HRESULT) { continue; }
                }
                next.values.push_back(std::move(value));
            }
            if (next.values.empty()) {
                post({{"status","rejected"},{"error",english?"There are no values to copy.":"복사할 값이 없습니다."}});
                return true;
            }
            const bool pinsChanged=!next.imagePins.empty() ||
                (objectEditorSectionClipboard_ && !objectEditorSectionClipboard_->imagePins.empty());
            objectEditorSectionClipboard_=std::move(next);
            if (pinsChanged) refreshAssetPins();
            post({{"status","copied"},{"copied",objectEditorSectionClipboard_->values.size()},
                {"clipboardRevision",objectEditorSectionClipboard_->revision}});
            return true;
        }

        const auto* clipboard=objectEditorSectionClipboard_ && objectEditorSectionClipboard_->scene==workspaceSceneId_ &&
            objectEditorSectionClipboard_->epoch==workspaceEpoch_?&*objectEditorSectionClipboard_:nullptr;
        ObjectEditorSectionChangePlan plan;
        if ((query || paste) && clipboard) {
            const auto matches=sectionClipboardMatches(rows,clipboard->values);
            if (!matches.empty()) plan=planObjectEditorSectionPaste(command,matches);
            plan.skipped+=clipboard->values.size()-matches.size();
        }
        if ((query || reset) && command.at("surface")=="imagePreview")
            std::erase_if(rows.get_ref<json::array_t&>(),[](const auto& row) { return row.at("field")=="image.path"; });
        if (query) {
            const bool canChange=editModeChangeReady();
            const bool showSlotItemActions=objectEditorSectionSlotItemTarget(command).has_value();
            const auto resetPlan=canChange && !rows.empty()?planObjectEditorSectionReset(command,rows):ObjectEditorSectionChangePlan{};
            const bool canReset=resetPlan.canApply() || !resetPlan.rejectionReason.empty();
            const bool canDeleteItem=canChange && showSlotItemActions && planObjectEditorSectionItemDeletion(command).canApply();
            post({{"status","ready"},{"canCopy",canCopy},{"canPaste",plan.canApply()},
                {"canReset",canReset},{"showDeleteItem",showSlotItemActions},{"canDeleteItem",canDeleteItem},
                {"showEjectItem",showSlotItemActions},{"canEjectItem",canChange && showSlotItemActions},
                {"clipboardRevision",clipboard?clipboard->revision:std::string{}}});
            return true;
        }
        if (reset) plan=planObjectEditorSectionReset(command,rows);
        if (deleteItem) plan=planObjectEditorSectionItemDeletion(command);
        if (ejectItem) plan=planObjectEditorSectionItemEjection(command);
        if (reset && !plan.rejectionReason.empty()) {
            post({{"status","rejected"},{"error",plan.rejectionReason}});
            return true;
        }
        if (!plan.canApply() || FAILED(plan.change.code)) {
            const auto message=paste?(english?"There are no compatible values to paste.":"붙여넣을 수 있는 값이 없습니다."):
                reset?(english?"There are no properties to reset.":"초기화할 수 있는 속성이 없습니다."):failureMessage;
            post({{"status","rejected"},{"error",message}});
            return true;
        }
        post({{"status","processing"}});
        applyObjectEditorSectionChange(command,std::move(plan),[post,failureMessage](HRESULT code,std::size_t applied,std::size_t skipped) {
            if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED) || code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) {
                post({{"status","canceled"}});
            } else if (FAILED(code)) {
                post({{"status","rejected"},{"error",failureMessage}});
            } else post({{"status","applied"},{"applied",applied},{"skipped",skipped}});
        });
    } catch (...) {
        post({{"status","rejected"},{"error",english?"Could not process these properties.":"속성을 처리하지 못했습니다."}});
    }
    return true;
}
