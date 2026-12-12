// Included after Probe's declaration, inside namespace hud.
void Probe::completeQueuedImage(std::uint64_t loaderGeneration,HRESULT code) {
    const SceneEditSystem::ReceiptSettlement settlement{
        workspaceGeneration_,workspaceEpoch_,workspaceSceneId_,sceneHistory_.hasInFlightSave(),
        sceneHistory_.latestSaveGeneration(),
        projectSaveError_,sceneHistory_.durableState()};
    sceneHistory_.completeQueuedImage(loaderGeneration,code,settlement);
}
void Probe::completeQueuedComposition(HRESULT code) {
    const SceneEditSystem::ReceiptSettlement settlement{
        workspaceGeneration_,workspaceEpoch_,workspaceSceneId_,sceneHistory_.hasInFlightSave(),
        sceneHistory_.latestSaveGeneration(),
        projectSaveError_,sceneHistory_.durableState()};
    sceneHistory_.completeQueuedComposition(code,settlement);
}
void Probe::completeQueuedSave(const ProbeState& scene,HRESULT code) {
    sceneHistory_.completeQueuedSave(scene,code,workspaceEpoch_);
}
void Probe::consumeProjectCompletion(const FieldTarget& receipt) {
    sceneHistory_.consumeReceipt(receipt);
}
