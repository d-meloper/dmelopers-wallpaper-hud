#pragma once
#include "object_editor.hpp"
#include "project_property.hpp"
#include "native/field_edit.hpp"
#include "core/object_sorting.hpp"
#include "slot_item_component_edit.hpp"
#include "copy_image_component_edit.hpp"
#include "batch_component_edit.hpp"
#include "native/domains/scene/component_contract.hpp"
#include "native/domains/assets/asset_script_edit.hpp"
#include <functional>
#include <optional>
#include <set>
#include <type_traits>
#include <variant>

namespace hud {
// Native in-process edits. Adapters convert input with parseProjectProperty;
// property patches resolve only that field against the latest native value.
struct ProjectCreateObject { std::optional<ComponentType> initialComponent; std::optional<ObjectId> parent{std::nullopt}; };
enum class IndicatorBarStyle { Air, Armor, Food, Heart, Experience };
struct ProjectCreateIndicatorBar { IndicatorBarStyle style{IndicatorBarStyle::Heart}; };
struct ProjectSetIndicatorBar { IndicatorBarComponent value; std::optional<std::int32_t> updateMs; };
struct ProjectSetIndicatorBarManualPercent { double value{}; };
// Copies the exact target and all descendants with fresh runtime IDs and shared
// immutable resources. The copy is offset down-right. No parent means a new root.
struct ProjectDuplicateObject { std::optional<ObjectId> parent{std::nullopt}; };
struct ProjectRemoveObjects {};
// Global scene history; no object targets. Completion uses the normal receipt.
struct ProjectUndo {};
struct ProjectRedo {};
struct ProjectConfigureObject { ObjectEdit value; };
struct ProjectSetObjectSize { double width{},height{}; };
struct ProjectSetTransform { double x{},y{},scale{1}; std::optional<double> rotation; };
struct ProjectCentreObject {};
struct ProjectSetActive { bool value{}; };
struct ProjectSetDragEnabled { bool value{}; };
struct ProjectSetDragSnapAlways { bool value{}; };
struct ProjectSetBehindDesktopIcons { bool value{}; };
struct ProjectSetOutline { bool value{}; };
struct ProjectSetPosition { ObjectPosition value{}; };
struct ProjectSetLoadOrder { std::int64_t value{}; };
using ProjectSetOrderInLayer=ProjectSetLoadOrder;
// One atomic scene edit with explicit per-ID absolute orders. No object targets;
// assignments own the scope and context is the exact current scene revision.
struct ProjectSetOrdersInLayer { std::vector<ObjectOrderAssignment> assignments; };
// Intent-based scene ordering; native expands InputGroup members atomically.
struct ProjectReorderObjects { ObjectReorderOperation operation{ObjectReorderOperation::Forward}; };
// Complete direct-child mapping for one container. Exact scene context and
// Commit intent are required; no implicit selection participates.
struct ProjectSetSlotItemComponents {
    ObjectId containerId{};
    std::vector<SlotItemComponentPair> pairs;
};
// Copies one source image component to request.targets. A container may pin
// direct-child membership and complete sibling coverage. The current scene
// revision and Commit intent are required with an objectId-0 context.
struct ProjectCopyImageComponent {
    ObjectId sourceId{};
    std::optional<ObjectId> containerId;
    bool requireCompleteSiblingScope{};
};
struct ProjectSetSortingLayer { SortingLayer value{SortingLayer::Desktop}; };
struct ProjectSetImage { std::wstring path; }; // Empty path clears the image.
struct ProjectSetImageFilterMode { ImageFilterMode value{ImageFilterMode::Smooth}; };
struct ProjectSetImageNineSlice { ImageNineSlice value; };
struct ProjectPatchImageNineSlice { ImageNineSlicePatch value; };
struct ProjectPatchImageShadow { ImageShadowPatch value; };
struct ProjectSetPlayback { double speed{1}; };
struct ProjectSetObjectGrid { ObjectGroupComponent value; };
using ProjectSetSlotGrid=ProjectSetObjectGrid;
struct ProjectSetHoverTargets { std::vector<ObjectId> targets; };
struct ProjectSetRectangle { std::optional<RectangleComponent> value; };
struct ProjectSetClickAction { std::optional<LaunchAction> value; };
struct ProjectCreateText { TextComponent value; std::optional<ObjectId> parent{std::nullopt}; };
struct ProjectSetText { std::optional<TextComponent> value; };
struct ProjectPatchText { TextPatch value; };
struct ProjectSetChildSize { std::optional<ChildSizeComponent> value; };
struct ProjectEditComponent { ComponentType type; ComponentOperation operation; ComponentValue value{}; std::optional<std::int32_t> updateMs; };
struct ProjectSetSlotSourceLink { bool enabled{}; };
using ProjectEditAssetScript=AssetScriptEdit;
using ProjectEditValue=std::variant<ProjectCreateObject,ProjectCreateIndicatorBar,ProjectSetIndicatorBar,ProjectSetIndicatorBarManualPercent,ProjectDuplicateObject,ProjectRemoveObjects,ProjectUndo,ProjectRedo,
    ProjectConfigureObject,ProjectSetObjectSize,ProjectSetTransform,ProjectCentreObject,ProjectSetActive,ProjectSetDragEnabled,ProjectSetDragSnapAlways,ProjectSetBehindDesktopIcons,
    ProjectSetOutline,ProjectSetPosition,ProjectSetLoadOrder,ProjectSetImage,ProjectSetImageFilterMode,ProjectSetImageNineSlice,ProjectPatchImageNineSlice,ProjectPatchImageShadow,
    ProjectSetPlayback,ProjectSetSlotGrid,ProjectSetHoverTargets,ProjectSetSortingLayer,
    ProjectSetRectangle,ProjectSetClickAction,ProjectPatchProperty,ProjectCreateText,ProjectSetText,ProjectPatchText,
    ProjectEditComponent,ProjectSetSlotSourceLink,
    ProjectSetOrdersInLayer,ProjectSetSlotItemComponents,ProjectCopyImageComponent,ProjectBatchComponentEdit,
    ProjectSetChildSize,ProjectEditAssetScript,ProjectReorderObjects>;
struct ProjectEditRequest {
    // Accepted edits use these exact IDs as the native command selection.
    // Creation supplies no targets; single-object edits supply exactly one.
    std::set<ObjectId> targets;
    ProjectEditValue value;
    // UI drafts capture this once. Same-scene independent commits may advance
    // generation; scene replacement, object deletion and future revisions reject.
    std::optional<FieldTarget> context;
    FieldEditIntent intent{FieldEditIntent::Commit};
    // Explicit destination for newly authored objects. An existing
    // asset workspace never guesses ownership from object names or parents.
    std::string assetScriptId;
};
enum class ProjectEditPhase { Rejected, Applied, Queued, Preview };
struct ProjectEditResult {
    HRESULT code{E_FAIL};
    ProjectEditPhase phase{ProjectEditPhase::Rejected};
    // Applied means accepted by the native display path, not durable storage.
    // Queued image/slot work completes through the existing loader/state events.
    bool durable{};
    std::wstring message;
    FieldTarget receipt;
};
using ProjectEditHandler=std::function<ProjectEditResult(const ProjectEditRequest&)>;
// Query a receipt without retaining an unbounded per-keystroke callback queue.
// Applied/Queued is not durable. The native owner outlives editor windows.
using ProjectEditCompletion=std::function<ProjectEditResult(const FieldTarget&)>;
}
