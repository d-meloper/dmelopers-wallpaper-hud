#pragma once

#include "native/domains/assets/asset_script_state.hpp"
#include "native/domains/rendering/image_nine_slice.hpp"
#include <algorithm>
#include <array>
#include <initializer_list>

namespace hud::editor_layouts {
using asset_script::Json;
inline constexpr auto format="WallpaperHUD.ObjectEditorLayouts";
inline constexpr auto member="object-editor-layouts.json";
inline constexpr auto manifestKey="objectEditorLayouts";
inline constexpr auto workspaceKey="objectEditorLayouts";
inline constexpr auto dataKey="objectEditorLayoutData";
inline constexpr std::size_t maxBytes=256*1024;
inline constexpr std::array<std::string_view,3> adjustmentFields{"image.offsetX","image.offsetY","image.scale"};
inline constexpr std::array<std::string_view,5> transformFields{"object.x","object.y","object.width","object.height","object.rotation"};
inline constexpr std::array<std::string_view,2> adjustmentActions{"image.adjustment.preview","image.adjustment.reset"};
inline constexpr std::array<std::string_view,7> editorActions{
    "image.preview","image.resetSize","image.openAdjustment","image.resetOverride","slot.empty","slot.createItem","component.add"};
inline constexpr std::array<std::string_view,13> icons{
    "move","image","package","type","rectangle-horizontal","puzzle","sliders-horizontal","square","settings","link-2","gauge","play","play-circle"};

// Earlier slot layouts placed the link on its former driver. Upgrade that
// placement without replacing the rest of the authored editor layout.
inline bool migrateSlotImageFollowLayouts(Json& prefabs) {
    if (!prefabs.is_object()) return false;
    bool changed=false;
    for (auto& prefab:prefabs) {
        const auto editor=prefab.find("editor");
        if (editor==prefab.end() || !editor->is_array()) continue;
        const auto section=[&](std::string_view id) {
            return std::ranges::find_if(*editor,[&](const Json& value) {return value.value("id",std::string{})==id;});
        };
        const auto slot=section("slot-image"),item=section("slot-item");
        if (slot==editor->end() || item==editor->end()) continue;
        const auto controls=[](Json& value) -> Json* {
            for (auto& entry:value.at("items"))
                if (const auto transform=entry.find("transform");transform!=entry.end()) return &*transform;
            return nullptr;
        };
        auto* slotControls=controls(*slot);
        auto* itemControls=controls(*item);
        if (!slotControls || !itemControls) continue;
        const auto isControl=[](const Json& entry,std::string_view target) {
            return entry.value("field",std::string{})==slotItemSizeLinkedField &&
                entry.value("target",std::string{})==target;
        };
        const auto legacy=std::ranges::find_if(*slotControls,[&](const Json& entry) {return isControl(entry,"slot");});
        if (legacy==slotControls->end()) continue;
        if (std::ranges::none_of(*itemControls,[&](const Json& entry) {return isControl(entry,"item");})) {
            auto next=*legacy;
            next["target"]="item";
            next.erase("label");
            itemControls->push_back(std::move(next));
        }
        slotControls->erase(legacy);
        if (slot<item) std::rotate(slot,item,std::next(item));
        changed=true;
    }
    return changed;
}

inline bool hasOnly(const Json& value,std::initializer_list<std::string_view> fields) {
    if (!value.is_object()) return false;
    for (const auto& item:value.items())
        if (std::find(fields.begin(),fields.end(),std::string_view(item.key()))==fields.end()) return false;
    return true;
}
inline void validateLabel(const Json& value) {
    if (!value.is_object() || value.size()!=2) throw E_INVALIDARG;
    for (const auto* lang:{"ko-KR","en-US"}) {
        const auto& text=value.at(lang).get_ref<const std::string&>();
        if (text.empty() || text.size()>256 ||
            std::ranges::any_of(text,[](unsigned char ch){return ch<32 || ch==127;})) throw E_INVALIDARG;
    }
}
inline Json parse(std::string_view text) {
    if (text.size()>maxBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    constexpr int maxDepth=16;
    std::array<std::set<std::string>,maxDepth+1> keys;
    return Json::parse(text,[&](int depth,Json::parse_event_t event,Json& value) {
        if (depth>maxDepth) throw E_INVALIDARG;
        if (event==Json::parse_event_t::object_start) keys.at(depth).clear();
        if (event==Json::parse_event_t::key && !keys.at(depth-1).insert(value.get<std::string>()).second) throw E_INVALIDARG;
        return true;
    });
}

template<class FieldCheck> void validateSectionItems(const Json& items,bool adjustment,
    const FieldCheck& checkField,std::set<std::string>& placed,bool insideTransform=false) {
    std::string_view transformTarget;
    const auto target=[&](const Json& entry) -> std::string_view {
        if (!entry.contains("target")) {
            if (insideTransform) throw E_INVALIDARG;
            return {};
        }
        const auto& name=entry.at("target").get_ref<const std::string&>();
        if (adjustment || (name!="slot" && name!="item")) throw E_INVALIDARG;
        if (insideTransform) {
            if (!transformTarget.empty() && transformTarget!=name) throw E_INVALIDARG;
            transformTarget=name;
        }
        return name;
    };
    const auto place=[&](std::string value,std::string_view scope) {
        const auto prefix=scope.empty()?std::string{}:std::string(scope)+"/";
        constexpr std::string_view imageSection="group:image.basic";
        const auto imageSectionEntry=[](std::string_view name) {
            return name.starts_with("image.") || name=="action:image.preview" || name=="action:image.openAdjustment";
        };
        if (value==imageSection) {
            if (std::ranges::any_of(placed,[&](std::string_view entry) {
                return entry.starts_with(prefix) && imageSectionEntry(entry.substr(prefix.size()));
            })) throw E_INVALIDARG;
        } else if (imageSectionEntry(value) && placed.contains(prefix+std::string(imageSection))) throw E_INVALIDARG;
        if (!placed.insert(prefix+value).second) throw E_INVALIDARG;
    };
    const auto field=[&](const std::string& key,std::string_view scope) {
        const bool transformField=std::ranges::find(transformFields,key)!=transformFields.end();
        if (adjustment) {
            if (std::ranges::find(adjustmentFields,key)==adjustmentFields.end()) throw E_INVALIDARG;
        } else if (key==slotItemSizeLinkedField) {
            if (!insideTransform || (scope!="item" && scope!="slot")) throw E_INVALIDARG;
        } else if (insideTransform) {
            if (!transformField) throw E_INVALIDARG;
        } else if (key==imageNineSliceBorderDensityField ? scope!="slot" : !transformField && !checkField(key)) {
            throw E_INVALIDARG;
        }
        place(key=="image.path"?"action:image.preview":key,scope);
    };
    const auto hidden=[](const Json& entry) {
        if (entry.contains("hidden") && !entry.at("hidden").is_boolean()) throw E_INVALIDARG;
    };
    const auto leaf=[&](const Json& entry) {
        hidden(entry);
        if (entry.contains("label")) validateLabel(entry.at("label"));
        if (entry.contains("field") && hasOnly(entry,{"field","label","hidden","target"})) {
            field(entry.at("field").get_ref<const std::string&>(),target(entry));
            return;
        }
        if (entry.contains("action") && hasOnly(entry,{"action","label","hidden","target"})) {
            const auto& key=entry.at("action").get_ref<const std::string&>();
            if (insideTransform ? key!="image.resetSize" :
                adjustment ? std::ranges::find(adjustmentActions,key)==adjustmentActions.end() :
                    std::ranges::find(editorActions,key)==editorActions.end()) throw E_INVALIDARG;
            place("action:"+key,target(entry));
            return;
        }
        throw E_INVALIDARG;
    };
    if (!items.is_array() || items.size()>64) throw E_INVALIDARG;
    bool hasTransform=false;
    for (const auto& entry:items) {
        if (!entry.is_object()) throw E_INVALIDARG;
        if (entry.contains("field") || entry.contains("action")) { leaf(entry);continue; }
        hidden(entry);
        if (entry.contains("transform") && hasOnly(entry,{"transform","hidden"})) {
            const auto& children=entry.at("transform");
            if (adjustment || insideTransform || hasTransform || children.empty()) throw E_INVALIDARG;
            validateSectionItems(children,false,checkField,placed,true);
            hasTransform=true;
        } else if (entry.contains("group") && hasOnly(entry,{"group","hidden","target"})) {
            const auto& key=entry.at("group").get_ref<const std::string&>();
            const auto scope=target(entry);
            if (key=="image.adjustment") for (const auto name:adjustmentFields) field(std::string(name),scope);
            else if (!adjustment && !insideTransform && key=="image.basic") place("group:image.basic",scope);
            else if (!adjustment && key=="transform.position") {field("object.x",scope);field("object.y",scope);}
            else if (!adjustment && key=="transform.size") {field("object.width",scope);field("object.height",scope);}
            else if (!adjustment && key=="item.launch") {field("item.name",scope);field("click.target",scope);}
            else throw E_INVALIDARG;
        } else if (insideTransform) {
            throw E_INVALIDARG;
        } else if (entry.contains("divider") && hasOnly(entry,{"divider","label"}) && entry.at("divider")==true) {
            if (entry.contains("label")) validateLabel(entry.at("label"));
            continue;
        } else if (entry.contains("row") && hasOnly(entry,{"row","hidden"})) {
            const auto& row=entry.at("row");
            if (!row.is_array() || row.empty() || row.size()>2) throw E_INVALIDARG;
            for (const auto& child:row) leaf(child);
        } else throw E_INVALIDARG;
    }
}

template<class FieldCheck,class PrefabCheck> void validate(const Json& value,
    const FieldCheck& checkField,const PrefabCheck& checkPrefab) {
    if (!hasOnly(value,{"format","version","prefabs"}) || value.size()!=3 ||
        value.at("format")!=format || !value.at("version").is_number_integer() || value.at("version")!=1) throw E_INVALIDARG;
    const auto& prefabs=value.at("prefabs");
    if (!prefabs.is_object() || prefabs.size()>stateLimits::objects || value.dump().size()>maxBytes) throw E_INVALIDARG;
    for (const auto& [id,layout]:prefabs.items()) {
        if (!asset_script::safeId(id) || !checkPrefab(id) ||
            !hasOnly(layout,{"editor","imageAdjustment","resetFields"}) || layout.empty()) throw E_INVALIDARG;
        if (layout.contains("resetFields")) {
            const auto& fields=layout.at("resetFields");
            if (!fields.is_array() || fields.size()>adjustmentFields.size()) throw E_INVALIDARG;
            std::set<std::string> unique;
            for (const auto& field:fields) {
                const auto& key=field.get_ref<const std::string&>();
                if (std::ranges::find(adjustmentFields,key)==adjustmentFields.end() || !unique.insert(key).second) throw E_INVALIDARG;
            }
        }
        for (const auto* tab:{"editor","imageAdjustment"}) {
            if (!layout.contains(tab)) continue;
            const auto& sections=layout.at(tab);
            if (!sections.is_array() || sections.size()>32) throw E_INVALIDARG;
            std::set<std::string> ids,placed;
            for (const auto& section:sections) {
                if (!hasOnly(section,{"id","title","icon","items","defaultCollapsed"}) ||
                    (section.contains("defaultCollapsed") && !section.at("defaultCollapsed").is_boolean())) throw E_INVALIDARG;
                const auto& sectionId=section.at("id").get_ref<const std::string&>();
                if (!asset_script::safeId(sectionId) || !ids.insert(sectionId).second) throw E_INVALIDARG;
                validateLabel(section.at("title"));
                if (section.contains("icon")) {
                    const auto& icon=section.at("icon").get_ref<const std::string&>();
                    if (std::ranges::find(icons,icon)==icons.end()) throw E_INVALIDARG;
                }
                validateSectionItems(section.at("items"),std::string_view(tab)=="imageAdjustment",checkField,placed);
            }
        }
    }
}
} // namespace hud::editor_layouts
