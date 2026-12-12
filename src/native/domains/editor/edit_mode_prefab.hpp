#pragma once

#include "native/domains/assets/asset_gallery_defaults.hpp"
#include "native/domains/scene/detail_scene_launch.hpp"
#include "edit_mode_source.hpp"
#include "native/gallery_scene.hpp"
#include "native/hover_feedback_json.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/resource_data_codec.hpp"
#include "user_edit_bindings.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace hud::edit_mode {
using Json=nlohmann::json;

enum class MenuAction { Add, Copy, Paste, Duplicate, Remove, Separator, Order, GroupEdit, DragEnabled, EditMode,
    SpecialAction, ConvertPrefab, Cut, SaveToObjectLibrary, AddFromObjectLibrary };
enum class PrefabComponent { Image, Outline, EditExposure, HoverFeedback, Item, Slot, Text, Rectangle, ClockText, ObjectGroup };

struct LocalizedName {
    std::wstring korean,english;
    const std::wstring& text(bool useEnglish) const { return useEnglish?english:korean; }
};
struct SpecialAction {
    std::string id;
    LocalizedName name;
    ObjectId targetObjectId{};
    ObjectActionMode mode{ObjectActionMode::Enable};
    std::vector<ObjectId> menuObjects;
    bool launchTarget{};
};
struct PrefabImage {
    std::string path;
    double width{},height{},scale{1};
    std::optional<ImageShadow> shadow;
};
struct SlotPrefabAppearance {
    HoverFeedbackComponent feedback;
    ObjectId hoverReceiver{};
    std::vector<ObjectId> authoredSlots;
};
struct ObjectGroupPrefab {
    std::vector<std::string> prefabs;
    std::string defaultPrefab;
};
struct PrefabDefinition {
    std::string id;
    LocalizedName name;
    std::vector<PrefabComponent> components;
    std::optional<PrefabImage> image;
    bool editAttachedItemThroughSlot{};
    std::string replacesPrefab;
    std::optional<SlotPrefabAppearance> slotAppearance;
    std::optional<ObjectGroupPrefab> objectGroup;
    std::vector<ObjectId> authoredSlots;
    std::string defaultSlotItemPrefab;
    std::optional<LocalizedName> itemName;

    const std::vector<ObjectId>& authoredSlotIds() const {
        return slotAppearance?slotAppearance->authoredSlots:authoredSlots;
    }
};
inline constexpr std::string_view launchPrefabId="general-object";

inline bool usesSharedSlotItemPrefab(const Json& menu) {
    return std::ranges::any_of(menu.at("prefabs"),[](const auto& prefab) {
        const auto item=prefab.find("defaultSlotItemPrefab");
        return item!=prefab.end() && item->is_string() && item->template get_ref<const std::string&>()==launchPrefabId;
    });
}

struct Declaration {
    std::vector<MenuAction> emptyMenu,objectMenu;
    std::vector<ObjectId> anchors;
    std::vector<PrefabDefinition> prefabs;
    std::string slotItemPrefabId;
    std::vector<SpecialAction> specialActions;
    std::optional<ItemTooltipTargets> desktopItemTooltip,detailSceneItemTooltip;

    bool isCreationItemPrefab(std::string_view id) const {
        return id==slotItemPrefabId || (id!=launchPrefabId && std::ranges::any_of(prefabs,[&](const auto& prefab) {
            return prefab.defaultSlotItemPrefab==id;
        }));
    }
};

inline bool menuCreationPrefab(const Declaration& declaration,const PrefabDefinition& prefab) {
    return !declaration.isCreationItemPrefab(prefab.id) &&
        std::ranges::none_of(declaration.prefabs,[&](const auto& entry){return entry.replacesPrefab==prefab.id;});
}

inline std::vector<const PrefabDefinition*> menuCreationFamily(const Declaration& declaration,const PrefabDefinition& recipe) {
    std::set<std::string_view> related{recipe.id};
    const std::string_view family=recipe.replacesPrefab.empty()?recipe.id:recipe.replacesPrefab;
    for (const auto& prefab:declaration.prefabs) if (prefab.objectGroup && (prefab.id==recipe.id ||
        std::ranges::find(prefab.objectGroup->prefabs,family)!=prefab.objectGroup->prefabs.end()))
        related.insert(prefab.objectGroup->prefabs.begin(),prefab.objectGroup->prefabs.end());
    std::vector<const PrefabDefinition*> result;
    for (const auto& prefab:declaration.prefabs) if (related.contains(prefab.id) ||
        (!prefab.replacesPrefab.empty() && related.contains(prefab.replacesPrefab))) result.push_back(&prefab);
    return result;
}

struct MenuPrefabDependencies {
    std::vector<ObjectId> requiredObjects;
    bool usesItemTooltip{};
    bool operator==(const MenuPrefabDependencies&) const = default;
};

inline const PrefabDefinition* standaloneLaunchRecipe(const Declaration& declaration) {
    const auto& recipes=declaration.prefabs;
    auto recipe=std::ranges::find(recipes,launchPrefabId,&PrefabDefinition::replacesPrefab);
    if (recipe==recipes.end()) recipe=std::ranges::find(recipes,launchPrefabId,&PrefabDefinition::id);
    if (recipe==recipes.end() || declaration.isCreationItemPrefab(recipe->id) ||
        std::ranges::find(recipe->components,PrefabComponent::Item)==recipe->components.end() ||
        std::ranges::find(recipe->components,PrefabComponent::Slot)!=recipe->components.end()) return nullptr;
    return &*recipe;
}
struct PreparedSlotItem {
    std::string prefabId;
    SavedObject object;
};
struct PublicObjectCopy {
    std::vector<PrefabComponent> components;
    std::optional<SavedImage> defaultImage;
    std::optional<OutlineComponent> defaultOutline;
    std::optional<HoverFeedbackComponent> defaultHoverFeedback;
    std::optional<ItemTooltipOptions> defaultTooltip;
    std::optional<ItemTooltipTargets> tooltip; // Stable IDs from the verified asset definition.
};
using DetailTooltips=std::map<ObjectId,ItemTooltipTargets>;
struct InstancePolicy {
    std::string assetId;
    unsigned revision{};
    Declaration declaration;
    std::set<ObjectId> anchors;
    std::map<std::string,std::wstring> managedImagePaths;
    std::map<std::string,std::wstring> refreshedImagePaths;
    std::map<std::pair<unsigned,std::string>,PublicObjectCopy> publicCopies;
    std::map<std::string,std::string,std::less<>> authoredPrefabs;
    std::map<ObjectId,ObjectId> runtimeObjects;
    DetailTooltips detailTooltips;
    std::map<std::string,MenuPrefabDependencies,std::less<>> menuPrefabDependencies;
    std::string creationScript;
    std::string slotItemPrefabId;
    std::shared_ptr<const asset_gallery::Defaults> galleryDefaults;

    void addPlacementOwners(std::map<ObjectId,std::string>& owners,const std::string& instance) const {
        for (const auto& [_,runtime]:runtimeObjects) owners.emplace(runtime,instance);
        for (const auto& [_,targets]:detailTooltips) {
            owners.emplace(targets.display,instance);
            owners.emplace(targets.text,instance);
        }
    }

    const std::wstring* managedImagePath(const PrefabDefinition& prefab) const {
        if (!prefab.image) return nullptr;
        if (const auto current=refreshedImagePaths.find(prefab.id);current!=refreshedImagePaths.end()) return &current->second;
        const auto found=managedImagePaths.find(prefab.image->path);
        return found!=managedImagePaths.end() && !found->second.empty()?&found->second:nullptr;
    }

    const PublicObjectCopy* publicCopy(const PrefabSource& source) const {
        if (source.assetId!=assetId) return nullptr;
        const auto found=publicCopies.find({source.revision,source.prefabId});
        return found!=publicCopies.end()?&found->second:nullptr;
    }
    std::string_view prefabFor(std::string_view source) const {
        const auto found=authoredPrefabs.find(source);
        return found==authoredPrefabs.end()?source:std::string_view(found->second);
    }
    std::string_view prefabPresentationFor(std::string_view source) const {
        const auto id=prefabFor(source);
        const auto recipe=std::ranges::find(declaration.prefabs,id,&PrefabDefinition::id);
        return recipe==declaration.prefabs.end() || recipe->replacesPrefab.empty()?id:
            std::string_view(recipe->replacesPrefab);
    }
};

inline const SpecialAction* findSpecialLaunchAction(const InstancePolicy& policy,std::string_view id) {
    const auto found=std::ranges::find(policy.declaration.specialActions,id,&SpecialAction::id);
    return found!=policy.declaration.specialActions.end() && found->launchTarget?&*found:nullptr;
}
inline std::optional<ObjectActionTarget> resolveSpecialAction(const InstancePolicy& policy,const SpecialAction& action) {
    const auto target=policy.runtimeObjects.find(action.targetObjectId);
    if (target==policy.runtimeObjects.end()) return {};
    return ObjectActionTarget{target->second,action.mode};
}
inline bool specialActionMenuSource(const InstancePolicy& policy,const SpecialAction& action,ObjectId surface) {
    return std::ranges::any_of(action.menuObjects,[&](ObjectId stable) {
        const auto source=policy.runtimeObjects.find(stable);
        return source!=policy.runtimeObjects.end() && source->second==surface;
    });
}

template<class Resolve>
std::optional<ItemTooltipTargets> resolveItemTooltipTargets(const ItemTooltipTargets& stable,Resolve&& resolve) {
    const auto display=resolve(stable.display),text=resolve(stable.text);
    if (!display || !text) return {};
    return ItemTooltipTargets{display,text};
}

namespace detail {
inline bool validId(std::string_view value) {
    return !value.empty() && value.size()<=128 && std::all_of(value.begin(),value.end(),[](unsigned char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_';
    });
}
inline bool validSpecialActionId(std::string_view value) {
    if (value.empty() || value.size()>128 || value.front()=='.' || value.back()=='.' ||
        value.find("..")!=value.npos) return false;
    return std::ranges::all_of(value,[](unsigned char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
            c=='-' || c=='_' || c=='.';
    });
}
inline bool validSource(const PrefabSource& source) {
    return validId(source.assetId) && source.revision>0 && source.revision<=stateLimits::revisions &&
        validId(source.prefabId);
}
inline bool imageKey(std::string_view value) {
    return value.size()==64 && std::all_of(value.begin(),value.end(),[](unsigned char c) {
        return (c>='0' && c<='9') || (c>='a' && c<='f');
    });
}
inline bool packageImagePath(std::string_view value) {
    constexpr std::string_view prefix="resources/",suffix=".whasset";
    return value.starts_with(prefix) && value.ends_with(suffix) &&
        value.size()==prefix.size()+64+suffix.size() && imageKey(value.substr(prefix.size(),64));
}
inline std::wstring decodeText(std::string_view text,std::size_t unitLimit) {
    if (text.empty() || text.size()>unitLimit*3 || text.find('\0')!=text.npos) throw E_INVALIDARG;
    const auto count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0);
    if (count<=0 || static_cast<std::size_t>(count)>unitLimit) throw E_INVALIDARG;
    std::wstring wide(static_cast<std::size_t>(count),L'\0');
    if (MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),wide.data(),count)!=count)
        throw E_INVALIDARG;
    return wide;
}
inline std::wstring localizedName(const Json& value) {
    auto name=decodeText(value.get_ref<const std::string&>(),256);
    if (!validTextString(name)) throw E_INVALIDARG;
    return name;
}
inline LocalizedName parseLocalizedName(const Json& value) {
    if (!value.is_object() || value.size()!=2 || !value.contains("ko-KR") || !value.contains("en-US"))
        throw E_INVALIDARG;
    return {localizedName(value.at("ko-KR")),localizedName(value.at("en-US"))};
}
inline ObjectId positiveObjectId(const Json& value) {
    if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>()<=0))
        throw E_INVALIDARG;
    const auto id=value.get<ObjectId>();
    if (!id || id>=UINT64_MAX-1) throw E_INVALIDARG;
    return id;
}
inline std::vector<SpecialAction> parseSpecialActions(const Json& value) {
    if (!value.is_array() || value.size()>256) throw E_INVALIDARG;
    std::vector<SpecialAction> actions;
    std::set<std::string> ids;
    std::set<std::pair<ObjectId,ObjectActionMode>> launchTargets;
    for (const auto& item:value) {
        if (!item.is_object() || item.size()!=6) throw E_INVALIDARG;
        SpecialAction action;
        action.id=item.at("id").get<std::string>();
        if (!validSpecialActionId(action.id) || !ids.insert(action.id).second) throw E_INVALIDARG;
        action.name=parseLocalizedName(item.at("name"));
        if (action.name.korean.find_first_of(L"\t\r\n")!=std::wstring::npos ||
            action.name.english.find_first_of(L"\t\r\n")!=std::wstring::npos) throw E_INVALIDARG;
        action.targetObjectId=positiveObjectId(item.at("targetObjectId"));
        const auto& mode=item.at("mode");
        if (mode=="enable") action.mode=ObjectActionMode::Enable;
        else if (mode=="disable") action.mode=ObjectActionMode::Disable;
        else throw E_INVALIDARG;
        action.launchTarget=item.at("launchTarget").get<bool>();
        if (action.launchTarget && !launchTargets.emplace(action.targetObjectId,action.mode).second) throw E_INVALIDARG;
        const auto& menuObjects=item.at("menuObjects");
        if (!menuObjects.is_array() || menuObjects.size()>stateLimits::objects ||
            (menuObjects.empty() && !action.launchTarget)) throw E_INVALIDARG;
        std::set<ObjectId> sources;
        for (const auto& source:menuObjects) {
            const auto id=positiveObjectId(source);
            if (!sources.insert(id).second) throw E_INVALIDARG;
            action.menuObjects.push_back(id);
        }
        actions.push_back(std::move(action));
    }
    return actions;
}
inline double number(const Json& value) {
    if (!value.is_number()) throw E_INVALIDARG;
    const auto parsed=value.get<double>();
    if (!std::isfinite(parsed)) throw E_INVALIDARG;
    return parsed;
}
inline double positive(const Json& value) {
    const auto parsed=number(value);
    if (parsed<=0) throw E_INVALIDARG;
    return parsed;
}
inline constexpr std::pair<std::string_view,MenuAction> menuActions[]{
    {"add",MenuAction::Add},{"copy",MenuAction::Copy},{"paste",MenuAction::Paste},
    {"duplicate",MenuAction::Duplicate},{"delete",MenuAction::Remove},{"separator",MenuAction::Separator},
    {"order",MenuAction::Order},{"lock",MenuAction::DragEnabled},{"drag-enabled",MenuAction::DragEnabled},
    {"edit-mode",MenuAction::EditMode}
};
inline constexpr std::pair<std::string_view,PrefabComponent> prefabComponents[]{
    {"image",PrefabComponent::Image},{"outline",PrefabComponent::Outline},
    {"edit-exposure",PrefabComponent::EditExposure},{"hover-feedback",PrefabComponent::HoverFeedback},
    {"item",PrefabComponent::Item},{"slot",PrefabComponent::Slot},{"text",PrefabComponent::Text},
    {"rectangle",PrefabComponent::Rectangle},{"clock-text",PrefabComponent::ClockText},
    {"object-group",PrefabComponent::ObjectGroup}
};
template<class Enum,std::size_t Size>
Enum namedValue(const Json& value,const std::pair<std::string_view,Enum> (&names)[Size]) {
    const auto& name=value.get_ref<const std::string&>();
    for (const auto& [key,id]:names) if (name==key) return id;
    throw E_INVALIDARG;
}
inline bool emptyMenuAction(MenuAction action) {
    return action==MenuAction::Add || action==MenuAction::Paste || action==MenuAction::Separator ||
        action==MenuAction::EditMode;
}
inline std::vector<MenuAction> parseMenu(const Json& value,bool emptyMenu) {
    if (!value.is_array() || value.size()>2*std::size(menuActions)) throw E_INVALIDARG;
    std::vector<MenuAction> result;
    std::set<MenuAction> unique;
    for (const auto& item:value) {
        const auto action=namedValue(item,menuActions);
        if (emptyMenu && !emptyMenuAction(action)) throw E_INVALIDARG;
        if (action==MenuAction::Separator) {
            if (result.empty() || result.back()==MenuAction::Separator) throw E_INVALIDARG;
        } else if (!unique.insert(action).second) throw E_INVALIDARG;
        result.push_back(action);
    }
    if (!result.empty() && result.back()==MenuAction::Separator) throw E_INVALIDARG;
    return result;
}
inline ObjectGroupPrefab parseObjectGroupPrefab(const Json& value) {
    if (!value.is_object() || value.size()!=2) throw E_INVALIDARG;
    const auto& members=value.at("prefabs");
    if (!members.is_array() || members.size()!=3) throw E_INVALIDARG;
    ObjectGroupPrefab recipe;
    recipe.defaultPrefab=value.at("defaultPrefab").get<std::string>();
    std::set<std::string_view> supported{"image-object","general-object","bubble-slot"};
    for (const auto& member:members) {
        const auto& id=member.get_ref<const std::string&>();
        if (!supported.erase(id)) throw E_INVALIDARG;
        recipe.prefabs.push_back(id);
    }
    if (std::ranges::find(recipe.prefabs,recipe.defaultPrefab)==recipe.prefabs.end()) throw E_INVALIDARG;
    return recipe;
}
inline PrefabDefinition parsePrefab(const Json& value) {
    if (!value.is_object() || !value.contains("id") || !value.contains("name") || !value.contains("components") ||
        value.size()!=3u+static_cast<unsigned>(value.contains("image"))+
            static_cast<unsigned>(value.contains("editAttachedItemThroughSlot"))+
            static_cast<unsigned>(value.contains("replacesPrefab"))+
            static_cast<unsigned>(value.contains("slotAppearance"))+
            static_cast<unsigned>(value.contains("authoredSlots"))+
            static_cast<unsigned>(value.contains("defaultSlotItemPrefab"))+
            static_cast<unsigned>(value.contains("itemName"))+
            static_cast<unsigned>(value.contains("objectGroup"))) throw E_INVALIDARG;
    PrefabDefinition result;
    result.id=value.at("id").get<std::string>();
    const auto& components=value.at("components");
    if (!validId(result.id) || !components.is_array() || components.size()>std::size(prefabComponents)) throw E_INVALIDARG;
    result.name=parseLocalizedName(value.at("name"));
    std::set<PrefabComponent> unique;
    for (const auto& component:components) {
        const auto type=namedValue(component,prefabComponents);
        if (!unique.insert(type).second) throw E_INVALIDARG;
        result.components.push_back(type);
    }
    if (!unique.contains(PrefabComponent::EditExposure) ||
        unique.contains(PrefabComponent::Image)!=value.contains("image") ||
        unique.contains(PrefabComponent::ObjectGroup)!=value.contains("objectGroup") ||
        (result.id=="object-group")!=value.contains("objectGroup")) throw E_INVALIDARG;
    result.editAttachedItemThroughSlot=value.value("editAttachedItemThroughSlot",false);
    result.replacesPrefab=value.value("replacesPrefab",std::string{});
    if (const auto child=value.find("defaultSlotItemPrefab");child!=value.end()) {
        result.defaultSlotItemPrefab=child->get<std::string>();
        if (!result.editAttachedItemThroughSlot || !validId(result.defaultSlotItemPrefab)) throw E_INVALIDARG;
    }
    if (const auto name=value.find("itemName");name!=value.end()) {
        if (!unique.contains(PrefabComponent::Item)) throw E_INVALIDARG;
        result.itemName=parseLocalizedName(*name);
    }
    if ((result.editAttachedItemThroughSlot && !unique.contains(PrefabComponent::Slot)) ||
        (value.contains("replacesPrefab") && (!validId(result.replacesPrefab) || result.replacesPrefab==result.id)))
        throw E_INVALIDARG;
    if (const auto slots=value.find("authoredSlots");slots!=value.end()) {
        if (!result.editAttachedItemThroughSlot || value.contains("slotAppearance") ||
            !slots->is_array() || slots->size()>stateLimits::objects) throw E_INVALIDARG;
        for (const auto& slot:*slots) result.authoredSlots.push_back(positiveObjectId(slot));
    }
    if (value.contains("image")) {
        const auto& image=value.at("image");
        if (!image.is_object() || !image.contains("path") || !image.contains("width") || !image.contains("height") ||
            image.size()!=3u+static_cast<unsigned>(image.contains("scale"))+
                static_cast<unsigned>(image.contains("shadow"))) throw E_INVALIDARG;
        const auto path=image.at("path").get<std::string>();
        if (!packageImagePath(path)) throw E_INVALIDARG;
        result.image=PrefabImage{path,positive(image.at("width")),positive(image.at("height")),
            image.contains("scale")?positive(image.at("scale")):1.0,{}};
        if (const auto shadow=image.find("shadow");shadow!=image.end())
            result.image->shadow=resource_data::readShadow(*shadow);
    }
    if (const auto style=value.find("slotAppearance");style!=value.end()) {
        if (!unique.contains(PrefabComponent::Slot) || !unique.contains(PrefabComponent::HoverFeedback) ||
            !result.image || !result.editAttachedItemThroughSlot || !style->is_object() || style->size()!=3)
            throw E_INVALIDARG;
        auto& appearance=result.slotAppearance.emplace();
        appearance.feedback=readHoverFeedbackJson(style->at("hoverFeedback"));
        appearance.hoverReceiver=stateUnsigned(style->at("hoverReceiver"));
        const auto& slots=style->at("authoredSlots");
        if (!appearance.hoverReceiver || appearance.hoverReceiver>=UINT64_MAX-1 ||
            !slots.is_array() || slots.size()>stateLimits::objects) throw E_INVALIDARG;
        std::set<ObjectId> ids;
        for (const auto& slot:slots) {
            const auto id=stateUnsigned(slot);
            if (!id || id>=UINT64_MAX-1 || id==appearance.hoverReceiver || !ids.insert(id).second) throw E_INVALIDARG;
            appearance.authoredSlots.push_back(id);
        }
    }
    if (const auto group=value.find("objectGroup");group!=value.end()) {
        if (result.id!="object-group" || unique.size()!=2 || result.editAttachedItemThroughSlot ||
            !result.replacesPrefab.empty()) throw E_INVALIDARG;
        result.objectGroup=parseObjectGroupPrefab(*group);
    }
    return result;
}
inline void addComponent(SavedObject& object,PrefabComponent component) {
    switch (component) {
    case PrefabComponent::Image: object.basic.image.emplace(); break;
    case PrefabComponent::Outline: object.basic.outline.emplace(); break;
    case PrefabComponent::EditExposure: object.basic.editExposure.emplace(); break;
    case PrefabComponent::HoverFeedback: object.basic.hoverFeedback.emplace(); break;
    case PrefabComponent::Item: object.custom.item.emplace(); break;
    case PrefabComponent::Slot:
        object.custom.slot.emplace();
        object.basic.inputGroup.emplace();
        break;
    case PrefabComponent::Text: object.basic.text.emplace(); break;
    case PrefabComponent::Rectangle: object.basic.rectangle.emplace(); break;
    case PrefabComponent::ObjectGroup: object.custom.objectGroup.emplace(); break;
    case PrefabComponent::ClockText:
        object.custom.clockText.emplace();
        object.transform.updateMs=1000;
        break;
    }
}
inline SavedObject newObject(ObjectId id,const std::vector<PrefabComponent>& components) {
    // An unplaced prefab can carry zero until the scene reserves its runtime ID.
    if (id>=UINT64_MAX-1) throw E_INVALIDARG;
    SavedObject object;
    object.id=id;
    object.transform.leftClickAllowed=object.transform.dragAllowed=object.transform.rightClickAllowed=true;
    for (const auto component:components) addComponent(object,component);
    if (object.basic.image) {
        object.basic.image->width=object.transform.width;
        object.basic.image->height=object.transform.height;
    }
    return object;
}
inline void setPrefabImage(SavedObject& object,const PrefabDefinition& prefab,std::wstring path,
    const asset_gallery::Defaults* galleryDefaults) {
    const auto& image=*prefab.image;
    if (!object.basic.image || !packageImagePath(image.path)) throw E_INVALIDARG;
    const std::filesystem::path declared(image.path),managed(path);
    if (managed.filename()!=declared.filename()) {
        const auto* current=galleryDefaults?galleryDefaults->prefabImage(prefab.id,declared,prefab.slotAppearance.has_value()):nullptr;
        if (!current || managed.filename()!=current->runtimeFile ||
            managed.parent_path().filename()!=current->sha256) throw E_INVALIDARG;
    }
    object.basic.image->path=std::move(path);
    object.basic.image->width=object.transform.width=image.width;
    object.basic.image->height=object.transform.height=image.height;
    if (image.shadow) object.basic.image->shadow=*image.shadow;
    object.transform.sizeExplicit=true;
    object.transform.scale=image.scale;
}
} // namespace detail

inline Declaration parseDeclaration(const Json& value) {
    if (!value.is_object() || value.size()!=5u+static_cast<unsigned>(value.contains("slotItemPrefab"))+
        static_cast<unsigned>(value.contains("specialActions"))+static_cast<unsigned>(value.contains("itemTooltipTargets")) ||
        !value.contains("version") || !value.contains("emptyMenu") ||
        !value.contains("objectMenu") || !value.contains("anchors") || !value.contains("prefabs") ||
        !value.at("version").is_number_integer() || value.at("version")!=1) throw E_INVALIDARG;
    Declaration result;
    result.emptyMenu=detail::parseMenu(value.at("emptyMenu"),true);
    result.objectMenu=detail::parseMenu(value.at("objectMenu"),false);
    if (value.contains("specialActions")) result.specialActions=detail::parseSpecialActions(value.at("specialActions"));
    if (const auto targets=value.find("itemTooltipTargets");targets!=value.end()) {
        if (!targets->is_object() || targets->empty() || targets->size()!=
            unsigned(targets->contains("desktop"))+unsigned(targets->contains("detailScene"))) throw E_INVALIDARG;
        const auto read=[&](const char* key) -> std::optional<ItemTooltipTargets> {
            const auto found=targets->find(key);
            if (found==targets->end()) return {};
            if (!found->is_object() || found->size()!=2 || !found->contains("displayObjectId") ||
                !found->contains("textObjectId")) throw E_INVALIDARG;
            return ItemTooltipTargets{detail::positiveObjectId(found->at("displayObjectId")),
                detail::positiveObjectId(found->at("textObjectId"))};
        };
        result.desktopItemTooltip=read("desktop");
        result.detailSceneItemTooltip=read("detailScene");
    }
    const auto& anchors=value.at("anchors");
    const auto& prefabs=value.at("prefabs");
    if (!anchors.is_array() || anchors.size()>stateLimits::objects ||
        !prefabs.is_array() || prefabs.size()>stateLimits::objects) throw E_INVALIDARG;
    std::set<ObjectId> uniqueAnchors;
    for (const auto& value:anchors) {
        const auto id=detail::positiveObjectId(value);
        if (!uniqueAnchors.insert(id).second) throw E_INVALIDARG;
        result.anchors.push_back(id);
    }
    std::set<std::string> prefabIds;
    for (const auto& value:prefabs) {
        auto prefab=detail::parsePrefab(value);
        if (!prefabIds.insert(prefab.id).second) throw E_INVALIDARG;
        result.prefabs.push_back(std::move(prefab));
    }
    std::set<ObjectId> authoredSlots;
    for (const auto& prefab:result.prefabs)
        for (const auto id:prefab.authoredSlotIds())
            if (!authoredSlots.insert(id).second) throw E_INVALIDARG;
    std::set<std::string_view> replaced;
    for (const auto& prefab:result.prefabs) if (!prefab.replacesPrefab.empty()) {
        const auto previous=std::ranges::find(result.prefabs,prefab.replacesPrefab,&PrefabDefinition::id);
        if (previous==result.prefabs.end() || !previous->replacesPrefab.empty() ||
            previous->components!=prefab.components || !replaced.insert(previous->id).second) throw E_INVALIDARG;
    }
    for (const auto& prefab:result.prefabs) if (!prefab.defaultSlotItemPrefab.empty()) {
        const auto child=std::ranges::find(result.prefabs,prefab.defaultSlotItemPrefab,&PrefabDefinition::id);
        if (child!=result.prefabs.end() && child->id==launchPrefabId && child->image &&
            standaloneLaunchRecipe(result)==&*child && std::ranges::find(child->components,PrefabComponent::EditExposure)!=child->components.end())
            continue;
        const std::set<PrefabComponent> expected{PrefabComponent::Image,PrefabComponent::EditExposure,PrefabComponent::Item};
        if (child==result.prefabs.end() || !child->itemName || !child->replacesPrefab.empty() ||
            std::set<PrefabComponent>(child->components.begin(),child->components.end())!=expected) throw E_INVALIDARG;
    }
    for (const auto& prefab:result.prefabs) if (prefab.objectGroup) {
        for (const auto& member:prefab.objectGroup->prefabs) {
            const auto recipe=std::ranges::find(result.prefabs,member,&PrefabDefinition::id);
            if (recipe==result.prefabs.end() || !recipe->image || recipe->objectGroup || !recipe->replacesPrefab.empty())
                throw E_INVALIDARG;
            const auto has=[&](PrefabComponent component) {
                return std::ranges::find(recipe->components,component)!=recipe->components.end();
            };
            if (has(PrefabComponent::Slot)!=(member=="bubble-slot") ||
                has(PrefabComponent::Item)!=(member=="general-object") ||
                (member=="bubble-slot" && !recipe->editAttachedItemThroughSlot)) throw E_INVALIDARG;
        }
    }
    if (value.contains("slotItemPrefab")) {
        result.slotItemPrefabId=value.at("slotItemPrefab").get<std::string>();
        const auto found=std::find_if(result.prefabs.begin(),result.prefabs.end(),[&](const auto& prefab) {
            return prefab.id==result.slotItemPrefabId;
        });
        const std::set<PrefabComponent> expected{PrefabComponent::EditExposure,PrefabComponent::Item};
        if (found==result.prefabs.end() || found->image ||
            std::set<PrefabComponent>(found->components.begin(),found->components.end())!=expected) throw E_INVALIDARG;
    }
    return result;
}

inline bool mergeDefaultSlotItemRecipes(Json& installed,const Json& prepared) {
    const auto recipeById=[](auto& recipes,const Json& id) {
        return std::ranges::find_if(recipes,[&](const auto& recipe){return recipe.at("id")==id;});
    };
    bool changed=false;
    for (const auto& recipe:prepared) {
        const auto itemId=recipe.find("defaultSlotItemPrefab");
        if (itemId==recipe.end()) continue;
        const auto slot=recipeById(installed,recipe.at("id"));
        if (slot==installed.end()) continue;
        const auto installedItem=slot->find("defaultSlotItemPrefab");
        if (installedItem!=slot->end() && *installedItem!=*itemId) continue;
        const auto item=recipeById(prepared,*itemId);
        if (item==prepared.end()) throw E_INVALIDARG;
        if (installedItem==slot->end()) {
            (*slot)["defaultSlotItemPrefab"]=*itemId;
            changed=true;
        }
        if (recipeById(installed,*itemId)==installed.end()) {
            installed.push_back(*item);
            changed=true;
        }
    }
    return changed;
}

inline SavedObject instantiatePrefab(const PrefabDefinition& definition,ObjectId id,
    std::wstring managedImagePath,bool english,const asset_gallery::Defaults* galleryDefaults=nullptr) {
    auto object=detail::newObject(id,definition.components);
    object.name=definition.name.text(english);
    if (definition.itemName) object.custom.item->name=definition.itemName->text(english);
    if (definition.image) detail::setPrefabImage(object,definition,std::move(managedImagePath),galleryDefaults);
    else if (!managedImagePath.empty()) throw E_INVALIDARG;
    if (galleryDefaults) asset_gallery::applyNineSliceDefault(object,*galleryDefaults);
    if (definition.slotAppearance) {
        object.basic.hoverFeedback=definition.slotAppearance->feedback;
        object.basic.hoverSend=HoverSendComponent{{definition.slotAppearance->hoverReceiver}};
    }
    if (!validTransform(object.transform)) throw E_INVALIDARG;
    return object;
}

inline std::optional<PreparedSlotItem> prepareDefaultSlotItem(const InstancePolicy& policy,
    const PrefabDefinition& slot,bool english) {
    if (slot.defaultSlotItemPrefab.empty()) return {};
    const auto item=std::ranges::find(policy.declaration.prefabs,slot.defaultSlotItemPrefab,&PrefabDefinition::id);
    if (item==policy.declaration.prefabs.end()) throw E_ACCESSDENIED;
    const auto* path=policy.managedImagePath(*item);
    if (!path) throw E_ACCESSDENIED;
    return PreparedSlotItem{item->id,instantiatePrefab(*item,0,*path,english,policy.galleryDefaults.get())};
}

inline std::optional<PreparedSlotItem> prepareBlankSlotItem(const InstancePolicy& policy,bool english) {
    if (policy.slotItemPrefabId.empty()) return {};
    const auto recipe=std::ranges::find(policy.declaration.prefabs,policy.slotItemPrefabId,&PrefabDefinition::id);
    if (recipe==policy.declaration.prefabs.end()) return {};
    return PreparedSlotItem{recipe->id,instantiatePrefab(*recipe,0,{},english)};
}

inline std::optional<ObjectId> preparePrefabHoverTarget(SavedObject& object,const PrefabDefinition& prefab,
    const std::map<ObjectId,ObjectId>& runtimeObjects) {
    if (!prefab.slotAppearance) return {};
    const auto target=runtimeObjects.find(prefab.slotAppearance->hoverReceiver);
    if (target==runtimeObjects.end()) throw E_ACCESSDENIED;
    // Carry the verified runtime reference separately from public object data.
    object.basic.hoverSend.reset();
    object.basic.hoverFeedback=prefab.slotAppearance->feedback;
    return target->second;
}

using PublicScalar=std::variant<bool,std::int64_t,double,std::string>;
struct PublicField {
    std::string field;
    PublicScalar value;
    bool operator==(const PublicField&) const = default;
};
struct ManagedImage {
    std::wstring path;
    std::wstring key;
};
struct FileTarget { std::wstring path; };
struct FolderTarget { std::wstring path; };
struct ApplicationTarget { std::wstring path; std::vector<unsigned char> shellId; };
struct UrlTarget { std::wstring path; };
using ExternalTarget=std::variant<FileTarget,FolderTarget,ApplicationTarget,UrlTarget>;
struct PublicFields {
    std::vector<PublicField> scalars;
    std::optional<ManagedImage> image;
    bool clearImage{};
    std::wstring imageVisualKey;
    std::optional<ExternalTarget> launch;
    std::optional<std::string> specialLaunch;
    std::optional<std::wstring> detailSceneLaunch;
    bool clearLaunch{};
    std::optional<bool> confirmLaunch;
};

namespace detail {
enum class ScalarKind { Boolean, Integer, Number, Text, Color, Choice, IntegerChoice };
struct ScalarField { std::string_view name; ScalarKind kind; };
inline constexpr ScalarField scalarFields[]{
    {"name",ScalarKind::Text},{"item.name",ScalarKind::Text},
    {"text.content",ScalarKind::Text},{"text.color",ScalarKind::Color},
    {"text.opacity",ScalarKind::Number},{"text.fontSize",ScalarKind::Number},
    {"rectangle.color",ScalarKind::Color},{"rectangle.opacity",ScalarKind::Number},
    {"outline.color",ScalarKind::Color},{"outline.width",ScalarKind::Number},
    {"active",ScalarKind::Boolean},{"scale",ScalarKind::Number},
    {"leftClickAllowed",ScalarKind::Boolean},{"dragAllowed",ScalarKind::Boolean},
    {"rightClickAllowed",ScalarKind::Boolean},{"dragEnabled",ScalarKind::Boolean},
    {"dragSnapAlways",ScalarKind::Boolean},{"updateMs",ScalarKind::Integer},
    {"image.playback",ScalarKind::Number},{"image.filter",ScalarKind::Choice},
    {"image.offsetX",ScalarKind::Number},{"image.offsetY",ScalarKind::Number},{"image.scale",ScalarKind::Number},
    {"item.tooltip.enabled",ScalarKind::Boolean},
    {"item.tooltip.offsetX",ScalarKind::Number},{"item.tooltip.offsetY",ScalarKind::Number},
    {"item.tooltip.margin",ScalarKind::Number},
    {"hoverFeedback.scaleEnabled",ScalarKind::Boolean},{"hoverFeedback.scale",ScalarKind::Number},
    {"hoverFeedback.enter.ease",ScalarKind::IntegerChoice},{"hoverFeedback.enter.delayMs",ScalarKind::Number},
    {"hoverFeedback.enter.durationMs",ScalarKind::Number},
    {"hoverFeedback.exit.ease",ScalarKind::IntegerChoice},{"hoverFeedback.exit.delayMs",ScalarKind::Number},
    {"hoverFeedback.exit.durationMs",ScalarKind::Number},
    {"hoverFeedback.pivotX",ScalarKind::IntegerChoice},{"hoverFeedback.pivotY",ScalarKind::IntegerChoice},
    {"hoverFeedback.outlineEnabled",ScalarKind::Boolean},{"hoverFeedback.outlineColor",ScalarKind::Color},
    {"hoverFeedback.outlineWidth",ScalarKind::Number},
    {"hoverFeedback.pressEnabled",ScalarKind::Boolean},{"hoverFeedback.pressScale",ScalarKind::Number},
    {"hoverFeedback.press.ease",ScalarKind::IntegerChoice},{"hoverFeedback.press.delayMs",ScalarKind::Number},
    {"hoverFeedback.press.durationMs",ScalarKind::Number},
    {"hoverFeedback.clickEnabled",ScalarKind::Boolean},{"hoverFeedback.clickScale",ScalarKind::Number},
    {"hoverFeedback.clickExpand.ease",ScalarKind::IntegerChoice},{"hoverFeedback.clickExpand.delayMs",ScalarKind::Number},
    {"hoverFeedback.clickExpand.durationMs",ScalarKind::Number},
    {"hoverFeedback.clickReturn.ease",ScalarKind::IntegerChoice},{"hoverFeedback.clickReturn.delayMs",ScalarKind::Number},
    {"hoverFeedback.clickReturn.durationMs",ScalarKind::Number},
    {"clockText.use24Hour",ScalarKind::Boolean},{"clockText.showAmPm",ScalarKind::Boolean},
    {"slotPresentation.sourceEnabled",ScalarKind::Boolean},{"indicatorBar.manualPercent",ScalarKind::Number}
};
inline const ScalarField* scalarField(std::string_view field) {
    const auto found=std::find_if(std::begin(scalarFields),std::end(scalarFields),
        [&](const auto& spec){return spec.name==field;});
    return found==std::end(scalarFields)?nullptr:&*found;
}
inline std::string_view bindingKind(ScalarKind kind) {
    switch (kind) {
    case ScalarKind::Boolean: return "boolean";
    case ScalarKind::Integer: case ScalarKind::Number: return "number";
    case ScalarKind::Text: return "text";
    case ScalarKind::Color: return "color";
    case ScalarKind::Choice: case ScalarKind::IntegerChoice: return "select";
    }
    throw E_INVALIDARG;
}
inline bool sharedImageField(std::string_view field) {
    return field=="image.offsetX" || field=="image.offsetY" || field=="image.scale";
}
inline PublicScalar parseScalar(const ScalarField& field,const Json& value) {
    switch (field.kind) {
    case ScalarKind::Boolean:
        if (value.is_boolean()) return value.get<bool>();
        break;
    case ScalarKind::Number:
        return number(value);
    case ScalarKind::Integer: case ScalarKind::IntegerChoice:
        if (value.is_number_integer() &&
            (!value.is_number_unsigned() || value.get<std::uint64_t>()<=INT64_MAX)) {
            const auto parsed=value.get<std::int64_t>();
            if (field.kind==ScalarKind::Integer && validObjectUpdateMs(parsed)) return parsed;
            if (field.kind==ScalarKind::IntegerChoice && parsed>=0 &&
                parsed<=(field.name.starts_with("hoverFeedback.pivot")?2:static_cast<int>(Ease::OutBack))) return parsed;
        }
        break;
    case ScalarKind::Text:
        if (value.is_string()) {
            const auto& text=value.get_ref<const std::string&>();
            if (text.size()<=stateLimits::stringUnits*2 && text.find('\0')==text.npos) return text;
        }
        break;
    case ScalarKind::Color:
        if (value.is_string()) {
            const auto& text=value.get_ref<const std::string&>();
            if (text.size()==7 && text.front()=='#' && std::all_of(text.begin()+1,text.end(),[](char c) {
                return (c>='0' && c<='9') || (c>='a' && c<='f') || (c>='A' && c<='F');
            })) return text;
        }
        break;
    case ScalarKind::Choice:
        if (value=="smooth" || value=="nearest") return value.get<std::string>();
        break;
    }
    throw E_INVALIDARG;
}
inline Json scalarJson(const PublicScalar& scalar) {
    return std::visit([](const auto& value)->Json{return value;},scalar);
}
inline Json fieldJson(const PublicField& field) {
    const auto* spec=scalarField(field.field);
    if (!spec) throw E_INVALIDARG;
    const auto value=scalarJson(field.value);
    (void)parseScalar(*spec,value);
    return value;
}
inline bool externalUrl(std::wstring_view text) {
    const auto begins=[&](std::wstring_view prefix) {
        return text.size()>=prefix.size() && std::equal(prefix.begin(),prefix.end(),text.begin(),[](wchar_t a,wchar_t b) {
            return a==(b>=L'A' && b<=L'Z'?b+(L'a'-L'A'):b);
        });
    };
    return begins(L"https://") || begins(L"http://");
}
inline bool externalPath(std::wstring_view path) {
    return !path.empty() && path.size()<=stateLimits::stringUnits &&
        path.find(L'\0')==path.npos && !isObjectActionPath(path);
}
inline std::string encodeExternalPath(std::wstring_view path) {
    if (!externalPath(path)) throw E_INVALIDARG;
    const auto size=static_cast<int>(path.size());
    const auto count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path.data(),size,nullptr,0,nullptr,nullptr);
    if (count<=0) throw E_INVALIDARG;
    std::string utf8(static_cast<std::size_t>(count),'\0');
    if (WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path.data(),size,utf8.data(),count,nullptr,nullptr)!=count)
        throw E_INVALIDARG;
    return utf8;
}
inline bool externalApplicationId(const std::vector<unsigned char>& bytes) {
    return bytes.size()<=stateLimits::pidlBytes && validLaunchPidl(bytes);
}
inline std::optional<ExternalTarget> readExternalTarget(const LaunchAction& action,bool canReadCompleteTarget) {
    if (!externalPath(action.path)) return {};
    switch (action.type) {
    case LaunchType::Text:
        if (canReadCompleteTarget && externalUrl(action.path)) return UrlTarget{action.path};
        break;
    case LaunchType::File: return FileTarget{action.path};
    case LaunchType::Folder: return FolderTarget{action.path};
    case LaunchType::Application:
        if (canReadCompleteTarget && externalApplicationId(action.shellId)) return ApplicationTarget{action.path,action.shellId};
        break;
    case LaunchType::Object: case LaunchType::DetailScene: break;
    }
    return {};
}
inline LaunchAction writeExternalTarget(const ExternalTarget& target,bool confirm) {
    return std::visit([confirm](const auto& value) {
        using Target=std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Target,FileTarget>) return LaunchAction{value.path,confirm,LaunchType::File,{}};
        else if constexpr (std::is_same_v<Target,FolderTarget>) return LaunchAction{value.path,confirm,LaunchType::Folder,{}};
        else if constexpr (std::is_same_v<Target,ApplicationTarget>)
            return LaunchAction{value.path,confirm,LaunchType::Application,value.shellId};
        else return LaunchAction{value.path,confirm,LaunchType::Text,{}};
    },target);
}
inline std::optional<ManagedImage> currentManagedImage(const SavedObject& object) {
    if (!object.basic.image || object.basic.image->path.empty() ||
        !std::filesystem::path(object.basic.image->path).is_absolute()) return {};
    auto key=imageVisualIdentity(object.basic.image->path);
    if (key.size()!=64) return {};
    return ManagedImage{object.basic.image->path,std::move(key)};
}
} // namespace detail

inline Json publicLaunchJson(const PublicFields& fields) {
    if (fields.clearLaunch && (fields.launch || fields.specialLaunch || fields.detailSceneLaunch)) throw E_INVALIDARG;
    if (fields.detailSceneLaunch) {
        if (fields.launch || fields.specialLaunch) throw E_INVALIDARG;
        return detail_scene::launchValue(*fields.detailSceneLaunch);
    }
    if (fields.specialLaunch) {
        if (fields.launch || !detail::validSpecialActionId(*fields.specialLaunch)) throw E_INVALIDARG;
        return {{"type","specialAction"},{"actionId",*fields.specialLaunch}};
    }
    if (!fields.launch) return nullptr;
    return std::visit([](const auto& target)->Json {
        using Target=std::decay_t<decltype(target)>;
        auto path=detail::encodeExternalPath(target.path);
        if constexpr (std::is_same_v<Target,FileTarget>) return {{"type","file"},{"path",std::move(path)}};
        else if constexpr (std::is_same_v<Target,FolderTarget>) return {{"type","folder"},{"path",std::move(path)}};
        else if constexpr (std::is_same_v<Target,ApplicationTarget>) {
            if (!detail::externalApplicationId(target.shellId)) throw E_INVALIDARG;
            return {{"type","application"},{"path",std::move(path)},{"shellId",target.shellId}};
        } else {
            if (!detail::externalUrl(target.path)) throw E_INVALIDARG;
            return {{"type","url"},{"path",std::move(path)}};
        }
    },*fields.launch);
}

inline void restorePublicLaunch(PublicFields& fields,const Json& value) {
    if (value.is_null()) {fields.clearLaunch=true;return;}
    if (!value.is_object() || !value.contains("type")) throw E_INVALIDARG;
    const auto& type=value.at("type").get_ref<const std::string&>();
    if (type=="detailScene") {
        fields.detailSceneLaunch=detail_scene::readLaunchName(value);
        return;
    }
    if (type=="specialAction") {
        if (value.size()!=2 || !value.contains("actionId") || !value.at("actionId").is_string()) throw E_INVALIDARG;
        const auto& id=value.at("actionId").get_ref<const std::string&>();
        if (!detail::validSpecialActionId(id)) throw E_INVALIDARG;
        fields.specialLaunch=id;
        return;
    }
    if (!value.contains("path")) throw E_INVALIDARG;
    auto path=detail::decodeText(value.at("path").get_ref<const std::string&>(),stateLimits::stringUnits);
    if (!detail::externalPath(path)) throw E_INVALIDARG;
    if (type=="application") {
        if (value.size()!=3 || !value.contains("shellId")) throw E_INVALIDARG;
        const auto& bytes=value.at("shellId");
        if (!bytes.is_array() || bytes.size()>stateLimits::pidlBytes) throw E_INVALIDARG;
        std::vector<unsigned char> shellId;
        shellId.reserve(bytes.size());
        for (const auto& byte:bytes) {
            if (!byte.is_number_integer() || byte.get<std::uint64_t>()>255) throw E_INVALIDARG;
            shellId.push_back(byte.get<unsigned char>());
        }
        if (!detail::externalApplicationId(shellId)) throw E_INVALIDARG;
        fields.launch=ApplicationTarget{std::move(path),std::move(shellId)};
        return;
    }
    if (value.size()!=2) throw E_INVALIDARG;
    if (type=="file") fields.launch=FileTarget{std::move(path)};
    else if (type=="folder") fields.launch=FolderTarget{std::move(path)};
    else if (type=="url" && detail::externalUrl(path)) fields.launch=UrlTarget{std::move(path)};
    else throw E_INVALIDARG;
}

inline ManagedImage restorePublicImage(std::string_view key,const std::filesystem::path& managedPath) {
    if (!detail::imageKey(key) || !managedPath.is_absolute()) throw E_INVALIDARG;
    const std::wstring wideKey(key.begin(),key.end());
    const auto path=managedPath.wstring();
    if (path.size()>stateLimits::stringUnits || path.find(L'\0')!=path.npos ||
        managedPath.filename().wstring()!=wideKey+L".whasset") throw E_INVALIDARG;
    return {path,wideKey};
}

// Presets can retain the selected scalar values independently of mutable
// scene identities. Image and launch resources have their own value types.
inline Json publicFieldsJson(const std::vector<PublicField>& fields) {
    Json result=Json::array();
    std::set<std::string_view> names;
    for (const auto& field:fields) {
        if (!names.insert(field.field).second) throw E_INVALIDARG;
        result.push_back({{"field",field.field},{"value",detail::fieldJson(field)}});
    }
    return result;
}
inline std::vector<PublicField> parsePublicFields(const Json& value) {
    if (!value.is_array() || value.size()>std::size(detail::scalarFields)) throw E_INVALIDARG;
    std::vector<PublicField> result;
    std::set<std::string> names;
    for (const auto& item:value) {
        if (!item.is_object() || item.size()!=2 || !item.contains("field") || !item.contains("value")) throw E_INVALIDARG;
        const auto& field=item.at("field").get_ref<const std::string&>();
        const auto* spec=detail::scalarField(field);
        if (!spec || !names.insert(field).second) throw E_INVALIDARG;
        result.push_back({field,detail::parseScalar(*spec,item.at("value"))});
    }
    return result;
}

// BindingPlan and Snapshot are dependent so the shared declaration types can be
// included by the binding plan and by the package reader.
template<class BindingPlan,class Snapshot>
PublicFields readPublicFields(const BindingPlan& plan,const Snapshot& snapshot,ObjectId id,std::string_view instanceId,
    bool includeSpecialLaunch=false) {
    PublicFields result;
    const auto* object=snapshot.object(id);
    if (!object || plan.sceneId!=snapshot.header().sceneId || instanceId.empty()) return result;
    bool completeLaunch=false,launchPath=false;
    for (auto entry=plan.objectControls.lower_bound(std::make_pair(id,std::string{}));
        entry!=plan.objectControls.end() && entry->first.first==id;++entry) {
        const auto& field=entry->first.second;
        const auto accept=[&](const auto& key) {
            const auto found=plan.controls.find(key);
            return found!=plan.controls.end() && found->second.editable && found->second.objectId==id &&
                found->second.instanceId==instanceId && found->second.field==field;
        };
        const auto key=std::find_if(entry->second.begin(),entry->second.end(),accept);
        if (key==entry->second.end()) continue;
        const auto& binding=plan.controls.at(*key);
        const auto kind=binding.declaration.value("kind",std::string{});
        if (field=="image.path" && kind=="imageFile" && object->basic.image &&
            object->componentEnabled(ComponentType::Image)) {
            if (object->basic.image->path.empty()) result.clearImage=true;
            else result.image=detail::currentManagedImage(*object);
        } else if (field=="click.target" && kind=="launchTarget") {
            completeLaunch=!binding.packAuthoring;
            if (includeSpecialLaunch && object->basic.clickAction && object->componentEnabled(ComponentType::ClickAction)) try {
                const auto value=userEditBindingValue(binding,snapshot,&plan);
                if (value.is_object() && value.at("type")=="specialAction")
                    result.specialLaunch=value.at("actionId").template get<std::string>();
                else if (detail_scene::isLaunchValue(value)) result.detailSceneLaunch=detail_scene::readLaunchName(value);
                else if (value.is_null() && !isObjectAction(*object->basic.clickAction)) result.clearLaunch=true;
            } catch (HRESULT) { /* A private or unavailable action has no public representation. */ }
              catch (const Json::exception&) {}
        }
        else if (field=="click.path") launchPath=kind=="launchTargetFile";
        else if (field=="click.confirm" && kind=="boolean" && object->basic.clickAction)
            result.confirmLaunch=object->basic.clickAction->confirmBeforeRun;
        else if (const auto* spec=detail::scalarField(field); spec && kind==detail::bindingKind(spec->kind)) {
            // An active component or a live field may have changed since the
            // declaration was compiled. An unavailable value is omitted.
            if ((field.starts_with("image.") && !object->componentEnabled(ComponentType::Image)) ||
                (field.starts_with("text.") && !object->componentEnabled(ComponentType::Text)) ||
                (field.starts_with("rectangle.") && !object->componentEnabled(ComponentType::Rectangle)) ||
                (field.starts_with("outline.") && !object->componentEnabled(ComponentType::Outline)) ||
                (field.starts_with("item.") && !object->componentEnabled(ComponentType::Item)) ||
                (field.starts_with("hoverFeedback.") && !object->componentEnabled(ComponentType::HoverFeedback)) ||
                (field.starts_with("clockText.") && !object->componentEnabled(ComponentType::ClockText)) ||
                (field.starts_with("slotPresentation.") && !object->componentEnabled(ComponentType::SlotPresentation)) ||
                (field.starts_with("indicatorBar.") && !object->componentEnabled(ComponentType::IndicatorBar))) continue;
            try {
                result.scalars.push_back({field,detail::parseScalar(*spec,userEditBindingValue(binding,snapshot))});
            } catch (HRESULT) {
                // The live value no longer exists for this binding.
            } catch (const Json::exception&) {
                // The live value cannot be expressed by this declared field.
            }
        }
    }
    if (!result.specialLaunch && !result.detailSceneLaunch && !result.clearLaunch &&
        (completeLaunch || launchPath) && object->basic.clickAction &&
        object->componentEnabled(ComponentType::ClickAction))
        result.launch=detail::readExternalTarget(*object->basic.clickAction,completeLaunch);
    if (!result.launch && !result.specialLaunch && !result.detailSceneLaunch) result.confirmLaunch.reset();
    if (result.image) result.imageVisualKey=result.image->key;
    else if (std::any_of(result.scalars.begin(),result.scalars.end(),
        [](const auto& field){return detail::sharedImageField(field.field);})) {
        if (const auto current=detail::currentManagedImage(*object)) result.imageVisualKey=current->key;
    }
    return result;
}

struct ClipboardImageGeometry {
    std::wstring key;
    double width{},height{},scale{};
    bool sizeExplicit{};
};

struct ClipboardNode {
    PrefabSource source;
    std::optional<std::size_t> parent;
    double relativeX{},relativeY{};
    std::vector<PrefabComponent> components;
    PublicFields fields;
    std::optional<ClipboardImageGeometry> imageGeometry{};
    Json galleryLayer{};
    ObjectId sourceObject{};
    std::optional<SavedObject> managedObject{};
    std::optional<ImageVisualTransform> managedImageVisual{};
};
using Clipboard=std::vector<ClipboardNode>;

namespace detail {
inline std::vector<PrefabComponent> copyComponents(const SavedObject& object) {
    std::vector<PrefabComponent> result{PrefabComponent::EditExposure};
    const auto add=[&](bool present,ComponentType component,PrefabComponent safeComponent) {
        if (present && object.componentEnabled(component)) result.push_back(safeComponent);
    };
    add(object.basic.image.has_value(),ComponentType::Image,PrefabComponent::Image);
    add(object.basic.outline.has_value(),ComponentType::Outline,PrefabComponent::Outline);
    add(object.basic.hoverFeedback.has_value(),ComponentType::HoverFeedback,PrefabComponent::HoverFeedback);
    add(object.basic.text.has_value(),ComponentType::Text,PrefabComponent::Text);
    add(object.basic.rectangle.has_value(),ComponentType::Rectangle,PrefabComponent::Rectangle);
    add(object.custom.item.has_value(),ComponentType::Item,PrefabComponent::Item);
    add(object.custom.slot.has_value(),ComponentType::Slot,PrefabComponent::Slot);
    add(object.custom.clockText.has_value(),ComponentType::ClockText,PrefabComponent::ClockText);
    return result;
}
} // namespace detail

inline std::optional<PublicObjectCopy> publicObjectCopy(const SavedObject& definition) {
    if (definition.custom.objectGroup || (definition.custom.slot && definition.custom.slot->cell)) return {};
    const bool item=definition.custom.item && definition.componentEnabled(ComponentType::Item);
    if (!directEditExposure(definition) && !(item && slotItemEditExposure(definition))) return {};
    PublicObjectCopy result{detail::copyComponents(definition)};
    if (item && definition.custom.item->tooltip) {
        const auto& tooltip=*definition.custom.item->tooltip;
        result.defaultTooltip=tooltip;
        result.defaultTooltip->displayObjectId=0;
        result.defaultTooltip->textObjectId=0;
        if (tooltip.displayObjectId && tooltip.textObjectId)
            result.tooltip=ItemTooltipTargets{tooltip.displayObjectId,tooltip.textObjectId};
    }
    if (definition.basic.image && definition.componentEnabled(ComponentType::Image) && !definition.basic.image->path.empty()) {
        const auto [width,height]=savedObjectSize(definition);
        result.defaultImage=SavedImage{definition.basic.image->path,width,height};
        result.defaultImage->shadow=definition.basic.image->shadow;
    }
    if (definition.componentEnabled(ComponentType::Outline)) result.defaultOutline=definition.basic.outline;
    if (definition.componentEnabled(ComponentType::HoverFeedback)) result.defaultHoverFeedback=definition.basic.hoverFeedback;
    return result;
}

struct ClipboardObjectError { ObjectId object; };

template<class BindingPlan,class Snapshot,class OwnerFor>
Clipboard captureClipboard(const BindingPlan& plan,const Snapshot& snapshot,std::span<const ObjectId> roots,
    OwnerFor&& ownerFor,std::map<ObjectId,ObjectId>* capturedRoots=nullptr) {
    Clipboard result;
    if (plan.sceneId!=snapshot.header().sceneId || roots.empty()) return result;
    const auto rootOwner=ownerFor(roots.front());
    if (!rootOwner || rootOwner->instanceId.empty() || !detail::validSource(rootOwner->source))
        throw ClipboardObjectError{roots.front()};
    std::map<ObjectId,std::vector<ObjectId>> children;
    for (const auto& link:snapshot.header().links) children[link.parent].push_back(link.child);
    struct PendingNode {ObjectId id;std::optional<std::size_t> parent;bool attachedItem,managedGroup;};
    std::vector<PendingNode> pending;
    for (auto root=roots.rbegin();root!=roots.rend();++root) pending.push_back({*root,{},false,false});
    std::set<ObjectId> visited;
    const auto* first=snapshot.object(roots.front());
    if (!first) throw ClipboardObjectError{roots.front()};
    while (!pending.empty()) {
        const auto [id,parent,attachedItem,managedGroup]=pending.back();
        pending.pop_back();
        if (!visited.insert(id).second) throw E_INVALIDARG;
        const auto* object=snapshot.object(id);
        if (!object) throw ClipboardObjectError{id};
        const auto declaredOwner=plan.editModeOwners.find(id);
        if (declaredOwner!=plan.editModeOwners.end() && declaredOwner->second!=rootOwner->instanceId) {
            if (!parent || attachedItem || managedGroup) throw ClipboardObjectError{id};
            continue;
        }
        const bool allowed=plan.editWorkspaceMembers.contains(id) &&
            (attachedItem?slotItemEditExposure(*object):directEditExposure(*object));
        const auto& grid=object->custom.objectGroup;
        const bool publicGrid=grid && grid->publicPrefab && !grid->fixedCells &&
            object->componentEnabled(ComponentType::ObjectGroup);
        const bool preserveGroup=managedGroup || (!parent && publicGrid);
        if (!allowed || (preserveGroup?(grid && !publicGrid):
            (grid || (object->custom.slot && object->custom.slot->cell)))) {
            if (!parent || attachedItem || preserveGroup) throw ClipboardObjectError{id};
            continue;
        }
        const auto owner=id==roots.front()?rootOwner:ownerFor(id);
        if (!owner || owner->instanceId!=rootOwner->instanceId || owner->source.assetId!=rootOwner->source.assetId ||
            !detail::validSource(owner->source)) throw ClipboardObjectError{id};
        const auto index=result.size();
        const auto& pose=object->transform;
        const bool relativePlacement=parent && (preserveGroup || (pose.leftClickAllowed && pose.dragAllowed && pose.dragEnabled));
        ClipboardNode node{owner->source,parent,
            parent?(relativePlacement?pose.x:0):(pose.x-first->transform.x),
            parent?(relativePlacement?pose.y:0):(pose.y-first->transform.y),{},{}};
        node.sourceObject=id;
        if (preserveGroup) {
            node.managedObject=*object;
            node.galleryLayer=gallery_scene::copyObjectLayer(snapshot.metadataRoot(),*object);
            if (object->basic.image && !object->basic.image->path.empty()) {
                node.fields.imageVisualKey=imageVisualIdentity(object->basic.image->path);
                const auto visual=snapshot.imageVisuals().find(node.fields.imageVisualKey);
                if (visual!=snapshot.imageVisuals().end()) node.managedImageVisual=visual->second;
            }
        } else {
            node.components=detail::copyComponents(*object);
            node.fields=readPublicFields(plan,snapshot,id,owner->instanceId);
            // A standalone clipboard node cannot own the graphs behind these fields.
            std::erase_if(node.fields.scalars,[](const auto& field) {
                return field.field=="slotPresentation.sourceEnabled" || field.field=="indicatorBar.manualPercent";
            });
            if (node.fields.image || node.fields.clearImage)
                node.galleryLayer=gallery_scene::copyObjectLayer(snapshot.metadataRoot(),*object);
            if (node.fields.image || node.galleryLayer.contains("geometry")) {
                const auto [width,height]=savedObjectSize(*object);
                auto imagePose=pose;
                imagePose.width=width;
                imagePose.height=height;
                if (!validTransform(imagePose)) throw E_INVALIDARG;
                node.imageGeometry=ClipboardImageGeometry{node.fields.image?node.fields.image->key:std::wstring{},
                    width,height,pose.scale,pose.sizeExplicit};
            }
        }
        result.push_back(std::move(node));
        if ((!parent || preserveGroup) && capturedRoots) capturedRoots->emplace(id,static_cast<ObjectId>(index+1));
        if (const auto found=children.find(id);found!=children.end()) {
            const bool slot=object->custom.slot && object->componentEnabled(ComponentType::Slot);
            for (auto it=found->second.rbegin();it!=found->second.rend();++it) {
                const auto* child=snapshot.object(*it);
                const bool item=child && child->custom.item && child->componentEnabled(ComponentType::Item);
                pending.push_back({*it,index,slot && item,preserveGroup});
            }
        }
    }
    return result;
}

// Implemented with the existing object field setter, shared with preset loading.
void applyPublicObjectField(SavedObject& object,std::string_view field,const Json& value);

inline void applyPublicFields(SavedObject& object,const PublicFields& fields,
    const asset_gallery::Defaults* galleryDefaults=nullptr) {
    const auto previousImage=galleryDefaults && (fields.clearImage || fields.image)?object.basic.image:std::nullopt;
    if (fields.clearImage) {
        if (fields.image) throw E_INVALIDARG;
        if (object.basic.image) object.basic.image->path.clear();
    } else if (fields.image) {
        if (!object.basic.image) {
            if (!object.custom.item || !object.componentEnabled(ComponentType::Item)) throw E_INVALIDARG;
            auto& image=object.basic.image.emplace();
            image.width=object.transform.width;
            image.height=object.transform.height;
            object.disabledComponents.erase(ComponentType::Image);
        }
        object.basic.image->path=fields.image->path;
    }
    if (galleryDefaults && (fields.clearImage || fields.image))
        asset_gallery::applyNineSliceDefault(object,*galleryDefaults,previousImage?&*previousImage:nullptr);
    if (fields.launch) {
        const bool confirm=fields.confirmLaunch.value_or(object.basic.clickAction && object.basic.clickAction->confirmBeforeRun);
        object.basic.clickAction=detail::writeExternalTarget(*fields.launch,confirm);
    }
    // Apply left-click permission before drag permission.
    for (const auto priorityField:{"leftClickAllowed","dragAllowed"}) {
        const auto found=std::find_if(fields.scalars.begin(),fields.scalars.end(),
            [&](const auto& field){return field.field==priorityField;});
        if (found!=fields.scalars.end())
            applyPublicObjectField(object,found->field,detail::fieldJson(*found));
    }
    // A GIF-driven update interval requires playback to be present.
    for (const auto& field:fields.scalars) {
        if (detail::sharedImageField(field.field) || field.field=="leftClickAllowed" || field.field=="dragAllowed" ||
            field.field=="updateMs") continue;
        applyPublicObjectField(object,field.field,detail::fieldJson(field));
    }
    const auto update=std::find_if(fields.scalars.begin(),fields.scalars.end(),
        [](const auto& field){return field.field=="updateMs";});
    if (update!=fields.scalars.end()) {
        const auto value=detail::fieldJson(*update);
        if (value!=0 || (object.basic.image && object.basic.image->animationSpeed))
            applyPublicObjectField(object,update->field,value);
    }
}

inline void applyClipboardFields(SavedObject& object,const ClipboardNode& node,
    const asset_gallery::Defaults* galleryDefaults=nullptr) {
    applyPublicFields(object,node.fields,galleryDefaults);
    // A copied managed image brings its display size. A recipe's default
    // image dimensions only belong to that default image.
    if (const auto& geometry=node.imageGeometry;geometry && object.basic.image &&
        (node.fields.image || (node.fields.clearImage && node.galleryLayer.contains("geometry"))) &&
        geometry->key==imageVisualIdentity(object.basic.image->path)) {
        object.basic.image->width=object.transform.width=geometry->width;
        object.basic.image->height=object.transform.height=geometry->height;
        object.transform.scale=geometry->scale;
        object.transform.sizeExplicit=geometry->sizeExplicit;
    }
    // The paste target owns root placement. The copy only has local child offsets.
    object.transform.x=node.relativeX;
    object.transform.y=node.relativeY;
    if (!validTransform(object.transform)) throw E_INVALIDARG;
}

inline SavedObject instantiateClipboardNode(const ClipboardNode& node,ObjectId id,
    const PrefabDefinition* defaults=nullptr,std::wstring defaultImagePath={},bool english=false,
    const asset_gallery::Defaults* galleryDefaults=nullptr) {
    if (!detail::validSource(node.source)) throw E_INVALIDARG;
    auto object=detail::newObject(id,node.components);
    if (defaults) {
        if (defaults->id!=node.source.prefabId) throw E_INVALIDARG;
        object.name=defaults->name.text(english);
        if (defaults->itemName && object.custom.item) object.custom.item->name=defaults->itemName->text(english);
        if (defaults->image && object.basic.image)
            detail::setPrefabImage(object,*defaults,std::move(defaultImagePath),galleryDefaults);
    }
    if (galleryDefaults) asset_gallery::applyNineSliceDefault(object,*galleryDefaults);
    applyClipboardFields(object,node,galleryDefaults);
    return object;
}

inline SavedObject instantiatePublicObjectCopy(const ClipboardNode& node,ObjectId id,const PublicObjectCopy& definition,
    const asset_gallery::Defaults* galleryDefaults=nullptr) {
    if (!detail::validSource(node.source)) throw E_INVALIDARG;
    auto object=detail::newObject(id,definition.components);
    if (definition.defaultImage && object.basic.image) {
        object.basic.image=definition.defaultImage;
        object.transform.width=object.basic.image->width;
        object.transform.height=object.basic.image->height;
        object.transform.sizeExplicit=true;
    }
    if (definition.defaultOutline && object.basic.outline) object.basic.outline=definition.defaultOutline;
    if (definition.defaultHoverFeedback && object.basic.hoverFeedback) object.basic.hoverFeedback=definition.defaultHoverFeedback;
    if (definition.defaultTooltip && object.custom.item) object.custom.item->tooltip=definition.defaultTooltip;
    applyClipboardFields(object,node,galleryDefaults);
    return object;
}

inline std::optional<std::pair<std::wstring,ImageVisualTransform>> clipboardImageVisuals(const ClipboardNode& node,
    std::wstring_view managedPath) {
    if (managedPath.empty() || node.fields.imageVisualKey.empty()) return {};
    auto key=imageVisualIdentity(managedPath);
    if (key!=node.fields.imageVisualKey) return {};
    if (node.managedObject)
        return node.managedImageVisual?std::optional(std::pair{std::move(key),*node.managedImageVisual}):std::nullopt;
    ImageVisualTransform visual;
    for (const auto& field:node.fields.scalars) {
        if (field.field=="image.offsetX") visual.offsetX=std::get<double>(field.value);
        else if (field.field=="image.offsetY") visual.offsetY=std::get<double>(field.value);
        else if (field.field=="image.scale") visual.scale=std::get<double>(field.value);
    }
    if (visual.isDefault()) return {};
    if (!visual.valid()) throw E_INVALIDARG;
    return std::pair{std::move(key),visual};
}
} // namespace hud::edit_mode
