#include "asset_library.hpp"
#include "object_library_item.hpp"
#include <numeric>
#include "builtin_asset_identity.hpp"
#include "asset_instance_order.hpp"
#include "native/gallery_scene.hpp"
#include "native/gallery_profile.hpp"
#include "asset_gallery_defaults.hpp"
#include "asset_resource_localization.hpp"
#include "asset_resource_repository.hpp"
#include "asset_resource_consumers.hpp"
#include "native/resource_layer_custom.hpp"
#include "preset_package_format.hpp"
#include "preset_thumbnail.hpp"
#include "native/particle_emitter_json.hpp"
#include "native/asset_particle_authoring.hpp"
#include "native/asset_audio_authoring.hpp"
#include "native/audio_assets.hpp"
#include "native/image_assets.hpp"
#include "native/domains/rendering/image_resample.hpp"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#include "native/image.hpp"
#include "native/domains/audio/audio_decode.hpp"
#include "native/resource_fallback.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#endif
#include "library_conflict_fields.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/domains/editor/interactive_edit_metrics.hpp"
#include "native/domains/scene/detail_scene.hpp"
#include "native/domains/scene/detail_scene_launch.hpp"
#include "native/legacy_more_launch.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/scene/scene_layout_system.hpp"
#include "native/systems/content_catalog_system.hpp"
#include "managers/asset_manager.hpp"
#include "managers/preset_manager.hpp"
#include "native/text_codec.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/package_zip.hpp"
#include "core/transforms.hpp"
#include "content/content_contract.hpp"
#include "content/public_catalog.hpp"
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
#include "content/public_catalog_service.hpp"
#endif
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/animation/animation_clip_json.hpp"
#include "native/hover_feedback_json.hpp"
#include "native/domains/scene/edit_exposure_json.hpp"
#include "native/domains/scene/component_contract.hpp"
#include "asset_script_state.hpp"
#include "native/domains/editor/object_editor_layouts.hpp"
#include "native/domains/editor/edit_mode_source.hpp"
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/image_shadow_fields.hpp"
#include "native/domains/editor/object_group_defaults.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "native/asset_edit_creation.hpp"
#include "asset_common_options_runtime.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "native/profile_transaction.hpp"
#include "native/project_root.hpp"
#include "native/resource_data_codec.hpp"
#include "native/logging_system.hpp"
#include <bcrypt.h>
#include <objbase.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

namespace hud {
namespace {
using Json=nlohmann::json;
using Path=std::filesystem::path;
using namespace library_detail;
struct CompositionConflict { Json values; };
struct LibraryFailure { HRESULT code; std::wstring message; std::string status; Json diagnostics; std::string errorCode; };
Json safeConflictValue(Json value) {
    if (value.is_array()) { for (auto& child:value) child=safeConflictValue(std::move(child)); }
    else if (value.is_object()) {
        for (const auto* key:{"path","packagePath","shellId"}) if (value.contains(key)) {
            const auto& member=value.at(key);
            value[std::string(key)+"Present"]=member.is_string()?!member.get_ref<const std::string&>().empty():!member.is_null()&&!member.empty();
            value.erase(key);
        }
        for (auto& child:value.items()) child.value()=safeConflictValue(std::move(child.value()));
    }
    return value;
}
[[noreturn]] void conflict(const char* reason,ObjectId target,const Json& before={},const Json& current={},const Json& replacement={}) {
    throw CompositionConflict{Json::array({{{"kind",reason},{"stableId",target},
        {"fieldPaths",conflictFieldPaths(before,current)},
        {"baseline",safeConflictValue(before)},{"current",safeConflictValue(current)},
        {"replacement",safeConflictValue(replacement)},
        {"resolution","Resolve the affected content and retry explicitly."}}})};
}

std::string narrow(const std::wstring& value) {
    if (value.empty()) return {};
    const auto count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
    if (!count) throw E_INVALIDARG;
    std::string result(count,'\0');
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr);
    return result;
}
std::wstring wide(const std::string& value) {
    if (value.empty()) return {};
    const auto count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if (!count) throw E_INVALIDARG;
    std::wstring result(count,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count);
    return result;
}
std::string pathText(const Path& path) { return narrow(path.wstring()); }
Path pathValue(const std::string& value) { return Path(wide(value)); }
Path localContentAssets() {
    return profile_detail::normalized(localProjectRoot(profile_detail::ioPath)/L"content"/L"assets");
}
std::string uuid() {
    GUID id{}; if (FAILED(CoCreateGuid(&id))) throw E_FAIL;
    wchar_t text[40]{}; StringFromGUID2(id,text,40);
    auto result=narrow(text); result.erase(result.begin()); result.pop_back();
    std::transform(result.begin(),result.end(),result.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    return result;
}
std::string now() {
    SYSTEMTIME time{}; GetSystemTime(&time);
    char result[40]{};
    sprintf_s(result,"%04u-%02u-%02uT%02u:%02u:%02uZ",time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond);
    return result;
}
bool safeId(const std::string& value) {
    return !value.empty() && value.size()<=128 && std::all_of(value.begin(),value.end(),[](unsigned char c) {
        return (c>='a'&&c<='z') || (c>='A'&&c<='Z') || (c>='0'&&c<='9') || c=='-' || c=='_';
    });
}
constexpr unsigned developmentContentRevision=40;
constexpr bool mutableDevelopmentHead(unsigned revision) {
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO && (!defined(HUD_USER_BUILD) || !HUD_USER_BUILD)
    return revision==developmentContentRevision;
#else
    (void)revision;
    return false;
#endif
}
bool mutableDevelopmentHead(unsigned revision,const Json& artifact) {
    return mutableDevelopmentHead(revision) && (!artifact.contains("contentContract") ||
        content::parseContract(artifact.at("contentContract")).origin.kind!=content::OriginKind::Published);
}
std::string stringField(const Json& value,const char* key,const std::string& fallback={}) {
    const auto found=value.find(key); return found!=value.end() && found->is_string()?found->get<std::string>():fallback;
}
std::uint64_t exactVersion(const Json& value) {
    if (!value.is_object() || !value.contains("version")) throw E_INVALIDARG;
    const auto& version=value.at("version");
    if (version.is_number_unsigned()) return version.get<std::uint64_t>();
    if (version.is_number_integer()) {
        const auto signedVersion=version.get<std::int64_t>();
        if (signedVersion>=0) return static_cast<std::uint64_t>(signedVersion);
    }
    throw E_INVALIDARG;
}
unsigned revisionField(const Json& value,const char* key,unsigned fallback=0) {
    const auto found=value.find(key); if (found==value.end()) return fallback;
    if (found->is_number_unsigned() || found->is_number_integer()) {
        const auto number=found->get<std::int64_t>(); if (number<=0 || number>1000000) throw E_INVALIDARG;
        return static_cast<unsigned>(number);
    }
    if (found->is_string()) {
        const auto text=found->get<std::string>(); std::size_t used{};
        const auto number=std::stoul(text,&used); if (used!=text.size() || !number || number>1000000) throw E_INVALIDARG;
        return static_cast<unsigned>(number);
    }
    throw E_INVALIDARG;
}
void storeRevisionDescriptor(Json& revisions,const Json& descriptor) {
    const auto number=revisionField(descriptor,"revision");
    for (auto& saved:revisions) if (revisionField(saved,"revision")==number) {
        if (!mutableDevelopmentHead(number,saved) || !mutableDevelopmentHead(number,descriptor))
            throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        saved=descriptor; return;
    }
    revisions.push_back(descriptor);
}
std::string displayName(const Json& command,const std::string& fallback) {
    auto value=stringField(command,"name",fallback);
    const auto first=value.find_first_not_of(" \t\r\n"),last=value.find_last_not_of(" \t\r\n");
    if (first==value.npos) value=fallback; else value=value.substr(first,last-first+1);
    if (value.size()>1024 || value.find('\0')!=value.npos) throw E_INVALIDARG;
    return value;
}
std::string readText(const Path& path,std::size_t limit=stateLimits::textBytes) {
    const auto source=profile_detail::ioPath(profileReadPath(path));
    const auto size=std::filesystem::file_size(source); if (size>limit) throw E_INVALIDARG;
    std::ifstream in(source,std::ios::binary); if (!in) throw E_FAIL;
    std::string value(static_cast<std::size_t>(size),'\0'); if (!in.read(value.data(),value.size())) throw E_FAIL;
    return value;
}
Json readJson(const Path& path) { return Json::parse(readText(path)); }
void writeText(const Path& path,const std::string& value) {
    if (value.size()>stateLimits::textBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    std::filesystem::create_directories(profile_detail::ioPath(path.parent_path()));
    std::ofstream out(profile_detail::ioPath(path),std::ios::binary|std::ios::trunc); if (!out) throw E_FAIL;
    out.write(value.data(),value.size()); out.flush(); if (!out) throw E_FAIL;
}
void replaceFile(const Path& source,const Path& destination) {
    std::filesystem::create_directories(profile_detail::ioPath(destination.parent_path()));
    if (!MoveFileExW(profile_detail::ioPath(source).c_str(),profile_detail::ioPath(destination).c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw HRESULT_FROM_WIN32(GetLastError());
}
void writeJsonAtomic(const Path& path,const Json& value) {
    if (activeProfileTransaction()) { writeText(profileWritePath(path),value.dump(2)); return; }
    auto temporary=path; temporary+=L".pending-"+wide(uuid());
    try { writeText(temporary,value.dump(2)); replaceFile(temporary,path); }
    catch (...) { std::error_code ignored; std::filesystem::remove(profile_detail::ioPath(temporary),ignored); throw; }
}
struct Hash {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE handle{};
    std::vector<unsigned char> object;
    Hash() {
        if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw E_FAIL;
        ULONG size{},used{};
        if (BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&size),sizeof(size),&used,0)<0) throw E_FAIL;
        object.resize(size);
        if (BCryptCreateHash(algorithm,&handle,object.data(),size,nullptr,0,0)<0) throw E_FAIL;
    }
    ~Hash() { if (handle) BCryptDestroyHash(handle); if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0); }
    void add(const char* data,std::size_t size) {
        while (size) {
            profileCancellationPoint();
            const auto chunk=static_cast<ULONG>(std::min<std::size_t>(size,65536));
            if (BCryptHashData(handle,reinterpret_cast<PUCHAR>(const_cast<char*>(data)),chunk,0)<0) throw E_FAIL;
            data+=chunk; size-=chunk;
        }
    }
    std::string finish() {
        std::array<unsigned char,32> bytes{};
        if (BCryptFinishHash(handle,bytes.data(),static_cast<ULONG>(bytes.size()),0)<0) throw E_FAIL;
        constexpr char digits[]="0123456789abcdef"; std::string result;
        for (const auto byte:bytes) { result+=digits[byte>>4]; result+=digits[byte&15]; }
        return result;
    }
};
std::string fileHash(const Path& path) {
    std::ifstream in(profile_detail::ioPath(profileReadPath(path)),std::ios::binary); if (!in) throw E_FAIL;
    Hash hash; std::array<char,65536> bytes{};
    while (in) { in.read(bytes.data(),bytes.size()); hash.add(bytes.data(),static_cast<std::size_t>(in.gcount())); }
    if (!in.eof()) throw E_FAIL; return hash.finish();
}
std::string textHash(const std::string& text) { Hash hash; hash.add(text.data(),text.size()); return hash.finish(); }

constexpr std::size_t hudSettingsByteLimit=1024*1024;
void validateHudSettings(const Json& settings) {
    const auto localized=[](const Json& value,std::size_t limit=512) {
        if (!value.is_object() || value.size()!=2 || !value.contains("ko") || !value.contains("en")) throw E_INVALIDARG;
        for (const auto* language:{"ko","en"}) {
            if (!value.at(language).is_string()) throw E_INVALIDARG;
            const auto& text=value.at(language).get_ref<const std::string&>();
            if (text.empty() || text.size()>limit) throw E_INVALIDARG;
            (void)wide(text);
        }
    };
    const auto identifier=[](const Json& value) {
        if (!value.is_string() || !asset_script::safeId(value.get<std::string>())) throw E_INVALIDARG;
        return value.get<std::string>();
    };
    if (!settings.is_object() || settings.size()!=3 || settings.value("format",std::string{})!=preset_format::settingsManifest ||
        exactVersion(settings)!=1 || !settings.contains("tabs") || !settings.at("tabs").is_array() ||
        settings.at("tabs").size()>32) throw E_INVALIDARG;
    std::set<std::pair<std::string,std::string>> controls;
    std::set<std::string> tabIds;
    std::size_t itemCount=0;
    for (const auto& tab:settings.at("tabs")) {
        if (!tab.is_object() || tab.size()!=3 || !tabIds.insert(identifier(tab.at("id"))).second ||
            !tab.contains("label") || !tab.contains("details") || !tab.at("details").is_array() ||
            tab.at("details").size()>64) throw E_INVALIDARG;
        localized(tab.at("label"));
        std::set<std::string> detailIds;
        for (const auto& detail:tab.at("details")) {
            if (!detail.is_object() || detail.size()!=3 || !detailIds.insert(identifier(detail.at("id"))).second ||
                !detail.contains("label") || !detail.contains("sections") || !detail.at("sections").is_array() ||
                detail.at("sections").size()>64) throw E_INVALIDARG;
            localized(detail.at("label"));
            std::set<std::string> sectionIds;
            for (const auto& section:detail.at("sections")) {
                if (!section.is_object() || section.size()!=3 || !sectionIds.insert(identifier(section.at("id"))).second ||
                    !section.contains("title") || !section.contains("items") || !section.at("items").is_array()) throw E_INVALIDARG;
                localized(section.at("title"));
                for (const auto& item:section.at("items")) {
                    if (++itemCount>4096 || !item.is_object() || item.size()<2 || item.size()>5 ||
                        !item.contains("instanceId") || !item.contains("controlId")) throw E_INVALIDARG;
                    const auto instanceId=identifier(item.at("instanceId")),controlId=identifier(item.at("controlId"));
                    if (!controls.emplace(instanceId,controlId).second) throw E_INVALIDARG;
                    if (item.contains("label")) localized(item.at("label"));
                    if (item.contains("description")) localized(item.at("description"),2048);
                    if (item.contains("showWhen")) {
                        const auto& condition=item.at("showWhen");
                        if (!condition.is_object() || condition.size()!=2 || !condition.contains("controlId") ||
                            !condition.contains("equals") || !condition.at("equals").is_boolean()) throw E_INVALIDARG;
                        (void)identifier(condition.at("controlId"));
                    }
                    for (const auto& field:item.items())
                        if (field.key()!="instanceId" && field.key()!="controlId" && field.key()!="label" &&
                            field.key()!="description" && field.key()!="showWhen") throw E_INVALIDARG;
                }
            }
        }
    }
    if (settings.dump().size()>hudSettingsByteLimit) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
}
Json rectangleJson(const RectangleComponent& rectangle) {
    return {{"width",rectangle.width},{"height",rectangle.height},{"color",rectangle.color},
        {"opacity",rectangle.opacity},{"fillViewport",rectangle.fillViewport}};
}
RectangleComponent jsonRectangle(const Json& value) {
    if (!value.is_object() || !value.at("color").is_number_integer()) throw E_INVALIDARG;
    const auto color=value.at("color").get<std::int64_t>();
    if (color<0 || color>0xffffff) throw E_INVALIDARG;
    RectangleComponent rectangle{value.at("width").get<double>(),value.at("height").get<double>(),
        static_cast<std::uint32_t>(color),value.at("opacity").get<double>(),value.at("fillViewport").get<bool>()};
    if (!rectangle.valid()) throw E_INVALIDARG;
    return rectangle;
}
Json imageShadowJson(const ImageShadow& value) {return resource_data::shadow(value);}
ImageShadow jsonImageShadow(const Json& value) {return resource_data::readShadow(value);}
Json imageNineSliceJson(const ImageNineSlice& value) {return resource_data::nineSlice(value);}
ImageNineSlice jsonImageNineSlice(const Json& value) {return resource_data::readNineSlice(value);}
Json launchActionJson(const LaunchAction& action) {
    Json value{{"path",narrow(action.path)},{"type",static_cast<unsigned>(action.type)},
        {"confirmBeforeRun",action.confirmBeforeRun}};
    if (!action.shellId.empty()) value["shellId"]=action.shellId;
    return value;
}
LaunchAction jsonLaunchAction(const Json& value) {
    if (!value.is_object() || !value.at("type").is_number_integer()) throw E_INVALIDARG;
    const auto type=value.at("type").get<std::uint64_t>();
    if (type>static_cast<unsigned>(LaunchType::DetailScene)) throw E_INVALIDARG;
    LaunchAction action;
    action.path=wide(value.at("path").get<std::string>());
    action.type=static_cast<LaunchType>(type);
    action.confirmBeforeRun=value.at("confirmBeforeRun").get<bool>();
    if (value.contains("shellId")) action.shellId=value.at("shellId").get<std::vector<unsigned char>>();
    if (action.shellId.size()>stateLimits::pidlBytes || !validClickAction(action)) throw E_INVALIDARG;
    return action;
}
#include "asset_component_json.inl"
#include "native/domains/editor/user_edit_content.inl"

// Rebind declared references, never arbitrary strings in saved values. Exact
// previous packages provide the stable target and constraints behind a retired ID.
struct UserControlReferenceRemap {
    Json previous,replacement;
    UserControlReferenceRemap(const ProbeState& before,const Json& beforeManifest,
        const ProbeState& after,const Json& afterManifest)
        :previous(expandedAssetUserControls(before,beforeManifest)),
         replacement(expandedAssetUserControls(after,afterManifest)) {}
    static Json meaning(const Json& control) {
        Json value={{"target",control.at("target")},{"field",control.at("field")},{"kind",control.at("kind")}};
        for (const auto* key:{"min","max","step","baseScale","options"})
            if (control.contains(key)) value[key]=control.at(key);
        return value;
    }
    std::string id(const std::string& oldId) const {
        if (std::any_of(replacement.begin(),replacement.end(),[&](const Json& control){return control.at("id")==oldId;}))
            return oldId;
        const auto old=std::find_if(previous.begin(),previous.end(),[&](const Json& control){return control.at("id")==oldId;});
        if (old==previous.end()) return oldId;
        const auto expected=meaning(*old);
        std::string mapped;
        for (const auto& control:replacement) if (meaning(control)==expected) {
            if (!mapped.empty()) conflict("user-control-reference-ambiguous",UINT64_MAX,{},
                {{"controlId",oldId}});
            mapped=control.at("id").get<std::string>();
        }
        return mapped.empty()?oldId:mapped;
    }
    Json values(const Json& input) const {
        if (!input.is_object()) throw E_INVALIDARG;
        Json result=Json::object();
        for (const auto& entry:input.items()) {
            const auto target=id(entry.key());
            if (result.contains(target) && result.at(target)!=entry.value())
                conflict("user-control-reference-conflict",UINT64_MAX,{},
                    {{"controlId",entry.key()},{"replacementControlId",target}});
            result[target]=entry.value();
        }
        return result;
    }
};
const Json& comparableBaselineScene(const Json& baseline) {
    if (!baseline.is_object() || !baseline.contains("objects") || !baseline.at("objects").is_array() ||
        !baseline.contains("links") || !baseline.at("links").is_array()) throw E_INVALIDARG;
    for (const auto& object:baseline.at("objects")) (void)jsonObject(object);
    return baseline;
}
content::ContentContract contentContract(const Json& owner) {
    return owner.contains("contentContract") ? content::parseContract(owner.at("contentContract")) : content::ContentContract{};
}
bool installedDevelopmentHead(const Json& catalog,const Json& instance,unsigned revision) {
    if (revision!=developmentContentRevision) return false;
    for (const auto& card:catalog.at("assets")) {
        if (card.at("id")!=instance.at("assetId")) continue;
        for (const auto& descriptor:card.at("revisions"))
            if (revisionField(descriptor,"revision")==revision &&
                descriptor.at("hash")==instance.at("hash") &&
                content::toJson(contentContract(descriptor))==content::toJson(contentContract(instance)))
                return true;
        break;
    }
    return false;
}
bool sameContentOrigin(const Json& left,const Json& right) {
    return content::toJson(contentContract(left)).at("origin")==content::toJson(contentContract(right)).at("origin");
}
void requireCompatible(const content::RuntimeRequirements& requirements) {
    const auto result=content::checkCompatibility(requirements,content::wallpaperHudRuntime());
    if (!result.compatible) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
        std::wstring(L"이 콘텐츠의 실행 요구사항을 현재 DMeloper's Wallpaper HUD에서 지원하지 않습니다: ")+wide(result.reason),
        "incompatible",Json::array({{{"kind","unsupported-requirements"},{"reason",result.reason},
            {"compatibility",content::compatibilityJson(result)}}})};
}
void copyContract(const Json& from,Json& to) {
    if (from.contains("contentContract")) {
        const auto value=contentContract(from); requireCompatible(value.requirements);
        to["contentContract"]=from.at("contentContract");
    }
}
Json assetPin(const std::string& id,unsigned revision,const Json& manifest) {
    Json pin{{"assetId",id},{"revision",revision},{"devRevision","r1.dev."+std::to_string(revision)},{"hash",manifest.at("hash")}};
    copyContract(manifest,pin);
    return pin;
}
void checkMatchingContract(const Json& claimed,const Json& package) {
    const auto value=contentContract(claimed); requireCompatible(value.requirements);
    if (content::toJson(value)!=content::toJson(contentContract(package)))
        throw std::wstring(L"고정된 에셋의 출처 또는 실행 요구사항이 원본과 일치하지 않습니다.");
}
Json metadata(const ProbeState& scene) {
    if (scene.libraryMetadata.empty()) return {{"version",2},{"instances",Json::array()}};
    auto value=Json::parse(scene.libraryMetadata);
    const auto version=exactVersion(value);
    if (version!=2 || !value.contains("instances") || !value["instances"].is_array()) throw E_INVALIDARG;
    requireCompatible(contentContract(value).requirements);
    std::set<ObjectId> owners; std::set<std::string> identities;
    for (auto& instance:value["instances"]) {
        requireCompatible(contentContract(instance).requirements);
        if (!instance.is_object() || !instance.contains("elements") || !instance["elements"].is_object() ||
            !identities.insert(instance.at("id").get<std::string>()).second) throw E_INVALIDARG;
        ObjectId next=1;
        for (const auto& element:instance["elements"].items()) {
            std::size_t used{}; const auto stable=std::stoull(element.key(),&used);
            if (used!=element.key().size() || element.key()!=std::to_string(stable) || stable>=UINT64_MAX-1 || !element.value().is_number_unsigned()) throw E_INVALIDARG;
            const auto runtime=element.value().get<ObjectId>();
            if (runtime==UINT64_MAX || !owners.insert(runtime).second) throw E_INVALIDARG;
            next=std::max(next,stable+1);
        }
        if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end()) {
            if (!attachments->is_array() || attachments->size()>stateLimits::objects) throw E_INVALIDARG;
            for (const auto& runtime:*attachments) {
                if (!runtime.is_number_unsigned() || stateUnsigned(runtime)>=UINT64_MAX-1 ||
                    !owners.insert(stateUnsigned(runtime)).second) throw E_INVALIDARG;
            }
        }
        if (instance.contains("variableIds") || instance.contains("nextStableVariableId")) throw E_INVALIDARG;
        if (!instance.contains("tombstones")) instance["tombstones"]=Json::array();
        for (const auto& stable:instance["tombstones"]) { const auto id=stable.get<ObjectId>(); if (id==UINT64_MAX) throw E_INVALIDARG; next=std::max(next,id+1); }
        instance["nextStableId"]=std::max(next,instance.value("nextStableId",ObjectId{1}));
    }
    return value;
}
void setMetadata(ProbeState& scene,const Json& value) {
    scene.libraryMetadata=value.dump();
    if (scene.libraryMetadata.size()>stateLimits::metadataBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
}
ObjectId nextId(const ProbeState& scene) {
    auto candidate=scene; initializeSceneIdentity(candidate); return candidate.nextObjectId;
}
std::map<ObjectId,const SavedObject*> objectIndex(const ProbeState& scene) {
    std::map<ObjectId,const SavedObject*> result; for (const auto& object:scene.objects) result.emplace(object.id,&object); return result;
}
std::set<ObjectId> descendants(const ProbeState& scene,std::set<ObjectId> ids) {
    bool changed=true; while (changed) { changed=false; for (const auto& link:scene.links) if (ids.contains(link.parent)) changed=ids.insert(link.child).second || changed; }
    return ids;
}
std::vector<ObjectId> roots(const ProbeState& scene) {
    std::set<ObjectId> children; for (const auto& link:scene.links) children.insert(link.child);
    std::vector<ObjectId> result; for (const auto& object:scene.objects) if (!children.contains(object.id)) result.push_back(object.id);
    return result;
}
// A selected/revised asset may omit an attached child. Keep the parent's last
// common size when its binding no longer has a direct child in that scene.
void detachMissingChildSizeBindings(ProbeState& scene) {
    std::set<ObjectId> ids;
    for (const auto& object:scene.objects) ids.insert(object.id);
    std::set<std::pair<ObjectId,ObjectId>> direct;
    for (const auto& link:scene.links)
        if (ids.contains(link.parent) && ids.contains(link.child)) direct.emplace(link.parent,link.child);
    for (auto& object:scene.objects) if (object.basic.childSize &&
        !direct.contains({object.id,object.basic.childSize->childId})) object.basic.childSize->childId=0;
}
ProbeState selectionScene(const ProbeState& current,const std::vector<ObjectId>& selection,
    SelectedAudioScopes audioScopes=SelectedAudioScopes::Preserve) {
    auto ids=descendants(current,std::set<ObjectId>(selection.begin(),selection.end()));
    if (ids.empty()) throw std::wstring(L"먼저 저장할 객체를 선택하세요.");
    bool added=true;
    while (added) {
        added=false;
        for (const auto& object:current.objects) if (ids.contains(object.id)) {
            if (object.basic.hoverSend) for (const auto target:object.basic.hoverSend->targetIds) added=ids.insert(target).second || added;
            if (object.custom.item && object.custom.item->tooltip) {
                for (const auto target:{object.custom.item->tooltip->displayObjectId,object.custom.item->tooltip->textObjectId})
                    if (target) added=ids.insert(target).second || added;
            }
        }
        const auto owned=descendants(current,ids);
        for (const auto id:owned) added=ids.insert(id).second || added;
    }
    ProbeState result;
    ObjectGraph graph; TransformMap local;
    for (const auto& object:current.objects) { graph.add(object.id); local.emplace(object.id,object.transform); }
    for (const auto& link:current.links) graph.connect(link.parent,link.child);
    const auto world=resolveTransforms(graph,local); if (!world) throw E_INVALIDARG;
    for (auto object:current.objects) if (ids.contains(object.id)) {
        if (const auto parent=graph.parent(object.id);parent && !ids.contains(*parent)) {
            object.transform=world->at(object.id);
        }
        result.objects.push_back(std::move(object));
    }
    for (const auto& object:result.objects) if (object.basic.image) {
        const auto key=imageVisualIdentity(object.basic.image->path);
        if (const auto found=current.imageVisuals.find(key);found!=current.imageVisuals.end())
            result.imageVisuals.emplace(key,found->second);
    }
    for (const auto& link:current.links) if (ids.contains(link.parent) && ids.contains(link.child)) result.links.push_back(link);
    selectAssetParticleState(result,current,ids);
    selectAssetAudioState(result,current,ids,audioScopes);
    detachMissingChildSizeBindings(result);
    reconcileSceneSlotItemSizeLinks(result);
    std::map<ObjectId,ObjectId> retained;
    for (const auto& object:result.objects) retained.emplace(object.id,object.id);
    for (auto& object:result.objects) {
        if (object.basic.clickAction) remapObjectAction(*object.basic.clickAction,retained,true);
        if (object.custom.item && object.custom.item->tooltip) remapItemTooltipReferences(*object.custom.item->tooltip,retained,true);
        if (object.basic.hoverSend) {
            auto& targets=object.basic.hoverSend->targetIds;
            targets.erase(std::remove_if(targets.begin(),targets.end(),[&](ObjectId id){return !retained.contains(id);}),targets.end());
        }
        if (object.custom.indicatorBar) for (const auto& cell:object.custom.indicatorBar->cells) if (!retained.contains(cell.cellId) ||
            (cell.emptyImageId && !retained.contains(cell.emptyImageId)) || !retained.contains(cell.filledImageId)) throw E_INVALIDARG;
    }
    if (roots(result).empty()) throw std::wstring(L"객체를 하나 이상 선택하세요.");
    result.selectedId=roots(result).front();
    if (const auto hr=resolveObjectOutlines(result);FAILED(hr)) throw hr;
    initializeSceneIdentity(result);
    return result;
}
void remapScene(ProbeState& scene,const std::map<ObjectId,ObjectId>& mapping) {
    std::erase_if(scene.audio.events,[&](const auto& event){return !mapping.contains(event.objectId);});
    for (auto& event:scene.audio.events) event.objectId=mapping.at(event.objectId);
    std::erase_if(scene.eventBindings,[&](const auto& binding) { return !mapping.contains(binding.objectId); });
    for (auto& binding:scene.eventBindings) binding.objectId=mapping.at(binding.objectId);
    detachMissingChildSizeBindings(scene);
    for (auto& object:scene.objects) {
        object.id=mapping.at(object.id);
        if (object.custom.slot) remapSlotItemSizeReference(*object.custom.slot,mapping);
        if (object.custom.item && object.custom.item->tooltip) remapItemTooltipReferences(*object.custom.item->tooltip,mapping,true);
        if (object.basic.childSize) {
            const auto found=mapping.find(object.basic.childSize->childId);
            if (found==mapping.end()) object.basic.childSize->childId=0;
            else object.basic.childSize->childId=found->second;
        }
        if (object.basic.clickAction) remapObjectAction(*object.basic.clickAction,mapping,true);
        if (object.custom.objectGroup) remapObjectGroupReferences(*object.custom.objectGroup,mapping);
        if (object.custom.slotPresentation && object.custom.slotPresentation->sourceGroupId) {
            const auto found=mapping.find(*object.custom.slotPresentation->sourceGroupId);
            object.custom.slotPresentation->sourceGroupId=found==mapping.end()?std::nullopt:std::optional(found->second);
            if (found==mapping.end()) object.custom.slotPresentation->sourceEnabled=false;
        }
        if (object.custom.indicatorBar) remapIndicatorBarReferences(*object.custom.indicatorBar,mapping);
        if (object.basic.hoverSend) {
            auto& displays=object.basic.hoverSend->targetIds;
            std::vector<ObjectId> remapped;
            for (const auto id:displays) if (const auto found=mapping.find(id);found!=mapping.end()) remapped.push_back(found->second);
            displays=std::move(remapped);
        }
    }
    for (auto& link:scene.links) { link.parent=mapping.at(link.parent); link.child=mapping.at(link.child); }
    if (const auto found=mapping.find(scene.selectedId);found!=mapping.end()) scene.selectedId=found->second;
    else scene.selectedId=scene.objects.empty()?UINT64_MAX:scene.objects.front().id;
    if (scene.selectedHighlight) {
        const auto found=mapping.find(*scene.selectedHighlight);
        scene.selectedHighlight=found==mapping.end()?std::nullopt:std::optional(found->second);
    }
    if (!scene.libraryMetadata.empty()) {
        auto info=metadata(scene);
        for (auto& instance:info["instances"]) {
            for (auto& element:instance["elements"].items()) {
                const auto found=mapping.find(element.value().get<ObjectId>());
                if (found==mapping.end()) throw E_INVALIDARG;
                element.value()=found->second;
            }
            if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end())
                for (auto& runtime:*attachments) runtime=mapping.at(stateUnsigned(runtime));
        }
        if (info.contains(asset_script::workspaceKey)) {
            auto& authoring=info.at(asset_script::workspaceKey);
            authoring["scripts"]=asset_script::remapDescriptors(authoring.at("scripts"),mapping);
        }
        gallery_scene::remapObjects(info,mapping);
        resource_consumers::remapObjectSources(info,mapping);
        // baseline and tombstones use package stable IDs, so stay untouched.
        setMetadata(scene,info);
        if (info.contains("editMode")) edit_mode::remapSceneEdits(scene,mapping);
    }
}
constexpr const char* placementFieldNames[]{"x","y","scale","rotation","active","position","loadOrder",
    "sortingLayer","behindDesktopIcons","sizeExplicit","width","height","monitorId"};
constexpr const char* wholePlacementFields[]{"x","y","rotation","width","height"};
constexpr char publicDefinitionTransformSourceField[]="publicDefinitionTransformSource";

double wholeAssetPlacementValue(const Json& entry,std::string_view field) {
    if (!entry.is_number()) throw E_INVALIDARG;
    const auto value=entry.get<double>();
    if (!std::isfinite(value)) throw E_INVALIDARG;
    return field=="width" || field=="height"?wholeObjectSize(value):wholeObjectUnit(value);
}

void normalizeAssetLayoutTransforms(Json& layouts,Json* definitionSource=nullptr) {
    for (auto& layout:layouts) {
        const bool capture=definitionSource && layout.at("id")=="default";
        for (auto& [id,placement]:layout.at("elements").items()) for (const auto* key:wholePlacementFields) {
            auto& entry=placement.at(key);
            const auto normalized=wholeAssetPlacementValue(entry,key);
            if (normalized==entry.get<double>()) continue;
            if (capture) {
                auto& fields=(*definitionSource)[id];
                if (fields.contains(key) && fields.at(key)!=entry) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                fields[key]=entry;
            }
            entry=normalized;
        }
    }
}

void setDefinitionTransformSourceRequirement(content::ContentContract& contract,bool present) {
    auto& capabilities=contract.requirements.requiredCapabilities;
    std::erase(capabilities,content::publicDefinitionTransformCapability);
    if (present) capabilities.push_back(content::publicDefinitionTransformCapability);
}

// A normal asset save keeps evidence for surviving, unchanged whole fields.
// The ordinary preserved-public-definition check still owns semantic changes.
Json survivingDefinitionTransformSource(const Json* previousManifest,const Json& layouts) {
    Json result=Json::object();
    if (!previousManifest || !previousManifest->contains(publicDefinitionTransformSourceField)) return result;
    const auto layout=std::find_if(layouts.begin(),layouts.end(),[](const Json& value) {return value.at("id")=="default";});
    if (layout==layouts.end()) return result;
    const auto& elements=layout->at("elements");
    for (const auto& [id,fields]:previousManifest->at(publicDefinitionTransformSourceField).items()) {
        const auto placement=elements.find(id);
        if (placement==elements.end()) continue;
        for (const auto& [field,value]:fields.items())
            if (placement->at(field)==wholeAssetPlacementValue(value,field)) result[id][field]=value;
    }
    return result;
}
Json placementJson(const SavedObject& object) {
    const auto source=objectJson(object).at("transform"); Json result=Json::object();
    for (const auto* key:placementFieldNames) result[key]=source.at(key);
    return result;
}
Json layoutPlacementJson(const SavedObject& object) {
    auto value=placementJson(object); value.erase("monitorId"); return value;
}
void applyPlacementJson(SavedObject& object,const Json& placement) {
    if (!placement.is_object()) throw E_INVALIDARG;
    auto value=objectJson(object);
    const auto originalTransform=value.at("transform");
    auto& transform=value["transform"];
    for (const auto& field:placement.items()) {
        if (field.key()=="keepOnScreen") { (void)field.value().get<bool>(); continue; }
        if (std::find(std::begin(placementFieldNames),std::end(placementFieldNames),field.key())==
            std::end(placementFieldNames)) throw E_INVALIDARG;
        transform[field.key()]=field.value();
    }
    const bool automaticText=object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic;
    if (automaticText) for (const auto* key:{"width","height","sizeExplicit"})
        transform[key]=originalTransform.at(key);
    auto& basic=value["components"]["basic"];
    for (const auto* key:{"image","rectangle","text"}) if (basic.contains(key) &&
        (std::string_view(key)!="text" || basic[key].value("sizeMode",0u)==static_cast<unsigned>(TextSizeMode::Fixed))) {
        basic[key]["width"]=transform.at("width");basic[key]["height"]=transform.at("height");
    }
    object=jsonObject(value);
}
void validateAssetLayouts(const ProbeState& scene,const Json& layouts) {
    if (!layouts.is_array() || layouts.empty()) throw E_INVALIDARG;
    std::set<std::string> ids;
    for (const auto& layout:layouts) {
        if (!layout.is_object() || layout.size()!=3 || !layout.contains("id") ||
            !layout.contains("name") || !layout.contains("elements") || !layout.at("id").is_string() ||
            !layout.at("name").is_string() || !layout.at("elements").is_object()) throw E_INVALIDARG;
        const auto id=layout.at("id").get<std::string>();
        if (!safeId(id) || !ids.insert(id).second || layout.at("elements").size()!=scene.objects.size()) throw E_INVALIDARG;
        for (const auto& object:scene.objects) {
            const auto key=std::to_string(object.id);
            if (!layout.at("elements").contains(key)) throw E_INVALIDARG;
            const auto& placement=layout.at("elements").at(key);
            const auto expected=layoutPlacementJson(object);
            if (!placement.is_object() || placement.size()!=expected.size()+unsigned(placement.contains("keepOnScreen")))
                throw E_INVALIDARG;
            for (const auto& field:expected.items()) if (!placement.contains(field.key())) throw E_INVALIDARG;
            if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic)
                for (const auto* field:{"width","height","sizeExplicit"})
                    if (placement.at(field)!=expected.at(field)) throw E_INVALIDARG;
            auto candidate=object;applyPlacementJson(candidate,placement);
            if (!validTransform(candidate.transform)) throw E_INVALIDARG;
        }
    }
    if (!ids.contains("default")) throw std::wstring(L"에셋에는 유일한 default 레이아웃이 필요합니다.");
}
Json layoutJson(const ProbeState& scene,const std::string& id,const std::string& name) {
    Json value{{"id",id},{"name",name},{"elements",Json::object()}};
    for (const auto& object:scene.objects) value["elements"][std::to_string(object.id)]=layoutPlacementJson(object);
    return value;
}
Json withoutPlacement(Json object) {
    if (object.contains("components") && object["components"].contains("basic")) {
        auto& basic=object["components"]["basic"];
        const auto& transform=object.at("transform");
        for (const auto* key:{"image","rectangle","text"}) if (basic.contains(key) && basic[key].is_object()) {
            auto& component=basic[key];
            const bool fixed=std::string_view(key)!="text" ||
                component.value("sizeMode",0u)==static_cast<unsigned>(TextSizeMode::Fixed);
            if (fixed && component.contains("width") && component.contains("height") &&
                component.at("width")==transform.at("width") && component.at("height")==transform.at("height")) {
                component.erase("width");component.erase("height");
            }
        }
    }
    auto& transform=object.at("transform");
    for (const auto* key:placementFieldNames) transform.erase(key);
    return object;
}
Json runtimeManifest(const Json& manifest,const ProbeState&,const Path&) { return manifest; }
void applyAssetCommonDefaults(ProbeState& scene,const Json& scripts) { asset_common::applyDefaults(scene,scripts); }
#include "asset_public_definitions.inl"
#include "asset_script_bundle.inl"
Json publishedPackageReceipt(const std::string& id,const Json& descriptor,const char* idField) {
    const auto& publication=descriptor.at("publication");
    const auto revision=revisionField(descriptor,"revision");
    const auto& relative=descriptor.at("devRevision").get_ref<const std::string&>();
    const auto& pinHash=descriptor.at("hash").get_ref<const std::string&>();
    const auto& archiveHash=publication.at("archiveSha256").get_ref<const std::string&>();
    const auto& releaseTag=publication.at("releaseTag").get_ref<const std::string&>();
    const auto contract=contentContract(descriptor);
    if (!publication.is_object() || publication.size()!=6 || !publication.at("sizeBytes").is_number_unsigned() ||
        publication.at("sizeBytes").get<std::uint64_t>()<22 || publication.at("sizeBytes").get<std::uint64_t>()>UINT32_MAX ||
        revision<content::firstPublicRevision || revision>content::lastPublicRevision ||
        relative!="r1.dev."+std::to_string(revision) || !isPrefabDigest(pinHash) || !isPrefabDigest(archiveHash) ||
        !contract.origin.identity || contract.origin.kind!=content::OriginKind::Published ||
        (contract.origin.releaseTag && *contract.origin.releaseTag!=releaseTag)) throw E_INVALIDARG;
    const auto& identity=*contract.origin.identity;
    const auto kind=std::string_view(idField)=="assetId"?"asset-":"preset-";
    if (publication.at("publisherId").get_ref<const std::string&>()!=identity.publisherId ||
        publication.at("packageId").get_ref<const std::string&>()!=identity.packageId ||
        publication.at("packageVersion").get_ref<const std::string&>()!=identity.packageVersion ||
        releaseTag!=kind+identity.packageId+"-v"+identity.packageVersion) throw E_INVALIDARG;
    auto result=publication;
    result.update(Json{{idField,id},{"revision",revision},{"devRevision",relative},{"hash",pinHash}});
    return result;
}
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
Json publishedPresetDependencies(const content::StagedPublicPackage& stage) {
    Json dependencies=Json::array();
    for (const auto& dependency:stage.dependencies())
        dependencies.push_back({{"publisherId",dependency.identity.publisherId},{"packageId",dependency.identity.packageId},
            {"packageVersion",dependency.identity.packageVersion},{"assetId",dependency.pin.id},
            {"revision",dependency.pin.revision},{"devRevision",dependency.pin.devRevision},{"hash",dependency.pin.hash}});
    return dependencies;
}
#endif

void validatePublishedPresetDependencies(const Json& manifest,const Json& dependencies) {
    if (manifest.contains("localScene")) throw E_ACCESSDENIED;
    if (!dependencies.is_array() || dependencies.size()>128) throw E_INVALIDARG;
    using Requirement=std::pair<std::string,std::string>;
    std::set<Requirement> expected,actual;
    for (const auto& dependency:dependencies) {
        const auto revision=revisionField(dependency,"revision");
        const auto& id=dependency.at("assetId").get_ref<const std::string&>();
        const auto& exactRevision=dependency.at("devRevision").get_ref<const std::string&>();
        if (!dependency.is_object() || dependency.size()!=7 || !safeId(id) ||
            revision<content::firstPublicRevision || revision>content::lastPublicRevision ||
            exactRevision!="r1.dev."+std::to_string(revision) ||
            !isPrefabDigest(dependency.at("hash").get_ref<const std::string&>()) ||
            dependency.at("publisherId").get_ref<const std::string&>()!=content::publicCatalogPublisher ||
            !safeId(dependency.at("packageId").get_ref<const std::string&>()) ||
            !content::validSemVer(dependency.at("packageVersion").get_ref<const std::string&>()) ||
            !actual.emplace(id,exactRevision).second) throw E_INVALIDARG;
    }
    for (const auto& row:manifest.at("assetRequirements"))
        expected.emplace(row.at("assetId").get<std::string>(),row.at("sourceRevision").get<std::string>());
    if (expected!=actual) throw LibraryFailure{E_INVALIDARG,L"공개 프리셋의 선언과 검증된 에셋 의존 개정이 일치하지 않습니다.",
        "invalid",Json::array(),"PRESET_PUBLIC_DEPENDENCIES_MISMATCH"};
}
void applyLayout(ProbeState& scene,const Json& manifest,const std::string& requested,const Path&) {
    const auto& layouts=manifest.at("layouts");validateAssetLayouts(scene,layouts);
    const Json* selected=&layouts.front();
    if (!requested.empty()) {
        const auto found=std::find_if(layouts.begin(),layouts.end(),[&](const auto& value){return stringField(value,"id")==requested;});
        if (found==layouts.end()) throw std::wstring(L"선택한 레이아웃을 찾을 수 없습니다."); selected=&*found;
    }
    for (auto& object:scene.objects) {
        const auto id=std::to_string(object.id);
        applyPlacementJson(object,selected->at("elements").at(id));
    }
}
void preserveAppState(ProbeState& scene,const ProbeState& current) {
    scene.framesPerSecond=current.framesPerSecond; scene.topmost=current.topmost;
    scene.settingsTab=current.settingsTab;
}
void mergeJsonOverrides(Json& target,const Json& before,const Json& current) {
    if (before==current) return;
    if (!before.is_object() || !current.is_object() || !target.is_object()) {
        target=current;
        return;
    }
    for (const auto& entry:before.items()) if (!current.contains(entry.key())) target.erase(entry.key());
    for (const auto& entry:current.items()) {
        if (!before.contains(entry.key())) target[entry.key()]=entry.value();
        else if (before.at(entry.key())!=entry.value()) {
            if (!target.contains(entry.key())) target[entry.key()]=entry.value();
            else mergeJsonOverrides(target[entry.key()],before.at(entry.key()),entry.value());
        }
    }
}
SavedObject mergeObjectOverrides(const Json& baseline,const SavedObject& current,const SavedObject& replacement) {
    auto result=objectJson(replacement);
    mergeJsonOverrides(result,baseline,objectJson(current));
    return jsonObject(result);
}
void checkRuntime(const Json& manifest) {
    const auto& runtime=manifest.at("runtime");
    if (!runtime.is_object() || !runtime.contains("engine") || !runtime.at("engine").is_string() ||
        !runtime.contains("version") || !runtime.at("version").is_number_integer()) throw E_INVALIDARG;
    content::RuntimeRequirements declared; declared.engine=runtime.at("engine").get<std::string>();
    const auto api=runtime.at("version").get<std::int64_t>(); if (api<=0 || api>UINT_MAX) throw E_INVALIDARG;
    declared.apiVersion=static_cast<unsigned>(api); requireCompatible(declared);
    const auto contract=contentContract(manifest); requireCompatible(contract.requirements);
    if (content::wallpaperHudRuntime().compatibilityPolicy==content::CompatibilityPolicy::StrictRelease &&
        manifest.contains("contentContract") && (contract.requirements.engine!=declared.engine || contract.requirements.apiVersion!=declared.apiVersion))
        throw std::wstring(L"콘텐츠 계약과 기존 실행 엔진 정보가 일치하지 않습니다.");
    for (const auto& resource:manifest.value("resources",Json::array()))
        if (resource.value("kind",std::string{})=="logic" && resource.value("engine",std::string("wallpaper-hud"))!="wallpaper-hud")
            throw std::wstring(L"이 에셋의 로직 실행 엔진은 아직 지원하지 않습니다.");
}
content::RuntimeRequirements sceneRequirements(const ProbeState& scene,bool hasLayouts=false) {
    content::RuntimeRequirements result;
    auto& caps=result.requiredCapabilities;
    const auto add=[&](const char* value) { if (std::find(caps.begin(),caps.end(),value)==caps.end()) caps.push_back(value); };
    const auto addComponent=[&](ComponentType type) {
        if (const auto* capability=componentDescriptor(type)->capability) add(capability);
    };
    if (!scene.objects.empty()) { add("native-objects"); add("sorting-layers"); add("desktop-icon-order");add("shared-object-size"); }
    if (hasLayouts) add("asset-layouts");
    for (const auto& object:scene.objects) {
        if (!object.basic.image && !object.basic.rectangle && !object.basic.text) add("object-input-regions");
        if (object.basic.outline || object.basic.hoverFeedback) add("relative-outline");
        if (object.basic.rectangle) addComponent(ComponentType::Rectangle);
        if (object.basic.text) { addComponent(ComponentType::Text);if (!object.basic.text->font.path.empty()) add("font-resources"); }
        if (object.basic.clickAction) {
            addComponent(ComponentType::ClickAction);
            if (object.basic.clickAction->type==LaunchType::DetailScene) add(content::detailScenesCapability);
            else if (object.basic.clickAction->type!=LaunchType::Object) add("launch-items");
        }
        if (object.basic.image) {
            addComponent(ComponentType::Image); if (object.basic.image->animationSpeed) add("gif-animation");
            if (object.basic.image->cropTop!=0 || object.basic.image->cropBottom!=0 ||
                object.basic.image->cropLeft!=0 || object.basic.image->cropRight!=0) add("image-crop");
            if (object.basic.image->pixelGrid==16 || object.basic.image->pixelGrid==64) add("fixed-pixel-grid");
            if (!object.basic.image->shadow.hasDefaultSettings()) add("image-shadow");
            if (object.basic.image->shadow.type==ImageShadowType::Floor ||
                object.basic.image->shadow.floor!=ImageFloorShadowOptions{}) add("image-floor-shadow");
            if (object.basic.image->flipX || object.basic.image->flipY) add("image-flip");
            if (object.basic.image->colorFill!=ImageColorFill{}) add("image-color-fill");
            if (object.basic.image->filterMode==ImageFilterMode::Nearest) add("image-filter-nearest");
            if (object.basic.image->nineSlice!=ImageNineSlice{}) add("image-nine-slice");
        }
        if (object.item()) addComponent(ComponentType::Item);
        if (object.custom.item && object.custom.item->tooltip) add(content::itemTooltipCapability);
        if (object.custom.item && object.custom.item->stretchImage) add(content::itemStretchImageCapability);
        if (object.custom.slot) addComponent(ComponentType::Slot);
        if (object.custom.slot && object.custom.slot->itemSizeLink) {
            add(content::slotItemSizeRatiosCapability);
            if (object.custom.slot->itemSizeLink->positionRatios) add(content::slotItemPositionRatiosCapability);
            if (!object.custom.slot->itemSizeLink->sizeEnabled) add(content::slotItemIndependentPositionCapability);
        }
        if (object.transform.rotation!=0) add("object-rotation");
        if (object.transform.updateMs!=-1) add("object-update-ms");
        if (object.transform.resizePivotX!=ResizePivotX::Center ||
            object.transform.resizePivotY!=ResizePivotY::Center) add("object-resize-pivot");
        if (object.basic.childSize) addComponent(ComponentType::ChildSize);
        if (object.basic.animation) addComponent(ComponentType::Animation);
        if (object.inputPolicyVersion) add("paint-order-input");
        if (!object.transform.transparentClickThrough) add(content::transparentClickThroughCapability);
        if (object.transform.blockEditInput)
            add(content::editInputBlockingCapability);
        if (object.basic.inputGroup) addComponent(ComponentType::InputGroup);
        if (object.basic.hoverFeedback) {
            addComponent(ComponentType::HoverFeedback);add(content::mouseEmphasisPressCapability);
        }
        if (const auto& feedback=object.basic.hoverFeedback;feedback &&
            (isBackEase(feedback->enter.ease) || isBackEase(feedback->exit.ease) || isBackEase(feedback->press.ease) ||
             isBackEase(feedback->clickExpand.ease) || isBackEase(feedback->clickReturn.ease))) add(content::animationBackEasingCapability);
        if (object.basic.particlePlayback) addComponent(ComponentType::ParticlePlayback);
        if (object.basic.audioPlayback) {
            addComponent(ComponentType::AudioPlayback);
            if (!object.basic.audioPlayback->playlistId.empty()) add("audio-playlists");
        }
        if (object.basic.animation && !object.basic.animation->clips.empty())
            add(content::animationCompositionCapability);
        if (object.basic.animation && object.basic.animation->showStartScale!=defaultShowStartScale)
            add(content::animationShowScaleCapability);
        if (object.basic.animation && object.basic.animation->releaseEndScale!=defaultReleaseEndScale)
            add(content::animationReleaseScaleCapability);
        if (const auto& animation=object.basic.animation; animation &&
            (isBackEase(animation->show.ease) || isBackEase(animation->value.ease) ||
             isBackEase(animation->release.ease) ||
             std::any_of(animation->clips.begin(),animation->clips.end(),[&](const auto& entry) {
                 return std::any_of(entry.second.effects.begin(),entry.second.effects.end(),[&](const auto& effect) {
                     return isBackEase(effect.transition.ease);
                 });
             })))
            add(content::animationBackEasingCapability);
        if (object.custom.slot || object.custom.objectGroup) addComponent(ComponentType::ObjectGroup);
        if (object.custom.slotPresentation) addComponent(ComponentType::SlotPresentation);
        if (object.basic.hoverSend || object.basic.hoverReceive) addComponent(ComponentType::HoverSend);
        if (object.basic.hoverReceive && object.basic.hoverReceive->mode==HoverDisplayMode::FollowHoveredX)
            add(content::hoverFollowXCapability);
        if (object.custom.objectGroup) add("object-groups");
        if (object.custom.objectGroup && object.custom.objectGroup->hoverLayout) add(content::slotHoverLayoutCapability);
        if (object.custom.objectGroup && object.custom.objectGroup->publicPrefab) add(content::publicObjectGroupPrefabCapability);
        if (const auto& group=object.custom.objectGroup) {
            if (group->fixedCells) add(content::fixedObjectGroupCellsCapability);
            if (group->hoverLayout && group->hoverLayout->grid) add(content::slotGridHoverLayoutCapability);
        }
        if (object.basic.editExposure && object.basic.editExposure->selectInSlot)
            add(content::directSlotItemEditSelectionCapability);
        if (object.custom.indicatorBar) addComponent(ComponentType::IndicatorBar);
        if (object.custom.clock) addComponent(ComponentType::Clock);
        if (object.custom.clockText) addComponent(ComponentType::ClockText);
        if (!object.disabledComponents.empty()) add("component-activation");
        // Existing capability order stays stable; a new registered component
        // still contributes its base requirement if a specialized branch is missed.
        for (const auto& descriptor:componentDescriptors)
            if (descriptor.capability && hasComponent(object,descriptor.type)) add(descriptor.capability);
    }
    if (!scene.imageVisuals.empty()) add(asset_script::sharedImageVisualCapability);
    if (!scene.particleDefinitions.empty() || !scene.eventBindings.empty()) add(content::assetParticlesCapability);
    if (!scene.audio.empty()) {add("audio-playback");add("audio-playlists");}
    if (hasDetailSceneOpenEvents(scene.eventBindings) || scene.audio.hasDetailSceneOpenEvents())
        add(content::detailSceneOpenEffectsCapability);
    return result;
}
content::ContentContract selectionContract(const ProbeState& current,const ProbeState& selected) {
    const auto info=metadata(current); std::set<ObjectId> selectedIds;
    for (const auto& object:selected.objects) selectedIds.insert(object.id);
    content::ContentContract result; result.requirements=sceneRequirements(selected,true);
    const auto sceneSource=contentContract(info);
    std::vector<content::ContentOrigin> sources{sceneSource.origin};
    result.requirements=content::mergeRequirements(result.requirements,sceneSource.requirements);
    for (const auto& instance:info.at("instances")) {
        bool included=false;
        for (const auto& element:instance.at("elements").items()) if (selectedIds.contains(element.value().get<ObjectId>())) { included=true; break; }
        if (!included) continue;
        const auto source=contentContract(instance); sources.push_back(source.origin);
        result.requirements=content::mergeRequirements(result.requirements,source.requirements);
    }
    result.origin=content::deriveOrigin(sources); return result;
}
void annotateContract(Json& value,bool publicationVerified=false) {
    // Invalid metadata is reported on the affected entry, never as an empty
    // replacement catalog. Authoritative checks also run before applying it.
    try {
        const auto contract=contentContract(value); const auto status=content::checkCompatibility(contract.requirements,content::wallpaperHudRuntime());
        value["contentContract"]=content::toJson(contract);
        value["compatibility"]=content::compatibilityJson(status);
    } catch (...) { value["compatibility"]={{"compatible",false},{"reason","Invalid content contract metadata."}}; }
    // A manifest may claim a published origin even if it came from local import.
    // Only a durable receipt from the verified public installer gives this flag.
    value["publicationVerified"]=publicationVerified;
}
ProbeState readSceneFile(const Path& path) {
    auto loaded=loadProbeState(profileReadPath(path)); if (FAILED(loaded.code)) throw loaded.code;
    if (!loaded.found) throw E_INVALIDARG; return std::move(loaded.state);
}
enum class AssetRevisionStorage { Source, Installed };
struct AssetRevisionScene {
    ProbeState scene;
    bool hasBinary;
};
ProbeState normalizedAssetPackageScene(ProbeState scene) {
    // The installed derivative rounds geometry and retains the authored hover and Slot link values.
    if (const auto code=prepareSceneCandidate(scene,{},nullptr,SceneInputPolicy::AssetPackage);FAILED(code))
        throw code;
    return scene;
}
AssetRevisionScene readAssetRevisionScene(const Path& directory,const Json& manifest,const ProbeState& compiled,
    AssetRevisionStorage storage) {
    const auto binary=directory/L"scene.bin";
    if (storage==AssetRevisionStorage::Source && !std::filesystem::is_regular_file(profile_detail::ioPath(binary)))
        return {compiled,false};
    auto scene=readSceneFile(binary);
    if (!sameAssetObjectOrder(scene,compiled))
        throw std::wstring(L"에셋 스크립트와 파생 장면이 일치하지 않습니다.");
    const auto actual=canonicalAssetScene(scene);
    // Either the exact immutable source calculation or its exact whole-unit
    // derivative is valid. Compare the binary as read so mismatches are visible.
    const auto matches=[&](const ProbeState& expected) {
        return actual==canonicalAssetScene(expected) || actual==canonicalAssetScene(normalizedAssetPackageScene(expected));
    };
    if (!matches(compiled)) {
        // Earlier v62 builders could write the derived v3 record while the
        // ASCRT still declared a size-only link. Reproduce that projection
        // from the verified source and compare the complete result.
        const bool sizeOnly=std::ranges::any_of(compiled.objects,[](const SavedObject& object) {
            const auto& slot=object.custom.slot;
            return slot && slot->itemSizeLink && !slot->itemSizeLink->positionRatios;
        });
        if (!sizeOnly || !matches(compileAssetScripts(directory,manifest,
            SceneInputPolicy::AssetSourceWithDerivedSlotPositions).scene))
            throw std::wstring(L"에셋 스크립트와 파생 장면이 일치하지 않습니다.");
    }
    return {std::move(scene),true};
}
void writeSceneFile(const Path& path,const ProbeState& scene) {
    const auto code=saveProbeState(path,scene); if (FAILED(code)) throw code;
}
} // namespace

#include "native/domains/editor/object_group_default_fields.inl"
#include "object_library_store.inl"

Json contentSceneProjection(const ProbeState& scene) {
    return sceneJson(scene);
}

ContentCatalogSystem::ContentCatalogSystem(Path dataRoot):root(profile_detail::normalized(dataRoot)),
        library(root/L"library"),assets(library/L"assets"),hudPacks(root/preset_format::storageDirectory),staging(library/L"staging") {
        try {
            if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(library/L"catalog.json")))) {
                const auto loaded=readJson(library/L"catalog.json");
                const auto version=exactVersion(loaded);
                unsupportedVersion=version!=preset_format::catalogVersion;
                if (unsupportedVersion ||
                    !loaded.at("assets").is_array() || !loaded.at("presets").is_array()) throw E_INVALIDARG;
                const auto validateFonts=[](const Json& descriptor) {
                    if (descriptor.contains("fontResources")) {
                        const auto& fonts=descriptor.at("fontResources");if (!fonts.is_array() || fonts.size()>stateLimits::objects) throw E_INVALIDARG;
                        for (const auto& font:fonts) if (!font.is_string() || !safePackageName(font.get<std::string>()) || font.get<std::string>().find('/')!=std::string::npos) throw E_INVALIDARG;
                    }
                    if (descriptor.contains("audioResources")) {
                        const auto& audio=descriptor.at("audioResources");
                        if (!audio.is_array() || audio.size()>stateLimits::objects) throw E_INVALIDARG;
                        for (const auto& file:audio) if (!file.is_string() ||
                            !validAudioResourceFileName(wide(file.get<std::string>()))) throw E_INVALIDARG;
                    }
                };
                catalog=loaded; catalog["assets"]=Json::array(); catalog["presets"]=Json::array();
                catalog.erase("restore");
                using PublishedIdentity=std::pair<std::string,std::string>;
                for (const auto* kind:{"assets","presets"}) {
                    std::set<std::string> ids;
                    std::map<PublishedIdentity,std::string> publishedIds;
                    for (std::size_t index=0;index<loaded.at(kind).size();++index) {
                        const auto& entry=loaded.at(kind)[index];
                        try {
                            const auto id=entry.at("id").get<std::string>();
                            if (!safeId(id) || !ids.insert(id).second || !entry.at("name").is_string()) throw E_INVALIDARG;
                            if ((entry.contains("favorite") && !entry.at("favorite").is_boolean()) || (entry.contains("deleted") && !entry.at("deleted").is_boolean())) throw E_INVALIDARG;
                            std::optional<PublishedIdentity> publishedIdentity;
                            std::set<std::string> publishedVersions;
                            std::set<unsigned> publishedRevisions;
                            const auto validatePublication=[&](const Json& revision,const char* idField) {
                                const auto receipt=publishedPackageReceipt(id,revision,idField);
                                PublishedIdentity identity{receipt.at("publisherId").get<std::string>(),
                                    receipt.at("packageId").get<std::string>()};
                                const bool revisioned=std::string_view(kind)=="assets" &&
                                    content::revisionedPublicAsset(identity.first,identity.second);
                                if ((publishedIdentity && *publishedIdentity!=identity) ||
                                    !publishedRevisions.insert(revisionField(revision,"revision")).second ||
                                    (!revisioned && !publishedVersions.insert(receipt.at("packageVersion").get<std::string>()).second))
                                    throw E_INVALIDARG;
                                publishedIdentity=std::move(identity);
                            };
                            if (std::string_view(kind)=="assets") {
                                if (!entry.at("revisions").is_array() || entry.at("revisions").empty()) throw E_INVALIDARG;
                                const auto latest=revisionField(entry,"latestRevision"); bool found=false;
                                for (const auto& revision:entry.at("revisions")) {
                                    validateFonts(revision);
                                    const auto number=revisionField(revision,"revision"); found=found || number==latest;
                                    if (!revision.at("layouts").is_array() || !revision.at("resources").is_array()) throw E_INVALIDARG;
                                    if (!revision.at("hash").is_string()) throw E_INVALIDARG;
                                    for (const auto& resource:revision.at("resources")) if (!resource.is_string() || !safePackageName(resource.get<std::string>()) || resource.get<std::string>().find('/')!=std::string::npos) throw E_INVALIDARG;
                                    for (const auto& layout:revision.at("layouts")) if (!layout.at("id").is_string() || !layout.at("name").is_string()) throw E_INVALIDARG;
                                    if (revision.contains("publication")) validatePublication(revision,"assetId");
                                }
                                if (!found) throw E_INVALIDARG;
                            } else {
                                validateFonts(entry);
                                if (!entry.at("revisions").is_array() || entry.at("revisions").empty() || !entry.at("latestRevision").is_number_integer()) throw E_INVALIDARG;
                                const auto latest=revisionField(entry,"latestRevision"); bool found=false;
                                for (const auto& revision:entry.at("revisions")) {
                                    const auto number=revisionField(revision,"revision"); found=found || number==latest;
                                    if (revision.at("devRevision")!=std::string("r1.dev.")+std::to_string(number) ||
                                        !revision.at("file").is_string() || !revision.at("hash").is_string()) throw E_INVALIDARG;
                                    if (preset_format::supportsPackageVersion(revision.value("packageVersion",0u))) {
                                        const auto& requirements=revision.at("assetRequirements");
                                        if (!isPrefabDigest(revision.at("hash").get_ref<const std::string&>()) ||
                                            !requirements.is_array() || requirements.size()>stateLimits::objects) throw E_INVALIDARG;
                                        std::set<std::pair<std::string,unsigned>> unique;
                                        for (const auto& requirement:requirements) {
                                            if (!requirement.is_object() || requirement.size()!=2) throw E_INVALIDARG;
                                            const auto asset=requirement.at("assetId").get<std::string>();
                                            const auto source=requirement.at("sourceRevision").get<std::string>();
                                            if (!safeId(asset) || !source.starts_with("r1.dev.")) throw E_INVALIDARG;
                                            const auto origin=revisionField(Json{{"revision",source.substr(7)}},"revision");
                                            if (source!="r1.dev."+std::to_string(origin) || !unique.emplace(asset,origin).second)
                                                throw E_INVALIDARG;
                                        }
                                    } else if (!revision.at("assetPins").is_array()) throw E_INVALIDARG;
                                    if (revision.contains("publication")) {
                                        validatePublication(revision,"presetId");
                                        validatePublishedPresetDependencies(revision,revision.at("publicDependencies"));
                                    }
                                }
                                if (!found) throw E_INVALIDARG;
                            }
                            if (publishedIdentity && !publishedIds.emplace(*publishedIdentity,id).second) throw E_INVALIDARG;
                            catalog[kind].push_back(entry);
                        } catch (...) { writable=false; diagnostics.push_back({{"domain","catalog"},{"kind",kind},{"index",index},{"reason","invalid-entry"}}); }
                    }
                }
                if (!writable) loadError=L"라이브러리의 일부 항목이 손상되었습니다. 정상 항목은 읽을 수 있으며 복구 전 저장하지 않습니다.";
            }
        } catch (...) {
            writable=false; loadError=L"라이브러리 정보를 읽지 못했습니다. 기존 파일을 보존합니다.";
            diagnostics.push_back({{"domain","catalog"},{"reason",unsupportedVersion?"unsupported-version":"invalid-root"},{"recoveryRequired",true}});
        }
    }

bool ContentCatalogSystem::assignMissingAssetInstallOrdinals() {
    constexpr auto field="firstInstallOrdinal";
    constexpr std::uint64_t largestWireInteger=(std::uint64_t{1}<<53)-1;
    std::set<std::uint64_t> used;
    std::vector<Json*> missing;
    for (auto& asset:catalog.at("assets")) {
        if (builtin_asset::isId(asset.at("id").get_ref<const std::string&>())) continue;
        const auto ordinal=asset.find(field);
        if (ordinal!=asset.end() && ordinal->is_number_unsigned()) {
            const auto value=ordinal->get<std::uint64_t>();
            if (value && value<=largestWireInteger && used.insert(value).second) continue;
        }
        missing.push_back(&asset);
    }
    auto latest=used.empty()?std::uint64_t{}:*used.rbegin();
    if (largestWireInteger-latest<missing.size()) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    for (auto* asset:missing) (*asset)[field]=++latest;
    return !missing.empty();
}

void ContentCatalogSystem::saveCatalog() {
    if (!writable) throw std::wstring(loadError);
    assignMissingAssetInstallOrdinals();
    writeJsonAtomic(library/L"catalog.json",catalog);
}

Json& ContentCatalogSystem::findAsset(const std::string& id) {
        for (auto& asset:catalog["assets"]) if (asset.value("id",std::string{})==id && !asset.value("deleted",false)) return asset;
        throw std::wstring(L"선택한 에셋을 찾을 수 없습니다.");
    }
Json& ContentCatalogSystem::findHudPack(const std::string& id) {
        for (auto& pack:catalog["presets"]) if (pack.value("id",std::string{})==id && !pack.value("deleted",false)) return pack;
        throw std::wstring(L"선택한 프리셋을 찾을 수 없습니다.");
    }

namespace preset_detail_merge { struct Result; }

struct LibraryManager::Impl : private ContentCatalogSystem {
    explicit Impl(Path dataRoot):ContentCatalogSystem(std::move(dataRoot)) {}
    std::map<std::string,std::weak_ptr<const SlotHighlightImages>> slotHighlightCache;
    Json builtinAssetPin;
    // Only a validated startup bundle or an embedded asset install opens this scope.
    bool allowDevelopmentBundleRefresh{};
    bool canReplaceDevelopmentArtifact(unsigned revision,const Json& artifact) const {
        if (mutableDevelopmentHead(revision,artifact)) return true;
#if !defined(HUD_DISTRIBUTION_BUILD) || !HUD_DISTRIBUTION_BUILD
        return allowDevelopmentBundleRefresh && revision==developmentContentRevision &&
            (!artifact.contains("contentContract") ||
             content::parseContract(artifact.at("contentContract")).origin.kind!=content::OriginKind::Published);
#else
        return false;
#endif
    }
    void storeImportedRevisionDescriptor(Json& revisions,const Json& descriptor) const {
        const auto revision=revisionField(descriptor,"revision");
        for (auto& saved:revisions) if (revisionField(saved,"revision")==revision) {
            if (!canReplaceDevelopmentArtifact(revision,saved) || !canReplaceDevelopmentArtifact(revision,descriptor))
                throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            saved=descriptor; return;
        }
        revisions.push_back(descriptor);
    }
    // Visible only inside this private implementation, never through the
    // library's public interface.
    using ContentCatalogSystem::root;
    using ContentCatalogSystem::library;
    using ContentCatalogSystem::assets;
    using ContentCatalogSystem::hudPacks;
    using ContentCatalogSystem::catalog;
    using ContentCatalogSystem::writable;
    using ContentCatalogSystem::diagnostics;
    using ContentCatalogSystem::loadError;
    using ContentCatalogSystem::saveCatalog;
    using ContentCatalogSystem::assignMissingAssetInstallOrdinals;
    using ContentCatalogSystem::findAsset;
    using ContentCatalogSystem::findHudPack;
    Path versionPath(const std::string& id,unsigned revision) const {
        if (!safeId(id) || !revision || revision>1000000) throw E_INVALIDARG;
        return assets/wide(id)/L"versions"/std::to_wstring(revision);
    }
    Path developmentSnapshotPath(const Json& pin) const;
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    void retireMergedDevelopmentSnapshots(const ProbeState& previous,const ProbeState& saved,
        ProfileTransaction& transaction,const Path& sceneFile,const Json* migratedSponge=nullptr);
#endif
    void preserveDevelopmentPackage(const Path& source,const Json& replacement);
    Path snapshotPackagePath(const Json& instance);
    std::pair<ProbeState,Json> readExactInstancePackage(const Json& instance,Path* verifiedDirectory=nullptr,
        const PlacementPackages* placementPackages=nullptr);
    void retainPlacementPackage(PlacementPackages* placementPackages,const Path& directory,
        const std::pair<ProbeState,Json>& package);
    Json remapInstanceControlReferences(const Json& instance,const ProbeState& replacement,const Json& manifest);
    unsigned nextRevision(const Json& asset) {
        if (mutableDevelopmentHead(developmentContentRevision)) return developmentContentRevision;
        auto revision=revisionField(asset,"latestRevision"); const auto id=asset.at("id").get<std::string>();
        do {
            if (revision>=stateLimits::revisions) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
            ++revision;
        } while (std::filesystem::exists(profile_detail::ioPath(profileReadPath(versionPath(id,revision)))));
        // An old, unregistered final directory is never overwritten/deleted.
        // Reserving the next free revision makes retry possible conservatively.
        return revision;
    }
    Path makeStage() { return profileScratchDirectory(); }
    std::string runtimePath(const std::string& filename) const {
        if (!safePackageName(filename) || filename.find('/')!=filename.npos) throw E_INVALIDARG;
        return pathText(root/L"images"/wide(filename));
    }
    std::string audioRuntimePath(const std::string& filename) const {
        if (!safePackageName(filename) || filename.find('/')!=filename.npos ||
            !validAudioResourceFileName(wide(filename))) throw E_INVALIDARG;
        return pathText(root/L"audio"/wide(filename));
    }
    Path exactAssetImagePath(const Json& resource) const {
        return asset_resource_paths::retainedImagePath(root,resource.at("runtimeFile").get_ref<const std::string&>(),
            resource.at("sha256").get_ref<const std::string&>());
    }
    Json packageResources(ProbeState& scene,const Path& directory,std::vector<SavedObject> definitionObjects={}) {
        Json resources=Json::array(); std::set<std::string> names;
        std::map<std::string,std::string> contents;
        std::map<Path,std::string> imageHashes; std::set<Path> repeatedImagePaths;
        const auto packageImage=[&](std::wstring& path) {
            profileCancellationPoint();
            const Path source(path); if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(source)))) throw std::wstring(L"에셋에 필요한 이미지 파일을 찾을 수 없습니다.");
            const auto filename=pathText(source.filename());
            if (!safePackageName(filename) || filename.find('/')!=filename.npos || _wcsicmp(source.extension().c_str(),L".whasset")) throw std::wstring(L"내부 이미지 가져오기가 완료된 뒤 다시 저장하세요.");
            const auto key=profile_detail::normalized(source);
            const auto previous=imageHashes.find(key);
            const auto expected=previous==imageHashes.end()?fileHash(source):previous->second;
            const auto relative="resources/"+filename;
            if (previous==imageHashes.end()) imageHashes.emplace(key,expected);
            else repeatedImagePaths.insert(key);
            if (names.insert(relative).second) {
                const auto target=directory/pathValue(relative); std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
                std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(source)),profile_detail::ioPath(target),std::filesystem::copy_options::overwrite_existing);
                if (fileHash(target)!=expected || fileHash(source)!=expected) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                contents.emplace(relative,expected);
                resources.push_back({{"path",relative},{"sha256",expected},{"kind","image"},{"runtimeFile",filename}});
            }
            else if (contents.at(relative)!=expected) throw std::wstring(L"같은 이름을 가진 서로 다른 이미지 리소스가 있습니다.");
            path=wide(relative);
        };
        const auto packageObjectImages=[&](SavedObject& object) {
            if (object.basic.image && !object.basic.image->path.empty()) packageImage(object.basic.image->path);
            if (object.custom.indicatorBar && !object.custom.indicatorBar->emptyImagePath.empty()) packageImage(object.custom.indicatorBar->emptyImagePath);
        };
        for (auto& object:scene.objects) packageObjectImages(object);
        for (auto& object:definitionObjects) packageObjectImages(object);
        for (auto& definition:scene.particleDefinitions) if (!definition.config.imagePath.empty()) packageImage(definition.config.imagePath);
        const auto packageFont=[&](TextComponent& text) {
            auto& font=text.font;if (font.path.empty()) return;
            Path source(font.path);
            if (!source.is_absolute()) { if (!safePackageName(narrow(font.path))) throw E_INVALIDARG;source=root/L"fonts"/source.filename(); }
            auto extension=source.extension().wstring();
            std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
            const auto expectedRelative="resources/fonts/"+font.hash+narrow(extension);
            if (const auto packaged=contents.find(expectedRelative);packaged!=contents.end()) {
                if (packaged->second!=font.hash) throw E_INVALIDARG;
                font.path=wide(expectedRelative);return;
            }
            std::shared_ptr<const void> verifiedFont;
            if (!verifyTextFont(source,font.hash,&verifiedFont)) throw std::wstring(L"에셋에 필요한 폰트가 손상되었거나 없습니다.");
            const auto imported=importTextFont(root,TextFont{font.family,source.wstring(),font.hash,font.faceIndex});
            source=Path(imported.path);const auto filename=pathText(source.filename());
            const auto relative="resources/fonts/"+filename;
            if (names.insert(relative).second) {
                const auto target=directory/pathValue(relative);std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
                std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(source)),profile_detail::ioPath(target),std::filesystem::copy_options::overwrite_existing);
                if (fileHash(target)!=font.hash || fileHash(source)!=font.hash) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                contents.emplace(relative,font.hash);
                resources.push_back({{"path",relative},{"sha256",font.hash},{"kind","font"},{"runtimeFile",filename}});
            } else if (contents.at(relative)!=font.hash) throw E_INVALIDARG;
            font.path=wide(relative);
        };
        for (auto& object:scene.objects) if (object.basic.text) packageFont(*object.basic.text);
        for (auto& object:definitionObjects) if (object.basic.text) packageFont(*object.basic.text);
        const auto packageAudio=[&](std::wstring& path) {
            if (path.empty()) return;
            profileCancellationPoint();
            const Path source(path);
            const auto key=managedAudioKey(root,source);
            const auto filename=pathText(source.filename());
            if (!key || !validAudioResourceFileName(source.filename().wstring()) ||
                !verifyAudioAsset(source,*key)) throw std::wstring(L"에셋에 필요한 오디오 파일이 손상되었거나 없습니다.");
            const auto held=leaseAudioAsset(source);
            const auto relative="resources/audio/"+filename;
            if (names.insert(relative).second) {
                const auto target=directory/pathValue(relative);
                std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
                std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(source)),profile_detail::ioPath(target),
                    std::filesystem::copy_options::overwrite_existing);
                if (fileHash(target)!=*key || fileHash(source)!=*key) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                contents.emplace(relative,*key);
                resources.push_back({{"path",relative},{"sha256",*key},{"kind","audio"},{"runtimeFile",filename}});
            } else if (contents.at(relative)!=*key) throw E_INVALIDARG;
            path=wide(relative);
        };
        for (auto& object:scene.objects) if (object.basic.audioPlayback) packageAudio(object.basic.audioPlayback->path);
        for (auto& object:definitionObjects) if (object.basic.audioPlayback) packageAudio(object.basic.audioPlayback->path);
        for (auto& playlist:scene.audio.playlists) for (auto& path:playlist.tracks) packageAudio(path);
        for (const auto& source:repeatedImagePaths)
            if (fileHash(source)!=imageHashes.at(source)) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        return resources;
    }
    void materialize(ProbeState& scene,const Path& directory,const Json& manifest) {
        checkRuntime(manifest);
        const AssetParticleScope scope{manifest.at("assetId").get<std::string>(),manifest.at("hash").get<std::string>()};
        for (auto& definition:scene.particleDefinitions) {
            definition.assetId=scope.assetId;definition.revisionHash=scope.revisionHash;
        }
        for (auto& playlist:scene.audio.playlists) {playlist.assetId=scope.assetId;playlist.revisionHash=scope.revisionHash;}
        std::map<std::string,Path> resources;
        std::map<std::string,Path> audioResources;
        std::size_t verified=0;
        for (const auto& resource:manifest.at("resources")) {
            profileCancellationPoint();
            profileProgress(ProfileProgressStage::verify,verified++,manifest.at("resources").size());
            const auto relative=resource.at("path").get<std::string>(); if (!safePackageName(relative)) throw E_INVALIDARG;
            const auto source=directory/pathValue(relative);
            if (fileHash(source)!=resource.at("sha256").get<std::string>()) throw std::wstring(L"저장된 에셋 리소스가 손상되어 적용할 수 없습니다.");
            const auto kind=resource.value("kind",std::string{});
            if (kind!="image" && kind!="font" && kind!="audio") continue;
            const auto filename=resource.at("runtimeFile").get<std::string>();
            if (!safePackageName(filename) || filename.find('/')!=filename.npos) throw E_INVALIDARG;
            const Path target=kind=="font"?root/L"fonts"/wide(filename):
                kind=="audio"?pathValue(audioRuntimePath(filename)):
                exactAssetImagePath(resource);
            if (kind=="audio" && (relative!="resources/audio/"+filename ||
                !verifyAudioAsset(source,resource.at("sha256").get<std::string>()))) throw E_INVALIDARG;
            if (kind=="font" && !verifyTextFont(source,resource.at("sha256").get<std::string>())) throw E_INVALIDARG;
            if (!std::filesystem::exists(profile_detail::ioPath(profileReadPath(target))) || fileHash(profileReadPath(target))!=resource.at("sha256").get<std::string>()) {
                if (kind=="image") static_cast<void>(readImageAsset(profileReadPath(source),{}));
                const auto temporary=profileWritePath(target);
                std::filesystem::create_directories(profile_detail::ioPath(temporary.parent_path()));
                std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(source)),profile_detail::ioPath(temporary),std::filesystem::copy_options::overwrite_existing);
            }
            resources.emplace(relative,target);
            if (kind=="audio" && !audioResources.emplace(relative,target).second) throw E_INVALIDARG;
        }
        for (auto& playlist:scene.audio.playlists) for (auto& path:playlist.tracks) {
            const auto found=audioResources.find(narrow(path));if (found==audioResources.end()) throw E_INVALIDARG;
            path=found->second.wstring();
        }
        for (auto& object:scene.objects) {
            if (object.basic.audioPlayback && !object.basic.audioPlayback->path.empty()) {
                const auto found=audioResources.find(narrow(object.basic.audioPlayback->path));
                if (found==audioResources.end()) throw E_INVALIDARG;
                object.basic.audioPlayback->path=found->second.wstring();
            }
            if (object.basic.image && !object.basic.image->path.empty()) {
                const auto found=resources.find(narrow(object.basic.image->path)); if (found==resources.end()) throw E_INVALIDARG;
                object.basic.image->path=found->second.wstring();
            }
            if (object.custom.indicatorBar && !object.custom.indicatorBar->emptyImagePath.empty()) {
                const auto found=resources.find(narrow(object.custom.indicatorBar->emptyImagePath)); if (found==resources.end()) throw E_INVALIDARG;
                object.custom.indicatorBar->emptyImagePath=found->second.wstring();
            }
        }
        for (auto& definition:scene.particleDefinitions) if (!definition.config.imagePath.empty()) {
            const auto found=resources.find(narrow(definition.config.imagePath));if (found==resources.end()) throw E_INVALIDARG;
            definition.config.imagePath=found->second.wstring();
        }
        for (auto& object:scene.objects) if (object.basic.text && !object.basic.text->font.path.empty()) {
            const auto found=resources.find(narrow(object.basic.text->font.path));if (found==resources.end()) throw E_INVALIDARG;
            const auto& font=object.basic.text->font;
            if (!verifyTextFont(found->second,font.hash)) throw E_INVALIDARG;
            object.basic.text->font.path=found->second.wstring();
        }
    }
    void materializePublicDefinition(AssetPublicDefinition& definition,const Json& verifiedManifest) const {
        const auto resolve=[&](std::wstring& path,const char* kind) {
            if (path.empty()) return;
            const auto relative=narrow(path);
            const auto& entries=verifiedManifest.at("resources");
            const auto found=std::find_if(entries.begin(),entries.end(),[&](const Json& entry) {
                return entry.at("path")==relative && entry.at("kind")==kind;
            });
            if (found==entries.end()) throw E_INVALIDARG;
            const auto filename=found->at("runtimeFile").get<std::string>();
            if (!safePackageName(filename) || filename.find('/')!=filename.npos) throw E_INVALIDARG;
            if (std::string_view(kind)=="font") path=(root/L"fonts"/wide(filename)).wstring();
            else if (std::string_view(kind)=="audio") path=pathValue(audioRuntimePath(filename)).wstring();
            else path=exactAssetImagePath(*found).wstring();
        };
        auto& object=definition.object;
        if (object.basic.image) resolve(object.basic.image->path,"image");
        if (object.basic.text) resolve(object.basic.text->font.path,"font");
        if (object.basic.audioPlayback) resolve(object.basic.audioPlayback->path,"audio");
        if (object.custom.indicatorBar) resolve(object.custom.indicatorBar->emptyImagePath,"image");
    }
    std::pair<ProbeState,Json> readPackage(const Path& directory) {
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
        observeInteractiveEdit(&InteractiveEditMetrics::packageReads);
#endif
        const auto readPhase=[&](const char* phase) {
            (void)phase;
        };
        readPhase("manifest");
        profileCancellationPoint();
        const auto source=profileReadPath(directory);
        auto manifest=readJson(source/L"manifest.json");
        if (manifest.value("format",std::string{})!="WallpaperHUD.Asset") throw E_INVALIDARG;
        if (exactVersion(manifest)!=12 || manifest.value("scene",std::string{})!="scene.bin" ||
            manifest.value("legacyGroupFields",true)) throw E_INVALIDARG;
        const auto revision=revisionField(manifest,"revision");
        if (manifest.at("devRevision").get<std::string>()!=std::string("r1.dev.")+std::to_string(revision)) throw E_INVALIDARG;
        checkRuntime(manifest);
        if (manifest.contains("studioOptions") || manifest.contains("userControls") || manifest.contains("assetScripts") ||
            manifest.contains("commonOptions") || manifest.contains(assetPublicDefinitionsKey) ||
            manifest.contains(retiredPlacementDefinitionHashesKey)) throw E_INVALIDARG;
        readPhase("scripts");
        const auto bundle=compileAssetScripts(source,manifest);
        readPhase("binary");
        auto scene=readAssetRevisionScene(source,manifest,bundle.scene,AssetRevisionStorage::Installed).scene;
        if (textHash(assetScriptLogical(manifest).dump())!=manifest.at("hash").get<std::string>())
            throw std::wstring(L"에셋 스크립트 개정의 내용이 변경되어 적용할 수 없습니다.");
        manifest=enrichScriptManifest(std::move(manifest),bundle);
        scene.nextObjectId=std::max(scene.nextObjectId,stateUnsigned(manifest.at("nextStableId")));
        readPhase("layouts");
        validateAssetLayouts(scene,manifest.at("layouts"));
        readPhase("options");
        readPhase("candidate");
        const auto prepared=prepareSceneCandidate(scene); if (FAILED(prepared)) throw prepared;
        readPhase("resources");
        materialize(scene,source,manifest);
        // Hash the portable scene first; path-valued public controls use the
        // absolute runtime paths produced by checked resource materialization.
        readPhase("user-controls");
        const auto specialPolicy=userEditSpecialPolicy(manifest.at("assetScripts"));
        userEditCheckedControls(manifest.at("userControls"),scene,true,nullptr,&specialPolicy);
        if (const auto hr=resolveObjectOutlines(scene);FAILED(hr)) throw hr;
        readPhase("done");
        return {std::move(scene),std::move(manifest)};
    }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    Json writeVersion(const std::string& id,unsigned revision,ProbeState scene,Json layouts,const Json& command,
                      content::ContentContract contract={},ObjectId stableHighwater=1,
                      const Json* galleryManifest=nullptr,const Path& galleryDirectory={},
                      const Json* previousManifest=nullptr,
                      const std::set<std::string>* retiredCurrentDefinitions=nullptr) {
        const auto writePhase=[&](const char* phase) {
            (void)phase;
        };
        profileCancellationPoint();
        if (command.contains("studioOptions")) throw E_INVALIDARG;
        if (!std::any_of(layouts.begin(),layouts.end(),[](const Json& layout){return stringField(layout,"id")=="default";}))
            throw std::wstring(L"에셋에는 default 레이아웃이 필요합니다.");
        writePhase("outline-styles");
        if (const auto hr=resolveObjectOutlines(scene);FAILED(hr)) throw hr;
        std::erase(contract.requirements.requiredCapabilities,content::transparentClickThroughCapability);
        std::erase(contract.requirements.requiredCapabilities,content::editInputBlockingCapability);
        std::erase(contract.requirements.requiredCapabilities,content::slotItemSizeRatiosCapability);
        std::erase(contract.requirements.requiredCapabilities,content::slotItemPositionRatiosCapability);
        std::erase(contract.requirements.requiredCapabilities,content::slotItemIndependentPositionCapability);
        std::erase(contract.requirements.requiredCapabilities,content::detailScenesCapability);
        contract.requirements=content::mergeRequirements(contract.requirements,sceneRequirements(scene,true));
        addAssetObjectOrderRequirement(contract);
        addAscrtRequirement(contract);
        addUserControlsRequirement(contract);
        const bool hasGallery=galleryManifest && galleryManifest->contains(asset_gallery::manifestField);
        const auto gallery=hasGallery?std::optional{asset_gallery::readPackage(*galleryManifest)}:std::nullopt;
        setGalleryRequirement(contract,hasGallery,gallery && gallery->hasSlotSkins());
        const auto declaredEditorLayouts=command.find(editor_layouts::workspaceKey);
        const bool hasEditorLayouts=declaredEditorLayouts!=command.end() && !declaredEditorLayouts->is_null() &&
            !declaredEditorLayouts->at("prefabs").empty();
        if (declaredEditorLayouts!=command.end() && !declaredEditorLayouts->is_null())
            editor_layouts::validate(*declaredEditorLayouts,objectEditorLayoutField,[](const auto&){return true;});
        setObjectEditorLayoutRequirement(contract,hasEditorLayouts);
        requireCompatible(contract.requirements);
        scene.nextObjectId=std::max(scene.nextObjectId,stableHighwater);
        writePhase("candidate");
        const auto prepared=prepareSceneCandidate(scene); if (FAILED(prepared)) throw prepared;
        const auto directory=makeStage();
        scene.libraryMetadata.clear(); scene.selectedHighlight.reset(); scene.settingsTab=0;
        scene.responsiveLayout.reset();
        for (auto& object:scene.objects) object.transform.monitorId.clear();
        writePhase("layouts");
        for (auto& layout:layouts) for (auto& placement:layout.at("elements"))
            placement.erase("keepOnScreen");
        normalizeAssetLayoutTransforms(layouts);
        auto definitionTransformSource=survivingDefinitionTransformSource(
            previousManifest?previousManifest:galleryManifest,layouts);
        setDefinitionTransformSourceRequirement(contract,!definitionTransformSource.empty());
        validateAssetLayouts(scene,layouts);
        // File controls describe runtime paths; packaging makes image paths relative.
        auto scriptDescriptors=command.contains("assetScripts")?command.at("assetScripts"):
            asset_script::defaultDescriptors(scene,command.value("userControls",Json::array()));
        normalizeRetainedPlacementDefinitions(scriptDescriptors,previousManifest?previousManifest:galleryManifest);
        extendAuthoredSlotPrefabs(scriptDescriptors,scene);
        declareAuthoredPublicObjects(scene,scriptDescriptors);
        compactRetainedPublicDefinitions(scriptDescriptors);
        writePhase("options");
        asset_common::applyDefaults(scene,scriptDescriptors);
        const auto specialPolicy=userEditSpecialPolicy(scriptDescriptors);
        if (command.contains("userControls"))
            replaceScriptUserControls(scriptDescriptors,userEditCheckedControls(command.at("userControls"),scene,true,nullptr,&specialPolicy));
        const auto userControls=userEditCheckedControls(scriptOptions(scriptDescriptors,"userControls"),scene,true,nullptr,&specialPolicy);
        addScriptOptionRequirements(contract,scriptDescriptors);
        requireCompatible(contract.requirements);
        writePhase("resources");
        auto portable=scene;makeAssetParticleStatePortable(portable,scriptDescriptors);makeAssetAudioStatePortable(portable,scriptDescriptors);
        std::vector<SavedObject> definitionObjects;
        if (const auto* declaration=assetEditModeDeclaration(scriptDescriptors)) {
            const auto existingImage=[&](std::string_view relative) {
                for (const auto* source:{galleryManifest,previousManifest}) if (source) {
                    const auto& entries=source->at("resources");
                    const auto found=std::ranges::find_if(entries,[&](const Json& entry) {
                        return entry.at("kind")=="image" && entry.at("path").get_ref<const std::string&>()==relative;
                    });
                    if (found!=entries.end()) {
                        const auto exact=exactAssetImagePath(*found);
                        if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(exact)))) return exact;
                    }
                }
                return pathValue(runtimePath(pathText(pathValue(std::string(relative)).filename())));
            };
            for (const auto& prefab:parseAssetMenuDeclaration(*declaration).prefabs) if (prefab.image)
                definitionObjects.push_back(edit_mode::instantiatePrefab(prefab,1,
                    existingImage(prefab.image->path).wstring(),false));
            const auto runtimeFile=[&](std::wstring& resource,const char* kind) {
                if (resource.empty()) return;
                const auto portable=narrow(resource);
                if (!safePackageName(portable) || !portable.starts_with("resources/")) throw E_INVALIDARG;
                const auto filename=pathValue(portable).filename();
                if (std::string_view(kind)=="font") resource=(root/L"fonts"/filename).wstring();
                else if (std::string_view(kind)=="audio") resource=pathValue(audioRuntimePath(pathText(filename))).wstring();
                else resource=existingImage(portable).wstring();
            };
            for (const auto& retained:declaration->value("retainedDefinitions",Json::array())) {
                if (!retained.contains("object")) continue;
                auto object=jsonObject(retained.at("object"));
                if (object.basic.image) runtimeFile(object.basic.image->path,"image");
                if (object.basic.text) runtimeFile(object.basic.text->font.path,"font");
                if (object.custom.indicatorBar) runtimeFile(object.custom.indicatorBar->emptyImagePath,"image");
                if (object.basic.audioPlayback) runtimeFile(object.basic.audioPlayback->path,"audio");
                definitionObjects.push_back(std::move(object));
            }
        }
        auto resources=packageResources(portable,directory,std::move(definitionObjects));
        writePhase("apply-layout");
        applyLayout(portable,Json{{"layouts",layouts}},"default",root);
        const auto original=stringField(command,"originalPath");
        if (!original.empty()) {
            const auto source=pathValue(original); const auto relative="originals/"+pathText(source.filename());
            if (!safePackageName(relative) || !std::filesystem::is_regular_file(profile_detail::ioPath(source))) throw E_INVALIDARG;
            const auto target=directory/pathValue(relative); std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
            std::filesystem::copy_file(profile_detail::ioPath(source),profile_detail::ioPath(target));
            resources.push_back({{"path",relative},{"sha256",fileHash(target)},{"kind","source"},{"originalName",pathText(source.filename())}});
        }
        // Resource descriptors are retained now so a later engine can carry
        // logic in the same immutable packages without changing preset shape.
        for (const auto& resource:command.value("resources",Json::array())) {
            profileCancellationPoint();
            const auto relative=resource.at("relativePath").get<std::string>(); if (!safePackageName(relative) || relative=="manifest.json" || relative=="scene.bin" || relative=="objects.json" ||
                profile_detail::same(wide(relative),wide(editor_layouts::member)) || relative.rfind("scripts/",0)==0) throw E_INVALIDARG;
            const auto source=pathValue(resource.at("path").get<std::string>()),target=directory/pathValue(relative);
            if (std::filesystem::exists(profile_detail::ioPath(target))) throw E_INVALIDARG;
            std::filesystem::create_directories(profile_detail::ioPath(target.parent_path())); std::filesystem::copy_file(profile_detail::ioPath(source),profile_detail::ioPath(target));
            resources.push_back({{"path",relative},{"sha256",fileHash(target)},{"kind",resource.value("kind",std::string("logic"))},
                {"engine",resource.value("engine",std::string("wallpaper-hud"))}});
        }
        if (hasGallery) {
            if (gallery->assetId!=id || galleryDirectory.empty()) throw E_INVALIDARG;
            std::set<std::string> emitted;
            for (const auto& resource:resources) emitted.insert(resource.at("path").get<std::string>());
            for (const auto& image:gallery->images) {
                if (!emitted.insert(image.resourcePath).second) continue;
                profileCancellationPoint();
                const auto source=profile_detail::normalized(galleryDirectory/pathValue(image.resourcePath));
                const auto target=directory/pathValue(image.resourcePath);
                profile_detail::ordinaryPath(profile_detail::normalized(galleryDirectory),source);
                const auto input=profileReadPath(source);
                if (fileHash(input)!=image.sha256) throw HRESULT_FROM_WIN32(ERROR_CRC);
                std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
                std::filesystem::copy_file(profile_detail::ioPath(input),profile_detail::ioPath(target));
                resources.push_back({{"kind","image"},{"path",image.resourcePath},{"runtimeFile",image.runtimeFile},{"sha256",image.sha256}});
            }
        }
        std::map<std::string,const Json*> namedResources;
        for (const auto* source:{previousManifest,galleryManifest}) if (source) {
            for (const auto& resource:source->at("resources")) if (resource.contains("names"))
                namedResources.insert_or_assign(resource.at("path").get<std::string>(),&resource);
        }
        for (auto& resource:resources) {
            const auto names=namedResources.find(resource.at("path").get_ref<const std::string&>());
            if (names!=namedResources.end() && names->second->at("sha256")==resource.at("sha256"))
                resource["names"]=names->second->at("names");
        }
        writePhase("script-files");
        const auto scriptBundle=writeAssetScripts(directory,portable,std::move(scriptDescriptors),gallery?&*gallery:nullptr);
        Json manifest{{"format","WallpaperHUD.Asset"},{"version",12},{"scene","scene.bin"},{"assetId",id},{"revision",revision},
            {"devRevision","r1.dev."+std::to_string(revision)},{"createdAt",now()},{"legacyGroupFields",false},
            {"runtime",command.value("runtime",Json{{"engine","wallpaper-hud"},{"version",1}})},{"resources",resources},{"layouts",std::move(layouts)},
            {"scripts",scriptBundle.index},{"objectOrder",assetObjectOrder(portable)}};
        auto assetName=stringField(command,"name");
        if (assetName.empty()) for (const auto& asset:catalog.value("assets",Json::array())) if (asset.value("id",std::string{})==id) {
            assetName=asset.value("name",id);break;
        }
        manifest["name"]=assetName.empty()?id:assetName;
        if (hasGallery) {
            auto imageGallery=galleryManifest->at(asset_gallery::manifestField);
            if (mutableDevelopmentHead(revision) && contract.origin.kind!=content::OriginKind::Published &&
                (!gallery->linkedObjectImages.empty() || !gallery->retainedSlotSkins.empty() ||
                    !gallery->linkedPrefabImages.empty())) {
                std::set<std::string_view> packagedImages;
                for (const auto& resource:resources) if (resource.at("kind")=="image")
                    packagedImages.insert(resource.at("runtimeFile").get_ref<const std::string&>());
                if (auto linked=imageGallery.find(asset_gallery::linkedObjectImagesField);linked!=imageGallery.end()) {
                    std::map<ObjectId,std::wstring_view> authoredImages;
                    for (const auto& object:portable.objects) if (object.basic.image)
                        authoredImages.emplace(object.id,object.basic.image->path);
                    for (auto entry=linked->begin();entry!=linked->end();) {
                        const auto stable=stateUnsigned(Json(entry.key()));
                        const auto object=authoredImages.find(stable);
                        const auto& runtime=entry->at("runtimeFile").get_ref<const std::string&>();
                        if (object==authoredImages.end() || !packagedImages.contains(runtime) ||
                            object->second!=wide("resources/"+runtime)) entry=linked->erase(entry);
                        else ++entry;
                    }
                    if (linked->empty()) imageGallery.erase(linked);
                }
                if (auto linked=imageGallery.find(asset_gallery::linkedPrefabImagesField);linked!=imageGallery.end()) {
                    std::map<std::string,std::string> declaredImages;
                    if (const auto* menu=assetEditModeDeclaration(scriptBundle.descriptors))
                        for (const auto& prefab:parseAssetMenuDeclaration(*menu).prefabs)
                            if (prefab.image) declaredImages.emplace(prefab.id,prefab.image->path);
                    for (auto entry=linked->begin();entry!=linked->end();) {
                        const auto declared=declaredImages.find(entry.key());
                        const auto& runtime=entry->at("runtimeFile").get_ref<const std::string&>();
                        if (declared==declaredImages.end() || !packagedImages.contains(runtime) ||
                            declared->second!="resources/"+runtime) entry=linked->erase(entry);
                        else ++entry;
                    }
                    if (linked->empty()) imageGallery.erase(linked);
                }
                if (auto retained=imageGallery.find(asset_gallery::retainedSlotSkinsField);retained!=imageGallery.end()) {
                    for (auto entry=retained->begin();entry!=retained->end();)
                        if (!packagedImages.contains(entry.key())) entry=retained->erase(entry);
                        else ++entry;
                    if (retained->empty()) imageGallery.erase(retained);
                }
            }
            manifest[asset_gallery::manifestField]=std::move(imageGallery);
        }
        if (hasEditorLayouts) {
            const auto document=declaredEditorLayouts->dump();
            writeText(directory/pathValue(editor_layouts::member),document);
            manifest[editor_layouts::manifestKey]={{"path",editor_layouts::member},{"sha256",textHash(document)}};
        }
        if (!definitionTransformSource.empty()) manifest[publicDefinitionTransformSourceField]=std::move(definitionTransformSource);
        for (const auto& object:scene.objects) { if (object.id>=UINT64_MAX-1) throw E_INVALIDARG; stableHighwater=std::max(stableHighwater,object.id+1); }
        manifest["nextStableId"]=stableHighwater;
        manifest["contentContract"]=content::toJson(contract); checkRuntime(manifest);
        // Provenance/requirements remain outside the local logical hash.
        manifest["hash"]=textHash(assetScriptLogical(manifest).dump());
        writePhase("script-compile");
        const auto compiled=compileAssetScripts(directory,manifest);
        // Verify the same package projection that is written below. The live
        // scene assigns unique order keys when it loads the authored layout.
        const auto normalizedCompiled=normalizedAssetPackageScene(compiled.scene);
        if (!sameAssetObjectOrder(portable,normalizedCompiled) || canonicalAssetScene(portable)!=canonicalAssetScene(normalizedCompiled))
            throw std::wstring(L"저장할 에셋 스크립트와 파생 장면이 일치하지 않습니다.");
        writePhase("scene");
        writeSceneFile(directory/L"scene.bin",normalizedCompiled);
        writePhase("manifest");
        writeText(directory/L"manifest.json",manifest.dump(2));
        writePhase("stage-directory");
        const auto target=versionPath(id,revision);
        writePhase("target-exists");
        const bool replace=mutableDevelopmentHead(revision,manifest);
        if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(target))) &&
            (!replace || !mutableDevelopmentHead(revision,readJson(target/L"manifest.json")))) throw E_INVALIDARG;
        if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(target)))) {
            const auto previous=inspectAssetRevision(target,AssetRevisionStorage::Installed).second;
            requirePreservedPublicDefinitions(previous,enrichScriptManifest(manifest,compiled),retiredCurrentDefinitions);
        }
        requirePreviousAssetDefinitions(id,revision,enrichScriptManifest(manifest,compiled));
        if (replace) preserveDevelopmentPackage(target,manifest);
        writePhase("stage-move");
        asset_resource_repository::retainInstalled(root,directory,manifest);
        profileStageDirectory(directory,target,!replace);
        writePhase("descriptor");
        Json descriptor{{"revision",revision},{"devRevision",manifest["devRevision"]},{"hash",manifest["hash"]},{"createdAt",manifest["createdAt"]},
            {"layouts",Json::array()},{"resources",Json::array()},{"previewPath",""},{"nextStableId",stableHighwater}};
        descriptor["userControls"]=userControls;
        descriptor["assetScripts"]=scriptBundle.descriptors;
        copyContract(manifest,descriptor);
        for (const auto& layout:manifest["layouts"]) descriptor["layouts"].push_back({{"id",layout["id"]},{"name",layout["name"]}});
        for (const auto& resource:resources) if (resource.value("kind",std::string{})=="image") {
            const auto filename=resource["runtimeFile"].get<std::string>(); descriptor["resources"].push_back(filename);
            if (descriptor["previewPath"]=="") descriptor["previewPath"]=pathText(exactAssetImagePath(resource));
        }
        for (const auto& resource:resources) if (resource.value("kind",std::string{})=="font") descriptor["fontResources"].push_back(resource.at("runtimeFile"));
        for (const auto& resource:resources) if (resource.value("kind",std::string{})=="audio") descriptor["audioResources"].push_back(resource.at("runtimeFile"));
        return descriptor;
    }
#endif
    Json instanceFor(const ProbeState& stable,const std::map<ObjectId,ObjectId>& mapping,const std::string& assetId,
                     unsigned revision,const std::string& layout,const Path& package,const Json* verifiedManifest=nullptr) {
        Json instance{{"id",uuid()},{"assetId",assetId},{"revision",revision},{"devRevision","r1.dev."+std::to_string(revision)},{"layoutId",layout},
            {"elements",Json::object()},{"baseline",sceneJson(stable)},{"packagePath",pathText(package)},
            {"tombstones",Json::array()},{"nextStableId",ObjectId{1}}};
        const auto source=profileReadPath(package);
        const auto storedManifest=verifiedManifest?Json{}:readJson(source/L"manifest.json");
        const auto& manifest=verifiedManifest?*verifiedManifest:storedManifest;
        copyContract(manifest,instance); instance["hash"]=manifest.at("hash");
        if (instance["baseline"].contains("particleDefinitions")) for (auto& definition:instance["baseline"]["particleDefinitions"]) {
            definition["assetId"]=assetId;definition["revisionHash"]=manifest.at("hash");
        }
        if (instance["baseline"].contains("audioPlaylists")) for (auto& playlist:instance["baseline"]["audioPlaylists"]) {
            playlist["assetId"]=assetId;playlist["revisionHash"]=manifest.at("hash");
        }
        ObjectId highwater=1;
        for (const auto& [original,current]:mapping) { instance["elements"][std::to_string(original)]=current; if (original==UINT64_MAX) throw E_INVALIDARG; highwater=std::max(highwater,original+1); }
        instance["baseline"]["commonOptions"]=verifiedManifest?manifest.at("commonOptions"):
            asset_common::assetOptions(compileAssetScripts(source,manifest).descriptors);
        instance["nextStableId"]=std::max(highwater,manifest.value("nextStableId",ObjectId{1}));
        return instance;
    }
    Path hudPackPath(const std::string& id,unsigned revision) const {
        if (!safeId(id) || !revision || revision>1000000) throw E_INVALIDARG;
        return hudPacks/wide(id)/L"revisions"/(wide("r1.dev."+std::to_string(revision))+preset_format::packageExtension);
    }
    Json saveHudPackPackage(const Path& target,const ProbeState& current,const std::string& id,
        const std::string& name,const Json& command,const std::optional<content::ContentContract>& previous={},
        const Json* objectLibrary=nullptr,const std::map<std::string,std::string>* libraryPreviews=nullptr,
        bool libraryItem=false);
    bool needsLocalPresetScene(const ProbeState& scene);
    struct PresetLibraryExportItem {
        Json entry;
        object_library::Store::Fragment fragment;
        std::vector<std::uint8_t> preview;
    };
    struct PortablePresetLibraryExport {
        const std::set<std::string>& omittedItems;
        const std::set<std::string>& omittedDetails;
        std::vector<PresetLibraryExportItem> items;
        std::map<std::string,ObjectId> placementIds;
    };
    Json saveLocalHudPackPackage(const Path& target,const ProbeState& current,const std::string& id,
        const std::string& name,const Json& command,const std::optional<content::ContentContract>& previous,
        const std::string* verifiedSettings=nullptr,const std::vector<PresetLibraryExportItem>* libraryItems=nullptr);
    Json planLocalPresetScene(Json manifest,const Path& path,const ProbeState& current);
    ProbeState loadLocalPresetScene(const Path& path,const Json& manifest,const ProbeState& current,Json* diagnostics,
        bool mergeDetails=false);
    void rebaseLocalPresetScene(ProbeState& scene,const Path& sourceRoot);
    Json filterLocalPresetExport(const Path& source,const Json& manifest,const std::string& name,
        const Path& target,const Json& command);
    LibraryResult planHudPackExport(const std::string& id,const Json& command);
    LibraryResult importLocalHudPack(const Path& path);
    LibraryResult duplicateHudPack(const std::string& id,const Json& command);
    LibraryResult exportLocalHudPack(const std::string& id,const Json& command);
    bool presetWritable(const Json& card);
    bool importPublicPresetSource(const Path& directory,const std::string& restoreDeletedHash);
    Json readHudPackManifest(const Path& path);
    LibraryResult executePermanentAssetDelete(const Json& command,const ProbeState& current,const Path& sceneFile);
    std::pair<ProbeState,Json> inspectAssetRevision(const Path& directory,AssetRevisionStorage storage);
    const Json* publishedPresetDescriptor(const Json& manifest);
    const Json* installedPublishedDependency(const Json& dependency) const;
    void requirePublishedPresetDependencies(const Json& published) const;
    void requirePreviousAssetDefinitions(const std::string& id,unsigned revision,const Json& candidate);
    struct VerifiedPresetRecipe {
        const Json& manifest;
        const std::string& archiveHash;
        const std::map<Path,std::pair<ProbeState,Json>>& installedPackages;
    };
    Json planHudPack(const Path& path,const ProbeState& current,bool includeProjectSources=true,
        bool* unresolvedReadFailure=nullptr,const std::map<std::string,Json>* bundlePins=nullptr,
        const VerifiedPresetRecipe* libraryRecipe=nullptr,const std::set<std::string>* omittedExportItems=nullptr);
    Json userEditModel(const ProbeState& scene);
    std::shared_ptr<const UserEditBindingPlan> compileUserEditBindings(const ProbeState& scene,
        const Json* verifiedActivePack=nullptr,const PlacementPackages* placementPackages=nullptr);
    Json hudSettingsLayout(const ProbeState& scene,Json* activePack);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    Json studioWorkspaceModel(const ProbeState& scene,bool panelDetails=true) const;
    LibraryResult openWorkspace(const Json& command,const ProbeState& current,bool reload=false);
    LibraryResult saveWorkspace(const ProbeState& current,const Json* requested=nullptr);
    LibraryResult exportAsset(const Json& command);
    LibraryResult exportBundle(const Json& command,const std::string& finalPresetId={},unsigned finalPresetRevision=0);
    LibraryResult alignDevelopmentRevisions(const ProbeState& current);
    LibraryResult setAssetCommonOption(const Json&,const ProbeState&);
    LibraryResult applyObjectEditorLayouts(const Json&,const ProbeState&);
    LibraryResult recompileAssetSource(const Json&,bool builtinCompiler=false);
    LibraryResult validatePreparedCommonOptions(const Json&,const ProbeState&);
    Json refreshDevelopmentPackPins(const std::string& assetId);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    LibraryResult prepareAssetResources(const Json& command);
    LibraryResult migrateEditOrigins(const Json& command,const ProbeState& current,const Path& sceneFile);
    LibraryResult restoreDetailOpenEffect(const Json& command,const ProbeState& current);
    Json migrateSpongePrefabPlacements(ProbeState& scene,const Json& previous,const Json& replacement,
        const Json& floor,bool applying);
    LibraryResult refreshAssetResources(const Json& command,const ProbeState& current,const ProbeState* galleryProjection);
    template<class Replacements>
    std::size_t refreshLocalPresetImages(const std::string& id,const std::string& expectedHash,
        const Replacements& replacements,Json& sceneInfo);
    LibraryResult mergePreparedEditMode(const Json& command,const ProbeState& current,const std::string& id,
        const Path& prepared,const Json& preparedManifest);
    LibraryResult setAssetImageSource(const Json& command,const ProbeState& current);
    void persistDefaultAssetResources(ProbeState& saved,const ProbeState& draft,Json& resultDiagnostics);
#endif
#endif
    LibraryResult applyBundledPack(const Json& command,const ProbeState& current);
    bool normalizeAssetInstances(ProbeState& scene,Json* diagnostics=nullptr,
        const std::set<std::string>& preferredOwners={},const std::set<ObjectId>& preservedMembers={});
    preset_detail_merge::Result mergePresetDetails(ProbeState& incoming,const ProbeState& current,
        Json* diagnostics,bool localSnapshot=false);
    ProbeState loadHudPackPackage(const Path& path,const ProbeState& current,const Json& plan,Json* applyDiagnostics=nullptr,
        bool mergeDetails=false,std::map<std::string,ObjectId>* placementIds=nullptr,
        PlacementPackages* verifiedRecipePackages=nullptr,PortablePresetLibraryExport* libraryExport=nullptr);
    void mergePortablePresetLibrary(const Path& path,const Json& plan,ProbeState& destination,
        const std::map<std::string,ObjectId>& detailTargets,Json* diagnostics,PlacementPackages* verifiedRecipePackages,
        PortablePresetLibraryExport* libraryExport);
    Json writeHudPackExport(const Path& source,const Json& manifest,const std::string& catalogName,const Path& pending);
    bool importHudPackZip(const Path& path,const std::string& restoreDeletedHash={},const Json* published=nullptr);
    struct ImportedAsset { std::string id; unsigned revision{}; bool first{}; Json manifest; };
    struct DevelopmentAssetReplacement { std::string_view installedHash; Json definitions=Json::array(); };
    enum class AssetDirectoryInput { Borrowed, ExtractedArchive, StudioSource };
    ImportedAsset installAssetDirectory(const Path& directory,const Json* expected=nullptr,
        DevelopmentAssetReplacement* replacement=nullptr,const Json* publication=nullptr,
        std::string_view builtinAppVersion={},AssetDirectoryInput inputKind=AssetDirectoryInput::Borrowed);
    ImportedAsset installAssetZip(const Path& path,const Json* expected=nullptr,const Json* publication=nullptr,
        std::string_view builtinAppVersion={});
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
    LibraryResult installPublishedPackage(const Json& command,const content::StagedPublicPackage& stage);
#endif
    void addAssetInstance(ProbeState& scene,const Json& pin,const std::string& instanceId,
        const Json* placement=nullptr,const std::string& layoutId="default",
        std::optional<std::pair<double,double>> anchorPosition={},const Json* layoutFallbacks=nullptr,
        bool attachDetails=true,bool replacingSameAsset=false);
    LibraryResult placeInstalledPrefab(const Json& command,const ProbeState& current,
        PlacementPackages* placementPackages);
    Json* selectedInstance(Json& info,const std::vector<ObjectId>& selection,const std::string& assetId,const Json& command) {
        if (command.contains("instanceId") && (!command.at("instanceId").is_string() || command.at("instanceId").get<std::string>().empty())) throw E_INVALIDARG;
        const auto explicitId=stringField(command,"instanceId"); Json* selected{};
        for (auto& instance:info["instances"]) {
            if (!assetId.empty() && instance.value("assetId",std::string{})!=assetId) continue;
            if (!explicitId.empty()) { if (instance.value("id",std::string{})==explicitId) return &instance; continue; }
            bool match=false;
            for (const auto& element:instance["elements"].items()) if (std::find(selection.begin(),selection.end(),element.value().template get<ObjectId>())!=selection.end()) { match=true; break; }
            if (match) { if (selected) conflict("ambiguous-instance-target",UINT64_MAX,{},{{"instanceIds",Json::array({selected->at("id"),instance.at("id")})}}); selected=&instance; }
        }
        if (!explicitId.empty()) conflict("instance-target-not-found",UINT64_MAX,{},{{"instanceId",explicitId},{"assetId",assetId}});
        return selected;
    }
    ProbeState stableInstance(const ProbeState& current,const Json& instance,bool includeAttachments,std::map<ObjectId,ObjectId>* output=nullptr,ObjectId minimumStable=1) {
        std::map<ObjectId,ObjectId> reverse;
        ObjectId stableNext=std::max(minimumStable,instance.value("nextStableId",ObjectId{1}));
        std::set<ObjectId> baselineIds;
        if (!instance.contains("baseline") || !instance.at("baseline").contains("objects")) conflict("instance-baseline-missing",UINT64_MAX,{},{{"instanceId",instance.at("id")}});
        for (const auto& object:instance.at("baseline").at("objects")) baselineIds.insert(object.at("id").get<ObjectId>());
        for (const auto& element:instance.at("elements").items()) {
            const auto stable=static_cast<ObjectId>(std::stoull(element.key()));
            if (!baselineIds.contains(stable)) conflict("ownership-has-no-baseline",stable,{},{{"instanceId",instance.at("id")}});
            reverse.emplace(element.value().get<ObjectId>(),stable); stableNext=std::max(stableNext,stable+1);
        }
        std::vector<ObjectId> ids; for (const auto& [runtime,_]:reverse) ids.push_back(runtime);
        auto scene=selectionScene(current,ids);
        // Saving an asset retains its authored definitions, including unused ones.
        const AssetParticleScope particleScope{instance.at("assetId").get<std::string>(),instance.value("hash",std::string{})};
        scene.audio.playlists.clear();
        for (const auto& playlist:current.audio.playlists) if (audioPlaylistInScope(playlist,particleScope)) scene.audio.playlists.push_back(playlist);
        scene.particleDefinitions.clear();
        for (const auto& definition:current.particleDefinitions) if (particleDefinitionInScope(definition,particleScope)) scene.particleDefinitions.push_back(definition);
        std::set<ObjectId> foreign;
        const auto ownership=metadata(current);
        for (const auto& other:ownership.at("instances")) if (other.at("id")!=instance.at("id"))
            for (const auto& element:other.at("elements").items()) foreign.insert(element.value().get<ObjectId>());
        // Nested placed assets remain attachments; saving a revision does not
        // silently transfer their package ownership into the edited asset.
        foreign=descendants(current,std::move(foreign));
        std::erase_if(scene.objects,[&](const auto& object){return foreign.contains(object.id);});
        std::erase_if(scene.links,[&](const auto& link){return foreign.contains(link.parent)||foreign.contains(link.child);});
        if (includeAttachments) {
            for (const auto& object:scene.objects) if (!reverse.contains(object.id)) reverse.emplace(object.id,reserveObjectId(stableNext));
        }
        else {
            std::erase_if(scene.objects,[&](const auto& object){return !reverse.contains(object.id);});
            std::erase_if(scene.links,[&](const auto& link){return !reverse.contains(link.parent)||!reverse.contains(link.child);});
        }
        detachMissingChildSizeBindings(scene);
        if (output) for (const auto& [runtime,stable]:reverse) {
            // A composition revision retires deleted stable objects. Layout
            // saves still retain their exact source composition/tombstones.
            if (includeAttachments && std::none_of(scene.objects.begin(),scene.objects.end(),[&](const auto& object){return object.id==runtime;})) continue;
            output->emplace(stable,runtime);
        }
        remapScene(scene,reverse);
        pruneImageVisuals(scene);
        projectImageVisuals(scene);
        return scene;
    }
    ObjectId stableHighwater(const Json& asset) {
        ObjectId next=1;
        for (const auto& revision:asset.at("revisions")) {
            if (revision.contains("nextStableId")) { next=std::max(next,revision.at("nextStableId").get<ObjectId>()); continue; }
            const auto directory=versionPath(asset.at("id").get<std::string>(),revisionField(revision,"revision"));
            const auto manifest=readJson(directory/L"manifest.json");
            next=std::max(next,manifest.value("nextStableId",ObjectId{1}));
            const auto scene=readSceneFile(directory/L"scene.bin");
            for (const auto& object:scene.objects) { if (object.id>=UINT64_MAX-1) throw E_INVALIDARG; next=std::max(next,object.id+1); }
        }
        return next;
    }
    LibraryResult execute(const Json& command,const ProbeState& current,const std::vector<ObjectId>& selection,
        [[maybe_unused]] const ProbeState* galleryProjection,const Path& sceneFile,PlacementPackages* placementPackages=nullptr);
};

#include "asset_snapshot_packages.inl"

std::pair<ProbeState,Json> LibraryManager::Impl::readExactInstancePackage(const Json& instance,Path* verifiedDirectory,
    const PlacementPackages* placementPackages) {
    const auto directory=snapshotPackagePath(instance);
    const auto matches=[&](const Json& manifest) {
        return snapshotPackageMatches(instance,manifest) && manifest.at("hash")==instance.at("hash") &&
            manifest.at("devRevision")==instance.at("devRevision");
    };
    if (placementPackages && activeProfileTransaction()==placementPackages->transaction_) {
        profileCancellationPoint();
        const auto physical=profile_detail::normalized(profileReadPath(directory));
        const auto found=placementPackages->packages_.find(physical);
        if (found!=placementPackages->packages_.end() && matches(found->second.second)) {
            if (verifiedDirectory) *verifiedDirectory=directory;
            return found->second;
        }
    }
    auto package=readPackage(directory);
    if (!matches(package.second)) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (verifiedDirectory) *verifiedDirectory=directory;
    return package;
}

void LibraryManager::Impl::retainPlacementPackage(PlacementPackages* placementPackages,const Path& directory,
    const std::pair<ProbeState,Json>& package) {
    if (!placementPackages || activeProfileTransaction()!=placementPackages->transaction_) return;
    try {
        const auto physical=profile_detail::normalized(profileReadPath(directory));
        placementPackages->packages_.try_emplace(physical,package);
    } catch (const std::bad_alloc&) {
        // Binding compilation can verify the package again without retaining a copy.
    }
}

Json LibraryManager::Impl::remapInstanceControlReferences(const Json& instance,
    const ProbeState& replacement,const Json& manifest) {
    auto result=instance;
    if (instance.at("assetId")!=manifest.at("assetId")) throw E_INVALIDARG;
    if (instance.at("hash")==manifest.at("hash")) return result;
    const auto controls=expandedAssetUserControls(replacement,manifest);
    bool retired=false;
    for (const auto* kind:{"controlOverrides","userOverrides"}) {
        const auto values=instance.value(kind,Json::object());
        if (!values.is_object()) throw E_INVALIDARG;
        for (const auto& entry:values.items()) if (std::none_of(controls.begin(),controls.end(),
            [&](const Json& control){return control.at("id")==entry.key();})) retired=true;
    }
    if (!retired) return result;
    const auto [previous,previousManifest]=readPackage(snapshotPackagePath(instance));
    const UserControlReferenceRemap remap(previous,previousManifest,replacement,manifest);
    for (const auto* kind:{"controlOverrides","userOverrides"}) if (result.contains(kind))
        result[kind]=remap.values(result.at(kind));
    return result;
}

LibraryManager::Impl::ImportedAsset LibraryManager::Impl::installAssetDirectory(const Path& directory,const Json* expected,
    DevelopmentAssetReplacement* replacement,const Json* publication,std::string_view builtinAppVersion,
    AssetDirectoryInput inputKind) {
    profileCancellationPoint();
    if (publication && (!expected || replacement)) throw E_INVALIDARG;
    const auto source=profileReadPath(directory);
    const auto manifest=readJson(source/L"manifest.json");
    if (manifest.value("format",std::string{})!="WallpaperHUD.Asset" ||
        exactVersion(manifest)!=12 ||
        manifest.value("scene",std::string{})!="scene.bin") throw E_INVALIDARG;
    const auto id=manifest.at("assetId").get<std::string>();
    const auto revision=revisionField(manifest,"revision");
    if (!safeId(id) || manifest.value("devRevision",std::string{})!="r1.dev."+std::to_string(revision)) throw E_INVALIDARG;
    const bool builtin=!builtinAppVersion.empty();
    if (builtin_asset::isId(id)!=builtin || (builtin &&
        (id!=builtin_asset::id || !expected || replacement || publication)))
        throw LibraryFailure{E_ACCESSDENIED,L"기본 에셋은 앱이 제공합니다.","failed",Json::array(),"BUILTIN_ASSET_APP_OWNED"};
    if (replacement && !mutableDevelopmentHead(revision,manifest)) throw E_ACCESSDENIED;
    if (expected && (expected->at("assetId").get<std::string>()!=id ||
        expected->at("devRevision").get<std::string>()!=manifest.at("devRevision").get<std::string>() ||
        expected->at("hash").get<std::string>()!=manifest.at("hash").get<std::string>())) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"요청한 에셋의 정확한 개정과 해시가 로컬 원본에 없습니다.","conflict",
            Json::array({{{"kind","asset-pin-mismatch"},{"assetId",id},{"devRevision",manifest.at("devRevision")}}})};
    const auto copy=makeStage();
    validateAssetScriptInventory(source,manifest.at("scripts"));
    writeText(copy/L"manifest.json",manifest.dump(2));
    copyAssetScriptFiles(source,copy,manifest);
    if (std::filesystem::is_regular_file(profile_detail::ioPath(source/L"scene.bin"))) {
        std::filesystem::copy_file(profile_detail::ioPath(source/L"scene.bin"),profile_detail::ioPath(copy/L"scene.bin"));
    } else {
        const auto bundle=compileAssetScripts(copy,manifest);
        writeSceneFile(copy/L"scene.bin",revision==developmentContentRevision?
            normalizedAssetPackageScene(bundle.scene):bundle.scene);
    }
    for (const auto& resource:manifest.at("resources")) {
        const auto relative=resource.at("path").get<std::string>();
        if (!safePackageName(relative)) throw E_INVALIDARG;
        const auto input=source/pathValue(relative),output=copy/pathValue(relative);
        if (inputKind==AssetDirectoryInput::ExtractedArchive) {
            // Both directories are owned by this transaction. Move each extracted file
            // without replacing a destination, then verify it through the normal package reader.
            profileCancellationPoint();
            if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(profile_detail::ioPath(input))))
                throw E_INVALIDARG;
            profile_detail::move(input,output,false);
        } else {
            std::filesystem::create_directories(profile_detail::ioPath(output.parent_path()));
            std::filesystem::copy_file(profile_detail::ioPath(input),profile_detail::ioPath(output));
        }
    }
    auto [scene,verified]=readPackage(copy);
    if (verified.at("hash").get<std::string>()!=manifest.at("hash").get<std::string>()) throw E_INVALIDARG;
    if (publication) checkMatchingContract(*expected,verified);
    else requirePreviousAssetDefinitions(id,revision,verified);
    const auto target=versionPath(id,revision);
    const auto storedPath=profileReadPath(target);
    const bool onDisk=std::filesystem::exists(profile_detail::ioPath(storedPath));
    if (publication && onDisk) {
        // A local import may have the same logical hash without having these
        // verified package bytes. Do not overwrite or certify a different copy.
        profile_detail::ordinaryPath(root,profile_detail::normalized(storedPath));
        if (profile_detail::hash(storedPath)!=profile_detail::hash(copy))
            throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),
                L"같은 개정에 검증된 공개 파일과 다른 로컬 파일이 있습니다. 기존 파일을 유지합니다.",
                "conflict",Json::array(),"PUBLIC_ASSET_LOCAL_CONFLICT"};
    }
    if (replacement && !onDisk) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    Json* entry=nullptr;
    for (auto& asset:catalog["assets"]) if (asset.value("id",std::string{})==id) { entry=&asset; break; }
    if (entry && entry->value("deleted",false) && !publication) throw std::wstring(L"삭제된 에셋 ID는 다시 가져올 수 없습니다.");
    const bool registeredBuiltin=builtin && entry && std::ranges::any_of(entry->at("revisions"),[&](const Json& saved) {
        return revisionField(saved,"revision")==revision && saved.at("hash")==verified.at("hash") &&
            !saved.value("builtinAppVersion",std::string{}).empty() &&
            content::toJson(contentContract(saved))==content::toJson(contentContract(verified));
    });
    bool replace=canReplaceDevelopmentArtifact(revision,manifest);
    bool sameStoredIdentity=false;
    std::string installedName;
    bool refreshGallery=false;
    bool repairBuiltinCopy=false;
    if (onDisk) {
        if (builtin) profile_detail::ordinaryPath(root,profile_detail::normalized(storedPath));
        Json existing;
        try {
            existing=builtin?inspectAssetRevision(target,AssetRevisionStorage::Installed).second:readPackage(target).second;
        } catch (HRESULT code) {
            if (!registeredBuiltin || (code!=E_FAIL && code!=E_INVALIDARG &&
                code!=HRESULT_FROM_WIN32(ERROR_CRC) && code!=HRESULT_FROM_WIN32(ERROR_INVALID_DATA) &&
                code!=HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && code!=HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))) throw;
        } catch (const Json::exception&) {
            if (!registeredBuiltin) throw;
        } catch (const std::filesystem::filesystem_error& error) {
            if (!registeredBuiltin || error.code()!=std::errc::no_such_file_or_directory) throw;
        } catch (const std::wstring&) {
            if (!registeredBuiltin) throw;
        }
        if (existing.is_null()) {
            // Restore only a catalog-owned exact copy with no unrelated files.
            // Journal preparation verifies and backs up the old directory.
            const auto prior=profile_detail::normalized(storedPath);
            const auto priorManifest=prior/L"manifest.json";
            if (std::filesystem::is_regular_file(profile_detail::ioPath(priorManifest))) try {
                profile_detail::ordinaryPath(prior,priorManifest);
                const auto old=readJson(priorManifest);
                if (!old.is_object() || old.at("assetId")!=manifest.at("assetId") ||
                    old.at("devRevision")!=manifest.at("devRevision") || old.at("hash")!=manifest.at("hash"))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            } catch (const Json::parse_error&) { /* The owned manifest itself is damaged. */ }
            for (const auto& item:std::filesystem::recursive_directory_iterator(profile_detail::ioPath(prior))) {
                const auto path=profile_detail::normalized(item.path());
                profile_detail::ordinaryPath(prior,path);
                const auto verifiedPath=profile_detail::ioPath(copy/path.lexically_relative(prior));
                if (item.is_directory()? !std::filesystem::is_directory(verifiedPath):
                    !item.is_regular_file() || !std::filesystem::is_regular_file(verifiedPath))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            }
            repairBuiltinCopy=true;
        } else {
            if (builtin) checkRuntime(existing);
            if (replacement && (!mutableDevelopmentHead(revision,existing) ||
                existing.at("hash").get_ref<const std::string&>()!=replacement->installedHash))
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            requirePreservedPublicDefinitions(existing,verified,nullptr,replacement?&replacement->definitions:nullptr);
            sameStoredIdentity=snapshotPackageMatches(verified,existing) &&
                content::toJson(contentContract(verified))==content::toJson(contentContract(existing));
            if (inputKind==AssetDirectoryInput::StudioSource) installedName=stringField(existing,"name",id);
            refreshGallery=replacement && sameContentOrigin(existing,verified);
            replace=replace && canReplaceDevelopmentArtifact(revision,existing);
            if (existing.at("hash").get<std::string>()!=manifest.at("hash").get<std::string>() && !replace) conflict("asset-revision-hash-conflict",UINT64_MAX,
                {{"assetId",id},{"devRevision",manifest.at("devRevision")}},{{"hash",existing.at("hash")}},{{"hash",manifest.at("hash")}});
        }
    }
    const auto registerResources=[&] {
        asset_resource_repository::retainInstalled(root,copy,verified);
        if (refreshGallery && verified.contains(asset_gallery::manifestField))
            asset_resource_repository::refreshGalleryVisibility(root,asset_gallery::readPackage(verified));
    };
    Json* publishedDescriptor=nullptr;
    Json* repairBuiltinDescriptor=nullptr;
    if (entry) for (auto& saved:entry->at("revisions")) if (revisionField(saved,"revision")==revision) {
        if (publication) {
            if (saved.at("hash")!=verified.at("hash") ||
                content::toJson(contentContract(saved))!=content::toJson(contentContract(verified)) ||
                (saved.contains("publication") && saved.at("publication")!=*publication))
                throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),
                    L"이 개정의 기존 등록 정보가 검증된 공개 파일과 다릅니다.",
                    "conflict",Json::array(),"PUBLIC_ASSET_VERSION_CONFLICT"};
            publishedDescriptor=&saved;
            break;
        }
        if (saved.at("hash")==manifest.at("hash") && sameStoredIdentity &&
            content::toJson(contentContract(saved))==content::toJson(contentContract(verified))) {
            registerResources();
            if (inputKind==AssetDirectoryInput::StudioSource && replace && mutableDevelopmentHead(revision,saved) &&
                revision==revisionField(*entry,"latestRevision")) {
                const auto sourceName=stringField(verified,"name",id);
                if (sourceName!=installedName) {
                    const auto manifestPath=target/L"manifest.json";
                    auto installedManifest=readJson(profileReadPath(manifestPath));
                    installedManifest["name"]=sourceName;
                    writeText(profileWritePath(manifestPath),installedManifest.dump(2));
                    if (entry->at("name")==installedName) {
                        (*entry)["name"]=sourceName;
                        saveCatalog();
                    }
                }
            }
            if (builtin && (saved.value("builtinAppVersion",std::string{})!=builtinAppVersion || entry->at("latestRevision")!=revision)) {
                saved["builtinAppVersion"]=std::string(builtinAppVersion);
                entry->at("latestRevision")=revision;
                saveCatalog();
            }
            return {id,revision,false,verified};
        }
        if (registeredBuiltin && (!onDisk || repairBuiltinCopy) && saved.at("hash")==manifest.at("hash") &&
            !saved.value("builtinAppVersion",std::string{}).empty() &&
            content::toJson(contentContract(saved))==content::toJson(contentContract(verified))) {
            repairBuiltinDescriptor=&saved;
            break;
        }
        replace=replace && canReplaceDevelopmentArtifact(revision,saved);
        if (!replace) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    if (replace && onDisk && !repairBuiltinCopy) preserveDevelopmentPackage(target,manifest);
    registerResources();
    if ((!publication || !onDisk) && !(builtin && onDisk && sameStoredIdentity))
        profileStageDirectory(copy,target,!replace && !repairBuiltinCopy);
    if (publishedDescriptor) {
        if (!publishedDescriptor->contains("publication") || entry->value("deleted",false)) {
            (*publishedDescriptor)["publication"]=*publication;
            (*entry)["deleted"]=false;
            saveCatalog();
        }
        return {id,revision,false,verified};
    }
    Json descriptor{{"revision",revision},{"devRevision",manifest.at("devRevision")},{"hash",manifest.at("hash")},
        {"createdAt",manifest.value("createdAt",now())},{"layouts",Json::array()},{"resources",Json::array()},
        {"previewPath",""},{"nextStableId",manifest.value("nextStableId",ObjectId{1})}};
    copyContract(manifest,descriptor);
    if (publication) descriptor["publication"]=*publication;
    if (builtin) descriptor["builtinAppVersion"]=std::string(builtinAppVersion);
    descriptor["userControls"]=verified.at("userControls");
    descriptor["assetScripts"]=verified.at("assetScripts");
    for (const auto& layout:manifest.at("layouts")) descriptor["layouts"].push_back({{"id",layout.at("id")},{"name",layout.at("name")}});
    for (const auto& resource:manifest.at("resources")) {
        if (resource.value("kind",std::string{})=="image") {
            const auto filename=resource.at("runtimeFile").get<std::string>();
            descriptor["resources"].push_back(filename);
            if (descriptor["previewPath"]=="") descriptor["previewPath"]=pathText(exactAssetImagePath(resource));
        } else if (resource.value("kind",std::string{})=="font") descriptor["fontResources"].push_back(resource.at("runtimeFile"));
        else if (resource.value("kind",std::string{})=="audio") descriptor["audioResources"].push_back(resource.at("runtimeFile"));
    }
    const bool first=!entry;
    if (entry) {
        if (inputKind==AssetDirectoryInput::StudioSource && onDisk && replace && mutableDevelopmentHead(revision,verified) &&
            revision==revisionField(*entry,"latestRevision") && entry->at("name")==installedName)
            (*entry)["name"]=stringField(verified,"name",id);
        if (repairBuiltinDescriptor) *repairBuiltinDescriptor=std::move(descriptor);
        else storeImportedRevisionDescriptor(entry->at("revisions"),descriptor);
        const auto latest=revisionField(*entry,"latestRevision");
        bool selectIncoming=builtin || revision>=latest;
        // Studio opens the editable head by default. A release installed for a
        // preset remains available by exact revision in either import order.
        if (!builtin && mutableDevelopmentHead(developmentContentRevision)) {
            const auto current=std::ranges::find_if(entry->at("revisions"),[&](const auto& row) {
                return revisionField(row,"revision")==latest;
            });
            if (current!=entry->at("revisions").end()) {
                if (mutableDevelopmentHead(latest,*current) &&
                    contentContract(verified).origin.kind==content::OriginKind::Published) selectIncoming=false;
                if (mutableDevelopmentHead(revision,verified) &&
                    contentContract(*current).origin.kind==content::OriginKind::Published) selectIncoming=true;
            }
        }
        if (selectIncoming) entry->at("latestRevision")=revision;
        if (publication) (*entry)["deleted"]=false;
    } else catalog["assets"].push_back({{"id",id},{"name",manifest.value("name",id)},
        {"favorite",false},{"createdAt",manifest.value("createdAt",now())},{"latestRevision",revision},
        {"revisions",Json::array({descriptor})},{"deleted",false}});
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO && (!defined(HUD_USER_BUILD) || !HUD_USER_BUILD)
    if (!builtin && mutableDevelopmentHead(revision)) (void)refreshDevelopmentPackPins(id);
#endif
    saveCatalog();
    return {id,revision,first,verified};
}

LibraryManager::Impl::ImportedAsset LibraryManager::Impl::installAssetZip(const Path& path,const Json* expected,
    const Json* publication,std::string_view builtinAppVersion) {
    if (!path.is_absolute() || _wcsicmp(path.extension().c_str(),L".hudasset")) throw E_INVALIDARG;
    ZipReader zip(profile_detail::ioPath(profileReadPath(path)));
    const auto manifest=Json::parse(zip.read("manifest.json"));
    const bool builtin=!builtinAppVersion.empty();
    if (builtin_asset::isId(manifest.at("assetId").get_ref<const std::string&>())!=builtin)
        throw LibraryFailure{E_ACCESSDENIED,L"기본 에셋은 앱이 제공합니다.","failed",Json::array(),"BUILTIN_ASSET_APP_OWNED"};
    std::set<std::wstring> names;
    if (exactVersion(manifest)!=12) throw E_INVALIDARG;
    std::set<std::string> allowed{"manifest.json","scene.bin"};
    checkObjectEditorLayoutArchiveMember(zip,manifest,editor_layouts::member);
    if (zip.contains(editor_layouts::member)) allowed.insert(editor_layouts::member);
    std::set<std::wstring> scriptPaths;
    for (const auto& script:manifest.at("scripts")) {
        const auto scriptPath=script.at("path").get<std::string>();
        if (!scriptPaths.insert(asset_script::pathKey(scriptPath)).second || !allowed.insert(scriptPath).second) throw E_INVALIDARG;
    }
    bool moveExtractedResources=publication!=nullptr;
    for (const auto& resource:manifest.at("resources")) {
        const auto& resourcePath=resource.at("path").get_ref<const std::string&>();
        allowed.insert(resourcePath);
        moveExtractedResources=moveExtractedResources && zip.contains(resourcePath);
    }
    const auto stage=makeStage();
    std::size_t extracted=0;
    for (const auto& [name,_]:zip.entries()) {
        profileCancellationPoint();
        profileProgress(ProfileProgressStage::extract,extracted++,zip.entries().size());
        auto folded=wide(name);
        std::transform(folded.begin(),folded.end(),folded.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
        if (!names.insert(folded).second || !allowed.contains(name)) throw E_INVALIDARG;
        zip.extract(name,profile_detail::ioPath(stage/pathValue(name)));
    }
    if (!zip.contains("scene.bin")) throw E_INVALIDARG;
    for (const auto& script:manifest.at("scripts")) if (!zip.contains(script.at("path").get<std::string>())) throw E_INVALIDARG;
    return installAssetDirectory(stage,expected,nullptr,publication,builtinAppVersion,
        moveExtractedResources?AssetDirectoryInput::ExtractedArchive:AssetDirectoryInput::Borrowed);
}

#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
LibraryResult LibraryManager::Impl::installPublishedPackage(const Json& command,const content::StagedPublicPackage& stage) {
    if (!writable) throw LibraryFailure{E_ACCESSDENIED,loadError,"recovery_required",diagnostics,"PROFILE_UNAVAILABLE"};
    const auto& identity=stage.identity();
    const bool asset=command.at("action")=="asset.installPublished";
    const auto* const idField=asset?"assetId":"presetId";
    const auto* const resultKind=asset?"published-asset-install":"published-preset-install";
    if (command.contains("path") || command.contains("url") || command.contains("contentContract") ||
        command.at("publisherId").get_ref<const std::string&>()!=identity.publisherId ||
        command.at("packageId").get_ref<const std::string&>()!=identity.packageId ||
        command.at("packageVersion").get_ref<const std::string&>()!=identity.packageVersion)
        throw LibraryFailure{E_INVALIDARG,L"요청한 공개 버전과 검증된 파일이 일치하지 않습니다.",
            "invalid",Json::array(),"PUBLIC_ASSET_STAGE_MISMATCH"};
    if (stage.kind()!=(asset?content::ArtifactKind::Asset:content::ArtifactKind::Preset) ||
        (asset && !stage.dependencies().empty()))
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"이 공개 패키지 종류는 설치할 수 없습니다.",
            "incompatible",Json::array(),"CONTENT_UNSUPPORTED"};
    const auto& pin=stage.pin();
    const Json publication{{"publisherId",identity.publisherId},{"packageId",identity.packageId},
        {"packageVersion",identity.packageVersion},{"releaseTag",stage.releaseTag()},
        {"archiveSha256",stage.archiveSha256()},{"sizeBytes",stage.sizeBytes()}};
    Json expected{{idField,pin.id},{"revision",pin.revision},{"devRevision",pin.devRevision},
        {"hash",pin.hash},{"contentContract",content::toJson(stage.contentContract())},{"publication",publication}};
    if (!asset) {
        expected["publicDependencies"]=publishedPresetDependencies(stage);
        if (command.value("requireReadyDependencies",false)) requirePublishedPresetDependencies(expected);
    }
    auto receipt=publishedPackageReceipt(pin.id,expected,idField);
    auto host=content::wallpaperHudRuntime();
    host.compatibilityPolicy=content::CompatibilityPolicy::StrictRelease;
    const auto status=content::checkCompatibility(stage.contentContract().requirements,host);
    if (!status.compatible) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
        L"현재 DMeloper's Wallpaper HUD에서 이 공개 콘텐츠를 실행할 수 없습니다.","incompatible",
        Json::array({{{"kind","unsupported-requirements"},{"compatibility",content::compatibilityJson(status)}}}),
        "PUBLIC_CONTENT_INCOMPATIBLE"};

    bool retained=false,alreadyRegistered=false;
    const bool revisioned=asset && content::revisionedPublicAsset(identity.publisherId,identity.packageId);
    for (const auto& card:catalog.at(asset?"assets":"presets")) {
        const auto& id=card.at("id").get_ref<const std::string&>();
        if (id==pin.id) retained=card.value("deleted",false);
        for (const auto& descriptor:card.at("revisions")) {
            if (!descriptor.contains("publication")) continue;
            const auto saved=publishedPackageReceipt(id,descriptor,idField);
            const bool samePackage=saved.at("publisherId").get_ref<const std::string&>()==identity.publisherId &&
                saved.at("packageId").get_ref<const std::string&>()==identity.packageId;
            const bool sameVersion=samePackage && saved.at("packageVersion").get_ref<const std::string&>()==identity.packageVersion;
            const bool sameRevision=samePackage && revisionField(descriptor,"revision")==pin.revision;
            if (samePackage!=(id==pin.id) || ((sameRevision || (sameVersion && !revisioned)) &&
                (saved!=receipt || (!asset && descriptor.at("publicDependencies")!=expected.at("publicDependencies")))))
                throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),
                    L"이미 등록된 공개 콘텐츠의 ID 또는 버전이 검증된 파일과 다릅니다.",
                    "conflict",Json::array(),"PUBLIC_ASSET_VERSION_CONFLICT"};
            if (sameRevision) alreadyRegistered=true;
        }
    }
    const auto archive=profile_detail::ioPath(stage.path());
    if (std::filesystem::file_size(archive)!=stage.sizeBytes() || fileHash(stage.path())!=stage.archiveSha256())
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_CRC),L"설치 직전에 다운로드한 공개 파일의 무결성을 확인하지 못했습니다.",
            "invalid",Json::array(),"PUBLIC_ASSET_ARCHIVE_CHANGED"};
    const auto target=asset?versionPath(pin.id,pin.revision):hudPackPath(pin.id,pin.revision);
    const auto existing=std::filesystem::exists(profile_detail::ioPath(profileReadPath(target)));
    if (asset) (void)installAssetZip(stage.path(),&expected,&publication);
    else (void)importHudPackZip(stage.path(),{},&expected);
    const auto restored=retained || (alreadyRegistered && !existing);
    receipt["kind"]=resultKind;
    receipt["state"]=restored?"restored":alreadyRegistered?"already-installed":"installed";
    if (!asset) receipt["dependencies"]=expected.at("publicDependencies");
    return {S_OK,restored?L"검증된 공개 콘텐츠를 라이브러리에 복원했습니다.":
        alreadyRegistered?L"같은 공개 개정이 이미 설치되어 있습니다.":L"공개 콘텐츠를 라이브러리에 설치했습니다.",
        {},Json::array(),Json::array({std::move(receipt)})};
}
#endif

static void seedPlacedAssetEditOrigins(ProbeState& scene,const Json& manifest,
    const std::map<ObjectId,ObjectId>& mapping,const std::string& instanceId,const std::string& assetId,unsigned revision) {
    if (manifest.contains(assetPublicDefinitionsKey)) {
        auto edits=edit_mode::readSceneEdits(scene.libraryMetadata);
        for (const auto& record:manifest.at(assetPublicDefinitionsKey)) {
            if (revisionField(record,"sourceRevision")!=revision || !record.contains("sourceObjectId")) continue;
            const auto id=mapping.at(stateUnsigned(record.at("sourceObjectId")));
            edits.objects.emplace(id,edit_mode::ObjectOrigin{instanceId,
                {assetId,revision,record.at("prefabId").get<std::string>()}});
        }
        edit_mode::writeSceneEdits(scene,edits);
    }
}

void LibraryManager::Impl::addAssetInstance(ProbeState& scene,const Json& pin,const std::string& instanceId,
    const Json* placement,const std::string& layoutId,std::optional<std::pair<double,double>> anchorPosition,
    const Json* layoutFallbacks,bool attachDetails,bool replacingSameAsset) {
    const auto assetId=pin.at("assetId").get<std::string>();
    const auto revision=revisionField(pin,"revision");
    const auto directory=versionPath(assetId,revision);
    auto [stable,manifest]=readPackage(directory);
    if (manifest.at("assetId").get<std::string>()!=assetId ||
        manifest.at("hash").get<std::string>()!=pin.at("hash").get<std::string>() ||
        manifest.value("devRevision",std::string{})!=pin.at("devRevision").get<std::string>()) throw E_INVALIDARG;
    checkMatchingContract(pin,manifest);
    auto info=metadata(scene);
    std::set<std::wstring> existingKeys,declaredKeys;
    for (const auto& object:scene.objects) if (object.basic.image && !object.basic.image->path.empty())
        existingKeys.insert(imageVisualIdentity(object.basic.image->path));
    ImageVisualMap declared,replacedDefaults;
    for (const auto& instance:info.at("instances")) {
        const bool replacing=replacingSameAsset && instance.at("assetId").get_ref<const std::string&>()==assetId;
        const auto& baseline=instance.at("baseline");
        for (const auto& entry:baseline.at("imageVisuals").items()) {
            const auto key=wide(entry.key());
            const ImageVisualTransform value{entry.value().at("offsetX").get<double>(),
                entry.value().at("offsetY").get<double>(),entry.value().at("scale").get<double>()};
            if (!value.valid() || value.isDefault()) throw E_INVALIDARG;
            if (replacing) {
                replacedDefaults.try_emplace(key,value);
                continue;
            }
            const auto [found,inserted]=declared.emplace(key,value);
            if (!inserted && found->second!=value) throw E_INVALIDARG;
            declaredKeys.insert(key);
        }
    }
    for (const auto& [key,previous]:replacedDefaults) {
        if (declared.contains(key) || imageVisualFor(scene.imageVisuals,key)!=previous) continue;
        const auto newDefault=imageVisualFor(stable.imageVisuals,key);
        if (newDefault.isDefault()) scene.imageVisuals.erase(key);
        else scene.imageVisuals[key]=newDefault;
    }
    for (const auto& [key,visual]:stable.imageVisuals) {
        const auto previous=declared.find(key);
        if (previous!=declared.end() && previous->second!=visual)
            throw std::wstring(L"같은 이미지 리소스에 서로 다른 이미지 조정값이 선언되어 에셋을 함께 배치할 수 없습니다.");
        if (!scene.imageVisuals.contains(key) && (!existingKeys.contains(key) || !declaredKeys.contains(key)))
            scene.imageVisuals.emplace(key,visual);
    }
    if (layoutFallbacks && (!layoutFallbacks->is_array() || !layoutFallbacks->empty())) throw E_INVALIDARG;
    applyLayout(stable,manifest,layoutId,root);
    const auto baseline=stable;
    const auto detailContents=assetDetailSceneContents(manifest.at("assetScripts"));
    if (anchorPosition) {
        auto rootIds=roots(stable);
        std::erase_if(rootIds,[&](ObjectId id){return std::ranges::find(detailContents,id)!=detailContents.end();});
        if (!rootIds.empty()) {
            const auto anchor=std::ranges::find(stable.objects,rootIds.front(),&SavedObject::id);
            const auto dx=anchorPosition->first-anchor->transform.x,dy=anchorPosition->second-anchor->transform.y;
            const std::set<ObjectId> rootSet(rootIds.begin(),rootIds.end());
            for (auto& object:stable.objects) if (rootSet.contains(object.id)) {object.transform.x+=dx;object.transform.y+=dy;}
        } else if (detailContents.empty()) throw E_INVALIDARG;
    }
    if (placement) {
        if (!placement->is_object() || placement->size()!=stable.objects.size()) throw E_INVALIDARG;
        for (auto& object:stable.objects) {
            const auto key=std::to_string(object.id);
            if (!placement->contains(key)) throw E_INVALIDARG;
            const auto& saved=placement->at(key);
            const auto required=placementJson(object);
            if (!saved.is_object() || saved.size()!=required.size()+unsigned(saved.contains("keepOnScreen")))
                throw E_INVALIDARG;
            for (const auto& field:required.items()) if (!saved.contains(field.key())) throw E_INVALIDARG;
            applyPlacementJson(object,saved);
        }
    }
    const bool firstInstance=scene.objects.empty();
    auto sequence=nextId(scene);
    std::map<ObjectId,ObjectId> mapping;
    for (const auto& object:stable.objects) mapping.emplace(object.id,reserveObjectId(sequence));
    scene.nextObjectId=sequence;
    remapScene(stable,mapping);
    mergeAssetParticleState(scene,stable);mergeAssetAudioState(scene,stable);
    scene.objects.insert(scene.objects.end(),stable.objects.begin(),stable.objects.end());
    scene.links.insert(scene.links.end(),stable.links.begin(),stable.links.end());
    auto instance=instanceFor(baseline,mapping,assetId,revision,layoutId,directory);
    instance["id"]=instanceId;
    info["instances"].push_back(std::move(instance));
    setMetadata(scene,info);
    if (attachDetails && !detailContents.empty()) {
        std::vector<ObjectId> runtimeContents,sourceObjects;
        runtimeContents.reserve(detailContents.size());
        sourceObjects.reserve(mapping.size());
        for (const auto id:detailContents) runtimeContents.push_back(mapping.at(id));
        for (const auto& mapped:mapping) sourceObjects.push_back(mapped.second);
        detail_scene::attachIncoming(scene,runtimeContents,sourceObjects);
    }
    seedPlacedAssetEditOrigins(scene,manifest,mapping,instanceId,assetId,revision);
    if (firstInstance && !stable.objects.empty()) scene.selectedId=stable.objects.front().id;
}

#include "hud_pack_plan.inl"
#include "preset_scene_merge.inl"
#include "public_preset_library.inl"
#include "local_preset_scene.inl"

LibraryResult LibraryManager::Impl::exportLocalHudPack(const std::string& id,const Json& command) {
    const auto target=pathValue(command.at("path").get<std::string>());
    if (!target.is_absolute() || target.native().find(L'\0')!=std::wstring::npos ||
        _wcsicmp(target.extension().c_str(),preset_format::packageExtension)) throw E_INVALIDARG;
    if (std::filesystem::exists(profile_detail::ioPath(target)))
        throw std::wstring(L"출력 파일이 이미 존재합니다. 새 위치를 지정하세요.");

    const auto& pack=findHudPack(id);
    const auto revision=command.contains("devRevision")?presetSourceRevision(command.at("devRevision")):
        revisionField(pack,"latestRevision");
    const auto source=hudPackPath(id,revision);
    const auto manifest=readHudPackManifest(source);
    if (command.contains("hash") && manifest.at("hash")!=command.at("hash"))
        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"프리셋이 변경되었습니다. 내보낼 항목을 다시 확인해 주세요.","stale",Json::array(),"PRESET_EXPORT_CHANGED"};
    const auto catalogName=pack.at("name").get<std::string>();
    const auto pending=target.parent_path()/pathValue(".hudpreset-"+uuid()+".pending");
    Json exportDiagnostics;
    try {
        auto exported=command.contains("objectLibraryIds") || command.contains("detailSceneIds")?
            filterLocalPresetExport(source,manifest,catalogName,pending,command):
            writeHudPackExport(source,manifest,catalogName,pending);
        auto preview=preset_thumbnail::read(root,id);
        attachPresetExportThumbnail(pending,exported,preview);
        exportDiagnostics=Json::array({{{"kind","preset-export"},{"file",pathText(target)},
            {"id",exported.at("id")},{"name",exported.at("name")},{"devRevision",exported.at("devRevision")},
            {"hash",exported.at("hash")}}});
        appendPresetExportNameWarning(exportDiagnostics,catalogName,exported);
        profileCancellationPoint();
        profile_detail::move(pending,target,false);
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(profile_detail::ioPath(pending),ignored);
        throw;
    }
    return {S_OK,L"프리셋을 .hudpreset 파일로 내보냈습니다.",{},Json::array(),exportDiagnostics};
}

void LibraryManager::Impl::requirePreviousAssetDefinitions(const std::string& id,unsigned revision,const Json& candidate) {
    for (const auto& asset:catalog.at("assets")) {
        if (asset.value("id",std::string{})!=id) continue;
        for (const auto& descriptor:asset.at("revisions")) {
            const auto older=revisionField(descriptor,"revision");
            if (older>=revision) continue;
            const auto declared=contentContract(descriptor).requirements.requiredCapabilities;
            if (std::find(declared.begin(),declared.end(),assetEditModeCapability)==declared.end()) continue;
            try {
                const auto path=versionPath(id,older);
                if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path/L"manifest.json")))) continue;
                const auto previous=inspectAssetRevision(path,AssetRevisionStorage::Installed).second;
                if (previous.at("assetId")!=id || previous.at("hash")!=descriptor.at("hash"))
                    throw HRESULT_FROM_WIN32(ERROR_CRC);
                // A mutable Studio head is not a published predecessor. Its
                // private definitions are owned by its own pinned package.
                if (mutableDevelopmentHead(older,previous) &&
                    contentContract(candidate).origin.kind==content::OriginKind::Published) continue;
                requirePreservedPublicDefinitions(previous,candidate);
            } catch (HRESULT code) {
                // A corrupt local copy supplies no authoritative prior definition.
                if (code!=HRESULT_FROM_WIN32(ERROR_CRC) && code!=HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) &&
                    code!=E_FAIL) throw;
            }
        }
    }
}

namespace {
void removeOwnership(Json& info,const std::set<ObjectId>& ids) {
    const auto origins=edit_mode::readSceneEditsFromJson(info).objects;
    std::set<std::string> generatedOwners;
    for (const auto& [id,origin]:origins) if (!ids.contains(id)) generatedOwners.insert(origin.instanceId);
    for (auto& instance:info["instances"]) {
        std::set<ObjectId> removed;
        auto& elements=instance["elements"];
        for (auto iterator=elements.begin();iterator!=elements.end();) {
            if (ids.contains(iterator.value().get<ObjectId>())) { removed.insert(static_cast<ObjectId>(std::stoull(iterator.key()))); iterator=elements.erase(iterator); }
            else ++iterator;
        }
        for (const auto stable:removed) instance["tombstones"].push_back(stable);
        if (auto attachments=instance.find("attachmentIds");attachments!=instance.end()) {
            attachments->erase(std::remove_if(attachments->begin(),attachments->end(),
                [&](const auto& id){return ids.contains(stateUnsigned(id));}),attachments->end());
            if (attachments->empty()) instance.erase(attachments);
        }
    }
    auto& instances=info["instances"];
    instances.erase(std::remove_if(instances.begin(),instances.end(),[&](const auto& instance){
        return instance.at("elements").empty() && !instance.contains("attachmentIds") &&
            !generatedOwners.contains(instance.at("id").template get_ref<const std::string&>());
    }),instances.end());
}
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
Json revisionCommand(const Json& manifest,const Path& directory,const Json& command) {
    auto result=command; result["runtime"]=manifest.at("runtime"); result["resources"]=Json::array();
    if (!result.contains("userControls") && !manifest.contains("assetScripts")) result["userControls"]=manifest.value("userControls",Json::array());
    if (!result.contains("assetScripts") && manifest.contains("assetScripts")) result["assetScripts"]=manifest.at("assetScripts");
    if (!result.contains(editor_layouts::workspaceKey) && manifest.contains(editor_layouts::dataKey))
        result[editor_layouts::workspaceKey]=manifest.at(editor_layouts::dataKey);
    for (const auto& resource:manifest.at("resources")) if (resource.value("kind",std::string{})!="image" && resource.value("kind",std::string{})!="font" && resource.value("kind",std::string{})!="audio") result["resources"].push_back({
        {"path",pathText(directory/pathValue(resource.at("path").get<std::string>()))},{"relativePath",resource.at("path")},
        {"kind",resource.value("kind",std::string("logic"))},{"engine",resource.value("engine",std::string("wallpaper-hud"))}});
    return result;
}
#endif
} // namespace

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
#include "asset_common_options_authoring.inl"
#include "asset_common_options_validation.inl"
#endif
#include "managers/asset_manager.inl"
#include "asset_instance_merge.inl"
#include "managers/preset_manager.inl"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
void applyDevelopmentGalleryDefaults(const Path& root,ProbeState& scene,const Json& manifest,
    const std::map<ObjectId,ObjectId>& objects);
#endif
#include "native/managers/studio_workspace.inl"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#include "asset_resource_pipeline.inl"
#endif
#include "asset_display_helpers.inl"
#include "object_library_fragment.inl"
#include "portable_preset_library.inl"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#include "sponge_builtin_prefab_migration.inl"
#endif
#include "installed_prefab_placement.inl"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#include "detail_open_effect_restore.inl"
#endif
#include "asset_permanent_delete.inl"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
#include "studio_edit_origin_migration.inl"
#endif

LibraryResult LibraryManager::Impl::execute(const Json& command,const ProbeState& current,const std::vector<ObjectId>& selection,
    [[maybe_unused]] const ProbeState* galleryProjection,[[maybe_unused]] const Path& sceneFile,PlacementPackages* placementPackages) {
    const auto action=stringField(command,"action"),id=stringField(command,"id");
    if (action==edit_mode::placeInstalledPrefabAction) return placeInstalledPrefab(command,current,placementPackages);
    if (action.starts_with("asset.") && action!="asset.removeInstance" && action!="asset.inspectEditable" &&
        (builtin_asset::isId(id) || builtin_asset::isId(stringField(command,"assetId"))))
        return {E_ACCESSDENIED,L"기본 에셋은 앱이 제공합니다.",{},Json::array(),Json::array(),"failed","BUILTIN_ASSET_APP_OWNED"};
    if (action.starts_with("objectLibrary.")) {
        const bool english=command.value("objectLibraryEnglish",false);
        const auto say=[&](const wchar_t* korean,const wchar_t* translation) {
            return std::wstring(english?translation:korean);
        };
        if (!writable) throw LibraryFailure{E_ACCESSDENIED,
            say(L"객체 보관함을 저장할 수 없습니다.",L"The object library is read-only.")};
        auto store=object_library::Store(root);
        try {
            if (action=="objectLibrary.save") {
                const auto bindings=compileUserEditBindings(current);
                if (!bindings) throw E_ACCESSDENIED;
                const auto verify=[&](Json& pin){return readExactInstancePackage(pin);};
                auto fragment=object_library::captureFragment(current,*bindings,selection,verify,root,english);
                const auto preview=command.find("objectLibraryPng");
                std::span<const std::uint8_t> png;
                if (preview!=command.end() && preview->is_binary()) png=preview->get_binary();
                store.save(command.at("name").get_ref<const std::string&>(),fragment.grouped,fragment.memberCount,
                    fragment.scene,fragment.context,png);
                return {S_OK,say(L"객체 보관함에 저장했습니다.",L"Saved to the object library."),{}};
            }
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
            if (action=="objectLibrary.migrateSharedHelpers") {
                const auto dryRun=command.value("dryRun",false);
                const auto verify=[&](Json& pin){return readExactInstancePackage(pin);};
                const auto entries=store.model();
                auto changes=Json::array();
                auto entriesWithoutSharedHelpers=Json::array();
                auto unreadablePackages=Json::array();
                std::size_t alreadyMigrated=0;
                for (const auto& entry:entries) {
                    profileCancellationPoint();
                    const auto& entryId=entry.at("id").get_ref<const std::string&>();
                    auto saved=store.load(entryId);
                    bool changed=false;
                    try {
                        changed=object_library::annotateSharedHelpers(saved.scene,saved.context,verify,root);
                    } catch (HRESULT error) {
                        if (error!=HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && error!=HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND) &&
                            error!=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) && error!=HRESULT_FROM_WIN32(ERROR_CRC)) throw;
                        unreadablePackages.push_back(entryId);
                        continue;
                    }
                    if (changed) {
                        if (!dryRun) store.replaceContext(entryId,saved.context);
                        changes.push_back(entryId);
                    } else if (saved.context.contains(object_library::fragment_detail::sharedHelpersKey)) {
                        ++alreadyMigrated;
                    } else entriesWithoutSharedHelpers.push_back(entryId);
                }
                return {S_OK,dryRun?L"보관 항목의 공용 표시 연결을 확인했습니다.":L"확인된 보관 항목의 공용 표시 연결을 이관했습니다.",
                    {},Json::array(),Json::array({{{"kind","object-library-shared-helper-migration"},{"dryRun",dryRun},
                        {"checked",entries.size()},{"changed",std::move(changes)},{"alreadyMigrated",alreadyMigrated},
                        {"withoutVerifiedSharedHelpers",std::move(entriesWithoutSharedHelpers)},
                        {"unverifiedPackage",std::move(unreadablePackages)}}})};
            }
#endif
            if (action=="objectLibrary.rename") {
                store.rename(id,command.at("name").get_ref<const std::string&>());
                return {S_OK,say(L"이름을 변경했습니다.",L"Renamed the item."),{}};
            }
            if (action=="objectLibrary.delete") {
                if (!command.value("confirmed",false)) throw E_ACCESSDENIED;
                store.erase(id);
                return {S_OK,say(L"보관 항목을 삭제했습니다.",L"Deleted the saved item."),{}};
            }
            if (action=="objectLibrary.add") {
                auto saved=store.load(id);
                auto candidate=current;
                auto placementDiagnostics=Json::array();
                normalizeAssetInstances(candidate,&placementDiagnostics);
                const auto& point=command.at("placement");
                const auto detail=point.contains("detail")?std::optional{stateUnsigned(point.at("detail"))}:std::nullopt;
                const object_library::Placement placement{{point.at("x").get<double>(),point.at("y").get<double>()},
                    wide(point.at("monitor").get_ref<const std::string&>()),detail};
                const auto verify=[&](Json& instance) {
                    try {
                        profile_detail::ordinaryPath(root,pathValue(instance.at("packagePath").get_ref<const std::string&>()));
                        Path verified;
                        auto package=readExactInstancePackage(instance,&verified,placementPackages);
                        retainPlacementPackage(placementPackages,verified,package);
                        instance["packagePath"]=pathText(verified);
                        return package;
                    } catch (HRESULT error) {
                        if (error==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
                        throw LibraryFailure{error,say(L"보관 항목에 필요한 원본 에셋을 확인하지 못했습니다.",
                            L"The saved item needs an asset version that could not be verified.")};
                    } catch (...) {
                        throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
                            say(L"보관 항목에 필요한 원본 에셋을 찾을 수 없습니다.",L"The saved item needs an asset version that could not be found.")};
                    }
                };
                const auto preferred=[&](const Json& captured) -> std::optional<Json> {
                    const auto& assetId=captured.at("assetId").get_ref<const std::string&>();
                    if (builtin_asset::isId(assetId)) return {}; // Saved objects retain their app-provided pin.
                    const auto& entries=catalog.at("assets");
                    const auto entry=std::ranges::find_if(entries,[&](const auto& row) {
                        return row.at("id")==assetId && !row.value("deleted",false);
                    });
                    if (entry==entries.end()) return {};
                    const auto revision=revisionField(*entry,"latestRevision");
                    if (revision<revisionField(captured,"revision")) return {};
                    const auto packagePath=versionPath(assetId,revision);
                    const auto package=readPackage(packagePath);
                    const auto& [stable,manifest]=package;
                    if (manifest.at("assetId")!=assetId || revisionField(manifest,"revision")!=revision ||
                        std::ranges::none_of(entry->at("revisions"),[&](const auto& descriptor) {
                            return revisionField(descriptor,"revision")==revision && descriptor.at("hash")==manifest.at("hash");
                        })) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    auto canonical=instanceFor(stable,{},assetId,revision,"default",packagePath,&manifest);
                    if (captured.at("revision")==manifest.at("revision") && captured.at("hash")==manifest.at("hash") &&
                        captured.contains("devRevision") && captured.at("devRevision")==manifest.at("devRevision"))
                        retainPlacementPackage(placementPackages,packagePath,package);
                    return canonical;
                };
                const auto upgrade=[&](ProbeState& target,const Json& active,const Json& canonical) {
                    const auto& assetId=canonical.at("assetId").get_ref<const std::string&>();
                    auto layout=canonical.at("layoutId").get<std::string>();
                    const auto& card=findAsset(assetId);
                    const auto& revisions=card.at("revisions");
                    const auto descriptor=std::ranges::find_if(revisions,[&](const auto& revision) {
                        return revision.at("revision")==canonical.at("revision") && revision.at("hash")==canonical.at("hash");
                    });
                    if (descriptor!=revisions.end() && std::ranges::any_of(descriptor->at("layouts"),[&](const auto& option) {
                        return option.at("id")==active.at("layoutId");
                    })) layout=active.at("layoutId").get<std::string>();
                    const Json request={{"instanceId",active.at("id")},{"revision",canonical.at("revision")},
                        {"layoutId",layout},{"mode","preserve"}};
                    auto result=AssetManager::execute(*this,"asset.update",assetId,request,target,{});
                    if (FAILED(result.code) || !result.scene)
                        throw LibraryFailure{FAILED(result.code)?result.code:E_UNEXPECTED,result.message,result.status,
                            std::move(result.diagnostics),result.errorCode};
                    target=std::move(*result.scene);
                };
                auto inserted=object_library::insertFragment(candidate,std::move(saved.scene),saved.context,placement,
                    verify,preferred,upgrade,root,english);
                if (inserted.migratedFragment) store.replaceFragment(id,*inserted.migratedFragment,saved.context);
                auto message=say(L"장면에 추가했습니다.",L"Added to the scene.");
                if (inserted.omittedSceneLinks)
                    message+=say(L" 대상이 없는 장면 열기 동작을 껐습니다.",L" A scene-opening action was disabled because its target was unavailable.");
                if (inserted.retainedSharedImageVisuals)
                    message+=say(L" 공유 이미지에는 현재 장면의 조정값을 적용했습니다.",L" Shared images use the current scene's adjustments.");
                Json ids=Json::array();
                for (const auto object:inserted.selection) ids.push_back(stateWireUnsigned(object));
                placementDiagnostics.insert(placementDiagnostics.begin(),Json{{"kind","object-library-placement"},{"selection",std::move(ids)},
                    {"hasWarning",inserted.omittedSceneLinks || inserted.retainedSharedImageVisuals}});
                return {S_OK,std::move(message),std::move(inserted.scene),Json::array(),std::move(placementDiagnostics)};
            }
        } catch (HRESULT error) {
            if (error==HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
                throw LibraryFailure{error,say(L"이미 같은 이름의 보관 항목이 있습니다.",L"An item with this name already exists."),
                    "failed",Json::array(),"OBJECT_LIBRARY_DUPLICATE_NAME"};
            if (error==HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || error==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
                error==HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
                throw LibraryFailure{error,say(L"보관 항목이나 필요한 리소스를 찾지 못했습니다.",
                    L"The saved item or one of its required resources was not found.")};
            if (error==E_INVALIDARG)
                throw LibraryFailure{error,say(L"보관 항목의 이름, 구조 또는 연결을 확인하세요.",
                    L"Check the saved item's name, structure, and references.")};
            throw;
        }
        throw E_NOTIMPL;
    }
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    if (action=="asset.prepareResources") return prepareAssetResources(command);
    if (action=="studio.planEditOrigins" || action=="studio.applyEditOrigins") return migrateEditOrigins(command,current,sceneFile);
    if (action=="studio.restoreDetailOpenEffect") return restoreDetailOpenEffect(command,current);
    if (action=="asset.refreshResources") return refreshAssetResources(command,current,galleryProjection);
    if (action=="asset.setImageSource") return setAssetImageSource(command,current);
#endif
    if (action=="preset.planApply") return PresetManager::execute(*this,action,id,command,current);
    if (action=="preset.planExport") return planHudPackExport(id,command);
    if (action=="preset.exportLocal") return exportLocalHudPack(id,command);
    if (action=="asset.planUpdateAll" || action=="asset.updateAll") {
        if (!writable) throw std::wstring(loadError);
        const auto& pin=command.at("targetPin");
        if (!safeId(id) || !pin.is_object() || pin.size()!=3 || pin.at("assetId")!=id ||
            !isPrefabDigest(pin.at("hash").get_ref<const std::string&>())) throw E_INVALIDARG;
        const auto& devRevision=pin.at("devRevision").get_ref<const std::string&>();
        if (!devRevision.starts_with("r1.dev.")) throw E_INVALIDARG;
        const auto revision=revisionField(Json{{"revision",devRevision.substr(7)}},"revision");
        if (devRevision!="r1.dev."+std::to_string(revision)) throw E_INVALIDARG;
        // Decide the keeper from the source revisions before the batch gives
        // the remaining instances the target pin.
        auto source=current;
        auto merges=Json::array();
        const bool normalized=normalizeAssetInstances(source,&merges);
        const Json* plannedCommand=&command;
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        std::optional<Json> spongeCommand,spongePrevious;
        if (command.contains("_spongePrefabMigration")) throw E_INVALIDARG;
#endif
        if (const auto previous=command.find("expectedInstalledHash");previous!=command.end()) {
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
            const auto& installedHash=previous->get_ref<const std::string&>();
            const auto incoming=pathValue(command.at("path").get<std::string>());
            if (revision!=developmentContentRevision || !isPrefabDigest(installedHash) || !incoming.is_absolute())
                throw E_INVALIDARG;
            auto previousManifest=id==spongePrefabAssetId?readPackage(versionPath(id,revision)).second:Json();
            DevelopmentAssetReplacement replacement{installedHash};
            const auto installed=installAssetDirectory(incoming,&pin,&replacement);
            if (!previousManifest.is_null()) {
                if (const auto* floor=spongePrefabMigrationFloor(previousManifest,installed.manifest)) {
                    spongeCommand=command;
                    (*spongeCommand)["_spongePrefabMigration"]=migrateSpongePrefabPlacements(source,previousManifest,
                        installed.manifest,*floor,action=="asset.updateAll");
                    spongePrevious=std::move(previousManifest);
                    plannedCommand=&*spongeCommand;
                }
            }
#else
            throw E_ACCESSDENIED;
#endif
        } else if (command.contains("path")) (void)installAssetZip(pathValue(command.at("path").get<std::string>()),&pin);
        auto result=AssetManager::execute(*this,action,id,*plannedCommand,source,selection);
        if (SUCCEEDED(result.code) && normalized) {
            if (action=="asset.updateAll" && !result.scene) result.scene=std::move(source);
            for (auto& merge:merges) result.diagnostics.push_back(std::move(merge));
        }
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
        if (spongeCommand && action=="asset.updateAll" && SUCCEEDED(result.code)) {
            const auto& receipt=spongeCommand->at("_spongePrefabMigration");
            if (!result.scene && source.libraryMetadata!=current.libraryMetadata) result.scene=std::move(source);
            auto* transaction=activeProfileTransaction();
            if (!transaction) throw E_UNEXPECTED;
            retireMergedDevelopmentSnapshots(current,result.scene?*result.scene:current,*transaction,sceneFile,&*spongePrevious);
            writeText(profileWritePath(library/L"sponge-builtin-prefabs-v1.json"),receipt.dump(2));
        }
        if (action=="asset.updateAll" && SUCCEEDED(result.code) && result.scene && command.contains("expectedInstalledHash")) {
            const auto workspace=studioWorkspaceModel(current);
            if (workspace.at("kind")=="asset" && workspace.at("id")==id && !workspace.at("dirty").get<bool>()) {
                catalog["studioWorkspace"]["baselineHash"]=studioWorkspaceFingerprint(*result.scene,"asset");
                saveCatalog();
            }
        }
#endif
        return result;
    }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    if (action=="asset.inspectEditable") {
        Json found={{"fields",Json::array()},{"objects",Json::array()}};
        for (const auto& field:userEditFields) found["fields"].push_back({{"field",field.name},{"kind",field.kind},{"target","objectId"}});
        const auto& asset=findAsset(id);
        const auto revision=revisionField(command,"revision",asset.at("latestRevision").get<unsigned>());
        const auto [stable,manifest]=readPackage(versionPath(id,revision));
        for (const auto& object:stable.objects) found["objects"].push_back({{"id",object.id},{"name",narrow(object.name)}});
        found["controls"]=manifest.value("userControls",Json::array());
        return {S_OK,L"제작 가능한 항목을 확인했습니다.",{},Json::array(),Json::array({found})};
    }
#endif
    if (action=="library.recoverCatalog") {
        if (unsupportedVersion) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"지원하지 않는 라이브러리 형식입니다. 기존 파일은 보존합니다.","incompatible",diagnostics};
        if (writable) return {S_OK,L"라이브러리 복구가 필요하지 않습니다.",{}};
        const auto source=library/L"catalog.json";
        // Preserve the exact damaged bytes before allowing the salvaged model
        // to become the authoritative catalog. No source entry is deleted.
        if (std::filesystem::exists(profile_detail::ioPath(source))) {
            const auto backup=library/L"recovery"/(L"catalog-"+wide(uuid())+L".json");
            const auto candidate=profileWritePath(backup,true);
            std::filesystem::copy_file(profile_detail::ioPath(source),profile_detail::ioPath(candidate));
        }
        writeJsonAtomic(source,catalog);
        return {S_OK,L"원본 사본을 보존하고 읽을 수 있는 라이브러리 항목으로 복구했습니다.",{},Json::array(),diagnostics};
    }
    if (!writable) throw std::wstring(loadError);
    if (action=="app.applyBundledPreset") return applyBundledPack(command,current);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    if ((action=="asset.add" || action=="asset.removeInstance" || action=="asset.saveSelection" || action=="asset.update") &&
        studioWorkspaceModel(current).at("kind")=="asset")
        return {E_ACCESSDENIED,L"에셋 편집 중에는 인스턴스 구성을 바꿀 수 없습니다. 프리셋 작업 장면에서 실행하세요.",
            {},Json::array(),Json::array(),"failed","WORKSPACE_ASSET_COMPOSITION_READ_ONLY"};
    if (action=="asset.saveRevision" || action=="asset.saveLayout") {
        const auto active=studioWorkspaceModel(current);
        const auto kind=active.at("kind").get<std::string>();
        if (kind=="preset" || kind=="unsaved-preset")
            return {E_ACCESSDENIED,L"프리셋 "+wide(active.at("id").get<std::string>())+
                L" 편집 중에는 에셋 내용을 작성할 수 없습니다. 에셋을 새로 만들거나 기존 에셋을 여세요.",
                {},Json::array(),Json::array(),"failed","WORKSPACE_PACK_CONTENT_READ_ONLY"};
    }
    if (action=="asset.openForEditing" || action=="preset.openForEditing" || action=="studio.openBlankScene")
        return openWorkspace(command,current);
    if (action=="studio.saveCurrent") return saveWorkspace(current,&command);
    if (action=="asset.saveRevision") {
        const auto active=studioWorkspaceModel(current);
        if (active.at("kind")=="asset" && active.at("id")==id) return saveWorkspace(current,&command);
    }
    if (action=="asset.saveSceneRevision") {
        const auto active=studioWorkspaceModel(current);
        if (active.at("kind")!="asset" || active.at("id")!=id)
            return {E_ACCESSDENIED,L"현재 열린 에셋과 저장 대상이 다릅니다.",
                {},Json::array(),Json::array(),"failed","WORKSPACE_TARGET_MISMATCH"};
        return saveWorkspace(current,&command);
    }
    if ((action=="preset.save" || action=="preset.saveEmpty" || action=="preset.update") &&
        studioWorkspaceModel(current).at("kind")=="asset")
        return {E_ACCESSDENIED,L"에셋 편집 중에는 공용 프리셋을 저장할 수 없습니다.",
            {},Json::array(),Json::array(),"failed","WORKSPACE_ASSET_COMPOSITION_READ_ONLY"};
    if (action=="asset.exportLocal") return exportAsset(command);
    if (action=="preset.exportBundle") return exportBundle(command);
    if (action=="app.alignDevelopmentRevisions") return alignDevelopmentRevisions(current);
    if (action=="asset.recompileSource") return recompileAssetSource(command);
    if (action=="asset.validatePrepared") return validatePreparedCommonOptions(command,current);
    if (action=="asset.commonOption.set") return setAssetCommonOption(command,current);
    if (action=="asset.editorLayouts.apply") return applyObjectEditorLayouts(command,current);
    if (action=="asset.importSource") {
        const auto path=pathValue(command.at("path").get<std::string>());
        if (!path.is_absolute()) throw E_INVALIDARG;
        if (const auto expectedHash=command.find("expectedInstalledHash");expectedHash!=command.end()) {
            const auto& installedHash=expectedHash->get_ref<const std::string&>();
            if (!presetDigest(installedHash) || !command.contains("sceneId") || !command.contains("expectedGeneration"))
                throw E_INVALIDARG;
            const auto active=studioWorkspaceModel(current);
            const auto source=readJson(path/L"manifest.json");
            if (active.at("kind")!="asset" || active.at("id")!=source.at("assetId") ||
                active.at("baseDevRevision")!=source.at("devRevision")) throw E_ACCESSDENIED;
            const Json target={{"assetId",source.at("assetId")},{"devRevision",source.at("devRevision")},{"hash",source.at("hash")}};
            DevelopmentAssetReplacement replacement{installedHash};
            const auto imported=installAssetDirectory(path,&target,&replacement,nullptr,{},AssetDirectoryInput::StudioSource);
            auto reopened=openWorkspace({{"action","asset.openForEditing"},{"id",imported.id},{"decision","discard"}},current,true);
            if (SUCCEEDED(reopened.code)) reopened.diagnostics.push_back({{"kind","asset-development-workspace-replaced"},
                {"previousHash",installedHash},{"hash",source.at("hash")},{"publicDefinitions",std::move(replacement.definitions)}});
            return reopened;
        }
        const auto imported=installAssetDirectory(path,nullptr,nullptr,nullptr,{},AssetDirectoryInput::StudioSource);
        return {S_OK,imported.first?L"에셋 소스 개정을 Studio에 등록했습니다.":L"에셋 소스 개정을 Studio에 동기화했습니다.",{}};
    }
    if (action=="preset.importSource") {
        const auto path=pathValue(command.at("path").get<std::string>());
        if (!path.is_absolute()) throw E_INVALIDARG;
        const auto imported=importPublicPresetSource(path,stringField(command,"restoreDeletedHash"));
        return {S_OK,imported?L"프리셋 소스 개정을 Studio에 등록했습니다.":L"프리셋 개정이 이미 등록되어 있습니다.",{}};
    }
#endif
    if (action=="userEdit.set") {
        const auto instanceId=command.at("instanceId").get<std::string>();
        const auto controlId=command.at("controlId").get<std::string>();
        auto scene=current;
        auto info=metadata(scene);
        auto& instances=info.at("instances");
        auto instance=std::find_if(instances.begin(),instances.end(),[&](const Json& entry){return entry.at("id")==instanceId;});
        if (instance==instances.end()) return {HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"편집할 에셋 인스턴스를 찾을 수 없습니다.",{},Json::array(),Json::array(),"failed","USER_EDIT_INSTANCE_NOT_FOUND"};
        try {
            bool assetAuthoring=false,packAuthoring=false;
            Json controls;
            edit_mode::InstancePolicy specialPolicy;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            const auto workspace=catalog.value("studioWorkspace",Json::object());
            const auto kind=workspace.value("kind",std::string("unsaved-preset"));
            assetAuthoring=kind=="asset" && workspace.value("id",std::string{})==instance->at("assetId").get<std::string>();
            packAuthoring=kind=="preset" || kind=="unsaved-preset";
            if (assetAuthoring) {
                const auto authoring=asset_script::readWorkspace(scene);asset_script::validateWorkspace(scene,authoring);
                specialPolicy=userEditSpecialPolicy(authoring.at("scripts"));
                controls=userEditCheckedControls(scriptOptions(authoring.at("scripts"),"userControls"),scene,false,nullptr,&specialPolicy);
            } else
#endif
            {
                const auto [stable,manifest]=readExactInstancePackage(*instance);
                const auto stablePolicy=userEditSpecialPolicy(manifest.at("assetScripts"));
                controls=userEditCheckedControls(manifest.value("userControls",Json::array()),stable,false,nullptr,&stablePolicy);
                specialPolicy=userEditSpecialPolicy(manifest.at("assetScripts"),&instance->at("elements"));
            }
            const auto control=std::find_if(controls.begin(),controls.end(),[&](const Json& entry){return entry.at("id")==controlId;});
            if (control==controls.end()) return {HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"이 에셋에서 공개 옵션을 찾을 수 없습니다.",{},Json::array(),Json::array(),"failed","USER_EDIT_CONTROL_NOT_FOUND"};
            const auto published=userEditModel(scene);
            bool exposed=false;
            for (const auto& section:published.at("instances")) if (section.at("instanceId")==instanceId)
                for (const auto& item:section.at("controls")) if (item.at("id")==controlId && !item.value("disabled",false)) exposed=true;
            if (!exposed) return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"이 공개 옵션은 현재 사용할 수 없습니다.",{},Json::array(),Json::array(),"failed","USER_EDIT_CONTROL_UNAVAILABLE"};
            if (control->at("field")=="click.target" && userEditIsSpecialLaunch(command.at("value"))) throw E_ACCESSDENIED;
            const auto value=userEditCanonicalValue(*control,command.at("value"));
            if (control->at("field")=="click.target" && detail_scene::isLaunchValue(value)) {
                const auto snapshot=SceneSnapshot::fromState(scene);
                if (!detail_scene::findContent(detail_scene::readRegistry(*snapshot),*snapshot,detail_scene::readLaunchName(value)))
                    throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }
            const auto mapping=assetAuthoring?userEditStableMapping(*control):*instance;
            userEditApply(scene,mapping,*control,value,&specialPolicy);
            if (FAILED(prepareSceneCandidate(scene))) throw E_INVALIDARG;
            if (packAuthoring) {
                if (control->at("kind")=="imageFile" || control->at("kind")=="launchTargetFile" ||
                    (control->at("kind")=="launchTarget" && !userEditIsPortableLaunch(value))) throw E_INVALIDARG;
                (*instance)["controlOverrides"][controlId]["defaultValue"]=value;
                if (instance->contains("userOverrides")) (*instance)["userOverrides"].erase(controlId);
            } else if (assetAuthoring) {
                if (instance->contains("userOverrides")) (*instance)["userOverrides"].erase(controlId);
                if (instance->contains("controlOverrides") && instance->at("controlOverrides").contains(controlId))
                    (*instance)["controlOverrides"][controlId].erase("defaultValue");
            } else {
                if (!instance->contains("userOverrides")) (*instance)["userOverrides"]=Json::object();
                (*instance)["userOverrides"][controlId]=value;
            }
            setMetadata(scene,info);
            const auto directField=control->at("field").get<std::string>();
            if (asset_common::ownsField(directField)) {
                const auto* target=userEditObject(scene,assetAuthoring?userEditStableMapping(*control):*instance,*control);
                asset_common::excludeFields(scene,{{target->id,directField}});
            }
            return {S_OK,assetAuthoring?L"에셋 기본값을 변경했습니다.":packAuthoring?L"프리셋 초기값을 변경했습니다.":L"공개 옵션을 저장했습니다.",std::move(scene)};
        } catch (...) {
            return {E_INVALIDARG,L"이 값은 공개 옵션에 적용할 수 없습니다.",{},Json::array(),Json::array(),"failed","USER_EDIT_VALUE_INVALID"};
        }
    }
    // Only a future authenticated native import/publication path may assign
    // provenance. Generic UI commands cannot claim an official publication.
    if (command.contains("contentContract")) throw std::wstring(L"콘텐츠 출처와 실행 요구사항은 라이브러리가 관리합니다.");
    if (action=="asset.reorder" || action=="preset.reorder") {
        if (action=="asset.reorder") assignMissingAssetInstallOrdinals();
        auto& entries=catalog[action=="asset.reorder"?"assets":"presets"];
        const auto& source=action=="asset.reorder"?findAsset(id):findHudPack(id);
        const bool favorite=source.value("favorite",false);
        const auto beforeId=stringField(command,"beforeId");
        if (beforeId==id) return {S_OK,L"목록 순서를 유지했습니다.",{}};
        const auto inGroup=[&](const Json& entry) {
            return !entry.value("deleted",false) && entry.value("favorite",false)==favorite;
        };
        std::vector<Json> ordered;
        for (const auto& entry:entries) if (inGroup(entry)) ordered.push_back(entry);
        const auto from=std::find_if(ordered.begin(),ordered.end(),[&](const Json& entry){return entry.at("id")==id;});
        if (from==ordered.end()) throw E_INVALIDARG;
        auto moved=*from; ordered.erase(from);
        auto before=ordered.end();
        if (!beforeId.empty()) {
            before=std::find_if(ordered.begin(),ordered.end(),[&](const Json& entry){return entry.at("id")==beforeId;});
            if (before==ordered.end()) throw E_INVALIDARG;
        }
        ordered.insert(before,std::move(moved));
        std::size_t index=0;
        for (auto& entry:entries) if (inGroup(entry)) entry=std::move(ordered[index++]);
        saveCatalog(); return {S_OK,L"목록 순서를 저장했습니다.",{}};
    }
    if (action=="asset.add") {
        auto candidate=current;
        auto merges=Json::array();
        const bool normalized=normalizeAssetInstances(candidate,&merges);
        auto result=AssetManager::execute(*this,action,id,command,normalized?candidate:current,selection);
        if (SUCCEEDED(result.code) && normalized) {
            if (!result.scene) result.scene=std::move(candidate);
            for (auto& merge:merges) result.diagnostics.push_back(std::move(merge));
        }
        return result;
    }
    if (action.rfind("asset.",0)==0) return AssetManager::execute(*this,action,id,command,current,selection);
    if (action.rfind("preset.",0)==0) return PresetManager::execute(*this,action,id,command,current);
    throw std::wstring(L"지원하지 않는 라이브러리 작업입니다.");
}

LibraryManager::LibraryManager(Path dataRoot):impl_(std::make_unique<Impl>(std::move(dataRoot))) {}
LibraryManager::~LibraryManager()=default;

std::unique_ptr<LibraryManager> LibraryManager::reopenCatalog() const {
    auto reopened=std::make_unique<LibraryManager>(impl_->root);
    reopened->impl_->builtinAssetPin=impl_->builtinAssetPin;
    return reopened;
}

#include "builtin_asset_library.inl"

void LibraryManager::initializeAssetInstallOrder() {
    if (!impl_->writable || impl_->catalog.at("assets").empty()) return;
    auto previous=impl_->catalog.at("assets");
    try {
        if (!impl_->assignMissingAssetInstallOrdinals()) return;
        ProfileTransaction transaction(impl_->root,uuid());
        impl_->saveCatalog();
        transaction.prepare();
        transaction.commit();
    } catch (...) {
        impl_->catalog.at("assets")=std::move(previous);
        throw;
    }
}

void LibraryManager::initializeAssetResourceRepository() {
    constexpr auto marker="assetResourceRepositoryVersion";
    constexpr unsigned linkedImageVersion=2;
    const auto previous=impl_->catalog.value(marker,0u);
    if (!impl_->writable || previous>=linkedImageVersion) return;

    ProfileTransaction transaction(impl_->root,uuid());
    for (const auto& asset:impl_->catalog.at("assets")) {
        const auto& id=asset.at("id").get_ref<const std::string&>();
        for (const auto& descriptor:asset.at("revisions")) {
            profileCancellationPoint();
            const auto revision=revisionField(descriptor,"revision");
            const auto directory=impl_->versionPath(id,revision);
            if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(directory/L"manifest.json"))))
                continue;
            Json manifest;
            try {
                manifest=impl_->inspectAssetRevision(directory,AssetRevisionStorage::Installed).second;
            } catch (HRESULT code) {
                if (code!=E_INVALIDARG && code!=HRESULT_FROM_WIN32(ERROR_INVALID_DATA) &&
                    code!=HRESULT_FROM_WIN32(ERROR_CRC)) throw;
                continue;
            } catch (const Json::exception&) {
                continue;
            }
            if (manifest.at("hash")!=descriptor.at("hash") || manifest.at("assetId")!=id ||
                revisionField(manifest,"revision")!=revision) continue;
            if (previous==1) {
                const auto gallery=manifest.find(asset_gallery::manifestField);
                if (gallery==manifest.end() || (!gallery->contains(asset_gallery::linkedObjectImagesField) &&
                    !gallery->contains(asset_gallery::linkedPrefabImagesField) &&
                    !gallery->contains(asset_gallery::retainedSlotSkinsField))) continue;
            }
            asset_resource_repository::retainInstalled(impl_->root,directory,manifest);
        }
    }
    impl_->catalog[marker]=linkedImageVersion;
    try {
        impl_->saveCatalog();
        transaction.prepare();
        transaction.commit();
    } catch (...) {
        if (previous) impl_->catalog[marker]=previous;
        else impl_->catalog.erase(marker);
        throw;
    }
}

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
nlohmann::json LibraryManager::studioWorkspaceModel(const ProbeState& scene,bool panelDetails) const {
    return impl_->studioWorkspaceModel(scene,panelDetails);
}
std::shared_ptr<StudioWorkspaceDirtyProjection> LibraryManager::compileStudioWorkspaceDirtyProjection(const ProbeState& scene) const {
    return std::shared_ptr<StudioWorkspaceDirtyProjection>(new StudioWorkspaceDirtyProjection(scene,studioWorkspaceContext(impl_->catalog)));
}
#endif

nlohmann::json LibraryManager::objectLibraryModel() const {
    try {
        return {{"rows",object_library::Store(impl_->root).model()},{"canManage",impl_->writable}};
    } catch (...) {
        return {{"rows",Json::array()},{"canManage",false},{"unavailable",true}};
    }
}

bool LibraryManager::catalogWritable() const noexcept { return impl_->writable; }

nlohmann::json LibraryManager::model() const {
    Json result{{"assets",Json::array()},{"presets",Json::array()},
        {"installedPrefabMenu",Json::array()},
        {"publishedAssetInstalls",Json::array()},{"publishedPresetInstalls",Json::array()},
        {"writable",impl_->writable},
        {"platform",content::platformInfo()},{"diagnostics",impl_->diagnostics},
        {"domain",{{"name","catalog"},{"writable",impl_->writable},{"recoveryRequired",!impl_->writable}}}};
    result["objectLibrary"]=objectLibraryModel();
    if (!impl_->loadError.empty()) result["error"]=narrow(impl_->loadError);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    result["userEditFields"]=Json::array();
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    result["assetResourceDiagnostics"]=impl_->catalog.value("assetResourceDiagnostics",Json::array());
#endif
    for (const auto& field:userEditFields) result["userEditFields"].push_back({{"field",field.name},{"kind",field.kind},{"target","objectId"}});
#endif
    for (const auto& asset:impl_->catalog.at("assets")) {
        const auto retained=asset.value("deleted",false);
        for (const auto& revision:asset.at("revisions")) if (revision.contains("publication")) {
            auto receipt=publishedPackageReceipt(asset.at("id").get_ref<const std::string&>(),revision,"assetId");
            receipt["retained"]=retained;
            result["publishedAssetInstalls"].push_back(std::move(receipt));
        }
        if (retained) continue;
        // The controller uses a compact creation projection. The selected
        // pin is reopened and verified on the worker before any placement.
        const auto revision=std::ranges::find_if(asset.at("revisions"),[&](const auto& row) {
            return row.at("revision")==asset.at("latestRevision");
        });
        if (revision!=asset.at("revisions").end()) {
            auto items=Json::array();
            try {
                const bool currentBuiltin=!builtin_asset::isId(asset.at("id").get_ref<const std::string&>()) ||
                    (impl_->builtinAssetPin.is_object() && impl_->builtinAssetPin.at("devRevision")==revision->at("devRevision") &&
                        impl_->builtinAssetPin.at("hash")==revision->at("hash"));
                if (currentBuiltin && revision->contains("assetScripts") &&
                    content::checkCompatibility(contentContract(*revision).requirements,content::wallpaperHudRuntime()).compatible) {
                    if (const auto* source=assetEditModeDeclaration(revision->at("assetScripts"))) {
                        const auto declaration=parseAssetMenuDeclaration(*source);
                        for (const auto& prefab:declaration.prefabs) if (edit_mode::menuCreationPrefab(declaration,prefab)) {
                            using edit_mode::PrefabComponent;
                            const auto has=[&](PrefabComponent component) {
                                return std::ranges::find(prefab.components,component)!=prefab.components.end();
                            };
                            items.push_back({{"id",prefab.id},{"ko",narrow(prefab.name.korean)},{"en",narrow(prefab.name.english)},
                                {"kind",prefab.objectGroup?"group":has(PrefabComponent::Slot)?"slot":has(PrefabComponent::Item)?"item":
                                    has(PrefabComponent::Image)?"image":"object"}});
                        }
                    }
                }
            } catch (const std::bad_alloc&) { throw; }
              catch (...) { items=Json::array(); }
            const auto ordinal=asset.find("firstInstallOrdinal");
            result["installedPrefabMenu"].push_back({{"assetId",asset.at("id")},{"name",asset.at("name")},
                {"hash",revision->at("hash")},{"revision",revision->at("revision")},
                {"ordinal",ordinal!=asset.end() && ordinal->is_number_unsigned()?*ordinal:Json(0u)},
                {"prefabs",std::move(items)}});
        }
        auto value=asset; value["revision"]=asset.at("latestRevision"); value["layouts"]=Json::array(); value["previewPath"]="";
        for (auto& revision:value.at("revisions")) {
            annotateContract(revision,revision.contains("publication"));
            if (revision.at("revision")==asset.at("latestRevision")) {
                value["layouts"]=revision.at("layouts"); value["previewPath"]=revision.value("previewPath",std::string{});
                value["devRevision"]=revision.value("devRevision","r1.dev."+std::to_string(revisionField(revision,"revision")));
                value["hash"]=revision.at("hash");
                if (revision.contains("contentContract")) value["contentContract"]=revision.at("contentContract");
                value["compatibility"]=revision.at("compatibility"); value["publicationVerified"]=revision.at("publicationVerified");
            }
        }
        result["assets"].push_back(std::move(value));
    }
    for (const auto& pack:impl_->catalog.at("presets")) {
        const auto retained=pack.value("deleted",false);
        if (!supportedPresetHead(pack)) continue;
        for (const auto& revision:pack.at("revisions")) if (revision.contains("publication") &&
            preset_format::supportsPackageVersion(revision.value("packageVersion",0u))) {
            auto receipt=publishedPackageReceipt(pack.at("id").get_ref<const std::string&>(),revision,"presetId");
            receipt["retained"]=retained;
            receipt["dependencies"]=revision.at("publicDependencies");
            result["publishedPresetInstalls"].push_back(std::move(receipt));
        }
        if (retained) continue;
        auto value=pack;
        auto& versions=value.at("revisions");
        versions.erase(std::remove_if(versions.begin(),versions.end(),[](const Json& revision) {
            return !preset_format::supportsPackageVersion(revision.value("packageVersion",0u));
        }),versions.end());
        value["writable"]=impl_->writable && impl_->presetWritable(pack);
        value["imported"]=std::ranges::any_of(versions,[](const auto& revision) {
            return revision.contains("importSourceHash") || revision.contains("publication");
        });
        for (auto& revision:value["revisions"]) {
            annotateContract(revision,revision.contains("publication"));
            if (revision.at("revision")==pack.at("latestRevision")) {
                value["compatibility"]=revision.at("compatibility");
                value["publicationVerified"]=revision.at("publicationVerified");
                value["devRevision"]=revision.at("devRevision");
                value["hash"]=revision.at("hash");
            }
        }
        result["presets"].push_back(std::move(value));
    }
    return result;
}

nlohmann::json LibraryManager::Impl::userEditModel(const ProbeState& scene) {
    return compileUserEditBindings(scene)->model;
}

namespace {
std::optional<Json> appendEditorBinding(UserEditBindingPlan& plan,const ProbeState& scene,
    const Json& instance,const Json& mapping,const Json& control,bool assetAuthoring,bool packAuthoring,
    bool portablePrefabRow=false) {
    const auto& instanceId=instance.at("id").get_ref<const std::string&>();
    const auto objectId=userEditObject(scene,mapping,control)->id;
    const auto policy=plan.editModePolicies.find(instanceId);
    const auto owner=plan.editModeOwners.find(objectId);
    const auto* legacyLaunchInstance=owner!=plan.editModeOwners.end() && owner->second==instanceId?&instance:nullptr;
    auto shown=userEditResolvedControl(scene,mapping,control,packAuthoring,!assetAuthoring,
        policy==plan.editModePolicies.end()?nullptr:policy->second.get(),legacyLaunchInstance);
    if (!shown) return {};
    UserEditBinding binding;
    binding.editable=!shown->value("disabled",false);
    binding.reason=shown->value("reason",std::string{});
    binding.instanceId=instanceId;binding.controlId=control.at("id").get<std::string>();
    binding.field=control.at("field").get<std::string>();binding.declaration=control;
    binding.assetAuthoring=assetAuthoring;binding.packAuthoring=packAuthoring;binding.portablePrefabRow=portablePrefabRow;
    binding.objectId=objectId;
    const auto key=std::make_pair(instanceId,binding.controlId);
    if (!plan.editorBindings.emplace(key,binding).second) throw E_INVALIDARG;
    if (binding.editable) {
        plan.objectControls[{binding.objectId,binding.field}].push_back(key);
        plan.controls.emplace(key,std::move(binding));
    }
    shown->erase("value");
    return shown;
}

void appendPortableEditorBindings(UserEditBindingPlan& plan,const ProbeState& scene,
    const Json& instance,ObjectId id,const Json& controls,bool assetAuthoring,
    Json* targets=nullptr,Json* diagnostics=nullptr) {
    const auto& instanceId=instance.at("id").get_ref<const std::string&>();
    for (auto control:controls) {
        const auto controlId="public-"+std::to_string(id)+"-"+control.at("id").get<std::string>();
        try {
            control["id"]=controlId;
            control["target"]={{"objectId",id}};
            control["componentTemplate"]=true;
            auto shown=appendEditorBinding(plan,scene,instance,userEditStableMapping(control),control,assetAuthoring,false,true);
            if (targets && shown) {
                (*targets)["componentVisible"].push_back(std::move(*shown));
                (*targets)["componentBindings"].push_back({{"controlId",controlId},{"objectId",id}});
            }
        } catch (const std::bad_alloc&) { throw; }
          catch (...) {
            userEditWarning(diagnostics,"USER_EDIT_COMPONENT_CONTROL_SKIPPED",instanceId,controlId,
                "이 객체의 공개 편집 항목을 표시할 수 없어 건너뛰었습니다.");
        }
    }
}

ObjectEditorResetDefaults objectEditorResetDefaults(const SavedObject& object) {
    ObjectEditorResetDefaults result;
    result.rotation=object.transform.rotation;
    result.scale=object.transform.scale;
    result.size=savedObjectSize(object);
    if (const auto& group=object.custom.objectGroup;group && group->publicPrefab) {
        result.grid=ObjectEditorResetDefaults::Grid{group->countX,group->countY,group->spaceX,group->spaceY};
        result.groupPrefab=group->publicPrefab->prefabId;
    }
    result.launch=object.basic.clickAction;
    if (object.basic.image) {
        result.imageNineSlice=object.basic.image->nineSlice;
        result.shadow=object.basic.image->shadow;
        result.colorFill=object.basic.image->colorFill;
        if (object.basic.image->nineSlice.enabled) result.borderDensity=object.basic.image->nineSlice.borderDensity;
    }
    result.outline=object.basic.outline;
    result.fields=Json::object();
    for (const auto& field:userEditFields) {
        if (std::string_view(field.name)=="click.target" || edit_mode::detail::sharedImageField(field.name)) continue;
        try { result.fields[field.name]=userEditObjectValue(object,field.name); }
        catch (HRESULT code) { if (code!=E_INVALIDARG) throw; }
    }
    return result;
}
}

namespace {
std::shared_ptr<const SlotHighlightImages> prepareSlotHighlightImages(const asset_gallery::Defaults& gallery) {
    constexpr std::uint64_t maxGalleryPixels=2u*1024*1024;
    auto result=std::make_shared<SlotHighlightImages>();
    std::uint64_t preparedPixels=0;
    const auto add=[&](const std::string& runtimeFile,const std::string& resourcePath,
        const ImageNineSlice& bodySlice,const std::string& highlightId) {
        profileCancellationPoint();
        try {
            const auto* highlight=gallery.byId(highlightId);
            if (!highlight || !highlight->nineSlice || preparedPixels>=maxGalleryPixels) return;
            const auto load=[&](const std::string& path,std::uint64_t maxPixels) {
                return readImageAsset(profileReadPath(gallery.packageRoot/pathValue(path)),{},maxPixels);
            };
            const auto body=load(resourcePath,maxGalleryPixels-preparedPixels);
            const auto rainbow=load(highlight->resourcePath,maxGalleryPixels);
            const auto layout=matchImageNineSliceGrid(*highlight->nineSlice,rainbow->width,rainbow->height,
                bodySlice,body->width,body->height);
            if (!layout) throw E_INVALIDARG;
            auto aligned=std::make_shared<DecodedImage>();
            aligned->width=body->width;aligned->height=body->height;aligned->stride=body->stride;
            const auto code=imageNineSliceRasterPixels(*rainbow,*layout,aligned->width,aligned->height,
                ImageFilterMode::Smooth,aligned->pixels);
            if (FAILED(code)) throw code;
            const auto pixels=std::uint64_t(aligned->width)*aligned->height;
            if (!result->emplace(wide(runtimeFile),std::move(aligned)).second) throw E_INVALIDARG;
            preparedPixels+=pixels;
        } catch (HRESULT code) {
            if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED) || code==E_OUTOFMEMORY) throw;
        } catch (const std::wstring&) {
            // The image reader reports invalid or over-budget image data as text.
        } catch (const std::filesystem::filesystem_error&) {}
    };
    for (const auto& skin:gallery.images)
        if (skin.nineSlice && !skin.highlightId.empty())
            add(skin.runtimeFile,skin.resourcePath,*skin.nineSlice,skin.highlightId);
    for (const auto& [runtimeFile,retained]:gallery.retainedSlotSkins)
        if (const auto* skin=gallery.byId(retained.imageId);skin && !skin->highlightId.empty())
            add(runtimeFile,"resources/"+runtimeFile,retained.nineSlice,skin->highlightId);
    return result;
}
}

std::shared_ptr<const UserEditBindingPlan> LibraryManager::Impl::compileUserEditBindings(const ProbeState& scene,
    const Json* verifiedActivePack,const PlacementPackages* placementPackages) {
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
    observeInteractiveEdit(&InteractiveEditMetrics::bindingCompiles);
#endif
    auto plan=std::make_shared<UserEditBindingPlan>();
    plan->sceneId=scene.sceneId;
    plan->sceneGeneration=scene.generation;
    plan->model={{"instances",Json::array()},{"diagnostics",Json::array()}};
    auto& model=plan->model;
    const auto info=metadata(scene);
    Json identity={{"sceneId",scene.sceneId},{"instances",Json::array()}};
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    const auto workspace=catalog.value("studioWorkspace",Json::object());
    const auto workspaceKind=workspace.value("kind",std::string("unsaved-preset"));
    const bool assetWorkspace=workspaceKind=="asset";
    identity["workspace"]=workspace;
#else
    constexpr bool assetWorkspace=false;
#endif
    const auto sceneObjects=objectIndex(scene);
    const auto addEditMembers=[&](const Json& scripts,const Json* elements) {
        for (const auto& script:scripts) {
            for (const auto& stable:script.at("objectIds")) {
                const auto id=stateUnsigned(stable);
                const auto key=std::to_string(id);
                const auto runtime=elements?(elements->contains(key)?stateUnsigned(elements->at(key)):UINT64_MAX):id;
                if (sceneObjects.contains(runtime)) plan->editWorkspaceMembers.insert(runtime);
            }
        }
    };
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    Json authoredWorkspace;
    if (assetWorkspace) try {
        auto authoring=asset_script::readWorkspace(scene);
        asset_script::validateWorkspace(scene,authoring);
        if (authoring.at("assetId")!=workspace.at("id")) throw E_INVALIDARG;
        addEditMembers(authoring.at("scripts"),nullptr);
        authoredWorkspace=std::move(authoring);
    } catch (...) {}
#endif
    std::set<std::pair<std::string,std::string>> editPackInstances;
    if (!assetWorkspace && info.contains("presetBinding")) {
        Json active;
        if (!verifiedActivePack) hudSettingsLayout(scene,&active);
        const auto& pack=verifiedActivePack?*verifiedActivePack:active;
        const auto& binding=info.at("presetBinding");
        if (pack.is_object() && pack.at("sceneId")==scene.sceneId &&
            pack.at("presetId")==binding.at("id") && pack.at("hash")==binding.at("hash") &&
            pack.at("devRevision")==binding.at("devRevision")) {
            for (const auto& member:binding.at("members"))
                editPackInstances.emplace(member.at("instanceId").get<std::string>(),member.at("assetId").get<std::string>());
        }
    }
    std::map<ObjectId,ObjectId> parents;
    for (const auto& link:scene.links) parents.emplace(link.child,link.parent);
    const auto storedEdits=edit_mode::readSceneEditsFromJson(info);
    std::multimap<std::string,std::pair<ObjectId,const edit_mode::ObjectOrigin*>> storedOrigins;
    for (const auto& [object,origin]:storedEdits.objects)
        if (sceneObjects.contains(object)) storedOrigins.emplace(origin.instanceId,std::pair{object,&origin});
    std::map<ObjectId,std::string> declaredOwners;
    for (const auto& instance:info.at("instances")) {
        const auto& owner=instance.at("id").get_ref<const std::string&>();
        for (const auto& [_,runtime]:instance.at("elements").items())
            declaredOwners.emplace(stateUnsigned(runtime),owner);
        if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end())
            for (const auto& runtime:*attachments) declaredOwners.emplace(stateUnsigned(runtime),owner);
    }
    std::erase_if(slotHighlightCache,[](const auto& entry){return entry.second.expired();});
    for (const auto& instance:info.at("instances")) {
        const auto instanceId=instance.at("id").get<std::string>();
        const auto assetId=instance.at("assetId").get<std::string>();
        Json section={{"instanceId",instanceId},{"assetId",assetId},{"displayName",assetId},
            {"controls",Json::array()}};
        try {
            const auto revision=revisionField(instance,"revision");
            if (installedDevelopmentHead(catalog,instance,revision)) plan->installedDevelopmentHeads.insert(instanceId);
            // A deleted catalog card does not remove an already placed instance.
            for (const auto& asset:catalog.at("assets")) if (asset.value("id",std::string{})==assetId) {
                section["displayName"]=asset.value("name",assetId);
                break;
            }
            bool assetAuthoring=false,packAuthoring=false;
            Json controls,componentBindings=Json::array(),authoredScripts=Json::array(),verifiedManifest;
            Path packageRoot;
            auto [stable,manifest]=readExactInstancePackage(instance,&packageRoot,placementPackages);
            verifiedManifest=std::move(manifest);
            auto verified=std::make_shared<UserEditVerifiedInstance>();
            verified->assetId=assetId;
            verified->revision=revision;
            verified->packageHash=verifiedManifest.at("hash").get<std::string>();
            verified->packageContractHash=textHash(content::toJson(contentContract(verifiedManifest)).dump());
            verified->packageRoot=profile_detail::normalized(packageRoot);
            if (plan->installedDevelopmentHeads.contains(instanceId) && mutableDevelopmentHead(revision,verifiedManifest) &&
                profile_detail::same(verified->packageRoot,profile_detail::normalized(versionPath(assetId,revision))))
                verified->developmentGalleryProfileRoot=root;
            if (const auto layout=verifiedManifest.find(editor_layouts::dataKey);layout!=verifiedManifest.end())
                verified->prefabEditorLayouts=layout->at("prefabs");
            const bool hasGallery=verifiedManifest.contains(asset_gallery::manifestField);
            auto gallery=hasGallery?asset_gallery::readPackage(verifiedManifest):
                asset_gallery::emptyDefaults(verified->assetId,verified->packageHash);
            if (hasGallery) {
                profile_detail::ordinaryPath(profile_detail::normalized(root),verified->packageRoot);
                gallery.packageRoot=verified->packageRoot;
            }
            verified->galleryDefaults=std::make_shared<const asset_gallery::Defaults>(std::move(gallery));
            if (verified->galleryDefaults->hasSlotSkins()) {
                if (const auto* declaration=assetEditModeDeclaration(verifiedManifest.at("assetScripts")))
                    for (const auto& prefab:parseAssetMenuDeclaration(*declaration).prefabs)
                        if (prefab.slotAppearance) {
                            const auto& elements=instance.at("elements");
                            const auto target=elements.find(std::to_string(prefab.slotAppearance->hoverReceiver));
                            if (target!=elements.end()) verified->slotHighlightReceivers.insert(stateUnsigned(*target));
                        }
                if (!verified->slotHighlightReceivers.empty()) {
                    const auto cacheKey=verified->assetId+"/"+verified->packageHash;
                    auto& cached=slotHighlightCache[cacheKey];
                    verified->slotHighlightImages=cached.lock();
                    if (!verified->slotHighlightImages) {
                        verified->slotHighlightImages=prepareSlotHighlightImages(*verified->galleryDefaults);
                        cached=verified->slotHighlightImages;
                    }
                    for (const auto& skin:verified->galleryDefaults->images)
                        if (!skin.highlightId.empty() && !verified->slotHighlightImages->contains(wide(skin.runtimeFile)))
                            userEditWarning(&model["diagnostics"],"USER_EDIT_SLOT_HIGHLIGHT_SKIPPED",instanceId,skin.id,
                                "이 슬롯 외형의 강조 이미지를 준비하지 못해 건너뛰었습니다.");
                }
            }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            assetAuthoring=assetWorkspace && workspace.value("id",std::string{})==assetId;
            packAuthoring=workspaceKind=="preset" || workspaceKind=="unsaved-preset";
            if (assetAuthoring) {
                if (!authoredWorkspace.is_object()) throw E_INVALIDARG;
                const auto layout=authoredWorkspace.find(editor_layouts::workspaceKey);
                verified->prefabEditorLayouts=layout==authoredWorkspace.end()?Json():layout->at("prefabs");
                authoredScripts=authoredWorkspace.at("scripts");
                const auto specialPolicy=userEditSpecialPolicy(authoredScripts);
                controls=userEditCheckedControls(scriptOptions(authoredScripts,"userControls"),scene,false,nullptr,&specialPolicy);
                componentBindings=expandedAssetUserControls(scene,Json{{"userControls",controls},
                    {"assetScripts",authoredScripts}},&model["diagnostics"]);
            } else
#endif
            {
                const auto specialPolicy=userEditSpecialPolicy(verifiedManifest.at("assetScripts"));
                controls=userEditCheckedControls(verifiedManifest.at("userControls"),stable,false,&model["diagnostics"],&specialPolicy);
                authoredScripts=verifiedManifest.at("assetScripts");
                const bool presetMember=editPackInstances.contains({instanceId,assetId});
                std::set<ObjectId> templateObjects;
                if (presetMember) {
                    // Presets retain only their chosen originals. A mapped but missing runtime
                    // object must still reach binding validation and report its diagnostic.
                    for (const auto& [key,_]:instance.at("elements").items())
                        templateObjects.insert(stateUnsigned(Json(key)));
                    addEditMembers(authoredScripts,&instance.at("elements"));
                }
                componentBindings=expandedAssetUserControls(stable,verifiedManifest,&model["diagnostics"],
                    presetMember?&templateObjects:nullptr);
            }
            editor_layouts::migrateSlotImageFollowLayouts(verified->prefabEditorLayouts);
            const auto& elements=instance.at("elements");
            for (const auto& [_,runtime]:elements.items()) {
                const auto id=stateUnsigned(runtime);
                if (sceneObjects.contains(id)) plan->editModeOwners.emplace(id,instanceId);
            }
            if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end())
                for (const auto& runtime:*attachments) {
                    const auto id=stateUnsigned(runtime);
                    if (sceneObjects.contains(id)) plan->editModeOwners.emplace(id,instanceId);
                }
            const auto& verifiedScripts=verifiedManifest.at("assetScripts");
            const auto* declared=assetEditModeDeclaration(verifiedScripts);
            const auto retainPortableDefinition=[&](const Json& definition,const SavedObject& object) {
                const auto source=definition.contains("sourceObjectId")?
                    std::optional<ObjectId>{stateUnsigned(definition.at("sourceObjectId"))}:std::nullopt;
                verified->definitions.emplace(std::pair{revisionField(definition,"sourceRevision"),
                    definition.at("prefabId").get<std::string>()},
                    UserEditPortableDefinition{source,definition.at("controls"),objectEditorResetDefaults(object)});
            };
            if (declared || assetAuthoring) {
                auto policy=std::make_shared<edit_mode::InstancePolicy>();
                policy->assetId=assetId;policy->revision=revision;
                policy->galleryDefaults=verified->galleryDefaults;
                if (declared) policy->declaration=parseAssetMenuDeclaration(*declared);
                if (!assetAuthoring && declared)
                    policy->detailTooltips=object_library::fragment_detail::verifiedDetailTooltips(
                        scene,instance,stable,verifiedManifest,policy->declaration,root);
                for (const auto& [key,runtime]:elements.items())
                    if (const auto id=stateUnsigned(runtime);sceneObjects.contains(id))
                        policy->runtimeObjects.emplace(stateUnsigned(Json(key)),id);
                for (const auto anchor:policy->declaration.anchors) {
                    const auto key=std::to_string(anchor);
                    if (elements.contains(key) && sceneObjects.contains(stateUnsigned(elements.at(key))))
                        policy->anchors.insert(stateUnsigned(elements.at(key)));
                }
                for (const auto& prefab:policy->declaration.prefabs) if (prefab.image) {
                    auto definition=assetPublicDefinition(stable,verifiedManifest,{assetId,revision,prefab.id});
                    if (!definition || !definition->object.basic.image) throw E_INVALIDARG;
                    materializePublicDefinition(*definition,verifiedManifest);
                    policy->managedImagePaths.emplace(prefab.image->path,definition->object.basic.image->path);
                    if (const auto* current=policy->galleryDefaults->prefabImage(prefab.id,pathValue(prefab.image->path),
                        prefab.slotAppearance.has_value()))
                        policy->refreshedImagePaths.emplace(prefab.id,
                            asset_resource_paths::retainedImagePath(root,current->runtimeFile,current->sha256).wstring());
                }
                const auto authoredRecipes=assetAuthoredPrefabRecipes(stable,policy->declaration);
                if (verifiedManifest.contains(assetPublicDefinitionsKey))
                    for (const auto& record:verifiedManifest.at(assetPublicDefinitionsKey)) {
                        if (record.contains("sourceObjectId") && revisionField(record,"sourceRevision")==revision) {
                            const auto stableId=stateUnsigned(record.at("sourceObjectId"));
                            if (const auto recipe=authoredRecipes.find(stableId);recipe!=authoredRecipes.end())
                                policy->authoredPrefabs.emplace(record.at("prefabId").get<std::string>(),recipe->second->id);
                        }
                        AssetPublicDefinition definition{jsonObject(record.at("object"))};
                        if (!record.contains("sourceObjectId") && revisionField(record,"sourceRevision")==revision)
                            policy->menuPrefabDependencies.emplace(record.at("prefabId").get<std::string>(),
                                edit_mode::MenuPrefabDependencies{record.at("requiredObjects").get<std::vector<ObjectId>>(),
                                    definition.object.custom.item.has_value() || definition.object.custom.slot.has_value()});
                        auto copy=edit_mode::publicObjectCopy(definition.object);
                        if (definition.object.basic.image) {
                            materializePublicDefinition(definition,verifiedManifest);
                            if (copy && copy->defaultImage) copy->defaultImage->path=definition.object.basic.image->path;
                        }
                        retainPortableDefinition(record,definition.object);
                        if (!copy) continue;
                        policy->publicCopies.emplace(std::pair{revisionField(record,"sourceRevision"),
                            record.at("prefabId").get<std::string>()},std::move(*copy));
                    }
                if (const auto& slotId=policy->declaration.slotItemPrefabId;!slotId.empty()) {
                    const auto* definition=publicDefinitionRecord(verifiedManifest,{assetId,revision,slotId});
                    if (!definition || definition->contains("sourceObjectId") || !policy->publicCopies.contains({revision,slotId}))
                        throw E_INVALIDARG;
                    policy->slotItemPrefabId=slotId;
                }
                if (assetAuthoring) for (const auto& script:authoredScripts) if (script.contains("editMode")) {
                    policy->creationScript=script.at("id").get<std::string>();
                    const auto& declaration=script.at("editMode");
                    const auto prefabs=declaration.find("prefabs");
                    if (prefabs==declaration.end()) continue;
                    // Names can be edited in the draft. Creation still uses the verified recipe and resources.
                    for (const auto& draft:*prefabs) {
                        const auto verifiedPrefab=std::find_if(policy->declaration.prefabs.begin(),policy->declaration.prefabs.end(),
                            [&](const auto& prefab){return draft.at("id")==prefab.id;});
                        if (verifiedPrefab!=policy->declaration.prefabs.end())
                            verifiedPrefab->name=edit_mode::detail::parsePrefab(draft).name;
                    }
                }
                plan->editModePolicies.emplace(instanceId,std::move(policy));
            }
            if (verifiedManifest.contains(assetPublicDefinitionsKey)) for (const auto& definition:verifiedManifest.at(assetPublicDefinitionsKey)) {
                if (revisionField(definition,"sourceRevision")!=revision || !definition.contains("sourceObjectId")) continue;
                const auto stableId=stateUnsigned(definition.at("sourceObjectId"));
                auto& authored=verified->authoredDefinitions[stableId];
                // Retained aliases can share a stable source. Preserve the
                // package compiler's first declared authored definition.
                if (!authored.sourcePrefab.empty()) continue;
                authored.sourcePrefab=definition.at("prefabId").get<std::string>();
                const auto key=std::to_string(stableId);
                if (!elements.contains(key)) continue;
                const auto id=stateUnsigned(elements.at(key));
                if (!sceneObjects.contains(id) || storedEdits.objects.contains(id)) continue;
                plan->editModeSources.emplace(id,edit_mode::ObjectOrigin{instanceId,
                    {assetId,revision,authored.sourcePrefab}});
                plan->editWorkspaceMembers.insert(id);
            }
            verified->assetAuthoring=assetAuthoring;
            if (!declared && !assetAuthoring && verifiedManifest.contains(assetPublicDefinitionsKey))
                for (const auto& definition:verifiedManifest.at(assetPublicDefinitionsKey))
                    retainPortableDefinition(definition,jsonObject(definition.at("object")));
            std::map<ObjectId,const Json*> portableControls;
            const auto resolvedPolicy=plan->editModePolicies.find(instanceId);
            if (resolvedPolicy!=plan->editModePolicies.end()) {
                const auto& policy=*resolvedPolicy->second;
                for (const auto& [key,_]:policy.authoredPrefabs) {
                    const auto definition=verified->definitions.find({revision,key});
                    if (definition==verified->definitions.end() || !definition->second.authoredSource) throw E_INVALIDARG;
                    const auto stableId=*definition->second.authoredSource;
                    auto& authored=verified->authoredDefinitions.at(stableId);
                    if (!authored.controlsPrefab.empty()) continue;
                    authored.controlsPrefab=key;
                    const auto runtime=policy.runtimeObjects.find(stableId);
                    if (runtime!=policy.runtimeObjects.end() && !storedEdits.objects.contains(runtime->second))
                        portableControls.emplace(runtime->second,&definition->second.controls);
                }
            }
            const auto [first,last]=storedOrigins.equal_range(instanceId);
            for (auto it=first;it!=last;++it) {
                const auto [id,origin]=it->second;
                if (origin->source.assetId!=assetId) continue;
                const auto declaredOwner=declaredOwners.find(id);
                if (declaredOwner!=declaredOwners.end() && declaredOwner->second!=instanceId) continue;
                const auto definition=verified->definitions.find({origin->source.revision,origin->source.prefabId});
                if (definition==verified->definitions.end()) continue;
                const auto [owner,inserted]=plan->editModeOwners.emplace(id,instanceId);
                if (!inserted && owner->second!=instanceId) continue;
                plan->editModeSources.insert_or_assign(id,*origin);
                plan->editWorkspaceMembers.insert(id);
                if (definition->second.authoredSource && origin->source.revision==revision) {
                    const auto key=std::to_string(*definition->second.authoredSource);
                    if (elements.contains(key) && stateUnsigned(elements.at(key))==id &&
                        (resolvedPolicy==plan->editModePolicies.end() ||
                            !resolvedPolicy->second->authoredPrefabs.contains(origin->source.prefabId))) continue;
                }
                portableControls.insert_or_assign(id,&definition->second.controls);
            }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            if (assetAuthoring && revision==developmentContentRevision && info.at("instances").size()==1) {
                for (const auto& [stable,runtime]:elements.items()) {
                    const auto id=stateUnsigned(runtime);
                    const auto found=sceneObjects.find(id);
                    if (found==sceneObjects.end() || !directEditExposure(*found->second) ||
                        plan->editModeSources.contains(id) || asset_script::objectOwner(authoredWorkspace,id).empty()) continue;
                    const edit_mode::ObjectOrigin expected{instanceId,{assetId,revision,"object-"+std::to_string(stateUnsigned(Json(stable)))}};
                    if (const auto stored=storedEdits.objects.find(id);stored!=storedEdits.objects.end() && stored->second!=expected)
                        continue;
                    if (publicDefinitionRecord(verifiedManifest,expected.source)) continue;
                    plan->editModeSources.emplace(id,expected);
                    plan->studioDraftSources.insert(id);
                    plan->editWorkspaceMembers.insert(id);
                }
            }
#endif
            const auto templates=userEditCheckedComponentControls(asset_script::assetComponentControls(authoredScripts),false,&model["diagnostics"]);
            verified->componentTemplates=templates;
            Json targets={{"instanceId",instanceId},{"assetId",assetId},{"controls",controls},
                {"elements",instance.at("elements")},
                {"hash",instance.value("hash",std::string{})},{"devRevision",instance.value("devRevision",std::string{})},
                {"assetAuthoring",assetAuthoring},{"presetAuthoring",packAuthoring}};
            targets["componentTemplates"]=templates;
            for (const auto& control:controls) {
                const auto id=control.at("id").get<std::string>();
                try {
                    const auto authoredMapping=assetAuthoring?userEditStableMapping(control):Json{};
                    const auto& mapping=assetAuthoring?authoredMapping:instance;
                    auto shown=userEditResolvedControl(scene,mapping,
                        control,packAuthoring,!assetAuthoring,
                        resolvedPolicy==plan->editModePolicies.end()?nullptr:resolvedPolicy->second.get());
                    if (shown) {
                        auto viewIdentity=*shown; viewIdentity.erase("value");
                        targets["visible"].push_back(std::move(viewIdentity));
                        {
                            UserEditBinding binding;
                            binding.editable=!shown->value("disabled",false);
                            binding.reason=shown->value("reason",std::string{});
                            binding.instanceId=instanceId; binding.controlId=id;
                            binding.field=control.at("field").get<std::string>(); binding.declaration=control;
                            binding.assetAuthoring=assetAuthoring; binding.packAuthoring=packAuthoring;
                            if (control.at("target").contains("objectId")) {
                                binding.objectId=userEditObject(scene,mapping,control)->id;
                                if (binding.field=="slotPresentation.sourceEnabled") {
                                    const auto& destination=*sceneObjects.at(binding.objectId);
                                    const auto source=sceneObjects.find(*destination.custom.slotPresentation->sourceGroupId);
                                    binding.sourceCanEnable=source!=sceneObjects.end() && source->first!=binding.objectId &&
                                        source->second->custom.objectGroup && !destination.custom.objectGroup->cells.empty();
                                    if (binding.sourceCanEnable) for (const auto& [cell,child]:destination.custom.objectGroup->cells) {
                                        const auto mapped=source->second->custom.objectGroup->cells.find(cell);
                                        const auto output=sceneObjects.find(child);
                                        if (mapped==source->second->custom.objectGroup->cells.end() || output==sceneObjects.end() ||
                                            !output->second->custom.slot || !parents.contains(child) || parents.at(child)!=binding.objectId) {
                                            binding.sourceCanEnable=false; break;
                                        }
                                        const auto input=sceneObjects.find(mapped->second);
                                        if (input==sceneObjects.end() || !input->second->custom.slot ||
                                            !parents.contains(mapped->second) || parents.at(mapped->second)!=source->first) {
                                            binding.sourceCanEnable=false; break;
                                        }
                                    }
                                }
                            } else throw E_INVALIDARG;
                            targets["bindings"].push_back({{"controlId",id},{"objectId",binding.objectId},
                                {"sourceCanEnable",binding.sourceCanEnable}});
                            const auto key=std::make_pair(instanceId,id);
                            plan->editorBindings.emplace(key,binding);
                            if (binding.editable) {
                                plan->objectControls[{binding.objectId,binding.field}].push_back(key);
                                plan->controls.emplace(key,std::move(binding));
                            }
                        }
                        section["controls"].push_back(std::move(*shown));
                    }
                } catch (...) {
                    userEditWarning(&model["diagnostics"],"USER_EDIT_CONTROL_SKIPPED",instanceId,id,
                        "이 공개 옵션을 표시할 수 없어 건너뛰었습니다.");
                }
            }
            for (const auto& control:componentBindings) if (control.value("componentTemplate",false)) {
                const auto id=control.at("id").get<std::string>();
                try {
                    const auto authoredMapping=assetAuthoring?userEditStableMapping(control):Json{};
                    const auto& mapping=assetAuthoring?authoredMapping:instance;
                    auto shown=appendEditorBinding(*plan,scene,instance,mapping,control,assetAuthoring,packAuthoring);
                    if (!shown) continue;
                    targets["componentVisible"].push_back(std::move(*shown));
                    targets["componentBindings"].push_back({{"controlId",id},{"objectId",userEditObject(scene,mapping,control)->id}});
                } catch (...) {
                    userEditWarning(&model["diagnostics"],"USER_EDIT_COMPONENT_CONTROL_SKIPPED",instanceId,id,
                        "이 컴포넌트 공개 옵션을 표시할 수 없어 건너뛰었습니다.");
                }
            }
            for (const auto& [id,definitions]:portableControls)
                appendPortableEditorBindings(*plan,scene,instance,id,*definitions,assetAuthoring,&targets,&model["diagnostics"]);
            auto& visible=section["controls"];
            std::sort(visible.begin(),visible.end(),[](const Json& left,const Json& right) {
                return std::tuple(left.value("group",std::string{}),left.value("order",0),left.at("id").get<std::string>())<
                    std::tuple(right.value("group",std::string{}),right.value("order",0),right.at("id").get<std::string>());
            });
            auto& editorComponents=plan->editorComponentsByInstance[instanceId];
            for (const auto& control:templates)
                editorComponents.insert(control.at("component").get_ref<const std::string&>());
            if (assetAuthoring) {
                plan->editorAuthoringInstance=instanceId;
                // The current draft may change without changing the installed pin.
                if (!verified->prefabEditorLayouts.is_null())
                    targets["editorLayoutsHash"]=textHash(verified->prefabEditorLayouts.dump());
            }
            identity["instances"].push_back(std::move(targets));
            plan->verifiedInstances.emplace(instanceId,std::move(verified));
        } catch (...) {
            userEditWarning(&model["diagnostics"],"USER_EDIT_INSTANCE_SKIPPED",instanceId,{},
                "이 에셋 인스턴스의 공개 옵션을 읽지 못해 건너뛰었습니다.");
        }
        model["instances"].push_back(std::move(section));
    }
    identity["editWorkspaceMembers"]=plan->editWorkspaceMembers;
    if (!plan->studioDraftSources.empty()) identity["studioDraftSources"]=plan->studioDraftSources;
    plan->token=textHash(identity.dump());
    return plan;
}

nlohmann::json LibraryManager::canonicalUserControls(const ProbeState& scene,const nlohmann::json& controls) {
    return userEditCheckedControls(controls,scene,true);
}
nlohmann::json LibraryManager::canonicalComponentControls(const nlohmann::json& controls) {
    return userEditCheckedComponentControls(controls,true);
}

nlohmann::json LibraryManager::userEditModel(const ProbeState& scene) const {
    return impl_->userEditModel(scene);
}

nlohmann::json LibraryManager::Impl::hudSettingsLayout(const ProbeState& scene,nlohmann::json* activePack) {
    if (activePack) *activePack=nullptr;
    try {
        if (scene.libraryMetadata.empty()) return nullptr;
        const auto metadata=Json::parse(scene.libraryMetadata);
        if (!metadata.is_object() || !metadata.contains("presetBinding")) return nullptr;
        const auto& binding=metadata.at("presetBinding");
        if (!binding.is_object() || binding.size()!=4u+unsigned(binding.contains("name"))+unsigned(binding.contains("settings")) ||
            !binding.contains("id") || !binding.contains("devRevision") || !binding.contains("hash") ||
            !binding.contains("members") || !binding.at("members").is_array() ||
            binding.at("members").size()>stateLimits::objects) return nullptr;
        const auto id=binding.at("id").get<std::string>();
        const auto devRevision=binding.at("devRevision").get<std::string>();
        const auto hash=binding.at("hash").get<std::string>();
        if (!asset_script::safeId(id) || devRevision.rfind("r1.dev.",0)!=0 || !isPrefabDigest(hash)) return nullptr;
        const auto revision=revisionField(Json{{"revision",devRevision.substr(7)}},"revision");
        if (devRevision!="r1.dev."+std::to_string(revision)) return nullptr;
        const auto& members=binding.at("members");
        std::set<std::string> instanceIds;
        for (const auto& member:members) {
            if (!member.is_object() || member.size()!=2 || !member.contains("instanceId") || !member.contains("assetId"))
                return nullptr;
            const auto instanceId=member.at("instanceId").get<std::string>(),assetId=member.at("assetId").get<std::string>();
            if (!safeId(instanceId) || !safeId(assetId) || !instanceIds.insert(instanceId).second) return nullptr;
        }
        const auto name=binding.value("name",id);
        if (name.empty() || name.size()>1024 || !validTextString(wide(name))) return nullptr;
        if (binding.contains("settings")) validateHudSettings(binding.at("settings"));
        if (activePack) *activePack={{"presetId",id},{"presetName",name},
            {"devRevision",devRevision},{"hash",hash},{"sceneId",scene.sceneId},{"members",members}};
        if (!binding.contains("settings")) return nullptr;
        return Json{{"presetId",id},{"presetName",name},{"hash",hash},
            {"members",members},{"tabs",binding.at("settings").at("tabs")}};
    } catch (...) { return nullptr; }
}

nlohmann::json LibraryManager::hudSettingsLayout(const ProbeState& scene,nlohmann::json* activePack) const {
    return impl_->hudSettingsLayout(scene,activePack);
}

std::shared_ptr<const UserEditBindingPlan> LibraryManager::compileUserEditBindings(const ProbeState& scene,
    const nlohmann::json* verifiedActivePack,const PlacementPackages* placementPackages) const {
    return impl_->compileUserEditBindings(scene,verifiedActivePack,placementPackages);
}

#include "native/domains/editor/user_edit_binding_projection.inl"

namespace {
const edit_mode::InstancePolicy* userEditBindingSpecialPolicy(const UserEditBindingPlan* plan,
    const UserEditBinding& binding,const SceneSnapshot& snapshot) {
    if (!plan || plan->sceneId!=snapshot.header().sceneId || binding.field!="click.target") return nullptr;
    const auto owner=plan->editModeOwners.find(binding.objectId);
    const auto policy=plan->editModePolicies.find(binding.instanceId);
    if (owner==plan->editModeOwners.end() || owner->second!=binding.instanceId ||
        policy==plan->editModePolicies.end() || !snapshot.instanceDefinition(binding.instanceId)) return nullptr;
    return policy->second.get();
}

bool userEditSnapshotSpecialTarget(const UserEditBindingPlan* plan,const SceneSnapshot& snapshot,
    std::string_view instanceId,ObjectId stableId,ObjectId runtimeId) {
    const auto* instance=snapshot.instanceDefinition(instanceId);
    if (!plan || !instance || !snapshot.object(runtimeId)) return false;
    const auto owner=plan->editModeOwners.find(runtimeId);
    if (owner==plan->editModeOwners.end() || owner->second!=instanceId) return false;
    const auto& elements=instance->at("elements");
    const auto entry=elements.find(std::to_string(stableId));
    return entry!=elements.end() && stateUnsigned(*entry)==runtimeId;
}

std::optional<LaunchAction> userEditSnapshotLegacyMore(const UserEditBindingPlan* plan,const UserEditBinding& binding,
    const SceneSnapshot& snapshot,const LaunchAction& stored) {
    if (!isObjectAction(stored) || !plan || !plan->verifiedInstances.contains(binding.instanceId)) return {};
    return detail_scene::importLegacyMoreLaunch(userEditBindingSpecialPolicy(plan,binding,snapshot),
        detail_scene::readRegistry(snapshot),[&](ObjectId stable,ObjectId runtime) {
            return userEditSnapshotSpecialTarget(plan,snapshot,binding.instanceId,stable,runtime);
        },[&](ObjectId id) { return snapshot.object(id); },&stored);
}
}

nlohmann::json userEditBindingValue(const UserEditBinding& binding,const SceneSnapshot& snapshot,
    const UserEditBindingPlan* plan) {
    const auto* object=snapshot.object(binding.objectId);
    if (!object) throw E_INVALIDARG;
    if (binding.declaration.value("componentTemplate",false) && object->custom.item && !object->basic.image) {
        if (binding.field=="image.path") return "";
        if (binding.field=="image.offsetX" || binding.field=="image.offsetY") return 0.0;
        if (binding.field=="image.scale") return 1.0;
    }
    if (binding.field=="click.target") {
        if (!object->basic.clickAction) {
            if (binding.declaration.value("componentTemplate",false)) return nullptr;
            throw E_INVALIDARG;
        }
        if (const auto legacy=userEditSnapshotLegacyMore(plan,binding,snapshot,*object->basic.clickAction))
            return detail_scene::launchValue(legacy->path);
        return userEditLaunchValue(*object->basic.clickAction,userEditBindingSpecialPolicy(plan,binding,snapshot),
            [&](ObjectId stableId,ObjectId runtimeId) {
                return userEditSnapshotSpecialTarget(plan,snapshot,binding.instanceId,stableId,runtimeId);
            });
    }
    if (binding.field=="image.offsetX" || binding.field=="image.offsetY" || binding.field=="image.scale") {
        if (!object->basic.image) throw E_INVALIDARG;
        const auto visual=imageVisualFor(snapshot.imageVisuals(),object->basic.image->path);
        if (binding.field=="image.offsetX") return visual.offsetX;
        if (binding.field=="image.offsetY") return visual.offsetY;
        return visual.scale;
    }
    return userEditObjectValue(*object,binding.field);
}

namespace {
const UserEditVerifiedInstance* objectEditorVerifiedInstance(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    std::string_view instanceId) {
    const auto verified=plan.verifiedInstances.find(std::string(instanceId));
    const auto* instance=snapshot.instanceDefinition(instanceId);
    if (!instance || verified==plan.verifiedInstances.end() || !verified->second || plan.sceneId!=snapshot.header().sceneId ||
        instance->at("assetId")!=verified->second->assetId || instance->at("hash")!=verified->second->packageHash ||
        revisionField(*instance,"revision")!=verified->second->revision) return nullptr;
    return verified->second.get();
}

struct ObjectEditorResetDefinition {
    const UserEditPortableDefinition* definition{};
    const edit_mode::PrefabDefinition* recipe{};
};

ObjectEditorResetDefinition findObjectEditorResetDefinition(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,ObjectId id) {
    const auto owner=plan.editModeOwners.find(id);
    const auto provenance=plan.editModeSources.find(id);
    if (owner==plan.editModeOwners.end() || provenance==plan.editModeSources.end() ||
        provenance->second.instanceId!=owner->second || !snapshot.object(id)) return {};
    const auto explicitOrigin=snapshot.editModeEdits().objects.find(id);
    if (explicitOrigin!=snapshot.editModeEdits().objects.end() && explicitOrigin->second!=provenance->second) return {};
    const auto* verified=objectEditorVerifiedInstance(plan,snapshot,owner->second);
    const auto& source=provenance->second.source;
    if (!verified || source.assetId!=verified->assetId) return {};

    const auto policy=plan.editModePolicies.find(owner->second);
    if (policy!=plan.editModePolicies.end() && policy->second && source.revision==verified->revision) {
        const auto& catalog=*policy->second;
        const auto& prefabs=catalog.declaration.prefabs;
        const auto recipe=std::ranges::find(prefabs,catalog.prefabFor(source.prefabId),&edit_mode::PrefabDefinition::id);
        if (recipe!=prefabs.end()) {
            const auto definition=verified->definitions.find({verified->revision,recipe->id});
            if (definition==verified->definitions.end() || definition->second.authoredSource) return {};
            return {&definition->second,&*recipe};
        }
    }

    const auto definition=verified->definitions.find({source.revision,source.prefabId});
    if (definition==verified->definitions.end()) return {};
    return {&definition->second};
}
}

std::optional<ObjectEditorRefreshedImageDefault> objectEditorRefreshedImageDefault(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,std::string_view instanceId,ObjectId id,const SavedImage& exactImage) {
    if (!plan.installedDevelopmentHeads.contains(std::string(instanceId)) || exactImage.path.empty()) return {};
    const auto* verified=objectEditorVerifiedInstance(plan,snapshot,instanceId);
    const auto* object=snapshot.object(id);
    if (!object || !verified || !verified->galleryDefaults || verified->developmentGalleryProfileRoot.empty()) return {};
    const auto& gallery=*verified->galleryDefaults;
    const auto source=plan.editModeSources.find(id);
    if (source!=plan.editModeSources.end() && (source->second.instanceId!=instanceId ||
        source->second.source.assetId!=verified->assetId || source->second.source.revision!=verified->revision)) return {};
    const auto* instance=snapshot.instanceDefinition(instanceId);
    const auto& elements=instance->at("elements");
    const auto exactName=pathText(Path(exactImage.path).filename());
    const asset_gallery::Image* current=nullptr;
    auto slice=exactImage.nineSlice;
    for (const auto& [stable,runtime]:elements.items()) if (stateUnsigned(runtime)==id) {
        const auto linked=gallery.linkedObjectImages.find(stateUnsigned(Json(stable)));
        if (linked!=gallery.linkedObjectImages.end() && linked->second.runtimeFile==exactName)
            current=gallery.byId(linked->second.imageId);
        break;
    }
    if (!current) {
        const auto owner=plan.editModeOwners.find(id);
        if (owner==plan.editModeOwners.end() || owner->second!=instanceId) return {};
        const Path exactPath(exactImage.path);
        const auto recipe=findObjectEditorResetDefinition(plan,snapshot,id).recipe;
        if (recipe && recipe->image && pathValue(recipe->image->path).filename()==exactPath.filename()) {
            current=gallery.prefabImage(recipe->id,exactPath,recipe->slotAppearance.has_value());
            if (current && current->nineSlice) slice=*current->nineSlice;
        }
        if (!current && object->custom.slot)
            if (const auto* retained=gallery.retainedSlotSkin(exactPath)) {
                current=gallery.byId(retained->imageId);
                if (current && current->nineSlice && exactImage.nineSlice==retained->nineSlice)
                    slice=*current->nineSlice;
            }
    }
    if (!current || current->runtimeFile==exactName) return {};
    return ObjectEditorRefreshedImageDefault{
        asset_resource_paths::retainedImagePath(verified->developmentGalleryProfileRoot,current->runtimeFile,current->sha256).wstring(),
        verified->assetId,gallery_profile::qualify(verified->assetId,current->id),slice};
}

bool objectEditorHasPrefabResetDefaults(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,ObjectId id) {
    return findObjectEditorResetDefinition(plan,snapshot,id).definition;
}

std::pair<double,double> objectEditorDefaultSize(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,ObjectId id) {
    if (const auto* definition=findObjectEditorResetDefinition(plan,snapshot,id).definition)
        return definition->resetDefaults.size;
    return {Object{}.width,Object{}.height};
}

std::optional<ObjectEditorResetDefaults> objectEditorPrefabResetDefaults(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,ObjectId id,bool english) {
    const auto [definition,recipe]=findObjectEditorResetDefinition(plan,snapshot,id);
    if (!definition) return {};
    auto defaults=definition->resetDefaults;
    if (recipe) {
        defaults.fields["name"]=narrow(recipe->name.text(english));
        if (recipe->itemName) defaults.fields["item.name"]=narrow(recipe->itemName->text(english));
    }
    return defaults;
}

nlohmann::json objectEditorCommonResetValue(const SavedObject& object,std::string_view field) {
    const auto name=std::string(field);
    const auto* specification=userEditField(name);
    if (!specification || edit_mode::detail::sharedImageField(name) || name=="click.target") return {};
    if (name=="image.path" && object.custom.item && !object.basic.image) return "";
    static const auto defaults=[] {
        SavedObject value;
        value.basic.image.emplace().animationSpeed=Playback{}.speed;
        value.basic.text.emplace();
        value.basic.rectangle.emplace();
        value.basic.outline.emplace();
        value.basic.clickAction.emplace();
        value.basic.hoverFeedback.emplace();
        value.custom.item.emplace();
        value.custom.clockText.emplace();
        value.custom.slotPresentation.emplace();
        value.custom.indicatorBar.emplace();
        return value;
    }();
    try {
        // Establish that the same typed field still belongs to the current object.
        (void)userEditObjectValue(object,name);
        return userEditObjectValue(defaults,name);
    } catch (HRESULT code) {
        if (code!=E_INVALIDARG) throw;
        return {};
    }
}

std::optional<double> objectEditorAuthoredBorderDensity(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,ObjectId id) {
    const auto owner=plan.editModeOwners.find(id);
    if (owner==plan.editModeOwners.end() || !objectEditorVerifiedInstance(plan,snapshot,owner->second)) return {};
    if (!snapshot.editModeEdits().objects.contains(id)) {
        const auto& instance=*snapshot.instanceDefinition(owner->second);
        for (const auto& [stable,runtime]:instance.at("elements").items()) {
            if (stateUnsigned(runtime)!=id) continue;
            const auto stableId=stateUnsigned(Json(stable));
            const auto& objects=instance.at("baseline").at("objects");
            const auto found=std::ranges::find_if(objects,[stableId](const Json& object) {
                return stateUnsigned(object.at("id"))==stableId;
            });
            if (found==objects.end()) break;
            const auto image=jsonObject(*found).basic.image;
            return image && image->nineSlice.enabled?std::optional(image->nineSlice.borderDensity):std::nullopt;
        }
    }
    const auto* definition=findObjectEditorResetDefinition(plan,snapshot,id).definition;
    return definition?definition->resetDefaults.borderDensity:std::nullopt;
}

std::optional<ImageVisualTransform> objectEditorAuthoredImageVisual(const UserEditBindingPlan& plan,
    const SceneSnapshot& snapshot,std::string_view instanceId,std::wstring_view imageKey) {
    if (!objectEditorVerifiedInstance(plan,snapshot,instanceId)) return {};
    const auto& baseline=snapshot.instanceDefinition(instanceId)->at("baseline");
    const auto imageVisuals=baseline.find("imageVisuals");
    if (imageVisuals==baseline.end()) return {};
    const auto value=imageVisuals->find(narrow(std::wstring(imageKey)));
    if (value==imageVisuals->end()) return {};
    const ImageVisualTransform visual{value->at("offsetX").get<double>(),value->at("offsetY").get<double>(),
        value->at("scale").get<double>()};
    return visual.valid()?std::optional(visual):std::nullopt;
}

void edit_mode::applyPublicObjectField(SavedObject& object,std::string_view field,const Json& value) {
    if (!edit_mode::detail::scalarField(field) || edit_mode::detail::sharedImageField(field)) throw E_INVALIDARG;
    UserEditBinding binding;
    binding.field=field;
    binding.declaration=Json::object();
    userEditPatchObject(object,binding,value,{},true);
}

namespace {
enum class UserEditValueIntent { Edit,AssetDefault,PrefabDefault };

UserEditPatch evaluateUserEditBindingValue(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    std::string_view instanceId,std::string_view controlId,const Json& input,bool allowComponentTemplate,
    UserEditValueIntent intent) {
    UserEditPatch patch;
    try {
        if (plan.sceneId!=snapshot.header().sceneId) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto found=plan.controls.find({std::string(instanceId),std::string(controlId)});
        if (found==plan.controls.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const auto& binding=found->second;
        if (!binding.editable || (binding.declaration.value("componentTemplate",false) && !allowComponentTemplate))
            throw E_ACCESSDENIED;
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
        if (binding.assetAuthoring || binding.packAuthoring) throw E_ACCESSDENIED;
#endif
        const auto* definition=snapshot.instanceDefinition(instanceId);
        if (!definition) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (intent==UserEditValueIntent::Edit && binding.field=="click.target" && userEditIsSpecialLaunch(input))
            throw E_ACCESSDENIED;
        patch.instanceId=std::string(instanceId);
        const bool clearLaunch=intent!=UserEditValueIntent::Edit && ((binding.field=="click.target" && input.is_null()) ||
            (binding.field=="click.path" && input==""));
        patch.value=clearLaunch?input:userEditCanonicalValue(binding.declaration,input);
        const auto previous=userEditBindingValue(binding,snapshot,&plan);
        const std::vector<std::pair<std::string,std::string>>* dependentControls=nullptr;
        if (binding.field=="image.offsetX" || binding.field=="image.offsetY" || binding.field=="image.scale") {
            const auto* object=snapshot.object(binding.objectId);
            if (!object || !object->basic.image || object->basic.image->path.empty()) throw E_INVALIDARG;
            const auto key=imageVisualIdentity(object->basic.image->path);
            if (previous!=patch.value) {
                patch.imageVisuals=snapshot.imageVisuals();
                auto visual=imageVisualFor(*patch.imageVisuals,object->basic.image->path);
                if (binding.field=="image.offsetX") visual.offsetX=patch.value.get<double>();
                else if (binding.field=="image.offsetY") visual.offsetY=patch.value.get<double>();
                else visual.scale=patch.value.get<double>();
                if (!visual.valid()) throw E_INVALIDARG;
                if (visual.isDefault()) patch.imageVisuals->erase(key);
                else (*patch.imageVisuals)[key]=visual;
            }
            for (const auto& [target,controls]:plan.objectControls) if (target.second==binding.field) {
                const auto* consumer=snapshot.object(target.first);
                if (!consumer || !consumer->basic.image || imageVisualIdentity(consumer->basic.image->path)!=key) continue;
                for (const auto& control:controls) patch.values.push_back({control.first,control.second,patch.value});
            }
        } else {
            if (const auto controls=plan.objectControls.find({binding.objectId,binding.field});controls!=plan.objectControls.end())
                dependentControls=&controls->second;
            const auto* object=snapshot.object(binding.objectId);
            if (!object) throw E_INVALIDARG;
            std::optional<LaunchAction> clickTarget;
            if (clearLaunch) clickTarget.emplace();
            else if (binding.field=="click.target") {
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                if (intent!=UserEditValueIntent::AssetDefault && binding.packAuthoring && !userEditIsPortableLaunch(patch.value))
                    throw E_ACCESSDENIED;
#endif
                clickTarget=userEditLaunchAction(patch.value,userEditBindingSpecialPolicy(&plan,binding,snapshot),
                    [&](ObjectId stableId,ObjectId runtimeId) {
                        return userEditSnapshotSpecialTarget(&plan,snapshot,binding.instanceId,stableId,runtimeId);
                    });
                if (clickTarget->type==LaunchType::DetailScene &&
                    !detail_scene::findContent(detail_scene::readRegistry(snapshot),snapshot,clickTarget->path))
                    throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }
            const bool migratedLaunch=clickTarget && clickTarget->type==LaunchType::DetailScene &&
                object->basic.clickAction && isObjectAction(*object->basic.clickAction);
            if (previous!=patch.value || migratedLaunch || (clearLaunch && object->basic.clickAction &&
                !userEditUnsetLaunchTarget(*object->basic.clickAction))) {
                auto replacement=*object;
                const auto centre=binding.field=="scale"?
                    userEditScaleCentre(binding.objectId,snapshot.header().links,
                        [&](ObjectId id){return snapshot.object(id);}):Point{};
                if (clickTarget) userEditAssignLaunch(replacement,std::move(*clickTarget));
                else userEditPatchObject(replacement,binding,patch.value,centre);
                patch.requiresImagePreparation=binding.field=="image.path";
                patch.requiresTextPreparation=binding.field.starts_with("text.");
                patch.objects.push_back(std::move(replacement));
            }
        }
        const auto* currentOptions=snapshot.instanceOptions(instanceId);
        patch.instance=currentOptions?*currentOptions:Json::object();
        const auto id=std::string(controlId);
        if (intent==UserEditValueIntent::AssetDefault) {
            if (patch.instance.contains("userOverrides")) patch.instance["userOverrides"].erase(id);
            if (patch.instance.contains("controlOverrides") && patch.instance["controlOverrides"].contains(id)) {
                auto& override=patch.instance["controlOverrides"][id];
                override.erase("defaultValue");
                if (override.empty()) patch.instance["controlOverrides"].erase(id);
            }
        } else if (intent==UserEditValueIntent::Edit || !patch.objects.empty()) {
            // A prefab default can differ from the asset placement's initial value.
            // Persist it through the regular field path so reopening cannot restore that initial value.
            if (asset_common::ownsField(binding.field)) {
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                if (binding.assetAuthoring) {
                    const auto metadata=snapshot.libraryMetadata();
                    ProbeState source;source.libraryMetadata=metadata;
                    asset_common::excludeFields(source,{{binding.objectId,binding.field}});
                    if (source.libraryMetadata!=metadata) patch.libraryMetadata=std::move(source.libraryMetadata);
                } else
#endif
                {
                    asset_common::excludeInstanceField(patch.instance,*definition,binding.objectId,binding.field);
                }
            }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            if (binding.packAuthoring) {
                if (binding.declaration.at("kind")=="imageFile" || binding.declaration.at("kind")=="launchTargetFile" ||
                    (binding.declaration.at("kind")=="launchTarget" && !userEditIsPortableLaunch(patch.value))) throw E_INVALIDARG;
                patch.instance["controlOverrides"][id]["defaultValue"]=patch.value;
                if (patch.instance.contains("userOverrides")) patch.instance["userOverrides"].erase(id);
            } else if (binding.assetAuthoring) {
                if (patch.instance.contains("userOverrides")) patch.instance["userOverrides"].erase(id);
                if (patch.instance.contains("controlOverrides") && patch.instance.at("controlOverrides").contains(id))
                    patch.instance["controlOverrides"][id].erase("defaultValue");
            } else
#endif
                patch.instance["userOverrides"][id]=patch.value;
        }
        patch.changesInstance=currentOptions?patch.instance!=*currentOptions:!patch.instance.empty();
        if (dependentControls) for (const auto& key:*dependentControls)
            patch.values.push_back({key.first,key.second,patch.value});
        if (patch.values.empty()) patch.values.push_back({std::string(instanceId),std::string(controlId),patch.value});
        return patch;
    } catch (HRESULT code) { patch.code=code; }
    catch (...) { patch.code=E_INVALIDARG; }
    patch.message=L"이 값은 공개 옵션에 적용할 수 없습니다.";
    patch.objects.clear(); patch.imageVisuals.reset(); patch.libraryMetadata.reset(); patch.instance=Json();
    patch.changesInstance=false; patch.values.clear();
    return patch;
}
}

UserEditPatch evaluateUserEditBinding(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    std::string_view instanceId,std::string_view controlId,const Json& value,bool allowComponentTemplate) {
    return evaluateUserEditBindingValue(plan,snapshot,instanceId,controlId,value,allowComponentTemplate,UserEditValueIntent::Edit);
}

UserEditPatch evaluateObjectEditorResetBinding(const UserEditBindingPlan& plan,const SceneSnapshot& snapshot,
    const UserEditBinding& binding,const Json& value,const std::optional<LaunchAction>& launch,bool keepPrefabValue) {
    auto input=value;
    if (binding.field=="click.target" && launch) {
        auto action=*launch;
        const auto* policy=userEditBindingSpecialPolicy(&plan,binding,snapshot);
        const auto exists=[&](ObjectId stableId,ObjectId runtimeId) {
            return userEditSnapshotSpecialTarget(&plan,snapshot,binding.instanceId,stableId,runtimeId);
        };
        try {
            if (isObjectAction(action)) {
                auto target=parseObjectAction(action.path);
                if (!policy || !target) throw E_ACCESSDENIED;
                const auto runtime=policy->runtimeObjects.find(target->id);
                if (runtime==policy->runtimeObjects.end() || !exists(target->id,runtime->second)) throw E_ACCESSDENIED;
                target->id=runtime->second;
                action=makeObjectAction(*target);
                input=userEditLaunchValue(action,policy,exists);
                if (input.is_null()) throw E_ACCESSDENIED;
            } else input=userEditLaunchValue(action,policy,exists);
        } catch (HRESULT code) {
            UserEditPatch rejected;
            rejected.code=code;
            return rejected;
        }
    }
    const auto intent=keepPrefabValue?UserEditValueIntent::PrefabDefault:UserEditValueIntent::AssetDefault;
    return evaluateUserEditBindingValue(plan,snapshot,binding.instanceId,binding.controlId,input,true,intent);
}

bool UserEditBindingPlan::usesSlotEditor(ObjectId id) const {
    const auto origin=editModeSources.find(id);
    if (origin==editModeSources.end()) return false;
    const auto policy=editModePolicies.find(origin->second.instanceId);
    if (policy==editModePolicies.end() || !policy->second) return false;
    const auto& instance=*policy->second;
    const auto& source=origin->second.source;
    if (instance.assetId!=source.assetId || instance.revision!=source.revision) return false;
    return std::ranges::any_of(instance.declaration.prefabs,[&](const auto& prefab) {
        return prefab.id==instance.prefabFor(source.prefabId) && prefab.editAttachedItemThroughSlot;
    });
}

#include "native/domains/editor/object_editor_bindings.inl"

LibraryResult LibraryManager::execute(const Json& command,const ProbeState& current,const std::vector<ObjectId>& selection,
    const content::StagedPublicPackage* publishedAsset,const Path& sceneFile,PlacementPackages* placementPackages) {
    const auto before=impl_->catalog;
    const auto record=[&](LibraryResult result) -> LibraryResult {
        try {
            const auto action=stringField(command,"action"),request=stringField(command,"requestId");
            Json fields={{"requestId",request},{"action",action},{"stage","library_execute"},
                {"sceneId",current.sceneId},{"generation",current.generation},
                {"hresult",static_cast<std::int32_t>(result.code)},{"status",result.status},
                {"sceneCandidate",result.scene.has_value()}};
            if (command.contains("id") && command["id"].is_string()) fields["targetId"]=command["id"];
            if ((action=="asset.importImage" || action=="asset.importLocal" || action=="preset.importLocal") &&
                command.contains("path") && command["path"].is_string()) fields["path"]=command["path"];
            if (FAILED(result.code)) fields["errorCode"]=result.errorCode.empty()?
                fallbackLibraryErrorCode(result.code):result.errorCode;
            unsigned warningCount{};
            std::set<std::string> warningCodes;
            std::set<std::string> diagnosticKinds,diagnosticAssetIds,diagnosticFieldPaths;
            if (result.diagnostics.is_array()) for (const auto& entry:result.diagnostics) {
                if (!entry.is_object()) continue;
                const auto kind=entry.value("kind",std::string{});
                if (kind.size()<=96 && safeId(kind)) diagnosticKinds.insert(kind);
                if (const auto asset=entry.find("assetId");asset!=entry.end() && asset->is_string()) {
                    const auto value=asset->get<std::string>();
                    if (value.size()<=96 && safeId(value)) diagnosticAssetIds.insert(value);
                }
                if (const auto paths=entry.find("fieldPaths");paths!=entry.end() && paths->is_array())
                    for (const auto& path:*paths) if (path.is_string() && path.get_ref<const std::string&>().size()<=192)
                        diagnosticFieldPaths.insert(path.get<std::string>());
                if (kind=="preset-asset-changes" && entry.contains("changes") && entry.at("changes").is_array())
                    for (const auto& change:entry.at("changes")) if (change.is_object()) {
                        if (const auto asset=change.find("assetId");asset!=change.end() && asset->is_string()) {
                            const auto value=asset->get<std::string>();
                            if (value.size()<=96 && safeId(value)) diagnosticAssetIds.insert(value);
                        }
                        if (const auto paths=change.find("fieldPaths");paths!=change.end() && paths->is_array())
                            for (const auto& path:*paths) if (path.is_string() && path.get_ref<const std::string&>().size()<=192)
                                diagnosticFieldPaths.insert(path.get<std::string>());
                    }
                if (entry.value("kind",std::string{})=="preset-plan") {
                    for (const auto* key:{"applicableInstances","skippedInstances","recoveredOverrides","planToken"})
                        if (entry.contains(key)) fields[key]=entry[key];
                } else if (entry.value("kind",std::string{})=="safe-skip") {
                    ++warningCount;
                    if (entry.contains("warningCode") && entry["warningCode"].is_string())
                        warningCodes.insert(entry["warningCode"].get<std::string>());
                }
            }
            if (!diagnosticKinds.empty()) fields["diagnosticKinds"]=diagnosticKinds;
            if (!diagnosticAssetIds.empty()) fields["diagnosticAssetIds"]=diagnosticAssetIds;
            if (!diagnosticFieldPaths.empty()) fields["diagnosticFieldPaths"]=diagnosticFieldPaths;
            if (warningCount) {
                fields["warningCount"]=warningCount;
                Json codes=Json::array(); for (const auto& code:warningCodes) codes.push_back(code);
                fields["warningCodes"]=std::move(codes);
            }
            if (result.conflicts.is_array() && !result.conflicts.empty()) {
                std::set<std::string> kinds;
                std::set<ObjectId> stableIds;
                std::set<std::string> fieldPaths;
                unsigned inspected=0;
                for (const auto& entry:result.conflicts) {
                    if (++inspected>64) break;
                    if (!entry.is_object()) continue;
                    const auto kind=entry.find("kind");
                    if (kind!=entry.end() && kind->is_string()) {
                        const auto text=kind->get<std::string>();
                        if (text.size()<=96 && safeId(text)) kinds.insert(text);
                    }
                    const auto id=entry.find("stableId");
                    if (id!=entry.end() && (id->is_number_unsigned() ||
                        (id->is_number_integer() && id->get<std::int64_t>()>=0))) stableIds.insert(stateUnsigned(*id));
                    if (const auto paths=entry.find("fieldPaths");paths!=entry.end() && paths->is_array())
                        for (const auto& path:*paths) if (path.is_string() && path.get_ref<const std::string&>().size()<=192)
                            fieldPaths.insert(path.get<std::string>());
                }
                fields["conflictKinds"]=kinds;
                fields["conflictStableIds"]=stableIds;
                fields["conflictFieldPaths"]=fieldPaths;
            }
            HUD_LOG_EVENT(FAILED(result.code)?LogLevel::Error:warningCount?LogLevel::Warn:LogLevel::Info,
                "library","execute_terminal",fields);
        } catch (...) {}
        return result;
    };
    try { HUD_LOG_EVENT(LogLevel::Info,"library","execute_started",
        {{"requestId",stringField(command,"requestId")},{"action",stringField(command,"action")}}); } catch (...) {}
    try {
        const auto action=stringField(command,"action");
        const bool installingPublishedPackage=isPublishedPackageInstallAction(action);
        const bool planningPublishedPreset=action=="preset.planStagedDependencies";
        if ((installingPublishedPackage || planningPublishedPreset)!=static_cast<bool>(publishedAsset)) throw E_INVALIDARG;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (installingPublishedPackage || planningPublishedPreset) throw E_NOTIMPL;
#else
        if (planningPublishedPreset) {
            if (publishedAsset->kind()!=content::ArtifactKind::Preset) throw E_INVALIDARG;
            impl_->requirePublishedPresetDependencies(Json{{"publicDependencies",publishedPresetDependencies(*publishedAsset)}});
            return record({S_OK});
        }
#endif
        const bool assetUpdatePlan=action=="asset.planUpdateAll";
        const bool assetUpdateApply=action=="asset.updateAll";
        const bool permanentDeletePlan=action==planPermanentAssetDeleteAction;
        const bool permanentDeleteApply=action==permanentAssetDeleteAction;
        if ((assetUpdatePlan || assetUpdateApply) &&
            (!command.contains("sceneId") || !command.contains("expectedGeneration") ||
            (assetUpdateApply && !isPrefabDigest(stringField(command,"planToken"))))) throw E_INVALIDARG;
        if (command.contains("expectedGeneration") && stateUnsigned(command.at("expectedGeneration"))!=current.generation)
            return record({HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"장면이 변경되었습니다. 현재 상태에서 다시 요청하세요.",{},Json::array(),Json::array({{{"kind","stale-generation"},{"actualGeneration",current.generation}}}),"stale"});
        if (command.contains("sceneId") && command.at("sceneId").get<std::string>()!=current.sceneId)
            return record({HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"요청의 대상 장면이 현재 장면과 다릅니다.",{},Json::array(),Json::array({{{"kind","scene-mismatch"}}}),"stale"});
        const auto readOnly=permanentDeletePlan || action=="preset.planApply" || action=="preset.planExport" ||
            action=="preset.exportLocal" || action=="preset.exportBundle"
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            || stringField(command,"action")=="asset.inspectEditable" || stringField(command,"action")=="asset.validatePrepared"
            // Recompilation writes only to its explicit new output directory;
            // its scene save owns that output's journal, not the open profile's.
            || stringField(command,"action")=="asset.recompileSource"
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
            || stringField(command,"action")=="studio.planEditOrigins" ||
                (action=="objectLibrary.migrateSharedHelpers" && command.value("dryRun",false))
#endif
#endif
            ;
        std::unique_ptr<ProfileTransaction> transaction;
        // The service must publish the migrated scene in the same transaction as the package.
        if ((assetUpdateApply || permanentDeleteApply || action==edit_mode::placeInstalledPrefabAction) && !activeProfileTransaction()) throw E_UNEXPECTED;
        if (!readOnly && !activeProfileTransaction()) transaction=std::make_unique<ProfileTransaction>(impl_->root,stringField(command,"requestId",uuid()));
        const auto authoring=gallery_scene::exportsScene(action) && gallery_scene::hasLayer(current)?
            std::optional(gallery_scene::authoring(current)):std::nullopt;
        const auto* refreshGallery=authoring && action=="asset.refreshResources" &&
            !command.contains("expectedEditModeBaseHash")?&current:nullptr;
        auto result=
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
            installingPublishedPackage?impl_->installPublishedPackage(command,*publishedAsset):
#endif
            (permanentDeletePlan || permanentDeleteApply)?impl_->executePermanentAssetDelete(command,current,sceneFile):
                impl_->execute(command,authoring?*authoring:current,selection,refreshGallery,sceneFile,placementPackages);
        if (assetUpdatePlan || ((assetUpdateApply || permanentDeleteApply) && FAILED(result.code))) impl_->catalog=before;
        if (authoring && !refreshGallery && result.scene && SUCCEEDED(result.code))
            gallery_scene::restoreAfterAuthoringSave(*result.scene,current,*authoring);
        if (result.scene) {
            if (SUCCEEDED(result.code)) impl_->normalizeAssetInstances(*result.scene,&result.diagnostics);
            initializeSceneIdentity(*result.scene);
            reconcileSceneOwnership(*result.scene);
            edit_mode::pruneSceneEdits(*result.scene);
            const auto code=prepareSceneCandidate(*result.scene); if (FAILED(code)) throw code;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            if (SUCCEEDED(result.code) && (action=="asset.openForEditing" || action=="preset.openForEditing" || action=="studio.openBlankScene" ||
                action=="studio.saveCurrent" || action=="asset.saveSceneRevision" ||
                action=="preset.save" || action=="preset.saveEmpty" || action=="preset.update")) {
                impl_->catalog["studioWorkspace"]["baselineHash"]=studioWorkspaceFingerprint(*result.scene,
                    impl_->catalog["studioWorkspace"].value("kind",std::string("unsaved-preset")));
                impl_->catalog["studioWorkspace"].erase("_baselineFingerprintDiagnostics");
                impl_->saveCatalog();
            }
#endif
        }
        if (transaction && assetUpdatePlan) transaction->rollback();
        if (transaction && !assetUpdatePlan) {
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
            if (result.scene && stringField(command,"action")=="studio.applyEditOrigins") {
                if (current.generation==UINT64_MAX) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
                result.scene->generation=current.generation+1;
                transaction->generations(result.scene->sceneId,current.generation,result.scene->generation);
                const auto target=sceneFile.empty()?impl_->root/L"probe-state.bin":sceneFile;
                const auto saved=saveVerifiedProbeState(target,*result.scene);
                if (FAILED(saved)) throw saved;
            }
#endif
            transaction->prepare();
            transaction->commit();
            if (stringField(command,"action")=="library.recoverCatalog") reload();
        }
        return record(std::move(result));
    }
    catch (const CompositionConflict& error) { impl_->catalog=before; return record({HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"사용자 내용과 새 구성이 충돌합니다. 표시된 내용을 해결한 뒤 다시 시도하세요.",{},error.values,Json::array(),"conflict","LIBRARY_CONTENT_CONFLICT"}); }
    catch (const LibraryFailure& error) { impl_->catalog=before; return record({error.code,error.message,{},Json::array(),error.diagnostics,error.status,error.errorCode.empty()?fallbackLibraryErrorCode(error.code):error.errorCode}); }
    catch (const std::wstring& message) { impl_->catalog=before; return record({E_FAIL,message,{},Json::array(),Json::array(),"failed","LIBRARY_OPERATION_FAILED"}); }
    catch (HRESULT code) { impl_->catalog=before; return record({code,L"라이브러리 작업을 완료하지 못했습니다. 기존 구성은 유지됩니다.",{},Json::array(),Json::array(),code==HRESULT_FROM_WIN32(ERROR_CANCELLED)?"canceled":code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)?"incompatible":"failed"}); }
    catch (const std::filesystem::filesystem_error& error) {
        impl_->catalog=before; return record({HRESULT_FROM_WIN32(error.code().value()),L"라이브러리 파일을 저장하거나 읽지 못했습니다.",{},Json::array(),Json::array(),"failed"});
    }
    catch (...) { impl_->catalog=before; return record({E_INVALIDARG,L"라이브러리 데이터나 작업 입력을 읽지 못했습니다.",{},Json::array(),Json::array(),"invalid"}); }
}

void LibraryManager::reload() { const auto root=impl_->root; impl_=std::make_unique<Impl>(root); }
void LibraryManager::normalizeAssetInstances(ProbeState& scene,LibraryResult& result) {
    try { impl_->normalizeAssetInstances(scene,&result.diagnostics); }
    catch (const LibraryFailure& failure) {
        result.code=failure.code;
        result.message=failure.message;
        result.status=failure.status;
        result.errorCode=failure.errorCode;
        for (const auto& detail:failure.diagnostics) result.diagnostics.push_back(detail);
    } catch (const CompositionConflict& failure) {
        result.code=HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        result.message=L"중복 에셋의 구성이 충돌해 기존 장면을 보존했습니다.";
        result.status="conflict";
        result.errorCode="LIBRARY_CONTENT_CONFLICT";
        result.conflicts=failure.values;
    }
}
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
void LibraryManager::Impl::retireMergedDevelopmentSnapshots(const ProbeState& previous,const ProbeState& saved,
    ProfileTransaction& transaction,const Path& sceneFile,const Json* migratedSponge) {
    if (!writable) return;
    const auto oldInfo=metadata(previous),newInfo=metadata(saved);
    const auto developmentRevision="r1.dev."+std::to_string(developmentContentRevision);
    using PinnedPackages=object_library::Store::PackagePins;
    std::vector<std::pair<Path,Json>> discarded;
    Path spongeDefaults;
    if (migratedSponge) {
        const auto& previousHash=migratedSponge->at("hash");
        const std::string spongeId(spongePrefabAssetId);
        const auto& asset=findAsset(spongeId);
        if (developmentSnapshotPin(*migratedSponge) &&
            std::ranges::none_of(asset.at("revisions"),[&](const Json& savedRevision) {
                return revisionField(savedRevision,"revision")==developmentContentRevision && savedRevision.at("hash")==previousHash;
            })) {
            const auto defaults=root/L"asset-resources"/wide(spongeId)/L"default"/
                wide(developmentRevision+"-"+previousHash.get_ref<const std::string&>());
            if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(defaults)))) spongeDefaults=defaults;
        }
    }
    const auto appendArchive=[&](const Json& instance) {
        if (builtin_asset::isId(instance.at("assetId").get_ref<const std::string&>()) ||
            !developmentSnapshotPin(instance) || std::ranges::any_of(newInfo.at("instances"),[&](const auto& kept) {
            return snapshotPackageMatches(instance,kept);
        })) return;
        const auto archive=developmentSnapshotPath(instance);
        const bool hasSpongeDefaults=!spongeDefaults.empty() && snapshotPackageMatches(*migratedSponge,instance);
        if ((hasSpongeDefaults || std::filesystem::is_directory(profile_detail::ioPath(profileReadPath(archive)))) &&
            std::ranges::none_of(discarded,[&](const auto& entry) { return entry.first==archive; }))
            discarded.emplace_back(archive,instance);
    };
    for (const auto& instance:oldInfo.at("instances")) appendArchive(instance);
    if (migratedSponge) appendArchive(*migratedSponge);
    if (discarded.empty()) return;
    PinnedPackages pinned;
    std::vector<std::wstring> paths;
    std::set<std::string> presetDependencies;
    const auto pin=[&](const Json& value) {
        pinned.emplace(value.at("assetId").get<std::string>(),value.at("hash").get<std::string>());
    };
    const auto pinScene=[&](const ProbeState& state) {
        const auto info=metadata(state);
        for (const auto& instance:info.at("instances")) pin(instance);
        auto referenced=sceneResourcePaths(state);
        paths.insert(paths.end(),std::make_move_iterator(referenced.begin()),std::make_move_iterator(referenced.end()));
    };
    try {
        const object_library::Store objects(root);
        pinned=objects.packagePins();
        paths=objects.pins();
        pinScene(saved);
        for (const auto& card:catalog.at("presets")) if (!card.value("deleted",false))
            for (const auto& revision:card.at("revisions")) {
                for (const auto& dependency:revision.value("assetPins",Json::array())) pin(dependency);
                for (const auto& dependency:revision.value("assetRequirements",Json::array())) {
                    if (dependency.at("sourceRevision")!=developmentRevision) continue;
                    const auto& asset=dependency.at("assetId").get_ref<const std::string&>();
                    if (migratedSponge && asset==spongePrefabAssetId &&
                        revisionField(card,"latestRevision")==developmentContentRevision &&
                        revisionField(revision,"revision")==developmentContentRevision &&
                        preset_format::supportsPackageVersion(revision.value("packageVersion",0u)) &&
                        canWritePublicPreset(developmentContentRevision,revision)) continue;
                    presetDependencies.insert(asset);
                }
            }
        const auto activeFile=sceneFile.empty()?root/L"probe-state.bin":profile_detail::normalized(sceneFile);
        const auto pinStoredScene=[&](const Path& path) {
            profileCancellationPoint();
            const auto stored=loadProbeState(profileReadPath(path));
            if (FAILED(stored.code)) throw stored.code;
            if (!stored.found) throw E_INVALIDARG;
            pinScene(stored.state);
        };
        for (const auto& path:assetDeleteEntries(root,root,L".bin"))
            if (!profile_detail::same(path,activeFile)) pinStoredScene(path);
        for (const auto& path:assetDeleteEntries(root,library/L"recovery-scenes",L".bin")) pinStoredScene(path);
    } catch (HRESULT code) {
        if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
        return;
    } catch (...) { return; }
    const auto referenced=[&](const Path& old) {
        return std::ranges::any_of(paths,[&](const auto& path) {
            return profile_detail::within(old,profile_detail::normalized(root/Path(path)));
        });
    };
    for (const auto& [archive,instance]:discarded) {
        profileCancellationPoint();
        const auto& asset=instance.at("assetId").get_ref<const std::string&>();
        const auto& hash=instance.at("hash").get_ref<const std::string&>();
        if (pinned.contains({asset,hash}) || presetDependencies.contains(asset) || referenced(archive)) continue;
        if (std::filesystem::is_directory(profile_detail::ioPath(profileReadPath(archive)))) {
            profile_detail::ordinaryPath(root,archive);
            if (!snapshotPackageMatches(instance,readPackage(archive).second)) continue;
            transaction.retirePath(archive);
        }
        if (spongeDefaults.empty() || !snapshotPackageMatches(*migratedSponge,instance) || referenced(spongeDefaults)) continue;
        const auto indexFile=spongeDefaults/L"resources.json";
        profile_detail::ordinaryPath(root,indexFile);
        const auto index=readJson(indexFile);
        if (index.at("format")!="WallpaperHUD.AssetResourceSources" || exactVersion(index)!=1 ||
            index.at("assetId")!=asset || index.at("devRevision")!=developmentRevision || index.at("hash")!=hash)
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        transaction.retirePath(spongeDefaults);
    }
}

void LibraryManager::normalizeSavedAssetInstances(const Path& path,ProbeState& scene,std::stop_token stop) {
    if (stop.stop_requested() || scene.libraryMetadata.empty()) return;
    const auto info=metadata(scene);
    if (info.at("instances").size()<2) return;
    std::set<std::string> assetIds;
    if (std::ranges::all_of(info.at("instances"),[&](const auto& instance) {
        return assetIds.insert(instance.at("assetId").template get<std::string>()).second;
    })) return;
    const auto root=profile_detail::normalized(path).parent_path();
    ProfileTransaction transaction(root,"scene-asset-instance-migration");
    transaction.cancellation([stop] { return stop.stop_requested(); });
    LibraryManager library(root);
    auto candidate=scene;
    auto diagnostics=Json::array();
    try {
        if (!library.impl_->normalizeAssetInstances(candidate,&diagnostics)) return;
        if (scene.generation==UINT64_MAX) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        candidate.generation=scene.generation+1;
        transaction.generations(candidate.sceneId,scene.generation,candidate.generation);
        if (const auto code=saveVerifiedProbeState(path,candidate);FAILED(code)) throw code;
        library.impl_->retireMergedDevelopmentSnapshots(scene,candidate,transaction,path);
        transaction.prepare();
        transaction.commit();
    } catch (const LibraryFailure& failure) {
        try { HUD_LOG_EVENT(LogLevel::Error,"scene","asset_instance_migration_failed",
            {{"hresult",static_cast<std::int32_t>(failure.code)},{"reason",narrow(failure.message)},
                {"diagnostics",failure.diagnostics}}); } catch (...) {}
        throw failure.code;
    } catch (const CompositionConflict& failure) {
        try { HUD_LOG_EVENT(LogLevel::Error,"scene","asset_instance_migration_failed",{{"conflicts",failure.values}}); } catch (...) {}
        throw HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    scene=std::move(candidate);
    try { HUD_LOG_EVENT(LogLevel::Info,"scene","asset_instances_migrated",
        {{"generation",scene.generation},{"diagnostics",std::move(diagnostics)}}); } catch (...) {}
}
#endif
std::vector<std::uint8_t> LibraryManager::objectLibraryPreview(const std::string& id) const {
    return object_library::Store(impl_->root).preview(id);
}
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
void LibraryManager::resolveRecoveryPackages(ProbeState& state) {
    auto info=metadata(state);
    bool changed=false;
    for (auto& instance:info.at("instances")) {
        if (!developmentSnapshotPin(instance)) continue;
        const auto& source=instance.at("packagePath").get_ref<const std::string&>();
        profile_detail::ordinaryPath(impl_->root,pathValue(source));
        const auto exact=impl_->snapshotPackagePath(instance);
        if (pathValue(source)==exact) continue;
        instance["packagePath"]=pathText(exact);
        changed=true;
    }
    if (changed) setMetadata(state,info);
}
#endif

std::vector<std::wstring> LibraryManager::pinnedImages() const {
    std::set<std::wstring> pins;
    const auto add=[&](const Json& descriptor) {
        for (const auto& resource:descriptor.value("resources",Json::array())) if (resource.is_string())
            pins.insert(wide(impl_->runtimePath(resource.get<std::string>())));
        for (const auto& resource:descriptor.value("fontResources",Json::array())) {
            if (!resource.is_string()) throw E_INVALIDARG;
            const auto filename=resource.get<std::string>();if (!safePackageName(filename) || filename.find('/')!=filename.npos) throw E_INVALIDARG;
            pins.insert((impl_->root/L"fonts"/wide(filename)).wstring());
        }
        for (const auto& resource:descriptor.value("audioResources",Json::array())) {
            if (!resource.is_string()) throw E_INVALIDARG;
            pins.insert(wide(impl_->audioRuntimePath(resource.get<std::string>())));
        }
    };
    for (const auto& asset:impl_->catalog.value("assets",Json::array())) for (const auto& revision:asset.value("revisions",Json::array())) add(revision);
    for (const auto& pack:impl_->catalog.value("presets",Json::array())) add(pack);
    for (const auto& retained:asset_resource_repository::list(impl_->root)) pins.insert(retained.path.wstring());
    for (const auto& custom:custom_resources::list(impl_->root)) pins.insert(custom.path.wstring());
    for (auto& path:object_library::Store(impl_->root).pins()) pins.insert(std::move(path));
    return {pins.begin(),pins.end()};
}
std::vector<std::filesystem::path> LibraryManager::resourceRoots(const ProbeState& state) const {
    return resourceRoots(state,pinnedImages());
}
std::vector<std::filesystem::path> LibraryManager::resourceRoots(const ProbeState& state,
    const std::vector<std::wstring>& libraryPins) const {
    std::set<Path> roots;
    for (const auto& image:libraryPins) roots.insert(Path(image));
    for (const auto& object:state.objects) if (object.basic.image && !object.basic.image->path.empty()) roots.insert(Path(object.basic.image->path));
    for (const auto& object:state.objects) if (object.basic.audioPlayback && !object.basic.audioPlayback->path.empty())
        roots.insert(Path(object.basic.audioPlayback->path));
    for (const auto& playlist:state.audio.playlists) for (const auto& path:playlist.tracks) roots.insert(Path(path));
    for (const auto& definition:state.particleDefinitions) if (!definition.config.imagePath.empty()) roots.insert(Path(definition.config.imagePath));
    for (const auto& object:state.objects) if (object.basic.text && !object.basic.text->font.path.empty()) roots.insert(Path(object.basic.text->font.path));
    // Metadata parse failure is intentionally propagated: a caller collecting
    // garbage must preserve uncertain files rather than assume no roots.
    const auto info=metadata(state);
    for (const auto& instance:info.at("instances")) {
        if (instance.contains("packagePath")) roots.insert(pathValue(instance.at("packagePath").get<std::string>()));
        if (instance.contains("baseline")) for (const auto& playlist:instance.at("baseline").value("audioPlaylists",Json::array()))
            for (const auto& path:playlist.at("tracks")) roots.insert(pathValue(path.get<std::string>()));
        if (instance.contains("baseline")) for (const auto& definition:instance.at("baseline").value("particleDefinitions",Json::array())) {
            const auto image=definition.at("config").value("imagePath",std::string{});if (!image.empty()) roots.insert(pathValue(image));
        }
        if (instance.contains("baseline")) for (const auto& object:instance.at("baseline").at("objects"))
            if (const auto& basic=object.at("components").at("basic");basic.contains("image")) {
                const auto image=basic.at("image").value("path",std::string{}); if (!image.empty()) roots.insert(pathValue(image));
            }
        if (instance.contains("baseline")) for (const auto& object:instance.at("baseline").at("objects"))
            if (const auto& basic=object.at("components").at("basic");basic.contains("text")) {
                const auto font=basic.at("text").at("font").value("path",std::string{});if (!font.empty()) roots.insert(pathValue(font));
            }
        if (instance.contains("baseline")) for (const auto& object:instance.at("baseline").at("objects"))
            if (const auto& basic=object.at("components").at("basic");basic.contains("audioPlayback")) {
                const auto path=basic.at("audioPlayback").value("path",std::string{});if (!path.empty()) roots.insert(pathValue(path));
            }
    }
    return {roots.begin(),roots.end()};
}
} // namespace hud
