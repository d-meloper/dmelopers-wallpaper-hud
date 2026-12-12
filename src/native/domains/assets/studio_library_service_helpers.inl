// Included by library_service.cpp inside hud's unnamed namespace.
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
#error "Wallpaper HUD authoring source cannot be included for the user host."
#endif

ComponentType commandComponentType(const std::string& key) {
    for (const auto& descriptor:componentDescriptors) if (key==descriptor.commandKey) return descriptor.type;
    throw E_INVALIDARG;
}
ComponentValue commandComponentValue(ComponentType type,const json& value) {
    if (!value.is_object() && type!=ComponentType::Clock) throw E_INVALIDARG;
    switch (type) {
    case ComponentType::Image: {
        SavedImage image;image.path=wide(value.at("path").get<std::string>());
        image.width=value.at("width").get<double>();image.height=value.at("height").get<double>();
        if (value.contains("offsetX") || value.contains("offsetY") || value.contains("scale")) throw E_INVALIDARG;
        if (!value.at("animationSpeed").is_null()) image.animationSpeed=value.at("animationSpeed").get<double>();
        const auto& crop=value.at("crop");image.cropTop=crop.at("top").get<double>();image.cropBottom=crop.at("bottom").get<double>();
        image.cropLeft=crop.at("left").get<double>();image.cropRight=crop.at("right").get<double>();
        image.pixelGrid=textJsonUnsigned(value.at("pixelGrid"));
        const auto& shadow=value.at("shadow");image.shadow.enabled=shadow.at("enabled").get<bool>();
        image.shadow.color=textJsonUnsigned(shadow.at("color"));image.shadow.opacity=shadow.at("opacity").get<double>();
        image.shadow.blur=shadow.at("blur").get<double>();image.shadow.angle=shadow.at("angle").get<double>();
        image.shadow.distance=shadow.at("distance").get<double>();image.shadow.spread=shadow.at("spread").get<double>();
        if (shadow.contains("type")) {
            const auto kind=imageShadowTypeFromName(shadow.at("type").get<std::string>());
            if (!kind) throw E_INVALIDARG;
            image.shadow.type=*kind;
        }
        if (shadow.contains("floor")) {
            const auto& floor=shadow.at("floor");
            if (!floor.is_object() || floor.size()!=4) throw E_INVALIDARG;
            image.shadow.floor={floor.at("contactFraction").get<double>(),floor.at("thicknessDip").get<double>(),
                floor.at("alphaThreshold").get<double>(),floor.at("fill").get<bool>()};
            if (!image.shadow.floor.valid()) throw E_INVALIDARG;
        }
        const auto mode=value.at("filterMode").get<std::string>();
        if (mode!="smooth" && mode!="nearest") throw E_INVALIDARG;
        image.filterMode=mode=="nearest"?ImageFilterMode::Nearest:ImageFilterMode::Smooth;
        const auto& slice=value.at("nineSlice");image.nineSlice.enabled=slice.at("enabled").get<bool>();
        image.nineSlice.left=textJsonUnsigned(slice.at("left"));image.nineSlice.top=textJsonUnsigned(slice.at("top"));
        image.nineSlice.right=textJsonUnsigned(slice.at("right"));image.nineSlice.bottom=textJsonUnsigned(slice.at("bottom"));
        image.nineSlice.borderDensity=slice.value("borderDensity",1.0);
        if (slice.contains("borderMode")) image.nineSlice.borderMode=resource_data::readNineSliceBorderMode(slice.at("borderMode"));
        image.flipX=value.value("flipX",false);image.flipY=value.value("flipY",false);
        if (const auto fill=value.find("colorFill");fill!=value.end()) image.colorFill=resource_data::readColorFill(*fill);
        return image;
    }
    case ComponentType::Text:return jsonText(value);
    case ComponentType::ParticlePlayback:return jsonParticlePlayback(value);
    case ComponentType::AudioPlayback: {
        return jsonAudioPlayback(value);
    }
    case ComponentType::Rectangle:return RectangleComponent{value.at("width").get<double>(),value.at("height").get<double>(),
        textJsonUnsigned(value.at("color")),value.at("opacity").get<double>(),value.at("fillViewport").get<bool>()};
    case ComponentType::Outline: {
        requireHoverJsonFields(value,{"enabled","explicitOptions","color","width","widthUnit"});
        if (value.value("widthUnit",std::string("percent"))!="percent") throw E_INVALIDARG;
        OutlineComponent outline;outline.enabled=value.at("enabled").get<bool>();
        outline.options.explicitOptions=value.at("explicitOptions").get<bool>();
        outline.options.value={textJsonUnsigned(value.at("color")),value.at("width").get<double>()};
        outline.resolved=outline.options.value;return outline;
    }
    case ComponentType::ClickAction: {
        LaunchAction action;action.path=wide(value.at("path").get<std::string>());
        action.type=static_cast<LaunchType>(textJsonUnsigned(value.at("type")));
        action.confirmBeforeRun=value.at("confirmBeforeRun").get<bool>();
        if (value.contains("shellId")) action.shellId=value.at("shellId").get<std::vector<unsigned char>>();
        if (!validClickAction(action)) throw E_INVALIDARG;return action;
    }
    case ComponentType::ChildSize:return ChildSizeComponent{stateUnsigned(value.at("childId")),
        value.at("widthEnabled").get<bool>(),value.at("heightEnabled").get<bool>(),
        value.at("widthOffset").get<double>(),value.at("heightOffset").get<double>()};
    case ComponentType::EditExposure:return readEditExposureJson(value);
    case ComponentType::HoverSend: {
        HoverSendComponent sender;
        for (const auto& id:value.at("targetIds")) sender.targetIds.push_back(stateUnsigned(id));
        return sender;
    }
    case ComponentType::HoverReceive: {
        const auto& kind=value.at("kind");
        const auto& mode=value.at("mode");
        const auto kindValue=kind.is_string()
            ? (kind.get<std::string>()=="receive-only"?0u:kind.get<std::string>()=="hover-display"?1u:
                kind.get<std::string>()=="slot-item-text"?2u:3u)
            : textJsonUnsigned(kind);
        const auto modeValue=mode.is_string()
            ? (mode.get<std::string>()=="follow-hovered"?0u:mode.get<std::string>()=="fixed"?1u:
                mode.get<std::string>()=="follow-hovered-x"?2u:3u)
            : textJsonUnsigned(mode);
        if (kindValue>static_cast<unsigned>(HoverReceiveKind::SlotItemTextDisplay) ||
            modeValue>static_cast<unsigned>(HoverDisplayMode::FollowHoveredX)) throw E_INVALIDARG;
        return HoverReceiveComponent{static_cast<HoverReceiveKind>(kindValue),static_cast<HoverDisplayMode>(modeValue)};
    }
    case ComponentType::Animation: {
        const auto profile=[](const json& field) {
            TransitionProfile result;
            result.ease=static_cast<Ease>(textJsonUnsigned(field.at("ease")));
            result.delayMs=field.at("delayMs").get<double>();
            result.durationMs=field.at("durationMs").get<double>();
            if (!result.valid()) throw E_INVALIDARG;
            return result;
        };
        AnimationComponent animation;
        if (value.contains("show")) animation.show=profile(value.at("show"));
        if (value.contains("value")) animation.value=profile(value.at("value"));
        if (value.contains("release")) animation.release=profile(value.at("release"));
        if (value.contains("emphasis")) throw E_INVALIDARG; // Retired input is accepted only by package/scene readers.
        if (value.contains("showStartScale")) {
            if (!value.at("showStartScale").is_number()) throw E_INVALIDARG;
            animation.showStartScale=value.at("showStartScale").get<double>();
        }
        if (value.contains("releaseEndScale")) {
            if (!value.at("releaseEndScale").is_number()) throw E_INVALIDARG;
            animation.releaseEndScale=value.at("releaseEndScale").get<double>();
        }
        if (value.contains("clips")) animation.clips=jsonAnimationClips(value.at("clips"));
        if (!animation.valid()) throw E_INVALIDARG;
        return animation;
    }
    case ComponentType::InputGroup:if (value!=true) throw E_INVALIDARG;return InputGroupComponent{};
    case ComponentType::HoverFeedback:return readHoverFeedbackJson(value,HoverFeedbackComponent{});
    case ComponentType::Slot: {
        if (value.contains("skinAssigned") && value.at("skinAssigned")!=true) throw E_INVALIDARG;
        SlotComponent slot;
        if (!value.at("cell").is_null()) slot.cell=SlotGridCell{textJsonUnsigned(value.at("cell").at("x")),textJsonUnsigned(value.at("cell").at("y"))};
        return slot;
    }
    case ComponentType::Item: {
        requireHoverJsonFields(value,{"name","tooltip"});
        ItemComponent item;
        item.name=wide(value.value("name",std::string{}));
        if (value.contains("tooltip")) item.tooltip=readItemTooltipJson(value.at("tooltip"),stateUnsigned);
        if (!item.valid()) throw E_INVALIDARG;
        return item;
    }
    case ComponentType::ObjectGroup: {
        ObjectGroupComponent group;group.countX=textJsonUnsigned(value.at("countX"));group.countY=textJsonUnsigned(value.at("countY"));
        group.spaceX=value.at("spaceX").get<double>();group.spaceY=value.at("spaceY").get<double>();
        group.templateId=stateUnsigned(value.at("templateId"));group.cellWidth=value.at("cellWidth").get<double>();
        group.cellHeight=value.at("cellHeight").get<double>();
        if (value.contains("legacySlots") && value.at("legacySlots")!=false) throw E_INVALIDARG;
        if (value.contains("emphasis")) throw E_INVALIDARG;
        if (value.contains("hoverLayout")) {
            const auto& layout=value.at("hoverLayout");
            if (!layout.is_object() || layout.size()!=2 || !layout.contains("radius") ||
                !layout.contains("extraSpacing") || !layout.at("extraSpacing").is_number()) throw E_INVALIDARG;
            SlotHoverLayoutSettings settings{textJsonUnsigned(layout.at("radius")),layout.at("extraSpacing").get<double>()};
            if (!settings.valid()) throw E_INVALIDARG;
            group.hoverLayout=settings;
        }
        if (value.contains("linkedHotbarGroupId") || value.contains("hotbarLinked") ||
            value.contains("linkedHotbarItemVisualScale"))
            throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        for (const auto& cell:value.at("cells"))
            if (!group.cells.emplace(SlotGridCell{textJsonUnsigned(cell.at("x")),textJsonUnsigned(cell.at("y"))},
                stateUnsigned(cell.at("objectId"))).second) throw E_INVALIDARG;
        return group;
    }
    case ComponentType::SlotPresentation: {
        SlotPresentationComponent rule;
        if (value.contains("sourceGroupId") && !value.at("sourceGroupId").is_null())
            rule.sourceGroupId=stateUnsigned(value.at("sourceGroupId"));
        rule.sourceEnabled=value.value("sourceEnabled",false);
        rule.itemScale=value.value("itemScale",1.0);
        if (!std::isfinite(rule.itemScale) || rule.itemScale<0.1 || rule.itemScale>10.0) throw E_INVALIDARG;
        return rule;
    }
    case ComponentType::IndicatorBar: {
        IndicatorBarComponent bar;bar.kind=static_cast<IndicatorBarKind>(textJsonUnsigned(value.at("kind")));
        bar.emptyImagePath=wide(value.at("emptyImagePath").get<std::string>());
        bar.source=static_cast<IndicatorBarSource>(textJsonUnsigned(value.at("source")));
        bar.valueMode=static_cast<IndicatorBarValueMode>(textJsonUnsigned(value.at("valueMode")));
        bar.direction=static_cast<IndicatorBarDirection>(textJsonUnsigned(value.at("direction")));
        bar.drive=wide(value.at("drive").get<std::string>());
        bar.manualPercent=value.at("manualPercent").get<double>();
        for (const auto& cell:value.at("cells")) bar.cells.push_back({stateUnsigned(cell.at("cellId")),
            stateUnsigned(cell.at("emptyImageId")),stateUnsigned(cell.at("filledImageId"))});
        return bar;
    }
    case ComponentType::Clock:
        if (value!=true && value!=json::object()) throw E_INVALIDARG;
        return ClockComponent{};
    case ComponentType::ClockText:
        return ClockTextComponent{value.at("use24Hour").get<bool>(),value.at("showAmPm").get<bool>()};
    }
    throw E_INVALIDARG;
}
