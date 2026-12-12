#pragma once

#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/assets/asset_instance_order.hpp"
#include "native/domains/assets/builtin_asset_identity.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "text_codec.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

namespace hud {

struct SettingsSceneInventoryView {
    nlohmann::json assets=nlohmann::json::array();
    std::set<std::string> visibleInstanceIds;
    std::set<std::string> optionInstanceIds;
    std::uint64_t serial{};
};

namespace settings_scene_detail {

using Json=nlohmann::json;
using AssetNames=std::map<std::string_view,std::string_view>;

inline AssetNames assetNames(const Json& catalogAssets,const Json* bindingInstances) {
    AssetNames names;
    const auto append=[&](const Json& rows,const char* assetField,const char* nameField) {
        if (!rows.is_array()) return;
        for (const auto& row:rows) {
            const auto asset=row.find(assetField),name=row.find(nameField);
            if (asset==row.end() || !asset->is_string() || name==row.end() || !name->is_string()) continue;
            const auto& value=name->get_ref<const std::string&>();
            if (!value.empty()) names.try_emplace(asset->get_ref<const std::string&>(),value);
        }
    };
    append(catalogAssets,"id","name");
    // A deleted catalog card can still have a live, verified scene instance.
    if (bindingInstances) append(*bindingInstances,"assetId","displayName");
    return names;
}

inline std::string_view assetName(const AssetNames& names,std::string_view assetId) {
    const auto found=names.find(assetId);
    return found==names.end()?assetId:found->second;
}

inline unsigned revision(const Json& instance) {
    const auto saved=stateUnsigned(instance.at("revision"));
    if (!saved || saved>stateLimits::revisions) throw E_INVALIDARG;
    return static_cast<unsigned>(saved);
}

inline std::string devRevision(unsigned revision) {
    return "r1.dev."+std::to_string(revision);
}

inline std::string builtinAppVersion(const Json& catalogAssets,unsigned revision,std::string_view hash) {
    if (!catalogAssets.is_array()) return {};
    for (const auto& row:catalogAssets) {
        if (row.value("id",std::string{})!=builtin_asset::id) continue;
        for (const auto& installed:row.at("revisions")) {
            if (stateUnsigned(installed.at("revision"))!=revision) continue;
            const auto& installedHash=installed.at("hash");
            if (installedHash.is_string() && installedHash.get_ref<const std::string&>()==hash)
                return installed.value("builtinAppVersion",std::string{});
        }
    }
    return {};
}

inline bool sameInstanceMembership(const SceneSnapshot& previous,const SceneSnapshot& next) {
    std::vector<const Json*> previousInstances;
    previous.forEachInstance([&](const auto& instance) { previousInstances.push_back(&instance); });
    std::size_t index=0;
    bool same=true;
    next.forEachInstance([&](const Json& instance) {
        if (!same || index==previousInstances.size()) { same=false; return; }
        const auto* old=previousInstances[index++];
        same=old==&instance ||
            (old->at("id")==instance.at("id") && old->at("assetId")==instance.at("assetId") &&
             old->at("revision")==instance.at("revision") && old->at("elements")==instance.at("elements") &&
             (instance.at("assetId").get_ref<const std::string&>()!=builtin_asset::id ||
              old->at("hash")==instance.at("hash")));
    });
    return same && index==previousInstances.size();
}

// Resolve inherited scene activity once per visited object. Transient hover,
// animation, viewport clipping and preview state do not update this read model.
class VisibleSceneObjects {
public:
    explicit VisibleSceneObjects(const SceneSnapshot& scene):scene_(scene) {
        for (const auto& link:scene.header().links) parents_.emplace(link.child,link.parent);
        visible_.reserve(scene.size());
    }

    bool contains(const SavedObject& object) {
        path_.clear();
        bool active=false;
        for (auto* current=&object;current && path_.size()<scene_.size();) {
            const auto ready=visible_.find(current->id);
            if (ready!=visible_.end()) { active=ready->second; break; }
            path_.push_back(current->id);
            if (!current->transform.active) break;
            const auto parent=parents_.find(current->id);
            if (parent==parents_.end()) { active=true; break; }
            current=scene_.object(parent->second);
        }
        for (const auto id:path_) visible_.try_emplace(id,active);
        return active;
    }
private:
    const SceneSnapshot& scene_;
    std::unordered_map<ObjectId,ObjectId> parents_;
    std::unordered_map<ObjectId,bool> visible_;
    std::vector<ObjectId> path_;
};

} // namespace settings_scene_detail

class SettingsSceneInventory {
public:
    const SettingsSceneInventoryView& read(const SceneSnapshot::Ref& scene,std::uint64_t epoch,
        const nlohmann::json& catalogAssets,const nlohmann::json* bindingInstances=nullptr,
        const std::shared_ptr<const UserEditBindingPlan>& bindings={}) {
        if (!scene) { reset(); return view_; }
        using namespace settings_scene_detail;
        if (scene!=scene_ || epoch!=epoch_) {
            if (!scene_ || epoch!=epoch_ || scene->header().sceneId!=scene_->header().sceneId ||
                scene->header().links!=scene_->header().links ||
                !scene->hasSameLocalActivity(*scene_) ||
                scene->editModeEdits().objects!=scene_->editModeEdits().objects ||
                !sameInstanceMembership(*scene_,*scene)) collect(*scene);
            scene_=scene;
            epoch_=epoch;
        }
        const auto names=assetNames(catalogAssets,bindingInstances);
        for (auto& [assetId,asset]:sources_) {
            const auto name=assetName(names,assetId);
            if (asset.name!=name) {
                asset.name=name;
                rowsDirty_=true;
            }
            if (assetId!=builtin_asset::id) continue;
            auto version=builtinAppVersion(catalogAssets,asset.revision,asset.packageHash);
            if (asset.builtinVersion==version) continue;
            asset.builtinVersion=std::move(version);
            rowsDirty_=true;
        }
        if (rowsDirty_ || bindings_.lock()!=bindings || (!bindings && !view_.optionInstanceIds.empty())) {
            updateOptionTargets(*scene,bindings.get(),bindingInstances);
            bindings_=bindings;
            updateAssetRows();
        }
        return view_;
    }

    void reset() {
        scene_.reset();
        sources_.clear();
        if (!view_.assets.empty() || !view_.visibleInstanceIds.empty()) ++view_.serial;
        view_.assets.clear();
        view_.visibleInstanceIds.clear();
        view_.optionInstanceIds.clear();
        bindings_.reset();
        rowsDirty_=false;
    }

private:
    struct Asset {
        unsigned revision{};
        std::string name,optionTarget,packageHash,builtinVersion;
    };

    void collect(const SceneSnapshot& scene) {
        using namespace settings_scene_detail;
        struct Instance {
            std::string_view assetId;
            unsigned revision{};
            std::string_view packageHash;
        };
        std::map<std::string_view,Instance> instances;
        std::unordered_map<ObjectId,std::string_view> owners;
        scene.forEachInstance([&](const Json& instance) {
            const auto& id=instance.at("id").get_ref<const std::string&>();
            const auto& assetId=instance.at("assetId").get_ref<const std::string&>();
            const auto hash=assetId==builtin_asset::id?std::string_view(instance.at("hash").get_ref<const std::string&>()):std::string_view{};
            instances.emplace(id,Instance{assetId,revision(instance),hash});
            for (const auto& [_,member]:instance.at("elements").items()) owners.try_emplace(stateUnsigned(member),id);
        });
        sources_.clear();
        std::set<std::string> visibleInstances;
        VisibleSceneObjects visibility(scene);
        const auto& origins=scene.editModeEdits().objects;
        scene.forEachObject([&](const SavedObject& object) {
            const auto owner=owners.find(object.id);
            const auto origin=origins.find(object.id);
            if (owner==owners.end() && origin==origins.end()) return;
            const std::string_view instanceId=owner==owners.end()?std::string_view(origin->second.instanceId):owner->second;
            const auto instance=instances.find(instanceId);
            if (instance==instances.end()) return;
            const auto assetId=instance->second.assetId;
            if (assetId==builtin_asset::id && origin==origins.end()) return;
            auto sourceRevision=instance->second.revision;
            if (origin!=origins.end() && origin->second.instanceId==instanceId &&
                origin->second.source.assetId==instance->second.assetId) sourceRevision=origin->second.source.revision;
            else if (owner==owners.end()) return;
            if (!visibility.contains(object)) return;
            visibleInstances.emplace(instanceId);
            auto& asset=sources_[std::string(assetId)];
            if (sourceRevision<=asset.revision) return;
            asset.revision=sourceRevision;
            if (assetId==builtin_asset::id) asset.packageHash=instance->second.packageHash;
        });

        rowsDirty_=true;
        if (visibleInstances!=view_.visibleInstanceIds) {
            view_.visibleInstanceIds=std::move(visibleInstances);
            ++view_.serial;
        }
    }

    void updateOptionTargets(const SceneSnapshot& scene,const UserEditBindingPlan* bindings,const nlohmann::json* rows) {
        for (auto& [_,asset]:sources_) asset.optionTarget.clear();
        view_.optionInstanceIds.clear();
        if (!bindings || !rows || !rows->is_array()) return;

        // Strictly better ranks replace the current candidate. Equal exact
        // pins keep their persisted instance order, as in instance merge.
        using Rank=std::pair<unsigned,bool>;
        std::map<std::string_view,std::pair<Rank,std::string_view>> candidates;
        scene.forEachInstance([&](const nlohmann::json& instance) {
            const auto& id=instance.at("id").get_ref<const std::string&>();
            if (!view_.visibleInstanceIds.contains(id)) return;
            const auto& asset=instance.at("assetId").get_ref<const std::string&>();
            const auto rank=assetInstanceOrder(settings_scene_detail::revision(instance),
                bindings->installedDevelopmentHeads.contains(id));
            const auto [entry,inserted]=candidates.try_emplace(asset,rank,id);
            if (!inserted && rank>entry->second.first) entry->second={rank,id};
        });
        for (const auto& instance:*rows) {
            const auto assetId=instance.value("assetId",std::string{});
            const auto id=instance.value("instanceId",std::string{});
            const auto candidate=candidates.find(assetId);
            if (candidate==candidates.end() || candidate->second.second!=id ||
                !bindings->verifiedInstances.contains(id)) continue;
            const auto controls=instance.find("controls");
            if (controls==instance.end() || !controls->is_array() ||
                !std::ranges::any_of(*controls,[&](const nlohmann::json& control) {
                    return isSceneOption(*bindings,id,control.value("id",std::string{}));
                })) continue;
            sources_.at(assetId).optionTarget=id;
            view_.optionInstanceIds.insert(id);
        }
    }

    void updateAssetRows() {
        using namespace settings_scene_detail;
        struct NamedRow {
            std::string_view assetId;
            const Asset* asset;
            std::wstring wideName;
        };
        std::vector<NamedRow> rows;
        rows.reserve(sources_.size());
        for (const auto& [assetId,asset]:sources_) rows.push_back({assetId,&asset,textWide(asset.name)});
        std::sort(rows.begin(),rows.end(),[](const NamedRow& left,const NamedRow& right) {
            const auto order=CompareStringOrdinal(left.wideName.c_str(),-1,right.wideName.c_str(),-1,TRUE);
            return order==CSTR_EQUAL?left.assetId<right.assetId:order==CSTR_LESS_THAN;
        });
        auto assets=Json::array();
        for (const auto& row:rows) {
            auto asset=Json{{"assetId",row.assetId},{"name",row.asset->name},
                {"revision",row.asset->revision},{"devRevision",devRevision(row.asset->revision)}};
            if (row.assetId==builtin_asset::id) asset["builtinAppVersion"]=row.asset->builtinVersion;
            if (!row.asset->optionTarget.empty()) asset["optionTarget"]={{"instanceId",row.asset->optionTarget}};
            assets.push_back(std::move(asset));
        }
        if (assets!=view_.assets) {
            view_.assets=std::move(assets);
            ++view_.serial;
        }
        rowsDirty_=false;
    }

    SceneSnapshot::Ref scene_;
    std::weak_ptr<const UserEditBindingPlan> bindings_;
    std::uint64_t epoch_{};
    std::map<std::string,Asset,std::less<>> sources_;
    SettingsSceneInventoryView view_;
    bool rowsDirty_{};
};

inline nlohmann::json studioSceneInstances(const SceneSnapshot& scene,const nlohmann::json& catalogAssets,
    const nlohmann::json* bindingInstances=nullptr) {
    using namespace settings_scene_detail;
    const auto names=assetNames(catalogAssets,bindingInstances);
    auto rows=Json::array();
    scene.forEachInstance([&](const Json& instance) {
        const auto& assetId=instance.at("assetId").get_ref<const std::string&>();
        const auto number=revision(instance);
        auto ids=Json::array();
        for (const auto& [_,member]:instance.at("elements").items()) ids.push_back(stateWireUnsigned(stateUnsigned(member)));
        rows.push_back({{"instanceId",instance.at("id")},{"assetId",assetId},{"revision",number},
            {"devRevision",instance.value("devRevision",devRevision(number))},{"hash",instance.value("hash",std::string{})},
            {"name",assetName(names,assetId)},{"layoutId",instance.value("layoutId",std::string("default"))},
            {"objectIds",std::move(ids)}});
    });
    return rows;
}

} // namespace hud
