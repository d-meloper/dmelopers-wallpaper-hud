// Studio-only migration between two verified snapshots of the same development head.
namespace {
constexpr std::string_view spongePrefabAssetId="a2af8693-a441-4d3c-978b-39533db744b1";
constexpr std::string_view spongePrefabImageId="image-object";
constexpr std::string_view spongeFloorImage="resources/01165c3a63d77b160c30555fbc5b48e245341316500ca0269f39ee72af80db7e.whasset";

const Json* spongePrefabMigrationFloor(const Json& previous,const Json& replacement) {
    if (previous.at("assetId").get_ref<const std::string&>()!=spongePrefabAssetId ||
        replacement.at("assetId").get_ref<const std::string&>()!=spongePrefabAssetId ||
        !mutableDevelopmentHead(developmentContentRevision,previous) ||
        !mutableDevelopmentHead(developmentContentRevision,replacement) || previous.at("hash")==replacement.at("hash")) return nullptr;
    const auto imagePath=[](const Json& manifest,std::string_view prefab) -> std::string_view {
        const auto* record=publicDefinitionRecord(manifest,{std::string(spongePrefabAssetId),developmentContentRevision,std::string(prefab)});
        if (!record || record->contains("sourceObjectId")) return {};
        const auto& basic=record->at("object").at("components").at("basic");
        const auto image=basic.find("image");
        return image==basic.end()?std::string_view{}:image->at("path").get_ref<const std::string&>();
    };
    const auto nextPath=imagePath(replacement,spongePrefabImageId);
    if (imagePath(previous,spongePrefabImageId)!=spongeFloorImage || nextPath.empty() || nextPath==spongeFloorImage ||
        nextPath!=imagePath(replacement,edit_mode::launchPrefabId)) return nullptr;
    const auto& resources=replacement.at("resources");
    const auto floor=std::ranges::find_if(resources,[](const Json& row) {
        return row.at("path").get_ref<const std::string&>()==spongeFloorImage && row.at("kind")=="image";
    });
    if (floor==resources.end()) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    const auto& oldResources=previous.at("resources");
    const auto oldFloor=std::ranges::find_if(oldResources,[](const Json& row) {
        return row.at("path").get_ref<const std::string&>()==spongeFloorImage;
    });
    if (oldFloor==oldResources.end() || oldFloor->at("sha256")!=floor->at("sha256") ||
        oldFloor->at("runtimeFile")!=floor->at("runtimeFile")) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    return &*floor;
}
}
