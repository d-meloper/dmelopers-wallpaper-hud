#include "command_line.hpp"
#include "core/playback.hpp"
#include "core/fullscreen_playback.hpp"
#include "native/domains/assets/library_service.hpp"
#include "favorites.hpp"
#include "runtime_requirements.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "text_codec.hpp"
#include "particle_emitter_json.hpp"
#include "asset_particle_json.hpp"
#include "audio_playlist_json.hpp"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#include "studio_particle_presets.hpp"
#include "asset_particle_context.hpp"
#include "studio_profile_boundary.hpp"
#endif
#include "logging_system.hpp"
#include "profile_transaction.hpp"
#include "native/domains/editor/batch_component_command.hpp"
#include "native/domains/animation/animation_clip_json.hpp"
#include "native/domains/animation/animation_presets.hpp"
#include "hover_feedback_json.hpp"
#include "native/domains/scene/edit_exposure_json.hpp"
#include <objbase.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>

namespace hud {
namespace {
using nlohmann::json;
std::string utf8(const std::wstring& value) {
    const auto length=WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
    std::string result(length,'\0');
    WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),length,nullptr,nullptr); return result;
}
std::string commandRequestId() {
    GUID id{}; if (FAILED(CoCreateGuid(&id))) throw E_FAIL;
    wchar_t text[40]{}; if (!StringFromGUID2(id,text,40)) throw E_FAIL;
    return utf8(text);
}
std::string initialCliSceneId(const std::filesystem::path& statePath) {
    const auto name=statePath.generic_wstring();
    const auto length=static_cast<int>(name.size());
    const auto foldedLength=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,
        name.data(),length,nullptr,0,nullptr,nullptr,0);
    if (!foldedLength) throw HRESULT_FROM_WIN32(GetLastError());
    std::wstring folded(foldedLength,L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,
        name.data(),length,folded.data(),foldedLength,nullptr,nullptr,0)) throw HRESULT_FROM_WIN32(GetLastError());
    const auto key="WallpaperHUD.CliEmptyScene:"+profile_detail::utf8(folded);
    profile_detail::Digest digest; digest.add(key.data(),key.size());
    return digest.finish().substr(0,32);
}
json animationPresetCatalog() {
    json result=json::array();
    for (const auto& preset:animationPresets())
        result.push_back({{"id",std::string(preset.id)},{"name",utf8(std::wstring(preset.name))},
            {"trigger",std::string(animationTriggerKey(preset.trigger))},{"clip",animationClipJson(preset.clip)}});
    return result;
}
json actions() {
    return json::array({"app.commands","app.snapshot","app.operation","app.cancel","app.recovery","app.recover","library.recoverCatalog",
        "preset.importLocal","preset.save","preset.saveEmpty","preset.update","preset.rename","preset.duplicate","preset.favorite","preset.reorder","preset.delete","preset.planApply","preset.planExport","preset.apply","preset.openForEditing","preset.exportLocal","preset.exportBundle",
        "asset.importImage","asset.importLocal","asset.inspectEditable","asset.saveSelection","asset.saveRevision","asset.saveLayout","asset.saveSceneRevision","asset.openForEditing","asset.exportLocal","asset.importSource","asset.recompileSource","asset.validatePrepared","asset.commonOption.set","asset.editorLayouts.apply","asset.script.add","asset.script.rename","asset.script.renamePrefab","asset.script.reorder","asset.script.remove","asset.script.move","asset.script.setUserControls","asset.script.setComponentControls","asset.script.setCommonOptions","asset.add","asset.update","app.applyBundledPreset","app.alignDevelopmentRevisions","preset.importSource","studio.saveCurrent",
        "asset.applyLayout","asset.removeInstance","asset.rename","asset.favorite","asset.reorder","asset.delete","settings.edit","userEdit.set",
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        "objectLibrary.migrateSharedHelpers",
        "studio.openBlankScene","studio.inspectParticle","studio.planEditOrigins","studio.applyEditOrigins","studio.restoreDetailOpenEffect","scene.particleDefinition","scene.particlePlayback","scene.audioPlaylist","scene.audioPlayback","asset.prepareResources","asset.refreshResources","asset.setImageSource",
#endif
        "scene.configureObjectGroup","scene.removeObjects",
        "scene.configureSlotHighlights","scene.reorderObjects","scene.setSlotItemComponents","scene.copyImageComponent","scene.editComponents","scene.component",
        "scene.setupClock","scene.assignAirIndicator","scene.setImageFilterMode","scene.setImageNineSlice",
        "asset.planUpdateAll","asset.updateAll"});
}
json operationInputs() {
    const json unsignedValue={{"anyOf",json::array({json{{"type","integer"},{"minimum",0}},json{{"type","string"},{"pattern","^[0-9]+$"}}})}};
    const json common={{"requestId",{{"type","string"},{"minLength",1},{"maxLength",256},{"pattern","^[^\\u0000]+$"}}},
        {"sceneId",{{"type","string"}}},{"expectedGeneration",unsignedValue},
        {"selection",{{"type","array"},{"maxItems",stateLimits::objects},{"items",unsignedValue}}}};
    json values=json::object();
    for (const auto& action:actions()) {
        const auto name=action.get<std::string>(); auto properties=common;
        properties["action"]={{"const",name}};
        values[name]={{"type","object"},{"properties",std::move(properties)},{"required",json::array({"action"})}};
    }
    auto field=[&](const char* action,const char* name,json schema,bool required=false) {
        if (!values.contains(action)) return;
        values[action]["properties"][name]=std::move(schema);
        if (required) values[action]["required"].push_back(name);
    };
    const json text={{"type","string"}},flag={{"type","boolean"}};
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    field("objectLibrary.migrateSharedHelpers","dryRun",flag);
    for (const auto* action:{"studio.planEditOrigins","studio.applyEditOrigins"}) {
        field(action,"projectRoot",text,true);
        field(action,"sceneId",text,true);
        field(action,"expectedGeneration",unsignedValue,true);
    }
    field("studio.applyEditOrigins","expectedPlanToken",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}},true);
    for (const auto* key:{"sceneId","id","instanceId","controlId"}) field("studio.restoreDetailOpenEffect",key,text,true);
    field("studio.restoreDetailOpenEffect","expectedGeneration",unsignedValue,true);
    field("studio.restoreDetailOpenEffect","detailId",unsignedValue,true);
    field("studio.restoreDetailOpenEffect","expectedHash",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}},true);
    field("asset.prepareResources","projectRoot",text,true);
    field("asset.prepareResources","asset",text);
    field("asset.prepareResources","assetId",text);
    field("asset.refreshResources","preparedPath",text);
    field("asset.refreshResources","projectRoot",text);
    field("asset.refreshResources","assetId",text);
    field("asset.refreshResources","sourceOnly",flag);
    field("asset.refreshResources","expectedEditModeBaseHash",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}});
    field("asset.refreshResources","presetId",text);
    field("asset.refreshResources","expectedPresetHash",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}});
    field("asset.setImageSource","projectRoot",text,true);
    field("asset.setImageSource","assetId",text,true);
    field("asset.setImageSource","path",text,true);
    field("asset.setImageSource","sceneId",text,true);
    field("asset.setImageSource","expectedGeneration",unsignedValue,true);
    field("asset.setImageSource","targetIds",{{"type","array"},{"minItems",1},{"maxItems",stateLimits::objects},{"uniqueItems",true},{"items",unsignedValue}},true);
    values["asset.refreshResources"]["oneOf"]=json::array({
        json{{"required",json::array({"preparedPath"})}},
        json{{"required",json::array({"projectRoot","assetId"})}}});
    values["asset.refreshResources"]["if"]={{"required",json::array({"expectedEditModeBaseHash"})}};
    values["asset.refreshResources"]["then"]={{"required",json::array({"preparedPath","assetId","sceneId","expectedGeneration"})},
        {"properties",{{"sourceOnly",{{"const",false}}}}}};
    field("studio.inspectParticle","sceneId",text,true);
    field("studio.inspectParticle","expectedGeneration",unsignedValue,true);
    field("studio.inspectParticle","objectId",unsignedValue,true);
    for (const auto* action:{"scene.particleDefinition","scene.particlePlayback"}) {
        field(action,"sceneId",text,true);field(action,"expectedGeneration",unsignedValue,true);
    }
    field("scene.particleDefinition","operation",{{"enum",json::array({"save","remove"})}},true);
    for (const auto* key:{"id","name","scriptId"}) field("scene.particleDefinition",key,text);
    field("scene.particleDefinition","config",{{"type","object"}});
    field("scene.particleDefinition","objectId",unsignedValue);
    field("scene.particlePlayback","objectId",unsignedValue,true);
    field("scene.particlePlayback","particleId",text,true);
    field("scene.particlePlayback","playOnClick",flag,true);
    for (const auto* action:{"scene.audioPlaylist","scene.audioPlayback"}) {
        field(action,"sceneId",text,true);field(action,"expectedGeneration",unsignedValue,true);
    }
    field("scene.audioPlaylist","operation",{{"enum",json::array({"save","remove"})}},true);
    field("scene.audioPlaylist","id",text,true);
    for (const auto* key:{"name","scriptId"}) field("scene.audioPlaylist",key,text);
    field("scene.audioPlaylist","tracks",{{"type","array"},{"minItems",1},{"maxItems",256},{"items",text}});
    field("scene.audioPlayback","objectId",unsignedValue,true);
    field("scene.audioPlayback","playlistId",text,true);
    field("scene.audioPlayback","playOnClick",flag,true);
#endif
    field("scene.reorderObjects","sceneId",text,true);
    field("scene.reorderObjects","expectedGeneration",unsignedValue,true);
    field("scene.reorderObjects","targetIds",{{"type","array"},{"minItems",1},{"maxItems",stateLimits::objects},{"items",unsignedValue}},true);
    field("scene.reorderObjects","operation",{{"enum",json::array({"step-forward","to-front","step-backward","to-back"})}},true);
    field("scene.setSlotItemComponents","sceneId",text,true);
    field("scene.setSlotItemComponents","expectedGeneration",unsignedValue,true);
    field("scene.setSlotItemComponents","containerId",unsignedValue,true);
    field("scene.setSlotItemComponents","pairs",{{"type","array"},{"minItems",1},{"maxItems",stateLimits::objects/2},
        {"items",{{"type","object"},{"additionalProperties",false},{"required",json::array({"slotId","itemId"})},
            {"properties",{{"slotId",unsignedValue},{"itemId",unsignedValue}}}}}},true);
    field("scene.copyImageComponent","sceneId",text,true);
    field("scene.copyImageComponent","expectedGeneration",unsignedValue,true);
    field("scene.copyImageComponent","containerId",unsignedValue);
    field("scene.copyImageComponent","sourceId",unsignedValue,true);
    field("scene.copyImageComponent","requireCompleteSiblingScope",flag);
    field("scene.copyImageComponent","targetIds",{{"type","array"},{"minItems",1},
        {"maxItems",stateLimits::objects-1},{"uniqueItems",true},{"items",unsignedValue}},true);
    field("scene.editComponents","sceneId",text,true);
    field("scene.removeObjects","sceneId",text,true);
    field("scene.removeObjects","expectedGeneration",unsignedValue,true);
    field("scene.removeObjects","targetIds",{{"type","array"},{"minItems",1},
        {"maxItems",stateLimits::objects},{"uniqueItems",true},{"items",unsignedValue}},true);
    field("scene.editComponents","expectedGeneration",unsignedValue,true);
    field("scene.editComponents","targetIds",{{"type","array"},{"minItems",1},
        {"maxItems",stateLimits::objects},{"uniqueItems",true},{"items",unsignedValue}},true);
    field("scene.editComponents","operation",{{"enum",json::array({"patchFields","copyFromSource","setAnimationClip","applyAnimationPreset"})}},true);
    json animationTriggers=json::array();
    for (unsigned i=0;i<static_cast<unsigned>(AnimationTrigger::Count);++i)
        animationTriggers.push_back(std::string(animationTriggerKey(static_cast<AnimationTrigger>(i))));
    field("scene.editComponents","trigger",{{"enum",std::move(animationTriggers)}});
    field("scene.editComponents","clip",{{"type","object"}});
    field("scene.editComponents","presetId",text);
    const json componentPatch={{"type","object"},{"additionalProperties",false},
        {"required",json::array({"field","value"})},
        {"properties",{{"field",{{"enum",batch_command::fieldNames()}}},{"value",json::object()}}}};
    field("scene.editComponents","patches",{{"type","array"},{"minItems",1},{"maxItems",stateLimits::objects},
        {"items",componentPatch}});
    field("scene.editComponents","component",{{"enum",json::array({"image"})}});
    field("scene.editComponents","sourceId",unsignedValue);
    field("scene.editComponents","containerId",unsignedValue);
    field("scene.editComponents","includeCommonSize",flag);
    field("scene.editComponents","requireCompleteSiblingScope",flag);
    field("scene.component","sceneId",text,true);
    field("scene.component","expectedGeneration",unsignedValue,true);
    field("scene.component","objectId",unsignedValue,true);
    json componentTypes=json::array();
    for (const auto& descriptor:componentDescriptors) componentTypes.push_back(descriptor.commandKey);
    field("scene.component","type",{{"enum",std::move(componentTypes)}},true);
    field("scene.component","operation",{{"enum",json::array({"add","update","remove","set-enabled"})}},true);
    field("scene.component","value",{{"type","object"}});
    field("scene.component","updateMs",{{"anyOf",json::array({json{{"type","integer"},{"minimum",-1},{"maximum",86'400'000}},
        json{{"type","string"},{"pattern","^(-1|[0-9]+)$"}}})}});
    field("scene.setImageFilterMode","sceneId",text,true);
    field("scene.setImageFilterMode","expectedGeneration",unsignedValue,true);
    field("scene.setImageFilterMode","objectId",unsignedValue,true);
    field("scene.setImageFilterMode","mode",{{"enum",json::array({"smooth","nearest"})}},true);
    field("scene.setImageNineSlice","sceneId",text,true);
    field("scene.setImageNineSlice","expectedGeneration",unsignedValue,true);
    field("scene.setImageNineSlice","objectId",unsignedValue,true);
    field("scene.setImageNineSlice","enabled",flag,true);
    const json sliceInset={{"type","integer"},{"minimum",0},{"maximum",std::numeric_limits<std::uint32_t>::max()}};
    for (const auto* edge:{"left","top","right","bottom"}) field("scene.setImageNineSlice",edge,sliceInset,true);
    field("scene.setImageNineSlice","borderDensity",{{"type","number"},{"minimum",0.0},{"maximum",100.0}},false);
    for (const auto* action:{"asset.rename","preset.rename","asset.favorite","preset.favorite","asset.reorder","preset.reorder", "asset.delete","preset.delete",
        "preset.update","preset.planApply","preset.apply","preset.openForEditing","preset.duplicate","preset.exportLocal","preset.exportBundle","asset.add","asset.update","asset.applyLayout","asset.saveRevision","asset.saveLayout","asset.saveSceneRevision","asset.openForEditing","asset.inspectEditable","asset.exportLocal"}) field(action,"id",text,true);
    for (const auto* action:{"asset.openForEditing","preset.openForEditing"})
        field(action,"decision",{{"enum",json::array({"save","discard","cancel"})}});
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    field("studio.openBlankScene","decision",{{"enum",json::array({"save","discard","cancel"})}});
    field("studio.openBlankScene","confirmAssetChangesToken",text);
#endif
    for (const auto* action:{"asset.exportLocal","preset.exportLocal","preset.exportBundle"}) {
        field(action,"path",text,true);
        field(action,"devRevision",text);
    }
    field("asset.importSource","path",text,true);
    field("asset.importSource","expectedInstalledHash",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}});
    field("preset.importSource","path",text,true);
    field("preset.importSource","restoreDeletedHash",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}});
    field("app.applyBundledPreset","path",text,true);
    field("asset.inspectEditable","revision",{{"type","integer"},{"minimum",1},{"maximum",stateLimits::revisions}});
    for (const auto* action:{"asset.favorite","preset.favorite"}) field(action,"value",flag,true);
    for (const auto* action:{"asset.reorder","preset.reorder"}) field(action,"beforeId",text);
    for (const auto* action:{"asset.rename","preset.rename","preset.save","preset.saveEmpty","asset.saveSelection"}) field(action,"name",text,true);
    for (const auto* action:{"preset.save","preset.saveEmpty","preset.update","asset.importImage","asset.saveSelection","asset.saveRevision","asset.saveLayout"}) {
        if (!values.contains(action)) continue;
        if (!values[action]["properties"].contains("name")) field(action,"name",text);
        field(action,"description",text);
    }
    field("preset.update","devRevision",{{"type","string"},{"pattern","^r1\\.dev\\.[1-9][0-9]*$"}},true);
    field("preset.update","hash",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}},true);
    for (const auto* action:{"preset.save","preset.saveEmpty","preset.update"})
        field(action,"settings",{{"type",json::array({"object","null"})}});
    field("asset.saveRevision","userControls",{{"type","array"},{"maxItems",256},{"items",{{"type","object"}}}});
    field("userEdit.set","instanceId",text,true);
    field("userEdit.set","controlId",text,true);
    const json launchPath={{"type","string"},{"minLength",1},{"maxLength",stateLimits::stringUnits}};
    const json launchObjects=json::array({
        json{{"type","object"},{"additionalProperties",false},{"required",json::array({"type","name"})},
            {"properties",{{"type",{{"const","detailScene"}}},{"name",launchPath}}}},
        json{{"type","object"},{"additionalProperties",false},{"required",json::array({"type","path"})},
            {"properties",{{"type",{{"enum",json::array({"file","folder","url"})}}},{"path",launchPath}}}},
        json{{"type","object"},{"additionalProperties",false},{"required",json::array({"type","path","shellId"})},
            {"properties",{{"type",{{"const","application"}}},{"path",launchPath},
                {"shellId",{{"type","array"},{"minItems",2},{"maxItems",stateLimits::pidlBytes},
                    {"items",{{"type","integer"},{"minimum",0},{"maximum",255}}}}}}}}});
    field("userEdit.set","value",{{"type",json::array({"string","number","boolean","object","null"})},
        {"if",{{"type","object"}}},{"then",{{"oneOf",launchObjects}}}},true);
    field("userEdit.set","resetResourceOverride",flag);
    field("userEdit.set","sceneId",text,true);
    field("userEdit.set","expectedGeneration",unsignedValue,true);
    field("preset.planApply","devRevision",text);
    field("preset.planExport","id",text,true);
    field("preset.planExport","devRevision",text);
    field("preset.exportLocal","hash",{{"type","string"},{"pattern","^[0-9a-f]{64}$"}});
    for (const auto* fieldName:{"objectLibraryIds","detailSceneIds"})
        field("preset.exportLocal",fieldName,{{"type","array"},{"maxItems",stateLimits::objects},{"items",text}});
    field("preset.apply","devRevision",text);
    field("preset.apply","planToken",text);
    field("preset.duplicate","devRevision",text);
    field("preset.duplicate","name",text);
    const json assetUpdateDigest={{"type","string"},{"pattern","^[0-9a-f]{64}$"}};
    const json assetUpdateTarget={{"type","object"},{"additionalProperties",false},
        {"required",json::array({"assetId","devRevision","hash"})},
        {"properties",{{"assetId",text},{"devRevision",{{"type","string"},{"pattern","^r1\\.dev\\.[1-9][0-9]*$"}}},
            {"hash",assetUpdateDigest}}}};
    for (const auto* action:{"asset.planUpdateAll","asset.updateAll"}) {
        field(action,"id",text,true);
        field(action,"sceneId",text,true);
        field(action,"expectedGeneration",unsignedValue,true);
        field(action,"targetPin",assetUpdateTarget,true);
        field(action,"path",text);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        field(action,"expectedInstalledHash",assetUpdateDigest);
#endif
    }
    field("asset.updateAll","planToken",assetUpdateDigest,true);
    for (const auto* action:{"asset.update","asset.applyLayout","asset.saveRevision","asset.saveLayout","asset.removeInstance"}) field(action,"instanceId",text);
    field("asset.removeInstance","id",text);
    for (const auto* action:{"asset.add","asset.update","asset.applyLayout"}) {
        field(action,"revision",{{"type","integer"},{"minimum",1},{"maximum",stateLimits::revisions}});
        field(action,"layoutId",text);
    }
    field("asset.update","mode",{{"enum",json::array({"preserve","layout"})}});
    field("asset.importImage","path",text,true);
    field("asset.importLocal","path",text,true);
    field("asset.importLocal","catalogOnly",flag);
    field("preset.importLocal","path",text,true);
    for (const auto* key:{"path","assetId","sceneId"}) field("asset.editorLayouts.apply",key,text,true);
    field("asset.editorLayouts.apply","expectedGeneration",unsignedValue,true);
    for (const auto* action:{"asset.script.add","asset.script.rename","asset.script.renamePrefab","asset.script.reorder","asset.script.remove","asset.script.move","asset.script.setUserControls","asset.script.setComponentControls","asset.script.setCommonOptions"}) {
        field(action,"sceneId",text,true);field(action,"expectedGeneration",unsignedValue,true);
        if (std::string_view(action)!="asset.script.reorder") field(action,"scriptId",text,true);
    }
    field("asset.script.add","path",text,true);field("asset.script.rename","path",text,true);
    field("asset.script.renamePrefab","prefabId",text,true);
    field("asset.script.renamePrefab","prefabName",{{"type","object"},{"properties",{{"ko-KR",text},{"en-US",text}}},
        {"required",json::array({"ko-KR","en-US"})},{"additionalProperties",false}},true);
    field("asset.script.reorder","scriptIds",{{"type","array"},{"minItems",1},{"maxItems",256},{"uniqueItems",true},{"items",text}},true);
    field("asset.script.move","objectIds",{{"type","array"},{"maxItems",stateLimits::objects},{"uniqueItems",true},{"items",unsignedValue}});
    field("asset.script.setUserControls","userControls",{{"type","array"},{"maxItems",256}},true);
    field("asset.script.setCommonOptions","commonOptions",{{"type","array"},{"maxItems",256}},true);
    for (const auto* key:{"instanceId","optionId","sceneId"}) field("asset.commonOption.set",key,text,true);
    field("asset.commonOption.set","expectedGeneration",unsignedValue,true);
    field("asset.commonOption.set","value",{{"type","number"}},true);
    for (const auto* key:{"path","output","expectedManifestSha256"}) field("asset.recompileSource",key,text,true);
    field("asset.recompileSource","expectedScripts",{{"type","array"},{"maxItems",256}},true);
    for (const auto* key:{"assets","presets","scenes"})
        field("asset.validatePrepared",key,{{"type","array"},{"maxItems",4096},{"items",text}},true);
    field("asset.script.setComponentControls","componentControls",{{"type","array"},{"maxItems",64}},true);
    field("scene.setupClock","sceneId",text,true);
    field("scene.setupClock","expectedGeneration",unsignedValue,true);
    field("scene.setupClock","contentPath",text,true);
    field("scene.setupClock","panelPath",text,true);
    field("scene.assignAirIndicator","sceneId",text,true);
    field("scene.assignAirIndicator","expectedGeneration",unsignedValue,true);
    field("scene.assignAirIndicator","rootId",unsignedValue,true);
    field("scene.configureSlotHighlights","groupId",unsignedValue,true);
    field("scene.configureSlotHighlights","highlightId",unsignedValue,true);
    field("scene.configureSlotHighlights","ensureSlotComponents",flag,true);
    field("scene.configureObjectGroup","groupId",unsignedValue,true);
    field("scene.configureObjectGroup","templateId",unsignedValue,true);
    for (const auto* name:{"countX","countY"})
        field("scene.configureObjectGroup",name,{{"type","integer"},{"minimum",1},{"maximum",(std::numeric_limits<unsigned>::max)()}},true);
    for (const auto* name:{"spaceX","spaceY"})
        field("scene.configureObjectGroup",name,{{"type","number"}},true);
    field("scene.configureObjectGroup","templateAsObject",flag);
    field("scene.configureObjectGroup","scriptId",text);
    field("asset.add","x",{{"type","number"}}); field("asset.add","y",{{"type","number"}});
    for (const auto* action:{"app.operation","app.cancel"}) field(action,"targetRequestId",text,true);
    field("app.recover","source",{{"enum",json::array({"catalog","snapshot","journal","environment"})}},true);
    field("app.recover","path",text);
    field("app.recover","settings",{{"type","object"},{"properties",{
        {"language",{{"enum",json::array({"system","ko-KR","en-US"})}}},
        {"appearance",{{"enum",json::array({"system","light","dark"})}}},
        {fullscreenPlaybackField,{{"enum",json::array({"continue","pause","stop"})}}},
        {"fps",{{"type","integer"},{"minimum",PlaybackSettings::minimumFps},{"maximum",PlaybackSettings::maximumFps}}}}}});
    field("app.recover","navigation",{{"type","object"}});
    field("settings.edit","field",{{"enum",json::array({"fps","language","appearance","debugLogging",fullscreenPlaybackField})}},true);
    field("settings.edit","value",{{"type",json::array({"string","integer","boolean"})}},true);
    return values;
}
// Session execution controls deliberately stay outside actions()/operationInputs:
// offline profile commands cannot own a running loop's phase or native binding.
json liveOperationInputs() {
    const json unsignedValue={{"anyOf",json::array({json{{"type","integer"},{"minimum",0}},
        json{{"type","string"},{"pattern","^[0-9]+$"}}})}};
    const json positiveValue={{"anyOf",json::array({json{{"type","integer"},{"minimum",1}},
        json{{"type","string"},{"pattern","^0*[1-9][0-9]*$"}}})}};
    const json owner={{"type","object"},{"additionalProperties",false},
        {"required",json::array({"sceneId","sceneEpoch","objectId","configGeneration","executionGeneration"})},
        {"properties",{{"sceneId",{{"type","string"},{"minLength",1}}},{"sceneEpoch",unsignedValue},
            {"objectId",positiveValue},{"configGeneration",positiveValue},{"executionGeneration",positiveValue}}}};
    const json controlOperations=json::array({"start","pause","resume","stop","restart"});
    const json loop={{"type","object"},
        {"required",json::array({"action","requestId","sceneId","sceneEpoch","objectId","operation"})},
        {"properties",{{"action",{{"const","scene.animationLoop"}}},
            {"requestId",{{"type","string"},{"minLength",1},{"maxLength",256},{"pattern","^[^\\u0000]+$"}}},
            {"sceneId",{{"type","string"},{"minLength",1}}},{"sceneEpoch",unsignedValue},{"objectId",positiveValue},
            {"operation",{{"enum",json::array({"query","start","pause","resume","stop","restart"})}}},
            {"owner",owner},{"commandGeneration",positiveValue}}},
        {"oneOf",json::array({json{{"properties",{{"operation",{{"const","query"}}}}}},
            json{{"properties",{{"operation",{{"enum",controlOperations}}}}},
                {"required",json::array({"owner","commandGeneration"})}}})}};
    return {{"scene.animationLoop",loop}};
}
LibraryWorkResult waitResult(LibraryService& service) {
    for (;;) {
        if (auto result=service.take()) return std::move(*result);
        if (service.stopped()) throw HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
        service.waitForResult(std::chrono::milliseconds(250));
    }
}
json operation(const LibraryWorkResult& result) {
    return {{"requestId",result.requestId},{"action",result.command.value("action",std::string{})},{"phase",result.phase},
        {"terminal",result.terminal},{"durable",result.durable},{"committedRevision",result.committedRevision},
        {"status",result.result.status},{"hresult",static_cast<std::int32_t>(result.result.code)},
        {"message",utf8(result.result.message)},{"errorCode",result.result.errorCode},
        {"conflicts",result.result.conflicts},{"diagnostics",result.result.diagnostics}};
}
json snapshot(const LibraryWorkResult& result,const ProbeState& scene,HRESULT sceneCode=S_OK) {
    auto model=result.model;
    const bool recoveryRequired=model.contains("recovery") && model["recovery"].is_object() && model["recovery"].value("required",false);
    for (const auto* list:{"assets","presets"}) if (model.contains(list)) for (auto& entry:model[list]) entry.erase("thumbnail");
    auto settings=result.settings;
    if (!settings.contains("fps")) settings["fps"]=scene.framesPerSecond;
    json objects=json::array(),links=json::array(),instances=json::array();
    for (const auto& object:scene.objects) {
        json value={{"id",object.id},{"name",utf8(object.name)},{"x",object.transform.x},{"y",object.transform.y},
            {"scale",object.transform.scale},{"rotation",object.transform.rotation},{"active",object.transform.active},
            {"hasImage",object.basic.image.has_value()},{"outlineEnabled",object.basic.outline && object.basic.outline->enabled}};
        value["components"]={{"basic",json::array()},{"custom",json::array()},{"enabled",json::object()}};
        for (const auto& descriptor:componentDescriptors) if (hasComponent(object,descriptor.type))
        {
            value["components"][descriptor.category==ComponentCategory::Basic?"basic":"custom"].push_back(componentTypeKey(descriptor.type));
            value["components"]["enabled"][componentTypeKey(descriptor.type)]=object.componentEnabled(descriptor.type);
        }
        value["sortingLayer"]=static_cast<unsigned>(object.transform.sortingLayer); value["orderInLayer"]=object.transform.loadOrder;
        value["leftClickAllowed"]=object.transform.leftClickAllowed; value["dragAllowed"]=object.transform.dragAllowed;
        value["rightClickAllowed"]=object.transform.rightClickAllowed; value["dragEnabled"]=object.transform.dragEnabled;
        value["transparentClickThrough"]=object.transform.transparentClickThrough;
        value["blockEditInput"]=object.transform.blockEditInput;
        value["hoverEnabled"]=object.transform.hoverEnabled;
        value["position"]=static_cast<unsigned>(object.transform.position);
        value["behindDesktopIcons"]=object.transform.behindDesktopIcons;
        value["inputRegion"]={{"width",object.transform.width},{"height",object.transform.height}};
        value["resizePivotX"]=static_cast<unsigned>(object.transform.resizePivotX);
        value["resizePivotY"]=static_cast<unsigned>(object.transform.resizePivotY);
        value["updateMs"]=object.transform.updateMs;
        if (object.basic.audioPlayback) value["audioPlayback"]=audioPlaybackJson(*object.basic.audioPlayback);
        if (object.basic.particlePlayback) value["particlePlayback"]=particlePlaybackJson(*object.basic.particlePlayback);
        if (object.basic.animation) {
            const auto profile=[](const TransitionProfile& p) { return json{{"ease",static_cast<unsigned>(p.ease)},
                {"delayMs",p.delayMs},{"durationMs",p.durationMs}}; };
            value["animation"]={{"show",profile(object.basic.animation->show)},
                {"value",profile(object.basic.animation->value)},
                {"release",profile(object.basic.animation->release)}};
            if (object.basic.animation->showStartScale!=defaultShowStartScale)
                value["animation"]["showStartScale"]=object.basic.animation->showStartScale;
            if (object.basic.animation->releaseEndScale!=1)
                value["animation"]["releaseEndScale"]=object.basic.animation->releaseEndScale;
            if (!object.basic.animation->clips.empty())
                value["animation"]["clips"]=animationClipsJson(object.basic.animation->clips);
        }
        if (object.basic.childSize) {
            const auto& binding=*object.basic.childSize;
            value["childSize"]={{"childId",stateWireUnsigned(binding.childId)},
                {"widthEnabled",binding.widthEnabled},{"heightEnabled",binding.heightEnabled},
                {"widthOffset",binding.widthOffset},{"heightOffset",binding.heightOffset}};
        }
        value["clockFace"]=object.custom.clock.has_value();
        if (object.custom.clockText) value["clockText"]={{"use24Hour",object.custom.clockText->use24Hour},
            {"showAmPm",object.custom.clockText->showAmPm}};
        if (object.basic.image) {
            value["pixelGrid"]=object.basic.image->pixelGrid;
            value["imageFilterMode"]=object.basic.image->filterMode==ImageFilterMode::Nearest?"nearest":"smooth";
            const auto& slice=object.basic.image->nineSlice;
            value["nineSlice"]={{"enabled",slice.enabled},{"left",slice.left},{"top",slice.top},
                {"right",slice.right},{"bottom",slice.bottom},{"borderDensity",slice.borderDensity}};
            if (slice.borderMode==ImageNineSliceBorderMode::FitShorterAxis)
                value["nineSlice"]["borderMode"]="fit-shorter-axis";
        }
        if (object.basic.outline) {
            const auto& outline=object.basic.outline->options;
            value["outline"]={{"color",outline.value.color},{"width",outline.value.width},{"widthUnit","percent"},
                {"explicitOptions",outline.explicitOptions}};
        }
        if (object.basic.text) {
            value["text"]=textJson(*object.basic.text);
            // Match image snapshot privacy: expose font identity/status, not its source/profile location.
            value["text"]["font"].erase("path");
            value["text"]["font"]["embedded"]=!object.basic.text->font.path.empty();
        }
        if (object.basic.rectangle) {
            const auto& rectangle=*object.basic.rectangle;
            value["rectangle"]={{"width",rectangle.width},{"height",rectangle.height},{"color",rectangle.color},
                {"opacity",rectangle.opacity},{"fillViewport",rectangle.fillViewport}};
        }
        if (object.basic.editExposure) value["editExposure"]=editExposureJson(*object.basic.editExposure);
        const auto* objectAction=object.basic.clickAction?&*object.basic.clickAction:nullptr;
        if (objectAction && isObjectAction(*objectAction)) if (const auto target=parseObjectAction(objectAction->path))
            value["objectAction"]={{"targetId",target->id},{"mode",target->mode==ObjectActionMode::Enable?"on":target->mode==ObjectActionMode::Disable?"off":"toggle"}};
        if (const auto* item=object.item()) {
            value["itemName"]=utf8(item->name);
            const auto* binding=objectAction;
            value["personalBinding"]={{"present",binding && (!binding->path.empty() || !binding->shellId.empty())},
                {"type",static_cast<unsigned>(binding?binding->type:LaunchType::Text)},
                {"confirmBeforeRun",binding && binding->confirmBeforeRun}};
        }
        if (const auto* group=object.custom.objectGroup?&*object.custom.objectGroup:nullptr) {
            json cells=json::array();
            for (const auto& [cell,id]:group->cells) cells.push_back({{"x",cell.x},{"y",cell.y},{"objectId",stateWireUnsigned(id)}});
            value["group"]={{"countX",group->countX},{"countY",group->countY},{"spaceX",group->spaceX},{"spaceY",group->spaceY},
                {"templateId",stateWireUnsigned(group->templateId)},{"cellWidth",group->cellWidth},{"cellHeight",group->cellHeight},
                {"cells",std::move(cells)}};
            if (group->hoverLayout) value["group"]["hoverLayout"]={
                {"radius",group->hoverLayout->radius},{"extraSpacing",group->hoverLayout->extraSpacing}};
        }
        if (object.custom.slotPresentation) {
            const auto& rule=*object.custom.slotPresentation;
            value["slotPresentation"]={{"sourceGroupId",rule.sourceGroupId?
                json(stateWireUnsigned(*rule.sourceGroupId)):json(nullptr)},
                {"sourceEnabled",rule.sourceEnabled},{"itemScale",rule.itemScale}};
        }
        if (const auto* slot=object.custom.slot?&*object.custom.slot:nullptr) {
            if (slot->cell) value["cell"]={{"x",slot->cell->x},{"y",slot->cell->y}};
        }
        if (object.basic.hoverSend) value["hoverTargets"]=object.basic.hoverSend->targetIds;
        if (object.basic.hoverFeedback) value["hoverFeedback"]=hoverFeedbackJson(*object.basic.hoverFeedback);
        if (object.custom.item && object.custom.item->tooltip) {
            const auto& tooltip=*object.custom.item->tooltip;
            value["itemTooltip"]=itemTooltipJson(tooltip);
            value["itemTooltip"]["displayObjectId"]=stateWireUnsigned(tooltip.displayObjectId);
            value["itemTooltip"]["textObjectId"]=stateWireUnsigned(tooltip.textObjectId);
        }
        if (object.basic.hoverReceive) {
            value["hoverReceiveKind"]=object.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay?"slot-item-text":
                object.basic.hoverReceive->kind==HoverReceiveKind::HoverDisplay?"hover-display":"receive-only";
            value["hoverDisplayMode"]=object.basic.hoverReceive->mode==HoverDisplayMode::FollowHoveredObject?"follow-hovered":
                object.basic.hoverReceive->mode==HoverDisplayMode::FollowHoveredX?"follow-hovered-x":"fixed";
        }
        objects.push_back(std::move(value));
    }
    for (const auto& link:scene.links) links.push_back({{"parent",link.parent},{"child",link.child}});
    json metadataDiagnostics=json::array();
    if (!scene.libraryMetadata.empty()) try {
        const auto metadata=json::parse(scene.libraryMetadata);
        for (const auto& instance:metadata.value("instances",json::array())) {
            json value=json::object();
            for (const auto* field:{"id","assetId","revision","hash","layoutId","elements","tombstones","nextStableId","deletedElements","attachments","ownership","contentContract"})
                if (instance.contains(field)) value[field]=instance[field];
            instances.push_back(std::move(value));
        }
    } catch (...) { metadataDiagnostics.push_back({{"domain","scene-metadata"},{"status","invalid"}}); }
    json audioPlaylists=json::array();
    for (const auto& value:scene.audio.playlists) audioPlaylists.push_back(audioPlaylistJson(value));
    json particles=json::array(),particleEvents=json::array();
    for (const auto& definition:scene.particleDefinitions) {
        auto value=assetParticleDefinitionJson(definition);
        value["config"].erase("imagePath");value["config"]["hasImage"]=!definition.config.imagePath.empty();
        particles.push_back(std::move(value));
    }
    for (const auto& event:scene.eventBindings) particleEvents.push_back(particleEventBindingJson(event));
    for (const auto& event:scene.audio.events) particleEvents.push_back(audioEventJson(event));
    return {{"library",std::move(model)},{"settings",std::move(settings)},
        {"scene",{{"audioPlaylists",std::move(audioPlaylists)},{"particleDefinitions",std::move(particles)},{"eventBindings",std::move(particleEvents)},{"sceneId",scene.sceneId},{"generation",scene.generation},{"nextObjectId",scene.nextObjectId},
            
            {"objects",std::move(objects)},{"links",std::move(links)},{"instances",std::move(instances)},
            {"selectedId",scene.selectedId},{"writable",SUCCEEDED(sceneCode) && !recoveryRequired},
            {"hresult",static_cast<std::int32_t>(sceneCode)},{"diagnostics",std::move(metadataDiagnostics)},
            {"budget",{{"sceneBytes",stateLimits::sceneBytes},{"metadataBytes",stateLimits::metadataBytes},
                {"objects",stateLimits::objects},{"links",stateLimits::links}}}}}};
}
void writeResponse(const std::filesystem::path& path,const json& response) {
    auto temporary=path; temporary+=L".pending";
    const auto data=response.dump(2);
    if (data.size()>MAXDWORD) throw E_INVALIDARG;
    const auto file=CreateFileW(profile_detail::ioPath(temporary).c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    DWORD written{};
    const bool saved=WriteFile(file,data.data(),static_cast<DWORD>(data.size()),&written,nullptr) && written==data.size() && FlushFileBuffers(file);
    const auto error=GetLastError(); CloseHandle(file);
    if (!saved) { DeleteFileW(profile_detail::ioPath(temporary).c_str()); throw HRESULT_FROM_WIN32(error?error:ERROR_WRITE_FAULT); }
    if (!MoveFileExW(profile_detail::ioPath(temporary).c_str(),profile_detail::ioPath(path).c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        const auto moveError=GetLastError(); DeleteFileW(profile_detail::ioPath(temporary).c_str()); throw HRESULT_FROM_WIN32(moveError);
    }
}
}
int runInternalCommand(int count,wchar_t** args) {
    std::filesystem::path inputPath,outputPath,statePath;
    for (int at=1;at<count;++at) {
        const std::wstring flag=args[at];
        if (at+1>=count) return 2;
        if (flag==L"--command-file") inputPath=args[++at];
        else if (flag==L"--command-result") outputPath=args[++at];
        else if (flag==L"--probe-state-file") statePath=args[++at];
        else return 2;
    }
    if (inputPath.empty() || outputPath.empty()) return 2;
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    json response; int exitCode=1; std::string request,action;
    try {
        if (FAILED(com)) throw com;
        request=commandRequestId();
        if (!runtime::supportedOperatingSystem()) throw HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION);
        if (statePath.empty()) {
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
            statePath=favoritesPath().parent_path()/L"studio"/L"probe-state.bin";
#else
            statePath=favoritesPath().parent_path()/L"probe-state.bin";
#endif
        }
        statePath=profile_detail::normalized(statePath);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        statePath=checkedStudioStatePath(statePath);
#endif
        const auto root=statePath.parent_path();
        LoggingSystem::instance().initialize(root);
        RuntimeLock lock(root);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        pinPreservedParticleTemplateImages(root);
#endif
        if (std::filesystem::file_size(profile_detail::ioPath(inputPath))>stateLimits::environmentBytes) throw E_INVALIDARG;
        std::ifstream input(profile_detail::ioPath(inputPath),std::ios::binary); auto command=json::parse(input);
        if (!command.is_object()) throw E_INVALIDARG;
        if (command.contains("requestId")) {
            if (!command["requestId"].is_string() || !validRequestIdentity(command["requestId"].get_ref<const std::string&>())) throw E_INVALIDARG;
            request=command["requestId"].get<std::string>();
        }
        command["requestId"]=request;
        action=command.value("action",std::string{}); const auto supported=actions();
        const auto live=json::array({"scene.history","scene.undo","scene.redo","scene.animationLoop"});
        const bool liveOnly=std::find(live.begin(),live.end(),action)!=live.end();
        if (std::find(supported.begin(),supported.end(),action)==supported.end() && !liveOnly &&
            action!="scene.setOrdersInLayer") throw E_NOTIMPL;
        if (command.contains("contentContract")) throw E_ACCESSDENIED;
        if ((action=="preset.save" || action=="preset.saveEmpty" || action=="preset.update") &&
            (command.contains("assetPins") || command.contains("layoutMode") ||
                command.contains("instanceIds") || command.contains("controlOverrides"))) throw E_INVALIDARG;
        if (action=="scene.setOrdersInLayer") {
            response={{"ok",false},{"errorCode","ORDER_MANAGED"},{"hresult",static_cast<std::int32_t>(E_ACCESSDENIED)},
                {"message","Order In Layer is managed; use scene.reorderObjects."},{"requestId",request},{"terminal",true}};
            exitCode=1;
        } else if (action=="app.commands") {
            response={{"ok",true},{"actions",supported},{"operations",operationInputs()},{"liveActions",live},
                {"liveOperations",liveOperationInputs()}};
            response["animationPresets"]=animationPresetCatalog();
        }
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        else if (action=="studio.inspectParticle") {
            const auto loaded=loadProbeState(statePath);
            if (FAILED(loaded.code)) throw loaded.code;
            if (!loaded.found || !loaded.writable) throw E_ACCESSDENIED;
            const auto& current=loaded.state;
            if (!command.contains("sceneId") || !command.at("sceneId").is_string() ||
                !command.contains("expectedGeneration") || !command.contains("objectId")) throw E_INVALIDARG;
            if (command.at("sceneId").get<std::string>()!=current.sceneId ||
                stateUnsigned(command.at("expectedGeneration"))!=current.generation)
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            const auto objectId=stateUnsigned(command.at("objectId"));
            const auto object=std::find_if(current.objects.begin(),current.objects.end(),
                [&](const auto& entry) { return entry.id==objectId; });
            if (object==current.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            const ParticleEmitterComponent* config=nullptr;
            std::string particleId;
            if (object->basic.particlePlayback) {
                particleId=object->basic.particlePlayback->particleId;
                const auto scope=assetParticleContext(current,objectId);
                const auto definition=std::find_if(current.particleDefinitions.begin(),current.particleDefinitions.end(),[&](const auto& value) {
                    return particleDefinitionInScope(value,scope) && value.id==particleId;
                });
                if (definition!=current.particleDefinitions.end()) config=&definition->config;
            }
            if (!config) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            response={{"ok",true},{"sceneId",current.sceneId},{"generation",stateWireUnsigned(current.generation)},
                {"objectId",stateWireUnsigned(objectId)},{"particleId",particleId},{"particleEmitter",particleEmitterJson(*config)}};
        }

#endif
        else if (liveOnly) response={{"ok",false},{"hresult",static_cast<std::int32_t>(E_NOTIMPL)},
            {"error","live_session_required"},{"message",action=="scene.animationLoop"?
                "Animation loop execution exists only in the running HUD session; use its native typed/JSON command path.":
                "Scene history exists only in the running HUD session; use its native typed/JSON command path."}};
        else {
            // Initialization resolves the profile journal before the CLI reads
            // the scene it will report or use as the base of a new command.
            LibraryService service(nullptr,0,root,statePath);
            auto result=waitResult(service);
            const auto startup=result.result.code;
            const auto recoveryStatus=result.model.find("recovery");
            const bool recoveryRequired=recoveryStatus!=result.model.end() && recoveryStatus->is_object() &&
                recoveryStatus->value("required",false);
            auto loaded=loadProbeState(statePath);
            const auto sceneCode=recoveryRequired && SUCCEEDED(loaded.code)?
                (FAILED(startup)?startup:E_ACCESSDENIED):loaded.code;
            // Read-only plans may be followed by a separate CLI process before
            // the first scene is saved. Both must identify the same empty scene.
            if (loaded.status==StateDomainStatus::Missing)
                loaded.state.sceneId=SUCCEEDED(sceneCode)?initialCliSceneId(statePath):std::string{};
            const bool diagnostic=action=="app.snapshot" || action=="app.recovery" || action=="app.operation" || action=="app.cancel" || action=="asset.inspectEditable";
            const bool recovery=action=="app.recover" || action=="library.recoverCatalog";
            const auto field=command.value("field",std::string{});
            const bool environmentOnly=action=="settings.edit" && (field=="language" || field=="appearance" || field=="fps" ||
                field=="debugLogging" || field==fullscreenPlaybackField);
            const bool catalogOnly=action=="asset.prepareResources" || (action=="asset.refreshResources" && command.value("sourceOnly",false)) ||
                action=="asset.rename" || action=="asset.favorite" || action=="asset.reorder" || action=="asset.delete" ||
                action=="preset.rename" || action=="preset.favorite" || action=="preset.reorder" || action=="preset.delete" ||
                action=="preset.importLocal" || action=="preset.duplicate" || action=="preset.planExport" || action=="preset.exportLocal" || action=="preset.exportBundle" ||
                action=="objectLibrary.migrateSharedHelpers" ||
                (action=="asset.importLocal" && command.value("catalogOnly",false)) ||
                action=="asset.importImage" || action=="asset.inspectEditable";
            if (FAILED(sceneCode) && !diagnostic && !recovery && !environmentOnly && !catalogOnly) throw sceneCode;
            auto current=std::move(loaded.state);
            // Mutating scene commands consume the same normalized candidate as
            // the normal restore path. Diagnostic reads retain original input.
            const bool editOrigins=action=="studio.planEditOrigins" || action=="studio.applyEditOrigins";
            if (!diagnostic && !recovery && !environmentOnly && !catalogOnly && !editOrigins)
                if (const auto code=normalizePointerPolicy(current);FAILED(code)) throw code;
            LoggingSystem::instance().setDebugLogging(result.settings.value("debugLogging",defaultDebugLogging()));
            try { logEvent(LogLevel::Info,"cli","request_received",{{"requestId",request},{"action",action},
                {"statePath",profile_detail::utf8(statePath.wstring())}}); } catch (...) {}
            if (result.settings.contains("fps")) current.framesPerSecond=result.settings["fps"].get<unsigned>();
            service.consume(result.requestId,result.internal);
            if (FAILED(startup) && !diagnostic && !recovery && action!="settings.edit") {
                response={{"ok",false},{"hresult",static_cast<std::int32_t>(startup)},{"message",utf8(result.result.message)},
                    {"errorCode",result.result.errorCode},
                    {"operation",operation(result)},{"snapshot",snapshot(result,current,sceneCode)}};
            } else {
                std::vector<ObjectId> selection;
                if (command.contains("selection")) {
                    const auto& values=command.at("selection");
                    if (!values.is_array() || values.size()>stateLimits::objects) throw E_INVALIDARG;
                    for (const auto& value:values) {
                        const auto id=stateUnsigned(value);
                        if (std::none_of(current.objects.begin(),current.objects.end(),[&](const auto& object){return object.id==id;})) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                        if (std::find(selection.begin(),selection.end(),id)==selection.end()) selection.push_back(id);
                    }
                } else if (std::any_of(current.objects.begin(),current.objects.end(),[&](const auto& object){return object.id==current.selectedId;})) selection.push_back(current.selectedId);
                command["selection"]=selection;
                if ((action=="asset.planUpdateAll" || action=="asset.updateAll") &&
                    (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
                if (editOrigins && (!command.contains("sceneId") || !command.at("sceneId").is_string() ||
                    command.at("sceneId").get_ref<const std::string&>().empty() ||
                    !command.contains("expectedGeneration"))) throw E_INVALIDARG;
                if ((action=="scene.setSlotItemComponents" || action=="scene.copyImageComponent" || action=="scene.editComponents" || action=="scene.component" || action=="scene.removeObjects" || action=="scene.particleDefinition" || action=="scene.particlePlayback" || action=="scene.audioPlaylist" || action=="scene.audioPlayback") &&
                    (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
                if (action=="asset.refreshResources" && command.contains("expectedEditModeBaseHash") &&
                    (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
                if ((action=="asset.editorLayouts.apply" || action=="asset.script.renamePrefab" ||
                    (action=="asset.importSource" && command.contains("expectedInstalledHash"))) &&
                    (!command.contains("sceneId") || !command.contains("expectedGeneration"))) throw E_INVALIDARG;
                if (!command.contains("sceneId")) command["sceneId"]=current.sceneId;
                if (!command.contains("expectedGeneration")) command["expectedGeneration"]=current.generation;
                else command["expectedGeneration"]=stateUnsigned(command["expectedGeneration"]);
                {
                    if (action=="asset.importImage" || action=="asset.importLocal" || action=="preset.importLocal" ||
                        action=="preset.exportLocal") {
                        const auto text=command.at("path").get<std::string>();
                        const auto path=std::filesystem::path(std::u8string(text.begin(),text.end()));
                        if (!path.is_absolute()) throw E_INVALIDARG;
                        if (action=="asset.importImage" && !command.contains("name")) command["name"]=utf8(path.stem().wstring());
                    }
                    const bool accepted=service.submit(command,current,selection);
                    try { logEvent(accepted?LogLevel::Info:LogLevel::Warn,"cli","request_submitted",
                        {{"requestId",request},{"action",action},{"accepted",accepted}}); } catch (...) {}
                    for (;;) {
                        result=waitResult(service);
                        if (result.requestId!=request) { if (result.terminal) service.consume(result.requestId,result.internal); continue; }
                        if (!result.terminal) { if (result.phase=="prepared") service.ack(request,S_OK); continue; }
                        LoggingSystem::instance().setDebugLogging(result.settings.value("debugLogging",defaultDebugLogging()));
                        if (SUCCEEDED(result.result.code) && result.result.scene) current=*result.result.scene;
                        response={{"ok",SUCCEEDED(result.result.code)},{"hresult",static_cast<std::int32_t>(result.result.code)},
                            {"message",utf8(result.result.message)},{"errorCode",result.result.errorCode},
                            {"operation",operation(result)},
                            {"snapshot",snapshot(result,current,SUCCEEDED(result.result.code)&&recovery&&result.result.scene?S_OK:sceneCode)}};
                        service.consume(request); break;
                    }
                }
            }
        }
        response["requestId"]=request; response["terminal"]=true;
        if (!response.contains("operation")) response["operation"]={{"requestId",request},{"action",action},{"phase","terminal"},
            {"terminal",true},{"durable",false},{"status",response.value("ok",false)?"completed":"failed"}};
        exitCode=response.value("ok",false)?0:1;
    } catch (HRESULT error) {
        response={{"ok",false},{"hresult",static_cast<std::int32_t>(error)},{"requestId",request},{"terminal",true},
            {"error",error==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)?"session_running":
                error==HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION)?"requires_windows_10_22h2_x64":
                error==E_NOTIMPL?"unsupported_operation":error==HRESULT_FROM_WIN32(ERROR_NOT_FOUND)?"target_missing":"command_failed"}};
    } catch (const std::exception&) { response={{"ok",false},{"error","invalid_command"},{"errorCode","INVALID_COMMAND"},{"requestId",request},{"terminal",true}}; }
      catch (...) { response={{"ok",false},{"error","command_failed"},{"errorCode","OPERATION_FAILED"},{"requestId",request},{"terminal",true}}; }
    if (!response.contains("hresult")) response["hresult"]=response.value("ok",false)?0:static_cast<std::int32_t>(E_FAIL);
    if (!response.contains("errorCode")) response["errorCode"]=response.value("ok",false)?std::string{}:
        fallbackLibraryErrorCode(static_cast<HRESULT>(response.at("hresult").get<std::int32_t>()));
    if (!response.contains("operation")) response["operation"]={{"requestId",request},{"action",action},{"phase","terminal"},
        {"terminal",true},{"durable",false},{"status",response.value("error",std::string("failed"))},
        {"hresult",response["hresult"]},{"errorCode",response["errorCode"]},
        {"conflicts",json::array()},{"diagnostics",json::array()}};
    if (response["operation"].is_object()) response["operation"]["errorCode"]=response["errorCode"];
    try { logEvent(response.value("ok",false)?LogLevel::Info:LogLevel::Error,"cli","terminal",
        {{"requestId",request},{"action",action},{"errorCode",response.value("errorCode",std::string{})},
        {"hresult",response.value("hresult",static_cast<std::int32_t>(E_FAIL))},{"exitCode",exitCode}}); } catch (...) {}
    try { writeResponse(outputPath,response); }
    catch (...) {
        exitCode=3;
        try { logEvent(LogLevel::Error,"cli","result_write_failed",{{"requestId",request},{"action",action},
            {"errorCode","CLI_RESULT_WRITE_FAILED"}}); } catch (...) {}
    }
    try { logEvent(LogLevel::Info,"cli","process_exit",{{"requestId",request},{"action",action},{"exitCode",exitCode}}); }
    catch (...) {}
    LoggingSystem::instance().shutdown();
    if (SUCCEEDED(com)) CoUninitialize();
    return exitCode;
}
}
