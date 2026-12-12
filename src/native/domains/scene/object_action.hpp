#pragma once
#include "detail_scene_name.hpp"
#include "native/launch.hpp"
#include "core/object_graph.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include <limits>
#include <map>
#include <string_view>
#include <cstring>

namespace hud {
enum class ObjectActionMode { Toggle, Enable, Disable };
struct ObjectActionTarget {
    std::uint64_t id{};
    ObjectActionMode mode{ObjectActionMode::Toggle};
};
enum class ObjectReferenceStatus { Resolved, ExplicitMissing, MissingTarget, NamespaceMismatch, Alias, Invalid };
struct ResolvedObjectReference {
    SceneObjectReference reference;
    ObjectReferenceStatus status{ObjectReferenceStatus::Invalid};
};
inline ResolvedObjectReference resolveObjectReference(ObjectActionTarget target,const std::string& sourceScene,
    const std::string& currentScene,const ObjectGraph& graph,bool alias=false) {
    ResolvedObjectReference result{{sourceScene,target.id},ObjectReferenceStatus::Invalid};
    if (sourceScene!=currentScene) result.status=ObjectReferenceStatus::NamespaceMismatch;
    else if (target.id==UINT64_MAX) result.status=ObjectReferenceStatus::ExplicitMissing;
    else if (alias) result.status=ObjectReferenceStatus::Alias;
    else if (target.id>=UINT64_MAX-1) result.status=ObjectReferenceStatus::Invalid;
    else result.status=graph.contains(target.id)?ObjectReferenceStatus::Resolved:ObjectReferenceStatus::MissingTarget;
    return result;
}
inline std::wstring_view trimObjectActionPath(std::wstring_view path) {
    const auto first=path.find_first_not_of(L" \t\r\n");
    if (first==path.npos) return {};
    return path.substr(first,path.find_last_not_of(L" \t\r\n")-first+1);
}
inline bool isObjectActionPath(std::wstring_view path) {
    return trimObjectActionPath(path).starts_with(L"hud-object:");
}
inline std::optional<ObjectActionTarget> parseObjectAction(std::wstring_view path) {
    path=trimObjectActionPath(path);
    constexpr std::wstring_view prefix=L"hud-object://";
    if (!path.starts_with(prefix)) return {};
    path.remove_prefix(prefix.size());
    const auto slash=path.find(L'/');
    if (slash==path.npos) return {};
    ObjectActionTarget target;
    const auto mode=path.substr(0,slash);
    if (mode==L"toggle") target.mode=ObjectActionMode::Toggle;
    else if (mode==L"on") target.mode=ObjectActionMode::Enable;
    else if (mode==L"off") target.mode=ObjectActionMode::Disable;
    else return {};
    path.remove_prefix(slash+1);
    if (path==L"missing") { target.id=UINT64_MAX; return target; }
    if (path.empty()) return {};
    for (const auto digit:path) {
        if (digit<L'0' || digit>L'9' || target.id>(UINT64_MAX-std::uint64_t(digit-L'0'))/10) return {};
        target.id=target.id*10+std::uint64_t(digit-L'0');
    }
    return target;
}
inline LaunchAction makeObjectAction(ObjectActionTarget target) {
    LaunchAction action;
    action.type=LaunchType::Object;
    const auto mode=target.mode==ObjectActionMode::Enable?L"on":target.mode==ObjectActionMode::Disable?L"off":L"toggle";
    action.path=std::wstring(L"hud-object://")+mode+L"/"+(target.id==UINT64_MAX?L"missing":std::to_wstring(target.id));
    return action;
}
inline bool isObjectAction(const LaunchAction& action) {
    return action.type==LaunchType::Object;
}
inline bool validObjectClickAction(const LaunchAction& action) {
    const auto target=parseObjectAction(action.path);
    return action.type==LaunchType::Object && action.shellId.empty() &&
        action.path.find(L'\0')==std::wstring::npos && target &&
        (target->id<UINT64_MAX-1 || target->id==UINT64_MAX);
}
inline bool validLaunchPidl(const std::vector<unsigned char>& bytes) {
    std::size_t at{};
    while (bytes.size()-at>=sizeof(USHORT)) {
        USHORT size{}; std::memcpy(&size,bytes.data()+at,sizeof(size));
        if (!size) return at+sizeof(size)==bytes.size();
        if (size<sizeof(size) || size>bytes.size()-at) return false;
        at+=size;
    }
    return false;
}
inline bool validClickAction(const LaunchAction& action) {
    if (action.path.size()>stateLimits::stringUnits || action.shellId.size()>stateLimits::pidlBytes ||
        action.path.find(L'\0')!=std::wstring::npos ||
        static_cast<unsigned>(action.type)>static_cast<unsigned>(LaunchType::DetailScene)) return false;
    if (action.type==LaunchType::Object) return validObjectClickAction(action);
    if (action.type==LaunchType::DetailScene) return action.shellId.empty() && detail_scene::validName(action.path);
    if (action.type==LaunchType::Application) return validLaunchPidl(action.shellId);
    return true;
}
inline void remapObjectAction(LaunchAction& action,const std::map<std::uint64_t,std::uint64_t>& mapping,bool clearUnmapped) {
    if (!isObjectAction(action)) return;
    auto target=parseObjectAction(action.path);
    if (!target) return;
    const auto found=mapping.find(target->id);
    if (found==mapping.end() && !clearUnmapped) return;
    target->id=found==mapping.end()?UINT64_MAX:found->second;
    const auto confirm=action.confirmBeforeRun;
    action=makeObjectAction(*target); action.confirmBeforeRun=confirm;
}
}
