// Included by asset_library.cpp after its private scene JSON adapters.
// This registry is the only bridge from authored control IDs to mutable fields.
// A package cannot name an arbitrary native command or JSON path.
struct UserEditField {
    const char* name;
    const char* pointer;
    const char* kind;
};
constexpr UserEditField userEditFields[]{
    UserEditField{"name","/name","text"},
    {"item.name","/components/custom/item/name","text"},
    {"item.tooltip.enabled","/components/custom/item/tooltip/enabled","boolean"},
    {"item.tooltip.offsetX","/components/custom/item/tooltip/offsetX","number"},
    {"item.tooltip.offsetY","/components/custom/item/tooltip/offsetY","number"},
    {"item.tooltip.margin","/components/custom/item/tooltip/margin","number"},
    {"hoverFeedback.scaleEnabled","/components/basic/hoverFeedback/scaleEnabled","boolean"},
    {"hoverFeedback.scale","/components/basic/hoverFeedback/scale","number"},
    {"hoverFeedback.enter.ease","/components/basic/hoverFeedback/enter/ease","select"},
    {"hoverFeedback.enter.delayMs","/components/basic/hoverFeedback/enter/delayMs","number"},
    {"hoverFeedback.enter.durationMs","/components/basic/hoverFeedback/enter/durationMs","number"},
    {"hoverFeedback.exit.ease","/components/basic/hoverFeedback/exit/ease","select"},
    {"hoverFeedback.exit.delayMs","/components/basic/hoverFeedback/exit/delayMs","number"},
    {"hoverFeedback.exit.durationMs","/components/basic/hoverFeedback/exit/durationMs","number"},
    {"hoverFeedback.pivotX","/components/basic/hoverFeedback/pivotX","select"},
    {"hoverFeedback.pivotY","/components/basic/hoverFeedback/pivotY","select"},
    {"hoverFeedback.outlineEnabled","/components/basic/hoverFeedback/outlineEnabled","boolean"},
    {"hoverFeedback.outlineColor","/components/basic/hoverFeedback/outlineColor","color"},
    {"hoverFeedback.outlineWidth","/components/basic/hoverFeedback/outlineWidth","number"},
    {"hoverFeedback.pressEnabled","/components/basic/hoverFeedback/pressEnabled","boolean"},
    {"hoverFeedback.pressScale","/components/basic/hoverFeedback/pressScale","number"},
    {"hoverFeedback.press.ease","/components/basic/hoverFeedback/press/ease","select"},
    {"hoverFeedback.press.delayMs","/components/basic/hoverFeedback/press/delayMs","number"},
    {"hoverFeedback.press.durationMs","/components/basic/hoverFeedback/press/durationMs","number"},
    {"hoverFeedback.clickEnabled","/components/basic/hoverFeedback/clickEnabled","boolean"},
    {"hoverFeedback.clickScale","/components/basic/hoverFeedback/clickScale","number"},
    {"hoverFeedback.clickExpand.ease","/components/basic/hoverFeedback/clickExpand/ease","select"},
    {"hoverFeedback.clickExpand.delayMs","/components/basic/hoverFeedback/clickExpand/delayMs","number"},
    {"hoverFeedback.clickExpand.durationMs","/components/basic/hoverFeedback/clickExpand/durationMs","number"},
    {"hoverFeedback.clickReturn.ease","/components/basic/hoverFeedback/clickReturn/ease","select"},
    {"hoverFeedback.clickReturn.delayMs","/components/basic/hoverFeedback/clickReturn/delayMs","number"},
    {"hoverFeedback.clickReturn.durationMs","/components/basic/hoverFeedback/clickReturn/durationMs","number"},
    {"active","/transform/active","boolean"},
    {"scale","/transform/scale","number"},
    {"leftClickAllowed","/transform/leftClickAllowed","boolean"},
    {"dragAllowed","/transform/dragAllowed","boolean"},
    {"rightClickAllowed","/transform/rightClickAllowed","boolean"},
    {"dragEnabled","/transform/dragEnabled","boolean"},
    {"dragSnapAlways","/transform/dragSnapAlways","boolean"},
    {"updateMs","/transform/updateMs","number"},
    {"text.content","/components/basic/text/content","text"},
    {"text.color","/components/basic/text/color","color"},
    {"text.opacity","/components/basic/text/opacity","number"},
    {"text.fontSize","/components/basic/text/fontSize","number"},
    {"image.path","/components/basic/image/path","imageFile"},
    {"image.playback","/components/basic/image/animationSpeed","number"},
    {"image.filter","/components/basic/image/filterMode","select"},
    {"image.offsetX","/components/basic/image/offsetX","number"},
    {"image.offsetY","/components/basic/image/offsetY","number"},
    {"image.scale","/components/basic/image/scale","number"},
    {"click.path","/components/basic/clickAction/path","launchTargetFile"},
    {"click.target","/components/basic/clickAction","launchTarget"},
    {"click.confirm","/components/basic/clickAction/confirmBeforeRun","boolean"},
    {"rectangle.color","/components/basic/rectangle/color","color"},
    {"rectangle.opacity","/components/basic/rectangle/opacity","number"},
    {"outline.color","/components/basic/outline/color","color"},
    {"outline.width","/components/basic/outline/width","number"},
    {"clockText.use24Hour","/components/custom/clockText/use24Hour","boolean"},
    {"clockText.showAmPm","/components/custom/clockText/showAmPm","boolean"},
    {"slotPresentation.sourceEnabled","/components/custom/slotPresentation/sourceEnabled","boolean"},
    {"indicatorBar.manualPercent","/components/custom/indicatorBar/manualPercent","number"},
};
const UserEditField* userEditField(const std::string& name) {
    const auto found=std::find_if(std::begin(userEditFields),std::end(userEditFields),
        [&](const auto& field){return name==field.name;});
    return found==std::end(userEditFields)?nullptr:&*found;
}
Json userEditObjectValue(const SavedObject& object,const std::string& field);
std::string userEditColor(std::uint32_t value);
std::uint32_t userEditColorNumber(const Json& value);
bool userEditHoverField(std::string_view field) {
    return field.starts_with("hoverFeedback.") || field.starts_with("item.tooltip.");
}
Json::json_pointer userEditHoverPointer(const std::string& field) {
    auto path=field.substr(field.starts_with("hoverFeedback.")?14:13);
    std::replace(path.begin(),path.end(),'.','/');return Json::json_pointer("/"+path);
}
Json userEditHoverValue(const SavedObject& object,const std::string& field) {
    if (field.starts_with("hoverFeedback.")) {
        if (!object.basic.hoverFeedback) throw E_INVALIDARG;
        if (field=="hoverFeedback.outlineColor") return userEditColor(object.basic.hoverFeedback->outlineStyle.color);
        if (field=="hoverFeedback.outlineWidth") return object.basic.hoverFeedback->outlineStyle.width;
        return hoverFeedbackJson(*object.basic.hoverFeedback).at(userEditHoverPointer(field));
    }
    if (!object.custom.item) throw E_INVALIDARG;
    return itemTooltipJson(object.custom.item->tooltip.value_or(ItemTooltipOptions{})).at(userEditHoverPointer(field));
}
void userEditPatchHover(SavedObject& object,const std::string& field,const Json& value) {
    if (field.starts_with("hoverFeedback.")) {
        if (!object.basic.hoverFeedback) throw E_INVALIDARG;
        if (field=="hoverFeedback.outlineColor" || field=="hoverFeedback.outlineWidth") {
            auto next=*object.basic.hoverFeedback;
            if (field=="hoverFeedback.outlineColor") next.outlineStyle.color=userEditColorNumber(value);
            else {
                const auto width=value.get<double>();
                if (!validOutlineWidthInput(width)) throw E_INVALIDARG;
                next.outlineStyle.width=width;
            }
            if (!next.valid()) throw E_INVALIDARG;
            object.basic.hoverFeedback=std::move(next);return;
        }
        auto saved=hoverFeedbackJson(*object.basic.hoverFeedback);
        saved.at(userEditHoverPointer(field))=value;
        object.basic.hoverFeedback=readHoverFeedbackJson(saved);
    } else {
        if (!object.custom.item) throw E_INVALIDARG;
        auto saved=itemTooltipJson(object.custom.item->tooltip.value_or(ItemTooltipOptions{}));
        saved.at(userEditHoverPointer(field))=value;
        object.custom.item->tooltip=readItemTooltipJson(saved,stateUnsigned);
    }
}
bool userEditUnsetLaunchTarget(const LaunchAction& action) {
    return action.type==LaunchType::Text && action.path.empty() && action.shellId.empty();
}
std::string userEditColor(std::uint32_t value) {
    char result[8]{};
    std::snprintf(result,sizeof(result),"#%06X",value);
    return result;
}
std::uint32_t userEditColorNumber(const Json& value) {
    if (!value.is_string()) throw E_INVALIDARG;
    const auto text=value.get<std::string>();
    if (text.size()!=7 || text.front()!='#') throw E_INVALIDARG;
    std::uint32_t result{};
    for (std::size_t index=1;index<text.size();++index) {
        const char c=text[index];
        result*=16;
        if (c>='0' && c<='9') result+=static_cast<unsigned>(c-'0');
        else if (c>='a' && c<='f') result+=static_cast<unsigned>(c-'a'+10);
        else if (c>='A' && c<='F') result+=static_cast<unsigned>(c-'A'+10);
        else throw E_INVALIDARG;
    }
    return result;
}
const Json* assetEditModeDeclaration(const Json& descriptors);
edit_mode::Declaration parseAssetMenuDeclaration(const Json& declaration);

bool userEditIsSpecialLaunch(const Json& value) {
    return value.is_object() && value.value("type",std::string{})=="specialAction";
}

bool userEditIsPortableLaunch(const Json& value) {
    return value.is_null() || detail_scene::isLaunchValue(value) || userEditIsSpecialLaunch(value);
}

edit_mode::InstancePolicy userEditSpecialPolicy(const Json& scripts,const Json* elements=nullptr) {
    edit_mode::InstancePolicy policy;
    const auto* declaration=assetEditModeDeclaration(scripts);
    if (!declaration || !declaration->contains("specialActions")) return policy;
    policy.declaration=parseAssetMenuDeclaration(*declaration);
    for (const auto& action:policy.declaration.specialActions) {
        const auto stable=action.targetObjectId;
        if (!elements) policy.runtimeObjects.emplace(stable,stable);
        else if (const auto runtime=elements->find(std::to_string(stable));runtime!=elements->end())
            policy.runtimeObjects.emplace(stable,stateUnsigned(*runtime));
    }
    return policy;
}

template<class ObjectExists>
std::optional<ObjectActionTarget> userEditSpecialTarget(const edit_mode::InstancePolicy* policy,
    const edit_mode::SpecialAction& action,const ObjectExists& objectExists) {
    if (!policy) return {};
    const auto target=edit_mode::resolveSpecialAction(*policy,action);
    if (target && objectExists(action.targetObjectId,target->id)) return target;
    return {};
}

template<class ObjectExists>
Json userEditLaunchValue(const LaunchAction& launch,const edit_mode::InstancePolicy* policy,const ObjectExists& objectExists) {
    if (launch.type==LaunchType::DetailScene) return detail_scene::launchValue(launch.path);
    if (!isObjectAction(launch)) return externalLaunchTargetSnapshotValue(launch);
    const auto current=parseObjectAction(launch.path);
    if (policy && current) {
        bool hasChoice=false;
        for (const auto& action:policy->declaration.specialActions) {
            if (!action.launchTarget) continue;
            const auto resolved=userEditSpecialTarget(policy,action,objectExists);
            if (!resolved) continue;
            hasChoice=true;
            if (resolved->id==current->id && resolved->mode==current->mode)
                return {{"type","specialAction"},{"actionId",action.id}};
        }
        if (hasChoice) return nullptr;
    }
    throw E_INVALIDARG;
}

template<class ObjectExists>
LaunchAction userEditLaunchAction(const Json& value,const edit_mode::InstancePolicy* policy,
    const ObjectExists& objectExists) {
    if (value.is_null()) return {};
    if (detail_scene::isLaunchValue(value)) return detail_scene::makeLaunch(detail_scene::readLaunchName(value));
    if (!userEditIsSpecialLaunch(value)) return externalLaunchTargetAction(value);
    if (!policy) throw E_ACCESSDENIED;
    const auto* definition=edit_mode::findSpecialLaunchAction(*policy,value.at("actionId").get_ref<const std::string&>());
    if (!definition) throw E_ACCESSDENIED;
    const auto target=userEditSpecialTarget(policy,*definition,objectExists);
    if (!target) throw E_ACCESSDENIED;
    return makeObjectAction(*target);
}

bool userEditSceneHasObject(const ProbeState& scene,ObjectId id) {
    return std::ranges::find(scene.objects,id,&SavedObject::id)!=scene.objects.end();
}

std::optional<LaunchAction> userEditSceneLegacyMore(const ProbeState& scene,const Json& instance,
    const edit_mode::InstancePolicy* policy,const LaunchAction* stored=nullptr) {
    if (!policy || (stored && !isObjectAction(*stored))) return {};
    const auto& elements=instance.at("elements");
    return detail_scene::importLegacyMoreLaunch(policy,detail_scene::readRegistry(scene),
        [&](ObjectId stable,ObjectId runtime) {
            const auto mapped=elements.find(std::to_string(stable));
            return mapped!=elements.end() && stateUnsigned(*mapped)==runtime;
        },[&](ObjectId id) -> const SavedObject* {
            const auto found=std::ranges::find(scene.objects,id,&SavedObject::id);
            return found==scene.objects.end()?nullptr:&*found;
        },stored);
}

Json userEditStoredLaunchValue(const ProbeState& scene,const Json& instance,const Json& control,const Json& value,
    const edit_mode::InstancePolicy* policy) {
    if (control.at("field")!="click.target" || !detail_scene::isLegacyMoreLaunch(value)) return value;
    const auto launch=userEditSceneLegacyMore(scene,instance,policy);
    return launch?detail_scene::launchValue(launch->path):value;
}

void userEditAssignLaunch(SavedObject& object,LaunchAction action) {
    if (object.basic.clickAction) action.confirmBeforeRun=object.basic.clickAction->confirmBeforeRun;
    if (!validClickAction(action)) throw E_INVALIDARG;
    object.basic.clickAction=std::move(action);
}

Json userEditCanonicalValue(const Json& control,const Json& input) {
    const auto kind=control.at("kind").get<std::string>();
    if (kind=="launchTarget") {
        if (input.is_null()) return nullptr;
        if (detail_scene::isLaunchValue(input)) return detail_scene::launchValue(detail_scene::readLaunchName(input));
        if (!userEditIsSpecialLaunch(input)) return externalLaunchTargetValue(externalLaunchTargetAction(input));
        if (input.size()!=2 || !input.contains("actionId") || !input.at("actionId").is_string()) throw E_INVALIDARG;
        const auto& id=input.at("actionId").get_ref<const std::string&>();
        if (!edit_mode::detail::validSpecialActionId(id)) throw E_INVALIDARG;
        return input;
    }
    if (kind=="boolean") {
        if (!input.is_boolean()) throw E_INVALIDARG;
        return input;
    }
    if (kind=="text" || kind=="imageFile" || kind=="launchTargetFile") {
        if (!input.is_string() || input.get_ref<const std::string&>().size()>stateLimits::stringUnits*2 ||
            input.get_ref<const std::string&>().find('\0')!=std::string::npos) throw E_INVALIDARG;
        const auto text=wide(input.get<std::string>()); // Reject malformed UTF-8 at the native boundary.
        if (control.at("field")=="item.name" && (text.size()>256 || !validTextString(text))) throw E_INVALIDARG;
        if ((kind=="launchTargetFile" || kind=="imageFile") && !input.get_ref<const std::string&>().empty() &&
            !pathValue(input.get<std::string>()).is_absolute()) throw E_INVALIDARG;
        return input;
    }
    if (kind=="color") return userEditColor(userEditColorNumber(input));
    if (kind=="select") {
        if (!control.contains("options") || !control.at("options").is_array()) throw E_INVALIDARG;
        for (const auto& option:control.at("options"))
            if (option.is_object() && option.contains("value") && option.at("value")==input) return input;
        throw E_INVALIDARG;
    }
    if (kind=="number") {
        if (!input.is_number() || !std::isfinite(input.get<double>())) throw E_INVALIDARG;
        const auto value=input.get<double>();
        if (control.contains("min") && (!control.at("min").is_number() || value<control.at("min").get<double>())) throw E_INVALIDARG;
        if (control.contains("max") && (!control.at("max").is_number() || value>control.at("max").get<double>())) throw E_INVALIDARG;
        if (control.at("field")=="updateMs" &&
            (!input.is_number_integer() || value<-1 || value>maxObjectUpdateMs)) throw E_INVALIDARG;
        if (control.at("field")=="image.scale" && !validImageVisualScale(value)) throw E_INVALIDARG;
        return input;
    }
    throw E_INVALIDARG;
}
const SavedObject* userEditObject(const ProbeState& scene,const Json& instance,const Json& control) {
    const auto key=std::to_string(stateUnsigned(control.at("target").at("objectId")));
    if (!instance.at("elements").contains(key)) throw E_INVALIDARG;
    const auto runtime=stateUnsigned(instance.at("elements").at(key));
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),
        [&](const SavedObject& object){return object.id==runtime;});
    if (found==scene.objects.end()) throw E_INVALIDARG;
    return &*found;
}
Json userEditRawValue(const ProbeState& scene,const Json& instance,const Json& control,
    const edit_mode::InstancePolicy* policy=nullptr,const Json* legacyLaunchInstance=nullptr) {
    const auto* field=userEditField(control.at("field").get<std::string>());
    if (!field) throw E_INVALIDARG;
    const auto* object=userEditObject(scene,instance,control);
    if (control.value("componentTemplate",false) && object->custom.item && !object->basic.image) {
        const auto fieldName=control.at("field").get<std::string>();
        if (fieldName=="image.path") return "";
        // A retained binding can be read while Undo removes the newly added Image.
        if (fieldName=="image.offsetX" || fieldName=="image.offsetY") return 0.0;
        if (fieldName=="image.scale") return 1.0;
    }
    if (control.at("field")=="image.offsetX" || control.at("field")=="image.offsetY" || control.at("field")=="image.scale") {
        if (!object->basic.image) throw E_INVALIDARG;
        const auto visual=imageVisualFor(scene.imageVisuals,object->basic.image->path);
        if (control.at("field")=="image.offsetX") return visual.offsetX;
        if (control.at("field")=="image.offsetY") return visual.offsetY;
        return visual.scale;
    }
    if (control.at("field")=="item.name") {
        if (!object->custom.item) throw E_INVALIDARG;
        return narrow(object->custom.item->name);
    }
    if (userEditHoverField(control.at("field").get<std::string>()))
        return userEditHoverValue(*object,control.at("field").get<std::string>());
    if (control.at("field")=="click.target") {
        if (!object->basic.clickAction && control.value("componentTemplate",false)) return nullptr;
        if (!object->basic.clickAction) throw E_INVALIDARG;
        const auto& launchInstance=legacyLaunchInstance?*legacyLaunchInstance:instance;
        if (const auto legacy=userEditSceneLegacyMore(scene,launchInstance,policy,&*object->basic.clickAction))
            return detail_scene::launchValue(legacy->path);
        return userEditLaunchValue(*object->basic.clickAction,policy,[&](ObjectId,ObjectId id) {return userEditSceneHasObject(scene,id);});
    }
    if (control.at("field")=="slotPresentation.sourceEnabled") {
        if (!object->custom.objectGroup || !object->custom.slotPresentation || !object->custom.slotPresentation->sourceGroupId) throw E_INVALIDARG;
        const auto source=*object->custom.slotPresentation->sourceGroupId;
        const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const SavedObject& value){return value.id==source;});
        if (found==scene.objects.end() || !found->custom.objectGroup) throw E_INVALIDARG;
    }
    const auto saved=objectJson(*object);
    const Json::json_pointer pointer(field->pointer);
    if (!saved.contains(pointer)) throw E_INVALIDARG;
    if (control.at("field")=="click.path") {
        const auto& action=saved.at(Json::json_pointer("/components/basic/clickAction"));
        const auto type=action.at("type").get<unsigned>();
        if (type!=static_cast<unsigned>(LaunchType::File) &&
            type!=static_cast<unsigned>(LaunchType::Folder) &&
            type!=static_cast<unsigned>(LaunchType::Application)) throw E_INVALIDARG;
    }
    return saved.at(pointer);
}
Json userEditValue(const ProbeState& scene,const Json& instance,const Json& control,
    const edit_mode::InstancePolicy* policy=nullptr,const Json* legacyLaunchInstance=nullptr) {
    const auto value=userEditRawValue(scene,instance,control,policy,legacyLaunchInstance);
    if (control.at("kind")=="color") return userEditColor(value.get<std::uint32_t>());
    return value;
}
template<class FindObject>
Point userEditScaleCentre(ObjectId target,const std::vector<ObjectLink>& links,FindObject findObject) {
    std::map<ObjectId,std::vector<ObjectId>> children;
    for (const auto& link:links) children[link.parent].push_back(link.child);
    std::vector<ObjectId> pending{target},ids;
    std::set<ObjectId> visited;
    while (!pending.empty()) {
        const auto id=pending.back();pending.pop_back();
        if (!visited.insert(id).second || !findObject(id)) throw E_INVALIDARG;
        ids.push_back(id);
        if (const auto found=children.find(id);found!=children.end())
            pending.insert(pending.end(),found->second.begin(),found->second.end());
    }
    ObjectGraph graph;
    std::vector<SceneObject> objects;
    objects.reserve(ids.size());
    for (const auto id:ids) {
        const auto& saved=*findObject(id);
        auto object=restoreObject(saved);
        // The scale pivot follows painted bounds, not invisible logical hit boxes.
        object.object.leftClickAllowed=object.object.dragAllowed=object.object.rightClickAllowed=false;
        if (saved.basic.text && saved.basic.text->sizeMode==TextSizeMode::Automatic) {
            object.textWidth=saved.transform.width;
            object.textHeight=saved.transform.height;
        }
        objects.push_back(std::move(object));
        if (!graph.add(id)) throw E_INVALIDARG;
    }
    for (const auto id:ids) if (const auto found=children.find(id);found!=children.end())
        for (const auto child:found->second) if (!graph.connect(id,child)) throw E_INVALIDARG;
    SceneLayoutSystem layout;
    const auto bounds=layout.localBounds(objects,graph,target);
    const auto extent=unionBounds(bounds.plain,bounds.outlined);
    if (!extent) return {};
    const Point centre{(extent->left+extent->right)/2,(extent->top+extent->bottom)/2};
    if (!std::isfinite(centre.x) || !std::isfinite(centre.y)) throw E_INVALIDARG;
    return centre;
}
void userEditSetScale(SavedObject& object,double scale,Point centre) {
    if (!std::isfinite(scale) || scale<=0) throw E_INVALIDARG;
    const auto difference=object.transform.scale-scale;
    const auto offset=rotateScenePoint({centre.x*difference,centre.y*difference},object.transform.rotation);
    const auto x=object.transform.x+offset.x,y=object.transform.y+offset.y;
    if (!std::isfinite(x) || !std::isfinite(y)) throw E_INVALIDARG;
    object.transform.x=x;object.transform.y=y;object.transform.scale=scale;
}
void userEditApply(ProbeState& scene,const Json& instance,const Json& control,const Json& input,
    const edit_mode::InstancePolicy* policy=nullptr) {
    const auto normalized=userEditCanonicalValue(control,input);
    if (control.at("field")=="outline.width" && !validOutlineWidthInput(normalized.get<double>())) throw E_INVALIDARG;
    const auto* field=userEditField(control.at("field").get<std::string>());
    if (!field) throw E_INVALIDARG;
    const auto key=std::to_string(stateUnsigned(control.at("target").at("objectId")));
    const auto runtime=stateUnsigned(instance.at("elements").at(key));
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),
        [&](const SavedObject& object){return object.id==runtime;});
    if (found==scene.objects.end()) throw E_INVALIDARG;
    if (control.at("field")=="image.offsetX" || control.at("field")=="image.offsetY" || control.at("field")=="image.scale") {
        if (!found->basic.image || found->basic.image->path.empty()) throw E_INVALIDARG;
        const auto imageKey=imageVisualIdentity(found->basic.image->path);
        auto visual=imageVisualFor(scene.imageVisuals,found->basic.image->path);
        const auto value=normalized.get<double>();
        if (control.at("field")=="image.offsetX") visual.offsetX=value;
        else if (control.at("field")=="image.offsetY") visual.offsetY=value;
        else visual.scale=value;
        if (!visual.valid()) throw E_INVALIDARG;
        if (visual.isDefault()) scene.imageVisuals.erase(imageKey);
        else scene.imageVisuals.insert_or_assign(imageKey,visual);
        projectImageVisuals(scene);
        return;
    }
    if (control.at("field")=="item.name") {
        if (!found->custom.item) throw E_INVALIDARG;
        found->custom.item->name=wide(normalized.get<std::string>());
        if (!found->custom.item->valid()) throw E_INVALIDARG;
        return;
    }
    if (userEditHoverField(control.at("field").get<std::string>())) {
        userEditPatchHover(*found,control.at("field").get<std::string>(),normalized);
        if (FAILED(resolveObjectOutlines(scene))) throw E_INVALIDARG;
        return;
    }
    if (control.at("field")=="click.target") {
        const auto exists=[&](ObjectId,ObjectId id) {return userEditSceneHasObject(scene,id);};
        const auto current=found->basic.clickAction.value_or(LaunchAction{});
        if (!userEditSceneLegacyMore(scene,instance,policy,&current))
            (void)userEditLaunchValue(current,policy,exists);
        if (!found->basic.clickAction && !control.value("componentTemplate",false)) throw E_INVALIDARG;
        userEditAssignLaunch(*found,userEditLaunchAction(normalized,policy,exists));
        return;
    }
    if (control.at("field")=="scale") {
        const auto scale=normalized.get<double>();
        if (scale!=found->transform.scale) {
            const auto centre=userEditScaleCentre(runtime,scene.links,[&](ObjectId id)->const SavedObject* {
                const auto entry=std::find_if(scene.objects.begin(),scene.objects.end(),
                    [&](const SavedObject& object){return object.id==id;});
                return entry==scene.objects.end()?nullptr:&*entry;
            });
            userEditSetScale(*found,scale,centre);
        }
        if (FAILED(resolveObjectOutlines(scene))) throw E_INVALIDARG;
        return;
    }
    auto saved=objectJson(*found);
    const Json::json_pointer pointer(field->pointer);
    if (!saved.contains(pointer)) throw E_INVALIDARG;
    if (control.at("field")=="dragAllowed" && normalized==true && !found->transform.leftClickAllowed) throw E_ACCESSDENIED;
    saved[pointer]=control.at("kind")=="color"?Json(userEditColorNumber(normalized)):normalized;
    if (control.at("field")=="leftClickAllowed" && normalized==false) saved["transform"]["dragAllowed"]=false;
    if (control.at("field")=="click.path") saved["components"]["basic"]["clickAction"].erase("shellId");
    *found=jsonObject(saved);
    if (control.at("field")=="image.path") projectImageVisuals(scene);
    if (FAILED(resolveObjectOutlines(scene))) throw E_INVALIDARG;
}
Json userEditCheckedControls(const Json& input,const ProbeState& stable,bool strict,Json* diagnostics=nullptr,
    const edit_mode::InstancePolicy* policy=nullptr) {
    if (!input.is_array() || input.size()>256) throw E_INVALIDARG;
    Json accepted=Json::array();
    std::set<std::string> ids;
    for (const auto& raw:input) {
        try {
            if (!raw.is_object()) throw E_INVALIDARG;
            const auto id=raw.at("id").get<std::string>(),fieldName=raw.at("field").get<std::string>();
            const auto* field=userEditField(fieldName);
            if (!safeId(id) || !ids.insert(id).second || !field ||
                raw.at("kind")!=field->kind ||
                !raw.at("target").is_object() ||
                raw.at("target").size()!=1 || !raw.at("target").contains("objectId")) throw E_INVALIDARG;
            const auto label=raw.at("label").get<std::string>();
            const auto group=raw.value("group",std::string{});
            if (label.empty() || label.size()>256 || group.size()>256 ||
                (raw.contains("order") && !raw.at("order").is_number_integer())) throw E_INVALIDARG;
            (void)wide(label);(void)wide(group);
            Json control={{"id",id},{"field",fieldName},{"target",raw.at("target")},
                {"kind",field->kind},{"label",label},{"group",group},{"order",raw.value("order",0)}};
            if (const auto sceneOption=raw.find("sceneOption");sceneOption!=raw.end()) {
                if (!sceneOption->is_boolean()) throw E_INVALIDARG;
                if (sceneOption->get<bool>()) control["sceneOption"]=true;
            }
            for (const auto* key:{"min","max","step"}) if (raw.contains(key)) {
                if (std::string(field->kind)!="number" || !raw.at(key).is_number() ||
                    !std::isfinite(raw.at(key).get<double>())) throw E_INVALIDARG;
                control[key]=raw.at(key);
            }
            if (raw.contains("baseScale")) {
                if (fieldName!="scale" || !raw.at("baseScale").is_number() ||
                    !std::isfinite(raw.at("baseScale").get<double>()) ||
                    raw.at("baseScale").get<double>()<=0) throw E_INVALIDARG;
                control["baseScale"]=raw.at("baseScale");
            }
            if (control.contains("step") && control.at("step").get<double>()<=0) throw E_INVALIDARG;
            if (control.contains("min") && control.contains("max") &&
                control.at("min").get<double>()>control.at("max").get<double>()) throw E_INVALIDARG;
            if (std::string(field->kind)=="select") {
                if (!raw.contains("options") || !raw.at("options").is_array() ||
                    raw.at("options").empty() || raw.at("options").size()>64) throw E_INVALIDARG;
                control["options"]=raw.at("options");
                for (const auto& option:control.at("options")) {
                    if (!option.is_object() || !option.contains("value") ||
                        !option.contains("label") || !option.at("label").is_string() ||
                        option.at("label").get_ref<const std::string&>().empty() ||
                        option.at("label").get_ref<const std::string&>().size()>256) throw E_INVALIDARG;
                    (void)wide(option.at("label").get<std::string>());
                }
            }
            Json instance={{"elements",Json::object()}};
            const auto stableId=stateUnsigned(control.at("target").at("objectId"));
            instance["elements"][std::to_string(stableId)]=stableId;
            const auto value=userEditValue(stable,instance,control,policy);
            (void)userEditCanonicalValue(control,value);
            accepted.push_back(std::move(control));
        } catch (...) {
            if (strict) throw E_INVALIDARG;
            if (diagnostics) diagnostics->push_back({{"kind","safe-skip"},{"warningCode","USER_EDIT_CONTROL_SKIPPED"},
                {"message","이 에셋의 공개 옵션 한 개를 사용할 수 없어 건너뛰었습니다."},
                {"controlId",raw.is_object()?raw.value("id",std::string{}):std::string{}}});
        }
    }
    return accepted;
}
Json userEditCheckedComponentControls(const Json& input,bool strict,Json* diagnostics=nullptr) {
    asset_script::validateComponentControls(input);
    Json accepted=Json::array();
    for (const auto& raw:input) try {
        const auto* field=userEditField(raw.at("field").get<std::string>());
        const auto component=raw.at("component").get<std::string>();
        const auto fieldName=raw.at("field").get<std::string>();
        if (!field || raw.at("kind")!=field->kind ||
            !asset_script::componentAllowsField(component,fieldName)) throw E_INVALIDARG;
        Json control={{"id",raw.at("id")},{"component",raw.at("component")},
            {"field",raw.at("field")},{"kind",raw.at("kind")},
            {"label",raw.at("label")},{"group",raw.value("group",std::string{})},
            {"order",raw.value("order",0)}};
        if (std::string(field->kind)=="number") {
            for (const auto* key:{"min","max","step"}) if (raw.contains(key)) control[key]=raw.at(key);
        } else if (raw.contains("min") || raw.contains("max") || raw.contains("step")) throw E_INVALIDARG;
        if (std::string(field->kind)=="select") {
            if (!raw.contains("options") || !raw.at("options").is_array() || raw.at("options").empty() ||
                raw.at("options").size()>64) throw E_INVALIDARG;
            control["options"]=raw.at("options");
            for (const auto& option:control.at("options")) if (!option.is_object() || !option.contains("value") ||
                !option.contains("label") || !option.at("label").is_string() ||
                option.at("label").get_ref<const std::string&>().empty() ||
                option.at("label").get_ref<const std::string&>().size()>256) throw E_INVALIDARG;
        } else if (raw.contains("options")) throw E_INVALIDARG;
        accepted.push_back(std::move(control));
    } catch (...) {
        if (strict) throw E_INVALIDARG;
        if (diagnostics) diagnostics->push_back({{"kind","safe-skip"},{"warningCode","USER_EDIT_COMPONENT_CONTROL_SKIPPED"},
            {"message","이 컴포넌트 공개 옵션을 사용할 수 없어 건너뛰었습니다."},
            {"controlId",raw.is_object()?raw.value("id",std::string{}):std::string{}}});
    }
    return accepted;
}
Json componentControlForObject(const Json& control,ObjectId stableId) {
    Json result=control;
    result["id"]="cc-"+control.at("id").get<std::string>()+"-"+std::to_string(stableId);
    result["target"]={{"objectId",stableId}};
    result["componentTemplate"]=true;
    result.erase("component");
    return result;
}
bool componentControlApplies(const SavedObject& object,const Json& control) {
    if (object.custom.objectGroup && object.custom.objectGroup->fixedCells) return false;
    const auto& component=control.at("component").get_ref<const std::string&>();
    const auto descriptor=std::ranges::find_if(componentDescriptors,[&](const auto& entry) {
        return component==entry.commandKey;
    });
    if (descriptor==componentDescriptors.end() || !hasComponent(object,descriptor->type) ||
        !object.componentEnabled(descriptor->type)) return false;
    const auto& field=control.at("field").get_ref<const std::string&>();
    if (component=="item" && field.starts_with("image.") &&
        ((field!="image.path" && !hasComponent(object,ComponentType::Image)) ||
         !object.componentEnabled(ComponentType::Image))) return false;
    return !(field=="click.target" && object.basic.clickAction &&
        !object.componentEnabled(ComponentType::ClickAction));
}
Json expandedAssetUserControls(const ProbeState& stable,const Json& manifest,Json* diagnostics=nullptr,
    const std::set<ObjectId>* templateObjects=nullptr) {
    const auto& scripts=manifest.value("assetScripts",Json::array());
    const auto specialPolicy=userEditSpecialPolicy(scripts);
    Json result=userEditCheckedControls(manifest.value("userControls",Json::array()),stable,false,diagnostics,&specialPolicy);
    const auto templates=userEditCheckedComponentControls(asset_script::assetComponentControls(scripts),false,diagnostics);
    std::set<std::pair<ObjectId,std::string>> occupied;
    std::set<std::string> ids;
    for (const auto& control:result) {
        ids.insert(control.at("id").get<std::string>());
        if (control.at("target").contains("objectId"))
            occupied.emplace(stateUnsigned(control.at("target").at("objectId")),control.at("field").get<std::string>());
    }
    for (const auto& object:stable.objects) {
        if (templateObjects && !templateObjects->contains(object.id)) continue;
        for (const auto& control:templates) {
            if (!componentControlApplies(object,control)) continue;
            const auto field=control.at("field").get<std::string>();
            if (occupied.contains({object.id,field})) continue;
            auto concrete=componentControlForObject(control,object.id);
            const auto id=concrete.at("id").get<std::string>();
            if (!ids.insert(id).second) throw E_INVALIDARG;
            try {
                Json mapping={{"elements",Json::object()}};
                mapping["elements"][std::to_string(object.id)]=object.id;
                (void)userEditValue(stable,mapping,concrete,&specialPolicy);
                result.push_back(std::move(concrete));
                occupied.emplace(object.id,field);
            } catch (...) { ids.erase(id); }
        }
    }
    return result;
}
Json userEditCanonicalOverride(const Json& input,const Json& control) {
    if (!input.is_object() || input.size()>5) throw E_INVALIDARG;
    Json result=Json::object();
    for (const auto& field:input.items())
        if (field.key()!="visible" && field.key()!="label" && field.key()!="group" &&
            field.key()!="order" && field.key()!="defaultValue") throw E_INVALIDARG;
    if (input.contains("visible")) {
        if (!input.at("visible").is_boolean()) throw E_INVALIDARG;
        result["visible"]=input.at("visible");
    }
    for (const auto* key:{"label","group"}) if (input.contains(key)) {
        const auto value=input.at(key).get<std::string>();
        if ((std::string(key)=="label" && value.empty()) || value.size()>256) throw E_INVALIDARG;
        (void)wide(value);
        result[key]=value;
    }
    if (input.contains("order")) {
        if (!input.at("order").is_number_integer()) throw E_INVALIDARG;
        result["order"]=input.at("order");
    }
    if (input.contains("defaultValue")) {
        const auto& kind=control.at("kind");
        if (kind=="launchTargetFile" || kind=="imageFile" ||
            (kind=="launchTarget" && !userEditIsPortableLaunch(input.at("defaultValue")))) throw E_INVALIDARG;
        result["defaultValue"]=userEditCanonicalValue(control,input.at("defaultValue"));
    }
    return result;
}
void userEditWarning(Json* diagnostics,const char* code,const std::string& instanceId,
    const std::string& controlId,const char* message) {
    if (!diagnostics) return;
    diagnostics->push_back({{"kind","safe-skip"},{"warningCode",code},{"message",message},
        {"instanceId",instanceId},{"controlId",controlId}});
}
Json userEditStableMapping(const Json& control) {
    const auto id=stateUnsigned(control.at("target").at("objectId"));
    return Json{{"elements",Json{{std::to_string(id),id}}}};
}
void userEditRestoreBaseValues(ProbeState& stable,const Json& instance,const Json& manifest) {
    const auto controls=expandedAssetUserControls(stable,manifest);
    const auto user=instance.value("userOverrides",Json::object());
    const auto pack=instance.value("controlOverrides",Json::object());
    if (!user.is_object() || !pack.is_object()) throw E_INVALIDARG;
    const auto& baseline=instance.at("baseline");
    ImageVisualMap baselineVisuals;
    const auto& storedVisuals=baseline.value("imageVisuals",Json::object());
    if (!storedVisuals.is_object()) throw E_INVALIDARG;
    for (const auto& entry:storedVisuals.items()) {
        const auto& saved=entry.value();
        if (!saved.is_object()) throw E_INVALIDARG;
        const ImageVisualTransform visual{saved.at("offsetX").get<double>(),
            saved.at("offsetY").get<double>(),saved.at("scale").get<double>()};
        if (!visual.valid() || visual.isDefault() || !baselineVisuals.emplace(wide(entry.key()),visual).second)
            throw E_INVALIDARG;
    }
    // Older baselines kept these values on objects. Resolve the whole image
    // identity first so a default-valued duplicate cannot erase a hotbar value.
    for (const auto& object:baseline.at("objects")) {
        if (!object.contains("components") || !object.at("components").contains("basic") ||
            !object.at("components").at("basic").contains("image")) continue;
        const auto& image=object.at("components").at("basic").at("image");
        const ImageVisualTransform visual{image.value("offsetX",0.0),
            image.value("offsetY",0.0),image.value("scale",1.0)};
        if (!visual.valid()) throw E_INVALIDARG;
        if (visual.isDefault()) continue;
        const auto path=wide(image.at("path").get<std::string>());
        if (path.empty()) throw E_INVALIDARG;
        const auto key=imageVisualIdentity(path);
        const auto [found,inserted]=baselineVisuals.emplace(key,visual);
        if (!inserted && found->second!=visual) throw E_INVALIDARG;
    }
    for (const bool imagePathsFirst:{true,false}) for (const auto& control:controls) {
        const auto field=control.at("field").get<std::string>();
        if ((field=="image.path")!=imagePathsFirst) continue;
        const auto id=control.at("id").get<std::string>();
        if (!user.contains(id) && (!pack.contains(id) || !pack.at(id).is_object() || !pack.at(id).contains("defaultValue"))) continue;
        Json value;
        if (control.at("target").contains("objectId")) {
            const auto stableId=stateUnsigned(control.at("target").at("objectId"));
            const auto found=std::find_if(baseline.at("objects").begin(),baseline.at("objects").end(),
                [&](const Json& object){return stateUnsigned(object.at("id"))==stableId;});
            if (found==baseline.at("objects").end()) throw E_INVALIDARG;
            if (field=="click.target") {
                const auto original=jsonObject(*found).basic.clickAction;
                auto current=std::find_if(stable.objects.begin(),stable.objects.end(),
                    [&](const SavedObject& object){return object.id==stableId;});
                if (current==stable.objects.end()) throw E_INVALIDARG;
                if (!original || userEditUnsetLaunchTarget(*original)) current->basic.clickAction=original;
                else userEditAssignLaunch(*current,*original);
                continue;
            }
            if (field=="image.offsetX" || field=="image.offsetY" || field=="image.scale") {
                const auto original=jsonObject(*found);
                if (!original.basic.image) throw E_INVALIDARG;
                const auto visual=imageVisualFor(baselineVisuals,original.basic.image->path);
                value=field=="image.offsetX"?Json(visual.offsetX):
                    field=="image.offsetY"?Json(visual.offsetY):Json(visual.scale);
            } else if (field=="item.name" || userEditHoverField(field))
                value=userEditObjectValue(jsonObject(*found),field);
            else value=found->at(Json::json_pointer(userEditField(field)->pointer));
        }
        if (control.at("kind")=="color") value=userEditColor(value.get<std::uint32_t>());
        userEditApply(stable,userEditStableMapping(control),control,value);
    }
}
using UserEditSharedImageValues=std::map<std::pair<std::wstring,std::string>,Json>;

void userEditApplyStored(ProbeState& scene,Json& instance,const ProbeState& stable,
    const Json& manifest,const std::set<ObjectId>& galleryImageTargets,Json* diagnostics,
    UserEditSharedImageValues* deferredImageValues=nullptr) {
    const auto instanceId=instance.at("id").get<std::string>();
    const auto controls=expandedAssetUserControls(stable,manifest,diagnostics);
    const auto policy=userEditSpecialPolicy(manifest.at("assetScripts"),&instance.at("elements"));
    const auto rawPack=instance.value("controlOverrides",Json::object());
    auto user=instance.value("userOverrides",Json::object());
    Json pack=Json::object();
    if (!rawPack.is_object() || !user.is_object()) throw E_INVALIDARG;
    const auto galleryOwnsImagePath=[&](const Json& control) {
        return !galleryImageTargets.empty() && control.at("field")=="image.path" &&
            galleryImageTargets.contains(userEditObject(scene,instance,control)->id);
    };
    using ImageFieldKey=std::pair<std::wstring,std::string>;
    const auto imageFieldKey=[&](const Json& control)->std::optional<ImageFieldKey> {
        const auto field=control.at("field").get<std::string>();
        if (field!="image.offsetX" && field!="image.offsetY" && field!="image.scale") return {};
        const auto* object=userEditObject(scene,instance,control);
        if (!object->basic.image || object->basic.image->path.empty()) throw E_INVALIDARG;
        return ImageFieldKey{imageVisualIdentity(object->basic.image->path),field};
    };
    UserEditSharedImageValues packImageValues,userImageValues;
    Json retainedUser=Json::object();
    bool migratedUserLaunch=false;
    for (const auto& entry:rawPack.items()) {
        const auto found=std::find_if(controls.begin(),controls.end(),
            [&](const Json& control){return control.at("id")==entry.key();});
        if (found==controls.end()) {
            userEditWarning(diagnostics,"USER_EDIT_PACK_CONTROL_SKIPPED",instanceId,entry.key(),
                "프리셋의 공개 옵션이 에셋에 없어 건너뛰었습니다.");
            continue;
        }
        try {
            auto normalized=userEditCanonicalOverride(entry.value(),*found);
            if (normalized.contains("defaultValue") && !galleryOwnsImagePath(*found)) {
                normalized["defaultValue"]=userEditStoredLaunchValue(scene,instance,*found,normalized.at("defaultValue"),&policy);
                const auto imageField=imageFieldKey(*found);
                if (imageField) {
                    const auto previous=packImageValues.find(*imageField);
                    if (previous!=packImageValues.end() && previous->second!=normalized.at("defaultValue")) throw E_INVALIDARG;
                }
                auto candidate=scene;
                userEditApply(candidate,instance,*found,normalized.at("defaultValue"),&policy);
                if (!deferredImageValues && FAILED(prepareSceneCandidate(candidate))) throw E_INVALIDARG;
                scene=std::move(candidate);
                if (imageField) packImageValues.insert_or_assign(*imageField,normalized.at("defaultValue"));
            }
            pack[entry.key()]=std::move(normalized);
        } catch (...) {
            userEditWarning(diagnostics,"USER_EDIT_PACK_CONTROL_SKIPPED",instanceId,entry.key(),
                "프리셋의 편집 기본값을 적용할 수 없어 건너뛰었습니다.");
        }
    }
    instance["controlOverrides"]=std::move(pack);
    // Resolve image resources before their shared adjustment controls, even
    // when stable control IDs sort in the opposite order.
    for (const bool imagePathsFirst:{true,false}) for (auto& entry:user.items()) {
        const auto found=std::find_if(controls.begin(),controls.end(),
            [&](const Json& control){return control.at("id")==entry.key();});
        if (found==controls.end()) {
            if (!imagePathsFirst) userEditWarning(diagnostics,"USER_EDIT_VALUE_SKIPPED",instanceId,entry.key(),
                "저장된 개인 설정이 현재 에셋에 없어 보관만 했습니다.");
            continue;
        }
        if ((found->at("field")=="image.path")!=imagePathsFirst) continue;
        try {
            if (galleryOwnsImagePath(*found)) {
                if (deferredImageValues) retainedUser[entry.key()]=entry.value();
                continue;
            }
            const auto imageField=imageFieldKey(*found);
            const auto canonical=imageField?userEditCanonicalValue(*found,entry.value()):Json();
            if (imageField) {
                const auto previous=userImageValues.find(*imageField);
                if (previous!=userImageValues.end() && previous->second!=canonical) throw E_INVALIDARG;
            }
            auto candidate=scene;
            auto effective=userEditStoredLaunchValue(scene,instance,*found,entry.value(),&policy);
            userEditApply(candidate,instance,*found,effective,&policy);
            if (!deferredImageValues && FAILED(prepareSceneCandidate(candidate))) throw E_INVALIDARG;
            scene=std::move(candidate);
            if (imageField) userImageValues.insert_or_assign(*imageField,canonical);
            if (effective!=entry.value()) {entry.value()=std::move(effective);migratedUserLaunch=true;}
            if (deferredImageValues) retainedUser[entry.key()]=entry.value();
        } catch (...) {
            userEditWarning(diagnostics,"USER_EDIT_VALUE_SKIPPED",instanceId,entry.key(),
                "저장된 개인 설정이 현재 에셋과 맞지 않아 보관만 했습니다.");
        }
    }
    if (deferredImageValues) {
        instance["userOverrides"]=std::move(retainedUser);
        for (const auto& [key,value]:userImageValues) packImageValues.insert_or_assign(key,value);
        *deferredImageValues=std::move(packImageValues);
    } else if (migratedUserLaunch) instance["userOverrides"]=std::move(user);
}

// One native presentation adapter serves both the per-script Studio panel and
// the user application's controls. Authored targets never escape in this view.
std::optional<Json> userEditResolvedControl(const ProbeState& scene,const Json& instance,
    const Json& control,bool packAuthoring,bool displayOverrides=true,
    const edit_mode::InstancePolicy* policy=nullptr,const Json* legacyLaunchInstance=nullptr) {
    const auto id=control.at("id").get<std::string>();
    Json shown=control;
    const auto overrides=instance.value("controlOverrides",Json::object());
    if (displayOverrides && overrides.contains(id)) {
        const auto display=userEditCanonicalOverride(overrides.at(id),control);
        if (!display.value("visible",true)) return {};
        for (const auto* key:{"label","group","order"}) if (display.contains(key)) shown[key]=display.at(key);
    }
    shown["value"]=userEditValue(scene,instance,control,policy,legacyLaunchInstance);
    const auto& kind=control.at("kind");
    if (packAuthoring && kind=="launchTarget") shown["portableLaunchOnly"]=true;
    else if (packAuthoring && (kind=="imageFile" || kind=="launchTargetFile")) {
        shown["disabled"]=true;
        shown["reason"]="프리셋의 초기값에는 파일 경로를 저장할 수 없습니다. 에셋 또는 사용자 앱에서 변경하세요.";
    }
    shown.erase("target");shown.erase("field");
    return shown;
}

Json userEditObjectValue(const SavedObject& object,const std::string& field) {
    if (userEditHoverField(field)) return userEditHoverValue(object,field);
    if (field=="name") return narrow(object.name);
    if (field=="item.name" && object.custom.item) return narrow(object.custom.item->name);
    if (field=="active") return object.transform.active;
    if (field=="scale") return object.transform.scale;
    if (field=="leftClickAllowed") return object.transform.leftClickAllowed;
    if (field=="dragAllowed") return object.transform.dragAllowed;
    if (field=="rightClickAllowed") return object.transform.rightClickAllowed;
    if (field=="dragEnabled") return object.transform.dragEnabled;
    if (field=="dragSnapAlways") return object.transform.dragSnapAlways;
    if (field=="updateMs") return object.transform.updateMs;
    if (field=="text.content" && object.basic.text) return narrow(object.basic.text->content);
    if (field=="text.color" && object.basic.text) return userEditColor(object.basic.text->color);
    if (field=="text.opacity" && object.basic.text) return object.basic.text->opacity;
    if (field=="text.fontSize" && object.basic.text) return object.basic.text->fontSize;
    if (field=="image.path" && object.basic.image) return narrow(object.basic.image->path);
    if (field=="image.playback" && object.basic.image && object.basic.image->animationSpeed) return *object.basic.image->animationSpeed;
    if (field=="image.filter" && object.basic.image) return object.basic.image->filterMode==ImageFilterMode::Nearest?"nearest":"smooth";
    if (field=="image.offsetX" && object.basic.image) return object.basic.image->offsetX;
    if (field=="image.offsetY" && object.basic.image) return object.basic.image->offsetY;
    if (field=="image.scale" && object.basic.image) return object.basic.image->scale;
    if (field=="click.path" && object.basic.clickAction) return narrow(object.basic.clickAction->path);
    if (field=="click.target" && object.basic.clickAction) {
        if (userEditUnsetLaunchTarget(*object.basic.clickAction)) return nullptr;
        if (object.basic.clickAction->type==LaunchType::DetailScene)
            return detail_scene::launchValue(object.basic.clickAction->path);
        return externalLaunchTargetValue(*object.basic.clickAction);
    }
    if (field=="click.confirm" && object.basic.clickAction) return object.basic.clickAction->confirmBeforeRun;
    if (field=="rectangle.color" && object.basic.rectangle) return userEditColor(object.basic.rectangle->color);
    if (field=="rectangle.opacity" && object.basic.rectangle) return object.basic.rectangle->opacity;
    if (field=="outline.color" && object.basic.outline) return userEditColor(object.basic.outline->options.value.color);
    if (field=="outline.width" && object.basic.outline) return object.basic.outline->options.value.width;
    if (field=="clockText.use24Hour" && object.custom.clockText) return object.custom.clockText->use24Hour;
    if (field=="clockText.showAmPm" && object.custom.clockText) return object.custom.clockText->showAmPm;
    if (field=="slotPresentation.sourceEnabled" && object.custom.slotPresentation) return object.custom.slotPresentation->sourceEnabled;
    if (field=="indicatorBar.manualPercent" && object.custom.indicatorBar) return object.custom.indicatorBar->manualPercent;
    throw E_INVALIDARG;
}

void userEditPatchObject(SavedObject& object,const UserEditBinding& binding,const Json& value,
    Point scaleCentre,bool applyingStoredValue=false) {
    const auto& field=binding.field;
    // Image adjustment is owned by ProbeState.imageVisuals, never this object.
    if (field=="image.offsetX" || field=="image.offsetY" || field=="image.scale") throw E_INVALIDARG;
    // Verify the component is still present before writing it. Only the named
    // field changes; no object JSON roundtrip can reset unrelated derived data.
    const bool createImage=binding.declaration.value("componentTemplate",false) && field=="image.path" &&
        object.custom.item && !object.basic.image;
    if (!(binding.declaration.value("componentTemplate",false) && field=="click.target" && !object.basic.clickAction) &&
        !createImage)
        (void)userEditObjectValue(object,field);
    if (field=="name") object.name=wide(value.get<std::string>());
    else if (field=="item.name") object.custom.item->name=wide(value.get<std::string>());
    else if (userEditHoverField(field)) userEditPatchHover(object,field,value);
    else if (field=="active") object.transform.active=value.get<bool>();
    else if (field=="scale") userEditSetScale(object,value.get<double>(),scaleCentre);
    else if (field=="leftClickAllowed") {object.transform.leftClickAllowed=value.get<bool>();if (!object.transform.leftClickAllowed) object.transform.dragAllowed=false;}
    else if (field=="dragAllowed") {if (value.get<bool>() && !object.transform.leftClickAllowed) throw E_ACCESSDENIED;object.transform.dragAllowed=value.get<bool>();}
    else if (field=="rightClickAllowed") object.transform.rightClickAllowed=value.get<bool>();
    else if (field=="dragEnabled") object.transform.dragEnabled=value.get<bool>();
    else if (field=="dragSnapAlways") object.transform.dragSnapAlways=value.get<bool>();
    else if (field=="updateMs") object.transform.updateMs=value.get<std::int32_t>();
    else if (field=="text.content") object.basic.text->content=wide(value.get<std::string>());
    else if (field=="text.color") object.basic.text->color=userEditColorNumber(value);
    else if (field=="text.opacity") object.basic.text->opacity=value.get<double>();
    else if (field=="text.fontSize") object.basic.text->fontSize=value.get<double>();
    else if (field=="image.path") {
        const auto path=wide(value.get<std::string>());
        if (createImage) {
            if (path.empty()) throw E_INVALIDARG;
            object.basic.image=SavedImage{{},object.transform.width,object.transform.height,{}};
            object.disabledComponents.erase(ComponentType::Image);
        }
        object.basic.image->path=path;
    }
    else if (field=="image.playback") object.basic.image->animationSpeed=value.get<double>();
    else if (field=="image.filter") {
        if (value!="nearest" && value!="smooth") throw E_INVALIDARG;
        object.basic.image->filterMode=value=="nearest"?ImageFilterMode::Nearest:ImageFilterMode::Smooth;
    }
    else if (field=="click.path") {
        auto& action=*object.basic.clickAction;
        if (action.type!=LaunchType::File && action.type!=LaunchType::Folder && action.type!=LaunchType::Application) throw E_INVALIDARG;
        action.path=wide(value.get<std::string>()); action.shellId.clear();
    }
    else if (field=="click.confirm") object.basic.clickAction->confirmBeforeRun=value.get<bool>();
    else if (field=="click.target") {
        if (object.basic.clickAction && isObjectAction(*object.basic.clickAction)) throw E_INVALIDARG;
        auto action=externalLaunchTargetAction(value);
        if (object.basic.clickAction) action.confirmBeforeRun=object.basic.clickAction->confirmBeforeRun;
        object.basic.clickAction=std::move(action);
    }
    else if (field=="rectangle.color") object.basic.rectangle->color=userEditColorNumber(value);
    else if (field=="rectangle.opacity") object.basic.rectangle->opacity=value.get<double>();
    else if (field=="outline.color") object.basic.outline->options.value.color=userEditColorNumber(value);
    else if (field=="outline.width") {
        const auto width=value.get<double>();
        if (!applyingStoredValue && !validOutlineWidthInput(width)) throw E_INVALIDARG;
        object.basic.outline->options.value.width=width;
    }
    else if (field=="clockText.use24Hour") object.custom.clockText->use24Hour=value.get<bool>();
    else if (field=="clockText.showAmPm") object.custom.clockText->showAmPm=value.get<bool>();
    else if (field=="slotPresentation.sourceEnabled") {
        if (value.get<bool>() && !binding.sourceCanEnable) throw E_INVALIDARG;
        object.custom.slotPresentation->sourceEnabled=value.get<bool>();
    }
    else if (field=="indicatorBar.manualPercent") object.custom.indicatorBar->manualPercent=value.get<double>();
    else throw E_INVALIDARG;
    if (object.name.size()>stateLimits::stringUnits || !validTransform(object.transform) || !validUpdateMsCombination(object) ||
        (object.basic.text && !object.basic.text->valid()) ||
        (object.basic.rectangle && !object.basic.rectangle->valid()) ||
        (object.custom.item && !object.custom.item->valid()) ||
        (object.basic.hoverFeedback && !object.basic.hoverFeedback->valid()) ||
        (object.basic.clickAction && !validClickAction(*object.basic.clickAction)) ||
        (object.custom.indicatorBar && !object.custom.indicatorBar->valid())) throw E_INVALIDARG;
    if (object.basic.image) {
        const auto& image=*object.basic.image;
        if (image.path.size()>stateLimits::stringUnits ||
            !validImageVisualTransform(image.offsetX,image.offsetY,image.scale) ||
            (image.animationSpeed && !Playback::validSpeed(*image.animationSpeed))) throw E_INVALIDARG;
    }
    if (object.basic.outline) {
        if (!object.basic.outline->options.value.valid()) throw E_INVALIDARG;
        object.basic.outline->resolved=object.basic.outline->options.value;
    }
}
