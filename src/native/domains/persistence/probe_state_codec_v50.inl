// Included by probe_state.cpp after Writer and Reader, inside hud's private namespace.
enum class ComponentRecord : std::uint16_t {
    Image=1, Text=2, Rectangle=3, Outline=4, ClickAction=5, ChildSize=6,
    HoverSend=8, HoverReceive=9, Animation=10, AudioPlayback=12, ParticlePlayback=13, HoverFeedback=14, InputGroup=15,
    EditExposure=16,
    Slot=101, Item=102, ObjectGroup=103, SlotPresentation=104, IndicatorBar=105, Clock=106, ClockText=107,
    DisabledComponents=200, InputPolicy=201
};

#include "native/asset_particle_state_codec.inl"
#include "native/audio_playlist_state_codec.inl"

bool readFlag(Reader& reader) {
    const auto value=reader.pod<std::uint32_t>();
    if (value>1) throw E_INVALIDARG;
    return value!=0;
}
void writeFlag(Writer& writer,bool value) { writer.pod<std::uint32_t>(value?1:0); }

LaunchAction readAction(Reader& reader) {
    LaunchAction action; action.path=reader.string();
    const auto type=reader.pod<std::uint32_t>(),confirm=reader.pod<std::uint32_t>(),bytes=reader.pod<std::uint32_t>();
    if (type>static_cast<unsigned>(LaunchType::DetailScene)||confirm>1||bytes>stateLimits::pidlBytes||bytes>reader.data.size()-reader.at) throw E_INVALIDARG;
    action.type=static_cast<LaunchType>(type); action.confirmBeforeRun=confirm!=0;
    action.shellId.assign(reader.data.begin()+reader.at,reader.data.begin()+reader.at+bytes); reader.at+=bytes;
    if (!validClickAction(action)) throw E_INVALIDARG;
    return action;
}
void writeAction(Writer& writer,const LaunchAction& action) {
    writer.string(action.path); writer.pod(static_cast<std::uint32_t>(action.type));
    writeFlag(writer,action.confirmBeforeRun);
    if (action.shellId.size()>stateLimits::pidlBytes) throw E_INVALIDARG;
    writer.pod(static_cast<std::uint32_t>(action.shellId.size()));
    writer.data.insert(writer.data.end(),action.shellId.begin(),action.shellId.end());
}

void validate(const ProbeState& state) {
    if (!state.audio.valid(stateLimits::objects) ||
        !validAssetParticleState(state.particleDefinitions,state.eventBindings,stateLimits::objects) ||
        state.imageVisuals.size()>stateLimits::objects ||
        state.objects.size()>stateLimits::objects || state.links.size()>stateLimits::links ||
        !PlaybackSettings::valid(state.framesPerSecond) || state.settingsTab>4 ||
        (state.responsiveLayout && !state.responsiveLayout->valid())) throw E_INVALIDARG;
    for (const auto& [key,visual]:state.imageVisuals)
        if (key.empty() || key.size()>stateLimits::stringUnits || !visual.valid() || visual.isDefault()) throw E_INVALIDARG;
    ObjectGraph graph;
    for (const auto& object:state.objects) {
        const auto& t=object.transform;
        if (object.id>=UINT64_MAX-1 || !graph.add(object.id) || !validTransform(t) ||
            !validDisabledComponents(object) ||
            !validUpdateMsCombination(object) ||
            t.monitorId.size()>stateLimits::stringUnits || t.monitorId.find(L'\0')!=std::wstring::npos) throw E_INVALIDARG;
        if (object.basic.outline && !object.basic.outline->options.value.valid()) throw E_INVALIDARG;
        if (object.basic.clickAction && !validClickAction(*object.basic.clickAction)) throw E_INVALIDARG;
        if (object.basic.image) {
            const auto& image=*object.basic.image;
            if (!std::isfinite(image.width) || !std::isfinite(image.height) || image.width<0 || image.height<0 ||
                !validImageCrop(image.cropTop,image.cropBottom,image.cropLeft,image.cropRight) || !image.shadow.valid() ||
                !validImageFilterMode(image.filterMode) || !validImageNineSliceDensity(image.nineSlice) || !image.colorFill.valid() ||
                (image.nineSlice.enabled && image.pixelGrid!=0) ||
                (image.animationSpeed && !Playback::validSpeed(*image.animationSpeed)) ||
                (image.pixelGrid!=0 && image.pixelGrid!=16 && image.pixelGrid!=64)) throw E_INVALIDARG;
        }
        if (object.basic.rectangle && !object.basic.rectangle->valid()) throw E_INVALIDARG;
        if (object.basic.audioPlayback && !object.basic.audioPlayback->valid()) throw E_INVALIDARG;
        if (object.basic.particlePlayback && !object.basic.particlePlayback->valid()) throw E_INVALIDARG;
        if (object.basic.animation && (!object.basic.animation->valid() ||
            (object.custom.indicatorBar && object.custom.indicatorBar->kind==IndicatorBarKind::Air &&
             object.basic.animation->value.animated()))) throw E_INVALIDARG;
        if (object.basic.hoverFeedback && !object.basic.hoverFeedback->valid()) throw E_INVALIDARG;
        if (object.basic.text && !object.basic.text->valid()) throw E_INVALIDARG;
        if (object.basic.childSize && (!object.basic.childSize->valid() ||
            (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic))) throw E_INVALIDARG;
        if (object.custom.item && !object.custom.item->valid()) throw E_INVALIDARG;
        if (object.custom.objectGroup && (!object.custom.objectGroup->valid() ||
            std::uint64_t(object.custom.objectGroup->countX)*object.custom.objectGroup->countY>=stateLimits::objects)) throw E_INVALIDARG;
        if (object.custom.slotPresentation && (!object.custom.slotPresentation->valid() || !object.custom.objectGroup)) throw E_INVALIDARG;
        if (object.custom.indicatorBar && !object.custom.indicatorBar->valid()) throw E_INVALIDARG;
        if (object.basic.hoverSend && object.basic.hoverSend->targetIds.size()>stateLimits::objects) throw E_INVALIDARG;
        if (object.basic.hoverReceive && (object.basic.hoverReceive->kind>HoverReceiveKind::SlotItemTextDisplay ||
            object.basic.hoverReceive->mode>HoverDisplayMode::FollowHoveredX)) throw E_INVALIDARG;
    }
    if (!graph.assignLinks(state.links)) throw E_INVALIDARG;
    TransformMap transforms; for (const auto& object:state.objects)
        transforms.emplace(object.id,object.transform);
    if (!resolveTransforms(graph,transforms)) throw E_INVALIDARG;
}

void writeImage(Writer& writer,const SavedImage& image) {
    writer.string(image.path);writer.pod(image.width);writer.pod(image.height);
    writeFlag(writer,image.animationSpeed.has_value());if (image.animationSpeed) writer.pod(*image.animationSpeed);
    writer.pod(image.cropTop);writer.pod(image.cropBottom);writer.pod(image.cropLeft);writer.pod(image.cropRight);
    writer.pod<std::uint32_t>(image.pixelGrid);
    writeFlag(writer,image.shadow.enabled);writer.pod(image.shadow.color);writer.pod(image.shadow.opacity);
    writer.pod(image.shadow.blur);writer.pod(image.shadow.angle);writer.pod(image.shadow.distance);writer.pod(image.shadow.spread);
    writer.pod(static_cast<std::uint32_t>(image.filterMode));
    writeFlag(writer,image.nineSlice.enabled);writer.pod(image.nineSlice.left);writer.pod(image.nineSlice.top);
    writer.pod(image.nineSlice.right);writer.pod(image.nineSlice.bottom);writer.pod(image.nineSlice.borderDensity);
    const bool floorOptions=image.shadow.floor!=ImageFloorShadowOptions{};
    if (image.shadow.type!=ImageShadowType::Original || floorOptions) writer.pod(static_cast<std::uint32_t>(image.shadow.type));
    if (floorOptions) {
        writer.pod(image.shadow.floor.contactFraction);writer.pod(image.shadow.floor.thicknessDip);
        writer.pod(image.shadow.floor.alphaThreshold);writeFlag(writer,image.shadow.floor.fill);
    }
    if (image.flipX || image.flipY) {
        writer.pod<std::uint32_t>(0x50494c46); // FLIP optional image-record suffix.
        writer.pod<std::uint32_t>((image.flipX?1u:0u)|(image.flipY?2u:0u));
    }
    if (image.nineSlice.borderMode!=ImageNineSliceBorderMode::Fixed)
        writer.pod(static_cast<std::uint8_t>(image.nineSlice.borderMode));
    if (image.colorFill!=ImageColorFill{}) {
        writer.pod(static_cast<std::uint8_t>(image.colorFill.enabled));
        writer.pod(image.colorFill.color);
        writer.pod(static_cast<std::uint8_t>(image.colorFill.strength));
    }
}
SavedImage readImage(Reader& reader) {
    SavedImage image;image.path=reader.string();image.width=reader.pod<double>();image.height=reader.pod<double>();
    if (readFlag(reader)) image.animationSpeed=reader.pod<double>();
    image.cropTop=reader.pod<double>();image.cropBottom=reader.pod<double>();image.cropLeft=reader.pod<double>();image.cropRight=reader.pod<double>();
    image.pixelGrid=reader.pod<std::uint32_t>();
    image.shadow.enabled=readFlag(reader);image.shadow.color=reader.pod<std::uint32_t>();image.shadow.opacity=reader.pod<double>();
    image.shadow.blur=reader.pod<double>();image.shadow.angle=reader.pod<double>();image.shadow.distance=reader.pod<double>();image.shadow.spread=reader.pod<double>();
    image.filterMode=static_cast<ImageFilterMode>(reader.pod<std::uint32_t>());
    image.nineSlice.enabled=readFlag(reader);image.nineSlice.left=reader.pod<std::uint32_t>();image.nineSlice.top=reader.pod<std::uint32_t>();
    image.nineSlice.right=reader.pod<std::uint32_t>();image.nineSlice.bottom=reader.pod<std::uint32_t>();image.nineSlice.borderDensity=reader.pod<double>();
    if (reader.at<reader.data.size()) {
        auto remaining=reader.data.size()-reader.at;
        constexpr auto typeBytes=sizeof(std::uint32_t),floorBytes=2*sizeof(std::uint32_t)+3*sizeof(double);
        constexpr auto flipBytes=2*sizeof(std::uint32_t);
        // Shadow/flip are word-sized with at most one border-mode byte.
        // The six-byte fill suffix leaves a distinct remainder (two or three).
        constexpr auto fillBytes=sizeof(std::uint32_t)+2*sizeof(std::uint8_t);
        const bool hasColorFill=remaining%typeBytes>=2;
        if (hasColorFill) {
            if (remaining<fillBytes) throw E_INVALIDARG;
            remaining-=fillBytes;
        }
        const bool hasBorderMode=remaining%typeBytes==1;
        remaining-=unsigned(hasBorderMode);
        const bool hasFlip=remaining==flipBytes || remaining==typeBytes+flipBytes || remaining==floorBytes+flipBytes;
        const auto shadowBytes=remaining-(hasFlip?flipBytes:0);
        if (shadowBytes!=0 && shadowBytes!=typeBytes && shadowBytes!=floorBytes) throw E_INVALIDARG;
        if (shadowBytes) image.shadow.type=static_cast<ImageShadowType>(reader.pod<std::uint32_t>());
        if (shadowBytes==floorBytes) {
            image.shadow.floor.contactFraction=reader.pod<double>();image.shadow.floor.thicknessDip=reader.pod<double>();
            image.shadow.floor.alphaThreshold=reader.pod<double>();image.shadow.floor.fill=readFlag(reader);
        }
        if (hasFlip) {
            if (reader.pod<std::uint32_t>()!=0x50494c46) throw E_INVALIDARG;
            const auto flags=reader.pod<std::uint32_t>();if (flags&~3u) throw E_INVALIDARG;
            image.flipX=(flags&1u)!=0;image.flipY=(flags&2u)!=0;
        }
        if (hasBorderMode) {
            image.nineSlice.borderMode=static_cast<ImageNineSliceBorderMode>(reader.pod<std::uint8_t>());
            if (!validImageNineSliceBorderMode(image.nineSlice.borderMode)) throw E_INVALIDARG;
        }
        if (hasColorFill) {
            const auto enabled=reader.pod<std::uint8_t>();
            image.colorFill={enabled!=0,reader.pod<std::uint32_t>(),reader.pod<std::uint8_t>()};
            if (enabled>1 || !image.colorFill.valid()) throw E_INVALIDARG;
        }
        if (!image.shadow.valid()) throw E_INVALIDARG;
    }
    return image;
}
void writeRectangle(Writer& writer,const RectangleComponent& value) {
    writer.pod(value.width);writer.pod(value.height);writer.pod(value.color);writer.pod(value.opacity);writeFlag(writer,value.fillViewport);
}
RectangleComponent readRectangle(Reader& reader) {
    RectangleComponent value;value.width=reader.pod<double>();value.height=reader.pod<double>();
    value.color=reader.pod<std::uint32_t>();value.opacity=reader.pod<double>();value.fillViewport=readFlag(reader);return value;
}
void writeOutline(Writer& writer,const OutlineComponent& value) {
    writeFlag(writer,value.enabled);writeFlag(writer,value.options.explicitOptions);
    writer.pod(value.options.value.color);writer.pod(value.options.value.width);
    writer.pod<std::uint32_t>(0x5443504f); // OPCT: outline width is a short-side percentage.
}
OutlineComponent readOutline(Reader& reader) {
    OutlineComponent value;value.enabled=readFlag(reader);value.options.explicitOptions=readFlag(reader);
    value.options.value={reader.pod<std::uint32_t>(),reader.pod<double>()};
    if (reader.pod<std::uint32_t>()!=0x5443504f) throw E_INVALIDARG;
    value.resolved=value.options.value;return value;
}
void writeChildSize(Writer& writer,const ChildSizeComponent& value) {
    writer.pod(value.childId);writeFlag(writer,value.widthEnabled);writeFlag(writer,value.heightEnabled);
    writer.pod(value.widthOffset);writer.pod(value.heightOffset);
}
ChildSizeComponent readChildSize(Reader& reader) {
    ChildSizeComponent value;value.childId=reader.pod<ObjectId>();value.widthEnabled=readFlag(reader);value.heightEnabled=readFlag(reader);
    value.widthOffset=reader.pod<double>();value.heightOffset=reader.pod<double>();return value;
}
void writeSlot(Writer& writer,const SlotComponent& value) {
    const auto& link=value.itemSizeLink;
    writer.pod(std::uint32_t{!link?1u:!link->sizeEnabled?4u:link->positionRatios?3u:2u});
    writeFlag(writer,value.cell.has_value());
    if (value.cell) {writer.pod(value.cell->x);writer.pod(value.cell->y);}
    if (link) {
        if (!link->valid()) throw E_INVALIDARG;
        writer.pod(link->itemId);writer.pod(link->widthRatio);writer.pod(link->heightRatio);
        if (link->positionRatios) {
            writer.pod(link->positionRatios->x);writer.pod(link->positionRatios->y);
        }
    }
}
SlotComponent readSlot(Reader& reader) {
    const auto version=reader.pod<std::uint32_t>();
    if (version<1 || version>4) throw E_INVALIDARG;
    SlotComponent value;
    if (readFlag(reader)) value.cell=SlotGridCell{reader.pod<unsigned>(),reader.pod<unsigned>()};
    if (version>=2) {
        auto& link=value.itemSizeLink.emplace(
            SlotItemSizeLink{reader.pod<ObjectId>(),reader.pod<double>(),reader.pod<double>()});
        if (version>=3) link.positionRatios=SlotItemPositionRatios{reader.pod<double>(),reader.pod<double>()};
        link.sizeEnabled=version!=4;
        if (!link.valid()) throw E_INVALIDARG;
    }
    return value;
}
void writeHoverSend(Writer& writer,const HoverSendComponent& value) {
    if (value.targetIds.size()>stateLimits::objects) throw E_INVALIDARG;
    writer.pod(static_cast<std::uint32_t>(value.targetIds.size()));
    for (const auto id:value.targetIds) writer.pod(id);
}
HoverSendComponent readHoverSend(Reader& reader) {
    HoverSendComponent value;
    const auto count=reader.pod<std::uint32_t>();if (count>stateLimits::objects) throw E_INVALIDARG;
    for (std::uint32_t i=0;i<count;++i) value.targetIds.push_back(reader.pod<ObjectId>());
    return value;
}
constexpr std::uint32_t slotHoverLayoutMagic=0x54594c48; // HLYT
constexpr std::uint32_t slotHoverLayoutVersion=1;
constexpr std::uint32_t slotGridHoverLayoutVersion=2;
constexpr std::uint32_t publicGroupMagic=0x52504750; // PGPR
constexpr std::uint32_t publicGroupVersion=1;
void writePublicGroupText(Writer& writer,std::string_view value) {
    if (value.size()>maxPublicGroupDefaultsBytes) throw E_INVALIDARG;
    writer.pod(static_cast<std::uint32_t>(value.size()));
    writer.data.insert(writer.data.end(),value.begin(),value.end());
}
std::string readPublicGroupText(Reader& reader,std::size_t maximum=maxPublicGroupDefaultsBytes) {
    const auto size=reader.pod<std::uint32_t>();
    if (size>maximum || size>reader.data.size()-reader.at) throw E_INVALIDARG;
    std::string value(reader.data.begin()+reader.at,reader.data.begin()+reader.at+size);
    reader.at+=size;
    return value;
}
void writeGroup(Writer& writer,const ObjectGroupComponent& value) {
    writer.pod(value.countX);writer.pod(value.countY);writer.pod(value.spaceX);writer.pod(value.spaceY);
    writer.pod(value.templateId);writer.pod(value.cellWidth);writer.pod(value.cellHeight);
    writeFlag(writer,false); // Explicit cells define the current ObjectGroup record.
    if (value.cells.size()>stateLimits::objects) throw E_INVALIDARG;
    writer.pod(static_cast<std::uint32_t>(value.cells.size()));
    for (const auto& [cell,id]:value.cells) {writer.pod(cell.x);writer.pod(cell.y);writer.pod(id);}
    // The remaining legacy ObjectGroup fields stay reserved.
    writeFlag(writer,value.fixedCells);writeFlag(writer,false);writer.pod(1.3);
    if (value.hoverLayout) {
        if (!value.hoverLayout->valid()) throw E_INVALIDARG;
        writer.pod(slotHoverLayoutMagic);
        writer.pod(value.hoverLayout->grid?slotGridHoverLayoutVersion:slotHoverLayoutVersion);
        writer.pod(value.hoverLayout->radius);writer.pod(value.hoverLayout->extraSpacing);
    }
    if (const auto& group=value.publicPrefab) {
        writer.pod(publicGroupMagic);writer.pod(publicGroupVersion);
        writePublicGroupText(writer,group->prefabId);
        writeFlag(writer,group->hoverEnabled);
        if (group->appliedDefaults.size()>stateLimits::objects) throw E_INVALIDARG;
        writer.pod(static_cast<std::uint32_t>(group->appliedDefaults.size()));
        for (const auto& [cell,baseline]:group->appliedDefaults) {
            writer.pod(cell.x);writer.pod(cell.y);writer.pod(baseline.itemId);
            writePublicGroupText(writer,baseline.member);
            writePublicGroupText(writer,baseline.item);
        }
    }
}
ObjectGroupComponent readGroup(Reader& reader) {
    ObjectGroupComponent value;value.countX=reader.pod<unsigned>();value.countY=reader.pod<unsigned>();
    value.spaceX=reader.pod<double>();value.spaceY=reader.pod<double>();value.templateId=reader.pod<ObjectId>();
    value.cellWidth=reader.pod<double>();value.cellHeight=reader.pod<double>();
    if (readFlag(reader)) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto count=reader.pod<std::uint32_t>();if (count>stateLimits::objects) throw E_INVALIDARG;
    for (std::uint32_t i=0;i<count;++i) {
        const SlotGridCell cell{reader.pod<unsigned>(),reader.pod<unsigned>()};const auto id=reader.pod<ObjectId>();
        if (!value.cells.emplace(cell,id).second) throw E_INVALIDARG;
    }
    value.fixedCells=readFlag(reader);
    if (readFlag(reader) || reader.pod<double>()!=1.3)
        throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (reader.at<reader.data.size()) {
        if (reader.pod<std::uint32_t>()!=slotHoverLayoutMagic) throw E_INVALIDARG;
        const auto version=reader.pod<std::uint32_t>();
        if (version!=slotHoverLayoutVersion && version!=slotGridHoverLayoutVersion)
            throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        SlotHoverLayoutSettings settings{reader.pod<unsigned>(),reader.pod<double>(),version==slotGridHoverLayoutVersion};
        if (!settings.valid()) throw E_INVALIDARG;
        value.hoverLayout=settings;
    }
    if (reader.at<reader.data.size()) {
        if (reader.pod<std::uint32_t>()!=publicGroupMagic) throw E_INVALIDARG;
        if (reader.pod<std::uint32_t>()!=publicGroupVersion) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        PublicObjectGroupSettings group;
        group.prefabId=readPublicGroupText(reader,128);
        group.hoverEnabled=readFlag(reader);
        const auto defaults=reader.pod<std::uint32_t>();
        if (defaults>stateLimits::objects) throw E_INVALIDARG;
        for (std::uint32_t i=0;i<defaults;++i) {
            const SlotGridCell cell{reader.pod<unsigned>(),reader.pod<unsigned>()};
            const auto item=reader.pod<ObjectId>();
            PublicObjectGroupBaseline baseline{readPublicGroupText(reader),readPublicGroupText(reader),item};
            baseline=jsonPublicObjectGroupBaseline(publicObjectGroupBaselineJson(baseline),item);
            if (!group.appliedDefaults.emplace(cell,std::move(baseline)).second) throw E_INVALIDARG;
        }
        value.publicPrefab=std::move(group);
    }
    if (!value.valid()) throw E_INVALIDARG;
    return value;
}

void writeSlotPresentation(Writer& writer,const SlotPresentationComponent& value) {
    writeFlag(writer,value.sourceGroupId.has_value());
    if (value.sourceGroupId) writer.pod(*value.sourceGroupId);
    writeFlag(writer,value.sourceEnabled);writer.pod(value.itemScale);
}
SlotPresentationComponent readSlotPresentation(Reader& reader) {
    SlotPresentationComponent value;
    if (readFlag(reader)) value.sourceGroupId=reader.pod<ObjectId>();
    value.sourceEnabled=readFlag(reader);value.itemScale=reader.pod<double>();
    if (!value.valid()) throw E_INVALIDARG;
    return value;
}
void writeBar(Writer& writer,const IndicatorBarComponent& value) {
    writer.pod(static_cast<std::uint32_t>(value.kind));writer.string(value.emptyImagePath);
    writer.pod(static_cast<std::uint32_t>(value.source));writer.pod(static_cast<std::uint32_t>(value.valueMode));
    writer.pod(static_cast<std::uint32_t>(value.direction));writer.string(value.drive);writer.pod(value.manualPercent);
    if (value.cells.size()>stateLimits::objects) throw E_INVALIDARG;
    writer.pod(static_cast<std::uint32_t>(value.cells.size()));
    for (const auto& cell:value.cells) {writer.pod(cell.cellId);writer.pod(cell.emptyImageId);writer.pod(cell.filledImageId);}
}
IndicatorBarComponent readBar(Reader& reader) {
    IndicatorBarComponent value;value.kind=static_cast<IndicatorBarKind>(reader.pod<std::uint32_t>());value.emptyImagePath=reader.string();
    value.source=static_cast<IndicatorBarSource>(reader.pod<std::uint32_t>());
    value.valueMode=static_cast<IndicatorBarValueMode>(reader.pod<std::uint32_t>());
    value.direction=static_cast<IndicatorBarDirection>(reader.pod<std::uint32_t>());
    value.drive=reader.string();value.manualPercent=reader.pod<double>();
    const auto count=reader.pod<std::uint32_t>();if (count>stateLimits::objects) throw E_INVALIDARG;
    for (std::uint32_t i=0;i<count;++i) value.cells.push_back({reader.pod<ObjectId>(),reader.pod<ObjectId>(),reader.pod<ObjectId>()});
    return value;
}

void writeTransitionProfile(Writer& writer,const TransitionProfile& profile) {
    writer.pod(static_cast<std::uint32_t>(profile.ease));writer.pod(profile.delayMs);writer.pod(profile.durationMs);
}
TransitionProfile readTransitionProfile(Reader& reader) {
    TransitionProfile profile;
    profile.ease=static_cast<Ease>(reader.pod<std::uint32_t>());
    profile.delayMs=reader.pod<double>();profile.durationMs=reader.pod<double>();
    if (!profile.valid()) throw E_INVALIDARG;
    return profile;
}
void writeHoverFeedback(Writer& writer,const HoverFeedbackComponent& value) {
    if (!value.valid()) throw E_INVALIDARG;
    writeFlag(writer,value.scaleEnabled);writer.pod(value.scale);
    writeTransitionProfile(writer,value.enter);writeTransitionProfile(writer,value.exit);
    writer.pod(value.pivotX);writer.pod(value.pivotY);writeFlag(writer,value.outlineEnabled);
    writer.pod(std::uint32_t{2});writer.pod(value.outlineStyle.color);writer.pod(value.outlineStyle.width);
    writeFlag(writer,value.pressEnabled);writer.pod(value.pressScale);writeTransitionProfile(writer,value.press);
    writeFlag(writer,value.clickEnabled);writer.pod(value.clickScale);
    writeTransitionProfile(writer,value.clickExpand);writeTransitionProfile(writer,value.clickReturn);
}
HoverFeedbackComponent readHoverFeedback(Reader& reader) {
    HoverFeedbackComponent value;value.scaleEnabled=readFlag(reader);value.scale=reader.pod<double>();
    value.enter=readTransitionProfile(reader);value.exit=readTransitionProfile(reader);
    value.pivotX=reader.pod<unsigned>();value.pivotY=reader.pod<unsigned>();value.outlineEnabled=readFlag(reader);
    if (reader.pod<std::uint32_t>()!=2) throw E_INVALIDARG;
    value.outlineStyle.color=reader.pod<std::uint32_t>();value.outlineStyle.width=reader.pod<double>();
    value.pressEnabled=readFlag(reader);value.pressScale=reader.pod<double>();value.press=readTransitionProfile(reader);
    value.clickEnabled=readFlag(reader);value.clickScale=reader.pod<double>();
    value.clickExpand=readTransitionProfile(reader);value.clickReturn=readTransitionProfile(reader);
    if (!value.valid()) throw E_INVALIDARG;
    return value;
}
void writeBaseAnimation(Writer& writer,const AnimationComponent& animation) {
    if (!animation.valid()) throw E_INVALIDARG;
    writeTransitionProfile(writer,animation.show);
    writeTransitionProfile(writer,animation.value);
    writeTransitionProfile(writer,animation.release);
    // A release scale always follows the show scale.
    if (animation.showStartScale!=defaultShowStartScale || animation.releaseEndScale!=defaultReleaseEndScale)
        writer.pod(animation.showStartScale);
    if (animation.releaseEndScale!=defaultReleaseEndScale) writer.pod(animation.releaseEndScale);
}
AnimationComponent readBaseAnimation(Reader& reader) {
    AnimationComponent animation;
    animation.show=readTransitionProfile(reader);
    animation.value=readTransitionProfile(reader);
    animation.release=readTransitionProfile(reader);
    const auto bytes=reader.data.size()-reader.at;
    if (bytes!=0 && bytes!=sizeof(double) && bytes!=2*sizeof(double)) throw E_INVALIDARG;
    if (reader.at<reader.data.size()) animation.showStartScale=reader.pod<double>();
    if (reader.at<reader.data.size()) animation.releaseEndScale=reader.pod<double>();
    if (!animation.valid()) throw E_INVALIDARG;
    return animation;
}

// The composition marker is distinct from the leading ease of a base Animation.
constexpr std::uint32_t animationCompositionMagic=0x414e494d;
constexpr std::uint32_t animationCompositionVersion=1;
constexpr std::uint32_t animationCompositionMaxBytes=4096;
void writeAnimation(Writer& writer,const AnimationComponent& animation) {
    if (!animation.valid()) throw E_INVALIDARG;
    if (animation.clips.empty()) { writeBaseAnimation(writer,animation);return; }
    Writer base;writeBaseAnimation(base,animation);
    Writer payload;
    payload.pod(static_cast<std::uint32_t>(base.data.size()));
    payload.data.insert(payload.data.end(),base.data.begin(),base.data.end());
    payload.pod(static_cast<std::uint32_t>(animation.clips.size()));
    for (const auto& [trigger,clip]:animation.clips) {
        payload.pod(static_cast<std::uint32_t>(trigger));writeFlag(payload,clip.enabled);
        payload.pod(clip.pivotX);payload.pod(clip.pivotY);payload.pod(static_cast<std::uint32_t>(clip.repeat));
        payload.pod(static_cast<std::uint32_t>(clip.effects.size()));
        for (const auto& effect:clip.effects) {
            payload.pod(static_cast<std::uint32_t>(effect.kind));writeFlag(payload,effect.enabled);
            payload.pod(effect.from);payload.pod(effect.to);payload.pod(effect.fromY);payload.pod(effect.toY);
            writeTransitionProfile(payload,effect.transition);
        }
    }
    if (payload.data.size()>animationCompositionMaxBytes) throw E_INVALIDARG;
    writer.pod(animationCompositionMagic);writer.pod(animationCompositionVersion);
    writer.pod(static_cast<std::uint32_t>(payload.data.size()));
    writer.data.insert(writer.data.end(),payload.data.begin(),payload.data.end());
}
AnimationComponent readAnimation(Reader& reader) {
    const auto first=reader.pod<std::uint32_t>();reader.at-=sizeof(std::uint32_t);
    if (first!=animationCompositionMagic) return readBaseAnimation(reader);
    reader.pod<std::uint32_t>();
    if (reader.pod<std::uint32_t>()!=animationCompositionVersion) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto bytes=reader.pod<std::uint32_t>();
    if (bytes>animationCompositionMaxBytes || bytes!=reader.data.size()-reader.at) throw E_INVALIDARG;
    const auto baseBytes=reader.pod<std::uint32_t>();
    if (baseBytes>3*(sizeof(std::uint32_t)+2*sizeof(double))+2*sizeof(double) ||
        baseBytes>reader.data.size()-reader.at) throw E_INVALIDARG;
    const std::vector<unsigned char> base(reader.data.begin()+reader.at,reader.data.begin()+reader.at+baseBytes);
    reader.at+=baseBytes;
    Reader baseReader{base};auto animation=readBaseAnimation(baseReader);
    if (baseReader.at!=base.size()) throw E_INVALIDARG;
    const auto count=reader.pod<std::uint32_t>();
    if (!count || count>static_cast<unsigned>(AnimationTrigger::Count)) throw E_INVALIDARG;
    for (std::uint32_t i=0;i<count;++i) {
        const auto trigger=static_cast<AnimationTrigger>(reader.pod<std::uint32_t>());
        if (static_cast<unsigned>(trigger)>=static_cast<unsigned>(AnimationTrigger::Count)) throw E_INVALIDARG;
        AnimationClip clip;
        clip.enabled=readFlag(reader);clip.pivotX=reader.pod<unsigned>();clip.pivotY=reader.pod<unsigned>();
        clip.repeat=static_cast<AnimationRepeat>(reader.pod<std::uint32_t>());
        const auto effects=reader.pod<std::uint32_t>();if (effects>4) throw E_INVALIDARG;
        clip.effects.reserve(effects);
        for (std::uint32_t j=0;j<effects;++j) {
            AnimationEffect effect;
            effect.kind=static_cast<AnimationEffectKind>(reader.pod<std::uint32_t>());effect.enabled=readFlag(reader);
            effect.from=reader.pod<double>();effect.to=reader.pod<double>();
            effect.fromY=reader.pod<double>();effect.toY=reader.pod<double>();
            effect.transition=readTransitionProfile(reader);clip.effects.push_back(std::move(effect));
        }
        if (!clip.valid() || !animation.clips.emplace(trigger,std::move(clip)).second) throw E_INVALIDARG;
    }
    if (reader.at!=reader.data.size() || !animation.valid()) throw E_INVALIDARG;
    return animation;
}

void writeTransform(Writer& writer,const Object& t) {
    writer.pod(t.x);writer.pod(t.y);writer.pod(t.scale);writer.pod(t.rotation);
    writeFlag(writer,t.leftClickAllowed);writeFlag(writer,t.dragAllowed);writeFlag(writer,t.rightClickAllowed);
    writeFlag(writer,t.hoverEnabled);writeFlag(writer,t.active);
    writer.pod(static_cast<std::uint32_t>(t.position));writer.pod(t.loadOrder);writer.pod(static_cast<std::uint32_t>(t.sortingLayer));
    writeFlag(writer,t.dragEnabled);
    writeFlag(writer,t.dragSnapAlways);writeFlag(writer,t.behindDesktopIcons);writeFlag(writer,t.sizeExplicit);
    writer.pod(t.width);writer.pod(t.height);
    writeFlag(writer,false); // Reserved v62 position-policy flag.
    writer.string(t.monitorId);
    writer.pod(static_cast<std::uint32_t>(t.resizePivotX));writer.pod(static_cast<std::uint32_t>(t.resizePivotY));
    writer.pod(t.updateMs);
}
Object readTransform(Reader& reader) {
    Object t;t.x=reader.pod<double>();t.y=reader.pod<double>();t.scale=reader.pod<double>();t.rotation=reader.pod<double>();
    t.leftClickAllowed=readFlag(reader);t.dragAllowed=readFlag(reader);t.rightClickAllowed=readFlag(reader);
    t.hoverEnabled=readFlag(reader);t.active=readFlag(reader);
    t.position=static_cast<ObjectPosition>(reader.pod<std::uint32_t>());t.loadOrder=reader.pod<std::int64_t>();
    t.sortingLayer=static_cast<SortingLayer>(reader.pod<std::uint32_t>());t.dragEnabled=readFlag(reader);
    t.dragSnapAlways=readFlag(reader);t.behindDesktopIcons=readFlag(reader);t.sizeExplicit=readFlag(reader);
    t.width=reader.pod<double>();t.height=reader.pod<double>();
    (void)readFlag(reader);
    t.monitorId=reader.string();
    t.resizePivotX=static_cast<ResizePivotX>(reader.pod<std::uint32_t>());
    t.resizePivotY=static_cast<ResizePivotY>(reader.pod<std::uint32_t>());
    t.updateMs=reader.pod<std::int32_t>();
    return t;
}
template<class F> void writeRecord(Writer& writer,ComponentRecord type,F&& fill) {
    Writer payload;fill(payload);
    if (payload.data.size()>maxBytes) throw E_INVALIDARG;
    writer.pod(static_cast<std::uint16_t>(type));writer.pod(static_cast<std::uint32_t>(payload.data.size()));
    writer.data.insert(writer.data.end(),payload.data.begin(),payload.data.end());
}
void writeObject(Writer& writer,const SavedObject& object) {
    writer.pod(object.id);writer.string(object.name);writeTransform(writer,object.transform);
    const auto& b=object.basic;const auto& c=object.custom;
    const std::uint32_t count=unsigned(b.image.has_value())+unsigned(b.text.has_value())+unsigned(b.rectangle.has_value())+
        unsigned(b.outline.has_value())+unsigned(b.clickAction.has_value())+unsigned(b.childSize.has_value())+
        unsigned(b.editExposure.has_value())+unsigned(b.hoverSend.has_value())+unsigned(b.hoverReceive.has_value())+
        unsigned(b.animation.has_value())+unsigned(b.hoverFeedback.has_value())+unsigned(b.inputGroup.has_value())+1+unsigned(b.audioPlayback.has_value())+unsigned(b.particlePlayback.has_value())+
        unsigned(c.slot.has_value())+unsigned(c.item.has_value())+unsigned(c.objectGroup.has_value())+
        unsigned(c.slotPresentation.has_value())+unsigned(c.indicatorBar.has_value())+
        unsigned(c.clock.has_value())+unsigned(c.clockText.has_value())+
        unsigned(!object.disabledComponents.empty());
    writer.pod(count);
    if (b.image) writeRecord(writer,ComponentRecord::Image,[&](Writer& w){writeImage(w,*b.image);});
    if (b.text) writeRecord(writer,ComponentRecord::Text,[&](Writer& w){writeText(w,*b.text);});
    if (b.rectangle) writeRecord(writer,ComponentRecord::Rectangle,[&](Writer& w){writeRectangle(w,*b.rectangle);});
    if (b.outline) writeRecord(writer,ComponentRecord::Outline,[&](Writer& w){writeOutline(w,*b.outline);});
    if (b.clickAction) writeRecord(writer,ComponentRecord::ClickAction,[&](Writer& w){writeAction(w,*b.clickAction);});
    if (b.childSize) writeRecord(writer,ComponentRecord::ChildSize,[&](Writer& w){writeChildSize(w,*b.childSize);});
    if (b.editExposure) writeRecord(writer,ComponentRecord::EditExposure,[&](Writer& w){
        w.pod(std::uint32_t{b.editExposure->selectInSlot});
    });
    if (b.hoverSend) writeRecord(writer,ComponentRecord::HoverSend,[&](Writer& w){writeHoverSend(w,*b.hoverSend);});
    if (b.hoverReceive) writeRecord(writer,ComponentRecord::HoverReceive,[&](Writer& w){
        w.pod(static_cast<std::uint32_t>(b.hoverReceive->kind));w.pod(static_cast<std::uint32_t>(b.hoverReceive->mode));});
    if (b.animation) writeRecord(writer,ComponentRecord::Animation,[&](Writer& w){writeAnimation(w,*b.animation);});
    if (b.inputGroup) writeRecord(writer,ComponentRecord::InputGroup,[](Writer&){});
    if (object.inputPolicyVersion!=1) throw E_INVALIDARG;
    writeRecord(writer,ComponentRecord::InputPolicy,[&](Writer& w){
        w.pod(object.inputPolicyVersion);
        if (!object.transform.transparentClickThrough || object.transform.blockEditInput)
            writeFlag(w,object.transform.transparentClickThrough);
        if (object.transform.blockEditInput) writeFlag(w,true);
    });
    if (b.hoverFeedback) writeRecord(writer,ComponentRecord::HoverFeedback,[&](Writer& w){writeHoverFeedback(w,*b.hoverFeedback);});
    if (b.audioPlayback) writeRecord(writer,ComponentRecord::AudioPlayback,[&](Writer& w){
        w.string(b.audioPlayback->path);
        if (!b.audioPlayback->playlistId.empty()) w.string(particleWideId(b.audioPlayback->playlistId));
    });
    if (b.particlePlayback) writeRecord(writer,ComponentRecord::ParticlePlayback,[&](Writer& w){w.string(particleWideId(b.particlePlayback->particleId));});
    if (c.slot) writeRecord(writer,ComponentRecord::Slot,[&](Writer& w){writeSlot(w,*c.slot);});
    if (c.item) writeRecord(writer,ComponentRecord::Item,[&](Writer& w){
        // Reserved fields in the current Item wire record.
        w.pod(0.0);w.pod(0.0);w.pod(1.0);w.string(c.item->name);
        // The tooltip retains its original extension bit and binary layout.
        const auto extensions=(c.item->tooltip?1u:0u)|(c.item->stretchImage?2u:0u);
        if (extensions) w.pod(static_cast<std::uint32_t>(extensions));
        if (c.item->tooltip) {
            const auto& tooltip=*c.item->tooltip;
            if (!tooltip.valid()) throw E_INVALIDARG;
            writeFlag(w,tooltip.enabled);
            w.pod(tooltip.displayObjectId);w.pod(tooltip.textObjectId);
            w.pod(tooltip.offsetX);w.pod(tooltip.offsetY);w.pod(tooltip.margin);
            writeFlag(w,false); // Reserved v62 tooltip fit flag.
        }
    });
    if (c.objectGroup) writeRecord(writer,ComponentRecord::ObjectGroup,[&](Writer& w){writeGroup(w,*c.objectGroup);});
    if (c.slotPresentation) writeRecord(writer,ComponentRecord::SlotPresentation,[&](Writer& w){writeSlotPresentation(w,*c.slotPresentation);});
    if (c.indicatorBar) writeRecord(writer,ComponentRecord::IndicatorBar,[&](Writer& w){writeBar(w,*c.indicatorBar);});
    if (c.clock) writeRecord(writer,ComponentRecord::Clock,[](Writer&){});
    if (c.clockText) writeRecord(writer,ComponentRecord::ClockText,[&](Writer& w){
        writeFlag(w,c.clockText->use24Hour);writeFlag(w,c.clockText->showAmPm);});
    if (!object.disabledComponents.empty()) writeRecord(writer,ComponentRecord::DisabledComponents,[&](Writer& w){
        if (object.disabledComponents.size()>componentDescriptors.size()) throw E_INVALIDARG;
        w.pod(static_cast<std::uint32_t>(object.disabledComponents.size()));
        for (const auto type:object.disabledComponents) w.pod(static_cast<std::uint16_t>(type));
    });
}
SavedObject readObject(Reader& reader) {
    SavedObject object;object.id=reader.pod<ObjectId>();object.name=reader.string();
    object.transform=readTransform(reader);
    const auto count=reader.pod<std::uint32_t>();if (count>componentDescriptors.size()+2) throw E_INVALIDARG;
    std::set<std::uint16_t> seen;
    for (std::uint32_t i=0;i<count;++i) {
        const auto type=reader.pod<std::uint16_t>();const auto bytes=reader.pod<std::uint32_t>();
        if (bytes>maxBytes || bytes>reader.data.size()-reader.at || !seen.insert(type).second) throw E_INVALIDARG;
        std::vector<unsigned char> payload(reader.data.begin()+reader.at,reader.data.begin()+reader.at+bytes);
        reader.at+=bytes;Reader sub{payload};
        switch (static_cast<ComponentRecord>(type)) {
        case ComponentRecord::Image:object.basic.image=readImage(sub);break;
        case ComponentRecord::Text:object.basic.text=readText(sub);break;
        case ComponentRecord::Rectangle:object.basic.rectangle=readRectangle(sub);break;
        case ComponentRecord::Outline:object.basic.outline=readOutline(sub);break;
        case ComponentRecord::ClickAction:object.basic.clickAction=readAction(sub);break;
        case ComponentRecord::ChildSize:object.basic.childSize=readChildSize(sub);break;
        case ComponentRecord::EditExposure: {
            const auto flags=sub.pod<std::uint32_t>();
            if (flags>1) throw E_INVALIDARG;
            object.basic.editExposure=EditExposureComponent{flags==1};
            break;
        }
        case ComponentRecord::HoverSend:object.basic.hoverSend=readHoverSend(sub);break;
        case ComponentRecord::HoverReceive:object.basic.hoverReceive=HoverReceiveComponent{
            static_cast<HoverReceiveKind>(sub.pod<std::uint32_t>()),static_cast<HoverDisplayMode>(sub.pod<std::uint32_t>())};break;
        case ComponentRecord::Animation:object.basic.animation=readAnimation(sub);break;
        case ComponentRecord::InputGroup:object.basic.inputGroup.emplace();break;
        case ComponentRecord::InputPolicy:
            object.inputPolicyVersion=sub.pod<std::uint32_t>();
            if (object.inputPolicyVersion!=1) throw E_INVALIDARG;
            if (sub.at<sub.data.size()) object.transform.transparentClickThrough=readFlag(sub);
            if (sub.at<sub.data.size()) object.transform.blockEditInput=readFlag(sub);
            break;
        case ComponentRecord::HoverFeedback:object.basic.hoverFeedback=readHoverFeedback(sub);break;
        case ComponentRecord::AudioPlayback: {
            AudioPlaybackComponent audio{sub.string()};
            if (sub.at<sub.data.size()) audio.playlistId=particleNarrowId(sub.string());
            object.basic.audioPlayback=std::move(audio);break;
        }
        case ComponentRecord::ParticlePlayback:object.basic.particlePlayback=ParticlePlaybackComponent{particleNarrowId(sub.string())};break;
        case ComponentRecord::Slot:object.custom.slot=readSlot(sub);break;
        case ComponentRecord::Item: {
            if (sub.pod<double>()!=0.0 || sub.pod<double>()!=0.0 || sub.pod<double>()!=1.0)
                throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            ItemComponent item;
            item.name=sub.string();
            if (sub.at<payload.size()) {
                const auto extensions=sub.pod<std::uint32_t>();
                if (!extensions || (extensions&~3u)) throw E_INVALIDARG;
                if (extensions&1u) {
                    ItemTooltipOptions tooltip;tooltip.enabled=readFlag(sub);
                    tooltip.displayObjectId=sub.pod<ObjectId>();tooltip.textObjectId=sub.pod<ObjectId>();
                    tooltip.offsetX=sub.pod<double>();tooltip.offsetY=sub.pod<double>();tooltip.margin=sub.pod<double>();
                    (void)readFlag(sub);
                    if (!tooltip.valid()) throw E_INVALIDARG;
                    item.tooltip=tooltip;
                }
                item.stretchImage=(extensions&2u)!=0;
            }
            object.custom.item=std::move(item);break;
        }
        case ComponentRecord::ObjectGroup:object.custom.objectGroup=readGroup(sub);break;
        case ComponentRecord::SlotPresentation:object.custom.slotPresentation=readSlotPresentation(sub);break;
        case ComponentRecord::IndicatorBar:object.custom.indicatorBar=readBar(sub);break;
        case ComponentRecord::Clock:object.custom.clock.emplace();break;
        case ComponentRecord::ClockText:object.custom.clockText=ClockTextComponent{readFlag(sub),readFlag(sub)};break;
        case ComponentRecord::DisabledComponents: {
            const auto disabledCount=sub.pod<std::uint32_t>();
            if (disabledCount>componentDescriptors.size() || disabledCount>sub.data.size()/sizeof(std::uint16_t)) throw E_INVALIDARG;
            for (std::uint32_t at=0;at<disabledCount;++at)
                if (!object.disabledComponents.insert(static_cast<ComponentType>(sub.pod<std::uint16_t>())).second)
                    throw E_INVALIDARG;
            break;
        }
        default:throw E_INVALIDARG;
        }
        if (sub.at!=payload.size()) throw E_INVALIDARG;
    }
    if (!seen.contains(static_cast<std::uint16_t>(ComponentRecord::InputPolicy)))
        throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    return object;
}
} // namespace

// The object library uses the same component and transform constraints without a scene file.
void validateSavedObjects(const ProbeState& state) { validate(state); }

bool sameSavedObject(const SavedObject& left,const SavedObject& right) {
    try {
        Writer a,b;
        writeObject(a,left);writeObject(b,right);
        return a.data==b.data;
    } catch (...) {return false;}
}

ProbeStateLoad loadProbeState(const std::filesystem::path& path) {
    ProbeStateLoad result;
    try {
        std::error_code error;const auto nativePath=profile_detail::ioPath(path);
        result.found=std::filesystem::exists(nativePath,error);
        if (error) throw HRESULT_FROM_WIN32(error.value());
        if (!result.found) {initializeSceneIdentity(result.state);return result;}
        const auto size=std::filesystem::file_size(nativePath);if (size>maxBytes) throw E_INVALIDARG;
        std::vector<unsigned char> data(static_cast<std::size_t>(size));
        std::ifstream file(nativePath,std::ios::binary);
        if (!file.read(reinterpret_cast<char*>(data.data()),data.size())) throw E_FAIL;
        Reader reader{data};
        if (reader.pod<std::uint32_t>()!=magic) throw E_INVALIDARG;
        if (reader.pod<std::uint32_t>()!=sceneFormatVersion) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        auto& state=result.state;
        state.selectedId=reader.pod<ObjectId>();
        (void)readFlag(reader); // Reserved header flag.
        state.topmost=readFlag(reader);
        const auto count=reader.pod<std::uint32_t>();if (count>stateLimits::objects) throw E_INVALIDARG;
        const auto savedFps=PlaybackSettings::normalizeSavedFps(reader.pod<unsigned>());
        if (!savedFps) throw E_INVALIDARG;
        state.framesPerSecond=*savedFps;
        state.settingsTab=reader.pod<unsigned>();
        state.objects.reserve(count);for (std::uint32_t i=0;i<count;++i) state.objects.push_back(readObject(reader));
        const auto links=reader.pod<std::uint32_t>();if (links>stateLimits::links) throw E_INVALIDARG;
        for (std::uint32_t i=0;i<links;++i) state.links.push_back({reader.pod<ObjectId>(),reader.pod<ObjectId>()});
        if (readFlag(reader)) { // Reserved optional header payload.
            const auto x=reader.pod<double>();
            const auto y=reader.pod<double>();
            if (!std::isfinite(x) || !std::isfinite(y)) throw E_INVALIDARG;
        }
        if (readFlag(reader)) state.selectedHighlight=reader.pod<ObjectId>();
        const auto metadataBytes=reader.pod<std::uint32_t>();
        if (metadataBytes>stateLimits::metadataBytes || metadataBytes>data.size()-reader.at) throw E_INVALIDARG;
        state.libraryMetadata.assign(reinterpret_cast<const char*>(data.data()+reader.at),metadataBytes);reader.at+=metadataBytes;
        normalizeRetiredPlacementMetadata(state);
        if (state.libraryMetadata.find("\"editMode\"")!=std::string::npos)
            (void)edit_mode::readSceneEdits(state.libraryMetadata);
        if (readFlag(reader)) state.responsiveLayout=ResponsiveLayout{reader.pod<double>(),reader.pod<double>()};
        // Consume the retired v62 placement records without changing saved coordinates.
        constexpr std::uint32_t reservedPlacementLimit=2048;
        const auto groups=reader.pod<std::uint32_t>();
        if (groups>reservedPlacementLimit) throw E_INVALIDARG;
        for (std::uint32_t i=0;i<groups;++i) {
            const auto members=reader.pod<std::uint32_t>();
            if (members<2 || members>stateLimits::objects) throw E_INVALIDARG;
            for (std::uint32_t j=0;j<members;++j) (void)reader.pod<ObjectId>();
        }
        const auto sceneId=reader.string();if (sceneId.empty() || sceneId.size()>128) throw E_INVALIDARG;
        for (const auto c:sceneId) {if (c>127) throw E_INVALIDARG;state.sceneId.push_back(static_cast<char>(c));}
        state.generation=reader.pod<std::uint64_t>();state.nextObjectId=reader.pod<ObjectId>();
        const auto visualCount=reader.pod<std::uint32_t>();if (visualCount>stateLimits::objects) throw E_INVALIDARG;
        for (std::uint32_t i=0;i<visualCount;++i) {
            auto key=reader.string();
            const ImageVisualTransform visual{reader.pod<double>(),reader.pod<double>(),reader.pod<double>()};
            if (key.empty() || !visual.valid() || visual.isDefault() || !state.imageVisuals.emplace(std::move(key),visual).second)
                throw E_INVALIDARG;
        }
        if (reader.at<data.size()) {
            const auto start=reader.at;const auto tag=reader.pod<std::uint32_t>();reader.at=start;
            if (tag==assetParticleStateTag) readAssetParticleState(reader,state);
        }
        if (reader.at<data.size()) readAudioPlaylistState(reader,state.audio);
        if (reader.at!=data.size() || !state.nextObjectId) throw E_INVALIDARG;
        projectImageVisuals(state);
        if (FAILED(resolveObjectOutlines(state))) throw E_INVALIDARG;
        validate(state);
        if (FAILED(validateSceneContent(state,true))) throw E_INVALIDARG;
        const auto savedNext=state.nextObjectId;initializeSceneIdentity(state);
        if (state.nextObjectId!=savedNext) throw E_INVALIDARG;
        result.status=StateDomainStatus::Available;
    } catch (HRESULT hr) {
        result.code=hr;result.writable=false;
        result.status=hr==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)?StateDomainStatus::Incompatible:StateDomainStatus::Corrupt;
        result.diagnostics.push_back("scene_load_failed");
    } catch (...) {result.code=E_FAIL;result.writable=false;result.status=StateDomainStatus::Corrupt;result.diagnostics.push_back("scene_load_failed");}
    return result;
}

HRESULT encodeProbeState(const ProbeState& input,std::vector<unsigned char>& bytes) {
    return encodeProbeStateWithMetadata(input,bytes,{});
}
HRESULT encodeProbeStateWithMetadata(const ProbeState& input,std::vector<unsigned char>& bytes,
    std::optional<nlohmann::json> metadata) {
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
    observeInteractiveEdit(&InteractiveEditMetrics::wholeSceneEncodes);
#endif
    try {
        auto state=input;
        metadata=initializeSceneIdentityAndReadMetadata(state,std::move(metadata));
        auto* parsedMetadata=metadata?&*metadata:nullptr;
        normalizeRetiredPlacementMetadata(state,parsedMetadata);
        if (state.libraryMetadata.find("\"editMode\"")!=std::string::npos) edit_mode::pruneSceneEdits(state,parsedMetadata);
        pruneImageVisuals(state,parsedMetadata);projectImageVisuals(state);
        if (FAILED(resolveObjectOutlines(state))) throw E_INVALIDARG;
        for (auto& object:state.objects) {
            const auto size=savedObjectSize(object);object.transform.width=size.first;object.transform.height=size.second;
            if (object.basic.hoverReceive && hoverReceiveDisplays(object.basic.hoverReceive->kind))
                object.transform.active=false;
        }
        if (state.sceneId.empty() || state.sceneId.size()>128 ||
            std::any_of(state.sceneId.begin(),state.sceneId.end(),[](unsigned char c){return c>127;})) throw E_INVALIDARG;
        validate(state);if (FAILED(validateSceneContent(state,true,nullptr,parsedMetadata))) throw E_INVALIDARG;
        Writer writer;writer.pod(magic);writer.pod(sceneFormatVersion);writer.pod(state.selectedId);
        writeFlag(writer,false);writeFlag(writer,state.topmost);
        writer.pod(static_cast<std::uint32_t>(state.objects.size()));writer.pod(state.framesPerSecond);
        writer.pod(state.settingsTab);
        for (const auto& object:state.objects) writeObject(writer,object);
        writer.pod(static_cast<std::uint32_t>(state.links.size()));
        for (const auto& link:state.links) {writer.pod(link.parent);writer.pod(link.child);}
        writeFlag(writer,false);
        writeFlag(writer,state.selectedHighlight.has_value());if (state.selectedHighlight) writer.pod(*state.selectedHighlight);
        if (state.libraryMetadata.size()>stateLimits::metadataBytes) throw E_INVALIDARG;
        writer.pod(static_cast<std::uint32_t>(state.libraryMetadata.size()));
        writer.data.insert(writer.data.end(),state.libraryMetadata.begin(),state.libraryMetadata.end());
        writeFlag(writer,state.responsiveLayout.has_value());
        if (state.responsiveLayout) {writer.pod(state.responsiveLayout->referenceWidth);writer.pod(state.responsiveLayout->referenceHeight);}
        writer.pod(std::uint32_t{0}); // Reserved v62 placement records.
        writer.string(std::wstring(state.sceneId.begin(),state.sceneId.end()));writer.pod(state.generation);writer.pod(state.nextObjectId);
        writer.pod(static_cast<std::uint32_t>(state.imageVisuals.size()));
        for (const auto& [key,visual]:state.imageVisuals) {
            writer.string(key);writer.pod(visual.offsetX);writer.pod(visual.offsetY);writer.pod(visual.scale);
        }
        writeAssetParticleState(writer,state);
        writeAudioPlaylistState(writer,state.audio);
        if (writer.data.size()>maxBytes) throw E_INVALIDARG;
        bytes=std::move(writer.data);return S_OK;
    } catch (HRESULT hr) {return hr;} catch (...) {return E_FAIL;}
}
