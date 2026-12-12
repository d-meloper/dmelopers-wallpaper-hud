#pragma once

#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace hud::asset_common {
using Json=nlohmann::json;
using TargetKey=std::pair<ObjectId,std::string>;
inline constexpr const char* capability="asset-common-options";
inline constexpr std::size_t maxOptions=256,maxTargets=stateLimits::objects*4;

// Internal asset declarations only. Public userControls never consume these
// records, and neither a filename nor an asset name selects their behavior.
inline const Json& options(const Json& script) {
    static const Json empty=Json::array();
    return script.contains("commonOptions")?script.at("commonOptions"):empty;
}
// Call after validateScripts: a nonempty declaration has exactly one owner.
inline const Json& assetOptions(const Json& scripts) {
    static const Json empty=Json::array();
    for (const auto& script:scripts) if (!options(script).empty()) return options(script);
    return empty;
}
inline bool safeId(const std::string& value) {
    return !value.empty() && value.size()<=128 && std::all_of(value.begin(),value.end(),[](unsigned char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_';
    });
}
inline TargetKey targetKey(const Json& target) {
    if (!target.is_object() || target.size()!=2 || !target.contains("objectId") ||
        !target.contains("field") || !target.at("field").is_string()) throw E_INVALIDARG;
    const auto& wire=target.at("objectId");
    if ((!wire.is_number_unsigned() && !wire.is_number_integer()) ||
        (wire.is_number_integer() && !wire.is_number_unsigned() && wire.get<std::int64_t>()<=0)) throw E_INVALIDARG;
    const auto id=wire.get<ObjectId>();
    const auto field=target.at("field").get<std::string>();
    if (!id || id>=UINT64_MAX-1 || field.empty() || field.size()>128 || field.find('\0')!=field.npos) throw E_INVALIDARG;
    return {id,field};
}
inline bool excludes(const Json& option,const Json& target) {
    if (!option.contains("excludedTargets")) return false;
    const auto key=targetKey(target);
    return std::any_of(option.at("excludedTargets").begin(),option.at("excludedTargets").end(),
        [&](const Json& excluded){return targetKey(excluded)==key;});
}
inline void validate(const Json& declarations,const std::set<ObjectId>& objects) {
    if (!declarations.is_array() || declarations.size()>maxOptions) throw E_INVALIDARG;
    std::set<std::string> ids;
    std::set<TargetKey> consumers;
    std::size_t targetCount=0;
    for (const auto& option:declarations) {
        if (!option.is_object() || option.size()!=(option.contains("excludedTargets")?5u:4u) ||
            !option.contains("id") || !option.at("id").is_string() ||
            !option.contains("kind") || !option.at("kind").is_string() ||
            !option.contains("defaultValue") || !option.contains("targets") ||
            !option.at("targets").is_array() || option.at("targets").empty() ||
            (targetCount+=option.at("targets").size())>maxTargets) throw E_INVALIDARG;
        const auto id=option.at("id").get<std::string>(),kind=option.at("kind").get<std::string>();
        if (!safeId(id) || !ids.insert(id).second) throw E_INVALIDARG;
        const auto& value=option.at("defaultValue");
        if (kind=="color") {
            if ((!value.is_number_unsigned() && !value.is_number_integer()) ||
                (value.is_number_integer() && !value.is_number_unsigned() && value.get<std::int64_t>()<0) ||
                value.get<std::uint64_t>()>0xffffff) throw E_INVALIDARG;
        } else if (kind=="number") {
            if (!value.is_number() || !std::isfinite(value.get<double>())) throw E_INVALIDARG;
        } else throw E_INVALIDARG;
        std::set<TargetKey> targets,excluded;
        for (const auto& target:option.at("targets")) {
            const auto key=targetKey(target);
            if (!objects.contains(key.first) || !targets.insert(key).second || !consumers.insert(key).second) throw E_INVALIDARG;
        }
        if (option.contains("excludedTargets")) {
            if (!option.at("excludedTargets").is_array() || option.at("excludedTargets").size()>targets.size()) throw E_INVALIDARG;
            for (const auto& target:option.at("excludedTargets")) {
                const auto key=targetKey(target);
                if (!targets.contains(key) || !excluded.insert(key).second) throw E_INVALIDARG;
            }
        }
    }
}
inline void validateScripts(const Json& scripts,const std::set<ObjectId>& objects) {
    std::size_t owners=0;
    for (const auto& script:scripts) {
        const auto& declarations=options(script);
        validate(declarations,objects);
        if (!declarations.empty() && ++owners>1) throw E_INVALIDARG;
    }
}
inline void pruneDeletedTargets(Json& scripts,const std::set<ObjectId>& deletedObjects) {
    if (deletedObjects.empty()) return;
    const auto isDeleted=[&](const Json& target) {return deletedObjects.contains(targetKey(target).first);};
    const auto pruneTargets=[&](Json& targets) {
        if (!targets.is_array()) throw E_INVALIDARG;
        const auto kept=std::remove_if(targets.begin(),targets.end(),isDeleted);
        if (kept==targets.end()) return false;
        targets.erase(kept,targets.end());
        return true;
    };
    for (auto& script:scripts) {
        const auto options=script.find("commonOptions");
        if (options==script.end()) continue;
        if (!options->is_array()) throw E_INVALIDARG;
        for (auto option=options->begin();option!=options->end();) {
            auto& targets=option->at("targets");
            if (pruneTargets(targets)) {
                if (targets.empty()) {
                    option=options->erase(option);
                    continue;
                }
                if (const auto exclusions=option->find("excludedTargets");exclusions!=option->end()) pruneTargets(*exclusions);
            }
            ++option;
        }
    }
}
inline Json remap(Json declarations,const std::map<ObjectId,ObjectId>& objects) {
    for (auto& option:declarations) {
        for (auto& target:option.at("targets")) target["objectId"]=objects.at(targetKey(target).first);
        if (option.contains("excludedTargets"))
            for (auto& target:option.at("excludedTargets")) target["objectId"]=objects.at(targetKey(target).first);
    }
    return declarations;
}
} // namespace hud::asset_common
