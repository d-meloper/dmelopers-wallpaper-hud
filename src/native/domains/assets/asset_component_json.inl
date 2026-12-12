// Included by asset_library.cpp in its private namespace.
Json transitionProfileJson(const TransitionProfile& profile) {
    return Json{{"ease",static_cast<unsigned>(profile.ease)},
        {"delayMs",profile.delayMs},{"durationMs",profile.durationMs}};
}
TransitionProfile jsonTransitionProfile(const Json& value) {
    TransitionProfile profile;
    profile.ease=static_cast<Ease>(value.at("ease").get<unsigned>());
    profile.delayMs=value.at("delayMs").get<double>();
    profile.durationMs=value.at("durationMs").get<double>();
    if (!profile.valid()) throw E_INVALIDARG;
    return profile;
}
Json slotItemRatiosJson(const SlotItemSizeLink& link) {
    auto ratios=Json{{"widthRatio",link.widthRatio},{"heightRatio",link.heightRatio}};
    if (link.positionRatios) {
        ratios["xRatio"]=link.positionRatios->x;
        ratios["yRatio"]=link.positionRatios->y;
    }
    if (!link.sizeEnabled) ratios["sizeEnabled"]=false;
    return ratios;
}
SlotItemSizeLink readSlotItemRatios(const Json& value,ObjectId itemId) {
    const bool position=value.contains("xRatio");
    const bool sizeOverride=value.contains("sizeEnabled");
    if (!value.is_object() || value.size()!=(position?5u:3u)+unsigned(sizeOverride) || position!=value.contains("yRatio") ||
        !value.at("widthRatio").is_number() || !value.at("heightRatio").is_number()) throw E_INVALIDARG;
    SlotItemSizeLink link{itemId,value.at("widthRatio").get<double>(),value.at("heightRatio").get<double>()};
    if (position) {
        if (!value.at("xRatio").is_number() || !value.at("yRatio").is_number()) throw E_INVALIDARG;
        link.positionRatios=SlotItemPositionRatios{value.at("xRatio").get<double>(),value.at("yRatio").get<double>()};
    }
    if (sizeOverride) {
        const auto& enabled=value.at("sizeEnabled");
        if (!enabled.is_boolean() || enabled.get<bool>()) throw E_INVALIDARG;
        link.sizeEnabled=false;
    }
    if (!link.valid()) throw E_INVALIDARG;
    return link;
}
Json slotHoverLayoutJson(const SlotHoverLayoutSettings& value) {
    if (!value.valid()) throw E_INVALIDARG;
    Json saved={{"radius",value.radius},{"extraSpacing",value.extraSpacing}};
    if (value.grid) saved["grid"]=true;
    return saved;
}
SlotHoverLayoutSettings jsonSlotHoverLayout(const Json& value) {
    if (!value.is_object() || value.size()!=2u+unsigned(value.contains("grid")) || !value.contains("radius") ||
        !value.contains("extraSpacing") || !value.at("extraSpacing").is_number()) throw E_INVALIDARG;
    SlotHoverLayoutSettings settings{hoverFeedbackUnsigned(value.at("radius")),value.at("extraSpacing").get<double>(),
        value.value("grid",false)};
    if (!settings.valid()) throw E_INVALIDARG;
    return settings;
}
Json objectJson(const SavedObject& object) {
    const auto& t=object.transform;
    Json value{{"id",object.id},{"name",narrow(object.name)},
        {"transform",{{"x",t.x},{"y",t.y},{"scale",t.scale},{"rotation",t.rotation},
            {"leftClickAllowed",t.leftClickAllowed},{"dragAllowed",t.dragAllowed},{"rightClickAllowed",t.rightClickAllowed},
            {"hoverEnabled",t.hoverEnabled},{"active",
                object.basic.hoverReceive && hoverReceiveDisplays(object.basic.hoverReceive->kind)?false:t.active},
            {"position",static_cast<unsigned>(t.position)},{"loadOrder",t.loadOrder},
            {"sortingLayer",static_cast<unsigned>(t.sortingLayer)},{"dragEnabled",t.dragEnabled},
            {"dragSnapAlways",t.dragSnapAlways},{"behindDesktopIcons",t.behindDesktopIcons},
            {"sizeExplicit",t.sizeExplicit},{"width",t.width},{"height",t.height},
            {"monitorId",narrow(t.monitorId)},
            {"resizePivotX",static_cast<unsigned>(t.resizePivotX)},{"resizePivotY",static_cast<unsigned>(t.resizePivotY)},
            {"updateMs",t.updateMs}}},
        {"components",{{"basic",Json::object()},{"custom",Json::object()}}}};
    if (object.inputPolicyVersion!=1) throw E_INVALIDARG;
    value["inputPolicyVersion"]=object.inputPolicyVersion;
    if (!t.transparentClickThrough) value["transform"]["transparentClickThrough"]=false;
    if (t.blockEditInput) value["transform"]["blockEditInput"]=true;
    auto& basic=value["components"]["basic"];
    auto& custom=value["components"]["custom"];
    if (object.basic.image) {
        const auto& image=*object.basic.image;
        basic[componentJsonKey(ComponentType::Image)]={{"path",narrow(image.path)},{"width",image.width},{"height",image.height},
            {"animationSpeed",image.animationSpeed?Json(*image.animationSpeed):Json(nullptr)},
            {"crop",{{"top",image.cropTop},{"bottom",image.cropBottom},{"left",image.cropLeft},{"right",image.cropRight}}},
            {"pixelGrid",image.pixelGrid},{"shadow",imageShadowJson(image.shadow)},
            {"filterMode",image.filterMode==ImageFilterMode::Nearest?"nearest":"smooth"},
            {"nineSlice",imageNineSliceJson(image.nineSlice)}};
        if (image.flipX) basic[componentJsonKey(ComponentType::Image)]["flipX"]=true;
        if (image.flipY) basic[componentJsonKey(ComponentType::Image)]["flipY"]=true;
        if (image.colorFill!=ImageColorFill{}) basic[componentJsonKey(ComponentType::Image)]["colorFill"]=resource_data::colorFill(image.colorFill);
    }
    if (object.basic.text) basic[componentJsonKey(ComponentType::Text)]=textJson(*object.basic.text);
    if (object.basic.rectangle) basic[componentJsonKey(ComponentType::Rectangle)]=rectangleJson(*object.basic.rectangle);
    if (object.basic.outline) {
        const auto& outline=*object.basic.outline;
        basic[componentJsonKey(ComponentType::Outline)]={{"enabled",outline.enabled},{"explicitOptions",outline.options.explicitOptions},
            {"color",outline.options.value.color},{"width",outline.options.value.width},{"widthUnit","percent"}};
    }
    if (object.basic.clickAction) basic[componentJsonKey(ComponentType::ClickAction)]=launchActionJson(*object.basic.clickAction);
    if (object.basic.particlePlayback) basic[componentJsonKey(ComponentType::ParticlePlayback)]=particlePlaybackJson(*object.basic.particlePlayback);
    if (object.basic.audioPlayback) basic[componentJsonKey(ComponentType::AudioPlayback)]=audioPlaybackJson(*object.basic.audioPlayback);
    if (object.basic.childSize) {
        const auto& binding=*object.basic.childSize;
        basic[componentJsonKey(ComponentType::ChildSize)]={{"childId",binding.childId},{"widthEnabled",binding.widthEnabled},
            {"heightEnabled",binding.heightEnabled},{"widthOffset",binding.widthOffset},
            {"heightOffset",binding.heightOffset}};
    }
    if (object.basic.editExposure)
        basic[componentJsonKey(ComponentType::EditExposure)]=editExposureJson(*object.basic.editExposure);
    if (object.basic.hoverSend) basic[componentJsonKey(ComponentType::HoverSend)]={{"targetIds",object.basic.hoverSend->targetIds}};
    if (object.basic.hoverReceive) basic[componentJsonKey(ComponentType::HoverReceive)]={{"kind",static_cast<unsigned>(object.basic.hoverReceive->kind)},
        {"mode",static_cast<unsigned>(object.basic.hoverReceive->mode)}};
    if (object.basic.inputGroup) basic[componentJsonKey(ComponentType::InputGroup)]=true;
    if (object.basic.hoverFeedback) basic[componentJsonKey(ComponentType::HoverFeedback)]=hoverFeedbackJson(*object.basic.hoverFeedback);
    if (object.basic.animation) {
        const auto& animation=*object.basic.animation;
        basic[componentJsonKey(ComponentType::Animation)]={{"show",transitionProfileJson(animation.show)},
            {"value",transitionProfileJson(animation.value)},
            {"release",transitionProfileJson(animation.release)}};
        if (animation.showStartScale!=defaultShowStartScale)
            basic[componentJsonKey(ComponentType::Animation)]["showStartScale"]=animation.showStartScale;
        if (animation.releaseEndScale!=defaultReleaseEndScale)
            basic[componentJsonKey(ComponentType::Animation)]["releaseEndScale"]=animation.releaseEndScale;
        if (!animation.clips.empty())
            basic[componentJsonKey(ComponentType::Animation)]["clips"]=animationClipsJson(animation.clips);
    }
    if (object.custom.slot) {
        const auto& slot=*object.custom.slot;
        custom[componentJsonKey(ComponentType::Slot)]={{"skinAssigned",true},
            {"cell",slot.cell?Json{{"x",slot.cell->x},{"y",slot.cell->y}}:Json(nullptr)}};
        if (slot.itemSizeLink) {
            auto link=slotItemRatiosJson(*slot.itemSizeLink);
            link["itemId"]=slot.itemSizeLink->itemId;
            custom[componentJsonKey(ComponentType::Slot)]["itemSizeLink"]=std::move(link);
        }
    }
    if (object.custom.item) {
        custom[componentJsonKey(ComponentType::Item)]={{"adjustment",{{"x",0.0},{"y",0.0},{"scale",1.0}}}};
        if (!object.custom.item->name.empty()) custom[componentJsonKey(ComponentType::Item)]["name"]=narrow(object.custom.item->name);
        if (object.custom.item->tooltip) custom[componentJsonKey(ComponentType::Item)]["tooltip"]=itemTooltipJson(*object.custom.item->tooltip);
        if (object.custom.item->stretchImage) custom[componentJsonKey(ComponentType::Item)]["stretchImage"]=true;
    }
    if (object.custom.objectGroup) {
        const auto& group=*object.custom.objectGroup;
        auto& saved=custom[componentJsonKey(ComponentType::ObjectGroup)];
        saved={{"countX",group.countX},{"countY",group.countY},{"spaceX",group.spaceX},{"spaceY",group.spaceY},
            {"templateId",group.templateId},{"cellWidth",group.cellWidth},{"cellHeight",group.cellHeight},
            {"legacySlots",false},{"cells",Json::array()}};
        for (const auto& [cell,id]:group.cells) saved["cells"].push_back({{"x",cell.x},{"y",cell.y},{"objectId",id}});
        if (group.hoverLayout) saved["hoverLayout"]=slotHoverLayoutJson(*group.hoverLayout);
        if (group.fixedCells) saved["fixedCells"]=true;
        if (const auto& publicGroup=group.publicPrefab) {
            auto defaults=Json::array();
            for (const auto& [cell,baseline]:publicGroup->appliedDefaults) {
                auto row=publicObjectGroupBaselineJson(baseline);
                row["x"]=cell.x;row["y"]=cell.y;row["itemId"]=baseline.itemId;
                defaults.push_back(std::move(row));
            }
            saved["publicPrefab"]={{"prefabId",publicGroup->prefabId},{"hoverEnabled",publicGroup->hoverEnabled},
                {"appliedDefaults",std::move(defaults)}};
        }
    }
    if (object.custom.slotPresentation) {
        const auto& rule=*object.custom.slotPresentation;
        custom[componentJsonKey(ComponentType::SlotPresentation)]={{"sourceGroupId",rule.sourceGroupId?Json(*rule.sourceGroupId):Json(nullptr)},
            {"sourceEnabled",rule.sourceEnabled},{"itemScale",rule.itemScale}};
    }
    if (object.custom.indicatorBar) {
        const auto& bar=*object.custom.indicatorBar;
        auto& saved=custom[componentJsonKey(ComponentType::IndicatorBar)];
        saved={{"kind",static_cast<unsigned>(bar.kind)},{"emptyImagePath",narrow(bar.emptyImagePath)},
            {"source",static_cast<unsigned>(bar.source)},{"valueMode",static_cast<unsigned>(bar.valueMode)},
            {"direction",static_cast<unsigned>(bar.direction)},{"drive",narrow(bar.drive)},
            {"manualPercent",bar.manualPercent},{"cells",Json::array()}};
        for (const auto& cell:bar.cells) saved["cells"].push_back(
            {{"cellId",cell.cellId},{"emptyImageId",cell.emptyImageId},{"filledImageId",cell.filledImageId}});
    }
    if (object.custom.clock) custom[componentJsonKey(ComponentType::Clock)]=true;
    if (object.custom.clockText) custom[componentJsonKey(ComponentType::ClockText)]={{"use24Hour",object.custom.clockText->use24Hour},
        {"showAmPm",object.custom.clockText->showAmPm}};
    if (!object.disabledComponents.empty()) {
        auto& disabled=value["components"]["disabled"]=Json::array();
        for (const auto type:object.disabledComponents) {
            if (!componentDescriptor(type) || !hasComponent(object,type)) throw E_INVALIDARG;
            disabled.push_back(componentTypeKey(type));
        }
    }
    return value;
}

SavedObject jsonObject(const Json& value) {
    if (!value.is_object()) throw E_INVALIDARG;
    if (!value.contains("inputPolicyVersion") || stateUnsigned(value.at("inputPolicyVersion"))!=1)
        throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    SavedObject object;
    object.id=stateUnsigned(value.at("id"));object.name=wide(value.at("name").get<std::string>());
    const auto& t=value.at("transform");
    if (!t.is_object() || t.contains("interactable") || t.contains("draggable")) throw E_INVALIDARG;
    object.transform.x=t.at("x").get<double>();object.transform.y=t.at("y").get<double>();
    object.transform.scale=t.at("scale").get<double>();object.transform.rotation=t.at("rotation").get<double>();
    object.transform.leftClickAllowed=t.at("leftClickAllowed").get<bool>();
    object.transform.dragAllowed=t.at("dragAllowed").get<bool>();
    object.transform.rightClickAllowed=t.at("rightClickAllowed").get<bool>();
    object.transform.transparentClickThrough=t.value("transparentClickThrough",true);
    object.transform.blockEditInput=t.value("blockEditInput",false);
    object.transform.hoverEnabled=t.at("hoverEnabled").get<bool>();
    object.transform.active=t.at("active").get<bool>();
    object.transform.position=static_cast<ObjectPosition>(t.at("position").get<unsigned>());
    object.transform.loadOrder=t.at("loadOrder").get<std::int64_t>();
    object.transform.sortingLayer=static_cast<SortingLayer>(t.at("sortingLayer").get<unsigned>());
    object.transform.dragEnabled=t.at("dragEnabled").get<bool>();
    object.transform.dragSnapAlways=t.at("dragSnapAlways").get<bool>();
    object.transform.behindDesktopIcons=t.at("behindDesktopIcons").get<bool>();
    object.transform.sizeExplicit=t.at("sizeExplicit").get<bool>();
    object.transform.width=t.at("width").get<double>();object.transform.height=t.at("height").get<double>();
    object.transform.monitorId=wide(t.at("monitorId").get<std::string>());
    object.transform.resizePivotX=static_cast<ResizePivotX>(t.at("resizePivotX").get<unsigned>());
    object.transform.resizePivotY=static_cast<ResizePivotY>(t.at("resizePivotY").get<unsigned>());
    const auto& updateMs=t.at("updateMs");
    if (!updateMs.is_number_integer()) throw E_INVALIDARG;
    if (updateMs.is_number_unsigned()) {
        const auto milliseconds=updateMs.get<std::uint64_t>();
        if (milliseconds>static_cast<std::uint64_t>(maxObjectUpdateMs)) throw E_INVALIDARG;
        object.transform.updateMs=static_cast<std::int32_t>(milliseconds);
    } else {
        const auto milliseconds=updateMs.get<std::int64_t>();
        if (milliseconds<-1 || milliseconds>maxObjectUpdateMs) throw E_INVALIDARG;
        object.transform.updateMs=static_cast<std::int32_t>(milliseconds);
    }
    const auto& components=value.at("components");
    const auto& basic=components.at("basic");const auto& custom=components.at("custom");
    if (!basic.is_object() || !custom.is_object()) throw E_INVALIDARG;
    if (basic.contains(componentJsonKey(ComponentType::Image))) {
        const auto& saved=basic.at(componentJsonKey(ComponentType::Image));SavedImage image;
        image.path=wide(saved.at("path").get<std::string>());image.width=saved.at("width").get<double>();image.height=saved.at("height").get<double>();
        if (!saved.at("animationSpeed").is_null()) image.animationSpeed=saved.at("animationSpeed").get<double>();
        const auto& crop=saved.at("crop");image.cropTop=crop.at("top").get<double>();image.cropBottom=crop.at("bottom").get<double>();
        image.cropLeft=crop.at("left").get<double>();image.cropRight=crop.at("right").get<double>();
        image.pixelGrid=saved.at("pixelGrid").get<unsigned>();image.shadow=jsonImageShadow(saved.at("shadow"));
        const auto filter=saved.at("filterMode").get<std::string>();
        if (filter!="smooth" && filter!="nearest") throw E_INVALIDARG;
        image.filterMode=filter=="nearest"?ImageFilterMode::Nearest:ImageFilterMode::Smooth;
        image.nineSlice=jsonImageNineSlice(saved.at("nineSlice"));
        image.flipX=saved.value("flipX",false);image.flipY=saved.value("flipY",false);
        if (const auto fill=saved.find("colorFill");fill!=saved.end()) image.colorFill=resource_data::readColorFill(*fill);
        if (saved.contains("offsetX") || saved.contains("offsetY") || saved.contains("scale"))
            throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        object.basic.image=std::move(image);
    }
    if (basic.contains(componentJsonKey(ComponentType::Text))) object.basic.text=jsonText(basic.at(componentJsonKey(ComponentType::Text)));
    if (basic.contains(componentJsonKey(ComponentType::Rectangle))) object.basic.rectangle=jsonRectangle(basic.at(componentJsonKey(ComponentType::Rectangle)));
    if (basic.contains(componentJsonKey(ComponentType::Outline))) {
        const auto& saved=basic.at(componentJsonKey(ComponentType::Outline));OutlineComponent outline;
        requireHoverJsonFields(saved,{"enabled","explicitOptions","color","width","widthUnit"});
        // Missing unit is the old numeric setting, now interpreted as percent.
        if (saved.value("widthUnit",std::string("percent"))!="percent") throw E_INVALIDARG;
        outline.enabled=saved.at("enabled").get<bool>();outline.options.explicitOptions=saved.at("explicitOptions").get<bool>();
        outline.options.value={saved.at("color").get<std::uint32_t>(),saved.at("width").get<double>()};
        outline.resolved=outline.options.value;object.basic.outline=std::move(outline);
    }
    if (basic.contains(componentJsonKey(ComponentType::ClickAction))) object.basic.clickAction=jsonLaunchAction(basic.at(componentJsonKey(ComponentType::ClickAction)));
    if (basic.contains("particleEmitter")) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (basic.contains(componentJsonKey(ComponentType::ParticlePlayback)))
        object.basic.particlePlayback=jsonParticlePlayback(basic.at(componentJsonKey(ComponentType::ParticlePlayback)));
    if (basic.contains(componentJsonKey(ComponentType::AudioPlayback))) {
        object.basic.audioPlayback=jsonAudioPlayback(basic.at(componentJsonKey(ComponentType::AudioPlayback)));
    }
    if (basic.contains(componentJsonKey(ComponentType::ChildSize))) {
        const auto& saved=basic.at(componentJsonKey(ComponentType::ChildSize));ChildSizeComponent binding;
        binding.childId=stateUnsigned(saved.at("childId"));binding.widthEnabled=saved.at("widthEnabled").get<bool>();
        binding.heightEnabled=saved.at("heightEnabled").get<bool>();binding.widthOffset=saved.at("widthOffset").get<double>();
        binding.heightOffset=saved.at("heightOffset").get<double>();if (!binding.valid()) throw E_INVALIDARG;
        object.basic.childSize=binding;
    }
    if (basic.contains("editSelectionIgnore")) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (basic.contains(componentJsonKey(ComponentType::EditExposure)))
        object.basic.editExposure=readEditExposureJson(basic.at(componentJsonKey(ComponentType::EditExposure)));
    if (basic.contains(componentJsonKey(ComponentType::HoverSend))) {
        HoverSendComponent sender;
        for (const auto& id:basic.at(componentJsonKey(ComponentType::HoverSend)).at("targetIds")) sender.targetIds.push_back(stateUnsigned(id));
        if (sender.targetIds.size()>stateLimits::objects) throw E_INVALIDARG;
        object.basic.hoverSend=std::move(sender);
    }
    if (basic.contains(componentJsonKey(ComponentType::HoverReceive))) {
        const auto& saved=basic.at(componentJsonKey(ComponentType::HoverReceive));
        const auto kind=stateUnsigned(saved.at("kind")),mode=stateUnsigned(saved.at("mode"));
        if (kind>static_cast<unsigned>(HoverReceiveKind::SlotItemTextDisplay) ||
            mode>static_cast<unsigned>(HoverDisplayMode::FollowHoveredX)) throw E_INVALIDARG;
        object.basic.hoverReceive=HoverReceiveComponent{static_cast<HoverReceiveKind>(kind),
            static_cast<HoverDisplayMode>(mode)};
    }
    if (basic.contains(componentJsonKey(ComponentType::Animation))) {
        const auto& saved=basic.at(componentJsonKey(ComponentType::Animation));
        AnimationComponent animation;
        animation.show=jsonTransitionProfile(saved.at("show"));
        animation.value=jsonTransitionProfile(saved.at("value"));
        animation.release=jsonTransitionProfile(saved.at("release"));
        if (saved.contains("emphasis")) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        if (saved.contains("showStartScale")) {
            if (!saved.at("showStartScale").is_number()) throw E_INVALIDARG;
            animation.showStartScale=saved.at("showStartScale").get<double>();
        }
        if (saved.contains("releaseEndScale")) {
            if (!saved.at("releaseEndScale").is_number()) throw E_INVALIDARG;
            animation.releaseEndScale=saved.at("releaseEndScale").get<double>();
        }
        if (saved.contains("clips")) animation.clips=jsonAnimationClips(saved.at("clips"));
        if (!animation.valid()) throw E_INVALIDARG;
        object.basic.animation=animation;
    }
    if (basic.contains(componentJsonKey(ComponentType::InputGroup))) {
        if (basic.at(componentJsonKey(ComponentType::InputGroup))!=true) throw E_INVALIDARG;
        object.basic.inputGroup.emplace();
    }
    if (basic.contains(componentJsonKey(ComponentType::HoverFeedback)))
        object.basic.hoverFeedback=readHoverFeedbackJson(basic.at(componentJsonKey(ComponentType::HoverFeedback)));
    if (custom.contains(componentJsonKey(ComponentType::Slot))) {
        const auto& saved=custom.at(componentJsonKey(ComponentType::Slot));SlotComponent slot;
        if (saved.at("skinAssigned")!=true) throw E_INVALIDARG;
        if (!saved.at("cell").is_null()) slot.cell=SlotGridCell{saved.at("cell").at("x").get<unsigned>(),saved.at("cell").at("y").get<unsigned>()};
        if (const auto link=saved.find("itemSizeLink");link!=saved.end())
            slot.itemSizeLink=readSlotItemRatios(*link,stateUnsigned(link->at("itemId")));
        object.custom.slot=std::move(slot);
    }
    if (custom.contains(componentJsonKey(ComponentType::Item))) {
        const auto& saved=custom.at(componentJsonKey(ComponentType::Item));
        const auto& adjustment=saved.at("adjustment");
        if (adjustment!=Json{{"x",0.0},{"y",0.0},{"scale",1.0}})
            throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        ItemComponent item;
        item.name=wide(saved.value("name",std::string{}));
        if (saved.contains("tooltip")) item.tooltip=readItemTooltipJson(saved.at("tooltip"),stateUnsigned);
        item.stretchImage=saved.value("stretchImage",false);
        if (!item.valid()) throw E_INVALIDARG;object.custom.item=std::move(item);
    }
    if (custom.contains(componentJsonKey(ComponentType::ObjectGroup))) {
        const auto& saved=custom.at(componentJsonKey(ComponentType::ObjectGroup));ObjectGroupComponent group;
        group.countX=saved.at("countX").get<unsigned>();group.countY=saved.at("countY").get<unsigned>();
        group.spaceX=saved.at("spaceX").get<double>();group.spaceY=saved.at("spaceY").get<double>();
        group.templateId=stateUnsigned(saved.at("templateId"));group.cellWidth=saved.at("cellWidth").get<double>();group.cellHeight=saved.at("cellHeight").get<double>();
        if (saved.at("legacySlots")!=false) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        group.fixedCells=saved.value("fixedCells",false);
        if (saved.contains("hoverLayout")) group.hoverLayout=jsonSlotHoverLayout(saved.at("hoverLayout"));
        if (saved.contains("emphasis") || saved.contains("linkedHotbarGroupId") ||
            saved.contains("hotbarLinked") || saved.contains("linkedHotbarItemVisualScale"))
            throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        for (const auto& cell:saved.at("cells")) {
            if (!group.cells.emplace(SlotGridCell{cell.at("x").get<unsigned>(),cell.at("y").get<unsigned>()},stateUnsigned(cell.at("objectId"))).second) throw E_INVALIDARG;
        }
        if (saved.contains("publicPrefab")) {
            const auto& value=saved.at("publicPrefab");
            if (!value.is_object() || value.size()!=3 || !value.at("appliedDefaults").is_array() ||
                value.at("appliedDefaults").size()>stateLimits::objects) throw E_INVALIDARG;
            PublicObjectGroupSettings settings;
            settings.prefabId=value.at("prefabId").get<std::string>();
            settings.hoverEnabled=value.at("hoverEnabled").get<bool>();
            for (const auto& row:value.at("appliedDefaults")) {
                if (!row.is_object() || row.size()!=5) throw E_INVALIDARG;
                const auto x=stateUnsigned(row.at("x")),y=stateUnsigned(row.at("y"));
                if (x>=group.countX || y>=group.countY) throw E_INVALIDARG;
                const SlotGridCell cell{static_cast<unsigned>(x),static_cast<unsigned>(y)};
                const auto itemId=stateUnsigned(row.at("itemId"));
                auto baseline=jsonPublicObjectGroupBaseline({{"member",row.at("member")},{"item",row.at("item")}},itemId);
                if (!settings.appliedDefaults.emplace(cell,std::move(baseline)).second) throw E_INVALIDARG;
            }
            group.publicPrefab=std::move(settings);
        }
        if (!group.valid()) throw E_INVALIDARG;object.custom.objectGroup=std::move(group);
    }
    if (custom.contains(componentJsonKey(ComponentType::SlotPresentation))) {
        const auto& saved=custom.at(componentJsonKey(ComponentType::SlotPresentation));
        if (!saved.is_object() || !object.custom.objectGroup) throw E_INVALIDARG;
        SlotPresentationComponent rule;
        if (saved.contains("sourceGroupId") && !saved.at("sourceGroupId").is_null())
            rule.sourceGroupId=stateUnsigned(saved.at("sourceGroupId"));
        rule.sourceEnabled=saved.value("sourceEnabled",false);
        rule.itemScale=saved.value("itemScale",1.0);
        if (!rule.valid()) throw E_INVALIDARG;
        object.custom.slotPresentation=rule;
    }
    if (custom.contains(componentJsonKey(ComponentType::IndicatorBar))) {
        const auto& saved=custom.at(componentJsonKey(ComponentType::IndicatorBar));IndicatorBarComponent bar;
        bar.kind=static_cast<IndicatorBarKind>(saved.at("kind").get<unsigned>());
        bar.emptyImagePath=wide(saved.at("emptyImagePath").get<std::string>());
        bar.source=static_cast<IndicatorBarSource>(saved.at("source").get<unsigned>());
        bar.valueMode=static_cast<IndicatorBarValueMode>(saved.at("valueMode").get<unsigned>());
        bar.direction=static_cast<IndicatorBarDirection>(saved.at("direction").get<unsigned>());
        bar.drive=wide(saved.at("drive").get<std::string>());
        bar.manualPercent=saved.at("manualPercent").get<double>();
        for (const auto& cell:saved.at("cells")) bar.cells.push_back({stateUnsigned(cell.at("cellId")),
            stateUnsigned(cell.at("emptyImageId")),stateUnsigned(cell.at("filledImageId"))});
        if (!bar.valid()) throw E_INVALIDARG;object.custom.indicatorBar=std::move(bar);
    }
    if (custom.contains(componentJsonKey(ComponentType::Clock))) {
        if (custom.at(componentJsonKey(ComponentType::Clock))!=true) throw E_INVALIDARG;
        object.custom.clock.emplace();
    }
    if (custom.contains(componentJsonKey(ComponentType::ClockText))) {
        const auto& saved=custom.at(componentJsonKey(ComponentType::ClockText));
        if (!saved.is_object()) throw E_INVALIDARG;
        object.custom.clockText=ClockTextComponent{saved.at("use24Hour").get<bool>(),saved.at("showAmPm").get<bool>()};
    }
    if (components.contains("disabled")) {
        const auto& disabled=components.at("disabled");
        if (!disabled.is_array() || disabled.size()>componentDescriptors.size()) throw E_INVALIDARG;
        for (const auto& key:disabled) {
            if (!key.is_string()) throw E_INVALIDARG;
            const auto name=key.get<std::string>();
            const auto descriptor=std::find_if(componentDescriptors.begin(),componentDescriptors.end(),
                [&](const auto& entry){return name==entry.commandKey;});
            if (descriptor==componentDescriptors.end() || !hasComponent(object,descriptor->type) ||
                !object.disabledComponents.insert(descriptor->type).second) throw E_INVALIDARG;
        }
    }
    if (!validUpdateMsCombination(object)) throw E_INVALIDARG;
    const auto size=savedObjectSize(object);object.transform.width=size.first;object.transform.height=size.second;
    return object;
}

Json sceneJson(const ProbeState& scene) {
    Json result{{"objects",Json::array()},{"links",Json::array()},{"imageVisuals",Json::object()}};
    for (const auto& [key,visual]:scene.imageVisuals) result["imageVisuals"][narrow(key)]={
        {"offsetX",visual.offsetX},{"offsetY",visual.offsetY},{"scale",visual.scale}};
    for (const auto& object:scene.objects)
        result["objects"].push_back(objectJson(object));
    for (const auto& link:scene.links) result["links"].push_back({{"parent",link.parent},{"child",link.child}});
    if (!scene.particleDefinitions.empty()) {
        result["particleDefinitions"]=Json::array();
        for (const auto& definition:scene.particleDefinitions) result["particleDefinitions"].push_back(assetParticleDefinitionJson(definition));
    }
    if (!scene.eventBindings.empty()) {
        result["eventBindings"]=Json::array();
        for (const auto& binding:scene.eventBindings) result["eventBindings"].push_back(particleEventBindingJson(binding));
    }
    appendAudioSceneJson(result,scene.audio);
    return result;
}
