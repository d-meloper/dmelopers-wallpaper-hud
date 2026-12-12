// Included after the ObjectEditor controller, inside namespace hud.
namespace {
std::optional<double> objectEditorImageShadowExtentMaximum(ImageShadowProperty property) {
    using Property=ImageShadowProperty;
    if (property==Property::Distance || property==Property::Spread) return 30;
    if (property==Property::Blur) return 50;
    return {};
}

nlohmann::json objectEditorImageStyleValue(const ImageShadowValue& value) {
    return std::visit([](auto current) -> nlohmann::json {
        using Type=decltype(current);
        if constexpr (std::is_same_v<Type,ImageShadowType>)
            return current==ImageShadowType::Floor?"floor":"original";
        else if constexpr (std::is_same_v<Type,std::uint32_t>) {
            char rgb[8]{};
            std::snprintf(rgb,sizeof(rgb),"#%06x",static_cast<unsigned>(current));
            return std::string(rgb);
        } else return current;
    },value);
}

bool objectEditorImageStyleValuesMatch(ImageShadowProperty property,const nlohmann::json& first,
    const nlohmann::json& second) {
    return property==ImageShadowProperty::Angle?sameAngleDirection(first.get<double>(),second.get<double>()):first==second;
}

nlohmann::json objectEditorImageStyleRow(const ImageShadowField& field) {
    using Property=ImageShadowProperty;
    nlohmann::json row={{"field",field.name},{"defaultValue",objectEditorImageStyleValue(
        imageShadowValue(objectEditorDefaultImageShadow(),field.property))}};
    switch (field.property) {
    case Property::Enabled:
    case Property::FloorFill: row["kind"]="boolean";break;
    case Property::Type:
        row["kind"]="select";
        row["options"]=nlohmann::json::array({{{"value","original"}},{{"value","floor"}}});
        break;
    case Property::Color: row["kind"]="color";break;
    default:
        row["kind"]="number";row["min"]=0;row["step"]=1;
        if (field.property==Property::Opacity) {row["max"]=1;row["step"]=0.01;}
        else if (field.property==Property::Angle) row["max"]=fullTurnDegrees;
        else if (const auto maximum=objectEditorImageShadowExtentMaximum(field.property)) row["max"]=*maximum;
        else if (field.property==Property::FloorContactFraction || field.property==Property::FloorAlphaThreshold)
            row["step"]=0.01;
        break;
    }
    return row;
}

constexpr std::string_view imageOutlineEnabled="image.outline.enabled";
constexpr std::string_view imageOutlineColor="image.outline.color";
constexpr std::string_view imageOutlineWidth="image.outline.width";
constexpr std::array imageOutlineFields{imageOutlineEnabled,imageOutlineColor,imageOutlineWidth};
constexpr double imageOutlineWidthMaximum=10;
constexpr std::string_view imageColorFillEnabled="image.colorFill.enabled";
constexpr std::string_view imageColorFillColor="image.colorFill.color";
constexpr std::string_view imageColorFillStrength="image.colorFill.strength";
constexpr std::array imageColorFillFields{imageColorFillEnabled,imageColorFillColor,imageColorFillStrength};

nlohmann::json objectEditorColorFillValue(const ImageColorFill& fill,std::string_view field) {
    if (field==imageColorFillEnabled) return fill.enabled;
    if (field==imageColorFillColor) return objectEditorImageStyleValue(fill.color);
    return fill.strength;
}

nlohmann::json objectEditorOutlineValue(const SavedObject& object,std::string_view field) {
    const auto outline=object.basic.outline.value_or(OutlineComponent{});
    if (field==imageOutlineEnabled) return outline.enabled;
    if (field==imageOutlineColor) return objectEditorImageStyleValue(outline.options.value.color);
    return outline.options.value.width;
}

std::uint32_t objectEditorImageStyleColor(const nlohmann::json& value) {
    if (value.is_string()) {
        const auto& rgb=value.get_ref<const std::string&>();
        if (rgb.size()!=7 || rgb.front()!='#') throw E_INVALIDARG;
        std::uint32_t color{};
        const auto result=std::from_chars(rgb.data()+1,rgb.data()+rgb.size(),color,16);
        if (result.ec!=std::errc{} || result.ptr!=rgb.data()+rgb.size()) throw E_INVALIDARG;
        return color;
    }
    if (!value.is_number_integer() || value.get<std::uint64_t>()>0xffffff) throw E_INVALIDARG;
    return value.get<std::uint32_t>();
}

template<class Targets,class ReadObject,class ReadMetadata>
UserEditPatch planObjectEditorImageStyleField(const Targets& targets,ReadObject readObject,ReadMetadata readMetadata,
    std::string_view name,const nlohmann::json& value,bool commit) {
    using Property=ImageShadowProperty;
    using nlohmann::json;
    UserEditPatch patch;
    if (std::ranges::find(imageOutlineFields,name)!=imageOutlineFields.end()) {
        const bool enabledField=name==imageOutlineEnabled;
        const auto commonField=name==imageOutlineColor?"outline.color":"outline.width";
        const auto normalized=name==imageOutlineColor?json(objectEditorImageStyleColor(value)):value;
        if (enabledField && !normalized.is_boolean()) throw E_INVALIDARG;
        if (name==imageOutlineWidth && (!normalized.is_number() || normalized.get<double>()>imageOutlineWidthMaximum))
            throw E_INVALIDARG;
        std::vector<asset_common::TargetKey> excluded;
        for (const auto& source:targets) {
            const auto* object=readObject(source.id);
            if (!object || !object->componentEnabled(ComponentType::Outline)) throw E_ACCESSDENIED;
            auto changed=*object;
            if (!changed.basic.outline) changed.basic.outline.emplace();
            if (enabledField) changed.basic.outline->enabled=normalized.get<bool>();
            else asset_common::setField(changed,commonField,normalized);
            patch.value=objectEditorOutlineValue(changed,name);
            if (patch.value==objectEditorOutlineValue(*object,name)) continue;
            if (!enabledField && commit) excluded.emplace_back(source.id,commonField);
            patch.objects.push_back(std::move(changed));
        }
        if (!excluded.empty()) {
            const auto previous=readMetadata();
            ProbeState metadata;
            metadata.libraryMetadata=previous;
            asset_common::excludeFields(metadata,excluded);
            if (metadata.libraryMetadata!=previous) patch.libraryMetadata=std::move(metadata.libraryMetadata);
        }
        return patch;
    }

    if (std::ranges::find(imageColorFillFields,name)!=imageColorFillFields.end()) {
        ImageColorFill change;
        if (name==imageColorFillEnabled) {
            if (!value.is_boolean()) throw E_INVALIDARG;
            change.enabled=value.get<bool>();
        } else if (name==imageColorFillColor) change.color=objectEditorImageStyleColor(value);
        else {
            if (!value.is_number()) throw E_INVALIDARG;
            const auto strength=value.get<double>();
            if (!std::isfinite(strength) || strength<0 || strength>100 || std::floor(strength)!=strength) throw E_INVALIDARG;
            change.strength=static_cast<unsigned>(strength);
        }
        patch.value=objectEditorColorFillValue(change,name);
        for (const auto& source:targets) {
            const auto* object=readObject(source.id);
            if (!object || !object->basic.image || !object->componentEnabled(ComponentType::Image)) throw E_ACCESSDENIED;
            if (patch.value==objectEditorColorFillValue(object->basic.image->colorFill,name)) continue;
            auto updated=*object;
            auto& fill=updated.basic.image->colorFill;
            if (name==imageColorFillEnabled) fill.enabled=change.enabled;
            else if (name==imageColorFillColor) fill.color=change.color;
            else fill.strength=change.strength;
            patch.objects.push_back(std::move(updated));
        }
        return patch;
    }

    const auto field=std::ranges::find(imageShadowFields,name,&ImageShadowField::name);
    if (field==imageShadowFields.end()) throw E_INVALIDARG;
    const auto edit=parseImageShadowPatch(field->property,field->property==Property::Color?
        json(objectEditorImageStyleColor(value)):value);
    if (const auto maximum=objectEditorImageShadowExtentMaximum(field->property);
        maximum && std::get<double>(edit.value)>*maximum) throw E_INVALIDARG;
    patch.value=objectEditorImageStyleValue(edit.value);
    for (const auto& source:targets) {
        const auto* object=readObject(source.id);
        if (!object || !object->basic.image) throw E_ACCESSDENIED;
        const auto& previous=object->basic.image->shadow;
        if (field->property>=Property::FloorContactFraction && previous.type!=ImageShadowType::Floor)
            throw E_ACCESSDENIED;
        auto shadow=previous;
        if (!applyImageShadowPatch(shadow,edit)) throw E_INVALIDARG;
        if (shadow==previous) continue;
        auto changed=*object;
        changed.basic.image->shadow=shadow;
        patch.objects.push_back(std::move(changed));
    }
    return patch;
}

}

std::optional<Probe::ObjectEditorImageStyleTarget> Probe::objectEditorImageStyleTarget(const SceneSnapshot& snapshot,ObjectId id) {
    const auto* saved=snapshot.object(id);
    if (!saved || !saved->basic.image || !saved->componentEnabled(ComponentType::Image)) return {};
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(id);
    if (found==indices.end()) return {};
    const auto& live=sceneManager_.objectAt(found->second);
    if (!live.basic.image || !live.componentEnabled(ComponentType::Image)) return {};
    const auto& path=saved->basic.image->path;
    const auto& image=live.basic.image->image;
    if (path.empty() || live.basic.image->path!=path || !image || !image->width || !image->height ||
        isMissingResourceImage(*image)) return {};
    return ObjectEditorImageStyleTarget{id,path,image.get()};
}

void Probe::projectObjectEditorImageStyle(nlohmann::json& editor) {
    const auto accepted=sceneHistory_.acceptedSnapshot();
    const auto& snapshot=*accepted;
    std::array<bool,3> projected{};
    for (auto& row:editor.at("rows")) {
        if (row.at("field")!="image.path" || row.value("disabled",false)) continue;
        const auto index=objectEditorTargetIndex(row.value("target",std::string{}));
        auto ids=objectEditorPreviewTargets(*userEditBindings_,row);
        std::ranges::sort(ids);
        ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
        if (ids.empty()) continue;
        std::vector<ObjectEditorImageStyleTarget> targets;
        for (const auto id:ids) {
            auto target=objectEditorImageStyleTarget(snapshot,id);
            if (!target) break;
            targets.push_back(std::move(*target));
        }
        if (targets.size()!=ids.size()) continue;
        auto& binding=objectEditorImageStyleBindings_.at(index);
        if (!binding || binding->version!=objectEditorVersion_ || binding->targets!=targets)
            binding=ObjectEditorImageStyleBinding{objectEditorVersion_,newStateIdentity(),std::move(targets)};
        row["imageStyleToken"]=binding->token;
        auto& rows=row["imageStyleRows"]=nlohmann::json::array();
        for (const auto& field:imageShadowFields) {
            auto option=objectEditorImageStyleRow(field);
            const auto value=[&](ObjectId id) {
                return objectEditorImageStyleValue(imageShadowValue(snapshot.object(id)->basic.image->shadow,field.property));
            };
            const auto first=value(ids.front());
            const auto mixed=std::ranges::any_of(ids,[&](auto id) {
                return !objectEditorImageStyleValuesMatch(field.property,first,value(id));
            });
            option["mixed"]=mixed;
            option["value"]=mixed?nlohmann::json():first;
            rows.push_back(std::move(option));
        }
        const bool outlineDisabled=std::ranges::any_of(ids,[&](auto id) {
            return !snapshot.object(id)->componentEnabled(ComponentType::Outline);
        });
        for (const auto field:imageOutlineFields) {
            auto value=objectEditorOutlineValue(*snapshot.object(ids.front()),field);
            const bool mixed=std::ranges::any_of(ids,[&](auto id) {
                return objectEditorOutlineValue(*snapshot.object(id),field)!=value;
            });
            nlohmann::json option={{"field",field},{"mixed",mixed},{"disabled",outlineDisabled},
                {"value",mixed?nlohmann::json():std::move(value)}};
            if (field==imageOutlineEnabled) option["kind"]="boolean";
            else if (field==imageOutlineColor) option["kind"]="color";
            else {
                option["kind"]="number";
                option["min"]=0;option["max"]=imageOutlineWidthMaximum;option["step"]=0.1;
                option["defaultValue"]=OutlineStyle{}.width;
            }
            rows.push_back(std::move(option));
        }
        for (const auto field:imageColorFillFields) {
            const auto value=[&](ObjectId id) {
                return objectEditorColorFillValue(snapshot.object(id)->basic.image->colorFill,field);
            };
            auto first=value(ids.front());
            const bool mixed=std::ranges::any_of(ids,[&](auto id) { return value(id)!=first; });
            nlohmann::json option={{"field",field},{"mixed",mixed},{"value",mixed?nlohmann::json():std::move(first)},
                {"defaultValue",objectEditorColorFillValue({},field)}};
            if (field==imageColorFillEnabled) option["kind"]="boolean";
            else if (field==imageColorFillColor) option["kind"]="color";
            else {
                option["kind"]="number";
                option["min"]=0;option["max"]=100;option["step"]=1;
            }
            rows.push_back(std::move(option));
        }
        projected.at(index)=true;
    }
    if (const auto& slot=objectEditorImageStyleBindings_[objectEditorTargetIndex("slot")];slot && projected[objectEditorTargetIndex("slot")])
        for (auto& row:editor.at("rows"))
            if (objectEditorRowMatches(row,imageNineSliceBorderDensityField,"slot")) row["imageStyleToken"]=slot->token;
    for (std::size_t index=0;index<projected.size();++index)
        if (!projected[index]) objectEditorImageStyleBindings_[index].reset();
    if (objectEditorImageStylePreview_ && !activeObjectEditorImageStylePreview())
        clearObjectEditorImageStylePreview();
}

HRESULT Probe::applyObjectEditorImageStyleCommand(const nlohmann::json& command) {
    using nlohmann::json;
    const auto& name=command.at("field").get_ref<const std::string&>();
    const auto field=std::ranges::find(imageShadowFields,std::string_view(name),&ImageShadowField::name);
    const bool outlineEdit=std::ranges::find(imageOutlineFields,std::string_view(name))!=imageOutlineFields.end();
    const bool colorFillEdit=std::ranges::find(imageColorFillFields,std::string_view(name))!=imageColorFillFields.end();
    const bool densityEdit=name==imageNineSliceBorderDensityField;
    if (field==imageShadowFields.end() && !outlineEdit && !colorFillEdit && !densityEdit) return E_INVALIDARG;
    const auto target=command.value("target",std::string{});
    const auto& binding=objectEditorImageStyleBindings_.at(objectEditorTargetIndex(target));
    if (!binding || binding->version!=objectEditorVersion_ || command.at("imageStyleToken")!=binding->token || !objectEditorVisible())
        return E_ACCESSDENIED;
    const auto accepted=sceneHistory_.acceptedSnapshot();
    const auto& snapshot=*accepted;
    for (const auto& source:binding->targets)
        if (objectEditorImageStyleTarget(snapshot,source.id)!=source) return E_ACCESSDENIED;
    const SavedObject* densitySlot{};
    if (densityEdit) {
        if (target!="slot" || objectEditorIds_.size()!=1 || binding->targets.size()!=1) return E_ACCESSDENIED;
        const auto id=objectEditorDefaultsTarget(*userEditBindings_,snapshot,*objectEditorIds_.begin());
        if (id!=binding->targets.front().id || !objectEditorUsesSlot(*userEditBindings_,snapshot,id)) return E_ACCESSDENIED;
        densitySlot=snapshot.object(id);
        if (!densitySlot || !objectEditorSlotNineSliceImage(*densitySlot)) return E_ACCESSDENIED;
    }

    const auto& phase=command.at("imageStyleGesture").get_ref<const std::string&>();
    const InteractiveKey key{command.at("clientId").get<std::string>(),command.at("instanceId").get<std::string>(),
        command.at("controlId").get<std::string>()};
    const auto acceptedValue=[&](ObjectId id) -> json {
        const auto& object=*snapshot.object(id);
        if (densitySlot) return densitySlot->basic.image->nineSlice.borderDensity;
        if (colorFillEdit) return objectEditorColorFillValue(object.basic.image->colorFill,name);
        return outlineEdit?objectEditorOutlineValue(object,name):
            objectEditorImageStyleValue(imageShadowValue(object.basic.image->shadow,field->property));
    };
    if (phase=="cancel") {
        const auto first=acceptedValue(binding->targets.front().id);
        const auto mixed=std::ranges::any_of(binding->targets,[&](const auto& source) {
            const auto value=acceptedValue(source.id);
            return outlineEdit || colorFillEdit || densityEdit?value!=first:!objectEditorImageStyleValuesMatch(field->property,first,value);
        });
        if (objectEditorImageStylePreview_ && objectEditorImageStylePreview_->owner==objectEditorImageStyleOwner(command))
            clearObjectEditorImageStylePreview();
        auto& ack=interactiveStreams_.at(key).ack;
        ack["status"]="applied";
        ack["value"]=mixed?json():first;
        ack["mixed"]=mixed;
        ack["acceptedGeneration"]=stateWireUnsigned(sceneHistory_.acceptedGeneration());
        dirtyInteractiveAcks_.insert(key);
        updateInteractiveUserEdit(json::array(),false,false,objectEditorImageStyleFieldDelta(command,ack["value"],mixed));
        return S_OK;
    }
    auto patch=[&] {
        const auto& value=command.at("value");
        if (!densitySlot) return planObjectEditorImageStyleField(binding->targets,[&](ObjectId id) { return snapshot.object(id); },
            [&] { return snapshot.libraryMetadata(); },name,value,phase=="commit");
        if (!value.is_number() || !std::isfinite(value.get<double>())) throw E_INVALIDARG;
        const auto bounded=std::clamp(value.get<double>(),0.0,slotBorderDensityMax);
        const auto density=std::round(bounded*slotBorderDensityStepsPerUnit)/slotBorderDensityStepsPerUnit;
        UserEditPatch change;
        change.value=density;
        if (density!=densitySlot->basic.image->nineSlice.borderDensity) {
            auto updated=*densitySlot;
            auto& slice=updated.basic.image->nineSlice;
            if (!applyImageNineSlicePatch(slice,{ImageNineSliceProperty::BorderDensity,density})) throw E_INVALIDARG;
            if (phase=="commit") change.libraryMetadata=gallery_scene::libraryMetadataWithUpdatedNineSlice(snapshot,*densitySlot,slice);
            change.objects.push_back(std::move(updated));
        }
        return change;
    }();
    const bool changed=!patch.objects.empty();
    // A changed commit advances the accepted generation. Retire the old
    // visual before composing it so another control's pending preview cannot
    // override the just-accepted outline or shadow.
    const bool clearPreview=phase=="commit" && objectEditorImageStylePreview_ &&
        (changed || objectEditorImageStylePreview_->owner==objectEditorImageStyleOwner(command));
    if (clearPreview) clearObjectEditorImageStylePreview(!changed);
    const auto repaintAcceptedStyle=[&] {
        if (clearPreview && changed)
            try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
    };
    try {
        const auto code=applyInteractiveUserEdit(std::move(patch),command);
        if (FAILED(code)) repaintAcceptedStyle();
        return code;
    } catch (...) {
        repaintAcceptedStyle();
        throw;
    }
}

HRESULT Probe::presentObjectEditorImageStylePreview(const nlohmann::json& command,std::span<const SavedObject> objects) {
    ObjectEditorImageStylePreview next{workspaceEpoch_,sceneHistory_.acceptedGeneration(),objectEditorVersion_,
        objectEditorImageStyleOwner(command),command.at("imageStyleToken").get<std::string>(),{}};
    const auto& snapshot=*sceneHistory_.acceptedSnapshot();
    for (const auto& staged:objects) {
        const auto* previous=snapshot.object(staged.id);
        if (!previous || !previous->basic.image || !staged.basic.image) continue;
        ImageStylePreview style;
        if (staged.basic.image->shadow!=previous->basic.image->shadow) style.shadow=staged.basic.image->shadow;
        if (staged.basic.image->nineSlice!=previous->basic.image->nineSlice) style.nineSlice=staged.basic.image->nineSlice;
        if (staged.basic.image->colorFill!=previous->basic.image->colorFill) style.colorFill=staged.basic.image->colorFill;
        if (staged.basic.outline!=previous->basic.outline) {
            const auto outline=staged.basic.outline.value_or(OutlineComponent{});
            style.outline=ImageStylePreview::Outline{outline.enabled,outline.resolved};
        }
        if (!style.shadow && !style.outline && !style.nineSlice && !style.colorFill) continue;
        if (const auto source=objectEditorImageStyleTarget(snapshot,staged.id))
            next.styles.emplace(staged.id,std::pair{source->image,std::move(style)});
    }
    if (next.styles.empty() && (!objectEditorImageStylePreview_ ||
        objectEditorImageStylePreview_->owner!=next.owner)) return S_OK;
    if (objectEditorImageStylePreview_ && objectEditorImageStylePreview_->styles==next.styles) {
        objectEditorImageStylePreview_=std::move(next);
        return S_OK;
    }
    auto previous=std::exchange(objectEditorImageStylePreview_,next.styles.empty()?std::nullopt:
        std::optional(std::move(next)));
    try { if (synchronizeScene(SceneSync::EditorPreview)) return S_OK; } catch (...) {}
    objectEditorImageStylePreview_=std::move(previous);
    try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
    return E_FAIL;
}

void Probe::clearObjectEditorImageStylePreview(bool repaint) noexcept {
    if (!objectEditorImageStylePreview_) return;
    objectEditorImageStylePreview_.reset();
    if (repaint && stateReady_ && !closing_ && !closeRequested_ && !restoring_)
        try { synchronizeScene(SceneSync::EditorPreview); } catch (...) {}
}

const Probe::ObjectEditorImageStylePreview* Probe::activeObjectEditorImageStylePreview() const {
    if (!objectEditorImageStylePreview_ || !editMode_ || closing_ || closeRequested_ || restoring_ || loading_ || uiFrozen_ ||
        objectEditorWaitingForBindings_ || !objectEditorVisible() || objectEditorImageStylePreview_->epoch!=workspaceEpoch_ ||
        objectEditorImageStylePreview_->generation!=sceneHistory_.acceptedGeneration() ||
        objectEditorImageStylePreview_->version!=objectEditorVersion_ ||
        std::ranges::none_of(objectEditorImageStyleBindings_,[&](const auto& binding) {
            return binding && binding->token==objectEditorImageStylePreview_->token;
        })) return nullptr;
    return &*objectEditorImageStylePreview_;
}

void Probe::recordObjectEditorComposedPreview(const std::array<std::vector<RenderItem>,sceneSurfaceCount>& layers,
    const DecodedImage* displayRaster) noexcept {
    if (!objectEditorComposedPreview_) return;
    try {
        auto& view=*objectEditorComposedPreview_;
        const auto& binding=objectEditorImageStyleBindings_.at(objectEditorTargetIndex(view.target));
        if (!editMode_ || objectEditorPending_ || objectEditorWaitingForBindings_ || !objectEditorVisible() ||
            view.version!=objectEditorVersion_ || !binding || view.styleToken!=binding->token) {
            objectEditorComposedPreview_.reset();
            return;
        }
        if (view.record(layers,displayRaster,screen_.dpi)) objectEditorWindow_->postEvent({
            {"kind","objectEditorComposedPreviewChanged"},{"detailPreviewId",view.viewId},
            {"imageStyleToken",view.styleToken},{"paintRevision",stateWireUnsigned(view.revision)}});
    } catch (...) { objectEditorComposedPreview_.reset(); }
}

bool Probe::objectEditorComposedPreviewCommand(const nlohmann::json& command) {
    using nlohmann::json;
    const bool close=command.value("action",std::string{})=="objectEditor.previewClose";
    json reply={{"kind","objectEditorPreviewFrame"},{"status","unavailable"}};
    for (const auto* key:{"requestId","session","targetVersion","previewToken","imageStyleToken","detailPreviewId"}) {
        const auto found=command.find(key);
        if (found==command.end() || !found->is_string() || found->get_ref<const std::string&>().size()>128) return true;
        reply[key]=*found;
    }
    const auto& id=command.at("detailPreviewId").get_ref<const std::string&>();
    const auto& token=command.at("imageStyleToken").get_ref<const std::string&>();
    if (id.empty() || token.empty()) return true;
    if (close) {
        if (const auto& view=objectEditorComposedPreview_;view && view->viewId==id && view->styleToken==token &&
            command.at("session")==view->session) objectEditorComposedPreview_.reset();
        return true;
    }
    try {
        const auto target=command.value("target",std::string{});
        if (!target.empty()) reply["target"]=target;
        const auto elapsed=command.at("elapsedMs").get<double>();
        if (!renderer_ || !objectEditorVisible() || objectEditorPending_ || !std::isfinite(elapsed) || elapsed<0 ||
            command.at("previewToken")!=token || !objectEditorInputCurrent(command)) throw E_ACCESSDENIED;
        const auto& binding=objectEditorImageStyleBindings_.at(objectEditorTargetIndex(target));
        if (!binding || binding->version!=objectEditorVersion_ || binding->token!=token || binding->targets.empty())
            throw E_ACCESSDENIED;
        const auto& editor=objectEditorLastModel_.at("objectEditor");
        if (std::ranges::none_of(editor.at("rows"),[&](const json& row) {
            return objectEditorRowMatches(row,"image.path",target) && !row.value("mixed",false) &&
                row.value("imageStyleToken",std::string{})==token;
        })) throw E_ACCESSDENIED;
        const auto& accepted=*sceneHistory_.acceptedSnapshot();
        const auto& requested=binding->targets.front();
        if (objectEditorImageStyleTarget(accepted,requested.id)!=requested) throw E_ACCESSDENIED;
        const auto* live=sceneManager_.find(requested.id);
        const auto image=live?live->image():nullptr;
        if (!image || image.get()!=requested.image) throw E_ACCESSDENIED;

        auto paintId=requested.id;
        unsigned imagePart{};
        if (target=="item" && editor.contains("slotId")) {
            const auto selectedId=stateUnsigned(editor.at("slotId"));
            const auto& objects=sceneManager_.objects();
            const auto& graph=sceneManager_.graph();
            const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
            const auto sourceSlot=activeItemSlot(objects,graph,indices,requested.id);
            const auto slots=sceneCache_.slotPresentation(objects,graph);
            if (sourceSlot && selectedId!=*sourceSlot && slots->sourceSlot(selectedId)==sourceSlot) {
                paintId=selectedId;imagePart=linkedSlotAliasPart;
            }
        }
        if (const auto& view=objectEditorComposedPreview_;!view || view->viewId!=id || view->styleToken!=token ||
            view->version!=objectEditorVersion_ || view->paintId!=paintId || view->imagePart!=imagePart || view->source.lock()!=image) {
            ObjectEditorComposedPreview next;
            next.viewId=id;next.session=objectEditorSession_;next.styleToken=token;next.target=target;
            next.version=objectEditorVersion_;next.paintId=paintId;next.imagePart=imagePart;next.source=image;
            objectEditorComposedPreview_=std::move(next);
            if (!synchronizeScene(SceneSync::EditorPreview)) {
                objectEditorComposedPreview_.reset();
                throw E_FAIL;
            }
        }
        if (!objectEditorComposedPreview_ || objectEditorComposedPreview_->viewId!=id) throw E_ACCESSDENIED;
        auto& view=*objectEditorComposedPreview_;
        const auto revision=stateWireUnsigned(view.revision);
        reply["paintRevision"]=revision;
        auto frame=std::size_t{};
        bool finished=false;
        if (image->animated()) {
            Playback playback;playback.advance(elapsed,image->durationMs,image->loopCount);
            frame=playback.frame(image->frameEndsMs);finished=playback.finished;
        }
        reply["frame"]=frame;reply["finished"]=finished;
        const auto paint=view.frame(frame);
        if (!paint) reply["empty"]=true;
        else if (!command.contains("previousFrame") || command.at("previousFrame")!=frame ||
            !command.contains("previousPaintRevision") || command.at("previousPaintRevision")!=revision) {
            ImageDetailsPreviewPixels pixels;
            if (const auto code=renderer_->renderImageDetailsPreview(paint->image,paint->shadow?&*paint->shadow:nullptr,view.dpi,pixels);FAILED(code))
                throw code;
            using Microsoft::WRL::ComPtr;
            if (!view.pngFactory) {
                const auto code=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&view.pngFactory));
                if (FAILED(code)) throw code;
            }
            ComPtr<IWICBitmap> bitmap;
            if (const auto code=view.pngFactory->CreateBitmapFromMemory(pixels.width,pixels.height,GUID_WICPixelFormat32bppPBGRA,
                pixels.width*4,static_cast<UINT>(pixels.premultipliedBgra.size()),pixels.premultipliedBgra.data(),&bitmap);FAILED(code))
                throw code;
            auto encoded=encodeObjectEditorPng(*view.pngFactory.Get(),*bitmap.Get(),384*1024);
            if (encoded.empty()) throw E_FAIL;
            reply["source"]=std::move(encoded);
        }
        reply["status"]="ok";
    } catch (...) { reply["status"]="unavailable"; }
    if (objectEditorWindow_) objectEditorWindow_->postEvent(std::move(reply));
    return true;
}
