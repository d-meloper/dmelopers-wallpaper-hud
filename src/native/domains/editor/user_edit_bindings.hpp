#pragma once

#include "native/domains/persistence/probe_state.hpp"
#include "edit_mode_source.hpp"
#include "native/launch.hpp"
#include "third_party/nlohmann/json.hpp"
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string_view>

namespace hud {
class SceneSnapshot;
namespace edit_mode { struct InstancePolicy; struct PrefabDefinition; }
namespace asset_gallery { struct Defaults; }

template<class Object> bool directEditExposure(const Object& object) {
    return object.basic.editExposure && object.componentEnabled(ComponentType::EditExposure);
}

template<class Object> bool slotItemEditExposure(const Object& object) {
    return !object.basic.editExposure || directEditExposure(object);
}

// Verified declarations and target mappings. Runtime option values deliberately
// live in SceneEditSystem's snapshot, not in the reusable binding plan.
struct UserEditBinding {
    std::string instanceId, controlId, field;
    nlohmann::json declaration;
    ObjectId objectId{};
    bool assetAuthoring{}, packAuthoring{}, sourceCanEnable{true};
    bool editable{true};
    std::string reason;
    // Set by the package compiler when this row came from a portable prefab.
    bool portablePrefabRow{};
    bool operator==(const UserEditBinding&) const = default;
};
struct ObjectEditorResetDefaults {
    struct Grid {
        unsigned countX{},countY{};
        double spaceX{},spaceY{};
    };
    double rotation{},scale{1};
    std::pair<double,double> size;
    std::optional<Grid> grid;
    std::optional<std::string> groupPrefab;
    std::optional<LaunchAction> launch;
    std::optional<ImageShadow> shadow;
    std::optional<ImageColorFill> colorFill;
    std::optional<OutlineComponent> outline;
    std::optional<double> borderDensity;
    std::optional<ImageNineSlice> imageNineSlice;
    nlohmann::json fields;
};
struct ObjectEditorRefreshedImageDefault {
    std::wstring path;
    std::string assetId, galleryKey;
    ImageNineSlice nineSlice;
};
struct UserEditPortableDefinition {
    std::optional<ObjectId> authoredSource;
    nlohmann::json controls;
    ObjectEditorResetDefaults resetDefaults;
};
struct UserEditAuthoredDefinition {
    std::string sourcePrefab, controlsPrefab;
    bool operator==(const UserEditAuthoredDefinition&) const = default;
};
using SlotHighlightImages=std::map<std::wstring,std::shared_ptr<const DecodedImage>,std::less<>>;
struct UserEditVerifiedInstance {
    std::string assetId, packageHash, packageContractHash;
    std::filesystem::path packageRoot;
    std::filesystem::path developmentGalleryProfileRoot;
    unsigned revision{};
    bool assetAuthoring{};
    nlohmann::json componentTemplates;
    nlohmann::json prefabEditorLayouts;
    std::map<std::pair<unsigned,std::string>,UserEditPortableDefinition> definitions;
    std::map<ObjectId,UserEditAuthoredDefinition> authoredDefinitions;
    std::shared_ptr<const asset_gallery::Defaults> galleryDefaults;
    std::set<ObjectId> slotHighlightReceivers;
    std::shared_ptr<const SlotHighlightImages> slotHighlightImages;
};
struct UserEditBindingPlan {
    using EditorComponentKeys=std::set<std::string,std::less<>>;
    std::string token, sceneId;
    std::uint64_t sceneGeneration{};
    std::set<std::string> installedDevelopmentHeads;
    nlohmann::json model;
    std::map<std::pair<std::string,std::string>,UserEditBinding> controls;
    // Same verified declarations, including read-only rows such as Studio files.
    std::map<std::pair<std::string,std::string>,UserEditBinding> editorBindings;
    std::map<std::pair<ObjectId,std::string>,std::vector<std::pair<std::string,std::string>>> objectControls;
    std::set<ObjectId> editWorkspaceMembers;
    std::map<ObjectId,edit_mode::ObjectOrigin> editModeSources;
    std::set<ObjectId> studioDraftSources;
    std::map<ObjectId,std::string> editModeOwners;
    std::map<std::string,std::shared_ptr<const edit_mode::InstancePolicy>> editModePolicies;
    std::map<std::string,EditorComponentKeys> editorComponentsByInstance;
    std::string editorAuthoringInstance;
    std::map<std::string,std::shared_ptr<const UserEditVerifiedInstance>> verifiedInstances;
    bool locallyProjected{};
    bool usesSlotEditor(ObjectId id) const;
    const EditorComponentKeys& editorComponentsFor(ObjectId id) const;
    const nlohmann::json* editorLayoutFor(const SceneSnapshot&,ObjectId id,bool requireEditor=true) const;
    const edit_mode::PrefabDefinition* editorPrefabFor(ObjectId id) const;
};
struct UserEditControlValue {
    std::string instanceId, controlId;
    nlohmann::json value;
};

inline bool isSceneOption(const UserEditBindingPlan& plan,const std::string& instanceId,const std::string& controlId) {
    const auto binding=plan.controls.find({instanceId,controlId});
    return binding!=plan.controls.end() && binding->second.declaration.value("sceneOption",false);
}

struct UserEditPatch {
    HRESULT code{S_OK};
    std::wstring message;
    nlohmann::json value;
    std::vector<SavedObject> objects;
    std::optional<ImageVisualMap> imageVisuals;
    std::optional<std::string> libraryMetadata;
    std::string instanceId;
    nlohmann::json instance;
    std::vector<std::pair<std::string,nlohmann::json>> instances;
    bool changesInstance{}, requiresImagePreparation{}, requiresTextPreparation{};
    std::vector<UserEditControlValue> values;
};

// Pure, bounded field evaluation: no package reads, scene serialization or
// materialization. Callers acknowledge only after the display accepts the patch.
UserEditPatch evaluateUserEditBinding(const UserEditBindingPlan&,const SceneSnapshot&,
    std::string_view instanceId,std::string_view controlId,const nlohmann::json& value,
    bool allowComponentTemplate=false);
UserEditPatch evaluateObjectEditorResetBinding(const UserEditBindingPlan&,const SceneSnapshot&,
    const UserEditBinding&,const nlohmann::json& value,const std::optional<LaunchAction>&,bool keepPrefabValue=false);
nlohmann::json userEditBindingValue(const UserEditBinding&,const SceneSnapshot&,const UserEditBindingPlan* plan=nullptr);
bool objectEditorHasPrefabResetDefaults(const UserEditBindingPlan&,const SceneSnapshot&,ObjectId);
std::pair<double,double> objectEditorDefaultSize(const UserEditBindingPlan&,const SceneSnapshot&,ObjectId);
std::optional<ObjectEditorResetDefaults> objectEditorPrefabResetDefaults(const UserEditBindingPlan&,
    const SceneSnapshot&,ObjectId,bool english);
std::optional<ObjectEditorRefreshedImageDefault> objectEditorRefreshedImageDefault(const UserEditBindingPlan&,
    const SceneSnapshot&,std::string_view instanceId,ObjectId,const SavedImage& exactImage);
nlohmann::json objectEditorCommonResetValue(const SavedObject&,std::string_view field);
std::optional<double> objectEditorAuthoredBorderDensity(const UserEditBindingPlan&,const SceneSnapshot&,ObjectId);
std::optional<ImageVisualTransform> objectEditorAuthoredImageVisual(const UserEditBindingPlan&,
    const SceneSnapshot&,std::string_view instanceId,std::wstring_view imageKey);
std::shared_ptr<const UserEditBindingPlan> projectPortableEditBindings(const UserEditBindingPlan&,
    const SceneSnapshot& before,const SceneSnapshot& after,const ProbeState& candidate);
bool sameUserEditBindingAuthority(const UserEditBindingPlan&,const UserEditBindingPlan&);
const char* userEditObjectBindingDifference(const SavedObject&,const SavedObject&);
// External launch values never contain a HUD object action or command string.
nlohmann::json externalLaunchTargetValue(const LaunchAction&);
// Projection of an already-admitted target. The edit input parser still validates new values.
nlohmann::json externalLaunchTargetSnapshotValue(const LaunchAction&);
LaunchAction externalLaunchTargetAction(const nlohmann::json&);
bool userEditObjectExposed(const UserEditBindingPlan&,const SavedObject&);
bool userEditObjectExposed(const UserEditBindingPlan&,const SceneObject&);
struct ObjectEditorPublicGroup {
    const ObjectGroupComponent* group{};
    const edit_mode::InstancePolicy* policy{};
    const edit_mode::PrefabDefinition* recipe{};
};
std::optional<ObjectEditorPublicGroup> objectEditorPublicGroup(const UserEditBindingPlan&,const SceneSnapshot&,ObjectId);
std::map<ObjectId,edit_mode::ObjectOrigin> objectEditorVerifiedGroupOriginAdditions(
    const UserEditBindingPlan&,const SceneSnapshot&,ObjectId);
bool objectEditorPublicGroupDefaultTarget(const SceneSnapshot&,ObjectId templateId,ObjectId targetId);
bool objectEditorUsesSlot(const UserEditBindingPlan&,const SceneSnapshot&,ObjectId);
struct ObjectEditorSelection {
    struct SlotContent {
        ObjectId slot{};
        std::optional<ObjectId> item;
        bool occupied{},itemEditable{};
    };
    std::set<ObjectId> displayIds,slotIds,itemIds,itemSlotIds;
    std::map<ObjectId,SlotContent> slotContents;
    bool allGroups{},valid{},scopedSlots{},itemsEditable{true},publicCells{};
};
ObjectEditorSelection resolveObjectEditorSelection(const UserEditBindingPlan&,const SceneSnapshot&,
    const std::set<ObjectId>&,bool groupMembers=false);
bool objectEditorFieldHidden(const UserEditBindingPlan&,const SceneSnapshot&,ObjectId layoutId,
    std::string_view field,std::string_view target={});
nlohmann::json objectEditorModel(const UserEditBindingPlan&,const SceneSnapshot&,const std::set<ObjectId>&,
    bool groupMembers=false);
nlohmann::json objectEditorField(const UserEditBindingPlan&,const SceneSnapshot&,const std::set<ObjectId>&,
    std::string_view field,std::string_view target,bool groupMembers=false);
ObjectId objectEditorContentSlot(const SceneSnapshot&,ObjectId slotId);
std::optional<ObjectId> objectEditorSlotItem(const SceneSnapshot&,ObjectId contentSlotId);
bool objectEditorItemAllowed(const UserEditBindingPlan&,const SavedObject&);
bool objectEditorScopedChild(const UserEditBindingPlan&,const SceneSnapshot&,const SavedObject&);
UserEditPatch evaluateUserEditBatch(const UserEditBindingPlan&,const SceneSnapshot&,
    const nlohmann::json& targets,const nlohmann::json& value,const std::set<ObjectId>& selectionIds,
    std::string_view editorTarget={},bool groupMembers=false);
UserEditPatch evaluateObjectEditorField(const UserEditBindingPlan&,const SceneSnapshot&,
    const nlohmann::json& resolvedRow,const nlohmann::json& value);
} // namespace hud
