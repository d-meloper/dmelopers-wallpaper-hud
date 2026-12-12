// Included after Probe's declaration, inside namespace hud.
using PreviewObjectPatch=scene_edit_detail::PreviewObjectPatch;
bool Probe::resolveLiveChildSizes(ChildSizeLinkPolicy policy) {
    if (std::none_of(sceneManager_.objects().begin(),sceneManager_.objects().end(),
        [](const auto& object){return hasObjectSizeBinding(object);})) return true;
    auto candidate=sceneManager_.copyObjects();
    std::set<ObjectId> changed;
    if (!resolveChildSizes(candidate,sceneManager_.graph(),policy,&changed)) return false;
    if (changed.empty()) return true;
    for (auto& object:candidate) if (changed.contains(object.id) && object.basic.text &&
        object.basic.text->sizeMode==TextSizeMode::Fixed) {
        std::wstring error;
        if (FAILED(prepareObjectText(object,error))) { status(error);return false; }
    }
    sceneManager_.replaceScene(std::move(candidate),sceneManager_.copyGraph());
    sceneCache_.invalidateObjects();sceneCache_.invalidateOutlines();
    presentation_.invalidate();editorRenderCache_.clear();
    refreshStudioChildSizeEditor(changed);
    return true;
}
