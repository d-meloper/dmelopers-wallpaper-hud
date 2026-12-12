#pragma once
#include "object.hpp"
#include "object_graph.hpp"
#include <ranges>

namespace hud {
enum class ObjectReorderOperation { Forward,Front,Backward,Back };
struct ParentDisplay {
    ObjectPosition position{ObjectPosition::Desktop};
    SortingLayer layer{SortingLayer::Desktop};
};
using ParentDisplayMap=std::map<ObjectId,ParentDisplay>;
struct ObjectOrderAssignment {
    std::vector<ObjectId> ids;
    std::int64_t orderInLayer{};
};
inline ParentDisplay parentDisplay(const Object& object) { return {object.position,object.sortingLayer}; }
inline void applyParentDisplay(Object& object,ParentDisplay display) {
    object.position=display.position; object.sortingLayer=display.layer;
}

// A new parent seeds the directly attached object's Position and Sorting Layer
// once. Existing descendants and every object's Order In Layer stay untouched.
// Loading/cloning an existing graph must not call this edit-time operation.
template<class Objects,class Pose,class PreserveLayer>
inline std::optional<ParentDisplayMap> newParentDisplayChanges(const Objects& objects,
    const ObjectGraph& before,const ObjectGraph& after,Pose pose,PreserveLayer preserveLayer) {
    ParentDisplayMap changes;
    if (before.links()==after.links()) return changes;
    using Node=std::ranges::range_value_t<Objects>;
    struct Entry { const Node* object; ParentDisplay display; };
    std::map<ObjectId,Entry> original;
    for (const auto& object:objects) original.emplace(object.id,Entry{&object,parentDisplay(pose(object))});
    std::vector<ObjectId> pending;
    for (const auto& [id,_]:original) if (after.contains(id) && !after.parent(id)) pending.push_back(id);
    while (!pending.empty()) {
        const auto id=pending.back(); pending.pop_back();
        const auto parent=after.parent(id);
        // Same-parent edits and detaching leave stored options untouched.
        // Process parents first so an independently attached child sees its
        // new parent's final one-time values.
        if (parent && (!before.contains(id) || before.parent(id)!=parent)) {
            const auto source=original.find(id),owner=original.find(*parent);
            if (source==original.end() || owner==original.end()) return {};
            auto display=changes.contains(*parent)?changes.at(*parent):owner->second.display;
            if (preserveLayer(*source->second.object,*owner->second.object)) display.layer=source->second.display.layer;
            changes.emplace(id,display);
        }
        for (const auto child:after.children(id)) pending.push_back(child);
    }
    return changes;
}
template<class Objects,class Pose>
inline std::optional<ParentDisplayMap> newParentDisplayChanges(const Objects& objects,
    const ObjectGraph& before,const ObjectGraph& after,Pose pose) {
    return newParentDisplayChanges(objects,before,after,pose,[](const auto&,const auto&) {return false;});
}
}
