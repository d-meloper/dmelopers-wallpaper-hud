namespace {
using PublicGroupJson=nlohmann::json;

PublicGroupJson publicGroupLaunchTarget(const LaunchAction& action) {
    return PublicGroupJson::array({static_cast<unsigned>(action.type),narrow(action.path),
        action.shellId.empty()?PublicGroupJson{}:PublicGroupJson(action.shellId)});
}

PublicGroupJson publicGroupDefaultObject(const SavedObject& object,bool member) {
    auto value=objectJson(object);
    value.erase("id");
    value.erase("inputPolicyVersion");
    const auto [width,height]=savedObjectSize(object);
    const auto projectSize=[&](PublicGroupJson& box) {
        box["width"]=width;
        box["height"]=height;
    };
    auto& transform=value.at("transform");
    projectSize(transform);
    for (const auto* field:{"monitorId","position","sortingLayer","behindDesktopIcons","loadOrder",
        "leftClickAllowed","dragAllowed","rightClickAllowed","dragEnabled","blockEditInput"})
        transform.erase(field);
    if (member) for (const auto* field:{"x","y","active"}) transform.erase(field);
    auto& components=value.at("components");
    auto& basic=components.at("basic");
    basic.erase(componentJsonKey(ComponentType::HoverSend));
    basic.erase(componentJsonKey(ComponentType::ChildSize));
    if (object.basic.clickAction) {
        auto& launch=basic.at(componentJsonKey(ComponentType::ClickAction));
        launch={{"target",publicGroupLaunchTarget(*object.basic.clickAction)},
            {"confirmBeforeRun",object.basic.clickAction->confirmBeforeRun}};
    }
    if (object.basic.image) {
        auto& image=basic.at(componentJsonKey(ComponentType::Image));
        projectSize(image);
        image["path"]=object.basic.image->path.empty()?std::string{}:narrow(imageVisualIdentity(object.basic.image->path));
    }
    if (object.basic.rectangle) projectSize(basic.at(componentJsonKey(ComponentType::Rectangle)));
    if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Fixed)
        projectSize(basic.at(componentJsonKey(ComponentType::Text)));
    auto& custom=components.at("custom");
    if (object.custom.slot) {
        auto& slot=custom.at(componentJsonKey(ComponentType::Slot));
        slot.erase("cell");
        if (slot.contains("itemSizeLink")) slot["itemSizeLink"].erase("itemId");
    }
    if (object.custom.item && object.custom.item->tooltip) {
        auto& tooltip=custom.at(componentJsonKey(ComponentType::Item)).at("tooltip");
        tooltip.erase("displayObjectId");
        tooltip.erase("textObjectId");
    }
    return value;
}

}

std::string capturePublicGroupDefaults(const SavedObject& object,bool member) {
    return publicGroupDefaultObject(object,member).dump();
}

SavedObject applyPublicGroupDefaults(const SavedObject& original,const SavedObject& configured,
    bool groupMember,std::optional<ObjectId> itemLinkTarget) {
    auto result=configured;
    result.id=original.id;
    result.inputPolicyVersion=original.inputPolicyVersion;
    const auto& previous=original.transform;
    auto& pose=result.transform;
    pose.monitorId=previous.monitorId;
    pose.position=previous.position;
    pose.sortingLayer=previous.sortingLayer;
    pose.behindDesktopIcons=previous.behindDesktopIcons;
    pose.loadOrder=previous.loadOrder;
    pose.leftClickAllowed=previous.leftClickAllowed;
    pose.dragAllowed=previous.dragAllowed;
    pose.rightClickAllowed=previous.rightClickAllowed;
    pose.dragEnabled=previous.dragEnabled;
    pose.blockEditInput=previous.blockEditInput;
    if (groupMember) {
        pose.x=previous.x;
        pose.y=previous.y;
        pose.active=previous.active;
    }
    const auto preserveActivation=[&](ComponentType type) {
        if (original.componentEnabled(type)) result.disabledComponents.erase(type);
        else result.disabledComponents.insert(type);
    };
    // Exposure and graph bindings remain with the actual cell or Item.
    result.basic.editExposure=original.basic.editExposure;
    result.basic.hoverSend=original.basic.hoverSend;
    result.basic.childSize=original.basic.childSize;
    preserveActivation(ComponentType::EditExposure);
    preserveActivation(ComponentType::HoverSend);
    preserveActivation(ComponentType::ChildSize);
    if (result.custom.slot && original.custom.slot) {
        result.custom.slot->cell=original.custom.slot->cell;
        auto& link=result.custom.slot->itemSizeLink;
        const auto& previousLink=original.custom.slot->itemSizeLink;
        if (!itemLinkTarget) link=previousLink;
        else if (!*itemLinkTarget) link.reset();
        else if (link) link->itemId=*itemLinkTarget;
    }
    if (result.custom.item && result.custom.item->tooltip) {
        const auto* previous=original.custom.item && original.custom.item->tooltip?&*original.custom.item->tooltip:nullptr;
        result.custom.item->tooltip->displayObjectId=previous?previous->displayObjectId:0;
        result.custom.item->tooltip->textObjectId=previous?previous->textObjectId:0;
    }
    const auto [width,height]=savedObjectSize(configured);
    setObjectSizeFields(pose,result.basic,width,height,false,false);
    if (!validUpdateMsCombination(result)) pose.updateMs=-1;
    return result;
}

void rebasePublicGroupItemLink(SavedObject& slot,const SavedObject& item) {
    if (!slot.custom.slot || !slot.custom.slot->itemSizeLink) return;
    auto& link=*slot.custom.slot->itemSizeLink;
    link.itemId=item.id;
    auto slotPose=slot.transform,itemPose=item.transform;
    std::tie(slotPose.width,slotPose.height)=savedObjectSize(slot);
    std::tie(itemPose.width,itemPose.height)=savedObjectSize(item);
    if (const auto* binding=activeChildSizeBinding(slot);binding && binding->childId==item.id) {
        if (binding->widthEnabled) slotPose.width=wholeObjectSize(itemPose.width+binding->widthOffset);
        if (binding->heightEnabled) slotPose.height=wholeObjectSize(itemPose.height+binding->heightOffset);
    }
    if (!validTransform(slotPose)) throw E_INVALIDARG;
    auto linkedPosition=itemPose;
    if (link.positionRatios && !applySlotItemPosition(*link.positionRatios,slotPose,linkedPosition))
        link.positionRatios.reset();
    if (!rebaseEditedSlotItemPosition(link,slotPose,linkedPosition,itemPose)) throw E_INVALIDARG;
    if ((link.sizeEnabled && (!compatibleSlotItemSizeLink(slot,item) ||
        !updateSlotItemSizeRatios(link,slotPose,itemPose))) || !link.valid()) throw E_INVALIDARG;
}
