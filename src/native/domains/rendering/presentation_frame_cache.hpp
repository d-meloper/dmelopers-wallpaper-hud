#pragma once
#include "scene_presentation.hpp"
#include <array>
#include <string_view>

namespace hud {
struct PresentationVisualBinding {
    std::size_t visual{},owner{};
    unsigned part{};
    std::optional<std::size_t> aliasSource,aliasSlot,followSource;
    std::vector<std::size_t> relativeSources;
    RenderingSystem::Presentation::Pose sourceSlotPose;
    D2D1_MATRIX_3X2_F matrix{1,0,0,1,0,0};
    Point baseCenter;
    Point displayPosition,pendingPosition;
    double displayScale{1},pendingScale{1},baseRotation{},displayRotation{},pendingRotation{};
    double baseScale{1},originX{},originY{},layoutFactor{1},renderFactor{1},itemScale{1};
    float frozenExternal{1};
    std::uint64_t updateStamp{};
    bool admitted{};
};
// Retain CPU draw descriptors and their shared content references only for
// objects which can exit. A held entry is never replaced by a later GIF/value
// frame; the renderer remains the sole owner of GPU resources.
class PresentationFrameCache {
public:
    struct Part { RenderItem item;unsigned layer{};float externalOpacity{1};std::uint64_t geometryEpoch{}; };
    void clear() { entries_.clear();retainable_.clear();scene_.clear(); }
    template<std::size_t Count,class AliasOpacity> void capture(std::string_view scene,std::span<const SceneObject> objects,
        const SceneHierarchy& hierarchy,const ScenePresentation& presentation,
        const std::array<std::vector<RenderItem>,Count>& items,AliasOpacity&& aliasOpacity) {
        if (scene_!=scene || entries_.size()!=objects.size()) {
            clear();scene_=scene;entries_.resize(objects.size());
        }
        retainable_.resize(objects.size());
        for (const auto index:hierarchy.traversal) {
            const auto parent=hierarchy.parents[index];
            retainable_[index]=objects[index].basic.animation.has_value() ||
                (parent!=SceneHierarchy::none && retainable_[parent]);
        }
        for (std::size_t i=0;i<entries_.size();++i) {
            auto& entry=entries_[i];
            if (entry.id!=objects[i].id) { entry.parts.clear();entry.id=objects[i].id; }
            if (!presentation.held(i)) entry.parts.clear();
        }
        for (unsigned layer=0;layer<items.size();++layer) for (const auto& item:items[layer]) {
            if (item.part>=64) continue; // Editor adornments have their own lifetime.
            const auto found=hierarchy.indices.find(item.id);
            if (found==hierarchy.indices.end()) continue;
            const auto index=found->second;
            if (!retainable_[index] || presentation.held(index)) continue;
            entries_[index].parts.push_back({item,layer,aliasOpacity(index,item.part)});
        }
    }
    std::span<const Part> parts(std::size_t index,ObjectId id) const {
        if (index>=entries_.size() || entries_[index].id!=id) return {};
        return entries_[index].parts;
    }
    std::span<Part> retainedParts(std::size_t index,ObjectId id) {
        if (index>=entries_.size() || entries_[index].id!=id) return {};
        return entries_[index].parts;
    }
private:
    struct Entry { ObjectId id{};std::vector<Part> parts; };
    std::string scene_;
    std::vector<Entry> entries_;
    std::vector<bool> retainable_;
};
}
