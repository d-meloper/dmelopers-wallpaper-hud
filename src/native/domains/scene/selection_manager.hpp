#pragma once
#include "slot_manager.hpp"
#include "instance_selection.hpp"

namespace hud {
class SelectionManager {
public:
    std::size_t primaryIndex() const { return primaryIndex_; }
    const std::set<ObjectId>& ids() const { return ids_; }
    void setPrimaryIndex(std::size_t value) { primaryIndex_=value; }
    void setIds(std::set<ObjectId> value) { ids_=std::move(value); }
    const std::optional<ExplicitInstanceSelection>& explicitInstance() const { return explicitInstance_; }
    void setExplicitInstance(ExplicitInstanceSelection value) { ids_=value.ids;explicitInstance_=std::move(value); }
    void clearExplicitInstance() { explicitInstance_.reset(); }
    void retainIds(const ObjectGraph& graph) {
        std::erase_if(ids_,[&](ObjectId id) { return !graph.contains(id); });
    }
    void clearSelection(std::size_t noSelection) { ids_.clear(); primaryIndex_=noSelection;explicitInstance_.reset(); }

    bool marqueeActive() const { return marqueeActive_; }
    Point marqueeStart() const { return marqueeStart_; }
    const std::optional<PixelRect>& marqueeRect() const { return marqueeRect_; }
    const std::set<ObjectId>& marqueeOriginal() const { return marqueeOriginal_; }
    const std::set<ObjectId>& marqueePrevious() const { return marqueePrevious_; }
    const std::optional<std::set<ObjectId>>& marqueePreview() const { return marqueePreview_; }
    void setMarqueeActive(bool value) { marqueeActive_=value; }
    void setMarqueeStart(Point value) { marqueeStart_=value; }
    void setMarqueeRect(std::optional<PixelRect> value) { marqueeRect_=std::move(value); }
    void clearMarqueeRect() { marqueeRect_.reset(); }
    void setMarqueeOriginal(std::set<ObjectId> value) { marqueeOriginal_=std::move(value); }
    void setMarqueePrevious(std::set<ObjectId> value) { marqueePrevious_=std::move(value); }
    void setMarqueePreview(std::set<ObjectId> value) { marqueePreview_=std::move(value); }
    // The previous selection is needed until a cancelled gesture restores it.
    // Call after that restoration (or after a committed gesture) so edit-only
    // snapshots do not remain allocated in normal mode.
    void clearMarqueeSnapshots() { marqueeOriginal_.clear(); marqueePrevious_.clear(); marqueePreview_.reset(); }

// Legacy entry point shared by pointer/range adapters. Selection is normalized
// only to the nearest explicitly enabled InputGroup. Ordinary parentage, Slot
// types, the primary anchor and sibling count never replace selected objects.
static std::set<ObjectId> normalizeSlotSelection(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::set<ObjectId>& ids) {
    std::set<ObjectId> result;
    for (const auto id:ids) if (graph.contains(id)) result.insert(interactionOwner(objects,graph,id));
    return result;
}

private:
    // Initial selection mirrors the historical Probe startup state.
    std::size_t primaryIndex_{};
    std::set<ObjectId> ids_{0};
    std::optional<ExplicitInstanceSelection> explicitInstance_;
    bool marqueeActive_{};
    Point marqueeStart_{};
    std::optional<PixelRect> marqueeRect_;
    std::set<ObjectId> marqueeOriginal_,marqueePrevious_;
    std::optional<std::set<ObjectId>> marqueePreview_;
};
}
