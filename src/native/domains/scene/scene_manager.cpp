#include "scene_manager.hpp"

namespace hud {

void SceneManager::fillSnapshot(ProbeState& snapshot,std::span<const SceneObject> objects,
    const ObjectGraph& graph) const {
    snapshot.nextObjectId=nextObjectId_;
    snapshot.imageVisuals=imageVisuals_;
    snapshot.particleDefinitions=particleDefinitions_;snapshot.eventBindings=eventBindings_;snapshot.audio=audio_;
    snapshot.objects.clear(); snapshot.objects.reserve(objects.size());
    for (const auto& object:objects) snapshot.objects.push_back(saveObject(object));
    pruneImageVisuals(snapshot);
    projectImageVisuals(snapshot);
    snapshot.links.assign(graph.links().begin(),graph.links().end());
}

}
