#include <windows.h>
#include <windowsx.h>
#include <climits>
#include <numeric>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include <array>
#include <charconv>
#include <cstdio>
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
#endif
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <memory>
#include <numbers>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
#include <atomic>
#include <thread>
#include "content/public_catalog_service.hpp"
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
#include "native/domains/app_update/app_update.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "native/domains/settings/support_log.hpp"
#include "native/user_profile_paths.hpp"
#include "update_outcome.hpp"
#endif

#include "core/object.hpp"
#include "core/scene.hpp"
#include "core/activation.hpp"
#include "core/object_sorting.hpp"
#include "image.hpp"
#include "image_assets.hpp"
#include "scene_image_source_policy.hpp"
#include "resource_fallback.hpp"
#include "audio_assets.hpp"
#include "native/domains/audio/audio_system.hpp"
#include "native/domains/scene/scene_object.hpp"
#include "native/domains/scene/item_tooltip_presentation.hpp"
#include "native/domains/scene/child_size.hpp"
#include "native/domains/scene/scene_runtime.hpp"
#include "native/domains/rendering/scene_presentation.hpp"
#include "native/domains/animation/animation_loop_clip.hpp"
#include "native/domains/particles/particle_effect_runtime.hpp"
#include "native/domains/particles/particle_system.hpp"
#include "asset_particle_context.hpp"
#include "native/domains/audio/audio_playlist_context.hpp"
#include "audio_playlist_json.hpp"
#include "native/domains/rendering/presentation_frame_cache.hpp"
#include "native/domains/rendering/rectangle.hpp"
#include "native/domains/rendering/text_scene.hpp"
#if WALLPAPER_HUD_STUDIO
#include "native/domains/editor/text_editor.hpp"
#endif
#if WALLPAPER_HUD_STUDIO
#include "native/domains/editor/image_editor.hpp"
#include "asset_resource_picker.hpp"
#endif
#include "native/domains/scene/slot_group_scene.hpp"
#include "native/domains/editor/object_editor.hpp"
#include "native/domains/editor/object_menu.hpp"
#include "hud_context_menu.hpp"
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "native/domains/editor/offscreen_placement.hpp"
#include "native/domains/editor/edit_mode_cut.hpp"
#include "native/domains/editor/edit_mode_shortcuts.hpp"
#include "native/domains/scene/detail_scene.hpp"
#include "native/domains/assets/detail_scene_thumbnail.hpp"
#include "native/domains/scene/detail_scene_runtime.hpp"
#include "native/domains/scene/detail_scene_entrance.hpp"
#include "native/domains/editor/edit_mode_slot_item_delete.hpp"
#include "native/domains/editor/edit_mode_slot_item_eject.hpp"
#include "asset_edit_creation.hpp"
#if !WALLPAPER_HUD_STUDIO || !HUD_DISTRIBUTION_BUILD
#endif
#include "native/domains/editor/object_editor_window.hpp"
#include "editor_window_utils.hpp"
#include "native/domains/editor/object_editor_thumbnail.hpp"
#include "native/domains/editor/object_editor_composed_preview.hpp"
#include "native/domains/editor/image_shadow_fields.hpp"
#include "native/domains/editor/object_editor_image_style_patch.hpp"
#include "native/domains/editor/object_editor_section_paste.hpp"
#include "native/domains/editor/object_group_count_preview.hpp"
#include "native/domains/rendering/image_visual_transform.hpp"
#if WALLPAPER_HUD_STUDIO
#include "project_status_panel.hpp"
#include "asset_particle_panel.hpp"
#include "studio_particle_presets.hpp"
#include "particle_emitter_json.hpp"
#include "asset_particle_authoring.hpp"
#include "asset_quick_panel.hpp"
#include "hud_pack_quick_panel.hpp"
#endif
#include "native/domains/editor/project_edit_api.hpp"
#include "indicator_bar_controller.hpp"
#include "indicator_bar_presentation.hpp"
#include <tuple>
#if WALLPAPER_HUD_STUDIO
#include "block_skin.hpp"
#include "project_root.hpp"
#endif
#include "number.hpp"
#include "native/domains/rendering/renderer.hpp"
#include "native/domains/rendering/image_display_cache.hpp"
#if WALLPAPER_HUD_STUDIO
#include "telemetry.hpp"
#endif
#if WALLPAPER_HUD_STUDIO
#include "drag_monitor.hpp"
#endif
#include "launch_picker.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/domains/persistence/persistence_system.hpp"
#include "scene_opening.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/editor/object_component_edit.hpp"
#include "native/domains/editor/slot_item_component_edit.hpp"
#include "native/domains/editor/copy_image_component_edit.hpp"
#include "native/domains/editor/object_order_edit.hpp"
#include "native/domains/editor/scene_history.hpp"
#include "profile_transaction.hpp"
#include "startup_registration.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include "playback_driver.hpp"
#include "favorites.hpp"
#if WALLPAPER_HUD_STUDIO
#include "dev_session.hpp"
#include "resource_layer_custom_migration.hpp"
#include "setting_fields.hpp"
#endif
#include "native/domains/editor/selection_overlay.hpp"
#include "native/domains/editor/editor_ui.hpp"
#include "native/domains/scene/drag_snap_scene.hpp"
#include "native/domains/editor/group_outline.hpp"
#include "desktop_surface.hpp"
#include "desktop_surface_dpi.hpp"
#include "desktop_shell_watch.hpp"
#include "native/domains/rendering/monitor_playback_frames.hpp"
#include "native/domains/editor/edit_mode_overlay.hpp"
#include "native/domains/rendering/image_regions.hpp"
#include "native/domains/assets/library_service.hpp"
#include "native/domains/assets/builtin_asset_identity.hpp"
#include "native/domains/assets/preset_upload_session.hpp"
#include "settings_scene_inventory.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/domains/editor/interactive_edit_metrics.hpp"
#include "native/domains/editor/user_edit_preparation_system.hpp"
#include "native/domains/editor/user_edit_geometry.hpp"
#include "native/domains/editor/scene_resize_gesture.hpp"
#include "native/domains/editor/scene_rotation_gesture.hpp"
#include "native/domains/editor/scene_transform_edit.hpp"
#include "native/domains/editor/resize_geometry.hpp"
#include "command_line.hpp"
#include "runtime_requirements.hpp"
#include "logging_system.hpp"
#include "hud_build_info.hpp"
#if WALLPAPER_HUD_STUDIO
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
#error "Studio native code cannot be compiled for the user host."
#else
#include "studio_bootstrap_contract.hpp"
#endif
#endif
#include "monitor_environment.hpp"
#include "native/domains/settings/settings_window.hpp"
#include "systems/project_utility_system.hpp"
#include "systems/project_system.hpp"
#include "native/domains/scene/input_system.hpp"
#include "native/domains/scene/action_system.hpp"
#include "systems/desktop_surface_system.hpp"
#include "native/domains/scene/slot_presentation_system.hpp"
#include "managers/clock_manager.hpp"
#include "native/domains/scene/selection_manager.hpp"
#include "native/domains/scene/scene_manager.hpp"
#include "native/domains/scene/slot_manager.hpp"
#include "managers/highlight_manager.hpp"
#include "native/domains/scene/item_manager.hpp"
#include "native/domains/scene/item_surface_presentation.hpp"
#include "resource.h"
#include "tray_icon.hpp"

#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
namespace probe_test { class NativeProbeHost; }
#endif
namespace hud {
namespace {
constexpr UINT imageReady = WM_APP + 1;
constexpr UINT loaderStopped = WM_APP + 2;
#if WALLPAPER_HUD_STUDIO
constexpr UINT telemetryReady = WM_APP + 3;
constexpr UINT telemetryStopped = WM_APP + 4;
constexpr UINT monitorReady = WM_APP + 5, monitorResult = WM_APP + 6, monitorStopped = WM_APP + 7;
#endif
constexpr UINT launchReady = WM_APP + 8, launchStopped = WM_APP + 9;
constexpr UINT playbackReady = WM_APP + 30;
constexpr UINT assetCollectionReady = WM_APP + 31;
constexpr UINT selectionRefresh = WM_APP + 34;
constexpr UINT libraryReady = WM_APP + 35, settingsIntent = WM_APP + 36, trayMessage = WM_APP + 37;
constexpr UINT trayIconId=1;
constexpr UINT desktopChanged = WM_APP + 38;
constexpr UINT indicatorBarReady = WM_APP + 39;
constexpr UINT windowInputRefresh = WM_APP + 40;
constexpr UINT audioReady = WM_APP + 41, audioStopped = WM_APP + 42;
constexpr UINT loopHostRefresh = WM_APP + 43;
constexpr UINT editModeOverlayEvent = WM_APP + 44;
constexpr UINT offscreenPlacementReady = WM_APP + 45;
constexpr UINT objectEditorAppPickerReady = WM_APP + 47;
constexpr UINT desktopIconsReady = WM_APP + 50;
constexpr UINT desktopMenuRetargetReady = WM_APP + 51;
constexpr UINT fullscreenPlaybackChanged = WM_APP + 52;
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
constexpr UINT publicCatalogReady = WM_APP + 48;
constexpr UINT_PTR publicCatalogTimer = 9;
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
constexpr UINT appUpdateReady = WM_APP + 49;
constexpr UINT_PTR appUpdateTimer = 10;
#endif
const UINT taskbarCreatedMessage=RegisterWindowMessageW(L"TaskbarCreated");
constexpr int libraryOpenId=9001, trayExitId=9002, trayEditModeId=9007;
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
constexpr int trayRestartId=9008;
#endif
#if WALLPAPER_HUD_STUDIO
constexpr int historyUndoId=9003,historyRedoId=9004,refreshAssetResourcesId=9005,trayValidationId=9006;
#endif
constexpr UINT stateLoaded = WM_APP + 10, stateSaved = WM_APP + 11, stateStopped = WM_APP + 12;
#if WALLPAPER_HUD_STUDIO
constexpr int isolationId = 132;
constexpr int projectFpsId=162,projectFpsApplyId=163;
constexpr int settingsTabsId=187;
constexpr int detailId = 120, measurementId = 130, resetStatisticsId = 131;
constexpr int detailCount = 7;
#endif
constexpr UINT_PTR smokeTimer = 1;
constexpr UINT_PTR desktopRetryTimer = 2;
constexpr UINT_PTR desktopStackConfirmTimer = 3;
constexpr UINT_PTR interactiveSaveTimer = 4;
constexpr UINT_PTR sceneSettingsRefreshTimer = 5;
constexpr UINT_PTR canvasTransformPreviewTimer = 6;
constexpr UINT_PTR sceneButtonTooltipTimer = 7;
constexpr UINT_PTR offscreenPlacementTimer = 8;
constexpr UINT_PTR desktopIconRetryTimer = 11;
constexpr UINT_PTR fullscreenPlaybackTimer = 12;
constexpr UINT_PTR trayRetryTimer = 13;
constexpr UINT interactivePreparedMessage = WM_APP+91;
constexpr wchar_t controllerClass[] = L"DMeloper.WallpaperHUD.ImageProbe.Controls";
constexpr wchar_t imageClass[] = L"DMeloper.WallpaperHUD.ImageProbe.Image";
constexpr wchar_t desktopClass[]=L"DMeloper.WallpaperHUD.ImageProbe.Desktop";
constexpr wchar_t topmostClass[]=L"DMeloper.WallpaperHUD.ImageProbe.Topmost";
constexpr wchar_t selectionClass[]=L"DMeloper.WallpaperHUD.ImageProbe.Selection";
constexpr wchar_t sceneInputFocusClass[]=L"DMeloper.WallpaperHUD.ImageProbe.SceneInputFocus";
constexpr wchar_t normalInputClass[]=L"DMeloper.WallpaperHUD.ImageProbe.NormalInput";
constexpr wchar_t topmostInputClass[]=L"DMeloper.WallpaperHUD.ImageProbe.TopmostInput";
constexpr std::size_t noSelection=static_cast<std::size_t>(-1);

std::filesystem::path runningExecutablePath() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const auto size=GetModuleFileNameW(nullptr,buffer.data(),static_cast<DWORD>(buffer.size()));
        if (!size) throw HRESULT_FROM_WIN32(GetLastError());
        if (size<buffer.size()) return std::filesystem::path(std::wstring(buffer.data(),size));
        if (buffer.size()>=32768) throw HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
        buffer.resize(std::min<std::size_t>(buffer.size()*2,32768));
    }
}

std::filesystem::path runningExecutableDirectory() {
    return runningExecutablePath().parent_path();
}

#if WALLPAPER_HUD_STUDIO
#include "studio_profile_bootstrap.inl"
#endif

using project_utility::number;
using project_utility::text;
using project_utility::readNumber;
using project_utility::jsonString;
using project_utility::fixed;
using project_utility::metric;
using project_utility::gpuPercentText;
#if WALLPAPER_HUD_STUDIO
#include "studio_native_ui_helpers.inl"
#endif
} // namespace

class Probe {
    friend class ParticleSystem;
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    friend class ::probe_test::NativeProbeHost;
#endif
public:
    bool restartAfterShutdown() const { return closing_ && restartOnClose_; }
    Probe(HINSTANCE instance, std::wstring smokeImage, std::wstring smokeReport, bool disableGpuMetrics,
          std::wstring stateFile = {},std::wstring devResume = {}
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
          ,bool isolatedDesktopForTests=false,PersistenceSystem::BeforeWrite beforeWriteForTests={}
#endif
          )
        : instance_(instance), stateFile_(std::move(stateFile)), smokeImage_(std::move(smokeImage))
#if WALLPAPER_HUD_STUDIO
          ,smokeReport_(std::move(smokeReport)), disableGpuMetrics_(disableGpuMetrics),devResumeFile_(std::move(devResume))
#endif
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
          ,isolatedDesktopForTests_(isolatedDesktopForTests),beforeWriteForTests_(std::move(beforeWriteForTests))
#endif
          {
#if !WALLPAPER_HUD_STUDIO
        (void)smokeReport; (void)disableGpuMetrics; (void)devResume;
#endif
    }
    int run(int show);
    ProjectEditResult applyProjectEdit(const ProjectEditRequest& request);
    enum class ObjectAudioTrigger { Explicit, Click, DetailSceneOpen };
    AudioSubmitResult playObjectAudio(ObjectId id,AudioPlayOptions options={},ObjectAudioTrigger trigger=ObjectAudioTrigger::Explicit);
    bool handlesAudioClick(ObjectId id) const;
    bool applyOrdersInLayer(std::span<const ObjectOrderAssignment> assignments);
    bool applyReorderObjects(const std::set<ObjectId>& targets,ObjectReorderOperation operation);
    bool applySlotItemComponents(ObjectId containerId,std::span<const SlotItemComponentPair> pairs);
    bool applyCopyImageComponent(ObjectId sourceId,const std::set<ObjectId>& targetIds,
        std::optional<ObjectId> containerId,bool requireCompleteSiblingScope);
    bool applyBatchComponentEdit(const std::set<ObjectId>& targetIds,const ProjectBatchComponentEdit& edit,
        std::shared_ptr<const DecodedImage> decodedImage={});
    using PreviewKey=std::tuple<ObjectId,unsigned,unsigned>;
    std::vector<ProjectEditRequest> suspendProjectPreviews();
    void resumeProjectPreviews(std::vector<ProjectEditRequest> fields,const std::optional<PreviewKey>& completed={});
    void cancelProjectPreviews();
    ProjectEditResult cancelProjectPreview(const ProjectEditRequest& request);
    void beginProjectPreview();
    unsigned committedFps() const;
    HRESULT previewFps(const nlohmann::json& value,const std::string& owner="native");
    void cancelFpsPreview(const std::string& owner={});
    FieldTarget projectEditTarget(ObjectId id) const { return {workspaceSceneId_,workspaceGeneration_,workspaceEpoch_,id}; }
    ProjectEditResult projectEditCompletion(const FieldTarget& receipt) const;
    void consumeProjectCompletion(const FieldTarget& receipt);
    ProjectEditCompletion projectCompletions() { return [this](const FieldTarget& receipt) { return projectEditCompletion(receipt); }; }
    // The settings host may retain this callback only for this Probe's lifetime.
    ProjectEditHandler projectEditor() { return [this](const ProjectEditRequest& request) { return applyProjectEdit(request); }; }
private:
    ProjectEditResult applySceneHistory(bool redo,bool refreshEditor=true);
    ProjectEditResult applySceneHistoryRequest(bool redo,bool refreshEditor);
#if WALLPAPER_HUD_STUDIO
    void requestSceneHistory(bool redo);
    bool applyPreparedProjectOrder(const ProbeState& before,bool wasDirty,const ObjectOrderEditResult& edit);
#endif
    void refreshHistoryButtons();
    nlohmann::json sceneHistoryModel() const;
    bool sceneHistoryCommand(const nlohmann::json& command);
    ProjectEditResult finishProjectEdit(const ProjectEditRequest& request,ProjectEditResult result);
    void completeQueuedImage(std::uint64_t loaderGeneration,HRESULT code);
    void completeQueuedComposition(HRESULT code);
    void completeQueuedSave(const ProbeState& scene,HRESULT code);
    static LRESULT CALLBACK controlsProc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK imageProc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT controlsMessage(UINT message, WPARAM wp, LPARAM lp);
    LRESULT imageMessage(HWND window,UINT message, WPARAM wp, LPARAM lp);
    std::optional<LRESULT> studioControlQuery(UINT message,WPARAM wp,LPARAM lp);
    std::optional<LRESULT> studioControlMessage(UINT message,WPARAM wp,LPARAM lp);
    bool studioHasSelection() const;
    DiagnosticsStore* hostDiagnostics();
    void connectStudioRendererDiagnostics();
    void stopHostWorkers();
    bool hostWorkersStopped() const;
    void releaseHostWorkers();
    void prepareStudioLaunch();
    void positionStudioController();
    void startStudioTelemetry();
    void showStudioController(int show);
    void startStudioSmokeLoad();
    bool routeStudioMessage(MSG& message);
#if WALLPAPER_HUD_STUDIO
#endif
    void closeStudioEditors();
    void releaseStudioFonts();
    LRESULT handleHostSmokeTimer(WPARAM timer);
    bool prepareStudioLibraryPresentation();
    bool studioValidationFixture() const {
#if WALLPAPER_HUD_STUDIO
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
        if (isolatedDesktopForTests_ && studioValidationFixtureForTests_) return true;
#endif
        return !smokeImage_.empty();
#else
        return false;
#endif
    }
    bool studioValidationLive() const {
#if WALLPAPER_HUD_STUDIO
        return studioValidationOpen_ || studioValidationFixture();
#else
        return false;
#endif
    }
#if WALLPAPER_HUD_STUDIO
    void openStudioValidation();
    void hideStudioValidation();
    void restoreStudioValidationPreferences(const DevSession& session);
    void setSettingsTab(unsigned tab,bool save=true);
    void configureMeasurement(bool enabled, bool reset);
    SceneCounts sceneCounts() const;
    bool verifyMeasurementControls();
    bool verifyDetailToggles();
    void restoreIsolationUi();
    bool verifyIsolation();
#endif
    bool assetSceneActive() const;
    void refreshStudioLibraryPresentation(nlohmann::json& model,bool ready);
    void showStudioWorkspaceDecision(const LibraryWorkResult& result,const std::string& action);
    void clearStudioPreviewPresentation();
    bool studioLibraryContentTab() const;
    void enableStudioFpsFields(bool editable);
    void updateStudioIsolationControl();
    void disableStudioIsolationControls();
    void resetStudioIsolationControl();
    void showStudioFpsValue(unsigned fps);
    void refreshStudioFpsField(unsigned fps);
    void refreshStudioFpsReceipt(bool saved);
    void createControls();
    bool canRefreshAssetResources() const;
    void refreshCurrentAssetResources();
    void layout(bool controllerGeometry=false);
    void refreshScreen();
    void configureDesktopPlayback();
    void refreshDesktopPlayback();
    void synchronizeDisplayPlayback(const TransformMap& world,ScenePresentation::Clock::time_point now);
    bool suppressScenePresentation();
    void information();
    void telemetryInformation();
    void resizeForDetails(bool controllerGeometry=false);
    bool applyOutlineToggle(bool enabled);
    void configureIsolation(bool enabled);
    void isolationReadiness();
    bool beginIsolatedDrag();
    void endIsolatedDrag(bool canceled);
    void fields();
    void dragFields(bool finished=false);
    void status(std::wstring value);
#if WALLPAPER_HUD_STUDIO
    ImageEditResult chooseImageFor(FieldTarget target,const wchar_t* title,HWND owner);
    ImageEditResult chooseAssetImageSource(const std::set<ObjectId>& targets,const FieldTarget& target,HWND owner);
    ImageEditResult bindAssetImageSource(const std::set<ObjectId>& targets,const FieldTarget& target,const std::filesystem::path& path);
#endif
    void highlightFields();
#if WALLPAPER_HUD_STUDIO
    bool applyHoverTargets(std::vector<ObjectId> targets);
#endif
    using PresentationStart=std::optional<ScenePresentation::Clock::time_point>;
    bool updateHoverCalls(ObjectEvent event,PresentationStart* hoverStartedAt=nullptr,
        std::optional<PresentedHoverItem> displayed={});
    PresentedHoverItem sceneHoverItem(ObjectId surface,const SceneHierarchy& hierarchy,
        const SlotPresentationView& slots,const TransformMap& world) const;
    bool refreshItemTooltip(ObjectId receiver,const TransformMap& world,PresentationStart* hoverStartedAt);
    std::vector<ItemTooltipPaintScope> itemTooltipPaintScopes(const SceneHierarchy& hierarchy,
        const SlotPresentationView& slots,const TransformMap& world) const;
    bool resetHoverCalls(bool resetActive=true);
    bool synchronizeHoverBindings();
    bool advanceHoverReleases(HighlightManager::Clock::time_point now);
    void actionFields();
    const SceneObject* inspectorSlotGroup();
    const SceneObject* selectedSlotGrid();
    const SceneObject* editableImageObject();
    bool maintainSlots();
    bool loadMissingSlotImages(const std::set<ObjectId>& deletedObjects={});
    void activateObject(std::uint64_t id,const detail_scene::TransitionInput* detailInput=nullptr);
    bool clickActionAllowed(ObjectId id) const;
    void dispatchReleasedClick(std::optional<ObjectId> released,std::optional<ObjectId> markedPress,
        const std::optional<detail_scene::TransitionInput>& detailInput);
    void releasedObjectClick(ObjectId id,const detail_scene::TransitionInput* detailInput);
    using Hit=PointerTarget;
    struct PointerQueryContext {
        std::shared_ptr<const SlotPresentationView> slots;
        std::shared_ptr<const TransformMap> world;
        const SceneHierarchy* hierarchy{};
        InputExclusionView exclusions;
        bool ready{};
    };
    struct ObjectEditorClick {
        HWND window{};
        ObjectId object{},surface{};
        std::uint64_t epoch{};
        Point point;
        DWORD time{};
    };
    struct EditGroupClick {
        edit_mode::EditGroupId group;
        ObjectId anchor{};
        Point point;
        std::optional<PublicObjectGroupClickSelection> bundle;
        std::optional<ObjectId> pressedMember;
    };
    struct PublicGroupGapClick {
        ObjectId group{};
        Point origin;
    };
    struct PointerGestureSelection {
        std::string scene;
        std::uint64_t epoch{};
        InteractionMode mode{InteractionMode::Normal};
        bool active{},modifier{},clearSelectionOnClick{};
        std::optional<ObjectId> target,clickSelection;
        std::optional<EditGroupClick> editGroupClick;
        std::optional<PublicObjectGroupClickSelection> publicGroupClick;
        std::optional<PublicGroupGapClick> publicGroupGap;
        std::optional<ObjectEditorClick> objectEditorClick;
        std::optional<detail_scene::CanvasPress> detailClick;
        HWND detailClickCapture{};
        std::optional<Point> marqueeOrigin;
        Point dragThreshold;
    };
    PointerGestureSelection makePointerGesture(bool modifier) const;
    template<class Visitor> void visitPublicGroupGaps(Visitor&& visit) const;
    std::optional<ObjectId> emptyPublicGroupGapAt(Point point) const;
    bool completePublicGroupGapClick(Point point);
    std::optional<PublicObjectGroupClickSelection> preparePublicGroupClick(ObjectId surface,ObjectId admitted) const;
    bool completePublicGroupClick(std::optional<ObjectId> clicked,std::optional<ObjectId> releasedSurface);
    bool pointerGestureCurrent(const PointerGestureSelection& gesture) const;
    bool exactPointerGesture() const;
    void resetPointerSelectionGestures();
    std::optional<ObjectEditorClick> completeObjectEditorClick(std::optional<ObjectId> object,
        std::optional<ObjectId> surface);
    PointerQueryContext preparePointerQuery(const std::set<ObjectId>* ignored=nullptr) const;
    std::optional<std::size_t> hitObject(Point point,Hit purpose=Hit::Any,const std::set<ObjectId>* ignored=nullptr,
        bool exposureFilter=true,InputSystem::PresentedHit* presentedHit=nullptr,bool selectionModifier=false,
        const PointerQueryContext* prepared=nullptr) const;
    bool capturesPointer(Point point,const PointerQueryContext* prepared=nullptr,
        InputSystem::PointCoverage coverage=InputSystem::PointCoverage::Body) const;
    bool admitsDesktopPointer(std::size_t physical,Point point) const;
    std::optional<ObjectId> hoverContinuationSlot() const;
    bool canRehitNormalHover() const;
    std::optional<ObjectId> hoverTargetAt(Point point,std::optional<ObjectId>* physical=nullptr) const;
    bool hoverTargetChanged(Point point) const;
    std::optional<std::size_t> hitEditInput(Point point,InputSystem::PresentedHit& presentedHit,bool* covered=nullptr,
        const PointerQueryContext* prepared=nullptr,std::optional<ObjectId>* groupBody=nullptr) const;
    std::optional<std::size_t> hitContextMenuInput(Point point,InputSystem::PresentedHit& presentedHit,
        bool* groupBody=nullptr) const;
    bool editModeMember(ObjectId id) const;
    enum class HoverResetReason { Cancel, SurfaceChange };
    bool clearNormalHover(HoverResetReason reason=HoverResetReason::Cancel,bool deferRepaint=false);
    bool updatePointerHover(Point point,bool passiveMove=false);
    bool resumePointerHover(PresentationStart& hoverStartedAt);
    void forgetNormalHover(ObjectId id);
    bool objectEvent(ObjectEvent event,PresentationStart* hoverStartedAt=nullptr);
    void startParticleEffect(ObjectId id);
    bool advanceParticleEffect(ParticleEffectRuntime::Clock::time_point now,bool commit=false);
    void cancelParticleEffect(bool refresh=false);
    void synchronizeParticleImages();
    bool receiveParticleImage(const ImageResult& result);
#if WALLPAPER_HUD_STUDIO
    void refreshParticlePanel();
    void particlePanelCommand(const StudioParticlePanel::Request& request);
    nlohmann::json particleStudioState() const;
    void restoreParticleStudioState(const std::wstring& encoded);
#endif
#if WALLPAPER_HUD_STUDIO
    bool canAllocateObjects(std::size_t count);
#endif
#if WALLPAPER_HUD_STUDIO
    bool newObject(std::optional<ComponentType> initialComponent,std::optional<TextComponent> initialText=std::nullopt,
        std::optional<ObjectId> parent=std::nullopt,bool keepSelection=false);
#endif
    bool applyText(const std::optional<TextComponent>& value);
    bool patchText(const TextPatch& patch);
    void openTextEditor();
    void refreshTextEditor();
    bool patchImageShadow(const ImageShadowPatch& patch);
    bool setImageFilterMode(ImageFilterMode value);
    bool setImageNineSlice(const ImageNineSlice& value);
    bool patchImageNineSlice(const ImageNineSlicePatch& patch);
    void openImageEditor(const FieldTarget& target,bool requireViewedTarget=true);
    void followImageEditorSelection(bool sceneSelection=false);
    void refreshImageEditor();
    bool configureObject(const ObjectEdit& value);
    bool resolveLiveChildSizes(ChildSizeLinkPolicy policy=ChildSizeLinkPolicy::RejectInvalid);
    void refreshStudioChildSizeEditor(const std::set<ObjectId>& changed);
    bool installSizedObject(SceneObject object);
    bool applyObjectSize(ObjectId id,double width,double height);
    bool applyChildSize(const std::optional<ChildSizeComponent>& value);
    bool applyProjectProperty(const ProjectPatchProperty& patch,std::optional<ObjectId> targetId=std::nullopt);
    bool clearImage();
#if WALLPAPER_HUD_STUDIO
    bool addSlot(std::optional<ObjectId> parent=std::nullopt);
#endif
    void load(std::wstring path,std::optional<ObjectId> target={});
    void receiveImage();
    bool handleStudioDecodeProbe(const std::shared_ptr<const DecodedImage>& image);
    void receiveState();
    void restoreNextImage(bool failed = false);
    void prepareRestoreGroups();
    void restoreGroupChanged(ObjectId root);
    void saveState(bool lightweightUi=false);
    bool synchronizeAssetScriptState(const std::set<ObjectId>& deletedObjects={});
    void queueStateSave();
    void acceptDurableScene(const ProbeState& scene,const SceneEditSystem::Images& images,bool remember=true,
        const SceneSnapshot::Ref& prepared={},std::optional<SceneEditSystem::SelectionChange> selection={});
    void receiveSavedStates();
    bool interactiveUserEditCommand(const nlohmann::json& command,bool appSettingsSource);
    struct InteractiveHistoryReplay {
        SceneSnapshot::Ref snapshot;
        bool redo;
        bool refreshEditor;
    };
    HRESULT applyInteractiveUserEdit(UserEditPatch patch,const nlohmann::json& command,
        const SceneEditSystem::Images& preparedImages={},std::optional<InteractiveHistoryReplay> replay={});
    void updateInteractiveUserEdit(nlohmann::json values=nlohmann::json::array(),bool refreshEditor=true,
        std::optional<bool> refreshWorkspace={},nlohmann::json imageStyleDelta={});
    void decorateInteractiveUserEdit(nlohmann::json& model,bool studioScripts=false) const;
    std::optional<bool> updateInteractiveWorkspaceDirty();
    void queueInteractiveSave(bool force=false);
    bool deferForInteractiveSave(const nlohmann::json& command,bool appSettings=false,bool installedPrefab=false);
    void finishInteractiveBarrier();
    void installInteractiveBindings(std::shared_ptr<const UserEditBindingPlan> bindings,bool settleInsertions=false,
        bool refreshSelectedScene=true);
    UserEditPreparationSystem& ensureInteractivePreparation();
    void queueInteractivePreparation(const nlohmann::json& command,const UserEditPatch& patch,
        std::optional<UserEditPreparationSystem::ProjectImageSource> projectImageSource={});
    void receiveInteractivePreparation();
    bool installInteractivePreparedText(SceneObject& object,const nlohmann::json& command);
    void refreshAssetPins();
    ProbeState workspaceSnapshot() const;
    void openSettings();
#if WALLPAPER_HUD_STUDIO
    void prepareStudioStartup();
    void openAssetScriptFile(const std::string& scriptId,const FieldTarget& target);
#endif
    void updateSettings(bool refreshEditor=true);
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    bool routePublicCatalogCommand(const nlohmann::json& command,bool presetStep=false);
    void startRecommendedAssets();
    void finishPublicPresetFlow(const char* status, const std::string& error={}, nlohmann::json diagnostics={},
        std::optional<HRESULT> nativeCode={});
    nlohmann::json publicCatalogUiOperation() const;
    nlohmann::json publicCatalogModel(bool includeSnapshot) const;
    void receivePublicCatalogWork();
    bool publicCatalogEnabled() const;
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    void receivePublicCatalogInstallResult(const LibraryWorkResult& result);
    bool routeAppUpdateCommand(const nlohmann::json& command);
    nlohmann::json appUpdateModel() const;
    void receiveAppUpdateWork();
    void rejectAppUpdateShutdown(const char* errorCode, const char* status="failed");
    bool permitAppUpdateShutdown();
#endif
    void updateSettingsAfterSceneEdit(bool refreshEditor=true);
    void settingsCommand(nlohmann::json command,bool appSettingsSource=false,bool resumeObjectLibrarySave=false,
        bool installedPrefabPlacement=false);
    struct ObjectLibrarySavePrompt {
        std::string token,scene,suggestedName;
        std::uint64_t epoch{},generation{},detailRevision{};
        std::set<ObjectId> targets,visibleSelection;
        bool previewPending{};
        std::shared_ptr<ImageDetailsPreviewPixels> preview;
        std::optional<nlohmann::json> saveAfterPreview;
    };
    std::optional<ObjectLibrarySavePrompt> objectLibrarySavePrompt_;
    bool objectLibraryEnglish() const;
    const nlohmann::json* objectLibraryRows() const;
    bool objectLibrarySourceReady() const;
    bool objectLibrarySceneAdmitted() const;
    bool objectLibrarySaveCurrent() const;
    void beginObjectLibrarySave(const std::set<ObjectId>& targets,bool grouped);
    nlohmann::json objectLibraryPlacement(std::optional<Point> cursor) const;
    void recordObjectLibraryPreview(const std::array<std::vector<RenderItem>,sceneSurfaceCount>& layers) noexcept;
    void finishObjectLibraryPreview();
    bool settingsScenePageOpen() const;
    bool detailSceneSwitchReady() const;
    nlohmann::json detailSceneSettingsModel() const;
    struct DetailSceneThumbnail {
        ObjectId id{};
        std::uint64_t generation{};
        std::shared_ptr<ImageDetailsPreviewPixels> pixels;
    };
    std::optional<DetailSceneThumbnail> captureDetailSceneThumbnail(ObjectId id);
    std::shared_ptr<ImageDetailsPreviewPixels> captureSceneThumbnail(std::optional<ObjectId> detail={});
    void queueDetailSceneThumbnail(DetailSceneThumbnail thumbnail);
    void flushDetailSceneThumbnails();
    void refreshDetailSceneThumbnails();
    void detailSceneThumbnailCommand(const nlohmann::json& command);
    bool receiveDetailSceneThumbnail(const LibraryWorkResult& result);
    void detailSceneSettingsCommand(const nlohmann::json& command);
    bool settleDetailSceneSettingsSave(std::string_view scene={},std::uint64_t generation=0,HRESULT code=S_OK);
    detail_scene::TransitionInput detailSceneInput(detail_scene::TransitionSource source) const;
    bool detailSceneInputCurrent(const detail_scene::TransitionInput& input) const;
    bool detailSceneCanvasPointAdmitted(Point point) const;
    bool switchDetailScene(const detail_scene::TransitionInput& input,std::optional<std::wstring_view> name,
        std::optional<bool> requestedEditMode={});
    std::optional<ObjectId> activeDetailSceneId() const;
    struct DetailOpenEffect { ObjectId id{};bool particles{},audio{}; };
    std::optional<DetailOpenEffect> spongeDetailOpenEffect(ObjectId detail) const;
    const Object* detailOpenPlaybackPose(ObjectId source,DetailOpenPlayback opening,
        const TransformMap& world,ComponentType playback) const;
    bool detailSceneEditAdmits(ObjectId id) const;
    const detail_scene::Registry& liveDetailSceneRegistry() const;
    DetailSceneDisplay detailSceneDisplay() const;
    bool isDetailSceneBackdrop(ObjectId id) const;
    std::wstring detailSceneCloseLabel(ObjectId id) const;
    std::wstring detailSceneOpenLabel(ObjectId id) const;
    std::optional<ObjectId> detailSceneMenuTarget(ObjectId surface) const;
    std::optional<std::pair<ObjectId,ObjectId>> detailSceneMenuBinding(ObjectId receiver,std::optional<ObjectId> surface) const;
    void openDetailSceneBackdropMenu(ObjectId id,Point point);
    bool settingsSceneOption(const std::string& instance,const std::string& control);
    const SettingsSceneInventoryView& settingsSceneInventory();
    void queueSceneSettingsRefresh(bool full=false);
    void flushSceneSettingsRefresh();
    void applyStartupContent();
    bool packWorkspace() const;
    void requestLibrarySnapshot(bool force=false);
    bool librarySceneBusy() const { return libraryBusy_ && libraryBusyWritesScene_; }
    bool sceneInputBlockedByLibrary() const {
        return pendingEditModeCutPlacement_ || (editMode_?librarySceneBusy():libraryBusy_);
    }
    HRESULT queueSettingField(nlohmann::json command);
    void queueNavigation(nlohmann::json navigation);
    void dispatchEnvironment();
    bool receiveEnvironment(LibraryWorkResult& result);
    void refreshFieldOperations();
    void bindNativeFields();
    void receiveLibrary();
    void resumeInstalledPrefabPlacement();
    HRESULT applyObjectLibraryPlacement(const LibraryWorkResult& result);
    void restoreObjectLibraryPlacement(const ProbeState* scene=nullptr,const SceneEditSystem::Images* images=nullptr);
    struct EditModeScenePresentation {
        const SceneSnapshot& snapshot;
        const SceneEditSystem::EditSelection& selection;
        std::shared_ptr<const UserEditBindingPlan> bindings;
        std::map<ObjectId,std::string> unbound;
        std::optional<bool> editMode;
        std::optional<ExplicitInstanceSelection> explicitInstance;
    };
    bool synchronizeEditModeScene(EditModeScenePresentation& presentation);
    HRESULT applyLibraryScene(ProbeState scene,const std::map<std::wstring,std::shared_ptr<const DecodedImage>>& images,
        bool replaceTarget=true,bool restoreEditMode=false,const ProbeState* liveBefore=nullptr,
        const LibraryPreparedTexts* preparedTexts=nullptr,EditModeScenePresentation* editPresentation=nullptr,
        std::optional<ObjectId> restoreDetail={},bool presetReplacement=false);
    HRESULT applyUserEditScene(ProbeState scene,const std::map<std::wstring,std::shared_ptr<const DecodedImage>>& images,
        const ProbeState* baseline=nullptr,const LibraryPreparedTexts* preparedTexts=nullptr,
        EditModeScenePresentation* editPresentation=nullptr);
    HRESULT applyUserEditSceneAgainst(ProbeState scene,const SceneEditSystem::Images& images,
        const ProbeState& before,const ProbeState* baseline=nullptr,const LibraryPreparedTexts* preparedTexts=nullptr,
        EditModeScenePresentation* editPresentation=nullptr);
    bool resolveWorkspaceDrafts();
    void createTray();
    void handleTrayNotification(WPARAM wp,LPARAM lp);
    void stateUi(bool enabled);
    bool place(Object value);
    bool placeObject(ObjectId id,Object value);
    bool placeWorld(ObjectId id,Object value);
    std::shared_ptr<const TransformMap> worldTransforms(bool includeInactive=false) const;
    void rebaseScene(const TransformMap& world,const ObjectGraph& previousGraph);
    struct ImageVisualRefresh { std::span<const ObjectId> stableRasters; };
    enum class SceneSync { Full, Hover, Playback, RuntimeFrameOnly, EditorPreview, DetailSceneTransition, DisplayRaster };
    void requestDisplayRaster();
    void receiveDisplayRaster(ImageDisplayResult result);
    bool synchronizeScene(SceneSync mode=SceneSync::Full,std::optional<ImageVisualRefresh> imageVisualRefresh={},
        PresentationStart hoverStartedAt={},std::optional<ObjectId> automaticEntrance={});
    std::vector<TransitionProfile> detailEntranceProfiles(ObjectId detail,const TransformMap& world);
    HRESULT previewObjectGroupCount(ObjectId id,unsigned countX,unsigned countY,std::string owner);
    void clearObjectGroupCountPreview(bool repaint=true);
    ObjectGroupCountPreview* activeObjectGroupCountPreview();
    std::optional<PixelRect> paintObjectGroupCountPreview(ObjectGroupCountPreview& preview,const TransformMap& liveWorld,
        const SlotPresentationView& liveSlots,std::array<std::vector<RenderItem>,sceneSurfaceCount>& items,
        std::array<std::vector<Geometry>,sceneSurfaceCount>& placements);
    bool patchPresentationVisuals();
    bool registerPresentationVisuals();
    bool animationLoopCommand(const nlohmann::json& command);
    void refreshAnimationLoopAdmission();
    void queueAnimationLoopHostRefresh();
    void refreshAnimationLoopHosts();
    bool animationLoopHostBlocked(const Object& position) const;
    bool clearAnimationLoopBindings(ScenePresentation::Clock::time_point now,bool commit=true);
    void setAnimationLoopBlocker(LoopBlocker reason,bool blocked);
    void invalidateAnimationLoopAdmission(bool recover=false);
    void completeAnimationLoopRecovery();
    bool animationLoopStaticLeaf(std::size_t index,const TransformMap& world) const;
    bool synchronizeAnimationLoopBindings();
    Object presentationDisplay(const PresentationVisualBinding& binding) const;
    float presentationExternalOpacity(const PresentationVisualBinding& binding) const;
    HWND ensureHost(unsigned surface);
    void queueDesktopRefresh();
    void recoverDesktopSurfaces();
    void retireDesktopHost();
    void invalidateDesktopIcons();
    void retryDesktopIcons();
    void receiveDesktopIcons();
    void synchronizeSelection(SceneSync mode=SceneSync::Full,PresentationStart hoverStartedAt={});
    bool projectTreeSelectionVisible() const;
    void queueSelectionRefresh(bool refreshAppbars=false);
    void synchronizeSelectionInput(bool lookupDesktopIcons=true);
    std::vector<PixelRect> editorAppbarExclusions() const;
    bool selectionUiVisible() const;
    const std::set<ObjectId>& editorSelectionIds() const;
    struct EditorHoverTarget {
        std::optional<ObjectId> outline;
        bool operator==(const EditorHoverTarget&) const = default;
    };
    bool canTrackEditorHover() const;
    EditorHoverTarget editorHoverAt(Point point) const;
    void setEditorHover(EditorHoverTarget target);
    void updateEditorHover(Point point);
    void suspendEditorHover();
    struct SlotItemMoveMode {
        ObjectId displayedSlot{},item{};
        std::uint64_t epoch{};
        std::optional<ObjectId> detail;
        bool operator==(const SlotItemMoveMode&) const=default;
    };
    struct EditDragLockTarget {
        std::set<ObjectId> ids;
        bool locked{};
    };
    struct SceneResizeControls {
        EditorResizeFrame frame;
        SceneSnapshot::Ref snapshot;
        std::shared_ptr<const UserEditBindingPlan> bindings;
        std::set<ObjectId> selection;
        std::uint64_t layoutRevision{};
        std::optional<SceneResizeBasis> basis;
        std::optional<EditorResizeFrame> itemFrame;
        std::optional<SceneResizeBasis> itemBasis;
        std::optional<SceneSlotItemMoveBasis> itemMove;
        std::optional<SlotItemMoveMode> itemTarget;
        std::optional<EditorResizeFrame> itemAnchor;
        bool itemMoveActive{},slotActionsPaired{};
        std::vector<EditorResizeHandle> handles;
        std::optional<SceneRotationBasis> rotation;
        std::optional<EditDragLockTarget> dragLock;
        std::optional<ObjectId> detail;
    };
    struct SceneResizeGesture {
        SceneResizeControls controls;
        Screen screen;
        EditorResizeHit hit;
        HWND capture{};
        std::uint64_t epoch{};
        Point press, pointer;
        SceneTransformEditPlan candidate;
        bool shiftDown{},moved{};
    };
    struct EditModeResizePreview {
        SceneSnapshot::Ref base;
        std::uint64_t epoch{};
        std::shared_ptr<SceneCache::PreviewResizeObjects> objects;
    };
    void paintSceneResizeControls(const TransformMap& displayed,const SlotPresentationView& slots,
        std::array<std::vector<RenderItem>,sceneSurfaceCount>& items,
        std::array<std::vector<Geometry>,sceneSurfaceCount>& placements);
    bool sceneResizeGestureCurrent(const SceneResizeGesture& gesture) const;
    const SceneResizeControls* currentSceneResizeControls() const;
    std::optional<EditorResizeHit> hitSceneResizeHandle(Point point) const;
    bool hitSceneSlotItemBody(Point point) const;
    void clearSlotItemMoveMode();
    LPCWSTR sceneResizeCursor(Point point) const;
    LPCWSTR sceneButtonTooltipLabel(Point point) const;
    void updateSceneButtonTooltip(HWND window,WPARAM buttons,Point point);
    void updateSceneButtonTooltipVisibility();
    void clearSceneButtonTooltip(HWND source=nullptr) noexcept;
    bool beginSceneResize(HWND window,Point point);
    HRESULT applySlotItemSizeLinkEdit(ObjectId displayedSlot,ObjectId expectedItem,bool enabled,
        const nlohmann::json& command=nlohmann::json::object());
    void updateSceneResize(Point point,bool shiftDown=false);
    void finishSceneResize(Point point,bool shiftDown=false);
    void finishSceneSlotItemMoveToggle(const SceneResizeGesture& gesture,Point point);
    std::optional<EditDragLockTarget> editDragLockTarget(const SceneSnapshot& snapshot,
        const edit_mode::SceneScope& scope,const std::set<ObjectId>& selected);
    HRESULT toggleEditDragLock(const edit_mode::SceneScope& scope,const EditDragLockTarget& target);
    void reevaluateCanvasDragShift(const MSG& message);
    bool discardSceneResize() noexcept;
    void queueCanvasTransformPreview() noexcept;
    void publishCanvasTransformPreview() noexcept;
    void endCanvasTransformPreview() noexcept;
    void noteCanvasTransformCommit(std::uint64_t before) noexcept;
    bool objectEditorMovePreviewCurrent() const;
    struct ObjectEditorMovePreviewEnd {
        Probe& probe;
        ~ObjectEditorMovePreviewEnd() { probe.endCanvasTransformPreview(); }
    };
    HRESULT presentEditModeResize(const SceneTransformEditPlan& plan,DragSnapGuides guides={});
    bool editModeResizePreviewCurrent() const;
    void refreshEditModeResizePlayback() noexcept;
    void clearEditModeResizePreview(bool repaint=true) noexcept;
    HRESULT commitEditModeResize(const SceneTransformEditPlan& plan);
    enum class MultiSelectionIds { Normalize, Exact, ExactExposed };
    enum class SelectionSource { Default, ContextMenu };
    void changeSelection(std::set<ObjectId> ids,std::optional<ObjectId> primary={},bool allowSlots=false,bool refreshUi=true,
        bool exactHierarchyPick=false,MultiSelectionIds multiIds=MultiSelectionIds::Normalize,
        SelectionSource source=SelectionSource::Default);
    InteractionMode interactionMode() const {
        return editMode_?InteractionMode::Edit:InteractionMode::Normal;
    }
    bool editingMode() const { return interactionMode()!=InteractionMode::Normal; }
    SceneEffectsPolicy sceneEffects() const { return sceneEffectsFor(interactionMode()); }
    bool editExposed(ObjectId id) const;
    ObjectId editSelectionOwner(ObjectId id) const;
    const SceneSnapshot* editGroupSnapshot() const;
    std::optional<edit_mode::EditGroupId> editGroupForObject(ObjectId id) const;
    ObjectId editGroupDragAnchor(ObjectId member) const;
    ObjectId editSelectionDragOwner(ObjectId member,PublicObjectGroupCellCache& cellCache) const;
    std::set<ObjectId> editGroupSelection(ObjectId id) const;
    std::set<ObjectId> expandEditGroupSelection(const std::set<ObjectId>& ids) const;
    bool completeEditGroupClick(std::optional<ObjectId> member,Point point,std::optional<ObjectId> surface={});
    void updateEditGroupSurfaces(const TransformMap&,const SceneHierarchy&,
        const std::array<std::vector<RenderItem>,sceneSurfaceCount>&);
    std::optional<ObjectId> hitEditGroupGap(Point point,const InputSystem::PresentedHit* objectHit=nullptr) const;
    bool hitMultiSelectionGap(Point point) const;
    std::optional<ObjectId> multiSelectionDragAnchor() const;
    bool editModePointerActive() const;
    enum class SceneChangeSource { EditMode, AppSettings };
    bool editModeChangeReady(bool clipboardRead=false,SceneChangeSource source=SceneChangeSource::EditMode) const;
    bool editModeMenuContextCurrent(std::string_view scene,std::uint64_t epoch,std::uint64_t generation,
        const UserEditBindingPlan* captured) const;
    edit_mode::SceneScope editModeSceneScope() const;
    const edit_mode::InstancePolicy* editModeAssetPolicy(std::string_view instanceId) const;
    std::optional<ObjectId> editModeOwnedSlotItem(ObjectId slotId) const;
    edit_mode::SceneChange planEditModeSlotItemEjection(ObjectId slotId,ObjectId itemId);
    void clearEditModeClipboard();
    float editModeCutOpacity(ObjectId id,const ObjectGraph* projection=nullptr) const noexcept;
    bool cancelEditModeCut();
    bool settleEditModeCutSave(const ProbeStateSave& result);
    HRESULT rollbackEditModeCutPlacement(HRESULT code);
    bool handleEditModeEscape();
    bool routeEditModeShortcut(const MSG& message);
    bool dispatchEditModeShortcut(const MSG& message,HWND focus,HWND foreground,edit_mode::ShortcutKeys keys);
    void runEditModeMenu(Point point,std::optional<ObjectId> hit,std::optional<edit_mode::MenuAction> shortcut={},
        std::optional<ObjectReorderOperation> shortcutOrder={},std::optional<ObjectId> hitSurface={});
    enum class LiveEditImages { Collect, AlreadyCollected };
    HRESULT commitEditModeChange(edit_mode::SceneChange&& change,SceneEditSystem::Images images={},
        SceneChangeSource source=SceneChangeSource::EditMode,LiveEditImages liveImages=LiveEditImages::Collect,
        const nlohmann::json* placementCommand=nullptr,std::uint64_t* placementSubmittedQpc=nullptr);
    HRESULT tryPlaceVerifiedPrefab(const nlohmann::json& command,edit_mode::Placement placement,
        std::uint64_t selectedQpc);
    struct PreparedPrefabPlacement {
        nlohmann::json command;
        std::uint64_t selectedQpc{};
        std::weak_ptr<const UserEditBindingPlan> bindings;
        bool prepareImages{};
    };
    HRESULT commitPreparedPrefab(edit_mode::SceneChange change,SceneEditSystem::Images images,
        const PreparedPrefabPlacement& placement);
    bool currentPlacementBindings(const SceneSnapshot& scene) const;
    void retainPlacementBindingsFor(const SceneSnapshot& scene);
    void recordOffscreenPlacement(const SceneSnapshot::Ref& before,const SceneSnapshot::Ref& after,
        const nlohmann::json* command=nullptr,std::optional<std::span<const SavedObject>> edits={}) noexcept;
    void finishOffscreenPlacement(std::string_view interaction,bool cancel);
    void queueOffscreenPlacement(std::set<ObjectId> ids);
    void showOffscreenPlacementPrompt();
    HRESULT applyEditModeOrder(const edit_mode::SceneScope& scope,const std::set<ObjectId>& targets,
        ObjectReorderOperation operation);
    HRESULT prepareEditModeChange(edit_mode::SceneChange change,SceneChangeSource source=SceneChangeSource::EditMode);
    HRESULT queueEditModePreparation(edit_mode::SceneChange change,SceneEditSystem::Images images,
        std::map<std::wstring,ImageDecodeIntent> missing,SceneChangeSource source,
        std::optional<PreparedPrefabPlacement> placement={});
    void finishEditModePreparation(UserEditPreparationSystem::Result& result);
    void resumeEditModePreparation();
    void queuePreparedEditModeChange();
    bool canEditObjectWorkspace() const;
    bool objectEditorCommand(nlohmann::json command);
    bool objectEditorSectionClipboardCommand(const nlohmann::json& command,std::string_view action);
    bool objectEditorSectionClipboardCurrent(const nlohmann::json& command) const;
    nlohmann::json objectEditorSectionRows(const nlohmann::json& command);
    void clearObjectEditorSectionClipboard();
    ObjectEditorSectionChangePlan planObjectEditorSectionPaste(const nlohmann::json& command,const nlohmann::json& matches,
        const SceneEditSystem::Images* preparedImages=nullptr);
    ObjectEditorSectionChangePlan planObjectEditorSectionImagePaste(const nlohmann::json& command,const nlohmann::json& matches);
    ObjectEditorSectionChangePlan planObjectEditorSectionReset(const nlohmann::json& command,const nlohmann::json& rows);
    std::optional<std::pair<ObjectId,ObjectId>> objectEditorSectionSlotItemTarget(const nlohmann::json& command) const;
    ObjectEditorSectionChangePlan planObjectEditorSectionItemDeletion(const nlohmann::json& command);
    ObjectEditorSectionChangePlan planObjectEditorSectionItemEjection(const nlohmann::json& command);
    void applyObjectEditorSectionChange(nlohmann::json command,ObjectEditorSectionChangePlan plan,
        std::function<void(HRESULT,std::size_t,std::size_t)> complete);
    HRESULT createObjectEditorItem(const nlohmann::json& command,const nlohmann::json& model,
        std::function<void(HRESULT)> completion);
    bool canAttachObjectEditorComponent(ObjectId id) const;
    bool objectEditorInputCurrent(const nlohmann::json& command) const;
    bool objectEditorGalleryAvailable(const nlohmann::json& row) const;
    std::shared_ptr<const asset_gallery::Defaults> objectEditorGalleryDefaults(const nlohmann::json& row) const;
    bool objectEditorVisible() const;
    bool objectEditorGalleryCurrent(const nlohmann::json& command,bool requireImagePathField=true,
        bool finishingDisplayedSelection=false) const;
    void detachObjectEditorGallery();
    void clearObjectEditorGallery();
    struct ObjectEditorAdjustmentTarget { std::wstring imageKey; std::string galleryKey; };
    std::optional<ObjectEditorAdjustmentTarget> objectEditorAdjustmentTarget(
        const nlohmann::json& command,bool finishingDisplayedSelection=false) const;
    void readObjectEditorImageAdjustment(nlohmann::json& reply,const std::wstring& imageKey,std::string_view target);
    bool objectEditorGalleryCommand(const nlohmann::json& command,std::string_view action);
    void submitObjectEditorGalleryDeletion(nlohmann::json command);
    void finishObjectEditorGalleryMutation(LibraryWorkResult& result);
    void finishObjectEditorGallery(UserEditPreparationSystem::Result& result);
    void refreshObjectEditor(bool force=false,std::optional<POINT> placement={});
    void noteObjectEditorBindingResult(bool available);
    void flushObjectEditorCaptureSelection();
    void ensureObjectEditorWindow();
    void resetObjectEditor(bool repaint=true);
    void holdObjectEditorForBindings();
    nlohmann::json objectEditorAcks() const;
    nlohmann::json objectEditorProjection();
    edit_mode::SceneChange planObjectEditorCommonGroupEdit(std::string_view field,const nlohmann::json& value);
    std::set<ObjectId> objectEditorDisplayIds() const;
    const nlohmann::json& workspacePresentationMetadata(nlohmann::json& parsed) const;
    const nlohmann::json* activeHudPack() const;
    void setEditMode(bool enabled,std::optional<ObjectId> target={},std::optional<Point> sceneInputPoint={});
    void requestExitEditMode();
    void resetSceneInteraction(bool edit);
    void selectInstance(const std::string& instanceId,const FieldTarget& target);
    void refreshInstanceSelection();
    bool instanceMoveAllowed() const;
    bool moveSelection(Object value,bool shiftDown=false);
    Object snapObjectDrag(ObjectId id,Object value,DragSnapMode mode);
    std::wstring_view dragSnapMonitor(std::wstring_view fallback) const;
    const DragSnapCandidates* dragSnapCandidatesFor(ObjectId id,const Screen& viewport);
    DragSnapResult evaluateObjectDragSnap(BoundsRect moving,ObjectId id,const Screen& viewport,DragSnapMode mode);
    void resetDragSnapCandidates() noexcept;
    bool canMoveObject(ObjectId id) const;
    bool beginSelectedObjectsDrag(ObjectId anchor,Point point,int width,int height,
        const std::set<ObjectId>& selection,bool retainSelection);
    DragTarget dragTargetAt(std::size_t target,bool selectionModifier,std::optional<ObjectId> displayedInputOwner={},
        bool exactSelection=false) const;
    void applyPendingDragSelection();
    bool editItemTransferAllowed(ObjectId item,ObjectId surface) const;
    bool canTransferItem(ObjectId item,std::optional<ObjectId> inputSurface={}) const;
    bool beginItemDrag(ObjectId item,Point point,double width,double height,std::optional<ObjectId> surfaceSlot={});
    std::optional<ItemDropTarget> itemDropAt(Point point,const Object* proposed=nullptr);
    bool moveItemDrag(Object value,Point pointer,bool shiftDown=false);
    bool finishItemDrag(bool apply);
    bool ownsSurface(HWND window) const;
    bool ignoreSceneInputKey(HWND window,UINT message,LPARAM parameter) const;
    void focusSceneInput(HWND source,Point point,std::optional<std::size_t> physical,bool leftButton);
    void activateSceneInput(Point point);
    UINT trackHudCanvasMenu(Point point,std::span<const canvas_menu::Item> rows,
        canvas_menu::ShortcutHandler shortcuts={},canvas_menu::Metrics* metrics=nullptr);
    void beginMarquee(Point point,bool add,bool preview=false);
    void selectMarquee(Point point);
    std::optional<std::set<ObjectId>> marqueeSelection(PixelRect area,const TransformMap& world);
    void selectionInformation();
    enum class SceneSelectionRefresh { SceneAndEditor, SceneOnly, None };
    void followSceneSelection(SceneSelectionRefresh refresh=SceneSelectionRefresh::SceneAndEditor);
    void refreshProjectStatus();
#if WALLPAPER_HUD_STUDIO
    bool duplicateObject(std::optional<ObjectId> parent=std::nullopt);
#endif
#if WALLPAPER_HUD_STUDIO
    bool attachCreatedObject(ObjectId root,ObjectId parent,bool preserveDisplay=false);
#endif
    bool removeObject();
    void showObjectMenu(Point point,ObjectId id,bool exactHierarchyPick);
#if WALLPAPER_HUD_STUDIO
    void showProjectObjectMenu(const FieldTarget& target);
    void removeProjectObject(const FieldTarget& target);
    bool verifySharedScene();
#endif
    bool applyFields(const ProjectSetTransform& value);
    bool applySlotGrid(const SlotGroupComponent& config);
#if WALLPAPER_HUD_STUDIO
    bool createIndicatorBar(IndicatorBarStyle style);
#endif
    bool applyIndicatorBarConfig(const IndicatorBarComponent& config,
        std::optional<std::int32_t> updateMs=std::nullopt);
    bool applyIndicatorBarManualPercent(double value);
    void configureIndicatorBarSampler(const IndicatorBarPresentationTargets& targets);
    bool indicatorBarUnavailable(ObjectId id) const;
    bool applyLoadOrder(std::int64_t order);
    bool applySortingLayer(SortingLayer layer);
    bool applyRectangle(const std::optional<RectangleComponent>& value);
    bool applyClickAction(const std::optional<LaunchAction>& value);
    bool executeObjectAction(ObjectActionTarget target,const std::string& scene,std::uint64_t generation,
        const detail_scene::TransitionInput* detailInput);
    bool setObjectsActive(const std::set<ObjectId>& ids,bool active);
    bool setObjectsDragEnabled(std::set<ObjectId> ids,bool dragEnabled);
    bool setObjectsDragSnapAlways(const std::set<ObjectId>& ids,bool enabled);
    bool setObjectsBehindDesktopIcons(std::set<ObjectId> ids,bool enabled);
    std::optional<ObjectId> placementOwner(ObjectId id) const;
    std::set<ObjectId> placementOwners(const std::set<ObjectId>& ids) const;
    void preparePlacementDrag();
    void finishPlacementDrag(bool restore,bool deferPresentation=false);
    bool setObjectComponent(ComponentType component,ComponentOperation operation,const ComponentValue& value={},
        std::optional<std::int32_t> updateMs=std::nullopt,std::optional<ObjectId> targetId=std::nullopt);
    bool applyObjectPosition(ObjectPosition position);
    void applyProjectFps();
    bool setPlaybackSpeed(double value);
    bool updatePlaybackSet();
    bool advanceAnimations(bool includeOffscreen=false);
    void synchronizePlaybackDriver(PresentationStart presentationStartedAt={});
    void animationTick(WPARAM generation);
    void cancelDrag(bool publishEditorSelection=true);
    void commitDrag();
    void receiveAudioResults();
    void reconcileAudioBindings(const TransformMap* world);
    void stopClickAudio();
    void stopDetailOpenAudio();
#if WALLPAPER_HUD_STUDIO
    ProjectEditResult queueAudioComponentEdit(const ProjectEditRequest& request);
    void completeAudioComponentEdit(const std::string& request,HRESULT code,bool durable);
#endif
    void close(bool trayQuit=false);
    void failTrayRestart();
    void finishClose();
    void startSmoke();
    void finishSmoke(bool success, std::wstring detail);
#if WALLPAPER_HUD_STUDIO
    LRESULT reloadDevelopment(const COPYDATASTRUCT* packet);
    bool restoreDevelopment();
    LRESULT handleStudioSmokeTimer(WPARAM timer);
#endif
#if WALLPAPER_HUD_STUDIO
    HWND child(const wchar_t* kind, const wchar_t* label, DWORD style, int id = 0);
#endif
#if WALLPAPER_HUD_STUDIO
    int px(int dip) const { return MulDiv(dip, static_cast<int>(uiDpi_), 96); }
#endif

    HINSTANCE instance_;
    HWND controls_{}, imageWindow_{}, sceneInputFocus_{};
    HWND sceneButtonTooltip_{},sceneButtonTooltipSource_{};
    LPCWSTR sceneButtonTooltipText_{};
    ULONGLONG sceneButtonTooltipAt_{};
    TOOLINFOW sceneButtonTooltipTool_{};
#if WALLPAPER_HUD_STUDIO
    HWND screenLabel_{}, statusLabel_{}, telemetryLabel_{};
#endif
#if WALLPAPER_HUD_STUDIO
    HWND detailCaption_{}, detailLabel_{}, buildVersionLabel_{},historyUndo_{},historyRedo_{},refreshAssetResources_{};
    std::array<HWND, detailCount> detailToggles_{};
    HWND measurementToggle_{}, resetStatistics_{};
    HWND isolationToggle_{};
#endif
#if WALLPAPER_HUD_STUDIO
    std::unique_ptr<DragMonitor> monitor_;
#endif
    bool isolationEnabled_{}, isolationReady_{};
#if WALLPAPER_HUD_STUDIO
    bool monitorReady_{};
#endif
#if WALLPAPER_HUD_STUDIO || (defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST)
    bool monitorStopped_{true};
#endif
#if WALLPAPER_HUD_STUDIO
    bool monitorStopping_{};
#endif
    bool isolationPendingEnable_{};
    bool uiFrozen_{};
#if WALLPAPER_HUD_STUDIO
    bool isolationFinishing_{}, restoreMeasurement_{}, restoreVisible_{};
#endif
    bool deferredLayout_{};
#if WALLPAPER_HUD_STUDIO
    bool isolatedCanceled_{}, isolatedDragVerified_{};
    std::uint64_t isolatedSequence_{};
    std::optional<DragMeasurement> isolatedMeasurement_;
    unsigned isolationSmokeStage_{};
    std::wstring frozenStatus_, frozenTelemetry_;
    Object isolationSmokeStart_;
    int activeDetail_{-1};
#endif
#if WALLPAPER_HUD_STUDIO
#endif
    std::vector<HWND> children_;
#if WALLPAPER_HUD_STUDIO
    std::vector<HWND> environmentControls_;
#endif
#if WALLPAPER_HUD_STUDIO
    ProjectStatusPanel projectStatus_;
    bool showProjectTreeSelection_{};
    TextEditor textEditor_;
    std::optional<ObjectId> textEditorObject_;
    std::optional<FieldTarget> textEditorReceipt_;
    std::string textEditorScene_;
    std::uint64_t textEditorEpoch_{};
#endif
#if WALLPAPER_HUD_STUDIO
    ImageEditor imageEditor_;
    std::optional<ObjectId> imageEditorObject_;
    std::optional<ObjectId> imageEditorSceneSelection_;
    std::optional<FieldTarget> imageEditorReceipt_;
    std::string imageEditorScene_;
    std::uint64_t imageEditorEpoch_{};
#endif
    std::optional<FieldTarget> projectPanelReceipt_;
#if WALLPAPER_HUD_STUDIO
    NativeFieldEditor nativeFields_;
#endif
    bool projectStatusDirty_{true};
    HRESULT projectSaveError_{S_OK};
    HRESULT projectEditSaveError_{S_OK};
#if WALLPAPER_HUD_STUDIO
    HWND settingsTabs_{};
    std::array<HWND,2> environmentTitles_{},environmentLines_{};
#endif
    SceneManager sceneManager_;
    std::optional<ObjectId> projectSelectionSnapshot_; // Preserve the user's selection during managed-target dispatch.
    unsigned settingsTab_{};
#if WALLPAPER_HUD_STUDIO
    StudioParticlePanel particlePanel_;
    std::string particlePreset_;
    ObjectId particlePanelTarget_{};
    std::string particlePanelScene_,particlePanelApplyRequest_;
    std::uint64_t particlePanelEpoch_{};
    AssetQuickPanel assetQuickPanel_;
    HudPackQuickPanel hudPackQuickPanel_;
#endif
    HighlightManager highlights_;
    HoverCallRuntime hoverCalls_;
    std::optional<ObjectId> normalHoverSurface_;
    bool slotHoverFramePending_{};
    std::uint64_t hoverLayoutRevision_{},hoverListRevision_{},hoverInputRevision_{};
#if WALLPAPER_HUD_STUDIO
    int controllerHeight_{640};
#endif
    HFONT font_{};
#if WALLPAPER_HUD_STUDIO
    UINT uiDpi_{96};
#endif
    Screen screen_{};
    std::optional<ResponsiveLayout> responsiveLayout_;
    mutable SceneLayoutSystem sceneCache_;
    mutable detail_scene::LiveRegistry detailSceneLiveRegistry_;
    struct DetailSceneSettingsRows {
        std::weak_ptr<const SceneSnapshot> snapshot;
        std::uint64_t graphRevision{};
        nlohmann::json items=nlohmann::json::array();
    };
    mutable DetailSceneSettingsRows detailSceneSettingsRows_;
    std::optional<detail_scene::Activation> detailSceneActivation_;
    std::uint64_t detailSceneRevision_{};
    std::uint64_t detailSceneCanvasRevision_{};
    RenderingSystem::Presentation presentation_;
    ParticleSystem particleSystem_;
    PresentationFrameCache presentationFrames_;
    std::vector<PresentationVisualBinding> presentationVisualBindings_;
    std::vector<std::vector<std::size_t>> presentationVisualDependents_;
    std::vector<std::vector<std::size_t>> presentationOwnedVisuals_;
    std::vector<PresentationUpdate> presentationUpdates_;
    std::vector<std::size_t> presentationAdmissions_,presentationSampled_;
    std::uint64_t presentationVisualEpoch_{},presentationUpdateStamp_{};
    bool loopDisplayDirty_{true},loopDisplayAllowed_{},loopNativeFaulted_{},loopRecoveryPending_{};
    bool loopAllowNativePromotion_{true};
    bool loopHostRefreshQueued_{};
    unsigned loopAdmissionFps_{};
    EditorRenderCache editorRenderCache_;
    std::optional<SceneResizeControls> sceneResizeControls_;
    std::optional<SceneResizeGesture> sceneResizeGesture_;
    std::optional<SlotItemMoveMode> slotItemMoveMode_;
    std::optional<EditModeResizePreview> editModeResizePreview_;
    struct EditGroupSurface {
        ObjectId anchor{};
        EditorGroupOutline outline;
        unsigned priority{};
    };
    std::map<edit_mode::EditGroupId,EditGroupSurface> editGroupSurfaces_;
    EditorHoverTarget editorHover_;
    bool releasingLeftPointerCapture_{};
    InputSystem input_;
    SelectionManager selectionManager_;
    bool hasSelection() const { return selectionManager_.primaryIndex()<sceneManager_.objects().size() && selectionManager_.ids().contains(sceneManager_.objects()[selectionManager_.primaryIndex()].id); }
    HFONT headingFont_{};
    DesktopSurfaceSystem desktopSurfaces_;
    std::optional<std::pair<unsigned,PixelRect>> slotHoverCoverage_;
    DesktopSurfaceParent desktopParent_{};
    bool desktopParentPreviouslyAttached_{};
    std::unique_ptr<DesktopShellWatch> desktopWatch_;
    DesktopPlaybackPolicy desktopPlayback_;
    std::optional<FullscreenPlayback> desktopPlaybackSetting_;
    MonitorPlaybackFrames<sceneSurfaceCount> monitorPlaybackFrames_;
    bool displayPlaybackApplied_{};
    bool displayPresentationSuppressed_{};
    std::unique_ptr<DesktopIconLookup> desktopIconLookup_;
    std::vector<PixelRect> desktopIconHoles_;
    std::uint64_t desktopIconRevision_{};
    struct PendingDesktopMenuRetarget {
        canvas_menu::Retarget target;
        std::uint64_t revision,sceneEpoch,sceneGeneration;
        DWORD lastInputTime;
    };
    std::optional<PendingDesktopMenuRetarget> pendingDesktopMenuRetarget_;
    unsigned desktopRetryAttempts_{},desktopIconRetryStep_{};
    bool desktopIconLookupPending_{},desktopIconRetryQueued_{};
    bool desktopRefreshQueued_{},retiringDesktop_{},desktopIconsDirty_{true},desktopIconsReadable_{},desktopGeometryDirty_{};
    mutable bool appbarHolesDirty_{true};
    bool selectionRefreshQueued_{},selectionRefreshAppbars_{};
    struct OffscreenPlacementRequest {
        std::uint64_t epoch{};
        std::optional<ObjectId> detail;
        Screen screen;
        std::set<ObjectId> ids;
        std::uint64_t generation{};
    };
    struct OffscreenPlacementDraft : OffscreenPlacementRequest {
        std::uint64_t version{};
        SceneSnapshot::Ref baseline;
    };
    std::optional<OffscreenPlacementRequest> offscreenPlacementPending_;
    std::map<std::string,OffscreenPlacementDraft> offscreenPlacementDrafts_;
    bool offscreenPlacementPosted_{},offscreenPlacementConfirming_{};
    mutable std::vector<PixelRect> appbarHoles_;
    ImageRegions imageRegions_;
    SelectionOverlay selectionOverlay_;
    std::array<SelectionOverlay,2> layerInputs_;
    EditModeOverlay editModeOverlay_{[this](bool refreshAppbars) { queueSelectionRefresh(refreshAppbars); }};
    std::string editOverlayAppearance_;
    std::optional<bool> editOverlayDark_;
    TransformMap groupDragWorld_,groupDragLocal_;
    std::map<ObjectId,SlotItemSizeLink> dragSlotPositionOriginals_;
    DragSnapGuides dragSnapGuides_;
    struct DragSnapScope {
        ObjectId owner{};
        std::uint64_t graphRevision{},epoch{};
        DragSnapCandidateCache candidates;
    };
    std::optional<DragSnapScope> dragSnapScope_;
    std::optional<Point> dragSnapPointer_;
    bool dragSnapShiftDown_{};
    bool dragPlacementPrepared_{};
    bool dragTransferred_{};
    std::optional<ObjectId> pendingDragSelection_,dragInputOwner_;
    PointerGestureSelection leftPointerSelection_,rightPointerSelection_;
    std::optional<ObjectEditorClick> previousObjectEditorClick_;
    bool rightMenuConsumed_{};
    canvas_menu::Retarget canvasMenuRetarget_;
    std::optional<ObjectId> pendingReadOnlyClick_;
    bool dragSelectionChanged_{};
    const SceneObject& selected() const { return sceneManager_.objectAt(selectionManager_.primaryIndex()); }
    ItemManager items_;
    ActionSystem action_;
    std::unique_ptr<RuntimeLock> runtimeLock_;
    std::unique_ptr<ProbeStateStore> state_;
    std::unique_ptr<LibraryService> libraryService_;
    std::unique_ptr<SettingsWindow> settingsWindow_;
    PresetUploadSession presetUpload_;
    SettingsSceneInventory settingsSceneInventory_;
    std::uint64_t settingsSceneSerial_{};
    std::unique_ptr<ObjectEditorWindow> objectEditorWindow_;
    std::optional<ObjectGroupCountPreview> objectGroupCountPreview_;
    struct ObjectEditorImageStyleTarget {
        ObjectId id{};
        std::wstring path;
        const DecodedImage* image{};
        bool operator==(const ObjectEditorImageStyleTarget&) const=default;
    };
    struct ObjectEditorImageStyleBinding {
        std::uint64_t version{};
        std::string token;
        std::vector<ObjectEditorImageStyleTarget> targets;
    };
    struct ObjectEditorImageStylePreview {
        std::uint64_t epoch{},generation{},version{};
        std::string owner,token;
        std::map<ObjectId,std::pair<const DecodedImage*,ImageStylePreview>> styles;
    };
    std::array<std::optional<ObjectEditorImageStyleBinding>,3> objectEditorImageStyleBindings_;
    std::optional<ObjectEditorImageStylePreview> objectEditorImageStylePreview_;
    std::optional<ObjectEditorComposedPreview> objectEditorComposedPreview_;
    struct ObjectEditorAppPicker {
        std::string id;
        std::uint64_t ticket{};
        nlohmann::json context,targets;
        std::shared_ptr<const ApplicationCatalog> catalog;
    };
    std::uint64_t objectEditorAppPickerTicket_{};
    std::optional<ObjectEditorAppPicker> objectEditorAppPicker_;
    std::unique_ptr<ApplicationPickerWorker> objectEditorAppPickerWorker_;
    const nlohmann::json* objectEditorAppPickerRow(const nlohmann::json& command) const;
    bool objectEditorAppPickerCurrent(const nlohmann::json& command) const;
    bool objectEditorAppPickerCommand(const nlohmann::json& command,std::string_view action);
    LaunchPickerResult pickObjectEditorApplication(const nlohmann::json& command);
    void publishObjectEditorAppPickerCatalog(const ObjectEditorAppPicker& view);
    void receiveObjectEditorAppPicker();
    void clearObjectEditorAppPicker() noexcept;
    void resetObjectEditorAppPickerCatalog() noexcept;
    bool objectEditorComposedPreviewCommand(const nlohmann::json& command);
    void recordObjectEditorComposedPreview(const std::array<std::vector<RenderItem>,sceneSurfaceCount>& items,
        const DecodedImage* displayRaster) noexcept;
    std::optional<ObjectEditorImageStyleTarget> objectEditorImageStyleTarget(const SceneSnapshot&,ObjectId);
    void projectObjectEditorImageStyle(nlohmann::json& editor);
    HRESULT applyObjectEditorImageStyleCommand(const nlohmann::json& command);
    HRESULT presentObjectEditorImageStylePreview(const nlohmann::json& command,std::span<const SavedObject> objects);
    void clearObjectEditorImageStylePreview(bool repaint=true) noexcept;
    struct ObjectEditorRotationPreview {
        std::uint64_t epoch{},generation{},version{};
        std::string owner;
        std::shared_ptr<const SceneLayoutSystem::PreviewRotations> angles;
    };
    std::optional<ObjectEditorRotationPreview> objectEditorRotationPreview_;
    HRESULT presentObjectEditorRotationPreview(std::string owner,std::span<const SavedObject> objects);
    bool objectEditorRotationPreviewCurrent() const;
    bool clearObjectEditorRotationPreview(bool repaint=true) noexcept;
    const ObjectEditorImageStylePreview* activeObjectEditorImageStylePreview() const;
    struct ObjectEditorGallery {
        struct DeleteConfirmation {
            std::string token,sceneId;
            gallery_scene::ImageKeys keys;
            gallery_scene::ImageUsers users;
        };
        std::string id;
        std::string target;
        std::string catalogKey;
        std::shared_ptr<const asset_gallery::Defaults> defaults;
        nlohmann::json selection;
        std::optional<object_editor_gallery::Catalog> catalog;
        bool attached{true};
        bool viewOpen{true};
        std::optional<DeleteConfirmation> deleteConfirmation{};
    };
    std::optional<ObjectEditorGallery> objectEditorGallery_,inactiveObjectEditorGallery_;
    std::array<ObjectEditorThumbnail,3> objectEditorPreviews_;
    bool objectEditorFormPreviewDeferred_{};
    struct ObjectEditorSizeSource {
        ObjectId target{};
        SceneObjectSize size;
        bool operator==(const ObjectEditorSizeSource&) const=default;
    };
    std::vector<ObjectEditorSizeSource> objectEditorSizeSources(const UserEditBindingPlan& bindings,
        const SceneSnapshot& snapshot,const ObjectGraph& graph,const std::set<ObjectId>& targets,
        std::string_view target) const;
    struct ObjectEditorSizeState {
        SceneObjectSize size,ratio;
        double scale{};
    };
    using ObjectEditorSizeStates=std::map<ObjectId,ObjectEditorSizeState>;
    struct ObjectEditorSizeBasis {
        std::vector<ObjectEditorSizeSource> sources;
        std::uint64_t version{};
        ObjectEditorSizeStates states;
        bool rebind(std::vector<ObjectEditorSizeSource> next);
        ObjectEditorSizeState stateFor(const ObjectEditorSizeSource& source,SceneObjectSize size) const;
        void synchronize(const SceneObjectSizes& sizes);
    };
    static void appendObjectEditorSizeRows(nlohmann::json& rows,std::string_view target,
        const ObjectEditorSizeStates& states,std::uint64_t version);
    struct ObjectEditorSizeGesture {
        std::string interaction;
        std::uint64_t targetVersion{},basisVersion{};
        ObjectEditorSizeStates original;
        SceneObjectSizes accepted;
        SlotItemResizeBases originalLinked,acceptedLinked;
    };
    std::array<ObjectEditorSizeBasis,3> objectEditorSizeBases_;
    std::array<std::optional<ObjectEditorSizeGesture>,3> objectEditorSizeGestures_;
    std::string objectEditorSession_,objectEditorScene_,objectEditorBinding_;
    std::uint64_t objectEditorEpoch_{},objectEditorVersion_{},objectEditorPendingVersion_{};
    std::uint64_t objectEditorPublishedGeneration_{UINT64_MAX};
    std::set<ObjectId> objectEditorIds_,objectEditorPendingIds_,objectEditorSuppressedIds_;
    bool objectEditorGroupMembers_{},objectEditorContextMenuSelection_{};
    std::optional<ObjectId> objectEditorInspectedId_;
    bool objectEditorPending_{},objectEditorSuppressed_{},objectEditorRefreshing_{};
    bool objectEditorCaptureDeferred_{},objectEditorWaitingForBindings_{},cancelingDrag_{};
    std::optional<std::pair<std::uint64_t,std::uint64_t>> objectEditorBindingFailure_;
    nlohmann::json objectEditorLastModel_;
    nlohmann::json canvasTransformPreviewEvent_;
    std::uint64_t canvasTransformPreviewSerial_{},canvasTransformPreviewAt_{};
    bool canvasTransformPreviewQueued_{};
    std::optional<std::pair<std::uint64_t,std::uint64_t>> objectEditorCanvasCommit_;
    struct ObjectEditorSectionClipboard {
        std::string scene,revision;
        std::uint64_t epoch{};
        nlohmann::json values=nlohmann::json::array();
        std::vector<std::wstring> imagePins;
        std::vector<std::shared_ptr<void>> imageLeases;
    };
    std::optional<ObjectEditorSectionClipboard> objectEditorSectionClipboard_;
    nlohmann::json libraryModel_={{"assets",nlohmann::json::array()},{"presets",nlohmann::json::array()}};
    nlohmann::json appSettings_=nlohmann::json::object(),settingsNavigation_=nlohmann::json::object();
    SettingsEnvironmentQueue environmentQueue_;
    StartupRegistration startupRegistration_;
    std::map<std::string,nlohmann::json> fieldOperations_;
    // Consumed scalar summaries preserve replay identity; no save/resource owner.
    std::map<std::string,nlohmann::json> consumedFieldOperations_;
    std::vector<std::wstring> libraryPins_;
    std::string workspaceLibraryMetadata_;
#if WALLPAPER_HUD_STUDIO
    std::string assetCreationScript_;
    std::map<ObjectId,std::string> assetCloneOwners_;
#endif
    std::string workspaceSceneId_{newStateIdentity()};
    std::uint64_t workspaceGeneration_{};
    std::uint64_t workspaceEpoch_{1};
    std::optional<unsigned> fpsPreviewValue_;
    unsigned durableFps_{60};
    std::string fpsPreviewOwner_;
    std::string libraryBusyRequest_;
    std::string librarySnapshotRequest_;
    SceneSnapshot::Ref librarySnapshotScene_;
    std::weak_ptr<const UserEditBindingPlan> retainedPlacementBindings_;
    std::uint64_t retainedPlacementBindingGeneration_{};
    bool librarySnapshotDirty_{};
    bool librarySnapshotForced_{};
    nlohmann::json libraryOperation_=nlohmann::json::object();
    struct DetailSceneSettingsSave {
        std::string request,scene;
        std::uint64_t epoch{},generation{};
        std::function<void(HRESULT,bool)> finish;
        ObjectId created{};
        HRESULT saveError{S_OK};
        bool accepted{};
    };
    std::optional<DetailSceneSettingsSave> detailSceneSettingsSave_;
    struct DetailSceneThumbnails {
        std::string scene;
        std::uint64_t epoch{};
        std::optional<std::string> requestedIndex;
        bool indexReady{};
        bool retryCleanup{};
        std::map<ObjectId,std::string> deleting;
        std::map<ObjectId,std::string> versions;
        std::map<ObjectId,std::uint64_t> submitted;
        std::map<ObjectId,DetailSceneThumbnail> pending;
        std::optional<std::string> reading;
        std::weak_ptr<const SceneSnapshot> reconciled;
    } detailSceneThumbnails_;
    nlohmann::json lastDetailSceneSettingsOperation_=nlohmann::json::object();
    std::optional<ProbeState> libraryRollback_,libraryUserEditApplied_;
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> libraryRollbackImages_;
    SceneHistory sceneHistory_;
    std::shared_ptr<const UserEditBindingPlan> userEditBindings_;
    struct EditModeClipboard {
        std::string scene,instanceId;
        std::uint64_t epoch{};
        std::vector<edit_mode::ClipboardNode> nodes;
        std::vector<std::wstring> imagePins;
        edit_mode::EditGroups groups;
        Point anchorFromCentre;
        std::optional<edit_mode::CutObjects> cut;
    };
    std::optional<EditModeClipboard> editModeClipboard_;
    struct PendingEditModeCutPlacement {
        SceneSnapshot::Ref before,next;
        SceneEditSystem::Images images;
        SceneEditSystem::SelectionChange selection;
        std::shared_ptr<const UserEditBindingPlan> previousBindings;
        std::map<ObjectId,std::string> previousUnbound;
        std::uint64_t sequence{};
        bool refreshBindings{};
        SceneEditSystem::GroupSession groupSession;
    };
    std::optional<PendingEditModeCutPlacement> pendingEditModeCutPlacement_;
    struct LibraryEditModeRollback {
        std::optional<EditModeClipboard> clipboard;
    };
    std::optional<LibraryEditModeRollback> libraryRollbackEditMode_;
    std::optional<ObjectId> libraryRollbackDetailScene_;
    struct ObjectLibraryPlacementRollback {
        SceneSnapshot::Ref before;
        SceneEditSystem::SelectionChange selection;
        std::optional<ExplicitInstanceSelection> explicitInstance;
        std::optional<ObjectId> detailScene;
        std::shared_ptr<const UserEditBindingPlan> bindings;
        std::map<ObjectId,std::string> unbound;
        bool editMode{};
    };
    std::optional<ObjectLibraryPlacementRollback> objectLibraryPlacementRollback_;
    std::optional<nlohmann::json> pendingInstalledPrefabPlacement_;
    struct EditModePendingSelection {
        std::string scene;
        std::uint64_t epoch{};
        SceneEditSystem::EditSelection desired,before;
    };
    std::optional<EditModePendingSelection> editModeSelectionAfterBindings_;
    void deferEditModeSelection(SceneEditSystem::EditSelection selection);
    bool isDeferredEditModeSelectionCurrent() const;
    // An accepted native insertion can receive input before the worker
    // has rebuilt its editable field bindings.
    std::map<ObjectId,std::string> editModeUnboundOwners_;
    std::uint64_t editModeUnboundEpoch_{};
    const SceneSnapshot* editModePresentationSnapshot_{};
    struct PendingEditModeChange {
        edit_mode::SceneChange change;
        SceneEditSystem::Images images;
        std::string scene;
        std::uint64_t epoch{},generation{},request{};
        SceneChangeSource source{SceneChangeSource::EditMode};
        std::optional<HRESULT> result{};
        std::optional<PreparedPrefabPlacement> prefab;
    };
    std::optional<PendingEditModeChange> pendingEditModeChange_;
    std::uint64_t editModePreparationRequest_{};
#if WALLPAPER_HUD_STUDIO
    std::shared_ptr<StudioWorkspaceDirtyProjection> studioWorkspaceDirty_;
#endif
    struct InteractiveStream { std::uint64_t sequence{}; nlohmann::json ack; bool appSettings{}; };
    using InteractiveKey=std::tuple<std::string,std::string,std::string>;
    std::map<InteractiveKey,InteractiveStream> interactiveStreams_;
    std::set<InteractiveKey> dirtyInteractiveAcks_;
    std::map<std::pair<std::string,std::string>,std::pair<std::size_t,std::size_t>> interactiveControlIndices_;
    struct InteractiveBarrierCommand { nlohmann::json command; bool appSettings{},installedPrefab{}; };
    std::optional<InteractiveBarrierCommand> interactiveBarrierCommand_;
    std::unique_ptr<UserEditPreparationSystem> interactivePreparation_;
    std::vector<SceneObject> interactivePreparedText_;
    HRESULT slotPreparationError_{S_OK};
    bool libraryBusy_{},libraryBusyWritesScene_{},libraryBusyFromSettings_{},libraryInitialized_{},libraryClosing_{},trayCreated_{};
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    struct PublicCatalogWork {
        nlohmann::json snapshot;
        std::shared_ptr<const content::StagedPublicPackage> package;
        std::string errorCode;
        std::atomic_int downloadPercent{-1};
        std::atomic_bool recommendationPreset{};
        std::atomic_bool verifying{};
        std::atomic_bool finished{};
    };
    struct PublicCatalogPreview {
        std::string requestId, source;
        std::atomic_bool finished{};
    };
    std::shared_ptr<content::PublicCatalogService> publicCatalogService_;
    std::shared_ptr<PublicCatalogWork> publicCatalogWork_;
    nlohmann::json publicCatalogSnapshot_,publicCatalogOperation_,publicCatalogRejection_;
    std::function<void()> recommendedAssetsCompletion_;
    struct PublicPresetFlow {
        enum class Kind { importPreset, applyPreset, recommended };
        Kind kind{};
        std::string requestId,stepId,sceneId;
        std::uint64_t generation{},epoch{};
        nlohmann::json nextCommand,preset,importIdentity;
        std::shared_ptr<const content::StagedPublicPackage> stagedPreset;
        std::map<std::string,nlohmann::json> dependencies;
        std::set<std::string> completedDependencies;
        bool registeredPreset{};
    };
    std::optional<PublicPresetFlow> publicPresetFlow_;
    bool publicCatalogCloseDeferred_{},trayQuitRequested_{};
    std::jthread publicCatalogWorker_;
    std::shared_ptr<PublicCatalogPreview> publicCatalogPreview_;
    std::jthread publicCatalogPreviewWorker_;
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    struct AppUpdateWork {
        std::optional<app_update::Candidate> candidate;
        std::optional<app_update::Handoff> handoff;
        std::optional<app_update::Failure> failure;
        std::atomic_uint64_t receivedBytes{};
        std::atomic_bool startingInstaller{};
        std::atomic_bool finished{};
    };
    std::shared_ptr<const app_update::Service> appUpdateService_;
    std::shared_ptr<AppUpdateWork> appUpdateWork_;
    std::optional<app_update::Candidate> appUpdateCandidate_;
    std::optional<app_update::Handoff> appUpdateHandoff_;
    nlohmann::json appUpdateOperation_,appUpdateRejection_;
    std::uint64_t appUpdateReportedBytes_{};
    bool appUpdateCloseDeferred_{},appUpdateNavigationQueued_{};
    std::jthread appUpdateWorker_;
#endif
    HICON trayIcon_{};
    unsigned trayRetryAttempts_{};
    bool trayVersion4_{},trayMenuOpen_{};
    struct TrayRelease { LONG time; POINT point; };
    std::optional<TrayRelease> trayRelease_;
    bool libraryControlsDisabled_{};
    bool sceneSettingsRefreshPending_{},sceneSettingsFullRefreshPending_{},projectStructuralEditActive_{};
    std::vector<std::pair<HWND,std::wstring>> libraryDrafts_;
    std::optional<nlohmann::json> pendingSettingsResume_;
#if WALLPAPER_HUD_STUDIO
    HWND libraryOpen_{};
#endif
    std::wstring libraryMessage_;
    std::string libraryBusyAction_;
    std::wstring stateFile_;
#if WALLPAPER_HUD_STUDIO
    std::filesystem::path studioProfileRoot_;
    std::vector<std::pair<std::string,std::filesystem::path>> studioSourceImports_;
    std::size_t studioSourceImportIndex_{};
    std::optional<std::size_t> studioSourceOptionalStart_;
    bool studioSourceUpdateFailed_{};
    bool studioSourceImportInFlight_{},studioSourceImportFailed_{};
    bool studioBootstrapDone_{};
    bool studioValidationOpen_{};
#endif
    std::filesystem::path bundledManifest_;
    bool bundleApplyPending_{};
    bool stateReady_{}, stateWritable_{true}, stateDirty_{}, stateStopped_{};
    bool restoring_{}, closeRequested_{}, restartOnClose_{};
    bool forceInteractiveSave_{};
    bool projectEditActive_{};
    std::uint64_t lastSave_{};
    std::size_t restoreCursor_{}, restoreSelection_{}, restoreFailures_{};
    std::vector<std::size_t> restoreQueue_;
    std::map<ObjectId,std::size_t> restorePendingRoots_;
    std::optional<std::size_t> restoreInFlight_;
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    struct IsolatedDesktopHostForTests {
        HWND window{};
        ~IsolatedDesktopHostForTests() { if (window) DestroyWindow(window); }
    } isolatedDesktopHostForTests_; // outlives the renderer and loader in this test TU
#endif
#if WALLPAPER_HUD_STUDIO
    DiagnosticsSystem diagnostics_; // outlives all worker/render consumers
    DiagnosticRateTracker rateTracker_;
    DiagnosticRates rates_;
#endif
    std::unique_ptr<RenderingSystem> renderer_;
    RenderCompositionCache renderCompositions_;
    std::pair<std::uint64_t,ObjectId> renderCompositionDetailScope_{};
    ImageScalePreview imageScalePreview_;
    ImageDisplayCache imageDisplayCache_;
    struct PendingDisplayRaster {
        std::uint64_t serial,epoch;
        ImageDisplayCache::Request request;
    };
    std::optional<PendingDisplayRaster> pendingDisplayRaster_;
    std::uint64_t nextDisplayRaster_{};
    std::unique_ptr<ImageLoader> loader_;
    std::unique_ptr<IndicatorBarSampler> indicatorBarSampler_;
    struct BarRefreshState {
        IndicatorBarComponent config;
        std::int32_t updateMs{};
        std::optional<SystemResourceSnapshot> snapshot;
        std::chrono::steady_clock::time_point sampledAt{};
        bool attempted{},pending{};
    };
    struct BarSampleFlight {
        std::uint64_t generation{},epoch{};
        std::string sceneId;
        std::map<ObjectId,std::wstring> drives;
    };
    std::map<ObjectId,BarRefreshState> indicatorBarSamples_;
    IndicatorBarPresentationTargets indicatorBarTargets_;
    std::optional<BarSampleFlight> indicatorBarFlight_;
    std::optional<std::chrono::steady_clock::time_point> indicatorBarNextDue_;
    std::uint64_t indicatorBarSampleGeneration_{};
    std::map<ObjectId,bool> indicatorBarUnavailable_;
    std::map<ObjectId,IndicatorBarDisplay> indicatorBarDisplays_;
    std::map<ObjectId,double> airPreviousFractions_;
    std::map<ObjectId,IndicatorBarDisplay::Clock::time_point> airEmptyUntil_;
    // A disengaged entry remembers a failed optional empty-image load until the
    // path leaves the active scene (or the scene is reloaded).
    std::map<std::wstring,std::optional<std::shared_ptr<const DecodedImage>>> indicatorBarEmptyImages_;
    // Optional loads use the ordinary image worker's shared cache and admission.
    struct AirEmptyRequest { std::wstring path; std::uint64_t generation; };
    std::optional<AirEmptyRequest> loadingAirEmptyRequest_;
    bool indicatorBarTransitioning_{};
    std::vector<std::wstring> durableAssetPins_;
    bool restoreImported_{};
    bool restoreSceneOpeningChanges_{};
    ClockManager clock_;
    AudioSystem audio_;
    struct AudioObjectBinding {
        AudioOwner owner;
        AudioPlaybackComponent source;
        std::optional<AssetAudioPlaylist> playlist;
        std::map<AudioPlaybackHandle,ObjectAudioTrigger> handles;
        std::shared_ptr<const std::string> verifiedMetadata;
    };
    std::map<ObjectId,AudioObjectBinding> audioBindings_;
    std::uint64_t audioBindingSequence_{};
#if WALLPAPER_HUD_STUDIO
    std::string pendingAudioEditRequest_;
    std::optional<FieldTarget> pendingAudioEditReceipt_;
#endif
#if WALLPAPER_HUD_STUDIO
    HWND projectFps_{}, projectFpsApply_{}, projectFpsLabel_{};
#endif
#if WALLPAPER_HUD_STUDIO
    std::unique_ptr<TelemetrySampler> telemetry_;
    TelemetrySnapshot measurement_;
#endif
    std::uint64_t generation_{};
    std::optional<ObjectId> loadingObject_;
    struct PendingBatchImage {
        std::set<ObjectId> targets;
        ProjectBatchComponentEdit edit;
        FieldTarget context;
        std::wstring path;
        std::uint64_t loaderGeneration{};
        std::vector<std::shared_ptr<void>> fontLeases;
    };
    std::optional<PendingBatchImage> loadingBatchImage_;
    bool editMode_{}, closing_{}, rendering_{}, loading_{};
    std::wstring statusText_{L"저장된 object를 불러옵니다."};
    std::wstring smokeImage_;
#if WALLPAPER_HUD_STUDIO
    std::wstring smokeReport_;
#endif
#if WALLPAPER_HUD_STUDIO
    std::uint64_t idleSubmissions_{};
    std::uint64_t edgeMoveSubmissions_{};
    unsigned edgeMoveChecks_{};
    bool contentRefreshVerified_{};
    bool detailTogglesVerified_{}, measurementControlsVerified_{};
    bool instrumentationVerified_{}, sharedSceneVerified_{};
    bool decoderCacheVerified_{};
    std::shared_ptr<const DecodedImage> cacheProbeImage_;
    unsigned smokeStage_{};
    std::uint64_t pausedQueryCycles_{}, pausedUiUpdates_{};
    std::uint64_t telemetryUiUpdates_{};
#endif
    bool loaderStopped_{};
#if WALLPAPER_HUD_STUDIO || (defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST)
    bool samplerStopped_{true};
#endif
#if WALLPAPER_HUD_STUDIO
    bool samplerFailed_{}, disableGpuMetrics_{};
#endif
#if WALLPAPER_HUD_STUDIO
    ULONGLONG smokeDeadline_{};
#endif
    int exitCode_{};
#if WALLPAPER_HUD_STUDIO
    std::wstring devResumeFile_;
    std::optional<DevSession> devResume_;
    std::optional<DevSession> pendingStudioValidationResume_;
#endif
    unsigned uiWorkDepth_{};
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    bool isolatedDesktopForTests_{};
    bool studioValidationFixtureForTests_{true};
    unsigned sceneInputFocusRequestsForTests_{};
    PersistenceSystem::BeforeWrite beforeWriteForTests_;
#endif
};

#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
void logPresetApplyFailure(std::string_view status, std::string_view code, std::string_view stage,
    std::optional<HRESULT> nativeCode={}) noexcept try {
    if (status=="completed" || status=="canceled" || status=="confirmation_required" ||
        code=="REQUEST_CANCELED" || code=="PUBLIC_CONTENT_CANCELLED" || code=="PRESET_CONFIRM_REQUIRED" ||
        code=="PRESET_ASSET_CHANGES_CONFIRM_REQUIRED" || code=="WORKSPACE_DECISION_REQUIRED" ||
        code=="PRESET_PLAN_CHANGED" || nativeCode==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
    support_log::FailureDetails details{.appVersion=buildInfo::id,.stage=stage};
    if (nativeCode && FAILED(*nativeCode)) details.nativeCode=static_cast<std::uint32_t>(*nativeCode);
    support_log::recordFailure(currentInstalledUserProfilePaths().logRoot,support_log::Operation::PresetApply,code,details);
} catch (...) {}
#endif

#include "native/domains/scene/slot_highlight_controller.inl"
#include "native/domains/rendering/presentation_controller.inl"
#include "native/domains/settings/fullscreen_playback_controller.inl"
#include "native/domains/animation/animation_loop_controller.inl"
#include "particle_effect_controller.inl"
#include "native/domains/scene/item_drag_controller.inl"
#include "library_controller.inl"
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
#include "native/domains/assets/public_catalog_controller.inl"
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
#include "native/domains/app_update/app_update_controller.inl"
#endif
#include "native/domains/editor/object_library_controller.inl"
#include "native/domains/audio/audio_controller.inl"
#include "native/domains/editor/interactive_user_edit_controller.inl"
#include "native/domains/editor/edit_mode_controller.inl"
#include "native/domains/editor/edit_mode_resize_transaction.inl"
#include "native/domains/editor/edit_mode_input_controller.inl"
#include "native/domains/editor/object_group_count_preview_controller.inl"
#include "native/domains/editor/object_editor_controller.inl"
#include "native/domains/editor/object_editor_app_picker.inl"
#include "native/domains/editor/edit_mode_resize_input.inl"
#include "native/domains/editor/object_editor_image_style_controller.inl"
#include "native/domains/editor/object_editor_section_image_paste.inl"
#include "native/domains/editor/object_editor_section_paste.inl"
#include "native/domains/editor/object_editor_section_reset.inl"
#include "native/domains/editor/object_editor_section_item_delete.inl"
#include "native/domains/editor/object_editor_section_clipboard.inl"
#include "native/domains/settings/detail_scene_settings.inl"
#include "native/domains/settings/detail_scene_thumbnail_controller.inl"
#include "native/domains/scene/detail_scene_runtime.inl"
#include "native/domains/editor/offscreen_placement_controller.inl"
#include "native/domains/settings/settings_field_controller.inl"
#if WALLPAPER_HUD_STUDIO
#include "native_field_controller.inl"
#endif
#include "native/domains/editor/image_field_controller.inl"
#include "native/domains/editor/project_edit_controller.inl"
#include "native/domains/editor/scene_history_controller.inl"
#if WALLPAPER_HUD_STUDIO
#include "native/domains/editor/project_preview_controller.inl"
#include "native/domains/editor/text_controller.inl"
#include "native/domains/editor/image_shadow_controller.inl"
#include "native/domains/editor/studio_project_edit_controller.inl"
#include "studio_authoring_controller.inl"
#include "studio_particle_controller.inl"
#include "studio_native_controls.inl"
#include "studio_native_diagnostics.inl"
#include "studio_native_smoke.inl"
#include "studio_development_session.inl"
#include "studio_native_messages.inl"
#include "studio_host_lifecycle.inl"
#include "studio_library_controller.inl"
#else
#include "user_authoring_adapters.inl"
#endif

#if !WALLPAPER_HUD_STUDIO
void Probe::createControls() {}
void Probe::layout(bool) {}
void Probe::resizeForDetails(bool) {}
#endif

bool Probe::applyOutlineToggle(bool enabled) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!hasSelection() || closing_ || restoring_ || closeRequested_ || isolationEnabled_) return false;
    cancelDrag();
    std::vector<std::pair<std::size_t,bool>> previous;
    for (std::size_t index=0;index<sceneManager_.objects().size();++index) {
        const auto& object=sceneManager_.objects()[index];
        if (!object.basic.outline || !selectionManager_.ids().contains(object.id)) continue;
        previous.emplace_back(index,object.basic.outline && object.basic.outline->enabled); sceneManager_.setOutlineEnabled(object.id,enabled);
    }
    if (previous.empty()) return false;
    sceneCache_.invalidateOutlines();
    if (!synchronizeScene()) {
        for (const auto& [index,value]:previous) sceneManager_.setOutlineEnabled(sceneManager_.objects()[index].id,value);
        sceneCache_.invalidateOutlines();
        synchronizeScene(); fields(); status(L"Outline을 표시하지 못했습니다."); return false;
    }
    fields(); saveState(); status(enabled?L"Outline을 켰습니다.":L"Outline을 껐습니다.");
    return true;
}

void Probe::refreshScreen() {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    projectStatusDirty_=true;
    const auto native=readMonitorEnvironment();
    if (!native) throw E_FAIL;
    const auto reference=responsiveLayout_.value_or(ResponsiveLayout::capture(*native));
    const auto resolved=reference.resolve(*native);
    if (!resolved) throw E_INVALIDARG;
    responsiveLayout_=reference;
    if (screen_==*resolved) {
        if (renderer_) synchronizeScene();
        return;
    }
    cancelDrag();
    cancelParticleEffect(false);
    screen_=*resolved; appbarHolesDirty_=true;
    desktopPlayback_.refresh(screen_);
    editorRenderCache_.clear(); clock_.invalidateSet();
    if (!hoverCalls_.received().empty()) synchronizeHoverBindings();
    if (renderer_ || (displayPresentationSuppressed_ && stateReady_ && !restoring_)) synchronizeScene();
    information(); fields();
}

#if !WALLPAPER_HUD_STUDIO
void Probe::information() {}
void Probe::telemetryInformation() {}
void Probe::configureIsolation(bool) {}
void Probe::isolationReadiness() {}
bool Probe::beginIsolatedDrag() { return false; }
void Probe::endIsolatedDrag(bool) {}
#endif
void Probe::fields() {
    if (!studioValidationLive()) return;
    refreshTextEditor();
    refreshImageEditor();
    if (uiFrozen_) return;
    const bool editable=!closing_ && !restoring_ && !closeRequested_ && !isolationEnabled_;
    enableStudioFpsFields(editable);

    updateStudioIsolationControl();
    if (restoring_ || closeRequested_) for (auto window:children_) EnableWindow(window,FALSE);
    refreshProjectStatus();
}

void Probe::dragFields(bool finished) {
    // No inspection work on pointer moves. Refresh once the gesture finishes.
    if (finished) { dragSelectionChanged_=false; fields(); }
}
void Probe::status(std::wstring value) { if (sceneHistory_.previewApplying()) return; statusText_ = std::move(value); information(); }

void Probe::actionFields() { refreshProjectStatus(); }
const SceneObject* Probe::selectedSlotGrid() {
    if (!hasSelection()) return nullptr;
    if (!selected().slot()) return nullptr;
    const auto parent=slotGroupOf(sceneManager_.objects(),sceneManager_.graph(),selected().id); if (!parent) return nullptr;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(*parent); if (found==indices.end()) return nullptr;
    const auto& group=sceneManager_.objects()[found->second]; return group.slotGroup()?&group:nullptr;
}
const SceneObject* Probe::inspectorSlotGroup() {
    if (!hasSelection()) return nullptr;
    if (selected().slotGroup()) return &selected();
    const auto group=selectedSlotGrid();
    const auto config=group?group->slotGroup():nullptr;
    return config && config->countX==1 && config->countY==1?group:nullptr;
}
const SceneObject* Probe::editableImageObject() {
    if (!hasSelection()) return nullptr;
    return selected().basic.image?&selected():nullptr;
}
bool Probe::maintainSlots() {
    const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
    const auto result=sceneManager_.maintainSlots({});
    slotPreparationError_=result.error;
    if (FAILED(result.error)) {
        if (result.statusRequired) status(L"슬롯 변경을 중단했습니다. 사용자 내용·중복 칸·저장 한도를 먼저 해결하세요.");
        return false;
    }
    if (result.groupsChanged) sceneCache_.invalidateStructure();
    else for (auto id:result.moved) sceneCache_.invalidateObject(id);
    if (primary) {
        const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& object) { return object.id==*primary; });
        selectionManager_.setPrimaryIndex(found==sceneManager_.objects().end()?noSelection:static_cast<std::size_t>(found-sceneManager_.objects().begin()));
    }
    selectionManager_.retainIds(sceneManager_.graph());
    return result.changed();
}
bool Probe::loadMissingSlotImages(const std::set<ObjectId>& deletedObjects) {
    if (!synchronizeAssetScriptState(deletedObjects)) return false;
    {
        for (const auto id:sceneManager_.reuseLoadedImages()) sceneCache_.invalidateGeometry(id);
        if (sceneHistory_.previewApplying()) { synchronizeScene(); return false; }
    }

    restoreQueue_.clear();
    sceneCache_.setTooltipRuntimeEnabled(sceneEffects().objectHover);
    sceneCache_.refreshTooltipManagement(sceneManager_.objects(),sceneManager_.graph());
    for (std::size_t index=0;index<sceneManager_.objects().size();++index) {
        const auto& object=sceneManager_.objects()[index];
        if ((object.slot() || object.hoverDisplay() || sceneCache_.managedTooltipTarget(object.id)) &&
            object.basic.image && !object.image() && !object.basic.image->path.empty())
            restoreQueue_.push_back(index);
    }
    if (restoreQueue_.empty()) return false;
    restoreSelection_=selectionManager_.primaryIndex(); restoreCursor_=restoreFailures_=0;
    restoring_=true; restoreImported_=true; prepareRestoreGroups(); stateUi(false); restoreNextImage(); return true;
}

void Probe::restoreGroupChanged(ObjectId root) {
    presentation_.invalidate(); clock_.invalidateSet();
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    const auto found=hierarchy.indices.find(root); if (found==hierarchy.indices.end()) return;
    for (auto pos=hierarchy.start[found->second];pos<hierarchy.end[found->second];++pos)
        sceneCache_.checkActivity(sceneManager_.objects()[hierarchy.traversal[pos]].id);
}
void Probe::prepareRestoreGroups() {
    restorePendingRoots_.clear(); restoreInFlight_.reset();
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    // Keep Sorting Layer/Order In Layer within each root, but finish one complete
    // hierarchy before decoding another root's images.
    std::map<std::size_t,std::size_t> rank;
    for (auto index:restoreQueue_) {
        const auto root=hierarchy.roots[index];
        if (!rank.contains(root)) rank.emplace(root,rank.size());
        if (sceneManager_.objects()[index].basic.image && !sceneManager_.objects()[index].basic.image->path.empty()) ++restorePendingRoots_[sceneManager_.objects()[root].id];
    }
    std::stable_sort(restoreQueue_.begin(),restoreQueue_.end(),[&](auto a,auto b) {
        return rank.at(hierarchy.roots[a])<rank.at(hierarchy.roots[b]);
    });
    for (const auto& [root,_]:restorePendingRoots_) restoreGroupChanged(root);
}

void Probe::stateUi(bool enabled) {
    if (!studioValidationLive()) return;
    projectStatusDirty_=true;
    for (auto window : children_) EnableWindow(window,enabled);
    if (enabled) {
        fields();
        highlightFields();
        if (isolationEnabled_) {
            disableStudioIsolationControls();
        }
        refreshHistoryButtons();
    }
}
void Probe::acceptDurableScene(const ProbeState& scene,const SceneEditSystem::Images& images,bool remember,
    const SceneSnapshot::Ref& prepared,std::optional<SceneEditSystem::SelectionChange> selection) {
    const auto& durable=sceneHistory_.durableSnapshot();
    if (durable && scene.sceneId==durable->header().sceneId && scene.generation<durable->generation()) return;
    if (durable && scene.sceneId!=durable->header().sceneId) sceneHistory_.clear();
    if (remember && durable && scene.sceneId==durable->header().sceneId && scene.generation>durable->generation()) {
        if (prepared) {
            sceneHistory_.recordSnapshot(durable,prepared,{},false,std::move(selection));
            try { sceneHistory_.retainLatestHistoryImages(images); } catch (...) { sceneHistory_.clear(); }
        } else {
            SceneEditTransaction edit; edit.before=*sceneHistory_.durableState();
            if (SUCCEEDED(edit.prepare(scene))) sceneHistory_.record(edit,sceneHistory_.durableImages(),images);
        }
    }
    sceneHistory_.acceptDurableScene(scene,images,prepared);
    forceInteractiveSave_=false;
    if (state_) state_->acknowledgeDurable(scene.sceneId,scene.generation);
    completeQueuedSave(scene,S_OK);
    if (prepared) {
        durableAssetPins_.clear();
        prepared->appendResourcePaths(durableAssetPins_);
    } else durableAssetPins_=sceneResourcePaths(scene);
    sceneManager_.observeNextObjectId(scene.nextObjectId);
    workspaceSceneId_=scene.sceneId; workspaceGeneration_=scene.generation;
    stateDirty_=false; projectSaveError_=S_OK; projectStatusDirty_=true;
    // Keep the in-flight owner through its terminal response. The newer durable
    // transaction makes an older queued candidate obsolete without losing I/O ownership.
    sceneHistory_.discardObsoleteLatest(scene);
    refreshAssetPins();
}
void Probe::queueStateSave() {
    if (sceneHistory_.interactiveSaveInFlight()) return;
    if (!state_ || !stateReady_ || !stateWritable_ || restoring_ || uiFrozen_ || closing_ || sceneHistory_.hasInFlightSave() || !sceneHistory_.hasLatestSave()) return;
    // The inverse starts at the last durable state at dispatch, while candidate
    // and bytes already contain every earlier accepted field change.
    const auto* candidate=sceneHistory_.prepareLatestSave();
    const auto sequence=state_->requestPrepared(candidate->edit.candidate,candidate->edit.encodedCandidate);
    if (!sequence) {
        projectSaveError_=HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA); projectStatusDirty_=true;
        status(L"저장 요청을 접수하지 못했습니다. 확정 후보를 보존합니다."); return;
    }
    lastSave_=sequence;
    sceneHistory_.admitLatestSave(sequence);
    projectSaveError_=S_OK; refreshAssetPins();
}
void Probe::refreshAssetPins() {
    if (!loader_ || !stateReady_ || !stateWritable_) return;
    if (libraryService_ && !libraryInitialized_) return;
    auto pins=durableAssetPins_;
    pins.insert(pins.end(),libraryPins_.begin(),libraryPins_.end());
    if (editModeClipboard_ && (editModeClipboard_->scene!=workspaceSceneId_ ||
        editModeClipboard_->epoch!=workspaceEpoch_)) editModeClipboard_.reset();
    if (editModeClipboard_) pins.insert(pins.end(),editModeClipboard_->imagePins.begin(),editModeClipboard_->imagePins.end());
    if (objectEditorSectionClipboard_)
        pins.insert(pins.end(),objectEditorSectionClipboard_->imagePins.begin(),objectEditorSectionClipboard_->imagePins.end());
    if (libraryRollbackEditMode_ && libraryRollbackEditMode_->clipboard) {
        const auto& rollbackPins=libraryRollbackEditMode_->clipboard->imagePins;
        pins.insert(pins.end(),rollbackPins.begin(),rollbackPins.end());
    }
    if (pendingEditModeChange_ && pendingEditModeChange_->change.candidate) {
        for (const auto& object:pendingEditModeChange_->change.candidate->objects)
            if (pendingEditModeChange_->change.affected.contains(object.id) && object.basic.image &&
                !object.basic.image->path.empty()) pins.push_back(object.basic.image->path);
    }
    for (const auto& object:sceneManager_.objects()) {
        if (object.basic.image && !object.basic.image->path.empty()) pins.push_back(object.basic.image->path);
        if (object.basic.audioPlayback && !object.basic.audioPlayback->path.empty()) pins.push_back(object.basic.audioPlayback->path);
        if (object.custom.indicatorBar && !object.custom.indicatorBar->emptyImagePath.empty()) pins.push_back(object.custom.indicatorBar->emptyImagePath);
    }
    for (const auto& playlist:sceneManager_.audioState().playlists) for (const auto& path:playlist.tracks) pins.push_back(path);
    sceneHistory_.appendSavePins(pins);
    const auto dataRoot=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
    registerProfileResources(dataRoot,"scene.live",pins);
    auto historyPins=sceneHistory_.leases();
    registerProfileResources(dataRoot,"scene.undo",historyPins);
    pins.insert(pins.end(),historyPins.begin(),historyPins.end());
    loader_->collectAssets(std::move(pins));
}
void Probe::saveState(bool lightweightUi) {
    if (pendingEditModeCutPlacement_) return;
    using SaveClock=std::chrono::steady_clock;
    struct SaveTiming {
        SaveClock::time_point started=SaveClock::now();
        std::uint64_t reconcileUs{},snapshotUs{},prepareUs{},acceptUs{},queueUs{},uiUs{};
        std::uint64_t outlineUs{},settingsUs{},projectStatusUs{},textEditorUs{},imageEditorUs{};
        const char* outcome="skipped";
        ~SaveTiming() noexcept {
            const auto totalUs=std::chrono::duration_cast<std::chrono::microseconds>(SaveClock::now()-started).count();
            if (totalUs<50000) return;
            try { HUD_LOG_EVENT(LogLevel::Info,"scene","save_ui_slow",
                {{"totalUs",totalUs},{"reconcileUs",reconcileUs},{"snapshotUs",snapshotUs},
                    {"prepareUs",prepareUs},{"acceptUs",acceptUs},{"queueUs",queueUs},
                    {"uiUs",uiUs},{"outlineUs",outlineUs},{"settingsUs",settingsUs},
                    {"projectStatusUs",projectStatusUs},{"textEditorUs",textEditorUs},
                    {"imageEditorUs",imageEditorUs},{"outcome",outcome}}); } catch (...) {}
        }
    } timing;
    const auto elapsed=[](SaveClock::time_point start) {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(SaveClock::now()-start).count());
    };
    if (sceneHistory_.previewApplying() || sceneHistory_.traversalPending()) return;
    projectStatusDirty_=true;
    if (!state_ || !stateReady_ || restoring_ || closing_) return;
    sceneManager_.detachStaleSlotItemSizeLinks();
    const auto publishEditUi=[&] {
        if (!lightweightUi) updateSettings();
        else if (!userEditBindings_) updateSettingsAfterSceneEdit();
        else {
            updateInteractiveUserEdit({},false);
            refreshObjectEditor(true);
        }
    };
    if (!projectEditActive_) {
        // Ordinary user edits preserve object membership. Their
        // current scene can be accepted without the Studio script reconcile
        // or a complete scene encode on the UI thread. The persistence worker
        // performs the final encode after the quiet period.
        auto fastStage=SaveClock::now();
        auto current=workspaceSnapshot();
        timing.snapshotUs=elapsed(fastStage);
        fastStage=SaveClock::now();
        const auto previous=sceneHistory_.acceptedSnapshot();
        if (previous) {
            current.nextObjectId=std::max(current.nextObjectId,previous->header().nextObjectId);
        }
        bool stableMembership=previous && previous->size()==current.objects.size();
        if (stableMembership) {
            std::size_t index{};
            previous->forEachObject([&](const SavedObject& object) {
                if (object.id!=current.objects[index++].id) stableMembership=false;
            });
        }
        if (stableMembership && SUCCEEDED(slotPreparationError_) && workspaceGeneration_!=UINT64_MAX) {
            const auto& header=previous->header();
            const auto sameLayout=[](const std::optional<ResponsiveLayout>& a,const std::optional<ResponsiveLayout>& b) {
                return a.has_value()==b.has_value() && (!a ||
                    (a->referenceWidth==b->referenceWidth && a->referenceHeight==b->referenceHeight));
            };
            const bool sameContentHeader=header.sceneId==current.sceneId && header.topmost==current.topmost &&
                header.links==current.links &&
                sameLayout(header.responsiveLayout,current.responsiveLayout) &&
                (sceneHistory_.interactiveEnabled() || previous->libraryMetadata()==current.libraryMetadata);
            bool sameObjects=sameContentHeader;
            if (sameObjects) {
                std::size_t index{};
                previous->forEachObject([&](const SavedObject& object) {
                    if (sameObjects && !sameSavedObject(object,current.objects[index])) sameObjects=false;
                    ++index;
                });
            }
            const bool contentChanged=!sameContentHeader || !sameObjects;
            const bool unchanged=!contentChanged && header.selectedId==current.selectedId &&
                header.framesPerSecond==current.framesPerSecond &&
                header.settingsTab==current.settingsTab &&
                header.selectedHighlight==current.selectedHighlight &&
                header.nextObjectId==current.nextObjectId;
            if (unchanged) {
                timing.prepareUs=elapsed(fastStage);
                timing.outcome="unchanged";
                publishEditUi();
                refreshProjectStatus(); return;
            }
            current.generation=workspaceGeneration_+1;
            SceneSnapshot::Ref accepted;
            if (SUCCEEDED(validateSceneContent(current))) try { accepted=SceneSnapshot::fromState(current); }
                catch (...) {}
            if (accepted) {
                timing.prepareUs=elapsed(fastStage);
                fastStage=SaveClock::now();
                timing.outcome="accept";
                SceneEditSystem::Images images;
                for (const auto& object:sceneManager_.objects())
                    if (object.basic.image && !object.basic.image->path.empty()) images[object.basic.image->path]=object.image();
                workspaceGeneration_=current.generation;
                workspaceLibraryMetadata_=current.libraryMetadata;
                sceneManager_.observeNextObjectId(current.nextObjectId);
                sceneHistory_.acceptNative(accepted,std::move(images),GetTickCount64(),contentChanged);
                if (contentChanged) recordOffscreenPlacement(previous,accepted);
                const char* bindingReason=nullptr;
                if (userEditBindings_ && !sameInteractiveBindingContext(*previous,*accepted,&bindingReason)) {
                    try { HUD_LOG_EVENT(LogLevel::Info,"user_edit","binding_context_changed",
                        {{"reason",bindingReason?bindingReason:"unknown"},{"path","native"},
                            {"generation",accepted->generation()}}); } catch (...) {}
                    userEditBindings_.reset(); interactiveControlIndices_.clear();
                    libraryModel_["userEdit"].erase("interactiveVersion"); libraryModel_["userEdit"].erase("bindingToken");
                    librarySnapshotDirty_=true;
                    requestLibrarySnapshot();
                } else if (currentPlacementBindings(*previous)) retainPlacementBindingsFor(*accepted);
                if (sceneHistory_.hasPreview()) sceneHistory_.advancePreviewBase(current,sceneHistory_.acceptedImages());
                slotPreparationError_=S_OK;
                projectSaveError_=projectEditSaveError_=S_OK;
                timing.acceptUs=elapsed(fastStage);
                fastStage=SaveClock::now();
                stateDirty_=true;
                queueInteractiveSave(); refreshAssetPins();
                timing.queueUs=elapsed(fastStage);
                fastStage=SaveClock::now();
                publishEditUi();
                refreshProjectStatus(); refreshTextEditor(); refreshImageEditor();
                timing.uiUs=elapsed(fastStage);
                timing.outcome="debounced"; return;
            }
        }
    }
    auto stage=SaveClock::now();
    timing.outcome="reconcile";
    if (!synchronizeAssetScriptState()) {
        timing.reconcileUs=elapsed(stage); timing.outcome="reconcile_failed";
        if (sceneHistory_.acceptedState()) applyLibraryScene(*sceneHistory_.acceptedState(),sceneHistory_.acceptedImages(),false);
        updateSettings();return;
    }
    timing.reconcileUs=elapsed(stage);
    stage=SaveClock::now(); timing.outcome="snapshot";
    auto snapshot=workspaceSnapshot();
    snapshot.libraryMetadata=workspaceLibraryMetadata_;
    timing.snapshotUs=elapsed(stage);
    if (workspaceGeneration_==UINT64_MAX) {
        timing.outcome="generation_exhausted";
        try { HUD_LOG_EVENT(LogLevel::Error,"scene","save_rejected",{{"errorCode","SCENE_GENERATION_EXHAUSTED"},{"hresult",static_cast<std::int32_t>(E_INVALIDARG)},{"sceneId",workspaceSceneId_}}); } catch (...) {}
        projectEditSaveError_=E_INVALIDARG; status(L"장면 revision이 소진되어 변경을 저장할 수 없습니다."); return;
    }
    snapshot.generation=workspaceGeneration_+1;
    stage=SaveClock::now(); timing.outcome="prepare";
    auto candidate=sceneHistory_.prepareCandidate(snapshot,slotPreparationError_);
    timing.prepareUs=elapsed(stage);
    auto& edit=candidate.edit;
    const auto prepared=candidate.code;
    slotPreparationError_=S_OK;
    if (FAILED(prepared)) {
        timing.outcome="candidate_rejected";
        try { HUD_LOG_EVENT(LogLevel::Error,"scene","candidate_rejected",{{"errorCode","SCENE_CANDIDATE_REJECTED"},{"hresult",static_cast<std::int32_t>(prepared)},{"sceneId",workspaceSceneId_},{"generation",snapshot.generation}}); } catch (...) {}
        projectEditSaveError_=prepared;
        if (sceneHistory_.acceptedState()) applyLibraryScene(*sceneHistory_.acceptedState(),sceneHistory_.acceptedImages(),false);
        status(L"변경 후보를 적용하지 않았습니다. 원본을 유지하며 충돌·저장 한도를 해결해야 합니다. "+hresultText(prepared));
        updateSettings(); return;
    }
    std::set<ObjectId> policyChanges;
    sceneManager_.applyManagedPolicies(edit.candidate,policyChanges);
    if (!policyChanges.empty()) {
        for (const auto id:policyChanges) sceneCache_.invalidateObject(id);
        if (!synchronizeScene()) {
            projectEditSaveError_=E_FAIL;
            if (sceneHistory_.acceptedState()) applyLibraryScene(*sceneHistory_.acceptedState(),sceneHistory_.acceptedImages(),false);
            return;
        }
    }
    if (edit.changes.empty()) {
        timing.outcome="unchanged"; stage=SaveClock::now();
        updateSettings(); refreshProjectStatus(); timing.uiUs=elapsed(stage); return;
    }
    stage=SaveClock::now(); timing.outcome="accept";
    SceneEditSystem::Images images;
    for (const auto& object:sceneManager_.objects()) if (object.basic.image && !object.basic.image->path.empty()) images[object.basic.image->path]=object.image();
    const auto previousAccepted=sceneHistory_.acceptedSnapshot();
    SceneSnapshot::Ref accepted;
    try { accepted=SceneSnapshot::fromState(edit.candidate); }
    catch (HRESULT code) {
        if (previousAccepted) applyLibraryScene(previousAccepted->materialize(),sceneHistory_.acceptedImages(),false);
        projectEditSaveError_=code;
        status(code==E_ACCESSDENIED?L"객체의 그룹을 먼저 해제하세요.":L"편집한 장면을 승인할 수 없습니다.");
        return;
    }
    workspaceGeneration_=snapshot.generation;
    workspaceLibraryMetadata_=edit.candidate.libraryMetadata;
    sceneManager_.observeNextObjectId(edit.candidate.nextObjectId);
    sceneHistory_.acceptNative(accepted,images,GetTickCount64(),
        !SceneEditSystem::sameContent(edit.before,edit.candidate));
    recordOffscreenPlacement(previousAccepted,accepted);
    const char* bindingReason=nullptr;
    if (userEditBindings_ && previousAccepted &&
        !sameInteractiveBindingContext(*previousAccepted,*sceneHistory_.acceptedSnapshot(),&bindingReason)) {
        try { HUD_LOG_EVENT(LogLevel::Info,"user_edit","binding_context_changed",
            {{"reason",bindingReason?bindingReason:"unknown"},{"path","reconcile"},
                {"generation",sceneHistory_.acceptedGeneration()}}); } catch (...) {}
        userEditBindings_.reset(); interactiveControlIndices_.clear();
        libraryModel_["userEdit"].erase("interactiveVersion"); libraryModel_["userEdit"].erase("bindingToken");
        librarySnapshotDirty_=true;
        requestLibrarySnapshot();
    } else if (previousAccepted && currentPlacementBindings(*previousAccepted)) retainPlacementBindingsFor(*accepted);
    if (sceneHistory_.hasPreview()) sceneHistory_.advancePreviewBase(edit.candidate,images);
    timing.acceptUs=elapsed(stage);
    stage=SaveClock::now(); timing.outcome="queue";
    stateDirty_=true;
    queueInteractiveSave();
    refreshAssetPins();
    timing.queueUs=elapsed(stage);
    stage=SaveClock::now(); timing.outcome="ui_refresh";
    timing.outlineUs=0; stage=SaveClock::now();
    if (projectStructuralEditActive_) updateSettingsAfterSceneEdit();
    else publishEditUi();
    timing.settingsUs=elapsed(stage); stage=SaveClock::now();
    refreshProjectStatus(); timing.projectStatusUs=elapsed(stage); stage=SaveClock::now();
    refreshTextEditor(); timing.textEditorUs=elapsed(stage); stage=SaveClock::now();
    refreshImageEditor(); timing.imageEditorUs=elapsed(stage);
    timing.uiUs=timing.outlineUs+timing.settingsUs+timing.projectStatusUs+timing.textEditorUs+timing.imageEditorUs;
    timing.outcome="queued";
}
bool Probe::synchronizeAssetScriptState(const std::set<ObjectId>& deletedObjects) {
    try {
        auto snapshot=workspaceSnapshot();
        // An image restore may finish after the typed edit scope has ended.
        if (projectEditActive_ || restoreImported_) snapshot.libraryMetadata=workspaceLibraryMetadata_;
        edit_mode::pruneSceneEdits(snapshot);
#if WALLPAPER_HUD_STUDIO
        const auto* before=sceneHistory_.acceptedState();
        asset_script::reconcileWorkspace(snapshot,before,assetCreationScript_,assetCloneOwners_,deletedObjects);
        if (before && asset_script::readWorkspace(snapshot).is_object()) asset_edit::recordStudioDraftOrigins(snapshot,*before);
#else
        (void)deletedObjects;
#endif
        workspaceLibraryMetadata_=std::move(snapshot.libraryMetadata);
        return true;
    } catch (HRESULT code) { projectEditSaveError_=code; }
      catch (...) { projectEditSaveError_=E_INVALIDARG; }
#if WALLPAPER_HUD_STUDIO
    status(L"스크립트 소속·참조·노출 옵션을 확인하세요. 새 객체는 소속 스크립트를 명시해야 합니다.");
#else
    status(L"장면 편집 참조를 정리하지 못했습니다.");
#endif
    return false;
}
void Probe::receiveSavedStates() {
    if (!state_ || librarySceneBusy()) return;
    bool completedSave=false;
    while (const auto result=state_->takeSave()) {
        if (settleEditModeCutSave(*result)) {completedSave=true;continue;}
        if (sceneHistory_.completeInteractiveSave(result->sequence,result->code,result->superseded,GetTickCount64())) {
            if (!result->superseded || FAILED(result->code))
                sceneHistory_.completeQueuedSave(result->sceneId,result->generation,result->code,workspaceEpoch_);
            stateDirty_=sceneHistory_.interactiveDirty() || sceneHistory_.hasLatestSave();
            projectSaveError_=sceneHistory_.interactiveSaveError(); projectStatusDirty_=true;
            if (SUCCEEDED(result->code) && !result->superseded) {
                durableAssetPins_.clear();
                if (const auto& durable=sceneHistory_.durableSnapshot()) durable->appendResourcePaths(durableAssetPins_);
            }
            // Retire the finished save's roots only after its exact durable
            // snapshot/images have taken ownership, including older completions.
            refreshAssetPins();
            updateInteractiveUserEdit({},false);
            if (settleDetailSceneSettingsSave(result->sceneId,result->generation,result->code)) updateSettings(false);
            flushDetailSceneThumbnails();
            if (FAILED(result->code)) {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
                rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED");
#endif
                failTrayRestart();
                if (closeRequested_) { closeRequested_=false; stateUi(true); }
                status(L"화면 변경을 유지합니다. 백그라운드 저장을 다시 시도합니다. "+hresultText(result->code));
            }
            finishInteractiveBarrier(); queueInteractiveSave();
            if (closeRequested_ && !stateDirty_ && state_->idle()) { closeRequested_=false; close(); }
            continue;
        }
        auto completed=sceneHistory_.completeInFlightSave(result->sequence);
        if (!completed) continue;
        const auto* durable=sceneHistory_.durableState();
        const bool obsolete=result->sceneId!=workspaceSceneId_ || (durable && durable->sceneId==result->sceneId && durable->generation>result->generation);
        if (obsolete) {
            if (sceneHistory_.traversalMatches(result->generation)) {
                sceneHistory_.clearTraversal(); sceneHistory_.clear(); stateUi(true);
            }
            continue;
        }
        completedSave=true;
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        if (FAILED(result->code)) rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED");
#endif
        if (!result->superseded || FAILED(result->code)) completeQueuedSave(completed->edit.candidate,result->code);
        try { HUD_LOG_EVENT(FAILED(result->code)?LogLevel::Error:LogLevel::Info,"scene","save_completed",
            {{"sceneId",result->sceneId},{"generation",result->generation},{"hresult",static_cast<std::int32_t>(result->code)},
                {"superseded",result->superseded},{"errorCode",FAILED(result->code)?"SCENE_SAVE_FAILED":""}}); } catch (...) {}
        projectSaveError_=result->code;
        const bool history=sceneHistory_.traversalMatches(result->generation);
        if (SUCCEEDED(result->code) && !result->superseded) {
            // Reuse durable save completion: preview/input frames never enter
            // history, and traversing history is not a new ordinary edit.
            if (history) sceneHistory_.complete(sceneHistory_.traversalRedo());
            else if (!completed->historyRecorded) sceneHistory_.record(completed->edit,sceneHistory_.durableImages(),completed->images);
            sceneHistory_.setDurable(std::move(completed->edit.candidate),std::move(completed->images));
            durableAssetPins_=sceneResourcePaths(*sceneHistory_.durableState());
            stateDirty_=sceneHistory_.hasLatestSave() || workspaceGeneration_>result->generation;
        } else if (sceneHistory_.interactiveEnabled()) {
            // Once interactive options participate in the cumulative scene,
            // a failed legacy/gesture save also retains the accepted screen.
            sceneHistory_.failInteractiveSave(result->code,GetTickCount64()); stateDirty_=true;
            failTrayRestart();
            closeRequested_=false; stateUi(true);
        } else if (!sceneHistory_.hasLatestSave() && workspaceGeneration_==result->generation) {
            failTrayRestart();
            closeRequested_=false;
            if (sceneHistory_.durableState()) {
                const auto restored=applyLibraryScene(*sceneHistory_.durableState(),sceneHistory_.durableImages(),false);
                if (SUCCEEDED(restored)) { sceneHistory_.restoreAcceptedFromDurable(); stateDirty_=false; }
                else stateWritable_=false;
            }
            stateUi(true);
            status(L"장면 저장에 실패하여 마지막 정상 장면을 유지합니다. "+hresultText(result->code));
        }
        if (history) { sceneHistory_.clearTraversal(); stateUi(true); }
        // A failed older write cannot undo newer fields. The latest cumulative
        // candidate still owns their resources and receives its own durable result.
    }
    if (!completedSave) {
        queueStateSave(); queueInteractiveSave(); finishInteractiveBarrier();
        if (closeRequested_ && !stateDirty_ && state_->idle()) { closeRequested_=false; close(); }
        return;
    }
    queueStateSave(); queueInteractiveSave(); refreshAssetPins();
    flushDetailSceneThumbnails();
    if (completedSave && !stateDirty_ && stateReady_ && !restoring_ &&
        (!sceneHistory_.interactiveEnabled() || !userEditBindings_)) requestLibrarySnapshot();
    projectStatusDirty_=true; refreshProjectStatus(); updateSettings();refreshTextEditor();refreshImageEditor();
    if (closeRequested_ && !stateDirty_ && state_->idle()) { closeRequested_=false; close(); }
}
#if WALLPAPER_HUD_STUDIO
static nlohmann::json legacyStudioGalleryFavorites(const std::filesystem::path& environment) {
    try {
        const auto path=profile_detail::ioPath(environment);
        if (!std::filesystem::exists(path) || std::filesystem::file_size(path)>1024*1024) return {};
        std::ifstream input(path,std::ios::binary);
        const auto saved=nlohmann::json::parse(input);
        if (!hasCurrentEnvironmentVersion(saved) ||
            !saved.value("navigation",nlohmann::json::object()).is_object()) return {};
        const auto settings=saved.value("settings",nlohmann::json::object());
        if (!settings.is_object()) return {};
        const auto found=settings.find(objectEditorGalleryFavoritesField);
        if (found!=settings.end() && validObjectEditorGalleryFavorites(*found)) return *found;
    } catch (...) {} // Library initialization reports unresolved environment data.
    return {};
}
static void migrateStudioProfileOnLoad(const std::filesystem::path& stateFile,ProbeState& scene,std::stop_token stop) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(com)) throw com;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    LibraryManager::normalizeSavedAssetInstances(stateFile,scene,stop);
    const auto favorites=legacyStudioGalleryFavorites(stateFile.parent_path()/L"environment.json");
    gallery_profile::migrateLegacyProfile(stateFile,scene,favorites,stop);
}
#endif
void Probe::receiveState() {
    if (!state_ || closing_) return;
    auto loaded=state_->takeLoad();
    if (!loaded) return;
    restoreSceneOpeningChanges_=false;
    indicatorBarDisplays_.clear();indicatorBarTransitioning_=false;
    airPreviousFractions_.clear();airEmptyUntil_.clear();indicatorBarEmptyImages_.clear();
    if (loadingAirEmptyRequest_ || loadingBatchImage_) {
        loader_->cancel(); ++generation_; loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset();
        loadingObject_.reset(); loading_=false;
    }
    indicatorBarSamples_.clear();indicatorBarTargets_={};indicatorBarFlight_.reset();indicatorBarNextDue_.reset();
    indicatorBarUnavailable_.clear();
    sceneHistory_.clear(); sceneHistory_.clearTraversal(); forceInteractiveSave_=false;
    stateReady_=true;
    if (FAILED(loaded->code)) {
        try { HUD_LOG_EVENT(LogLevel::Error,"scene","load_failed",{{"errorCode","SCENE_LOAD_FAILED"},
            {"hresult",static_cast<std::int32_t>(loaded->code)}}); } catch (...) {}
        stateWritable_=false; restoring_=false; stateUi(true);
        status(L"저장된 object를 읽지 못했습니다. 원본 파일을 보존하며 자동 저장은 중단합니다. " + hresultText(loaded->code));
        updateSettings(); return;
    }
    if (!loaded->found) {
        try { HUD_LOG_EVENT(LogLevel::Info,"scene","new_scene",{{"sceneId",loaded->state.sceneId}}); } catch (...) {}
        workspaceSceneId_=loaded->state.sceneId; workspaceGeneration_=loaded->state.generation;
        sceneManager_.observeNextObjectId(loaded->state.nextObjectId);
        durableAssetPins_.clear(); refreshAssetPins();
#if WALLPAPER_HUD_STUDIO
        PWSTR downloads{};
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads,KF_FLAG_DONT_VERIFY,nullptr,&downloads))) {
            const auto initial=std::filesystem::path(downloads)/L"test.png";
            CoTaskMemFree(downloads);
            if (hasSelection() && selected().basic.image) sceneManager_.setVisualPath(selected().id,initial.wstring());
        }
#else
        sceneManager_.clearObjectsAndGraph();
        selectionManager_.clearSelection(noSelection);
        sceneCache_.invalidateStructure();
#endif
        restoreSelection_=selectionManager_.primaryIndex(); restoreCursor_=restoreFailures_=0;
        restoreQueue_=sceneCache_.order(sceneManager_.objects(),sceneManager_.graph(),false); restoring_=true; restoreImported_=true;
        prepareRestoreGroups(); stateUi(false); restoreNextImage();
        return;
    }
#if WALLPAPER_HUD_STUDIO
    try {
        const auto authoring=asset_script::readWorkspace(loaded->state);
        if (!authoring.is_null()) asset_script::validateWorkspace(loaded->state,authoring);
    } catch (const std::wstring& message) {
        stateWritable_=false;restoring_=false;stateUi(true);status(message);updateSettings();return;
    } catch (...) {
        stateWritable_=false;restoring_=false;stateUi(true);
        status(L"저장된 에셋 스크립트 작업 형식을 열 수 없습니다. 원본은 보존됩니다.");
        updateSettings();return;
    }
#endif
    if (const auto code=normalizePointerPolicy(loaded->state);FAILED(code)) {
        stateWritable_=false;restoring_=false;stateUi(true);
        status(L"저장된 입력·표시 순서가 유효하지 않습니다.");updateSettings();return;
    }
    const auto referenceLayout=loaded->state.responsiveLayout.value_or(ResponsiveLayout::capture(screen_));
    const auto resolved=referenceLayout.resolve(screen_);
    if (!resolved) {
        stateWritable_=false; restoring_=false; stateUi(true);
        status(L"저장된 장면의 기준 화면 크기를 적용하지 못했습니다. 원본 파일을 보존하며 자동 저장은 중단합니다.");
        updateSettings(false);
        return;
    }
    responsiveLayout_=referenceLayout; screen_=*resolved; editorRenderCache_.clear();
    bool galleryMigrated=false;
#if !WALLPAPER_HUD_STUDIO
    galleryMigrated=gallery_scene::migrateLegacy(loaded->state);
#endif
    workspaceLibraryMetadata_=loaded->state.libraryMetadata;
    workspaceSceneId_=loaded->state.sceneId; workspaceGeneration_=loaded->state.generation;
    sceneHistory_.setDurable(loaded->state,{});
    durableAssetPins_=sceneResourcePaths(loaded->state);
    const auto opening=prepareSceneOpening(loaded->state);
    restoreSceneOpeningChanges_=opening.changed();
    try { HUD_LOG_EVENT(LogLevel::Info,"scene","load_read",{{"sceneId",workspaceSceneId_},
        {"generation",workspaceGeneration_},{"objects",loaded->state.objects.size()},
        {"emptyObjectsRemoved",opening.removed},{"subsceneLabelsRenamed",opening.renamed}}); } catch (...) {}
    sceneManager_.observeNextObjectId(loaded->state.nextObjectId);
    sceneManager_.setImageVisuals(loaded->state.imageVisuals);
    sceneManager_.clearObjectsAndGraph(); restoreSelection_=noSelection; selectionManager_.setIds({});
    clearAnimationLoopBindings(ScenePresentation::Clock::now(),true);
    presentation_.clear();presentationFrames_.clear();presentationVisualEpoch_=0;
    loopDisplayDirty_=true;loopRecoveryPending_=true;
    restorePendingRoots_.clear(); restoreInFlight_.reset();
    resetHoverCalls();
    sceneCache_.invalidateStructure();
    restoreImported_=galleryMigrated || !loaded->state.responsiveLayout;
    const auto missingGalleryImages=gallery_scene::missingObjects(loaded->state.libraryMetadata);
    refreshAssetPins();
    for (const auto& saved : loaded->state.objects) {
        auto object=restoreObject(saved);
        normalizeSceneObjectTransform(object);
        if (object.basic.image && object.basic.image->path.empty() && missingGalleryImages.contains(saved.id))
            object.basic.image->image=missingObjectImage();
        std::wstring textError;
        if (FAILED(prepareObjectText(object,textError,true))) {
            stateWritable_=false;restoring_=false;stateUi(true);status(textError);updateSettings(false);return;
        }
        if (object.basic.image && !object.basic.image->path.empty()) object.basic.image->label=std::filesystem::path(object.basic.image->path).filename().wstring();
        if (object.id==loaded->state.selectedId) restoreSelection_=sceneManager_.objects().size();
        sceneManager_.observeNextObjectId(object.id+1);
        sceneManager_.appendObject(std::move(object));
    }
    for (const auto& link:loaded->state.links) sceneManager_.connectObjects(link.parent,link.child);
    highlights_.select(loaded->state.selectedHighlight);
    restoreImported_=maintainSlots() || restoreImported_;
    if (!resolveLiveChildSizes()) {
        stateWritable_=false;restoring_=false;stateUi(true);
        status(L"저장된 자식 크기 연결을 복원하지 못했습니다. 원본 파일을 보존합니다.");updateSettings(false);return;
    }
    clock_.configure(appSettings_.value("fps",loaded->state.framesPerSecond), false);
    durableFps_=clock_.fps();
    settingsTab_=std::min(loaded->state.settingsTab,4u);
    sceneManager_.setParticleState(loaded->state.particleDefinitions,loaded->state.eventBindings);
    sceneManager_.setAudioState(loaded->state.audio);
    resetSceneInteraction(false);
#if WALLPAPER_HUD_STUDIO
    if (studioValidationLive()) {
        TabCtrl_SetCurSel(settingsTabs_,studioTabPosition(settingsTab_));
        nativeFields_.refresh(projectFps_,{"environment",0,0,0},std::to_wstring(clock_.fps()));
    }
#endif
    selectionManager_.setPrimaryIndex(noSelection); restoreCursor_=restoreFailures_=0; restoreQueue_=sceneCache_.order(sceneManager_.objects(),sceneManager_.graph(),false);
    prepareRestoreGroups();
    layout(); resizeForDetails();
#if WALLPAPER_HUD_STUDIO
#endif
    restoreNextImage();
}
void Probe::restoreNextImage(bool failed) {
    if (!restoring_ || closing_) return;
    if (failed) ++restoreFailures_;
    if (restoreInFlight_) {
        const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
        const auto root=sceneManager_.objects()[hierarchy.roots[*restoreInFlight_]].id;
        restoreInFlight_.reset();
        const auto found=restorePendingRoots_.find(root);
        if (found!=restorePendingRoots_.end() && found->second && --found->second==0
#if WALLPAPER_HUD_STUDIO
            && !devResume_
#endif
            ) {
            restorePendingRoots_.erase(found); restoreGroupChanged(root);
            synchronizeScene();
        }
    }
    while (restoreCursor_<restoreQueue_.size()) {
        selectionManager_.setPrimaryIndex(restoreQueue_[restoreCursor_++]); selectionManager_.setIds({selected().id});
        if (!selected().basic.image || selected().basic.image->path.empty()) continue;
        restoreInFlight_=selectionManager_.primaryIndex();
        selectionInformation(); fields(); actionFields();
        load(selected().basic.image->path,selected().id);
        return;
    }
    const auto restored=restoreSelection_<sceneManager_.objects().size()?std::optional(sceneManager_.objects()[restoreSelection_].id):std::nullopt;
    changeSelection(restored?std::set<ObjectId>{*restored}:std::set<ObjectId>{},restored,true,false,editingMode());
    for (const auto& [root,_]:restorePendingRoots_) restoreGroupChanged(root);
    restorePendingRoots_.clear();
    restoring_=false; loading_=false; selectionInformation(); fields(); actionFields(); stateUi(true);
    applyStartupContent();
    requestLibrarySnapshot();
    try { HUD_LOG_EVENT(restoreFailures_?LogLevel::Warn:LogLevel::Info,"scene","restore_completed",
        {{"sceneId",workspaceSceneId_},{"imageFailures",restoreFailures_}}); } catch (...) {}
    // The accepted scene now owns every restored image path. Collect once with
    // its final pins instead of re-scanning the profile after each image.
    PostMessageW(controls_,assetCollectionReady,0,0);
    // Initial restore establishes the edit baseline. Later image preparation
    // belongs to an edit: saveState must still compare against its prior scene.
    bool migratedTransform=false;
    if (!sceneHistory_.acceptedState()) {
        SceneEditSystem::Images images;
        for (const auto& object:sceneManager_.objects()) if (object.basic.image && !object.basic.image->path.empty()) images[object.basic.image->path]=object.image();
        sceneHistory_.setAccepted(workspaceSnapshot(),images);
        if (const auto* durable=sceneHistory_.durableState()) {
            migratedTransform=std::ranges::any_of(durable->objects,[&](const SavedObject& object) {
                if (!wholeObjectTransform(object.transform)) return true;
                if (!object.custom.slot || !object.custom.slot->itemSizeLink ||
                    object.custom.slot->itemSizeLink->positionRatios) return false;
                const auto* live=sceneManager_.find(object.id);
                return live && live->custom.slot && live->custom.slot->itemSizeLink &&
                    live->custom.slot->itemSizeLink->positionRatios.has_value();
            });
            sceneHistory_.setDurable(*durable,std::move(images));
        }
    }
    if (FAILED(slotPreparationError_)) { completeQueuedComposition(slotPreparationError_); stateWritable_=false; status(L"장면 구조 충돌로 저장을 중단했습니다. 원본을 보존합니다."); return; }
#if WALLPAPER_HUD_STUDIO
    const bool sceneDisplayed=devResume_?restoreDevelopment():synchronizeScene();
#else
    const bool sceneDisplayed=synchronizeScene();
#endif
    const auto openingChanged=std::exchange(restoreSceneOpeningChanges_,false);
    if ((migratedTransform || openingChanged) && sceneDisplayed && stateWritable_ && workspaceGeneration_!=UINT64_MAX &&
        sceneHistory_.acceptedGeneration()==workspaceGeneration_ && !sceneHistory_.interactiveDirty()) {
        auto candidate=workspaceSnapshot();
        candidate.generation=workspaceGeneration_+1;
        try {
            auto accepted=SceneSnapshot::fromState(candidate);
            sceneHistory_.acceptNative(std::move(accepted),sceneHistory_.acceptedImages(),GetTickCount64(),false);
            workspaceGeneration_=candidate.generation;
            stateDirty_=true;
            queueInteractiveSave();
        } catch (...) {
            projectEditSaveError_=E_FAIL;
        }
    }
    if (restoreImported_) { projectEditSaveError_=S_OK; saveState(); restoreImported_=false; }
    completeQueuedComposition(projectEditSaveError_);
    const auto missingEmptyImages=std::count_if(indicatorBarEmptyImages_.begin(),indicatorBarEmptyImages_.end(),
        [](const auto& entry) { return !entry.second || isMissingResourceImage(**entry.second); });
    status(restoreFailures_ || missingEmptyImages ?
        L"object 복원 완료 · 이미지 " + std::to_wstring(restoreFailures_+missingEmptyImages) + L"개를 대체 표시했습니다. 해당 경로·배치·실행 대상은 보존했습니다." :
        L"저장된 object의 이미지·위치·배율·실행 대상을 복원했습니다.");
    updateSettings();
}

Probe::PointerQueryContext Probe::preparePointerQuery(const std::set<ObjectId>* ignored) const {
    PointerQueryContext query;
    const auto objects=sceneManager_.objects();const auto& graph=sceneManager_.graph();
    if (!InputSystem::hasPointerInput(objects)) return query;
    query.slots=sceneCache_.slotPresentation(objects,graph);
    query.hierarchy=&sceneCache_.hierarchy(objects,graph);
    const bool needsWorld=presentation_.usesTransforms() || !query.slots->empty();
    if (needsWorld) query.world=worldTransforms();
    query.exclusions=InputExclusionView{ignored,presentation_.hasRetainedPresentation()?&presentation_:nullptr,
        &query.hierarchy->indices};
    query.ready=!needsWorld || bool(query.world);
    return query;
}

Probe::PointerGestureSelection Probe::makePointerGesture(bool modifier) const {
    PointerGestureSelection gesture;
    gesture.scene=workspaceSceneId_;gesture.epoch=workspaceEpoch_;
    gesture.mode=interactionMode();
    gesture.active=true;gesture.modifier=modifier;
    return gesture;
}
bool Probe::pointerGestureCurrent(const PointerGestureSelection& gesture) const {
    const auto mode=interactionMode();
    return gesture.active && gesture.scene==workspaceSceneId_ && gesture.epoch==workspaceEpoch_ && gesture.mode==mode;
}
bool Probe::exactPointerGesture() const {
    return pointerGestureCurrent(leftPointerSelection_) || pointerGestureCurrent(rightPointerSelection_);
}
void Probe::resetPointerSelectionGestures() {
    if (rightPointerSelection_.active) rightMenuConsumed_=true;
    leftPointerSelection_={};rightPointerSelection_={};
}

std::optional<Probe::ObjectEditorClick> Probe::completeObjectEditorClick(std::optional<ObjectId> object,
    std::optional<ObjectId> surface) {
    const auto previous=std::exchange(previousObjectEditorClick_,std::nullopt);
    const auto& click=leftPointerSelection_.objectEditorClick;
    if (!click || !pointerGestureCurrent(leftPointerSelection_) || object!=click->object || surface!=click->surface ||
        !objectEditorWindow_ || objectEditorWindow_->handle()!=click->window || !IsIconic(click->window)) return {};
    if (previous && previous->window==click->window && previous->epoch==click->epoch &&
        previous->object==click->object && previous->surface==click->surface &&
        click->time-previous->time<=GetDoubleClickTime()) {
        const auto* monitor=screen_.monitorAt(click->point);
        const auto dpi=static_cast<UINT>(monitor?monitor->dpi:screen_.dpi);
        const Point threshold{GetSystemMetricsForDpi(SM_CXDOUBLECLK,dpi)/2.0,
            GetSystemMetricsForDpi(SM_CYDOUBLECLK,dpi)/2.0};
        if (!exceedsPointerDragThreshold(previous->point,click->point,threshold)) return click;
    }
    previousObjectEditorClick_=click;
    return {};
}

std::optional<std::size_t> Probe::hitObject(Point point,Hit purpose,const std::set<ObjectId>* ignored,bool exposureFilter,
    InputSystem::PresentedHit* presentedHit,bool selectionModifier,const PointerQueryContext* prepared) const {
    const auto mode=interactionMode();
    if (purpose==Hit::Drag && mode==InteractionMode::Normal) return {};
    const auto local=prepared?PointerQueryContext{}:preparePointerQuery(ignored);
    const auto& query=prepared?*prepared:local;
    if (!query.ready) return {};
    const auto& gesture=purpose==Hit::RightClick?rightPointerSelection_:leftPointerSelection_;
    if (purpose!=Hit::Any && purpose!=Hit::Hover && gesture.active && !pointerGestureCurrent(gesture)) return {};
    const bool modifier=gesture.active?gesture.modifier:selectionModifier || (GetKeyState(VK_CONTROL)&0x8000)!=0;
    const auto coverage=InputSystem::pointCoverageFor(mode,purpose==Hit::RightClick && items_.dragActive()?
        InputSystem::PointCoverage::Bounds:InputSystem::PointCoverage::Body);
    const PointerSelectionContext editSelection{};

    const auto hit=InputSystem::hitPresentedTarget(sceneManager_.objects(),sceneManager_.graph(),sceneCache_,
        presentation_,screen_,query.world.get(),point,purpose,query.exclusions,*query.slots,false,editMode_,
        [this,purpose,exposureFilter,modifier,point](const InputSystem::PresentedHit& candidate) {
            if (candidate.throughTransparent && !admitsDesktopPointer(candidate.physical,point)) return false;
            const auto& objects=sceneManager_.objects();
            const auto physical=objects[candidate.physical].id;
            if (editMode_ && !detailSceneEditAdmits(physical) && !isDetailSceneBackdrop(physical)) return false;
            if (editMode_ && exposureFilter && purpose!=Hit::RightClick) {
                if (InputSystem::editInputBlocked(candidate,objects) ||
                    (purpose!=Hit::Drag && !editExposed(editSelectionOwner(objects[candidate.target].id)))) return false;
            }
            return purpose!=Hit::Drag ||
                dragTargetAt(candidate.target,modifier,objects[candidate.owner].id,true).kind!=DragKind::None;
        },purpose==Hit::Hover?hoverContinuationSlot():std::nullopt,
        nullptr,editMode_?&editSelection:nullptr,coverage);
    if (!hit) return {};
    if (presentedHit) *presentedHit=*hit;
    if (editMode_ && (purpose==Hit::LeftClick || purpose==Hit::RightClick)) {
        const auto id=sceneManager_.objects()[hit->target].id;
        if (const auto owner=editSelectionOwner(id);owner!=id)
            return query.hierarchy->indices.at(owner);
    }
    return hit->target;
}

bool Probe::capturesPointer(Point point,const PointerQueryContext* prepared,InputSystem::PointCoverage coverage) const {
    if (hitEditGroupGap(point)) return true;
    const auto local=prepared?PointerQueryContext{}:preparePointerQuery();
    const auto& query=prepared?*prepared:local;
    if (!query.ready) return false;

    return InputSystem::capturesPresentedPoint(sceneManager_.objects(),sceneManager_.graph(),sceneCache_,
        presentation_,screen_,query.world.get(),point,query.exclusions,*query.slots,
        [&](const InputSystem::PresentedHit& candidate) {
            return !candidate.throughTransparent || admitsDesktopPointer(candidate.physical,point);
        },hoverContinuationSlot(),nullptr,InputSystem::pointCoverageFor(interactionMode(),coverage));
}

bool Probe::admitsDesktopPointer(std::size_t physical,Point point) const {
    if (editingMode() || (desktopIconsReadable_ && desktopIconHoles_.empty())) return true;
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) return true;
#endif
    const auto* pose=sceneCache_.preparedPaintOrder(sceneManager_.objects(),physical).pose;
    if (!pose || sceneSurface(*pose)!=0u) return true;
    return desktopIconsReadable_ && std::none_of(desktopIconHoles_.begin(),desktopIconHoles_.end(),[&](const PixelRect& hole) {
        return point.x>=hole.left && point.x<hole.right && point.y>=hole.top && point.y<hole.bottom;
    });
}

std::optional<ObjectId> Probe::hoverContinuationSlot() const {
    return sceneEffects().objectHover && !closing_ && !restoring_ && !closeRequested_ && !uiFrozen_ &&
        !input_.dragActive() && !items_.dragActive() && !input_.clickActive() &&
        !selectionManager_.marqueeActive() && (!input_.contextMenuOpen() || input_.contextMenuPreservesHover())?
        input_.hoveredObject():std::nullopt;
}

bool Probe::canRehitNormalHover() const {
    return sceneEffects().objectHover && input_.hoverPoint() && !closing_ && !restoring_ && !closeRequested_ && !uiFrozen_ &&
        !input_.dragActive() && !items_.dragActive() && !input_.clickActive() &&
        !selectionManager_.marqueeActive() && !input_.contextMenuOpen();
}

std::optional<ObjectId> Probe::hoverTargetAt(Point point,std::optional<ObjectId>* physical) const {
    InputSystem::PresentedHit presented;
    const auto hit=hitObject(point,Hit::Hover,nullptr,true,&presented);
    const auto& objects=sceneManager_.objects();
    if (physical) *physical=hit?std::optional(objects[presented.physical].id):std::nullopt;
    return hit?std::optional(objects[*hit].id):std::nullopt;
}

bool Probe::hoverTargetChanged(Point point) const {
    std::optional<ObjectId> physical;
    const auto target=hoverTargetAt(point,&physical);
    return target!=input_.hoveredObject() || physical!=normalHoverSurface_;
}

std::optional<std::size_t> Probe::hitEditInput(Point point,InputSystem::PresentedHit& presentedHit,bool* covered,
    const PointerQueryContext* prepared,std::optional<ObjectId>* groupBody) const {
    if (covered) *covered=false;
    auto hit=hitObject(point,Hit::LeftClick,nullptr,false,&presentedHit,false,prepared);
    const auto group=hitEditGroupGap(point,hit?&presentedHit:nullptr);
    if (groupBody) *groupBody=group;
    const auto& objects=sceneManager_.objects();
    if (covered && editMode_) *covered=hit.has_value() || group.has_value();
    if (editingMode() && hit && isAuthoredObjectGroup(objects[*hit])) {
        const auto& graph=sceneManager_.graph();
        const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
        const auto root=objects[*hit].id;
        const auto member=editSelectionOwner(objects[presentedHit.physical].id);
        hit=member!=root && publicObjectGroupSelectionOwner(objects,graph,indices,member)==root?
            std::optional(indices.at(member)):std::nullopt;
    }
    if (!editMode_) return hit;
    if (!hit || group) return {};
    if (!detailSceneEditAdmits(objects[*hit].id)) return {};
    if (InputSystem::editInputBlocked(presentedHit,objects)) return {};
    const auto& receiver=objects[*hit];
    if (const auto anchor=!editExposed(receiver.id)?editGroupDragAnchor(receiver.id):receiver.id;
        anchor!=receiver.id && editExposed(anchor)) {
        const auto& hierarchy=sceneCache_.hierarchy(objects,sceneManager_.graph());
        const auto anchorIndex=hierarchy.indices.at(anchor);
        if (!isAuthoredObjectGroup(objects[anchorIndex])) return anchorIndex;
    }
    if (receiver.basic.editExposure) return editModeMember(receiver.id)?hit:std::nullopt;
    return clickActionAllowed(receiver.id)?hit:std::nullopt;
}

std::optional<std::size_t> Probe::hitContextMenuInput(Point point,InputSystem::PresentedHit& presentedHit,
    bool* groupBody) const {
    const auto hit=hitObject(point,Hit::RightClick,nullptr,true,&presentedHit);
    const auto group=hitEditGroupGap(point,hit?&presentedHit:nullptr);
    if (groupBody) *groupBody=false;
    if (!group) return hit;
    // Keep the existing left-only object fallback when its surface is in front.
    if (!hit) {
        InputSystem::PresentedHit leftHit{};
        if (hitObject(point,Hit::LeftClick,nullptr,false,&leftHit) && !hitEditGroupGap(point,&leftHit)) return {};
    }
    if (groupBody) *groupBody=true;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    const auto anchor=hierarchy.indices.at(*group);
    presentedHit=InputSystem::surfaceHit(anchor,hierarchy);
    return anchor;
}

bool Probe::editModeMember(ObjectId id) const {
    return userEditBindings_ && userEditBindings_->sceneId==workspaceSceneId_ &&
        (userEditBindings_->editWorkspaceMembers.contains(id) ||
            (editModeUnboundEpoch_==workspaceEpoch_ && editModeUnboundOwners_.contains(id)));
}

bool Probe::editExposed(ObjectId id) const {
    if (!detailSceneEditAdmits(id) || !editModeMember(id)) return false;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(id);
    return found!=indices.end() && directEditExposure(sceneManager_.objects()[found->second]);
}

ObjectId Probe::editSelectionOwner(ObjectId id) const {
    if (!editMode_ || !userEditBindings_ || userEditBindings_->sceneId!=workspaceSceneId_) return id;
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    const auto found=indices.find(id);
    if (found==indices.end() || selectsDirectSlotItem(objects[found->second])) return id;
    const auto slot=activeItemSlot(objects,graph,indices,id);
    if (slot && (userEditBindings_->usesSlotEditor(*slot) || publicSlotGroupOf(objects,graph,indices,*slot)))
        return *slot;
    return id;
}

const nlohmann::json& Probe::workspacePresentationMetadata(nlohmann::json& parsed) const {
    const auto& accepted=sceneHistory_.acceptedSnapshot();
    if (accepted && accepted->header().sceneId==workspaceSceneId_ &&
        accepted->libraryMetadata()==workspaceLibraryMetadata_) return accepted->metadataRoot();
    parsed=nlohmann::json::parse(workspaceLibraryMetadata_);
    return parsed;
}

const nlohmann::json* Probe::activeHudPack() const {
    if (workspaceLibraryMetadata_.empty()) return nullptr;
    const auto preset=libraryModel_.find("activePreset");
    if (preset==libraryModel_.end() || !preset->is_object()) return nullptr;
    try {
        nlohmann::json parsed;
        const auto& binding=workspacePresentationMetadata(parsed).at("presetBinding");
        if (!binding.is_object() || preset->at("sceneId")!=workspaceSceneId_ ||
            binding.at("id")!=preset->at("presetId") || binding.at("hash")!=preset->at("hash") ||
            binding.at("devRevision")!=preset->at("devRevision")) return nullptr;
        return &*preset;
    } catch (...) { return nullptr; }
}

bool Probe::updatePointerHover(Point point,bool passiveMove) {
    input_.setHoverPoint(point);
    const auto previous=input_.hoveredObject();
    const auto previousSurface=normalHoverSurface_;
    const auto target=hoverTargetAt(point,&normalHoverSurface_);
    bool hoverCallsChanged=false;
    PresentationStart hoverStartedAt;
    input_.updateHover(target,[&](auto event) {
        hoverCallsChanged=objectEvent(event,&hoverStartedAt) || hoverCallsChanged;
    });
    if (previous==input_.hoveredObject()) {
        if (previousSurface==normalHoverSurface_) return true;
        const auto world=worldTransforms();
        if (!target || !world || !refreshItemTooltip(*target,*world,&hoverStartedAt)) return true;
        return synchronizeScene(SceneSync::Hover,{},hoverStartedAt);
    }

    // A sweep can cross several cells before the next frame. Enter/leave and
    // the tooltip owner are already current. Share the scheduled frame only
    // within this grid, never defer its first hit, exit or a button gesture.
    if (passiveMove && previous && target && slotHoverCoverage_ && presentation_.animating() &&
        clock_.presentationDue() && clock_.scheduledDue() && stateReady_ && !loading_ && !closeRequested_ && !loopRecoveryPending_ &&
        restorePendingRoots_.empty() && !sceneManager_.managedPolicyDirty()) {
        const auto& objects=sceneManager_.objects();
        const auto& graph=sceneManager_.graph();
        const auto owner=InputSystem::slotGroupHoverOwner(objects,graph,sceneCache_,presentation_,target);
        if (owner && graph.parent(*previous)==objects[owner->group].id) {
            slotHoverFramePending_=true;
            return true;
        }
    }

    // Input identity and its events are already current. Publish the scene
    // only when an effect, a slot bridge or unsettled scene state needs it.
    if (hoverCallsChanged || !stateReady_ || loading_ || input_.clickActive() || loopRecoveryPending_ || !restorePendingRoots_.empty() ||
        sceneManager_.managedPolicyDirty() || slotHoverCoverage_ || !sceneCache_.hoverCallBindings().empty() ||
        hoverLayoutRevision_!=sceneCache_.layoutRevision() || hoverListRevision_!=sceneCache_.listRevision() ||
        hoverInputRevision_!=sceneCache_.inputRevision() ||
        presentation_.pointerHoverNeedsSync(sceneManager_.objects(),sceneManager_.graph(),sceneCache_,target))
        return synchronizeScene(SceneSync::Hover,{},hoverStartedAt);
    return true;
}

bool Probe::clearNormalHover(HoverResetReason reason,bool deferRepaint) {
    const auto old=input_.hoveredObject();
    PresentationStart hoverStartedAt;
    input_.clearNormalHover(reason==HoverResetReason::SurfaceChange?HoverClearReason::SurfaceChange:HoverClearReason::Cancel,
        [&](auto event) { objectEvent(event,&hoverStartedAt); });
    if (!input_.hoveredObject()) normalHoverSurface_.reset();
    const bool changed=old!=input_.hoveredObject() && !closing_ && stateReady_;
    if (changed && !deferRepaint) synchronizeScene(SceneSync::Hover,{},hoverStartedAt);
    return changed;
}
bool Probe::resumePointerHover(PresentationStart& hoverStartedAt) {
    const auto resume=input_.beginHoverResume();
    if (!resume) return false;
    const bool pointerBusy=editModePointerActive();
    if (editingMode() && (pointerBusy || rightPointerSelection_.active)) return false;
    std::optional<Point> point;
    if (!pointerBusy && !closing_ && !restoring_ && !closeRequested_ && !isolationEnabled_ &&
        !uiFrozen_ && stateReady_ && IsWindowEnabled(controls_)) {
        ScopedDesktopDpiContext context(controls_);
        POINT physical{};
        if (context && GetPhysicalCursorPos(&physical)) {
            const auto surface=WindowFromPoint(physical);
            if (ownsSurface(surface) && !editModeOverlay_.owns(surface)) {
                point=Point{double(physical.x),double(physical.y)};
                input_.setHoverPoint(*point);
                if (resume==HoverResume::Rearm) {
                    TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,surface,0};
                    TrackMouseEvent(&tracking);
                }
            }
        }
    }
    // The selection refresh publishes one new hit against the current scene.
    if (editingMode()) {
        editorHover_=point && canTrackEditorHover()?editorHoverAt(*point):EditorHoverTarget{};
        return true;
    }
    const auto previous=input_.hoveredObject();
    const auto previousSurface=normalHoverSurface_;
    normalHoverSurface_.reset();
    const auto target=point?hoverTargetAt(*point,&normalHoverSurface_):std::nullopt;
    input_.updateHover(target,[&](auto event) { objectEvent(event,&hoverStartedAt); });
    return previous!=input_.hoveredObject() || previousSurface!=normalHoverSurface_;
}
void Probe::forgetNormalHover(ObjectId id) {
    if (normalHoverSurface_==id) normalHoverSurface_.reset();
    input_.forgetHover(id,[&](auto event) { objectEvent(event); });
}

bool Probe::clickActionAllowed(ObjectId id) const {
    if (!editMode_) return true;
    if (!detailSceneEditAdmits(id)) return false;
    const auto* surface=sceneManager_.find(id);
    if (!surface || surface->object.blockEditInput || !editModeMember(id) || surface->basic.editExposure) return false;
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto slots=sceneCache_.slotPresentation(objects,graph);
    const auto* action=sceneAction(objects,graph,slots->sourceSlot(id).value_or(id),&sceneCache_,id,slots.get());
    if (!action) return false;
    if (action->type==LaunchType::DetailScene) {
        const auto& snapshot=sceneHistory_.acceptedSnapshot();
        return snapshot && detail_scene::findContent(detail_scene::readRegistry(*snapshot),*snapshot,action->path).has_value();
    }
    if (action->type!=LaunchType::Object) return false;
    const auto target=parseObjectAction(action->path);
    return target && editModeMember(target->id);
}

void Probe::dispatchReleasedClick(std::optional<ObjectId> released,std::optional<ObjectId> markedPress,
    const std::optional<detail_scene::TransitionInput>& detailInput) {
    if (!released || (editMode_ && (markedPress!=released || editExposed(*released)))) return;
    const bool inspect=editMode_;
    const auto epoch=workspaceEpoch_;
    if (clickActionAllowed(*released)) releasedObjectClick(*released,detailInput?&*detailInput:nullptr);
    if (inspect && editMode_ && epoch==workspaceEpoch_ && editModeMember(*released) && !editExposed(*released)) {
        changeSelection({},std::nullopt,false,false);
        objectEditorInspectedId_=released;
    }
}

void Probe::activateObject(std::uint64_t id,const detail_scene::TransitionInput* detailInput) {
    const auto surfaceId=id;
    const bool detailMenu=detailInput && detailInput->source==detail_scene::TransitionSource::EditModeMenu;
    const auto inputAllowed=[&] {
        return detailMenu?detailSceneMenuTarget(surfaceId).has_value():clickActionAllowed(surfaceId);
    };
    if (closing_ || restoring_ || closeRequested_ || !inputAllowed() || isolationEnabled_ || action_.pending() || libraryBusy_) return;
    if (const auto source=sceneCache_.slotPresentation(sceneManager_.objects(),sceneManager_.graph())->sourceSlot(id))
        id=*source;
    const auto found = std::find_if(sceneManager_.objects().begin(), sceneManager_.objects().end(),
                                    [id](const auto& o) { return o.id == id; });
    if (found == sceneManager_.objects().end()) return;
    const auto purpose=detailMenu?Hit::RightClick:Hit::LeftClick;
    const auto* selectedAction=sceneAction(sceneManager_.objects(),sceneManager_.graph(),id,&sceneCache_,surfaceId,nullptr,purpose);
    if (!selectedAction) return;
    const auto action = *selectedAction; // stable snapshot across a modal confirmation
    const auto actionScene=workspaceSceneId_;
    const auto actionGeneration=workspaceGeneration_,actionEpoch=workspaceEpoch_;
    if (action.path.find_first_not_of(L" \t\r\n") == action.path.npos) {
        status(L"이 object에 실행 경로가 없습니다."); return;
    }
    const bool internalAction=action.type==LaunchType::Object || action.type==LaunchType::DetailScene;
    const auto target=action.type==LaunchType::Object?parseObjectAction(action.path):std::nullopt;
    const bool detailAction=action.type==LaunchType::DetailScene || (target && liveDetailSceneRegistry().isStructural(target->id));
    if (detailAction && (!detailInput || !detailSceneInputCurrent(*detailInput))) return;
    if (!internalAction && isObjectActionPath(action.path)) {
        status(L"객체 활성화 제어 유형을 선택한 뒤 대상을 지정하세요."); return;
    }
    if (!action_.begin(id, GetTickCount64(), GetDoubleClickTime())) return;
    if (action.confirmBeforeRun && MessageBoxW(controls_,
        (L"다음을 실행하시겠습니까?\n\n" + action.path).c_str(), L"DMeloper's Wallpaper HUD · 실행 확인",
        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
        action_.finish(); return;
    }
    if (internalAction) {
        action_.clearPending();
        if (actionScene==workspaceSceneId_ && actionGeneration==workspaceGeneration_ && actionEpoch==workspaceEpoch_ &&
            !closing_ && !restoring_ && !closeRequested_ && inputAllowed() && !isolationEnabled_ && !libraryBusy_ &&
            (!detailAction || detailSceneInputCurrent(*detailInput))) {
            const auto* currentAction=sceneAction(sceneManager_.objects(),sceneManager_.graph(),id,&sceneCache_,surfaceId,nullptr,purpose);
            if (!currentAction || *currentAction!=action) {action_.finishGate();return;}
            if (action.type==LaunchType::DetailScene) {
                if (!switchDetailScene(*detailInput,std::wstring_view(action.path)))
                    status(L"하위 장면을 열지 못했습니다. 실행 대상을 확인하세요.");
            } else if (target) executeObjectAction(*target,actionScene,actionGeneration,detailInput);
            else status(L"객체 실행 경로가 올바르지 않습니다. 실행 대상을 다시 지정하세요.");
        }
        action_.finishGate(); return;
    }
    if (closing_ || actionScene!=workspaceSceneId_ || actionGeneration!=workspaceGeneration_ || !action_.hasWorker() || !action_.submit(id, action)) {
        action_.finish(); return;
    }
    status(L"object " + std::to_wstring(id+1) + L" 실행 요청 처리 중…");
}

bool Probe::executeObjectAction(ObjectActionTarget target,const std::string& scene,std::uint64_t generation,
    const detail_scene::TransitionInput* detailInput) {
    if (generation!=workspaceGeneration_ ||
        resolveObjectReference(target,scene,workspaceSceneId_,sceneManager_.graph()).status!=ObjectReferenceStatus::Resolved) {
        status(L"장면 또는 실행 대상이 바뀌었습니다. 대상을 다시 확인하세요.");
        return false;
    }
    const auto* object=sceneManager_.find(target.id);
    if (!object) {
        status(L"실행 대상 객체가 없습니다. 객체 동작의 대상을 다시 지정하세요.");
        return false;
    }
    // A verified internal action can address a detail content root.
    if (const auto& registry=liveDetailSceneRegistry();registry.isStructural(target.id)) {
        const auto& snapshot=sceneHistory_.acceptedSnapshot();
        if (!registry.isContent(target.id) || !snapshot || snapshot->header().sceneId!=scene ||
            snapshot->generation()!=generation ||
            !detailInput || !detailSceneInputCurrent(*detailInput)) return false;
        const auto* content=snapshot->object(target.id);
        if (!content) return false;
        const bool open=activeDetailSceneId()==target.id;
        if (target.mode==ObjectActionMode::Disable) return !open || switchDetailScene(*detailInput,{});
        if (target.mode==ObjectActionMode::Toggle && open) return switchDetailScene(*detailInput,{});
        return switchDetailScene(*detailInput,std::wstring_view(content->name));
    }
    const bool active=target.mode==ObjectActionMode::Toggle?!object->object.active:target.mode==ObjectActionMode::Enable;
    return object->object.active==active || setObjectsActive({target.id},active);
}


void Probe::load(std::wstring path,std::optional<ObjectId> target) {
    loadingBatchImage_.reset();
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!target) {
        const auto* object=editableImageObject(); if (!object) return;
        target=object->id;
    }
    const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[=](const auto& value) { return value.id==*target; });
    if (found==sceneManager_.objects().end() || !found->basic.image) return;
    cancelDrag();
    sceneHistory_.cancelActiveImage();
    loadingAirEmptyRequest_.reset();
    loading_ = true; loadingObject_=target; projectStatusDirty_=true;
    try { HUD_LOG_EVENT(LogLevel::Info,"image","display_requested",{{"path",profile_detail::utf8(path)},{"objectId",*target},{"generation",generation_+1}}); } catch (...) {}
    status(L"이미지를 읽는 중… 기존 이미지는 유지됩니다.");
    bool authoring=studioValidationLive() || assetSceneActive();
#if WALLPAPER_HUD_STUDIO
    if (restoring_) if (const auto& saved=sceneHistory_.durableSnapshot())
        authoring|=saved->metadataRoot().contains(asset_script::workspaceKey);
#endif
    SceneImageUses imageUses;
    imageUses.add(*found->basic.image,authoring);
    loader_->request(++generation_,std::move(path),smokeImage_.empty()?imageUses.intent():ImageDecodeIntent::Exact);
}
void Probe::receiveImage() {
    if (auto display=loader_->takeDisplayVariant()) receiveDisplayRaster(std::move(*display));
    auto result = loader_->take();
    if (!result) return;
    projectStatusDirty_=true;
    struct CollectAfterMessage {
        HWND window;
        bool post;
        ~CollectAfterMessage() { if (post) PostMessageW(window,assetCollectionReady,0,0); }
    } collection{controls_,!restoring_};
    if (!result || closing_ || result->generation != generation_) return;
    if (receiveParticleImage(*result)) return;
    if (loadingAirEmptyRequest_ && result->generation==loadingAirEmptyRequest_->generation) {
        const auto path=std::move(loadingAirEmptyRequest_->path);
        loadingAirEmptyRequest_.reset();
        auto image=result->image;
        if (!image) {
            image=missingResourceImage();
            try { HUD_LOG_EVENT(LogLevel::Warn,"image","missing_indicator_fallback",{{"sceneId",workspaceSceneId_},
                {"path",profile_detail::utf8(path)},{"message",profile_detail::utf8(result->error)}}); } catch (...) {}
            status(L"공기 막대의 빈 이미지를 대체 표시했습니다. 해당 경로와 설정은 보존했습니다.");
        }
        indicatorBarEmptyImages_.insert_or_assign(path,std::optional(image));
        synchronizeScene();
        return;
    }
    struct CompleteField {
        Probe& probe; std::uint64_t generation; HRESULT code{E_FAIL};
        ~CompleteField() { probe.completeQueuedImage(generation,code); }
    } completedField{*this,result->generation};
    loading_ = false;
    if (loadingBatchImage_) {
        auto pending=std::move(*loadingBatchImage_);loadingBatchImage_.reset();
        loadingObject_.reset();
        if (pending.loaderGeneration!=result->generation || pending.context.sceneId!=workspaceSceneId_ ||
            pending.context.epoch!=workspaceEpoch_ || pending.context.generation!=workspaceGeneration_) {
            completedField.code=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            status(L"이미지 편집 중 장면이 바뀌어 선택한 객체를 변경하지 않았습니다.");return;
        }
        const auto root=(stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path())/L"images";
        if (!result->image || result->image->storagePath.empty() ||
            !managedImageKey(root,result->image->storagePath)) {
            status(result->error.empty()?L"이미지를 읽지 못해 선택한 객체를 변경하지 않았습니다.":result->error);
            return;
        }
        const auto replacePath=[&](BatchPatchField& field) {
            if (field.patch.property!=ProjectProperty::ImagePath) return;
            if (auto* value=std::get_if<std::wstring>(&field.patch.value);value && *value==pending.path)
                *value=result->image->storagePath;
        };
        forEachBatchPatchOf<BatchPatchField>(pending.edit,replacePath);
        try {
            if (applyBatchComponentEdit(pending.targets,pending.edit,result->image))
                completedField.code=projectEditSaveError_;
        } catch (HRESULT code) {
            completedField.code=code;
            status(L"새 이미지를 모든 선택 대상에 적용하지 못해 기존 장면을 유지했습니다. "+hresultText(code));
        } catch (...) {
            status(L"새 이미지를 모든 선택 대상에 적용하지 못해 기존 장면을 유지했습니다.");
        }
        return;
    }
    if (!loadingObject_) return;
    const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[&](const auto& value) { return value.id==*loadingObject_; });
    loadingObject_.reset();
    if (found==sceneManager_.objects().end() || !found->basic.image) { if (restoring_) restoreNextImage(true); return; }
    const auto& target=*found;
    const auto targetId=target.id;
    if (!result->image) {
        try { HUD_LOG_EVENT(LogLevel::Error,"image","load_failed",{{"errorCode","IMAGE_LOAD_FAILED"},{"path",profile_detail::utf8(result->path)},{"objectId",targetId}}); } catch (...) {}
        status(result->error);
        if (!smokeImage_.empty()) finishSmoke(false, result->error);
        else if (restoring_) {
            // A restore failure is different from a rejected image replacement:
            // show a diagnostic raster without editing the declared reference.
            sceneManager_.setVisualImage(targetId,missingObjectImage());
            sceneCache_.invalidateGeometry(targetId);
            synchronizeScene();
            try { HUD_LOG_EVENT(LogLevel::Warn,"image","missing_resource_fallback",{{"sceneId",workspaceSceneId_},
                {"objectId",targetId},{"path",profile_detail::utf8(result->path)}}); } catch (...) {}
            restoreNextImage(true);
        }
        return;
    }
    if (handleStudioDecodeProbe(result->image)) return;
    if (target.basic.image->nineSlice.enabled &&
        (!result->image->atlas.empty() ||
         !validImageNineSlice(target.basic.image->nineSlice,result->image->width,result->image->height))) {
        const auto error=L"9 슬라이스는 정적 이미지에만 사용할 수 있으며 경계는 원본 이미지 크기 안에 있어야 합니다. 기존 이미지를 유지합니다.";
        status(error);
        if (!smokeImage_.empty()) finishSmoke(false,error);
        else if (restoring_) restoreNextImage(true);
        return;
    }
    cancelDrag();
    if (!renderer_) {
        auto renderer = std::make_unique<RenderingSystem>(hostDiagnostics());
        const HRESULT init = renderer->initialize(imageWindow_);
        if (FAILED(init)) {
            try { HUD_LOG_EVENT(LogLevel::Error,"render","initialize_failed",{{"errorCode","RENDER_INIT_FAILED"},{"hresult",static_cast<std::int32_t>(init)},{"objectId",targetId}}); } catch (...) {}
            const auto error = L"GPU 표시 경로를 초기화하지 못했습니다. " + hresultText(init);
            status(error);
            if (!smokeImage_.empty()) finishSmoke(false, error);
            else if (restoring_) restoreNextImage(true);
            return;
        }
        renderer_ = std::move(renderer);
        loopDisplayDirty_=true;loopRecoveryPending_=true;
        connectStudioRendererDiagnostics();
    }

    const auto previousObjects=sceneManager_.copyObjects();
    const auto previousGraph=sceneManager_.copyGraph();
    const auto previous = target;
    advanceAnimations();
    const auto intent=!smokeImage_.empty()?SceneManager::DecodedImageIntent::Fixture:
        restoring_?SceneManager::DecodedImageIntent::Restore:SceneManager::DecodedImageIntent::Select;
    if (!sceneManager_.installDecodedImage(targetId,result->image,result->path,result->originalName,intent)) {
        const auto error=L"이미지 원본 비율을 적용할 수 없습니다.";
        status(error);
        if (!smokeImage_.empty()) finishSmoke(false,error);
        else if (restoring_) restoreNextImage(true);
        return;
    }
    if (restoring_ && previous.basic.image->path!=result->path) restoreImported_=true;
    if (!resolveLiveChildSizes()) {
        sceneManager_.replaceScene(previousObjects,previousGraph);
        sceneCache_.invalidateObjects();sceneCache_.invalidateOutlines();presentation_.invalidate();
        synchronizeScene();
        const auto error=L"자식 크기 연결을 적용할 수 없어 기존 이미지를 유지했습니다.";
        status(error);
        if (!smokeImage_.empty()) finishSmoke(false,error);
        else if (restoring_) restoreNextImage(true);
        return;
    }
    sceneCache_.invalidateGeometry(targetId);
    if (!synchronizeScene()) {
        try { HUD_LOG_EVENT(LogLevel::Error,"image","display_failed",{{"errorCode","IMAGE_DISPLAY_FAILED"},{"path",profile_detail::utf8(result->path)},{"objectId",targetId}}); } catch (...) {}
        sceneManager_.replaceScene(previousObjects,previousGraph);
        sceneCache_.invalidateObjects();sceneCache_.invalidateOutlines();presentation_.invalidate();
        synchronizeScene();
        const auto error = L"이미지 표시를 완료하지 못했습니다. 기존 이미지를 유지합니다.";
        status(error);
        if (!smokeImage_.empty()) finishSmoke(false, error);
        else if (restoring_) restoreNextImage(true);
        return;
    }
#if WALLPAPER_HUD_STUDIO
    if (!restoring_ && smokeImage_.empty() && assetSceneActive()) {
        auto sourceMetadata=nlohmann::json::parse(workspaceLibraryMetadata_);
        const nlohmann::json sourceCommand={{"value",profile_detail::utf8(result->path)},
            {"sourceImage",resource_layers::deferredImageSource(result->path,result->originalName)}};
        if (resource_layers::recordImageSelection(sourceMetadata,{targetId},sourceCommand,true))
            workspaceLibraryMetadata_=sourceMetadata.dump();
    }
#endif
    selectionInformation();
    fields();
    actionFields();
    if (const auto* installed=sceneManager_.find(targetId);installed && installed->basic.image && installed->basic.image->animation)
        sceneManager_.markAnimationUpdated(targetId,std::chrono::steady_clock::now());
    status(L"표시 완료 · 원본 " + std::to_wstring(result->image->originalWidth()) + L" × " +
           std::to_wstring(result->image->originalHeight()) + L" px");
    try { HUD_LOG_EVENT(LogLevel::Info,"image","load_completed",{{"path",profile_detail::utf8(result->path)},
        {"objectId",targetId},{"width",result->image->originalWidth()},{"height",result->image->originalHeight()},
        {"decodedWidth",result->image->width},{"decodedHeight",result->image->height}}); } catch (...) {}
    if (!smokeImage_.empty()) startSmoke();
    else if (restoring_) restoreNextImage();
    else { projectEditSaveError_=S_OK; saveState(); completedField.code=projectEditSaveError_; }
}

void Probe::requestDisplayRaster() {
    if (pendingDisplayRaster_ || closing_ || restoring_ || !stateReady_ || !loader_ || !renderer_) return;
    if (auto request=imageDisplayCache_.nextRequest()) {
        auto serial=++nextDisplayRaster_;
        if (!serial) serial=++nextDisplayRaster_;
        if (loader_->requestDisplayVariant(serial,request->source,request->side,request->nearest))
            pendingDisplayRaster_=PendingDisplayRaster{serial,workspaceEpoch_,std::move(*request)};
        else imageDisplayCache_.requestAgain();
    }
}

void Probe::receiveDisplayRaster(ImageDisplayResult result) {
    if (!pendingDisplayRaster_ || pendingDisplayRaster_->serial!=result.request) return;
    const auto pending=std::exchange(pendingDisplayRaster_,std::nullopt);
    if (closing_) return;
    if (pending->epoch==workspaceEpoch_ && !result.interrupted &&
        imageDisplayCache_.complete(pending->epoch,pending->request,std::move(result.image)))
        synchronizeScene(SceneSync::DisplayRaster);
    else imageDisplayCache_.requestAgain();
    requestDisplayRaster();
}


void Probe::queueDesktopRefresh() {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) return;
#endif
    if (!closing_ && !retiringDesktop_ && !desktopRefreshQueued_ && controls_)
        desktopRefreshQueued_=PostMessageW(controls_,desktopChanged,0,0)!=FALSE;
}
void Probe::invalidateDesktopIcons() {
    ++desktopIconRevision_;
    desktopIconsDirty_=true;
    const bool wasReadable=std::exchange(desktopIconsReadable_,false);
    pendingDesktopMenuRetarget_.reset();
    desktopIconHoles_.clear();
    desktopIconRetryStep_=0;
    if (std::exchange(desktopIconRetryQueued_,false)) KillTimer(controls_,desktopIconRetryTimer);
    if (!editingMode()) {
        if (!desktopSurfaceParentAlive(desktopParent_)) selectionOverlay_.hide(desktopSurfaces_.selectionWindow());
        // Remove the back band while retaining the front band for a live parent.
        else if (wasReadable) synchronizeSelectionInput(false);
    }
}
void Probe::retryDesktopIcons() {
    if (desktopIconRetryQueued_) return;
    const UINT delay=1000u<<desktopIconRetryStep_;
    desktopIconRetryStep_=std::min(desktopIconRetryStep_+1,3u);
    desktopIconsDirty_=desktopIconRetryQueued_=SetTimer(controls_,desktopIconRetryTimer,delay,nullptr)!=0;
}
void Probe::receiveDesktopIcons() {
    if (!desktopIconLookup_) return;
    auto result=desktopIconLookup_->take();
    if (!result) return;
    desktopIconLookupPending_=false;
    if (closing_) return;
    if (result->revision==desktopIconRevision_) {
        if (result->readable && desktopSurfaceParentAlive(desktopParent_)) {
            desktopIconHoles_=std::move(result->rectangles);
            desktopIconsReadable_=true;
            desktopIconRetryStep_=0;
        } else {
            pendingDesktopMenuRetarget_.reset();
            retryDesktopIcons();
        }
    }
    if (editingMode()) pendingDesktopMenuRetarget_.reset();
    else {
        synchronizeSelectionInput();
        if (pendingDesktopMenuRetarget_ && desktopIconsReadable_ &&
            !PostMessageW(controls_,desktopMenuRetargetReady,static_cast<WPARAM>(desktopIconRevision_),0))
            pendingDesktopMenuRetarget_.reset();
    }
}
void Probe::retireDesktopHost() {
    editModeOverlay_.hide();
    const auto loopNow=ScenePresentation::Clock::now();
    clearAnimationLoopBindings(loopNow,false);
    if (const auto world=worldTransforms()) for (const auto& object:sceneManager_.objects())
        if (const auto found=world->find(object.id);found!=world->end() && found->second.position==ObjectPosition::Desktop)
            presentation_.setLoopBlocker(object.id,LoopBlocker::Host,true,loopNow);
    loopDisplayDirty_=true;loopRecoveryPending_=true;
    for (const auto surface:{0u,desktopFrontSurface}) {
        const auto window=desktopSurfaces_.clearHost(surface);
        desktopSurfaces_.clearInputRegions(surface);
        if (window) {
            if (renderer_) renderer_->forgetWindow(window);
            retiringDesktop_=true;
            if (IsWindow(window)) DestroyWindow(window);
            retiringDesktop_=false;
        }
    }
    for (const auto retired:desktopSurfaces_.takeRetiredWindows()) if (renderer_) renderer_->forgetWindow(retired);
    selectionOverlay_.invalidate();
    if (renderer_ && FAILED(renderer_->flushComposition())) {
        loopNativeFaulted_=true;presentation_.setLoopBlocker(LoopBlocker::Device,true,loopNow);
    }
    synchronizePlaybackDriver();
}
void Probe::recoverDesktopSurfaces() {
    desktopRefreshQueued_=false;
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) return;
#endif
    if (closing_) return;
    const auto changes=desktopWatch_?desktopWatch_->takeChanges():DesktopShellWatch::Structure;
    if (changes&DesktopShellWatch::Appbar) appbarHolesDirty_=true;
    if (changes&(DesktopShellWatch::Icons|DesktopShellWatch::Structure|DesktopShellWatch::Geometry)) invalidateDesktopIcons();
    if (!desktopSurfaceParentAlive(desktopParent_)) {
        const auto capture=leftPointerSelection_.detailClickCapture;
        // Initial discovery owns no Desktop HWNDs to retire. Retry after the held scene gesture.
        if (!desktopParentPreviouslyAttached_ && !desktopParent_ && !desktopSurfaces_.hostWindow(0) &&
            !desktopSurfaces_.hostWindow(desktopFrontSurface) && !desktopGeometryDirty_ &&
            !(changes&DesktopShellWatch::Geometry) && editMode_ && input_.actualDrag() && dragInputOwner_ &&
            !items_.dragActive() && !sceneResizeGesture_ && !sceneInputBlockedByLibrary() &&
            pointerGestureCurrent(leftPointerSelection_) && capture && GetCapture()==capture &&
            SetTimer(controls_,desktopRetryTimer,1000,nullptr)) return;
        // The controller, saved scene and shared assets survive Explorer. Its
        // child HWND and composition target are disposable presentation state.
        const bool hadEditModeOverlay=editModeOverlay_.active();
        cancelDrag(); retireDesktopHost();
        desktopParent_=findDesktopSurfaceParent(desktopRetryAttempts_==0);
        if (desktopParent_) desktopParentPreviouslyAttached_=true;
        desktopWatch_=std::make_unique<DesktopShellWatch>(controls_,desktopChanged,desktopParent_);
        invalidateDesktopIcons();
        if (!desktopParent_) {
            selectionOverlay_.hide(desktopSurfaces_.selectionWindow());
            if (desktopRetryAttempts_++<30) SetTimer(controls_,desktopRetryTimer,1000,nullptr);
            else KillTimer(controls_,desktopRetryTimer);
            // Normal and Topmost still need current monitor bounds and DPI without Explorer.
            if (std::exchange(desktopGeometryDirty_,false) || (changes&DesktopShellWatch::Geometry)) refreshScreen();
            else if (hadEditModeOverlay && stateReady_ && !restoring_) synchronizeScene();
            return;
        }
    }
    for (const auto surface:{0u,desktopFrontSurface}) {
        const auto parent=surface==desktopFrontSurface?desktopParent_.frontWindow:desktopParent_.window;
        const auto window=desktopSurfaces_.hostWindow(surface);
        if (window && (!IsWindow(window) || GetParent(window)!=parent ||
            !AreDpiAwarenessContextsEqual(GetWindowDpiAwarenessContext(window),GetWindowDpiAwarenessContext(parent)))) {
            retireDesktopHost(); break;
        }
    }
    KillTimer(controls_,desktopRetryTimer); desktopRetryAttempts_=0;
    editModeOverlay_.invalidateWorkArea();
    const bool geometryChanged=std::exchange(desktopGeometryDirty_,false) || (changes&DesktopShellWatch::Geometry);
    if (geometryChanged) refreshScreen();
    else if (stateReady_ && !restoring_) synchronizeScene();
    for (const auto surface:{0u,desktopFrontSurface})
        if (IsWindowVisible(desktopSurfaces_.hostWindow(surface)))
            positionDesktopSurface(desktopSurfaces_.hostWindow(surface),surface==desktopFrontSurface?&desktopParent_:nullptr);
    editModeOverlay_.restack();
    if (IsWindowVisible(desktopSurfaces_.selectionWindow())) positionDesktopSurface(desktopSurfaces_.selectionWindow());
    // Explorer may raise Progman after its foreground event. Recheck once
    // after the shell settles; later desktop reorders also arrive by WinEvent.
    if (changes&(DesktopShellWatch::Foreground|DesktopShellWatch::DesktopOrder))
        SetTimer(controls_,desktopStackConfirmTimer,150,nullptr);
}
HWND Probe::ensureHost(unsigned surface) {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_ && surface!=static_cast<unsigned>(ObjectPosition::Normal)) {
        // An isolated fixture may supply a child of its own hidden host.
        if (surface!=desktopFrontSurface) return nullptr;
        const auto window=desktopSurfaces_.hostWindow(surface);
        return IsWindow(window)?window:nullptr;
    }
#endif
    if (surface>=DesktopSurfaceSystem::hostCount) return nullptr;
    const auto position=desktopSurface(surface)?ObjectPosition::Desktop:static_cast<ObjectPosition>(surface);
    auto window=desktopSurfaces_.hostWindow(surface);
    if (window && IsWindow(window)) return window;
    desktopSurfaces_.clearHost(surface);
    if (position==ObjectPosition::Normal) {
        desktopSurfaces_.setHostWindow(surface,imageWindow_); return imageWindow_;
    }
    if (position==ObjectPosition::Desktop) {
        const bool front=surface==desktopFrontSurface;
        const auto parent=front?desktopParent_.frontWindow:desktopParent_.window;
        if (!IsWindow(parent)) {
            if (!desktopRetryAttempts_) queueDesktopRefresh();
            return nullptr;
        }
        const DWORD style=WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP|WS_EX_NOACTIVATE|
            (front?WS_EX_LAYERED|WS_EX_TRANSPARENT:0);
        window=createDesktopChildWindow(style,desktopClass,L"DMeloper's Wallpaper HUD",WS_CHILD,parent,instance_,this);
        desktopSurfaces_.setHostWindow(surface,window);
        if (window && front && !SetLayeredWindowAttributes(window,0,255,LWA_ALPHA)) {
            DestroyWindow(window); desktopSurfaces_.clearHost(surface); return nullptr;
        }
        if (window) positionDesktopSurface(window,front?&desktopParent_:nullptr);
        return window;
    }
    const auto name=position==ObjectPosition::Desktop?desktopClass:topmostClass;
    window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT,
        name,L"DMeloper's Wallpaper HUD",WS_POPUP,0,0,1,1,nullptr,nullptr,instance_,this);
    desktopSurfaces_.setHostWindow(surface,window);
    if (!window) return nullptr;
    if (!SetLayeredWindowAttributes(window,0,255,LWA_ALPHA)) {
        DestroyWindow(window); desktopSurfaces_.clearHost(surface); return nullptr;
    }
    const auto order=position==ObjectPosition::Topmost?HWND_TOPMOST:HWND_BOTTOM;
    SetWindowPos(window,order,0,0,0,0,
        SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_FRAMECHANGED|SWP_NOCOPYBITS);
    return window;
}
bool Probe::ownsSurface(HWND window) const {
    return window && (window==desktopSurfaces_.selectionWindow() || window==sceneInputFocus_ ||
#if WALLPAPER_HUD_STUDIO
        editModeOverlay_.owns(window) ||
#endif
        desktopSurfaces_.ownsLayerInput(window) || desktopSurfaces_.ownsHost(window));
}
bool Probe::ignoreSceneInputKey(HWND window,UINT message,LPARAM parameter) const {
    if (!window || window!=sceneInputFocus_) return false;
    const bool keyboardMenu=message==WM_CONTEXTMENU && GET_X_LPARAM(parameter)==-1 && GET_Y_LPARAM(parameter)==-1;
    return ((message>=WM_KEYFIRST && message<=WM_KEYLAST) || keyboardMenu) &&
        (GetForegroundWindow()!=window || GetFocus()!=window);
}
void Probe::focusSceneInput(HWND source,Point point,std::optional<std::size_t> physical,bool leftButton) {
    if (closing_ || restoring_ || closeRequested_ || sceneInputBlockedByLibrary() || uiFrozen_ ||
        input_.contextMenuOpen() || sceneHistory_.traversalPending() || !IsWindowEnabled(controls_)) return;
    if (source==sceneInputFocus_ || source==desktopSurfaces_.hostWindow(0) ||
        source==desktopSurfaces_.hostWindow(desktopFrontSurface)) return;
    if (source==desktopSurfaces_.selectionWindow() &&
        (!leftButton || !editingMode() || !selectionUiVisible())) return;
    if (!editingMode()) {
        if (!physical || (source!=imageWindow_ && source!=desktopSurfaces_.layerInputWindow(0))) return;
        const auto* pose=sceneCache_.preparedPaintOrder(sceneManager_.objects(),*physical).pose;
        if (!pose || pose->position!=ObjectPosition::Normal) return;
    }
    activateSceneInput(point);
}
void Probe::activateSceneInput(Point point) {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) { ++sceneInputFocusRequestsForTests_; return; }
#endif
    // Give scene shortcuts and capture a window with its own bounds. The
    // desktop-sized input surfaces stay passive even for real object clicks.
    if (!sceneInputFocus_) {
        sceneInputFocus_=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT,
            sceneInputFocusClass,L"DMeloper's Wallpaper HUD",WS_POPUP,static_cast<int>(point.x),static_cast<int>(point.y),1,1,
            nullptr,nullptr,instance_,this);
        if (!sceneInputFocus_) return;
        if (!SetLayeredWindowAttributes(sceneInputFocus_,0,0,LWA_ALPHA)) {
            DestroyWindow(sceneInputFocus_);
            return;
        }
    }
    if (!IsWindowVisible(sceneInputFocus_)) ShowWindow(sceneInputFocus_,SW_SHOWNOACTIVATE);
    if (GetForegroundWindow()!=sceneInputFocus_) SetForegroundWindow(sceneInputFocus_);
    if (GetForegroundWindow()==sceneInputFocus_ && GetFocus()!=sceneInputFocus_) SetFocus(sceneInputFocus_);
}
bool Probe::synchronizeScene(SceneSync mode,std::optional<ImageVisualRefresh> imageVisualRefresh,
    PresentationStart hoverStartedAt,std::optional<ObjectId> automaticEntrance) {
    slotHoverFramePending_=false;
    if (mode==SceneSync::EditorPreview) ++detailSceneCanvasRevision_;
    if (sceneResizeGesture_ && !sceneResizeGestureCurrent(*sceneResizeGesture_)) {
        const auto capture=sceneResizeGesture_->capture;
        discardSceneResize();
        if (GetCapture()==capture) ReleaseCapture();
    }
    if (objectEditorRotationPreview_ && !objectEditorRotationPreviewCurrent()) clearObjectEditorRotationPreview(false);
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
    observeInteractiveEdit(&InteractiveEditMetrics::sceneSynchronizations);
#endif
    const bool runtimeFrameOnly=mode==SceneSync::RuntimeFrameOnly;
    bool watchHoverStart=mode==SceneSync::Hover;
    const bool editorCurrent=objectEditorWindow_ && objectEditorWindow_->isOpen() && !objectEditorWaitingForBindings_ &&
        objectEditorEpoch_==workspaceEpoch_ && objectEditorScene_==workspaceSceneId_;
    const auto editorVersion=editorCurrent && (imageVisualRefresh || mode==SceneSync::Playback || runtimeFrameOnly)?
        std::optional(objectEditorVersion_):std::nullopt;
    // A playback tick may refresh the entire scene (for example at a wall-clock
    // minute boundary). Retain the editor's raster choice until its own gesture settles.
    imageScalePreview_.synchronize(imageVisualRefresh?std::optional(imageVisualRefresh->stableRasters):std::nullopt,editorVersion);
    const auto effects=sceneEffects();
    if (sceneManager_.managedPolicyDirty()) {
        std::set<ObjectId> changed;
        const auto* accepted=sceneHistory_.acceptedState();
        if (accepted && accepted->sceneId!=workspaceSceneId_) accepted=nullptr;
        if (const auto code=sceneManager_.reconcileManagedPolicy(accepted,changed);FAILED(code)) {
            projectEditSaveError_=code;return false;
        }
        for (const auto id:changed) sceneCache_.invalidateObject(id);
    }
    if (!particleSystem_.sameScene(workspaceSceneId_,workspaceEpoch_)) {
        particleSystem_.reset(*this);
        if (renderer_) renderer_->releaseParticleEffect(false);
    }
    particleSystem_.synchronizeDisplayPlayback(*this);
    const auto loopNow=ScenePresentation::Clock::now();
    if (!clearAnimationLoopBindings(loopNow,false) && !closing_) return false;
    presentation_.setLoopSceneIdentity(workspaceSceneId_,workspaceEpoch_,loopNow);
    presentation_.setLoopBlocker(LoopBlocker::Host,uiFrozen_ || restoring_,loopNow);
    presentation_.setAnimationAdmission(effects.animation,!closing_ && !restoring_ && !uiFrozen_,loopNow);
    loopAllowNativePromotion_=!runtimeFrameOnly;
    if (loopAdmissionFps_!=clock_.fps()) {loopDisplayDirty_=true;loopRecoveryPending_=true;}
    const bool detailSceneTransition=mode==SceneSync::DetailSceneTransition;
    const bool displayRasterRefresh=mode==SceneSync::DisplayRaster;
    const bool reuseCompositions=runtimeFrameOnly || imageVisualRefresh.has_value() ||
        mode==SceneSync::EditorPreview || detailSceneTransition || displayRasterRefresh;
    if (!reuseCompositions) renderCompositions_.clear();
    const auto stableRaster=[&](ObjectId id) { return imageScalePreview_.contains(id); };
    ScopedDesktopDpiContext sceneDpi(controls_);
    for (const auto retired:desktopSurfaces_.takeRetiredWindows()) if (renderer_) renderer_->forgetWindow(retired);
    sceneCache_.setTooltipRuntimeEnabled(effects.objectHover);
    // The preview is a render projection. Input and edit planners use the
    // authoritative layout when they run outside this frame.
    struct RotationPreviewFrame {
        SceneLayoutSystem* layout{};
        ~RotationPreviewFrame() { if (layout) layout->clearPreviewRotations(); }
    } rotationFrame;
    if (objectEditorRotationPreview_) {
        rotationFrame.layout=&sceneCache_;
        sceneCache_.setPreviewRotations(objectEditorRotationPreview_->angles);
    }
    struct ResizePreviewFrame {
        SceneLayoutSystem* layout{};
        ~ResizePreviewFrame() { if (layout) layout->clearPreviewResizeObjects(); }
    } resizeFrame;
    if (editModeResizePreviewCurrent()) {
        resizeFrame.layout=&sceneCache_;
        sceneCache_.setPreviewResizeObjects(editModeResizePreview_->objects);
    }
    auto world=worldTransforms(); if (!world) return false;
    if (effects.objectHover && !closing_ && !restoring_ && !closeRequested_ && !uiFrozen_ &&
        !input_.dragActive() && !items_.dragActive() && !input_.contextMenuOpen()) {
        if (const auto hovered=input_.hoveredObject();
            hovered && refreshItemTooltip(*hovered,*world,watchHoverStart?&hoverStartedAt:nullptr)) {
            world=worldTransforms();if (!world) return false;
        }
    }
    if (!runtimeFrameOnly && !detailSceneTransition && !displayRasterRefresh && !audioBindings_.empty()) reconcileAudioBindings(world.get());
    const auto recordHoverStart=[&](auto now,bool wasAnimating) {
        if (!watchHoverStart) return;
        if (!presentation_.animating()) hoverStartedAt.reset();
        else if (!wasAnimating) hoverStartedAt=now;
    };
    bool prepareDetailTransition=detailSceneTransition;
    const auto synchronizePresentation=[&] {
        std::vector<TransitionProfile> entrance;
        const auto opening=std::exchange(automaticEntrance,std::nullopt);
        if (opening) entrance=detailEntranceProfiles(*opening,*world);
        const auto now=ScenePresentation::Clock::now();
        const auto wasAnimating=presentation_.animating();
        presentation_.synchronize(sceneManager_.objects(),sceneManager_.graph(),sceneCache_,*world,restorePendingRoots_,now,
            entrance,std::exchange(prepareDetailTransition,false));
        synchronizeDisplayPlayback(*world,now);
        recordHoverStart(now,wasAnimating);
    };
    sceneCache_.renderOrder(sceneManager_.objects(),sceneManager_.graph(),screen_);
    synchronizePresentation();
    if (desktopPlayback_.stopping() && !desktopPlayback_.anyRunning(screen_)) return suppressScenePresentation();
    displayPresentationSuppressed_=false;
    if (advanceHoverReleases(ScenePresentation::Clock::now())) {
        world=worldTransforms();if (!world) return false;
        sceneCache_.renderOrder(sceneManager_.objects(),sceneManager_.graph(),screen_);
        synchronizePresentation();
    }
    // A captured press may prepare a drag without having crossed its movement
    // threshold. Keep its hover owner until an actual drag starts.
    const bool hoverAllowed=effects.objectHover && !input_.actualDrag() &&
        (!input_.contextMenuOpen() || input_.contextMenuPreservesHover());
    const bool hoverInputsChanged=hoverLayoutRevision_!=sceneCache_.layoutRevision() ||
        hoverListRevision_!=sceneCache_.listRevision() || hoverInputRevision_!=sceneCache_.inputRevision();
    if (hoverInputsChanged && input_.hoverPoint() && canTrackEditorHover()) {
        if (presentation_.usesTransforms()) presentation_.order(sceneManager_.objects(),*world,sceneCache_.orderRevision());
        editorHover_=editorHoverAt(*input_.hoverPoint());
    }
    const auto synchronizeHoverPresentation=[&] {
        const auto now=ScenePresentation::Clock::now();
        const auto wasAnimating=presentation_.animating();
        const bool hostAllowsHover=!closing_ && !restoring_ && !uiFrozen_;
        presentation_.synchronizeSlotHoverLayout(sceneManager_.objects(),sceneManager_.graph(),sceneCache_,*world,
            input_.hoveredObject(),hoverAllowed && hostAllowsHover,now);
        presentation_.synchronizeObjectAnimations(hoverAllowed?input_.hoveredObject():std::nullopt,now);
        presentation_.synchronizeHoverX(sceneManager_.objects(),sceneCache_,*world,screen_,now);
        recordHoverStart(now,wasAnimating);
        if (presentation_.usesTransforms()) presentation_.order(sceneManager_.objects(),*world,sceneCache_.orderRevision());
    };
    synchronizeHoverPresentation();
    if (input_.hoverPoint() && !input_.dragActive() && !input_.clickActive() && !selectionManager_.marqueeActive() && !input_.contextMenuOpen()) {
        if (canRehitNormalHover() &&
            (hoverInputsChanged || presentation_.changes().inputGeometry)) {
            const auto before=input_.hoveredObject();
            const auto beforeSurface=normalHoverSurface_;
            const auto id=hoverTargetAt(*input_.hoverPoint(),&normalHoverSurface_);
            if (before!=id || beforeSurface!=normalHoverSurface_) {
                watchHoverStart=true;
                input_.updateHover(id,[&](auto event) { objectEvent(event,&hoverStartedAt); });
                if (before==id && id) refreshItemTooltip(*id,*world,&hoverStartedAt);
                world.reset(); world=worldTransforms(); if (!world) return false;
                sceneCache_.renderOrder(sceneManager_.objects(),sceneManager_.graph(),screen_);
                synchronizePresentation();
                synchronizeHoverPresentation();
            }
        }
    }
    hoverLayoutRevision_=sceneCache_.layoutRevision();
    hoverListRevision_=sceneCache_.listRevision();
    hoverInputRevision_=sceneCache_.inputRevision();
    const auto& geometry=sceneCache_.geometries(sceneManager_.objects(),sceneManager_.graph(),screen_);
    const auto& steadyOrder=sceneCache_.renderOrder(sceneManager_.objects(),sceneManager_.graph(),screen_);
    monitorPlaybackFrames_.reconcile(desktopPlayback_,screen_);
    const bool restrictedPlayback=desktopPlayback_.restricted();
    const bool capturePause=restrictedPlayback && monitorPlaybackFrames_.needsSample(desktopPlayback_,screen_);
    updatePlaybackSet(); // Catch up newly visible GIFs before their first draw.
    if (resizeFrame.layout) refreshEditModeResizePlayback();
    std::array<std::vector<RenderItem>,sceneSurfaceCount> items;
    std::shared_ptr<const DecodedImage> objectEditorPreviewRaster;
    std::array<std::vector<Geometry>,sceneSurfaceCount> placements;
    desktopSurfaces_.clearInputRegions();
    if (selectionUiVisible()) visitPublicGroupGaps([&](ObjectId,const Geometry& bounds,const ScenePaintOrder& paint) {
        const auto surface=sceneSurface(*paint.pose);
        if (!desktopSurface(surface)) desktopSurfaces_.addInputRegion(surface,bounds.window);
    });
    slotHoverCoverage_.reset();
    if (const auto owner=InputSystem::slotGroupHoverOwner(sceneManager_.objects(),sceneManager_.graph(),sceneCache_,
        presentation_,hoverContinuationSlot())) {
        if (const auto bridge=InputSystem::slotGroupHoverGeometry(sceneManager_.objects(),sceneManager_.graph(),sceneCache_,
            presentation_,screen_,world.get(),*owner,true)) {
            const auto surface=sceneSurface(world->at(sceneManager_.objects()[owner->slot].id));
            slotHoverCoverage_=std::pair{surface,bridge->window};
            desktopSurfaces_.addInputRegion(surface,bridge->window);
        }
    }
    const auto& inputHierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    const auto detailScene=activeDetailSceneId().value_or(0);
    const auto detailScope=std::pair{workspaceEpoch_,detailScene};
    const auto detailOwnsPaint=[&](std::size_t index) {
        return detailScene && index!=inputHierarchy.detailRoot &&
            detailPaintTier(inputHierarchy,index)==DetailPaintTier::Content;
    };
    if (renderCompositionDetailScope_!=detailScope) {
        if (reuseCompositions) renderCompositions_.eraseIf([&](ObjectId id) {
            const auto found=inputHierarchy.indices.find(id);
            return found==inputHierarchy.indices.end() || (found->second!=inputHierarchy.detailRoot &&
                found->second!=inputHierarchy.detailBackdrop && sceneCache_.detailSceneSuppressed(found->second));
        });
        renderCompositionDetailScope_=detailScope;
    }
    const auto paintOrderAt=[&](std::size_t index) {
        return scenePaintOrder(sceneManager_.objects(),inputHierarchy,*world,index);
    };
    // Keep editing regions conservative across Ctrl and selection changes.
    // Per-point admission still uses the current/frozen selection context.
    const PointerSelectionContext editingAdmission{};
    const auto admission=editingMode()?&editingAdmission:nullptr;
    const auto slotSnapshot=sceneCache_.slotPresentation(sceneManager_.objects(),sceneManager_.graph());
    const auto& slotPresentation=*slotSnapshot;
    const auto tooltipPaintScopes=itemTooltipPaintScopes(inputHierarchy,slotPresentation,*world);
    const auto tooltipPaintAt=[&](std::size_t index) -> const ItemTooltipPaintScope* {
        const auto found=std::ranges::find_if(tooltipPaintScopes,[&](const auto& scope) {
            return scope.contains(inputHierarchy.start[index]);
        });
        return found==tooltipPaintScopes.end()?nullptr:&*found;
    };
    const auto* itemDrag=input_.dragMoved()?items_.drag():nullptr;
    const auto* dragFit=itemDrag && itemDrag->fit && itemDrag->target && itemDrag->targetSurface &&
        world->contains(itemDrag->item) && world->contains(*itemDrag->target) && world->contains(*itemDrag->targetSurface)?
        &*itemDrag->fit:nullptr;
    const auto* stylePreview=activeObjectEditorImageStylePreview();
    imageDisplayCache_.begin(workspaceEpoch_,input_.actualDrag() || sceneResizeGesture_ || resizeFrame.layout ||
        imageScalePreview_.pending() || sceneHistory_.hasPreview());
    const auto displayRasterAt=[&](const SceneObject& object,ObjectId receiver,const Object& stablePose,ImageFit fit,float opacity) {
        if (opacity<=0 || !usesImageDisplayTiers(object)) return ImageDisplayRaster{};
        return imageDisplayCache_.project({object.id,receiver},object.image(),
            object.basic.image->filterMode==ImageFilterMode::Nearest,[&] {
                const auto* monitor=screen_.monitor(stablePose.monitorId);
                const bool fill=object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle) &&
                    object.basic.rectangle->fillViewport;
                const auto bounds=monitor?monitor->pixels:screen_.pixels;
                return ImageDisplayCache::SizeInputs{fill?double(bounds.width()):object.object.width,
                    fill?double(bounds.height()):object.object.height,stablePose.scale,object.basic.image->scale,
                    monitor?monitor->dpi:screen_.dpi,monitor?monitor->layoutScale:screen_.layoutScale,fit,fill};
            },[&] {
                return RenderingSystem::imageRasterBasis(object,stablePose,screen_,fit);
            });
    };
    const auto imageStyleAt=[stylePreview](const SceneObject& object) -> const ImageStylePreview* {
        if (!stylePreview) return nullptr;
        const auto found=stylePreview->styles.find(object.id);
        return found!=stylePreview->styles.end() && found->second.first==object.image().get()?&found->second.second:nullptr;
    };
    const auto itemScaleAt=[&](ObjectId slot) { return slotPresentation.itemScale(slot); };
    const auto renderOwnedItem=[&](std::size_t slotIndex) {
        const auto slotId=sceneManager_.objects()[slotIndex].id;
        const auto itemId=activeSlotItem(sceneManager_.objects(),sceneManager_.graph(),inputHierarchy.indices,slotId);
        if (!itemId) return;
        const auto found=inputHierarchy.indices.find(*itemId);
        if (found==inputHierarchy.indices.end() || !sceneCache_.active(found->second) ||
            !presentation_.present(found->second) ||
            (itemDrag && itemDrag->members.contains(*itemId))) return;
        const auto& item=sceneCache_.resizePresentationObject(sceneManager_.objects()[found->second]);
        const auto imageFit=objectImageFit(item);
        const auto opacity=presentation_.opacity(found->second);
        const auto paintOrder=paintOrderAt(found->second);
        auto display=presentation_.transform(found->second,world->at(*itemId));
        usePaintOrder(display,*paintOrder.pose);
        const auto displayFactor=itemScaleAt(slotId);
        display.scale*=displayFactor;
        auto logicalWorld=world->at(*itemId); logicalWorld.scale*=displayFactor;
        const auto layer=sceneSurface(display);
        auto& destination=items[layer]; const auto first=destination.size();
        const bool animatedGeometry=presentation_.transformed(found->second) || displayFactor!=1.0;
        std::optional<ImagePixelSnapTarget> snapTarget;
        if (!presentation_.held(found->second) && presentation_.transformed(found->second)) {
            auto targetDisplay=presentation_.targetTransform(found->second,world->at(*itemId));
            targetDisplay.scale*=displayFactor;
            snapTarget=RenderingSystem::pixelSnapTarget(item,targetDisplay,screen_,displayFactor,imageFit);
        }
        if (opacity>0 && (admission || itemHasOutputContent(item)) && presentation_.inputEnabled(found->second) &&
            InputSystem::captureAllowed(InputSystem::surfaceHit(found->second,inputHierarchy),sceneManager_.objects(),sceneManager_.graph(),sceneCache_,presentation_,
                nullptr,InputSystem::AcceptPresentedHit{},admission)) {
            auto inputDisplay=presentation_.inputTransform(found->second,world->at(*itemId));
            inputDisplay.scale*=displayFactor;
            const auto inputGeometry=animatedGeometry?sceneCache_.inputGeometry(found->second,item,inputDisplay,screen_):sceneCache_.inputGeometry(found->second);
            if (inputGeometry) desktopSurfaces_.addInputRegion(layer,inputGeometry->window);
        }
        RenderingSystem::composeObject(item,display,logicalWorld,screen_,geometry[found->second],
            animatedGeometry,1.0f,destination,placements[layer],displayFactor,snapTarget,
            presentation_.outlineOverride(found->second),stableRaster(item.id),imageStyleAt(item),imageFit,
            displayRasterAt(item,item.id,logicalWorld,imageFit,opacity));
        for (auto at=first;at<destination.size();++at) {
            destination[at].opacity=destination[at].baseOpacity.value_or(1.0f)*opacity;
            destination[at].sortingLayer=display.sortingLayer;
            destination[at].loadOrder=display.loadOrder;
            destination[at].slotDepth=paintOrder.slotDepth;
        }
    };
    const auto renderLinkedAlias=[&](std::size_t slotIndex,ObjectId sourceSlot) {
        const auto sourceId=activeSlotItem(sceneManager_.objects(),sceneManager_.graph(),inputHierarchy.indices,sourceSlot);
        if (!sourceId) return;
        const auto sourceIndex=inputHierarchy.indices.find(*sourceId);
        const auto sourceSlotIndex=inputHierarchy.indices.find(sourceSlot);
        if (sourceIndex==inputHierarchy.indices.end() || sourceSlotIndex==inputHierarchy.indices.end() ||
            !world->contains(sceneManager_.objects()[slotIndex].id) || !world->contains(sourceSlot) ||
            !world->contains(*sourceId) ||
            !sceneCache_.active(sourceIndex->second) || !presentation_.present(sourceIndex->second) ||
            (itemDrag && itemDrag->members.contains(*sourceId))) return;
        const auto& source=sceneCache_.resizePresentationObject(sceneManager_.objects()[sourceIndex->second]);
        const auto imageFit=objectImageFit(source);
        const auto opacity=presentation_.opacity(slotIndex)*presentation_.localOpacity(sourceIndex->second);
        const auto paintOrder=paintOrderAt(slotIndex);
        auto slotDisplay=presentation_.transform(slotIndex,world->at(sceneManager_.objects()[slotIndex].id));
        usePaintOrder(slotDisplay,*paintOrder.pose);
        const auto sourceSlotDisplay=world->at(sourceSlot);
        const auto sourceItemDisplay=presentation_.localTransform(sourceIndex->second,world->at(*sourceId));
        const auto display=linkedItemSurfaceDisplay(slotDisplay,sourceSlotDisplay,sourceItemDisplay,
            itemScaleAt(sceneManager_.objects()[slotIndex].id));
        const auto logicalDisplay=linkedItemSurfaceDisplay(world->at(sceneManager_.objects()[slotIndex].id),
            world->at(sourceSlot),world->at(*sourceId),itemScaleAt(sceneManager_.objects()[slotIndex].id));
        const auto layer=sceneSurface(display);
        auto& destination=items[layer]; const auto first=destination.size();
        std::optional<ImagePixelSnapTarget> snapTarget;
        if (!presentation_.held(slotIndex) && !presentation_.held(sourceIndex->second) &&
            (presentation_.transformed(slotIndex) || presentation_.localTransformed(sourceIndex->second))) {
            const auto slotTarget=presentation_.targetTransform(slotIndex,world->at(sceneManager_.objects()[slotIndex].id));
            const auto itemTarget=presentation_.localTargetTransform(sourceIndex->second,world->at(*sourceId));
            const auto targetDisplay=linkedItemSurfaceDisplay(slotTarget,sourceSlotDisplay,itemTarget,
                itemScaleAt(sceneManager_.objects()[slotIndex].id));
            snapTarget=RenderingSystem::pixelSnapTarget(source,targetDisplay,screen_,
                itemScaleAt(sceneManager_.objects()[slotIndex].id),imageFit);
        }
        RenderingSystem::composeObject(source,display,logicalDisplay,screen_,{},true,
            1.0f,destination,placements[layer],itemScaleAt(sceneManager_.objects()[slotIndex].id),snapTarget,
            presentation_.outlineOverride(sourceIndex->second),stableRaster(source.id),imageStyleAt(source),imageFit,
            displayRasterAt(source,sceneManager_.objects()[slotIndex].id,logicalDisplay,imageFit,opacity));
        for (auto at=first;at<destination.size();++at) {
            destination[at].opacity=destination[at].baseOpacity.value_or(1.0f)*opacity;
            destination[at].id=sceneManager_.objects()[slotIndex].id;
            destination[at].part+=linkedSlotAliasPart;
            destination[at].detailSceneOwned=detailOwnsPaint(sourceIndex->second);
            destination[at].sortingLayer=display.sortingLayer;
            destination[at].loadOrder=display.loadOrder;
            destination[at].slotDepth=paintOrder.slotDepth;
        }
        if (opacity>0 && (admission || itemHasOutputContent(source)) && presentation_.inputEnabled(slotIndex) &&
            InputSystem::captureAllowed(InputSystem::surfaceHit(slotIndex,inputHierarchy),sceneManager_.objects(),sceneManager_.graph(),sceneCache_,presentation_,
                nullptr,InputSystem::AcceptPresentedHit{},admission)) {
            const auto inputDisplay=linkedItemSurfaceDisplay(
                presentation_.inputTransform(slotIndex,world->at(sceneManager_.objects()[slotIndex].id)),
                sourceSlotDisplay,presentation_.inputLocalTransform(sourceIndex->second,world->at(*sourceId)),
                itemScaleAt(sceneManager_.objects()[slotIndex].id));
            if (const auto region=sceneCache_.inputGeometry(sourceIndex->second,source,inputDisplay,screen_)) desktopSurfaces_.addInputRegion(layer,region->window);
        }
    };
    struct SlotHoverPaint {
        std::size_t receiver,source;
        const std::shared_ptr<const DecodedImage>* image;
    };
    std::vector<SlotHoverPaint> pairedHover;
    std::vector<std::pair<unsigned,RenderItem>> slotHighlights;
    const auto slotHighlightImage=[&](const HoverCallBinding& binding) -> const std::shared_ptr<const DecodedImage>* {
        if (binding.mode!=HoverDisplayMode::FollowHoveredObject || binding.frozenWorld ||
            !userEditBindings_ || userEditBindings_->sceneId!=workspaceSceneId_) return nullptr;
        const auto* source=sceneManager_.find(binding.source);
        if (!source || !source->slot() || !source->componentEnabled(ComponentType::Slot) ||
            !source->basic.image || !source->basic.image->image) return nullptr;
        const std::string* owner=nullptr;
        if (const auto verified=userEditBindings_->editModeOwners.find(binding.source);
            verified!=userEditBindings_->editModeOwners.end()) owner=&verified->second;
        else if (editModeUnboundEpoch_==workspaceEpoch_) {
            const auto pending=editModeUnboundOwners_.find(binding.source);
            if (pending!=editModeUnboundOwners_.end()) owner=&pending->second;
        }
        if (!owner) return nullptr;
        const auto instance=userEditBindings_->verifiedInstances.find(*owner);
        if (instance==userEditBindings_->verifiedInstances.end() ||
            !instance->second->slotHighlightReceivers.contains(binding.receiver)) return nullptr;
        const auto& images=instance->second->slotHighlightImages;
        if (!images) return nullptr;
        const auto& body=*source->basic.image;
        const std::wstring_view path=body.path;
        const auto found=images->find(path.substr(path.find_last_of(L"\\/")+1));
        if (found==images->end() || found->second->originalWidth()!=body.image->originalWidth() ||
            found->second->originalHeight()!=body.image->originalHeight()) return nullptr;
        return &found->second;
    };
    const auto appendHeld=[&](std::size_t index) {
        const auto id=sceneManager_.objects()[index].id;
        for (auto& part:presentationFrames_.retainedParts(index,id)) {
            auto external=part.externalOpacity;
            if (index<presentationOwnedVisuals_.size()) for (const auto cached:presentationOwnedVisuals_[index]) {
                const auto& binding=presentationVisualBindings_[cached];
                if (binding.part==part.item.part) {
                    external=presentationExternalOpacity(binding);
                    if (part.geometryEpoch!=presentationVisualEpoch_) {
                        if (part.item.part!=slotHoverImagePart || binding.followSource) {
                            auto displayed=presentationDisplay(binding);
                            if (part.item.part==slotHoverImagePart) {
                                displayed.x=binding.displayPosition.x;displayed.y=binding.displayPosition.y;
                                displayed.scale=binding.displayScale;displayed.rotation=binding.displayRotation;
                            }
                            if (const auto geometry=retainedPresentationGeometry(part.item,binding,displayed,screen_))
                                part.item.geometry=*geometry;
                        }
                        part.geometryEpoch=presentationVisualEpoch_;
                    }
                    break;
                }
            }
            auto item=part.item;
            item.opacity=item.baseOpacity.value_or(1.0f)*presentation_.opacity(index)*external;
            if (sceneCache_.detailSceneSuppressed(index)) {
                item.detailTier=DetailPaintTier::Scene;
                item.outgoingDetailRelease=item.detailSceneOwned;
                item.detailSceneOwned=false;
            }
            if (item.part==slotHoverImagePart) {
                slotHighlights.emplace_back(part.layer,std::move(item));
                continue;
            }
            placements[part.layer].push_back(item.geometry);
            items[part.layer].push_back(std::move(item));
        }
    };
    const auto& ordinaryOrder=presentation_.usesTransforms()?
        presentation_.order(sceneManager_.objects(),*world,sceneCache_.orderRevision()):steadyOrder;
    std::span<const std::size_t> order=ordinaryOrder;
    std::vector<std::size_t> orderWithFittedItem;
    if (dragFit) {
        const auto index=inputHierarchy.indices.at(itemDrag->item);
        if (std::ranges::find(order,index)==order.end()) {
            orderWithFittedItem.assign(order.begin(),order.end());
            orderWithFittedItem.push_back(index);
            order=orderWithFittedItem;
        }
    }
    std::array<std::vector<RenderItem>,sceneSurfaceCount> fittedDragPaint;
    const auto hoverSourceOpacity=[&](std::size_t source,std::size_t receiver) {
        auto opacity=1.0f;
        // The receiver's composed opacity already includes the shared ancestors.
        for (auto node=source;node!=SceneHierarchy::none &&
            !(inputHierarchy.start[node]<=inputHierarchy.start[receiver] &&
                inputHierarchy.end[receiver]<=inputHierarchy.end[node]);node=inputHierarchy.parents[node])
            opacity*=presentation_.localOpacity(node);
        return opacity;
    };
    clock_.beginPresentation();
    for (auto index:order) {
        if (!presentation_.present(index)) continue;
        if (restrictedPlayback && !capturePause && presentation_.displayPaused(index)) continue;
        const auto& storedObject=sceneManager_.objects()[index];
        const auto* tooltipPaint=tooltipPaintAt(index);
        const auto* call=sceneCache_.hoverBinding(storedObject.id);
        if (tooltipPaint?!tooltipPaint->admits(call):(call && call->tooltipItem)) continue;
        if (presentation_.held(index)) {appendHeld(index);continue;}
        if (call)
            if (const auto* image=slotHighlightImage(*call)) {
                const auto source=inputHierarchy.indices.find(call->source);
                if (source!=inputHierarchy.indices.end()) {
                    pairedHover.push_back({index,source->second,image});
                    continue;
                }
            }
        const auto* hoverPresentation=sceneCache_.hoverPresentationObject(storedObject.id);
        const auto& object=sceneCache_.resizePresentationObject(hoverPresentation?*hoverPresentation:storedObject);
        const bool inItemDrag=itemDrag && itemDrag->members.contains(object.id);
        if (object.item() && !inItemDrag) {
            if (const auto owned=activeItemSlot(sceneManager_.objects(),sceneManager_.graph(),inputHierarchy.indices,object.id)) {
                if (!slotPresentation.sourceSlot(*owned)) renderOwnedItem(inputHierarchy.indices.at(*owned));
                continue;
            }
        }
        auto logicalWorld=world->at(object.id);
        auto display=presentation_.transform(index,logicalWorld);
        auto inputDisplay=presentation_.inputTransform(index,logicalWorld);
        auto opacity=presentation_.opacity(index);
        bool animatedGeometry=presentation_.transformed(index);
        std::optional<Object> snapDisplay;
        if (animatedGeometry) snapDisplay=presentation_.targetTransform(index,logicalWorld);
        double displayFactor=inItemDrag && object.item()?itemDrag->displayScaleFactor:1.0;
        unsigned slotDepth=0;
        bool projectedPaintOrder=false;
        const bool fittedMember=inItemDrag && dragFit;
        if (fittedMember) {
            // Present the fitted pose without displacing the free-drag pose or changing the graph.
            const bool root=object.id==itemDrag->item;
            const auto slotId=root?*itemDrag->targetSurface:*itemDrag->target;
            const auto slotIndex=inputHierarchy.indices.at(slotId);
            const auto& slot=world->at(slotId);
            const auto slotOrder=paintOrderAt(slotIndex);
            const auto& origin=world->at(itemDrag->item);
            const auto fittedLocal=dragFit->apply(origin);
            const bool linked=root && slotId!=*itemDrag->target;
            const auto rebase=[&](const Object& pose,const Object& slotPose) {
                auto result=composeTransform(composeTransform(slotPose,fittedLocal),relativeTransform(pose,origin));
                if (root) usePaintOrder(result,*slotOrder.pose);
                return result;
            };
            if (snapDisplay || presentation_.transformed(slotIndex))
                snapDisplay=rebase(snapDisplay.value_or(logicalWorld),presentation_.targetTransform(slotIndex,slot));
            logicalWorld=rebase(logicalWorld,slot);
            display=rebase(display,presentation_.transform(slotIndex,slot));
            inputDisplay=rebase(inputDisplay,presentation_.inputTransform(slotIndex,slot));
            displayFactor=root?dragFit->surfaceFactor:1.0;
            if (root) {
                projectedPaintOrder=true;
                slotDepth=slotOrder.slotDepth+1;
            }
            if (linked) {
                opacity=presentation_.opacity(slotIndex)*presentation_.localOpacity(index);
            }
            animatedGeometry=true;
        } else if (inItemDrag && object.item()) {
            const auto paintOrder=paintOrderAt(index);
            usePaintOrder(display,*paintOrder.pose);
            projectedPaintOrder=paintOrder.slotDepth!=0;
            slotDepth=paintOrder.slotDepth;
        }
        logicalWorld.scale*=displayFactor;
        display.scale*=displayFactor;
        inputDisplay.scale*=displayFactor;
        if (snapDisplay) snapDisplay->scale*=displayFactor;
        animatedGeometry=animatedGeometry || displayFactor!=1.0;
        if (tooltipPaint) {
            // Desktop tooltips paint above both desktop bands. Other positions
            // use the window of the surface presenting the Item.
            display.position=tooltipPaint->anchor->position;
            display.behindDesktopIcons=false;
        }
        const auto layer=sceneSurface(display);
        auto& destination=fittedMember?fittedDragPaint[layer]:items[layer];
        std::optional<SceneObject> sizedHover;
        std::optional<std::pair<double,double>> hoverFollowSize;
        if (const auto* binding=sceneCache_.hoverBinding(object.id);
            opacity>0 && binding && binding->mode==HoverDisplayMode::FollowHoveredObject && binding->source) {
            if (binding->frozenWorld) {
                if (binding->frozenWidth>0 && binding->frozenHeight>0) {
                    sizedHover=object;
                    setObjectSize(*sizedHover,binding->frozenWidth,binding->frozenHeight,false);
                    hoverFollowSize=std::pair{binding->frozenWidth,binding->frozenHeight};
                    animatedGeometry=true;
                }
            } else {
                const auto target=inputHierarchy.indices.find(binding->source);
                if (target!=inputHierarchy.indices.end()) {
                    opacity*=hoverSourceOpacity(target->second,index);
                    if (opacity>0) {
                        const auto& base=world->at(binding->source);
                        const auto displayedSource=presentation_.transform(target->second,base);
                        const auto ratio=displayedSource.scale/base.scale;
                        display.x=displayedSource.x; display.y=displayedSource.y;
                        display.scale*=ratio;
                        const auto inputSource=presentation_.inputTransform(target->second,base);
                        inputDisplay.x=inputSource.x; inputDisplay.y=inputSource.y;
                        inputDisplay.scale*=inputSource.scale/base.scale;
                        animatedGeometry=animatedGeometry || presentation_.transformed(target->second);
                        if (snapDisplay || presentation_.transformed(target->second)) {
                            if (!snapDisplay) {
                                snapDisplay=presentation_.targetTransform(index,world->at(object.id));
                                snapDisplay->scale*=displayFactor;
                            }
                            const auto targetSource=presentation_.targetTransform(target->second,base);
                            snapDisplay->x=targetSource.x;snapDisplay->y=targetSource.y;
                            snapDisplay->scale*=targetSource.scale/base.scale;
                        }
                        const auto& source=sceneManager_.objects()[target->second];
                        if (source.object.width>0 && source.object.height>0) {
                            sizedHover=object;
                            setObjectSize(*sizedHover,source.object.width,source.object.height,false);
                            hoverFollowSize=std::pair{source.object.width,source.object.height};
                            animatedGeometry=true;
                        }
                    }
                }
            }
        }
        const std::wstring* hoveredItemName=nullptr;
        if (const auto received=hoverCalls_.received().find(object.id);received!=hoverCalls_.received().end() &&
            (received->second.itemText || (object.basic.hoverReceive && object.componentEnabled(ComponentType::HoverReceive) &&
                object.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay))) {
            if (received->second.slotItemName)
                hoveredItemName=&*received->second.slotItemName;
        }
        const bool textPaintVisible=object.basic.text && object.componentEnabled(ComponentType::Text) &&
            textHasVisiblePaint(*object.basic.text);
        const bool clockTextVisible=textPaintVisible && object.custom.clockText &&
            object.componentEnabled(ComponentType::ClockText);
        if (textPaintVisible && (hoverFollowSize || hoveredItemName || clockTextVisible)) {
            auto text=*object.basic.text;
            if (hoveredItemName) text.content=*hoveredItemName;
            if (!sizedHover) sizedHover=object;
            std::shared_ptr<const PreparedText> prepared;
            if (hoverPresentation && hoveredItemName && !hoverFollowSize) prepared=object.preparedText;
            else if (clockTextVisible && !hoveredItemName) {
                clock_.refreshWallMinute(object.id,object.object.updateMs);
                prepared=clock_.clockTextLayout(object.id,text,object.custom.clockText->use24Hour,
                    object.custom.clockText->showAmPm,
                    hoverFollowSize?hoverFollowSize->first:text.width,
                    hoverFollowSize?hoverFollowSize->second:text.height,hoverFollowSize.has_value());
            } else prepared=hoverCalls_.hoverTextLayout(object.id,text,
                hoverFollowSize?hoverFollowSize->first:text.width,
                hoverFollowSize?hoverFollowSize->second:text.height,hoverFollowSize.has_value());
            if (prepared) {
                sizedHover->basic.text=prepared->value;
                sizedHover->preparedText=prepared;
                sizedHover->textWidth=prepared->width;
                sizedHover->textHeight=prepared->height;
            } else {
                sizedHover->basic.text.reset();
                sizedHover->preparedText.reset();
            }
            animatedGeometry=true;
        }
        const auto& rendered=sizedHover?*sizedHover:object;
        const auto imageFit=objectImageFit(rendered);
        std::optional<ImagePixelSnapTarget> snapTarget;
        if (snapDisplay) snapTarget=RenderingSystem::pixelSnapTarget(rendered,*snapDisplay,screen_,displayFactor,imageFit);
        // Match hit testing's full per-object rectangle, including the hull of
        // combined image/rectangle components and transparent image pixels.
        if (opacity>0 && (InputSystem::hasPaintSurface(rendered) ||
            InputSystem::hasSlotGroupRightClickSurface(sceneManager_.objects(),inputHierarchy,index)) &&
            presentation_.inputEnabled(index) && sceneCache_.hoverDirectInputVisible(object.id) &&
            InputSystem::captureAllowed(InputSystem::surfaceHit(index,inputHierarchy),sceneManager_.objects(),sceneManager_.graph(),sceneCache_,presentation_,
                nullptr,InputSystem::AcceptPresentedHit{},admission)) {
            const auto inputGeometry=animatedGeometry?sceneCache_.inputGeometry(index,rendered,inputDisplay,screen_):sceneCache_.inputGeometry(index);
            if (inputGeometry) desktopSurfaces_.addInputRegion(layer,inputGeometry->window);
        }
        const auto first=destination.size();
        const bool cacheEligible=!tooltipPaint && !inItemDrag && !(object.slot() && object.componentEnabled(ComponentType::Slot)) &&
            !(object.item() && object.componentEnabled(ComponentType::Item)) &&
            &object==&storedObject &&
            !hoverFollowSize && !hoveredItemName && !sceneCache_.hoverBinding(object.id) &&
            (!sizedHover || clockTextVisible);
        const auto imageReceiver=inItemDrag && object.id==itemDrag->item && itemDrag->inputSurface!=itemDrag->slot?
            itemDrag->inputSurface.value_or(object.id):object.id;
        renderCompositions_.append(rendered,display,logicalWorld,screen_,geometry[index],
            animatedGeometry,1.0f,cacheEligible,reuseCompositions,destination,placements[layer],displayFactor,snapTarget,
            presentation_.outlineOverride(index),stableRaster(object.id),imageStyleAt(rendered),imageFit,
            displayRasterAt(rendered,imageReceiver,logicalWorld,imageFit,opacity));
        for (auto at=first;at<destination.size();++at) {
            destination[at].opacity=destination[at].baseOpacity.value_or(1.0f)*opacity;
            if (projectedPaintOrder) {
                destination[at].sortingLayer=display.sortingLayer;
                destination[at].loadOrder=display.loadOrder;
                destination[at].slotDepth=slotDepth;
            }
        }
        if (clockTextVisible && !hoveredItemName && !presentation_.displayPaused(index))
            for (auto at=first;at<destination.size();++at)
                if (destination[at].id==object.id && destination[at].text) clock_.markPresented(object.id);
        if (const auto source=object.image(); opacity>0 && source && !isMissingResourceImage(*source) &&
            object.componentEnabled(ComponentType::Image) &&
            (object.basic.image->pixelGrid==16 || object.basic.image->pixelGrid==64)) {
            const bool clockFace=object.custom.clock && object.componentEnabled(ComponentType::Clock);
            for (auto at=first;at<destination.size();++at) if (destination[at].id==object.id &&
                primaryImagePart(destination[at].part) && destination[at].image) {
                auto& item=destination[at];
                if (clockFace) clock_.refreshWallMinute(object.id,object.object.updateMs);
                auto raster=clock_.displayRaster(item.image,clockFace,object.basic.image->pixelGrid);
                if (clockFace && raster!=item.image && !presentation_.displayPaused(index)) clock_.markPresented(object.id);
                if (objectEditorComposedPreview_ && objectEditorComposedPreview_->ownsSourcePaint(item))
                    objectEditorPreviewRaster=raster;
                item.image=std::move(raster);
                item.outlineRasterScale={};
            }
        }
        if (object.slot() && object.componentEnabled(ComponentType::Slot)) {
            const auto sourceSlot=slotPresentation.sourceSlot(object.id);
            if (sourceSlot) renderLinkedAlias(index,*sourceSlot);
        }
    }
    if (detailScene || !tooltipPaintScopes.empty()) {
        const auto stampDetailTier=[&](RenderItem& item) {
            const auto found=inputHierarchy.indices.find(item.id);
            if (found==inputHierarchy.indices.end()) return;
            const auto index=found->second;
            if (presentation_.held(index) && sceneCache_.detailSceneSuppressed(index)) return;
            if (const auto* tooltip=tooltipPaintAt(index)) {
                const auto* call=sceneCache_.hoverBinding(item.id);
                const bool caption=call && call->itemText && (bool(item.text) || !call->placement);
                item.detailTier=tooltip->tier(caption);
            } else item.detailTier=detailPaintTier(inputHierarchy,index);
            item.detailSceneOwned|=detailOwnsPaint(index);
        };
        const auto less=[](const RenderItem& a,const RenderItem& b) { return sortingLess(a,b); };
        for (auto& layer:items) {
            for (auto& item:layer) stampDetailTier(item);
            if (!std::is_sorted(layer.begin(),layer.end(),less)) std::stable_sort(layer.begin(),layer.end(),less);
        }
        for (auto& layer:fittedDragPaint) for (auto& item:layer) stampDetailTier(item);
    }
    for (unsigned layer=0;layer<sceneSurfaceCount;++layer) for (auto& item:fittedDragPaint[layer]) {
        auto& destination=items[layer];
        const auto at=std::upper_bound(destination.begin(),destination.end(),item,
            [](const auto& a,const auto& b){return sortingLess(a,b);});
        destination.insert(at,std::move(item));
    }
    const auto replacePaintImage=[](RenderItem& item,const std::shared_ptr<const DecodedImage>& image) {
        if (item.image==image) return;
        const auto ratioX=double(item.image->width)/image->width;
        const auto ratioY=double(item.image->height)/image->height;
        item.outlineRasterScale.x*=ratioX;
        item.outlineRasterScale.y*=ratioY;
        if (item.pixelSnapTarget) {
            item.pixelSnapTarget->scaleX*=static_cast<float>(ratioX);
            item.pixelSnapTarget->scaleY*=static_cast<float>(ratioY);
        }
        item.image=image;
        item.imageSource.reset();
    };
    for (const auto& pair:pairedHover) {
        const auto& source=sceneManager_.objects()[pair.source];
        if (!source.basic.image || !world->contains(source.id)) continue;
        const auto& pose=world->at(source.id);
        const auto layer=sceneSurface(pose);
        const auto& destination=items[layer];
        const auto base=std::ranges::find_if(destination,[&](const RenderItem& item) {
            return item.id==source.id && item.part==0 && item.image;
        });
        if (base==destination.end()) continue;
        const auto& image=*pair.image;
        if (image->originalWidth()!=base->image->originalWidth() ||
            image->originalHeight()!=base->image->originalHeight()) continue;
        const auto& receiver=sceneManager_.objects()[pair.receiver];
        auto highlight=*base;
        highlight.id=receiver.id;
        highlight.part=slotHoverImagePart;
        highlight.detailSceneOwned=base->detailSceneOwned || detailOwnsPaint(pair.receiver);
        replacePaintImage(highlight,image);
        highlight.frame=0;
        highlight.outline.reset();
        highlight.shadow={};
        highlight.colorFill={};
        highlight.opacity=presentation_.opacity(pair.receiver)*hoverSourceOpacity(pair.source,pair.receiver);
        highlight.loadOrder=receiver.object.loadOrder;
        highlight.sortingLayer=sortingLayerPriority(base->sortingLayer)>=sortingLayerPriority(SortingLayer::Inventory)?
            SortingLayer::InventoryHighlight:SortingLayer::DesktopHighlight;
        const auto itemSlot=slotPresentation.sourceSlot(source.id).value_or(source.id);
        if (const auto item=activeSlotItem(sceneManager_.objects(),sceneManager_.graph(),inputHierarchy.indices,itemSlot);
            item && world->contains(*item) && itemSlot==source.id && sceneSurface(world->at(*item))==layer) {
            const auto& itemPose=world->at(*item);
            if (sortingLayerPriority(itemPose.sortingLayer)>sortingLayerPriority(highlight.sortingLayer))
                highlight.sortingLayer=SortingLayer::InventoryHighlight;
            if (itemPose.sortingLayer==highlight.sortingLayer)
                highlight.loadOrder=std::max(highlight.loadOrder,itemPose.loadOrder);
        }
        if (highlight.sortingLayer==base->sortingLayer)
            highlight.loadOrder=std::max(highlight.loadOrder,base->loadOrder);
        slotHighlights.emplace_back(layer,std::move(highlight));
    }
    for (auto& [layer,highlight]:slotHighlights) {
        auto& destination=items[layer];
        const auto at=std::upper_bound(destination.begin(),destination.end(),highlight,
            [](const auto& a,const auto& b){return sortingLess(a,b);});
        placements[layer].push_back(highlight.geometry);
        destination.insert(at,std::move(highlight));
    }
    // Inspect scene output before editor adornments are merged into the layers.
    std::set<ObjectId> presentedImages;
    for (const auto& layer:items) for (const auto& item:layer)
        if (item.image && item.opacity>0 && primaryImagePart(item.part)) {
            const auto found=inputHierarchy.indices.find(item.id);
            if ((found==inputHierarchy.indices.end() || !presentation_.held(found->second)) &&
                desktopPlayback_.shows(screen_,item.geometry.window)) presentedImages.insert(item.id);
        }
    const auto countPreview=activeObjectGroupCountPreview();
    const auto countPreviewBounds=countPreview?
        paintObjectGroupCountPreview(*countPreview,*world,slotPresentation,items,placements):std::nullopt;
    if (editModeClipboard_ && editModeClipboard_->cut) {
        auto* preview=countPreviewBounds?countPreview:nullptr;
        const auto objects=preview?std::span<const SceneObject>(preview->objects):sceneManager_.objects();
        const auto& graph=preview?preview->graph:sceneManager_.graph();
        const auto& indices=preview?preview->layout.hierarchy(objects,graph).indices:inputHierarchy.indices;
        const auto aliases=preview?preview->layout.slotPresentation(objects,graph):slotSnapshot;
        for (auto& layer:items) for (auto& item:layer) {
            auto opacity=editModeCutOpacity(item.id,&graph);
            if (opacity==1.0f && (item.part&linkedSlotAliasPart)!=0) {
                const auto slot=aliases->sourceSlot(item.id);
                const auto source=slot?activeSlotItem(objects,graph,indices,*slot):std::nullopt;
                if (source) opacity=editModeCutOpacity(*source,&graph);
            }
            item.opacity*=opacity;
            if (item.baseOpacity) *item.baseOpacity*=opacity;
        }
    }
    if ((editingMode() || projectTreeSelectionVisible()) && selectionUiVisible()) {
        const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
        auto hoverOutline=editorHover_.outline;
        if (const auto* drag=items_.drag()) hoverOutline=drag->targetSurface;
        if (hoverOutline) {
            const auto found=hierarchy.indices.find(*hoverOutline);
            if (!editingMode() || input_.contextMenuOpen() || found==hierarchy.indices.end() || !sceneCache_.active(found->second)) hoverOutline.reset();
        }
        const auto needsBounds=[&](auto id) {
            const auto found=hierarchy.indices.find(id);
            return found!=hierarchy.indices.end() && sceneCache_.active(found->second) &&
                (!sceneManager_.objects()[found->second].basic.image ||
                 !sceneManager_.objects()[found->second].componentEnabled(ComponentType::Image));
        };
        const auto& preview=selectionManager_.marqueePreview();
        const auto& visibleSelection=(selectionManager_.marqueeActive() && preview)?*preview:editorSelectionIds();
        const bool needsSubtreeBounds=(hoverOutline && needsBounds(*hoverOutline)) ||
            std::any_of(visibleSelection.begin(),visibleSelection.end(),needsBounds);
        auto bounds=!needsSubtreeBounds?std::span<const std::optional<PixelRect>>{}:
            std::span<const std::optional<PixelRect>>(items_.dragActive()?items_.drag()->selectionBounds:sceneCache_.selectionBounds(sceneManager_.objects(),sceneManager_.graph(),screen_));
        std::vector<std::optional<PixelRect>> previewBounds;
        if (countPreview && countPreviewBounds && !bounds.empty()) {
            previewBounds.assign(bounds.begin(),bounds.end());
            previewBounds[hierarchy.indices.at(countPreview->groupId)]=countPreviewBounds;
            bounds=previewBounds;
        }
        updateEditGroupSurfaces(*world,hierarchy,items);
        std::vector<EditorGroupOutline> selectedGroups,partialGroups;
        std::set<ObjectId> singleSelection;
        const std::set<ObjectId>* outlineSelection=&visibleSelection;
        if (const auto* snapshot=editGroupSnapshot()) {
            outlineSelection=&singleSelection;
            const auto& index=snapshot->editGroupIndex();
            const auto units=edit_mode::selectedEditUnits(snapshot->editModeEdits().groups,index,visibleSelection);
            std::set<edit_mode::EditGroupId> partialIds;
            for (const auto& unit:units) {
                if (const auto* object=std::get_if<ObjectId>(&unit)) {
                    singleSelection.insert(*object);
                    if (const auto outer=editGroupForObject(*object);outer && !units.contains(*outer))
                        partialIds.insert(*outer);
                } else {
                    const auto& id=std::get<edit_mode::EditGroupId>(unit);
                    if (const auto group=editGroupSurfaces_.find(id);group!=editGroupSurfaces_.end())
                        selectedGroups.push_back(group->second.outline);
                    const auto outer=index.outer(unit);
                    if (const auto* parent=std::get_if<edit_mode::EditGroupId>(&outer);parent && *parent!=id)
                        partialIds.insert(*parent);
                }
            }
            for (const auto& id:partialIds)
                if (const auto group=editGroupSurfaces_.find(id);group!=editGroupSurfaces_.end())
                    partialGroups.push_back(group->second.outline);
        }
        const auto& ui=editorRenderCache_.items(sceneManager_.objects(),sceneManager_.graph(),*world,screen_,*outlineSelection,
            editingMode()?selectionManager_.marqueeRect():std::nullopt,bounds,sceneCache_.layoutRevision(),hierarchy,geometry,
            hoverOutline,sceneCache_.orderRevision(),
            EditorPaintSource{&items,sceneCache_.listRevision(),
                presentation_.changes().lifetime || presentation_.changes().appearance || presentation_.changes().opacity},
            selectedGroups,partialGroups,selectionManager_.marqueeActive(),editingMode());
        for (unsigned layer=0;layer<items.size();++layer) if (!ui[layer].empty()) {
            for (const auto& item:ui[layer])
                if ((layer==desktopFrontSurface || item.part!=editorMarqueePart) && item.part!=editorClippedSelectionPart)
                    placements[layer].push_back(item.geometry);
            std::vector<RenderItem> merged; merged.reserve(items[layer].size()+ui[layer].size());
            std::merge(items[layer].begin(),items[layer].end(),ui[layer].begin(),ui[layer].end(),std::back_inserter(merged),
                [](const auto& a,const auto& b) { return sortingLess(a,b); });
            items[layer]=std::move(merged);
        }
    } else { editorHover_.outline.reset(); editorRenderCache_.clear(); editGroupSurfaces_.clear(); }
    paintSceneResizeControls(*world,slotPresentation,items,placements);
    // Only image parts that reached the presentation are allowed to keep a
    // system bar sampling or a bar transition driving the frame clock.
    const auto& barIndices=sceneCache_.indicatorBarIndices(sceneManager_.objects(),sceneManager_.graph());
    const auto& barObjectIndices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    auto presentedBars=indicatorBarPresentationTargets(sceneManager_.objects(),barIndices,barObjectIndices,presentedImages);
    indicatorBarTargets_=presentedBars;
    configureIndicatorBarSampler(indicatorBarTargets_);
    struct BarFill {
        double fill{};
        IndicatorBarDirection direction{};
        std::shared_ptr<const DecodedImage> emptyImage;
        bool showAirEmpty{};
    };
    std::map<ObjectId,BarFill> barFills;
    std::set<std::wstring> activeEmptyPaths;
    std::map<ObjectId,bool> barUnavailable;
    const auto barNow=IndicatorBarDisplay::Clock::now();
    indicatorBarTransitioning_=false;
    for (const auto index:barIndices) {
        const auto& object=sceneManager_.objects()[index];
        if (!object.custom.indicatorBar || !object.componentEnabled(ComponentType::IndicatorBar)) continue;
        const auto& bar=*object.custom.indicatorBar;
        if (!indicatorBarConfigured(bar,barObjectIndices)) continue;
        const auto found=indicatorBarSamples_.find(object.id);
        const auto fraction=indicatorBarFraction(bar,found==indicatorBarSamples_.end() || !found->second.snapshot?
            nullptr:&*found->second.snapshot);
        barUnavailable[object.id]=fraction<0;
        const bool presented=presentedBars.bars.contains(object.id);
        const bool air=bar.kind==IndicatorBarKind::Air;
        const bool airEffect=effects.animation && air;
        const auto style=effects.animation && !air && object.basic.animation && object.componentEnabled(ComponentType::Animation)?
            object.basic.animation->value:TransitionProfile{};
        auto display=indicatorBarDisplays_.find(object.id);
        const bool holdBar=restrictedPlayback && !desktopPlayback_.stopping() && !presented;
        const auto displayed=holdBar?
            (display==indicatorBarDisplays_.end()?(std::max)(0.0,fraction):display->second.transition.value()):
            presentedIndicatorBarFraction(indicatorBarDisplays_,object.id,fraction,presented,barNow,style);
        if (holdBar && display!=indicatorBarDisplays_.end()) display->second.snap(displayed);
        if (display=indicatorBarDisplays_.find(object.id);presented && display!=indicatorBarDisplays_.end())
            indicatorBarTransitioning_=indicatorBarTransitioning_ || display->second.transitioning();
        std::shared_ptr<const DecodedImage> emptyImage;
        if (air && presented) activeEmptyPaths.insert(bar.emptyImagePath);
        if (airEffect && presented) {
            if (const auto entry=indicatorBarEmptyImages_.find(bar.emptyImagePath);
                entry!=indicatorBarEmptyImages_.end() && entry->second) emptyImage=*entry->second;
        }
        const auto prior=airEffect?airPreviousFractions_.find(object.id):airPreviousFractions_.end();
        for (std::size_t cellIndex=0;cellIndex<bar.cells.size();++cellIndex) {
            const auto& cell=bar.cells[cellIndex];
            const auto fill=indicatorBarCellFill(displayed,cellIndex,bar.cells.size(),bar.direction);
            bool showAirEmpty=false;
            if (airEffect) {
                if (fill>0 || !presented) airEmptyUntil_.erase(cell.filledImageId);
                else if (fraction>=0 && prior!=airPreviousFractions_.end() &&
                    indicatorBarCellFill(prior->second,cellIndex,bar.cells.size(),bar.direction)>0)
                    airEmptyUntil_[cell.filledImageId]=barNow+std::chrono::milliseconds(500);
                if (const auto until=airEmptyUntil_.find(cell.filledImageId);until!=airEmptyUntil_.end()) {
                    if (barNow<until->second && fill==0 && emptyImage) {
                        showAirEmpty=true;indicatorBarTransitioning_=true;
                    } else airEmptyUntil_.erase(until);
                }
            }
            barFills.emplace(cell.filledImageId,BarFill{fill,bar.direction,emptyImage,showAirEmpty});
        }
        if (airEffect) {
            if (fraction>=0 && presented) airPreviousFractions_[object.id]=displayed;
            else airPreviousFractions_.erase(object.id);
        }
    }
    std::erase_if(indicatorBarEmptyImages_,[&](const auto& entry){return !activeEmptyPaths.contains(entry.first);});
    // A normal edit may cancel the shared loader without visiting this optional request.
    if (loadingAirEmptyRequest_ && loadingAirEmptyRequest_->generation!=generation_)
        loadingAirEmptyRequest_.reset();
    if (loadingAirEmptyRequest_ && !activeEmptyPaths.contains(loadingAirEmptyRequest_->path)) {
        loader_->cancel();++generation_;loadingAirEmptyRequest_.reset();loadingBatchImage_.reset();
    }
    if (effects.animation && !loadingAirEmptyRequest_ && !particleSystem_.loading() && !loading_ && !restoring_ && loader_) {
        const auto missing=std::find_if(activeEmptyPaths.begin(),activeEmptyPaths.end(),[&](const auto& path) {
            return !indicatorBarEmptyImages_.contains(path);
        });
        if (missing!=activeEmptyPaths.end()) {
            const auto requestGeneration=++generation_;
            loadingAirEmptyRequest_=AirEmptyRequest{*missing,requestGeneration};
            loader_->request(requestGeneration,*missing);
        }
    }
    std::erase_if(indicatorBarDisplays_,[&](const auto& entry){return !barUnavailable.contains(entry.first);});
    std::erase_if(airPreviousFractions_,[&](const auto& entry){return !barUnavailable.contains(entry.first);});
    std::erase_if(airEmptyUntil_,[&](const auto& entry){return !barFills.contains(entry.first);});
    if (barUnavailable!=indicatorBarUnavailable_) {
        indicatorBarUnavailable_=std::move(barUnavailable);projectStatusDirty_=true;
    }
    const auto applyFill=[&](RenderItem& item) {
        if (const auto found=barFills.find(item.id);found!=barFills.end() && item.image) {
            const auto& state=found->second;
            if (state.showAirEmpty && state.emptyImage) {
                replacePaintImage(item,state.emptyImage);item.cropLeft=item.cropRight=0;
                item.displayCropLeft=item.displayCropRight=0;
            } else {
                const auto left=state.direction==IndicatorBarDirection::RightToLeft?1-state.fill:0;
                const auto right=state.direction==IndicatorBarDirection::LeftToRight?1-state.fill:0;
                // Cropping before rasterization also shapes shadows, outlines and nine-slice borders.
                if (shadowImagePart(item.part) || item.outline || item.nineSlice.enabled) {
                    item.cropLeft=left;item.cropRight=right;
                } else {
                    item.cropLeft=item.cropRight=0;
                    item.displayCropLeft=left;item.displayCropRight=right;
                }
            }
        }
    };
    for (auto& layer:items) for (auto& item:layer) {
        const auto found=inputHierarchy.indices.find(item.id);
        if (found==inputHierarchy.indices.end() || !presentation_.held(found->second)) applyFill(item);
    }
    const bool slotItemMove=sceneResizeGesture_ && sceneResizeGesture_->hit.movesItem();
    if ((slotItemMove || (input_.actualDrag() && (!itemDrag || (!itemDrag->slot && !dragFit)))) &&
        (dragSnapGuides_.x || dragSnapGuides_.y)) {
        Object guidePose; guidePose.position=dragSnapGuides_.position; guidePose.behindDesktopIcons=dragSnapGuides_.behindDesktopIcons;
        const auto layer=sceneSurface(guidePose);
        for (auto& guide:dragSnapGuideItems(dragSnapGuides_,screen_)) {
            placements[layer].push_back(guide.geometry);
            items[layer].push_back(std::move(guide));
        }
    }
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (!isolatedDesktopForTests_) {
#endif
    if (editingMode() || editModeOverlay_.active()) {
        const auto appearance=appSettings_.value("appearance",std::string{"system"});
        if (!editOverlayDark_ || editOverlayAppearance_!=appearance) {
            editOverlayAppearance_=appearance;
            editOverlayDark_=settingsAppearanceDark(appearance);
        }
        editModeOverlay_.update(controls_,editModeOverlayEvent,
            screen_,desktopParent_,editingMode() && !closing_ && !restoring_ &&
            !isolationEnabled_ && smokeImage_.empty(),IsWindowEnabled(controls_)!=FALSE,clock_.fps(),
            *editOverlayDark_);
        auto overlay=editModeOverlay_.renderItems();
        // Keep the background under objects in both desktop bands.
        constexpr auto desktopBackSurface=static_cast<unsigned>(ObjectPosition::Desktop);
        for (const auto& item:overlay.background) placements[desktopBackSurface].push_back(item.geometry);
        auto& backgroundItems=items[desktopBackSurface];
        backgroundItems.insert(backgroundItems.begin(),
            std::make_move_iterator(overlay.background.begin()),std::make_move_iterator(overlay.background.end()));
        for (auto& item:overlay.decorations) {
            placements[desktopFrontSurface].push_back(item.geometry);
            items[desktopFrontSurface].push_back(std::move(item));
        }
    }
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    }
#endif
    auto projectedItems=restrictedPlayback?monitorPlaybackFrames_.project(desktopPlayback_,screen_,items):decltype(items){};
    const auto& displayedItems=restrictedPlayback?projectedItems:items;
    if (desktopPlayback_.stopping()) {
        std::set<const DecodedImage*> activeImages;
        std::set<ObjectId> activeObjects;
        for (const auto& layer:displayedItems) for (const auto& item:layer) {
            if (item.image) activeImages.insert(item.image.get());
            if (const auto source=item.imageSource.lock()) activeImages.insert(source.get());
            activeObjects.insert(item.id);
        }
        imageRegions_.discardInactive([&](const auto* image) { return activeImages.contains(image); });
        renderCompositions_.eraseIf([&](ObjectId id) { return !activeObjects.contains(id); });
    }
    if (!renderer_ && (particleSystem_.active() || std::any_of(displayedItems.begin(),displayedItems.end(),[](const auto& layer) { return !layer.empty(); }))) {
        auto renderer=std::make_unique<RenderingSystem>(hostDiagnostics());
        if (FAILED(renderer->initialize(imageWindow_))) return false;
        renderer_=std::move(renderer);
        loopDisplayDirty_=true;loopRecoveryPending_=true;
        connectStudioRendererDiagnostics();
    }
    std::vector<RenderLayer> layers;
    std::array<std::optional<PixelRect>,sceneSurfaceCount> layerBounds;
    std::array<std::optional<DesktopSurfacePlacement>,sceneSurfaceCount> windowPlacements;
    std::array<std::optional<PixelRect>,sceneSurfaceCount> animationCoverage;
    if (!restrictedPlayback && presentation_.animating()) {
        const auto desktop=screen_.desktopBounds();
        for (std::size_t pos=0;pos<inputHierarchy.traversal.size();) {
            const auto root=inputHierarchy.traversal[pos];
            if (!presentation_.present(root) || presentation_.held(root) || !presentation_.localTransformed(root)) { ++pos;continue; }
            auto bounds=sceneCache_.physicalBounds(sceneManager_.objects(),sceneManager_.graph(),sceneManager_.objects()[root].id,
                screen_,world->at(sceneManager_.objects()[root].id));
            std::array<bool,sceneSurfaceCount> surfaces{};
            // Positive entry scales stay in the steady subtree/pivot hull.
            // Exact hit testing still uses the current presentation sample.
            const auto end=inputHierarchy.end[root];
            for (auto at=pos;at<end;++at) {
                const auto index=inputHierarchy.traversal[at];
                if (!presentation_.present(index)) continue;
                const auto& pose=world->at(sceneManager_.objects()[index].id);
                for (const auto& display:{presentation_.transform(index,pose),presentation_.targetTransform(index,pose),
                    presentation_.controlTransform(index,pose)}) {
                    if (const auto inputGeometry=sceneCache_.inputGeometry(index,sceneManager_.objects()[index],display,screen_)) {
                        const auto& area=inputGeometry->window;
                        if (!bounds) bounds=BoundsRect{double(area.left),double(area.top),double(area.right),double(area.bottom)};
                        else {
                            bounds->left=std::min(bounds->left,double(area.left));bounds->right=std::max(bounds->right,double(area.right));
                            bounds->top=std::min(bounds->top,double(area.top));bounds->bottom=std::max(bounds->bottom,double(area.bottom));
                        }
                    }
                }
                const auto sweep=presentation_.animationCoverage(index,pose);
                const auto sweepCenter=screen_.toPixels(sweep.center,pose.monitorId);
                const auto sweepRadius=sweep.radius*screen_.forMonitor(pose.monitorId).layoutFactor();
                if (std::isfinite(sweepRadius) && std::isfinite(sweepCenter.x) && std::isfinite(sweepCenter.y)) {
                    const BoundsRect area{sweepCenter.x-sweepRadius,sweepCenter.y-sweepRadius,sweepCenter.x+sweepRadius,sweepCenter.y+sweepRadius};
                    if (!bounds) bounds=area;
                    else {
                        bounds->left=std::min(bounds->left,area.left);bounds->right=std::max(bounds->right,area.right);
                        bounds->top=std::min(bounds->top,area.top);bounds->bottom=std::max(bounds->bottom,area.bottom);
                    }
                }
                const auto point=screen_.toPixels({pose.x,pose.y},pose.monitorId);
                if (!bounds) bounds=BoundsRect{point.x,point.y,point.x+1,point.y+1};
                else {
                    bounds->left=std::min(bounds->left,point.x);bounds->right=std::max(bounds->right,point.x+1);
                    bounds->top=std::min(bounds->top,point.y);bounds->bottom=std::max(bounds->bottom,point.y+1);
                }
                surfaces[sceneSurface(pose)]=true;
            }
            if (bounds) {
                const auto left=std::max<double>(desktop.left,bounds->left),right=std::min<double>(desktop.right,bounds->right);
                const auto top=std::max<double>(desktop.top,bounds->top),bottom=std::min<double>(desktop.bottom,bounds->bottom);
                if (left<right && top<bottom) for (unsigned surface=0;surface<surfaces.size();++surface) if (surfaces[surface]) {
                    const PixelRect area{static_cast<int>(std::floor(left)),static_cast<int>(std::floor(top)),
                        static_cast<int>(std::ceil(right)),static_cast<int>(std::ceil(bottom))};
                    auto& coverage=animationCoverage[surface];
                    if (!coverage) coverage=area;
                    else coverage=PixelRect{std::min(coverage->left,area.left),std::min(coverage->top,area.top),
                        std::max(coverage->right,area.right),std::max(coverage->bottom,area.bottom)};
                }
            }
            pos=end;
        }
        for (const auto& binding:sceneCache_.hoverCallBindings()) {
            if (binding.mode!=HoverDisplayMode::FollowHoveredObject || binding.frozenWorld || slotHighlightImage(binding)) continue;
            const auto receiver=inputHierarchy.indices.find(binding.receiver),source=inputHierarchy.indices.find(binding.source);
            if (receiver==inputHierarchy.indices.end() || source==inputHierarchy.indices.end() ||
                !presentation_.present(receiver->second) || presentation_.held(receiver->second) ||
                !presentation_.transformed(source->second) || !world->contains(binding.source) || !world->contains(binding.receiver)) continue;
            const auto& base=world->at(binding.source);
            for (const bool control:{false,true}) {
                const auto target=control?presentation_.controlTransform(source->second,base):presentation_.targetTransform(source->second,base);
                auto display=control?presentation_.controlTransform(receiver->second,world->at(binding.receiver)):
                    presentation_.targetTransform(receiver->second,world->at(binding.receiver));
                display.x=target.x;display.y=target.y;display.scale*=target.scale/base.scale;
                if (const auto bounds=sceneCache_.physicalBounds(sceneManager_.objects(),sceneManager_.graph(),binding.receiver,screen_,display)) {
                    const auto desktopBounds=screen_.desktopBounds();
                    const auto left=std::max<double>(desktopBounds.left,bounds->left),right=std::min<double>(desktopBounds.right,bounds->right);
                    const auto top=std::max<double>(desktopBounds.top,bounds->top),bottom=std::min<double>(desktopBounds.bottom,bounds->bottom);
                    if (left<right && top<bottom) {
                        const PixelRect area{static_cast<int>(std::floor(left)),static_cast<int>(std::floor(top)),
                            static_cast<int>(std::ceil(right)),static_cast<int>(std::ceil(bottom))};
                        auto& coverage=animationCoverage[sceneSurface(display)];
                        if (!coverage) coverage=area;
                        else coverage=PixelRect{std::min(coverage->left,area.left),std::min(coverage->top,area.top),
                            std::max(coverage->right,area.right),std::max(coverage->bottom,area.bottom)};
                    }
                }
            }
        }
    }
    // HWND placement and DirectComposition Commit are separate transactions.
    // Tight content bounds used to rebase every visual, then move the HWND;
    // a frame between them shifted ALL objects when a highlight/outline left.
    // Keep every layer's coordinate space fixed to the monitor, in both modes.
    // Render hosts contain only visible content. The separate selection
    // surface owns empty-space marquee input and excludes system appbars.
    const auto appbarExclusions=editorAppbarExclusions();
    for (unsigned index=0;index<DesktopSurfaceSystem::hostCount;++index) {
        layerBounds[index]=(restrictedPlayback?displayedItems[index].empty():placements[index].empty()) &&
            !(particleSystem_.active() && particleSystem_.surface()==index)?std::nullopt:std::optional(screen_.desktopBounds());
        if (layerBounds[index]) {
            if (!ensureHost(index)) {
                if (desktopSurface(index)) continue; // Suspend Desktop bands while Explorer recovers.
                return false;
            }
        }
        const auto window=desktopSurfaces_.hostWindow(index);
        if (window && layerBounds[index]) {
            windowPlacements[index]=desktopSurfacePlacement(window,screen_.desktopBounds());
            if (!windowPlacements[index]) {
                if (desktopSurface(index)) { queueDesktopRefresh(); continue; }
                return false;
            }
            const auto& placement=*windowPlacements[index];
            layers.push_back({window,displayedItems[index],screen_.desktopBounds(),placement.scaleX,placement.scaleY});
        }
    }
    // The old Desktop host can still have an exact alpha region. Widen it
    // before submitting hover geometry, including zero-duration transitions.
    std::optional<DesktopSurfaceSystem::PaintExpansion> paintExpansion;
    if (renderer_ && !restrictedPlayback && watchHoverStart && presentation_.changes().transform) {
        paintExpansion.emplace(desktopSurfaces_);
        std::vector<bool> changedPaint(sceneManager_.objects().size());
        for (const auto index:presentation_.changedIndices()) changedPaint[index]=true;
        for (unsigned surface=0;surface<windowPlacements.size();++surface) {
            if (!desktopSurface(surface) || !windowPlacements[surface]) continue;
            auto coverage=animationCoverage[surface];
            const auto include=[&](PixelRect paint) {
                if (!coverage) coverage=paint;
                else coverage=PixelRect{std::min(coverage->left,paint.left),std::min(coverage->top,paint.top),
                    std::max(coverage->right,paint.right),std::max(coverage->bottom,paint.bottom)};
            };
            for (const auto& item:items[surface]) {
                const auto found=inputHierarchy.indices.find(item.id);
                if (found==inputHierarchy.indices.end() || !changedPaint[found->second]) continue;
                include(item.geometry.window);
                if (const auto paint=imagePixelPaintBounds(item,*layerBounds[surface],screen_.dpi)) include(*paint);
            }
            if (coverage && !paintExpansion->expand(surface,*windowPlacements[surface],*coverage)) return false;
        }
    }
    imageRegions_.collect(workspaceEpoch_,detailScene);
    if (renderer_) {
        bool submitted=false;
        const bool keepRasters=!desktopPlayback_.stopping() && stateReady_ && !restoring_ && !closing_ &&
            !editingMode() && !sceneHistory_.hasPreview();
        const bool keepDetailRasters=!desktopPlayback_.stopping() && stateReady_ && !restoring_ && !closing_ && !loading_ && !uiFrozen_ &&
            sceneHistory_.acceptedGeneration()==workspaceGeneration_ && !sceneHistory_.hasPreview() &&
            !sceneResizeGesture_ && !items_.dragActive() && !input_.actualDrag() &&
            !rotationFrame.layout && !resizeFrame.layout && !stylePreview && !countPreview && !imageVisualRefresh;
        renderer_->setSceneRasterContext(
            keepRasters?std::optional(std::pair{workspaceEpoch_,workspaceGeneration_}):std::nullopt,detailScope,
            keepDetailRasters?std::optional(RenderingSystem::DetailRasterReuseContext{
                workspaceEpoch_,workspaceGeneration_,editingMode()}):std::nullopt,detailSceneTransition);
        const auto result=renderer_->drawLayers(layers,screen_.dpi,paintExpansion?&submitted:nullptr,desktopPlayback_.stopping());
        // A registry failure can follow a successful Commit. Keep that paint until the next exact region.
        if (submitted) paintExpansion->commit();
        if (FAILED(result)) return false;
        recordObjectEditorComposedPreview(items,objectEditorPreviewRaster.get());
        if (objectLibrarySavePrompt_ && objectLibrarySavePrompt_->previewPending) recordObjectLibraryPreview(items);
    }
    rendering_=true;
    struct Finish { bool& value; ~Finish() { value=false; } } finish{rendering_};
    for (unsigned index=0;index<DesktopSurfaceSystem::hostCount;++index) {
        if (!desktopSurfaces_.hostWindow(index)) continue;
        if (!layerBounds[index]) {
            desktopSurfaces_.hideHost(index); continue;
        }
        if (!windowPlacements[index]) continue;
        const auto bounds=*layerBounds[index];
        const auto& placement=*windowPlacements[index];
        std::vector<PixelRect> staticRegions,changingRegions;
        const auto appendPaint=[&](const RenderItem& item,std::vector<PixelRect>& regions) {
            const auto rect=item.rectMask && renderer_?
                renderer_->rectOutlinePaint(desktopSurfaces_.hostWindow(index),item.id,item.part,item.viewport):std::nullopt;
            const auto first=regions.size();
            imageRegions_.append(item,bounds,screen_.dpi,regions,rect?&*rect:nullptr);
            if (!item.viewportClip) return;
            const auto& clip=*item.viewportClip;
            const PixelRect local{clip.left-bounds.left,clip.top-bounds.top,clip.right-bounds.left,clip.bottom-bounds.top};
            auto write=first;
            for (auto at=first;at<regions.size();++at)
                if (const auto paint=playbackIntersection(regions[at],local)) regions[write++]=*paint;
            regions.resize(write);
        };
        if (restrictedPlayback || (desktopSurface(index) && !editingMode())) {
            for (const auto& item:displayedItems[index])
                appendPaint(item,!item.frozenViewport && item.image && item.image->animated()?changingRegions:staticRegions);
        } else {
            // Rect admission reserves the outside ring's window, while only its
            // finished BorderOnly ink enters the render HRGN. Input is separate.
            std::map<std::array<int,4>,std::size_t> rectPlacements;
            for (const auto& item:items[index]) if(item.rectMask) {
                const auto& r=item.geometry.window;++rectPlacements[{r.left,r.top,r.right,r.bottom}];
            }
            for (const auto& g:placements[index]) {
                const auto& r=g.window;const auto found=rectPlacements.find({r.left,r.top,r.right,r.bottom});
                if(found!=rectPlacements.end() && found->second){--found->second;continue;}
                staticRegions.push_back({r.left-bounds.left,r.top-bounds.top,r.right-bounds.left,r.bottom-bounds.top});
            }
            for (const auto& item:items[index]) if(item.rectMask) appendPaint(item,staticRegions);
            // A canonical image can paint a boundary pixel beyond the original
            // fractional geometry after final origin/float-scale alignment.
            for (const auto& item:items[index]) if (const auto paint=imagePixelPaintBounds(item,bounds,screen_.dpi))
                staticRegions.push_back({paint->left-bounds.left,paint->top-bounds.top,paint->right-bounds.left,paint->bottom-bounds.top});
        }
        if (particleSystem_.active() && particleSystem_.surface()==index) {
            const auto& area=particleSystem_.bounds();
            staticRegions.push_back({area.left-bounds.left,area.top-bounds.top,area.right-bounds.left,area.bottom-bounds.top});
        }
        if (animationCoverage[index]) {
            const auto& area=*animationCoverage[index];
            const PixelRect localCoverage{area.left-bounds.left,area.top-bounds.top,
                area.right-bounds.left,area.bottom-bounds.top};
            // Paint inside the animation hull already belongs to this region.
            // Keep its changing sample bounds from invalidating the static union.
            const auto covered=[&](const PixelRect& paint) {
                return localCoverage.left<=paint.left && localCoverage.top<=paint.top &&
                    paint.right<=localCoverage.right && paint.bottom<=localCoverage.bottom;
            };
            std::erase_if(staticRegions,covered);
            std::erase_if(changingRegions,covered);
            staticRegions.push_back(localCoverage);
            desktopSurfaces_.addInputRegion(index,area);
        }
        if (!desktopSurfaces_.displayHost(index,bounds,placement,screen_.dpi,
            std::move(staticRegions),std::move(changingRegions),appbarExclusions,
            index==desktopFrontSurface?&desktopParent_:nullptr)) return false;
    }
    if (!registerPresentationVisuals()) return false;
    SceneLayoutSystem::ImageInputRasters inputRasters;
    for (const auto& layer:displayedItems) for (const auto& item:layer) {
        if (item.frozenViewport) continue;
        if (!item.image || (item.part!=0 && item.part!=linkedSlotAliasPart)) continue;
        if (const auto source=item.imageSource.lock();source && source!=item.image)
            inputRasters.insert_or_assign({item.id,item.part==linkedSlotAliasPart},
                std::pair<const DecodedImage*,std::weak_ptr<const DecodedImage>>{source.get(),item.image});
    }
    sceneCache_.setImageInputRasters(std::move(inputRasters));
    imageDisplayCache_.commit();
    if (desktopPlayback_.stopping()) imageDisplayCache_.discardInactiveVariants();
    requestDisplayRaster();
    presentationFrames_.capture(workspaceSceneId_,sceneManager_.objects(),inputHierarchy,presentation_,items,
        [&](std::size_t owner,unsigned part) {
            for (const auto index:presentationOwnedVisuals_[owner]) {
                const auto& binding=presentationVisualBindings_[index];
                if (binding.part==part) return presentationExternalOpacity(binding);
            }
            return 1.0f;
        });
    presentation_.clearChanges();
    clock_.endPresentation(desktopPlayback_.stopping());
    if (desktopPlayback_.anyRunning(screen_) &&
        (!runtimeFrameOnly || (effects.particles && particleSystem_.maintenanceDirty()))) synchronizeParticleImages();
    synchronizeSelectionInput();
    synchronizePlaybackDriver(hoverStartedAt);
    // A rejected detail presentation keeps the previous activation and its audio owners.
    if (detailSceneTransition && !audioBindings_.empty()) reconcileAudioBindings(world.get());
    return true;
}
void Probe::synchronizeSelection(SceneSync mode,PresentationStart hoverStartedAt) {
    synchronizeScene(mode,{},hoverStartedAt);
    refreshObjectEditor();
}
bool Probe::projectTreeSelectionVisible() const {
#if WALLPAPER_HUD_STUDIO
    return studioValidationLive() && !editMode_ && settingsTab_==0 && showProjectTreeSelection_ && !projectStatus_.selectedObjectIds().empty();
#else
    return false;
#endif
}
const std::set<ObjectId>& Probe::editorSelectionIds() const {
#if WALLPAPER_HUD_STUDIO
    if (projectTreeSelectionVisible()) return projectStatus_.selectedObjectIds();
#endif
    return selectionManager_.ids();
}
bool Probe::selectionUiVisible() const {
    return desktopSurfaces_.selectionWindow() && (editingMode() || input_.contextMenuOpen() || projectTreeSelectionVisible()) && !closing_ && !restoring_ && !isolationEnabled_ &&
        IsWindowEnabled(controls_) && (editMode_ || input_.contextMenuOpen() || IsWindowVisible(controls_)) && smokeImage_.empty();
}
bool Probe::canTrackEditorHover() const {
    return editingMode() && !sceneResizeGesture_ && !input_.dragActive() && !input_.clickActive() && !selectionManager_.marqueeActive() &&
        !leftPointerSelection_.publicGroupGap && !input_.contextMenuOpen() && !uiFrozen_ && !closeRequested_ && selectionUiVisible();
}
Probe::EditorHoverTarget Probe::editorHoverAt(Point point) const {
    if (hitSceneResizeHandle(point)) return {};
    InputSystem::PresentedHit surface;
    const auto hit=hitEditInput(point,surface);
    if (!hit) return {emptyPublicGroupGapAt(point)};
    const auto& objects=sceneManager_.objects();
    const auto id=objects[*hit].id;
    EditorHoverTarget target;
    if (!objects[surface.physical].object.blockEditInput) {
        const auto& graph=sceneManager_.graph();
        const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
        const auto physical=objects[surface.physical].id;
        const auto slot=activeItemSlot(objects,graph,hierarchy.indices,physical);
        const auto cell=slot?hierarchy.indices.at(*slot):surface.physical;
        const auto& cellObject=objects[cell];
        // A directly selectable Item can supply the hit while its Slot owns
        // the edit hover outline. Linked aliases already hit the displayed Slot.
        if (slot && id==physical && !cellObject.object.blockEditInput && editExposed(*slot))
            target.outline=*slot;
    }
    if (!target.outline && editExposed(id)) target.outline=id;
    return target;
}
void Probe::setEditorHover(EditorHoverTarget target) {
    if (editorHover_==target) return;
    editorHover_=target;
    synchronizeSelection();
}
void Probe::updateEditorHover(Point point) {
    if (!editingMode()) return;
    input_.setHoverPoint(point);
    setEditorHover(canTrackEditorHover()?editorHoverAt(point):EditorHoverTarget{});
}
void Probe::suspendEditorHover() {
    const bool hadOutline=editorHover_.outline.has_value();
    editorHover_={};
    if (hadOutline && stateReady_ && !closing_ && !restoring_) synchronizeSelection();
}
std::vector<PixelRect> Probe::editorAppbarExclusions() const {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) return {};
#endif
    if (!appbarHolesDirty_) return appbarHoles_;
    std::vector<PixelRect> holes{screen_.desktopBounds()};
    for (const auto& monitor:screen_.monitors) {
        std::vector<PixelRect> next;
        for (const auto& r:holes) {
            const PixelRect cut{std::max(r.left,monitor.pixels.left),std::max(r.top,monitor.pixels.top),
                std::min(r.right,monitor.pixels.right),std::min(r.bottom,monitor.pixels.bottom)};
            if (cut.width()<=0 || cut.height()<=0) { next.push_back(r); continue; }
            for (auto part:std::array<PixelRect,4>{{{r.left,r.top,r.right,cut.top},{r.left,cut.bottom,r.right,r.bottom},
                {r.left,cut.top,cut.left,cut.bottom},{cut.right,cut.top,r.right,cut.bottom}}})
                if (part.width()>0 && part.height()>0) next.push_back(part);
        }
        holes=std::move(next);
    }
    for (const auto& monitor:screen_.monitors) {
        const auto& r=monitor.pixels; const auto& area=monitor.workArea;
        for (const auto& part:std::array<PixelRect,4>{{{r.left,r.top,r.right,area.top},{r.left,area.bottom,r.right,r.bottom},
            {r.left,area.top,area.left,area.bottom},{area.right,area.top,r.right,area.bottom}}})
            if (part.width()>0 && part.height()>0) holes.push_back(part);
        const RECT bounds{r.left,r.top,r.right,r.bottom};
        if (const auto window=autoHideDesktopAppbar(bounds)) {
            RECT bar{},visible{};
            if (IsWindowVisible(window) && GetWindowRect(window,&bar) && IntersectRect(&visible,&bounds,&bar))
                holes.push_back({visible.left,visible.top,visible.right,visible.bottom});
        }
    }
    appbarHoles_=std::move(holes); appbarHolesDirty_=false;
    return appbarHoles_;
}

void Probe::queueSelectionRefresh(bool refreshAppbars) {
    if (closing_ || !controls_) return;
    // Drain one request for the latest selection and input state.
    selectionRefreshAppbars_|=refreshAppbars;
    if (!selectionRefreshQueued_)
        selectionRefreshQueued_=PostMessageW(controls_,selectionRefresh,0,0)!=FALSE;
}

void Probe::synchronizeSelectionInput(bool lookupDesktopIcons) {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) return;
#endif
    ScopedDesktopDpiContext sceneDpi(controls_);
    const auto bannerInput=editModeOverlay_.inputBounds();
    auto windowExclusions=editorAppbarExclusions();
    const std::array windows{controls_,settingsWindow_?settingsWindow_->handle():nullptr,
        objectEditorWindow_?objectEditorWindow_->handle():nullptr};
    appendVisibleWindowInputExclusions(windowExclusions,windows);
    if (bannerInput) windowExclusions.push_back(*bannerInput);
    if (desktopPlayback_.restricted()) for (const auto& monitor:screen_.monitors)
        if (desktopPlayback_.mode(monitor.id)!=FullscreenPlayback::Continue) windowExclusions.push_back(monitor.pixels);
    // DComp render windows keep every visible pixel but pass all mouse input
    // through the documented layered+transparent style. Owned input proxies
    // retain the same Normal/Topmost ordering with only enabled object regions.
    for (unsigned index=0;index<layerInputs_.size();++index) {
        auto input=desktopSurfaces_.layerInputWindow(index); auto& overlay=layerInputs_[index];
        const auto display=desktopSurfaces_.hostWindow(index+1);
        if (closing_ || restoring_ || !desktopPlayback_.anyRunning(screen_) || !IsWindowEnabled(controls_) || !smokeImage_.empty() ||
            desktopSurfaces_.inputRegions(index+1).empty()) {
            overlay.hide(input); continue;
        }
        if (!IsWindow(input)) {
            const auto style=WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_NOACTIVATE|(index?WS_EX_TOPMOST:0);
            input=CreateWindowExW(style,index?topmostInputClass:normalInputClass,index?L"DMeloper's Wallpaper HUD · Topmost input":L"DMeloper's Wallpaper HUD · Normal input",
                WS_POPUP,0,0,1,1,IsWindow(display)?display:controls_,nullptr,instance_,this);
            if (!input) continue;
            desktopSurfaces_.setLayerInputWindow(index,input);
        }
        overlay.update(input,screen_.desktopBounds(),windowExclusions,desktopSurfaces_.inputRegions(index+1),false);
    }
    if (!desktopSurfaces_.selectionWindow()) return;
    const bool editorInput=editingMode() && selectionUiVisible();
    if ((editingMode() && !editorInput) || closing_ || restoring_ || !desktopPlayback_.anyRunning(screen_) || isolationEnabled_ ||
        !IsWindowEnabled(controls_) || !smokeImage_.empty()) {
        selectionOverlay_.hide(desktopSurfaces_.selectionWindow()); return;
    }
    if (!IsWindow(desktopParent_.window) || !IsWindow(desktopParent_.frontWindow)) {
        selectionOverlay_.hide(desktopSurfaces_.selectionWindow()); return;
    }
    if (lookupDesktopIcons && !editingMode() && desktopIconsDirty_ && !desktopIconLookupPending_ && !desktopIconRetryQueued_) {
        bool hasInputRegions=pendingDesktopMenuRetarget_.has_value();
        for (unsigned surface=0;surface<DesktopSurfaceSystem::hostCount;++surface) {
            if (!desktopSurfaces_.inputRegions(surface).empty()) { hasInputRegions=true; break; }
        }
        if (hasInputRegions) {
            desktopIconsDirty_=false;
            try {
                if (!desktopIconLookup_) desktopIconLookup_=std::make_unique<DesktopIconLookup>(controls_,desktopIconsReady);
                desktopIconLookupPending_=desktopIconLookup_->submit(desktopParent_,desktopIconRevision_);
            } catch (...) {}
            if (!desktopIconLookupPending_) retryDesktopIcons();
        }
    }
    auto exclusions=windowExclusions;
    if (slotHoverCoverage_ && !desktopSurface(slotHoverCoverage_->first))
        exclusions.push_back(slotHoverCoverage_->second);
    // Edit mode uses the full desktop proxy minus global exclusion holes.
    // Only normal mode needs object rectangles to exclude separate surfaces.
    if (const auto world=editorInput?nullptr:worldTransforms()) {
        const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
        for (auto index:sceneCache_.renderOrder(sceneManager_.objects(),sceneManager_.graph(),screen_)) {
            if (!sceneCache_.hoverDirectInputVisible(sceneManager_.objects()[index].id) ||
                !presentation_.inputEnabled(index) ||
                !presentation_.present(index) || presentation_.opacity(index)<=0) continue;
            const bool enabled=InputSystem::captureAllowed(InputSystem::surfaceHit(index,hierarchy),sceneManager_.objects(),sceneManager_.graph(),sceneCache_,presentation_,
                nullptr,InputSystem::AcceptPresentedHit{},nullptr);
            if (world->at(sceneManager_.objects()[index].id).position!=ObjectPosition::Desktop && enabled)
                if (const auto g=sceneCache_.inputGeometry(index,sceneManager_.objects()[index],presentation_.inputTransform(index,world->at(sceneManager_.objects()[index].id)),screen_))
                    exclusions.push_back(g->window);
        }
    }
    const std::span<const PixelRect> back=!editorInput && desktopIconsReadable_?
        std::span<const PixelRect>(desktopSurfaces_.inputRegions(0)):std::span<const PixelRect>{};
    const std::span<const PixelRect> front=!editorInput?
        std::span<const PixelRect>(desktopSurfaces_.inputRegions(desktopFrontSurface)):std::span<const PixelRect>{};
    selectionOverlay_.update(desktopSurfaces_.selectionWindow(),screen_.desktopBounds(),exclusions,back,editorInput,{},front,
        editorInput?std::span<const PixelRect>{}:std::span<const PixelRect>(desktopIconHoles_));
}
void Probe::changeSelection(std::set<ObjectId> ids,std::optional<ObjectId> primary,bool allowSlots,bool refreshUi,
    bool exactHierarchyPick,MultiSelectionIds multiIds,SelectionSource source) {
    objectEditorContextMenuSelection_=source==SelectionSource::ContextMenu;
    objectEditorInspectedId_.reset();
    const auto previous=selectionManager_.primaryIndex()<sceneManager_.objects().size()?sceneManager_.objects()[selectionManager_.primaryIndex()].id:UINT64_MAX;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    const auto managedOrMissing=[&](ObjectId id) {
        const auto found=hierarchy.indices.find(id);
        return found==hierarchy.indices.end();
    };
    std::erase_if(ids,managedOrMissing);
    if (primary && managedOrMissing(*primary)) primary.reset();
    // Reapplying one current ID for UI/receipt refresh is not another pick.
    // Exact pointer and restore callers also retain an Item's literal ID.
    const bool exact=multiIds!=MultiSelectionIds::Normalize || (editingMode() && ids.size()==1 &&
        (exactHierarchyPick || (allowSlots && ids==selectionManager_.ids())));
    const auto& explicitSelection=selectionManager_.explicitInstance();
    const bool literal=explicitSelection && explicitSelection->sceneId==workspaceSceneId_ &&
        explicitSelection->epoch==workspaceEpoch_ && explicitSelection->ids==ids;
    if (!literal) selectionManager_.clearExplicitInstance();
    if (editMode_) {
        const auto editOwner=[&](ObjectId id) {return multiIds==MultiSelectionIds::ExactExposed?id:editSelectionOwner(id);};
        std::set<ObjectId> exposed;
        for (const auto id:ids) {
            const auto owner=editOwner(id);
            if (editExposed(owner)) exposed.insert(owner);
        }
        if (primary) primary=editOwner(*primary);
        if (primary && !exposed.contains(*primary)) primary.reset();
        selectionManager_.setIds(std::move(exposed));
    } else {
        selectionManager_.setIds(literal || exact?std::move(ids):normalizeSlotSelection(sceneManager_.objects(),sceneManager_.graph(),ids));
        if (!literal && !exact && primary) primary=interactionOwner(sceneManager_.objects(),sceneManager_.graph(),*primary);
        if (!literal && !exact && primary && !allowSlots) if (const auto group=slotGroupOf(sceneManager_.objects(),sceneManager_.graph(),*primary)) primary=*group;
    }
    selectionManager_.setPrimaryIndex(noSelection);
    for (auto id:selectionManager_.ids()) selectionManager_.setPrimaryIndex(std::min(selectionManager_.primaryIndex(),hierarchy.indices.at(id)));
    if (primary && selectionManager_.ids().contains(*primary)) selectionManager_.setPrimaryIndex(hierarchy.indices.at(*primary));
    if (slotItemMoveMode_ && (selectionManager_.ids().size()!=1 ||
        !selectionManager_.ids().contains(slotItemMoveMode_->displayedSlot))) clearSlotItemMoveMode();
    if (sceneResizeGesture_ && sceneResizeGesture_->controls.selection!=selectionManager_.ids()) cancelDrag(false);
    if (input_.actualDrag() && !items_.dragActive() && objectEditorIds_!=selectionManager_.ids())
        endCanvasTransformPreview();
    if (editModeSelectionAfterBindings_ && !isDeferredEditModeSelectionCurrent())
        editModeSelectionAfterBindings_.reset();
    const auto loadTarget=loadingObject_?hierarchy.indices.find(*loadingObject_):hierarchy.indices.end();
    const bool sharedImageLoad=loadTarget!=hierarchy.indices.end() &&
        (sceneManager_.objects()[loadTarget->second].hoverDisplay() || sceneCache_.managedTooltipTarget(loadTarget->first));
    if (!restoring_ && loading_ && !sharedImageLoad && (selectionManager_.primaryIndex()>=sceneManager_.objects().size() || selected().id!=previous)) {
        ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_=false;
    }
    if (refreshUi) { selectionInformation(); fields(); actionFields(); synchronizeSelection(); }
    if (refreshUi && !restoring_ && !editMode_) updateSettings();
}
void Probe::selectInstance(const std::string& instanceId,const FieldTarget& target) {
#if WALLPAPER_HUD_STUDIO
    const auto fail=[&](const wchar_t* message) {status(message);hudPackQuickPanel_.setInstanceSelectionResult(instanceId,target,message,false);};
    if (!packWorkspace() || target.sceneId!=workspaceSceneId_ || target.epoch!=workspaceEpoch_ ||
        target.generation!=workspaceGeneration_ || target.objectId) {fail(L"대상 프리셋 장면이 변경되었습니다.");return;}
    if (!stateReady_ || closing_ || restoring_ || loading_ || libraryBusy_ || closeRequested_ || isolationEnabled_ ||
        uiFrozen_ || sceneHistory_.traversalPending() || input_.dragActive() || items_.dragActive()) {
        fail(L"진행 중인 작업이 끝난 뒤 인스턴스를 선택하세요.");return;
    }
    try {
        auto ids=instanceSelectionIds(workspaceLibraryMetadata_,sceneManager_.objects(),instanceId);
        selectionManager_.setExplicitInstance({instanceId,workspaceSceneId_,workspaceEpoch_,ids});
        std::optional<ObjectId> primary;
        for (const auto& object:sceneManager_.objects()) if (ids.contains(object.id)) {primary=object.id;break;}
        changeSelection(std::move(ids),primary,true);
        followSceneSelection();
        const auto message=L"인스턴스 전체 객체 "+std::to_wstring(selectionManager_.ids().size())+L"개를 선택했습니다.";
        status(message);hudPackQuickPanel_.setInstanceSelectionResult(instanceId,target,message,true);
    } catch (...) {fail(L"인스턴스 소속이 누락되거나 충돌하여 전체 선택하지 않았습니다.");}
#else
    (void)instanceId;(void)target;
#endif
}
void Probe::refreshInstanceSelection() {
    const auto explicitSelection=selectionManager_.explicitInstance();
    if (!explicitSelection) return;
    if (explicitSelection->sceneId!=workspaceSceneId_ || explicitSelection->epoch!=workspaceEpoch_) {
        selectionManager_.clearSelection(noSelection);return;
    }
    try {
        auto ids=instanceSelectionIds(workspaceLibraryMetadata_,sceneManager_.objects(),explicitSelection->instanceId);
        const auto primary=hasSelection() && ids.contains(selected().id)?std::optional(selected().id):std::optional(*ids.begin());
        selectionManager_.setExplicitInstance({explicitSelection->instanceId,workspaceSceneId_,workspaceEpoch_,ids});
        changeSelection(std::move(ids),primary,true,false);
    } catch (...) {selectionManager_.clearSelection(noSelection);}
}
bool Probe::instanceMoveAllowed() const {
    if (!selectionManager_.explicitInstance()) return true;
    try {
        instanceTransformRoots(sceneManager_.graph(),selectionManager_.explicitInstance()->ids,[this](ObjectId id){return canMoveObject(id);});
        return true;
    } catch (...) {return false;}
}
void Probe::beginMarquee(Point point,bool add,bool preview) {
    selectionManager_.setMarqueeOriginal(add?selectionManager_.ids():std::set<ObjectId>{});
    if (preview) {
        selectionManager_.setMarqueePreview(selectionManager_.marqueeOriginal());
    } else {
#if WALLPAPER_HUD_STUDIO
        showProjectTreeSelection_=false;
#endif
        selectionManager_.setMarqueePrevious(selectionManager_.ids());
        changeSelection(selectionManager_.marqueeOriginal(),{},false,false);
    }
    selectionManager_.setMarqueeStart(point);
    selectionManager_.setMarqueeActive(true);
    suspendEditorHover();
}

void Probe::selectMarquee(Point point) {
    selectionManager_.setMarqueeRect(PixelRect{static_cast<int>(std::min(selectionManager_.marqueeStart().x,point.x)),static_cast<int>(std::min(selectionManager_.marqueeStart().y,point.y)),
        static_cast<int>(std::max(selectionManager_.marqueeStart().x,point.x)),static_cast<int>(std::max(selectionManager_.marqueeStart().y,point.y))});
    const auto world=worldTransforms(); if (!world) return;
    auto ids=marqueeSelection(*selectionManager_.marqueeRect(),*world);
    if (!ids) return;
    if (selectionManager_.marqueePreview()) {
        selectionManager_.setMarqueePreview(std::move(*ids));
        synchronizeScene();
    } else {
        // Paint live selection without rebuilding the inspector on every move.
        if (*ids!=selectionManager_.ids()) changeSelection(std::move(*ids),{},true,false,false,MultiSelectionIds::Exact);
        synchronizeSelection();
    }
}
bool Probe::canMoveObject(ObjectId id) const {
    if (editMode_) {
        if (!editExposed(id)) return false;
        if (const auto group=editGroupForObject(id)) return editGroupSnapshot()->editModeEdits().groups.at(*group).dragEnabled;
    }
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    const auto found=indices.find(id);
    if (found==indices.end()) return false;
    return objectDragAllowed(objects,graph,indices,id);
}

void Probe::applyPendingDragSelection() {
    if (!pendingDragSelection_) return;
    const auto id=*pendingDragSelection_;pendingDragSelection_.reset();
    auto ids=selectionManager_.ids();
    const auto& groupClick=leftPointerSelection_.editGroupClick;
    if (leftPointerSelection_.clearSelectionOnClick || (groupClick && groupClick->pressedMember) || !ids.contains(id)) ids={id};
    const bool memberOfMovingGroup=dragInputOwner_ && *dragInputOwner_!=id;
    if (editMode_ && !memberOfMovingGroup) ids=expandEditGroupSelection(ids);
    changeSelection(std::move(ids),id,true,false,exactPointerGesture(),
        memberOfMovingGroup?MultiSelectionIds::ExactExposed:MultiSelectionIds::Normalize);
    dragSelectionChanged_=true;
}

bool Probe::beginSelectedObjectsDrag(ObjectId anchor,Point point,int width,int height,
    const std::set<ObjectId>& selection,bool retainSelection) {
    if (!instanceMoveAllowed()) {
        status(L"이동 잠금 또는 외부 연결 때문에 인스턴스 전체를 이동할 수 없습니다.");
        return false;
    }
    if (!canMoveObject(anchor)) return false;
    const bool useCurrentSelection=retainSelection || (!leftPointerSelection_.clearSelectionOnClick && selection.contains(anchor));
    auto moving=useCurrentSelection?selection:std::set<ObjectId>{anchor};
    moving.insert(anchor);
    std::set<edit_mode::EditGroupId> unavailable;
    if (editMode_) {
        if (useCurrentSelection && moving.size()>1) {
            // Preserve the selected members for editing and move their owners.
            PublicObjectGroupCellCache cellCache;
            std::set<ObjectId> owners;
            for (const auto id:moving) owners.insert(editSelectionDragOwner(id,cellCache));
            moving=std::move(owners);
        }
        moving=expandEditGroupSelection(moving);
        for (const auto id:moving) if (!canMoveObject(id))
            if (const auto group=editGroupForObject(id)) unavailable.insert(*group);
        if (const auto group=editGroupForObject(anchor);group && unavailable.contains(*group)) return false;
    }
    std::erase_if(moving,[&](ObjectId id) {
        const auto group=editGroupForObject(id);
        return !canMoveObject(id) || (group && unavailable.contains(*group));
    });
    const auto& graph=sceneManager_.graph();
    const auto world=worldTransforms(true);
    if (!world || !world->contains(anchor)) return false;
    TransformMap startWorld{{anchor,world->at(anchor)}},startLocal;
    for (const auto id:moving) {
        bool inherited=false;
        for (auto parent=graph.parent(id);parent;parent=graph.parent(*parent))
            if (moving.contains(*parent)) {inherited=true;break;}
        if (inherited) continue;
        const auto* object=sceneManager_.find(id);
        if (!object || !world->contains(id)) return false;
        startWorld.emplace(id,world->at(id));
        startLocal.emplace(id,object->object);
    }
    if (startLocal.empty()) return false;
    resetDragSnapCandidates();
    input_.beginAuthorizedDrag(world->at(anchor),point,screen_,width,height,!graph.parent(anchor));
    groupDragWorld_=std::move(startWorld);
    groupDragLocal_=std::move(startLocal);
    if (!retainSelection) pendingDragSelection_=anchor;
    dragInputOwner_=anchor;
    return true;
}

std::wstring_view Probe::dragSnapMonitor(std::wstring_view fallback) const {
    if (dragSnapPointer_)
        if (const auto* monitor=screen_.monitorAt(*dragSnapPointer_)) return monitor->id;
    return fallback;
}

void Probe::resetDragSnapCandidates() noexcept {
    if (!dragSnapScope_) return;
    dragSnapScope_.reset();
    sceneCache_.stopWatchingDragSnapDisplay();
}

const DragSnapCandidates* Probe::dragSnapCandidatesFor(ObjectId id,const Screen& viewport) {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    if (!dragSnapScope_ || dragSnapScope_->owner!=id || dragSnapScope_->graphRevision!=graph.revision() ||
        dragSnapScope_->epoch!=workspaceEpoch_) {
        std::vector<ObjectId> roots;
        if (!items_.dragActive()) {
            roots.reserve(groupDragLocal_.size());
            for (const auto& [root,_]:groupDragLocal_) roots.push_back(root);
        }
        if (roots.empty()) roots.push_back(id);
        const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
        sceneCache_.watchDragSnapDisplay(dragSnapMovingHierarchy(objects,hierarchy,roots));
        dragSnapScope_=DragSnapScope{id,graph.revision(),workspaceEpoch_};
    }
    const auto world=worldTransforms();
    if (!world) return nullptr;
    const auto slots=sceneCache_.slotPresentation(objects,graph);
    const auto detail=activeDetailSceneId();
    const DragSnapCandidateKey key{sceneCache_.dragSnapDisplayRevision(),sceneCache_.slotPresentationRevision(),detail,viewport};
    return &dragSnapScope_->candidates.get(key,[&] {
        return sceneDragSnapCandidates(objects,graph,sceneCache_,*world,*slots,screen_,viewport,detail,
            sceneCache_.dragSnapMovingObjects());
    });
}

DragSnapResult Probe::evaluateObjectDragSnap(BoundsRect moving,ObjectId id,const Screen& viewport,DragSnapMode mode) {
    const auto* candidates=mode==DragSnapMode::Align?dragSnapCandidatesFor(id,viewport):nullptr;
    if (!candidates) return evaluateDragSnap(moving,viewport,mode);
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    return evaluateDragSnap(moving,viewport,mode,candidates,[&](ObjectId surface,ObjectId source) {
        return dragSnapCandidatePresented(hierarchy,surface,source,[&](std::size_t index,bool aliasSource) {
            return presentation_.present(index) && !presentation_.held(index) &&
                (aliasSource?presentation_.localOpacity(index):presentation_.opacity(index))>0;
        });
    });
}

namespace {
Object dragLocalTranslation(Object local,Object displayed,const Object* parent) {
    if (parent) displayed=relativeTransform(std::move(displayed),*parent);
    else local.monitorId=std::move(displayed.monitorId);
    local.x=displayed.x;
    local.y=displayed.y;
    return local;
}
}

Object Probe::snapObjectDrag(ObjectId id,Object value,DragSnapMode mode) {
    dragSnapGuides_={};
    if (mode==DragSnapMode::None) return value;
    const auto poseViewport=screen_.forMonitor(value.monitorId);
    const auto boundsAt=[&](const Object& pose) {
        const auto bounds=sceneCache_.physicalBounds(sceneManager_.objects(),sceneManager_.graph(),id,screen_,pose);
        if (bounds) return *bounds;
        const auto point=poseViewport.toPixels({pose.x,pose.y});
        return BoundsRect{point.x,point.y,point.x,point.y};
    };
    const auto guideMonitor=std::wstring(dragSnapMonitor(value.monitorId));
    const auto viewport=screen_.forMonitor(guideMonitor);
    auto snap=evaluateObjectDragSnap(boundsAt(value),id,viewport,mode);
    value.x+=snap.offset.x/poseViewport.layoutFactor(); value.y-=snap.offset.y/poseViewport.layoutFactor();
    if (!snap.x && !snap.y) return value;
    retainDragSnapGuides(snap,dragSnapCentre(boundsAt(value)));
    if (!snap.x && !snap.y) return value;
    const auto* object=sceneManager_.find(id);
    if (!object) return value;
    const auto parent=sceneManager_.graph().parent(id);
    const auto world=parent?worldTransforms():nullptr;
    if (parent && (!world || !world->contains(*parent))) return value;
    const auto* attachment=parent?&world->at(*parent):nullptr;
    auto local=dragLocalTranslation(object->object,value,attachment);
    normalizeObjectTransform(local);
    const auto actualBounds=boundsAt(attachment?composeTransform(*attachment,local):local);
    const auto actual=constrainDragSnap(std::move(snap),dragSnapCentre(actualBounds),viewport.factor()/2+0.00001,actualBounds);
    dragSnapGuides_={id,value.position,guideMonitor,actual.x,actual.y,value.behindDesktopIcons};
    return value;
}

namespace {

struct DragSlotPositionChange {
    ObjectId slot;
    SlotItemSizeLink previous,next;
};

bool planDragSlotPositionChange(const SceneManager& scene,ObjectId id,const Object& previous,const Object& next,
    std::optional<DragSlotPositionChange>& change) {
    if (next.x==previous.x && next.y==previous.y) return true;
    const auto& graph=scene.graph();
    const auto parent=graph.parent(id);
    if (!parent) return true;
    const auto* link=activeSlotItemSizeBinding(graph,*parent,[&](ObjectId target) { return scene.find(target); });
    if (!link || link->itemId!=id) return true;
    auto updated=*link;
    if (!rebaseEditedSlotItemPosition(updated,scene.find(*parent)->object,previous,next)) return false;
    if (updated!=*link) change.emplace(DragSlotPositionChange{*parent,*link,std::move(updated)});
    return true;
}
}

bool Probe::objectEditorMovePreviewCurrent() const {
    return editMode_ && stateReady_ && stateWritable_ && !closing_ && !closeRequested_ && !restoring_ && !loading_ &&
        !uiFrozen_ && !isolationEnabled_ && !sceneInputBlockedByLibrary() && !sceneHistory_.editBarrier() &&
        !sceneHistory_.hasPreview() && input_.actualDrag() && !items_.dragActive() && dragInputOwner_ &&
        !groupDragLocal_.empty() && ownsSurface(GetCapture()) && pointerGestureCurrent(leftPointerSelection_);
}

bool Probe::moveSelection(Object value,bool shiftDown) {
    if (!input_.dragActive()) return false;
    if (input_.actualDrag()) suspendEditorHover();
    if (!instanceMoveAllowed()) {status(L"이동 잠금 또는 외부 연결 때문에 인스턴스 전체를 이동할 수 없습니다.");return false;}
    if (!dragInputOwner_ || !canMoveObject(*dragInputOwner_)) return false;
    const auto anchor=*dragInputOwner_;
    applyPendingDragSelection();
    preparePlacementDrag();
    // A selected descendant may be the gesture handle while its selected
    // ancestor is the only movable root. Move that root exactly once.
    if (groupDragLocal_.empty()) return false;
    if (std::any_of(groupDragLocal_.begin(),groupDragLocal_.end(),
        [&](const auto& entry){return !canMoveObject(entry.first);})) return false;
    const auto snapMode=dragSnapMode(shiftDown,std::all_of(groupDragLocal_.begin(),groupDragLocal_.end(),
        [&](const auto& entry) { const auto* live=sceneManager_.find(entry.first); return live && live->object.dragSnapAlways; }));
    const bool snapEnabled=snapMode!=DragSnapMode::None;
    if (groupDragLocal_.size()==1 && groupDragLocal_.contains(anchor)) {
        // Input owns the gesture pose; public options may change before its next move.
        const auto world=worldTransforms(true); if (!world || !world->contains(anchor)) return false;
        auto live=world->at(anchor); live.x=value.x; live.y=value.y; live.monitorId=value.monitorId; value=std::move(live);
        return placeWorld(anchor,snapObjectDrag(anchor,value,snapMode));
    }
    dragSnapGuides_={};
    const auto destination=screen_.forMonitor(value.monitorId);
    const auto& original=groupDragWorld_.at(anchor);
    const auto source=screen_.forMonitor(original.monitorId);
    dragTransferred_=dragTransferred_ || screen_.monitor(original.monitorId)!=screen_.monitor(value.monitorId);
    const auto start=source.toPixels({original.x,original.y}),end=destination.toPixels({value.x,value.y});
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    TransformMap proposed;
    const auto latestWorld=worldTransforms(true); if (!latestWorld) return false;
    std::optional<BoundsRect> snapBounds;
    for (const auto& [id,local]:groupDragLocal_) {
        (void)local;
        const auto& startPose=groupDragWorld_.at(id);
        auto pose=latestWorld->at(id);
        if (const auto* monitor=screen_.monitor(pose.monitorId)) pose.monitorId=monitor->id;
        const auto from=screen_.forMonitor(startPose.monitorId);
        const auto old=from.toPixels({startPose.x,startPose.y});
        const bool transfer=dragTransferred_ && !sceneManager_.graph().parent(id);
        const auto to=transfer?destination:from;
        const double ratio=transfer?destination.layoutFactor()/source.layoutFactor():1;
        const auto centre=to.toLogical({end.x+(old.x-start.x)*ratio,end.y+(old.y-start.y)*ratio});
        pose.x=centre.x; pose.y=centre.y;
        if (transfer) pose.monitorId=value.monitorId;
        proposed.emplace(id,pose);
        if (snapEnabled && pose.active) snapBounds=hud::unionBounds(snapBounds,
            sceneCache_.physicalBounds(sceneManager_.objects(),sceneManager_.graph(),id,screen_,pose));
    }
    const auto moving=snapBounds.value_or(BoundsRect{end.x,end.y,end.x,end.y});
    const auto centre=dragSnapCentre(moving);
    const auto guideMonitor=dragSnapMonitor(value.monitorId);
    const auto snapViewport=screen_.forMonitor(guideMonitor);
    auto snap=evaluateObjectDragSnap(moving,anchor,snapViewport,snapMode);
    const auto offset=snap.offset;
    retainDragSnapGuides(snap,{centre.x+offset.x,centre.y+offset.y});
    const auto world=worldTransforms(true); if (!world) return false;
    struct Move {
        ObjectId id;
        std::size_t index;
        Object previous;
        Object* next;
        std::optional<DragSlotPositionChange> position;
    };
    std::vector<Move> moves;
    moves.reserve(proposed.size());
    std::optional<BoundsRect> actualBounds;
    for (auto& [id,pose]:proposed) {
        const auto viewport=screen_.forMonitor(pose.monitorId);
        pose.x+=offset.x/viewport.layoutFactor(); pose.y-=offset.y/viewport.layoutFactor();
        const auto parent=sceneManager_.graph().parent(id);
        const auto index=hierarchy.indices.at(id);
        const auto& local=sceneManager_.objects()[index].object;
        const auto* attachment=parent?&world->at(*parent):nullptr;
        auto moved=dragLocalTranslation(local,pose,attachment);
        normalizeObjectTransform(moved);
        if ((snap.x || snap.y) && pose.active) {
            const auto projected=attachment?composeTransform(*attachment,moved):moved;
            actualBounds=hud::unionBounds(actualBounds,
                sceneCache_.physicalBounds(sceneManager_.objects(),sceneManager_.graph(),id,screen_,projected));
        }
        std::optional<DragSlotPositionChange> position;
        if (!validTransform(moved) || !planDragSlotPositionChange(sceneManager_,id,local,moved,position)) return false;
        if (position) dragSlotPositionOriginals_.try_emplace(position->slot,position->previous);
        pose=std::move(moved);
        moves.push_back({id,index,local,&pose,std::move(position)});
    }
    if (actualBounds) {
        const auto actual=constrainDragSnap(std::move(snap),dragSnapCentre(*actualBounds),
            snapViewport.factor()/2+0.00001,actualBounds);
        dragSnapGuides_={anchor,value.position,std::wstring(guideMonitor),actual.x,actual.y,value.behindDesktopIcons};
    }
    std::size_t applied{};
    for (const auto& move:moves) {
        if (move.position && !sceneManager_.setSlotItemSizeLink(move.position->slot,move.position->next)) break;
        if (!sceneManager_.setTransformAt(move.index,move.id,std::move(*move.next))) {
            if (move.position) sceneManager_.setSlotItemSizeLink(move.position->slot,move.position->previous);
            break;
        }
        sceneCache_.invalidateObject(move.id);
        ++applied;
    }
    if (applied==moves.size() && synchronizeScene()) return true;
    dragSnapGuides_={};
    for (const auto& move:std::span<const Move>(moves).first(applied)) {
        sceneManager_.setTransformAt(move.index,move.id,move.previous);
        if (move.position) sceneManager_.setSlotItemSizeLink(move.position->slot,move.position->previous);
        sceneCache_.invalidateObject(move.id);
    }
    synchronizeScene(); return false;
}

bool Probe::place(Object value) {
    if (selectionManager_.primaryIndex()>=sceneManager_.objects().size() || !validTransform(value)) return false;
    return placeObject(selected().id,value);
}
bool Probe::placeObject(ObjectId id,Object value) {
    if (!validTransform(value)) return false;
    normalizeObjectTransform(value);
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto found=indices.find(id); if (found==indices.end()) return false;
    const auto& target=sceneManager_.objects()[found->second]; const auto previous=target.object;
    if (managedSlotGroup(sceneManager_.objects(),sceneManager_.graph(),indices,id) &&
        (value.x!=previous.x || value.y!=previous.y || value.scale!=previous.scale)) {
        status(L"묶음의 슬롯 위치는 고정됩니다. 묶음 전체를 이동하거나 배율을 조정하세요."); return false;
    }
    const bool itemTransferPreview=items_.dragActive() && items_.drag()->item==id;
    std::optional<DragSlotPositionChange> position;
    if (!itemTransferPreview && !planDragSlotPositionChange(sceneManager_,id,previous,value,position)) return false;
    if (position) {
        if (dragPlacementPrepared_ && input_.actualDrag() && groupDragLocal_.contains(id))
            dragSlotPositionOriginals_.try_emplace(position->slot,position->previous);
        if (!sceneManager_.setSlotItemSizeLink(position->slot,position->next)) return false;
    }
    sceneManager_.setTransformAt(found->second,id,std::move(value));
    sceneCache_.invalidateObject(id);
    if (!synchronizeScene()) {
        sceneManager_.setTransformAt(found->second,id,previous);
        if (position) sceneManager_.setSlotItemSizeLink(position->slot,position->previous);
        sceneCache_.invalidateObject(id);
        synchronizeScene(); status(L"표시 위치를 적용하지 못했습니다."); return false;
    }
    // Screen/status text is event-driven; never rewrite it on each mouse move.
    return true;
}
std::shared_ptr<const TransformMap> Probe::worldTransforms(bool includeInactive) const {
    try { sceneCache_.setDetailSceneDisplay(detailSceneDisplay()); }
    catch (...) { return {}; }
    return sceneCache_.displayedWorld(sceneManager_.objects(),sceneManager_.graph(),screen_,OutlineStyle{}.width,includeInactive);
}
bool Probe::placeWorld(ObjectId id,Object value) {
    const auto* object=sceneManager_.find(id);
    if (!object) return false;
    if (const auto parent=sceneManager_.graph().parent(id)) {
        const auto world=worldTransforms(); if (!world) return false;
        return placeObject(id,dragLocalTranslation(object->object,std::move(value),&world->at(*parent)));
    }
    return placeObject(id,dragLocalTranslation(object->object,std::move(value),nullptr));
}
void Probe::rebaseScene(const TransformMap& world,const ObjectGraph& previousGraph) {
    for (const auto id:sceneManager_.rebaseScene(world,previousGraph,screen_)) sceneCache_.invalidateObject(id);
}

void Probe::selectionInformation() {
    if (!studioValidationLive()) return;
    const auto current=hasSelection()?std::optional(selected().id):std::nullopt;
#if WALLPAPER_HUD_STUDIO
    if (imageEditor_.window() && imageEditorSceneSelection_!=current) {
        imageEditorSceneSelection_=current;
        followImageEditorSelection(true);
    } else if (!imageEditor_.window()) imageEditorSceneSelection_=current;
#else
    (void)current;
#endif
    refreshProjectStatus();
}
void Probe::followSceneSelection(SceneSelectionRefresh refresh) {
#if WALLPAPER_HUD_STUDIO
    if (studioValidationLive()) {
        showProjectTreeSelection_=false;
        projectStatus_.followSelection(hasSelection()?std::optional(selected().id):std::nullopt,workspaceSceneId_,workspaceEpoch_);
        projectStatusDirty_=true; refreshProjectStatus();followImageEditorSelection();
    }
#endif
    if (refresh==SceneSelectionRefresh::SceneAndEditor) synchronizeSelection();
    else if (refresh==SceneSelectionRefresh::SceneOnly) synchronizeScene();
    queuePreparedEditModeChange();
}
#if !WALLPAPER_HUD_STUDIO
void Probe::refreshHistoryButtons() {}
void Probe::refreshProjectStatus() {}
#endif

bool Probe::removeObject() {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (packWorkspace()) { status(L"프리셋에서는 객체를 직접 삭제할 수 없습니다. 에셋 구성은 Studio API로 변경하세요."); return false; }
    if (!hasSelection() || closing_ || restoring_ || isolationEnabled_) return false;
    auto removed=selectionManager_.ids();
    for (auto id:selectionManager_.ids()) {
        const auto subtree=sceneSubtree(sceneManager_.graph(),id); removed.insert(subtree.begin(),subtree.end());
    }
#if WALLPAPER_HUD_STUDIO
    try {
        const auto references=asset_script::objectDeletionBlockers(asset_script::readWorkspace(workspaceSnapshot()),removed);
        if (!references.empty()) {
            const auto& reference=references.front();
            auto message=L"삭제할 객체·하위 객체 #"+std::to_wstring(reference.objectId)+L"를 스크립트 '"+
                asset_script::wide(reference.scriptId)+L"'의 ";
            message+=asset_script::objectRemovalReferenceLabel(reference)+L"에서 참조합니다.";
            if (references.size()>1) message+=L" 다른 참조 "+std::to_wstring(references.size()-1)+L"개도 남아 있습니다.";
            status(message+L" 해당 참조 정의를 먼저 정리한 뒤 삭제하세요.");
            return false;
        }
    } catch (...) {
        status(L"삭제 대상의 스크립트 참조를 확인하지 못해 삭제하지 않았습니다."); return false;
    }
#endif
    cancelDrag(); ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_ = false;
    const auto previous = sceneManager_.copyObjects(); const auto oldIndex = selectionManager_.primaryIndex(); const auto oldGraph=sceneManager_.graph(); const auto oldSelection=selectionManager_.ids();
    const auto world=worldTransforms(true); if (!world) return false;
    for (auto id:removed) { forgetNormalHover(id); sceneManager_.removeObject(id); }
    clock_.invalidateSet();
    selectionManager_.clearSelection(noSelection);
    rebaseScene(*world,oldGraph);
    maintainSlots();
    if (!resolveLiveChildSizes(ChildSizeLinkPolicy::DetachInvalid)) {
        sceneManager_.replaceScene(previous,oldGraph);selectionManager_.setPrimaryIndex(oldIndex);
        selectionManager_.setIds(oldSelection);sceneCache_.invalidateStructure();synchronizeScene();
        status(L"자식 크기 연결을 정리하지 못해 삭제를 취소했습니다.");return false;
    }
    std::optional<ObjectId> nextSelection;
    const auto start=std::min(oldIndex,sceneManager_.objects().size());
    for (auto index=start;index<sceneManager_.objects().size();++index) { nextSelection=sceneManager_.objects()[index].id; break; }
    if (!nextSelection) for (auto index=start;index>0;--index) { nextSelection=sceneManager_.objects()[index-1].id; break; }
    changeSelection(nextSelection?std::set<ObjectId>{*nextSelection}:std::set<ObjectId>{},nextSelection,false,false);
    if (!synchronizeScene()) { sceneManager_.replaceScene(previous,oldGraph); selectionManager_.setPrimaryIndex(oldIndex); selectionManager_.setIds(oldSelection); synchronizeScene(); return false; }
    selectionInformation(); fields(); actionFields();
    if (!loadMissingSlotImages(removed)) saveState();
    if (FAILED(projectEditSaveError_)) return false;
    status(L"선택 객체 "+std::to_wstring(oldSelection.size())+L"개를 삭제했습니다.");
    return true;
}

UINT Probe::trackHudCanvasMenu(Point point,std::span<const canvas_menu::Item> rows,
    canvas_menu::ShortcutHandler shortcuts,canvas_menu::Metrics* metrics) {
    if (rows.empty()) return 0;
    canvas_menu::Options options;
    options.retarget=&canvasMenuRetarget_;
    options.shortcuts=shortcuts;
    options.metrics=metrics;
#if !defined(HUD_CANVAS_POPUP_ENABLED) || !HUD_CANVAS_POPUP_ENABLED
    options.legacyOnly=true;
#endif
    if (!options.legacyOnly)
        options.dark=settingsAppearanceDark(appSettings_.value("appearance",std::string{"system"}));
    if (sceneInputFocus_ && IsWindowVisible(sceneInputFocus_)) options.restoreFocus=sceneInputFocus_;
    return canvas_menu::track(controls_,{static_cast<LONG>(point.x),static_cast<LONG>(point.y)},rows,options);
}

void Probe::showObjectMenu(Point point,ObjectId id,bool exactHierarchyPick) {
    using canvas_menu::Icon;
    using canvas_menu::Kind;
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (closing_ || restoring_ || closeRequested_ || isolationEnabled_ || input_.contextMenuOpen() || !IsWindowEnabled(controls_)) return;
    if (!sceneManager_.find(id)) return;
    if (isDetailSceneBackdrop(id)) {openDetailSceneBackdropMenu(id,point);return;}
    commitDrag();
    const auto* object=sceneManager_.find(id);
    if (!object) return;
    const bool authoredGroup=isAuthoredObjectGroup(*object);
    if (authoredGroup && !objectAcceptsPointer(object->object,Hit::RightClick)) return;
    if (editingMode()) clearNormalHover();
    setEditorHover({});
    input_.setContextMenuOpen(true,sceneEffects().objectHover);
    struct MenuScope {
        InputSystem& input;
        Probe& probe;
        bool open{true};
        void close() {
            if (!std::exchange(open,false)) return;
            input.requestHoverResume();
            input.setContextMenuOpen(false);
            probe.queueSelectionRefresh();
        }
        ~MenuScope() { close(); }
    } scope{input_,*this};
    {
        bool refreshSettings=false;
        if (!editMode_ || editExposed(id)) {
            auto ids=authoredGroup?std::set<ObjectId>{id}:selectionManager_.ids();
            if (!ids.contains(id)) ids={id};
            changeSelection(std::move(ids),id,true,false,exactHierarchyPick,
                authoredGroup?MultiSelectionIds::Exact:MultiSelectionIds::Normalize,SelectionSource::ContextMenu);
            selectionInformation(); fields(); actionFields();
            refreshSettings=!restoring_ && !editMode_;
        }
        // Following the selection submits the final scene, including Studio's selection state.
        followSceneSelection();
        if (refreshSettings) updateSettings();
    }
    const auto menuTargets=authoredGroup?std::set<ObjectId>{id}:selectionManager_.ids();
    std::vector<ObjectMenuBinding> bindings;
    std::vector<canvas_menu::Item> rows;
    bindings.reserve(objectMenuDefinitions.size());
    rows.reserve(objectMenuDefinitions.size()+1);
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
    const auto menuMode=interactionMode();
    const bool enableEditMode=menuMode!=InteractionMode::Edit;
    const bool english=objectEditorEnglish(appSettings_);
    const auto selectionAllowed=[this,menuMode](const ObjectMenuBinding& binding) {
        if (binding.definition.scope!=ObjectMenuScope::Selection) return true;
        return interactionMode()==menuMode && (!editMode_ ||
            std::all_of(binding.targets.begin(),binding.targets.end(),[this](ObjectId target){return editExposed(target);}));
    };
    for (const auto& definition:objectMenuDefinitions) {
        if (definition.command==ObjectMenuCommand::EditMode && !canEditObjectWorkspace()) continue;
        auto binding=bindObjectMenu(definition,sceneManager_.objects(),sceneManager_.graph(),indices,id,menuTargets,primary,editMode_);
        if (!binding.visible || !selectionAllowed(binding)) continue;
        auto label=definition.label;
        auto icon=Icon::None;
        switch (definition.command) {
        case ObjectMenuCommand::Deactivate: break;
        case ObjectMenuCommand::DragEnabled:
            label=dragLockActionLabel(binding.stateActive,english);
            icon=binding.stateActive?Icon::Unlock:Icon::Lock;
            break;
        case ObjectMenuCommand::BehindDesktopIcons:
            if (english) label=binding.stateActive?L"Show in front of desktop icons":L"Show behind desktop icons";
            else label=binding.stateActive?L"바탕화면 아이콘 앞에 표시":L"바탕화면 아이콘 뒤에 표시";
            icon=Icon::Order;
            break;
        case ObjectMenuCommand::EditMode:
            label=editModeActionLabel(enableEditMode,english);
            icon=enableEditMode?Icon::Edit:Icon::ExitEdit;
            break;
        }
        rows.push_back({Kind::Command,label,{},icon,static_cast<UINT>(definition.command),binding.enabled});
        bindings.push_back(std::move(binding));
    }
    const auto scene=workspaceSceneId_; const auto revision=workspaceGeneration_,epoch=workspaceEpoch_;
    const auto selectedAtInvocation=selectionManager_.ids();
    const auto command=trackHudCanvasMenu(point,rows);
    // The popup has returned. Release its admission guard before dispatching
    // typed edits, which correctly reject calls while a menu is still open.
    scope.close();
    if (closing_ || closeRequested_) return;
    if (scene!=workspaceSceneId_ || epoch!=workspaceEpoch_) return;
    if (!command) { saveState(); return; }
    if (revision!=workspaceGeneration_) {
        status(L"장면이 변경되었습니다. 객체 메뉴를 다시 여세요."); return;
    }
    if (menuMode!=interactionMode() || selectedAtInvocation!=selectionManager_.ids() || !sceneManager_.find(id)) return;
    const auto chosen=std::find_if(bindings.begin(),bindings.end(),[&](const auto& binding) {
        return binding.enabled && static_cast<UINT>(binding.definition.command)==command && selectionAllowed(binding);
    });
    if (chosen==bindings.end()) { saveState(); return; }
    switch (chosen->definition.command) {
    case ObjectMenuCommand::Deactivate:
        setObjectsActive(chosen->targets,false); break;
    case ObjectMenuCommand::DragEnabled:
        setObjectsDragEnabled(chosen->targets,chosen->stateActive); break;
    case ObjectMenuCommand::BehindDesktopIcons: {
        const auto result=applyProjectEdit({chosen->targets,ProjectSetBehindDesktopIcons{!chosen->stateActive}});
        if (projectPanelReceipt_) consumeProjectCompletion(*projectPanelReceipt_);
        projectPanelReceipt_=result.receipt.operation?std::optional(result.receipt):std::nullopt;
        projectStatusDirty_=true; refreshProjectStatus();
        if (FAILED(result.code)) status(result.message);
        break;
    }
    case ObjectMenuCommand::EditMode:
        if (enableEditMode) setEditMode(true,id,point);
        else requestExitEditMode();
        break;
    }
}

bool Probe::applyIndicatorBarConfig(const IndicatorBarComponent& config,
    std::optional<std::int32_t> updateMs) {
    if (!hasSelection() || !selected().custom.indicatorBar || !config.valid()) return false;
    const auto id=selected().id;
    auto next=selected();
    if (next.custom.indicatorBar->cells!=config.cells) return false;
    const bool sameBar=*next.custom.indicatorBar==config;
    next.custom.indicatorBar=config;
    if (updateMs) next.object.updateMs=*updateMs;
    if (!validUpdateMsCombination(next)) return false;
    bool disabledValue=false;
    if (config.kind==IndicatorBarKind::Air && next.basic.animation && next.basic.animation->value.animated()) {
        next.basic.animation->value.ease=Ease::Off;
        disabledValue=true;
    }
    if (sameBar && !disabledValue && next.object.updateMs==selected().object.updateMs) return true;
    const auto previous=selected();
    if (!sceneManager_.replaceObject(id,std::move(next))) return false;
    if (previous.custom.indicatorBar->kind!=config.kind) sceneCache_.invalidateStructure();
    else sceneCache_.invalidateObject(id);
    clock_.invalidateSet();
    if (!synchronizeScene()) {
        sceneManager_.replaceObject(id,previous);
        if (previous.custom.indicatorBar->kind!=config.kind) sceneCache_.invalidateStructure();
        else sceneCache_.invalidateObject(id);
        clock_.invalidateSet();synchronizeScene();return false;
    }
    fields();saveState();return SUCCEEDED(projectEditSaveError_);
}
bool Probe::applyIndicatorBarManualPercent(double value) {
    if (!std::isfinite(value) || value<0 || value>100 || !hasSelection() || !selected().custom.indicatorBar) return false;
    auto config=*selected().custom.indicatorBar;config.manualPercent=value;
    return applyIndicatorBarConfig(config);
}
void Probe::configureIndicatorBarSampler(const IndicatorBarPresentationTargets& targets) {
    using Clock=std::chrono::steady_clock;
    const auto now=Clock::now();
    indicatorBarNextDue_.reset();
    std::erase_if(indicatorBarSamples_,[&](const auto& entry) {
        const auto* object=sceneManager_.find(entry.first);
        return !targets.bars.contains(entry.first) || !object || !object->custom.indicatorBar ||
            object->custom.indicatorBar->source==IndicatorBarSource::Manual || object->object.updateMs<=0;
    });
    if (targets.sample.empty()) {
        indicatorBarSampler_.reset();indicatorBarFlight_.reset();indicatorBarSamples_.clear();return;
    }
    IndicatorBarSampleRequest dueRequest;
    std::map<ObjectId,std::wstring> dueBars;
    for (const auto id:targets.bars) {
        const auto* object=sceneManager_.find(id);
        if (!object || !object->custom.indicatorBar ||
            object->custom.indicatorBar->source==IndicatorBarSource::Manual || object->object.updateMs<=0) continue;
        const auto& bar=*object->custom.indicatorBar;
        const auto interval=object->object.updateMs;
        auto [found,inserted]=indicatorBarSamples_.try_emplace(id);
        auto& state=found->second;
        if (inserted || state.config!=bar) {
            state=BarRefreshState{};state.config=bar;state.updateMs=interval;
        } else if (state.updateMs!=interval) {
            state.updateMs=interval;
            state.attempted=false;
        }
        if (state.pending) continue;
        const auto step=std::max(clock_.objectInterval(interval),
            (bar.source==IndicatorBarSource::Cpu || bar.source==IndicatorBarSource::Gpu)?
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::seconds(1)):
                std::chrono::steady_clock::duration::zero());
        const auto due=state.sampledAt+step;
        if (!state.attempted || now>=due) {
            dueBars.emplace(id,bar.drive);
            dueRequest.include(bar.source,bar.drive);
        } else if (!indicatorBarNextDue_ || due<*indicatorBarNextDue_)
            indicatorBarNextDue_=due;
    }
    if (indicatorBarFlight_) {
        // The worker is finishing an older batch. Its completion will schedule
        // any newly due bars without a repeated timer wake in the meantime.
        indicatorBarNextDue_.reset();return;
    }
    if (!dueBars.empty()) {
        if (!indicatorBarSampler_) indicatorBarSampler_=std::make_unique<IndicatorBarSampler>(controls_,indicatorBarReady);
        for (const auto& [id,_]:dueBars) indicatorBarSamples_.at(id).pending=true;
        const auto generation=++indicatorBarSampleGeneration_;
        indicatorBarFlight_=BarSampleFlight{generation,workspaceEpoch_,workspaceSceneId_,std::move(dueBars)};
        indicatorBarSampler_->request(std::move(dueRequest),generation);
    } else if (!indicatorBarNextDue_) indicatorBarSampler_.reset();
}
bool Probe::indicatorBarUnavailable(ObjectId id) const {
    const auto found=indicatorBarUnavailable_.find(id);
    return found!=indicatorBarUnavailable_.end() && found->second;
}
bool Probe::configureObject(const ObjectEdit& value) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!hasSelection() || closing_ || restoring_ || isolationEnabled_) return false;
    cancelDrag(); const auto id=selected().id;
    auto normalized=value;
    if (!normalized.leftClickAllowed && selected().object.leftClickAllowed) normalized.dragAllowed=false;
    if (normalized.dragAllowed && !normalized.leftClickAllowed) {status(L"좌클릭을 허용한 객체만 드래그할 수 있습니다.");return false;}
    if (value.loadOrder!=selected().object.loadOrder) {status(L"ORDER_MANAGED: 앞뒤 이동 명령을 사용하세요.");return false;}
    const auto* edited=&normalized;
    if (static_cast<unsigned>(value.position)>static_cast<unsigned>(ObjectPosition::Topmost) ||
        !validSortingLayer(value.sortingLayer) ||
        !std::isfinite(value.width) || !std::isfinite(value.height) || value.width<=0 || value.height<=0) {
        status(L"객체 구성값이 올바르지 않습니다."); return false;
    }
    advanceAnimations(true);
    const auto world=worldTransforms(true); if (!world) return false;
    auto nextGraph=sceneManager_.graph(); nextGraph.remove(id); nextGraph.add(id);
    for (auto parent:edited->parents) if (!nextGraph.connect(parent,id)) {
        status(L"연결을 적용하지 못했습니다. 없는 ID·순환 연결·슬롯/실행 객체 중복을 확인하세요."); return false;
    }
    for (auto child:edited->children) {
        if (const auto parent=nextGraph.parent(child)) nextGraph.disconnect(*parent,child);
        if (!nextGraph.connect(id,child)) {
            status(L"연결을 적용하지 못했습니다. 없는 ID·순환 연결·슬롯/실행 객체 중복을 확인하세요."); return false;
        }
    }
    if (const auto& snapshot=sceneHistory_.acceptedSnapshot();snapshot && !snapshot->editModeEdits().groups.empty()) {
        const auto& index=snapshot->editGroupIndex();
        const bool directChange=index.parent(id) && (!edited->leftClickAllowed ||
            edited->position!=selected().object.position || edited->sortingLayer!=selected().object.sortingLayer);
        const bool parentChange=std::ranges::any_of(sceneManager_.objects(),[&](const auto& object) {
            return index.parent(object.id) && nextGraph.parent(object.id)!=sceneManager_.graph().parent(object.id);
        });
        if (directChange || parentChange) {status(L"객체의 그룹을 먼저 해제하세요.");return false;}
    }
    const auto previousObjects=sceneManager_.copyObjects(); const auto previous=selected(); const auto previousGraph=sceneManager_.graph();
    const auto previousIndex=selectionManager_.primaryIndex(); const auto previousSelection=selectionManager_.ids();
    const auto rollback=[&] {
        sceneManager_.replaceScene(previousObjects,previousGraph); selectionManager_.setPrimaryIndex(previousIndex); selectionManager_.setIds(previousSelection);
        sceneCache_.invalidateStructure(); presentation_.invalidate(); synchronizeScene(); fields();
    };
    auto next=previous;
    next.object.leftClickAllowed=edited->leftClickAllowed; next.object.dragAllowed=edited->dragAllowed;
    next.object.rightClickAllowed=edited->rightClickAllowed; next.object.hoverEnabled=edited->hover;
    next.object.dragEnabled=edited->dragEnabled;
    presentation_.invalidate();
    next.object.active=edited->active; next.object.position=edited->position; next.object.loadOrder=edited->loadOrder;
    const bool sizeChanged=edited->width!=previous.object.width || edited->height!=previous.object.height;
    if (sizeChanged && childSizeBlocksResize(next,previous.object,edited->width,edited->height)) return false;
    if (sizeChanged && hasSlotLinkedSize(nextGraph,id,[this](ObjectId target) {return sceneManager_.find(target);})) {
        status(L"실행 객체에 연동된 슬롯 크기는 직접 편집할 수 없습니다.");return false;
    }
    if (sizeChanged && !adjustCentreForResize(next.object,previous.object.width,previous.object.height,
        edited->width,edited->height)) return false;
    setObjectSize(next,edited->width,edited->height,sizeChanged,sizeChanged);
    if (next.basic.text) { std::wstring error;if (FAILED(prepareObjectText(next,error))) { status(error);return false; } }
    next.object.sortingLayer=edited->sortingLayer;
    if (next.basic.image) {
        if (previous.basic.image) next.basic.image=previous.basic.image;
        next.basic.image->width=next.object.width; next.basic.image->height=next.object.height;
        if (!edited->dynamic) next.basic.image->animation.reset();
        else if (!next.basic.image->animation) next.basic.image->animation.emplace();
        if (next.basic.image->animation) next.basic.image->animation->updated=std::chrono::steady_clock::now();
    }
    const auto display=sceneParentDisplayChanges(sceneManager_.objects(),previousGraph,nextGraph,[&](const auto& object)->const Object& {
        return object.id==id?next.object:object.object;
    });
    if (!display) {
        status(L"부모·자식 연결의 표시 설정을 확인할 수 없어 변경하지 않았습니다."); return false;
    }
    ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_=false; forgetNormalHover(id);
    sceneManager_.replaceObjectAndGraph(id,std::move(next),std::move(nextGraph));
    for (const auto& [objectId,parentDisplay]:*display) sceneManager_.applyParentDisplay(objectId,parentDisplay);
    rebaseScene(*world,previousGraph);
    maintainSlots();
    if (sceneManager_.objects().size()>4096) { rollback(); status(L"필수 슬롯·실행 객체를 포함하면 객체 한도(4096개)를 초과합니다."); return false; }
    if (!resolveLiveChildSizes(ChildSizeLinkPolicy::DetachInvalid)) {
        rollback();status(L"자식 크기 연결의 결과가 올바르지 않아 객체 구성을 유지했습니다.");return false;
    }
    if (!synchronizeScene()) { rollback(); status(L"객체 크기를 표시하지 못했습니다."); return false; }
    changeSelection({id},id,true);
    selectionInformation(); fields(); actionFields();
    if (!loadMissingSlotImages()) saveState();
    status(L"객체 구성을 적용했습니다. 대상 ID "+std::to_wstring(id));
    return true;
}
bool Probe::clearImage() {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (packWorkspace()) { status(L"프리셋에서는 에셋 이미지를 변경할 수 없습니다. 에셋을 열어 새 개정으로 저장하세요."); return false; }
    auto* target=editableImageObject();
    if (!target || closing_ || restoring_ || isolationEnabled_) return false;
    auto sourceMetadata=workspaceLibraryMetadata_;
#if WALLPAPER_HUD_STUDIO
    if (assetSceneActive()) {
        auto value=nlohmann::json::parse(sourceMetadata);
        if (resource_layers::recordImageSelection(value,{target->id},nlohmann::json{{"value",""}},true)) sourceMetadata=value.dump();
    }
#endif
    const auto previous=*target->basic.image;
    cancelDrag(); ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_=false;
    auto next=previous; next.image.reset(); next.path.clear(); next.label.clear();
    sceneCache_.invalidateGeometry(target->id);
    if (next.animation) { next.animation->playback.restart(); next.animation->clockActive=false; }
    sceneManager_.setVisual(target->id,std::move(next));
    if (!synchronizeScene()) {
        sceneManager_.setVisual(target->id,previous); sceneCache_.invalidateGeometry(target->id); synchronizeScene();
        status(L"이미지 제거를 표시하지 못했습니다."); return false;
    }
    workspaceLibraryMetadata_=std::move(sourceMetadata);
    selectionInformation(); fields(); saveState(); status(L"이미지를 제거했습니다. 객체 크기와 연결은 유지됩니다.");
    return true;
}
void Probe::releasedObjectClick(ObjectId id,const detail_scene::TransitionInput* detailInput) {
    if (closing_ || restoring_ || closeRequested_) return;
    if (!editMode_ && isDetailSceneBackdrop(id)) {
        if (detailInput) switchDetailScene(*detailInput,{});
        return;
    }
    if (!sceneManager_.find(id) ||
        !graphInputAllowed(sceneManager_.objects(),sceneManager_.graph(),id,Hit::LeftClick)) return;
    const auto world=worldTransforms();
    if (!world || !world->at(id).active) return;

    const auto effects=sceneEffects();
    if (effects.particles && particleSystem_.handlesClick(id)) startParticleEffect(id);
    if (effects.clickAudio && handlesAudioClick(id)) {
        try {
            const auto result=playObjectAudio(id,{},ObjectAudioTrigger::Click);
            if (FAILED(result.code)) HUD_LOG_EVENT(LogLevel::Warn,"audio","play_request_failed",{{"objectId",id},{"hresult",static_cast<std::int32_t>(result.code)}});
        } catch (...) {HUD_LOG_EVENT(LogLevel::Warn,"audio","play_request_failed",{{"objectId",id}});}
    }
    activateObject(id,detailInput);
}

bool Probe::objectEvent(ObjectEvent event,PresentationStart* hoverStartedAt) {
    if (event.type==ObjectEventType::HoverLeave) return updateHoverCalls(event,hoverStartedAt);
    if (event.type!=ObjectEventType::HoverEnter || closing_ || restoring_ || closeRequested_ || uiFrozen_ ||
        !sceneEffects().objectHover) return false;
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    if (!indices.contains(event.id) || !graphInputAllowed(objects,graph,indices,event.id,Hit::Hover)) return false;
    const auto world=worldTransforms();
    return world && world->at(event.id).active && updateHoverCalls(event,hoverStartedAt);
}

bool Probe::applyFields(const ProjectSetTransform& value) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!hasSelection() || closing_) return false;
    auto next=selected().object;
    next.x=value.x; next.y=value.y; next.scale=value.scale;
    if (value.rotation) next.rotation=*value.rotation;
    if (!validTransform(next)) { status(L"유효한 좌표와 0보다 큰 배율이 필요합니다."); return false; }
    cancelDrag();
    if (auto* grid=selectedSlotGrid();grid && !value.rotation) {
        // Managed cell placement is fixed; its scale control addresses the grid.
        if (next.x!=selected().object.x || next.y!=selected().object.y) {
            status(L"묶음의 슬롯 위치는 고정됩니다."); return false;
        }
        auto transform=grid->object; transform.scale=value.scale; const auto id=grid->id;
        if (!placeObject(id,transform)) return false;
    } else {
        if (!place(next)) return false;
    }
    fields(); saveState(); status(L"좌표·배율·회전을 적용했습니다."); return true;
}
bool Probe::applySlotGrid(const SlotGroupComponent& config) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (closing_ || restoring_ || closeRequested_ || isolationEnabled_) return false;
    auto* grid=inspectorSlotGroup(); if (!grid) return false;
    const auto id=grid->id;
    if (!config.valid() || std::uint64_t(config.countX)*config.countY>=stateLimits::objects) {
        status(L"객체 개수·간격이 올바르지 않습니다.");return false;
    }
    auto unchangedGrid=config;
    unchangedGrid.hoverLayout=grid->slotGroup()->hoverLayout;
    if (unchangedGrid==*grid->slotGroup())
        return setObjectComponent(ComponentType::ObjectGroup,ComponentOperation::Update,config,std::nullopt,id);
    if (grid->custom.indicatorBar) {
        const auto& bar=*grid->custom.indicatorBar;
        if (bar.kind==IndicatorBarKind::Experience && (config.countX!=1 || config.countY!=1)) {
            status(L"경험치 표시 막대는 객체 하나만 사용할 수 있습니다.");return false;
        }
        const auto source=std::find_if(bar.cells.begin(),bar.cells.end(),[&](const auto& cell) {
            return cell.cellId==config.templateId;
        });
        if (source==bar.cells.end()) {
            status(L"표시 막대의 복제 원본은 현재 막대에 속한 빈/찬 이미지 쌍의 칸이어야 합니다.");return false;
        }
        const auto& graph=sceneManager_.graph();
        const auto& objects=sceneManager_.objects();
        const auto find=[&](ObjectId id)->const SceneObject* {
            const auto it=std::find_if(objects.begin(),objects.end(),[&](const auto& object){return object.id==id;});
            return it==objects.end()?nullptr:&*it;
        };
        const auto* cell=find(source->cellId),*empty=find(source->emptyImageId),*filled=find(source->filledImageId);
        if (bar.kind!=IndicatorBarKind::Standard) {
            if (!cell || !cell->basic.image ||
                graph.parent(cell->id)!=id || !graph.children(cell->id).empty()) {
                status(L"표시 막대의 복제 원본은 단일 이미지 객체여야 합니다.");return false;
            }
        } else if (!cell || !empty || !filled ||
            graph.parent(cell->id)!=id || graph.children(cell->id).size()!=2 ||
            graph.parent(empty->id)!=cell->id || graph.parent(filled->id)!=cell->id ||
            !empty->basic.image || !filled->basic.image) {
            status(L"표시 막대의 복제 원본에는 일반 칸과 빈 이미지·찬 이미지가 각각 하나씩 필요합니다.");return false;
        }
    }
    if (config.templateId && (!sceneManager_.graph().contains(config.templateId) || sceneSubtree(sceneManager_.graph(),config.templateId).contains(id))) {
        status(L"묶음 자신이나 조상이 아닌 기존 객체를 복제 원본으로 지정하세요.");return false;
    }
    auto nextConfig=config;
    if (config.templateId) {
        const auto size=objectGroupTemplateSize(sceneManager_.objects(),sceneManager_.graph(),config.templateId);
        nextConfig.cellWidth=size.first;nextConfig.cellHeight=size.second;
    }
    cancelDrag(); ++generation_; loader_->cancel(); loadingAirEmptyRequest_.reset(); loadingBatchImage_.reset(); loading_=false;
    const auto previousObjects=sceneManager_.copyObjects(); const auto previousGraph=sceneManager_.graph(); const auto previousIndex=selectionManager_.primaryIndex(); const auto previousSelection=selectionManager_.ids();
    sceneManager_.setSlotGroup(id,std::move(nextConfig));
    maintainSlots();
    if (FAILED(slotPreparationError_)) {
        sceneManager_.replaceScene(previousObjects,previousGraph); selectionManager_.setPrimaryIndex(previousIndex); selectionManager_.setIds(previousSelection);
        slotPreparationError_=S_OK; sceneCache_.invalidateStructure(); synchronizeScene(); fields();
        status(L"객체 묶음 변경을 중단했습니다. 원본·중복 칸·장면 저장 한도를 확인하세요."); return false;
    }
    if (!resolveLiveChildSizes(ChildSizeLinkPolicy::DetachInvalid)) {
        sceneManager_.replaceScene(previousObjects,previousGraph); selectionManager_.setPrimaryIndex(previousIndex); selectionManager_.setIds(previousSelection);
        sceneCache_.invalidateStructure(); synchronizeScene(); fields();
        status(L"객체 묶음 변경 후 자식 크기 연결을 정리하지 못했습니다."); return false;
    }
    if (!synchronizeScene()) {
        sceneManager_.replaceScene(previousObjects,previousGraph); selectionManager_.setPrimaryIndex(previousIndex); selectionManager_.setIds(previousSelection);
        sceneCache_.invalidateStructure(); synchronizeScene(); fields(); status(L"객체 묶음 배치를 적용하지 못했습니다."); return false;
    }
    selectionInformation(); fields(); actionFields();
    if (!loadMissingSlotImages()) saveState();
    status(L"객체 묶음 · "+std::to_wstring(config.countX)+L" × "+std::to_wstring(config.countY)+L" · "+
        std::to_wstring(config.countX*config.countY)+L"개 객체");
    return true;
}

bool Probe::applyLoadOrder(std::int64_t) {
    projectEditSaveError_=E_ACCESSDENIED;status(L"ORDER_MANAGED: 객체 메뉴의 앞뒤 이동 명령을 사용하세요.");return false;
}
bool Probe::applySortingLayer(SortingLayer layer) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!hasSelection() || closing_ || restoring_ || isolationEnabled_ ||
        !validSortingLayer(layer)) return false;
    cancelDrag();
    const auto previous=selected().object.sortingLayer;
    if (previous!=layer) if (const auto& snapshot=sceneHistory_.acceptedSnapshot();
        snapshot && snapshot->editGroupIndex().parent(selected().id)) {status(L"객체의 그룹을 먼저 해제하세요.");return false;}
    sceneManager_.setSortingLayer(selected().id,layer);
    sceneCache_.invalidateObject(selected().id);
    if (!synchronizeScene()) {
        sceneManager_.setSortingLayer(selected().id,previous); sceneCache_.invalidateObject(selected().id); synchronizeScene();
        status(L"Sorting Layer 적용에 실패했습니다."); return false;
    }
    fields(); saveState(); status(std::wstring(L"Sorting Layer 적용 완료 · ")+sortingLayerName(layer));
    return true;
}
bool Probe::applyRectangle(const std::optional<RectangleComponent>& value) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!hasSelection() || closing_ || restoring_ || closeRequested_ || isolationEnabled_ || (value && !value->valid())) return false;
    cancelDrag();const auto previous=selected();auto candidate=previous;
    candidate.basic.rectangle=value;
    double width=previous.object.width,height=previous.object.height;
    const bool changedSize=value && previous.basic.rectangle &&
        (value->width!=previous.basic.rectangle->width || value->height!=previous.basic.rectangle->height);
    if (changedSize) { width=value->width;height=value->height; }
    if (changedSize && childSizeBlocksResize(candidate,previous.object,width,height)) return false;
    if (changedSize && !adjustCentreForResize(candidate.object,previous.object.width,previous.object.height,width,height)) return false;
    setObjectSize(candidate,width,height,changedSize,changedSize);
    if (candidate.basic.text && changedSize) { std::wstring error;if (FAILED(prepareObjectText(candidate,error))) { status(error);return false; } }
    if (!installSizedObject(std::move(candidate))) { status(L"사각형 컴포넌트를 적용하지 못했습니다.");return false; }
    fields();saveState();status(L"사각형 컴포넌트를 적용했습니다.");return true;
}

bool Probe::applyClickAction(const std::optional<LaunchAction>& value) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!hasSelection() || closing_ || restoring_ || closeRequested_ || isolationEnabled_ ||
        (value && !validClickAction(*value))) return false;
    if (value && value->type==LaunchType::Object) {
        const auto target=parseObjectAction(value->path);
        if (!target || !sceneManager_.graph().contains(target->id)) return false;
        sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    }
    if (value && value->type==LaunchType::DetailScene) {
        const auto& snapshot=sceneHistory_.acceptedSnapshot();
        if (!snapshot || !detail_scene::findContent(detail_scene::readRegistry(*snapshot),*snapshot,value->path)) return false;
    }
    cancelDrag(); sceneManager_.setClickAction(selected().id,value);
    fields(); saveState(); status(L"객체 클릭 동작을 적용했습니다."); return true;
}

bool Probe::setObjectsActive(const std::set<ObjectId>& ids,bool active) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (ids.empty() || closing_ || restoring_ || closeRequested_ || isolationEnabled_) return false;
    cancelDrag();
    std::vector<std::pair<std::size_t,bool>> previous;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    for (auto id:ids) {
        const auto found=hierarchy.indices.find(id);
        if (found==hierarchy.indices.end()) { status(L"Active 변경 대상 객체가 없습니다."); return false; }
        previous.emplace_back(found->second,sceneManager_.objects()[found->second].object.active);
    }
    for (const auto& [index,_]:previous) {
        sceneManager_.setActive(sceneManager_.objects()[index].id,active);
        sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
    }
    if (!synchronizeScene()) {
        for (const auto& [index,value]:previous) { sceneManager_.setActive(sceneManager_.objects()[index].id,value); sceneCache_.invalidateObject(sceneManager_.objects()[index].id); }
        synchronizeScene(); fields(); status(L"Active 변경을 표시하지 못했습니다."); return false;
    }
    selectionInformation(); fields(); saveState();
    status(active?L"대상 객체를 활성화했습니다. 중단된 재생을 이어서 재개합니다.":L"대상 객체를 비활성화했습니다. 재생 상태는 유지됩니다.");
    return true;
}

bool Probe::setObjectsBehindDesktopIcons(std::set<ObjectId> ids,bool enabled) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (ids.empty() || closing_ || restoring_ || closeRequested_ || isolationEnabled_) return false;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    if (std::any_of(ids.begin(),ids.end(),[&](auto id) { return !indices.contains(id); })) return false;
    ids=placementOwners(ids);
    if (ids.empty()) return false;
    std::vector<std::pair<std::size_t,bool>> previous;
    for (auto id:ids) {
        const auto index=indices.at(id); const auto& object=sceneManager_.objects()[index];
        if (object.object.position!=ObjectPosition::Desktop) return false;
        if (object.object.behindDesktopIcons!=enabled) previous.emplace_back(index,object.object.behindDesktopIcons);
    }
    if (previous.empty()) return true;
    if (const auto& snapshot=sceneHistory_.acceptedSnapshot();snapshot && !snapshot->editModeEdits().groups.empty()) {
        const auto& index=snapshot->editGroupIndex();
        for (const auto& [objectIndex,_]:previous) {
            const auto group=index.outer(sceneManager_.objects()[objectIndex].id);
            if (!std::holds_alternative<edit_mode::EditGroupId>(group)) continue;
            const auto members=index.leaves(snapshot->editModeEdits().groups,group);
            if (!std::ranges::all_of(members,[&](ObjectId id){return ids.contains(id);})) {
                status(L"객체의 그룹을 먼저 해제하세요.");return false;
            }
        }
    }
    cancelDrag(); clearNormalHover(); setEditorHover({});
    for (const auto& [index,_]:previous) {
        sceneManager_.setBehindDesktopIcons(sceneManager_.objects()[index].id,enabled); sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
    }
    if (!synchronizeScene()) {
        for (const auto& [index,value]:previous) {
            sceneManager_.setBehindDesktopIcons(sceneManager_.objects()[index].id,value); sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
        }
        synchronizeScene(); fields(); status(L"바탕화면 아이콘 표시 순서를 변경하지 못했습니다."); return false;
    }
    fields(); saveState(); status(enabled?L"바탕화면 아이콘 보다 뒤에 표시: 켜짐":L"바탕화면 아이콘 보다 뒤에 표시: 꺼짐");
    return true;
}

std::optional<ObjectId> Probe::placementOwner(ObjectId id) const {
    const auto& registry=liveDetailSceneRegistry();
    if (registry.root && (id==registry.root || id==registry.backdrop)) return {};
    if (const auto content=detail_scene::contentAncestor(registry,sceneManager_.graph(),id)) return content;
    return menuOwner(sceneManager_.graph(),id);
}

std::set<ObjectId> Probe::placementOwners(const std::set<ObjectId>& ids) const {
    std::set<ObjectId> owners;
    for (auto id:ids) if (const auto owner=placementOwner(id)) owners.insert(*owner);
    return owners;
}

void Probe::preparePlacementDrag() {
    if (dragPlacementPrepared_) return;
    dragPlacementPrepared_=true; dragTransferred_=false;
}

void Probe::finishPlacementDrag(bool restore,bool deferPresentation) {
    resetDragSnapCandidates();
    if (!dragPlacementPrepared_) return;
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    const auto restorePosition=[&](ObjectId id,const Object& original) {
        if (!indices.contains(id)) return;
        auto current=sceneManager_.objects()[indices.at(id)].object;
        const auto* accepted=sceneHistory_.acceptedSnapshot()?sceneHistory_.acceptedSnapshot()->object(id):nullptr;
        const auto& position=accepted?accepted->transform:original;
        current.x=position.x;current.y=position.y;current.monitorId=position.monitorId;
        sceneManager_.setTransform(id,std::move(current)); sceneCache_.invalidateObject(id);
    };
    if (restore) for (const auto& [id,local]:groupDragLocal_) restorePosition(id,local);
    if (restore) {
        const auto& graph=sceneManager_.graph();
        const auto& snapshot=sceneHistory_.acceptedSnapshot();
        const auto find=[this](ObjectId id) { return sceneManager_.find(id); };
        for (const auto& [slot,original]:dragSlotPositionOriginals_) {
            const auto* live=activeSlotItemSizeBinding(graph,slot,find);
            const auto* accepted=snapshot?activeSlotItemSizeLink(*snapshot,graph,slot):&original;
            if (!live || !accepted || live->itemId!=original.itemId || accepted->itemId!=original.itemId) continue;
            auto restored=*live;
            restored.positionRatios=accepted->positionRatios;
            if (restored!=*live) sceneManager_.setSlotItemSizeLink(slot,std::move(restored));
        }
    }
    dragSlotPositionOriginals_.clear();
    dragPlacementPrepared_=false; dragTransferred_=false;
    if (!deferPresentation) synchronizeScene();
}

bool Probe::setObjectsDragEnabled(std::set<ObjectId> ids,bool dragEnabled) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (ids.empty() || closing_ || restoring_ || closeRequested_ || isolationEnabled_) return false;
    cancelDrag();
    std::vector<std::pair<std::size_t,bool>> previous;
    const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
    for (auto id:ids) {
        const auto found=hierarchy.indices.find(id);
        if (found==hierarchy.indices.end()) { status(L"드래그 활성화 설정의 대상 객체가 없어 적용하지 않았습니다."); return false; }
        const auto index=found->second;
        previous.emplace_back(index,sceneManager_.objects()[index].object.dragEnabled);
    }
    for (const auto& [index,_]:previous) {
        sceneManager_.setDragEnabled(sceneManager_.objects()[index].id,dragEnabled); sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
    }
    if (!synchronizeScene()) {
        for (const auto& [index,value]:previous) { sceneManager_.setDragEnabled(sceneManager_.objects()[index].id,value); sceneCache_.invalidateObject(sceneManager_.objects()[index].id); }
        synchronizeScene(); fields(); status(L"드래그 활성화 설정을 변경하지 못했습니다."); return false;
    }
    fields(); saveState();
    const auto& target=sceneManager_.objects()[previous.front().first];
    if (ids.size()==1 && target.slotGroup())
        status(dragEnabled?L"묶음 드래그를 활성화했습니다. 입력은 드래그 허용 설정을 따릅니다.":
            L"묶음 드래그를 비활성화했습니다. 편집 모드의 실행 객체 이동은 슬롯 정책을 따릅니다.");
    else if (ids.size()==1 && target.slot())
        status(dragEnabled?L"슬롯 드래그를 활성화했습니다. 입력 허용과 묶음 설정도 따릅니다.":
            L"슬롯 드래그를 비활성화했습니다. 실행 객체 이동은 편집 모드의 슬롯/묶음 정책을 따릅니다.");
    else status(dragEnabled?L"선택 객체의 드래그를 활성화했습니다. 입력은 드래그 허용 설정을 따릅니다.":L"선택 객체의 드래그를 비활성화했습니다. 클릭 허용과 좌표 입력은 유지됩니다.");
    return true;
}

bool Probe::setObjectsDragSnapAlways(const std::set<ObjectId>& ids,bool enabled) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (ids.empty() || closing_ || restoring_ || closeRequested_ || isolationEnabled_) return false;
    cancelDrag();
    const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
    std::vector<std::pair<std::size_t,bool>> previous;
    previous.reserve(ids.size());
    for (auto id:ids) {
        const auto found=indices.find(id);
        if (found==indices.end()) { status(L"드래그 스냅 설정의 대상 객체가 없어 적용하지 않았습니다."); return false; }
        previous.emplace_back(found->second,sceneManager_.objects()[found->second].object.dragSnapAlways);
    }
    for (const auto& [index,_]:previous) {
        sceneManager_.setDragSnapAlways(sceneManager_.objects()[index].id,enabled); sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
    }
    if (!synchronizeScene()) {
        for (const auto& [index,value]:previous) {
            sceneManager_.setDragSnapAlways(sceneManager_.objects()[index].id,value); sceneCache_.invalidateObject(sceneManager_.objects()[index].id);
        }
        synchronizeScene(); fields(); status(L"드래그 스냅 설정을 변경하지 못했습니다."); return false;
    }
    fields(); saveState();
    status(enabled?L"드래그 스냅 항상 사용: 1 · 일반 객체 이동에 적용합니다.":L"드래그 스냅 항상 사용: 0 · Shift로 사용할 수 있습니다.");
    return true;
}

bool Probe::setObjectComponent(ComponentType component,ComponentOperation operation,const ComponentValue& value,
    std::optional<std::int32_t> updateMs,std::optional<ObjectId> targetId) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (packWorkspace()) { status(L"프리셋에서는 에셋 컴포넌트를 변경할 수 없습니다. 에셋을 열어 새 개정으로 저장하세요."); return false; }
    if ((!targetId && !hasSelection()) || (targetId && !sceneManager_.find(*targetId)) ||
        closing_ || restoring_ || loading_ || isolationEnabled_) return false;
    const auto before=workspaceSnapshot();
    auto edit=editObjectComponent(before,targetId?*targetId:selected().id,component,operation,value,updateMs);
    if (FAILED(edit.code)) {
        status(edit.message.empty()?L"객체 컴포넌트 후보를 적용할 수 없습니다. "+hresultText(edit.code):edit.message); return false;
    }
    if (!edit.changed) return true;
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
    for (const auto& object:sceneManager_.objects()) if (object.basic.image && !object.basic.image->path.empty()) images[object.basic.image->path]=object.image();
    PreviewObjectPatch patch;
    const auto prepared=patch.prepare(edit.candidate,sceneManager_.objects(),sceneManager_.graph(),images,sceneManager_.imageVisuals());
    if (FAILED(prepared)) { status(L"컴포넌트의 표시 자원을 준비하지 못했습니다. "+hresultText(prepared)); return false; }
    auto metadata=edit.candidate.libraryMetadata;
    const auto selection=selectionManager_.ids(); const auto primary=hasSelection()?std::optional(selected().id):std::nullopt;
    const auto wasDirty=stateDirty_;
    sceneManager_.observeNextObjectId(edit.candidate.nextObjectId);
    const auto invalidate=[&] {
        if (patch.structural() || operation==ComponentOperation::SetEnabled ||
            componentDescriptor(component)->category==ComponentCategory::Custom) {
            sceneCache_.invalidateStructure(); editorRenderCache_.clear();
        }
        else for (const auto& [index,_]:patch.changed) {
            sceneCache_.invalidateObject(sceneManager_.objects()[index].id); sceneCache_.invalidateGeometry(sceneManager_.objects()[index].id);
        }
        sceneCache_.invalidateOutlines();
        clock_.invalidateSet(); presentation_.invalidate();
        // A typed component edit retains its exact object, including an
        // ordinary child under a Slot; interactive selection promotes owners.
        const auto& indices=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph()).indices;
        selectionManager_.setIds(selection);
        selectionManager_.setPrimaryIndex(primary && indices.contains(*primary)?indices.at(*primary):noSelection);
        projectStatusDirty_=true;
    };
    const auto rollback=[&] {
        patch.swapWith(sceneManager_); workspaceLibraryMetadata_.swap(metadata);
        bool restored=false;
        try {
            invalidate();
            resetHoverCalls();input_.clearHover();
            restored=synchronizeScene();
        } catch (...) {}
        if (!restored) stateWritable_=false;
    };
    patch.swapWith(sceneManager_); workspaceLibraryMetadata_.swap(metadata);
    try {
        invalidate();
        resetHoverCalls();input_.clearHover();
        if (!synchronizeScene()) { rollback(); status(L"컴포넌트 표시를 적용하지 못해 원래 장면을 유지했습니다."); return false; }
        selectionInformation(); fields(); actionFields(); highlightFields();
        projectEditSaveError_=S_OK; saveState();
        if (FAILED(projectEditSaveError_)) return false;
        status(edit.message); return true;
    } catch (...) {
        if (sceneHistory_.hasAdmittedSaveAfter(before.sceneId,before.generation)) {
            // An accepted cumulative writer owns durable completion/rollback.
            // Do not locally reverse a candidate it may already be publishing.
            status(L"컴포넌트 변경을 접수했습니다. 저장 완료 결과를 확인하세요."); return true;
        }
        rollback(); workspaceGeneration_=before.generation;
        sceneHistory_.setAccepted(before,images); stateDirty_=wasDirty;
        projectEditSaveError_=E_FAIL; status(L"컴포넌트 변경을 준비하지 못해 원래 장면을 유지했습니다."); return false;
    }
}
bool Probe::applyObjectPosition(ObjectPosition position) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    if (!hasSelection() || closing_ || restoring_ || closeRequested_ || isolationEnabled_) return false;
    const auto choice=static_cast<LRESULT>(position);
    if (choice<0 || choice>static_cast<LRESULT>(ObjectPosition::Topmost)) return false;
    cancelDrag();
    const auto id=selected().id;
    const auto found=std::find_if(sceneManager_.objects().begin(),sceneManager_.objects().end(),[=](const auto& object) { return object.id==id; });
    if (found==sceneManager_.objects().end()) return false;
    const auto previous=found->object.position;
    if (previous!=position) if (const auto& snapshot=sceneHistory_.acceptedSnapshot();
        snapshot && snapshot->editGroupIndex().parent(id)) {status(L"객체의 그룹을 먼저 해제하세요.");return false;}
    auto next=found->object; next.position=static_cast<ObjectPosition>(choice);
    sceneManager_.setTransform(id,std::move(next));
    sceneCache_.invalidateObject(found->id);
    if (!synchronizeScene()) {
        auto restored=found->object; restored.position=previous; sceneManager_.setTransform(id,std::move(restored));
        sceneCache_.invalidateObject(found->id); synchronizeScene(); fields(); status(L"Position 변경을 표시하지 못했습니다."); return false;
    }
    fields(); saveState(); status(L"선택 객체의 Position을 적용했습니다.");
    return true;
}

bool Probe::updatePlaybackSet() {
    if (!worldTransforms()) return false;
    const auto* draggedItems=items_.drag();
    return sceneManager_.updatePlaybackSet(clock_,sceneCache_,screen_,restorePendingRoots_,
        [&](ObjectId id) { forgetNormalHover(id); },
        [&](std::size_t index) {
            if (draggedItems && draggedItems->members.contains(sceneManager_.objects()[index].id))
                return presentation_.present(index) && presentation_.opacity(index)>0 && !presentation_.held(index);
            return sceneCache_.animatedImagePresented(index,presentation_);
        });
}

bool Probe::advanceAnimations(bool includeOffscreen) {
    const bool changed=updatePlaybackSet();
    return sceneManager_.advanceAnimations(clock_,sceneCache_,screen_,includeOffscreen,changed);
}

void Probe::synchronizePlaybackDriver(PresentationStart presentationStartedAt) {
    if (loopAdmissionFps_ && loopAdmissionFps_!=clock_.fps()) {
        // All existing FPS preview/commit/rollback callers converge here.
        // Retire native playback before acknowledging a lower sampling cap;
        // re-admission belongs to the next normal registry boundary.
        clearAnimationLoopBindings(ScenePresentation::Clock::now(),true);
        loopAdmissionFps_=clock_.fps();loopDisplayDirty_=true;loopRecoveryPending_=true;
    }
    if (!closing_) updatePlaybackSet();
    auto externalDue=indicatorBarNextDue_;
    const auto particleDue=particleSystem_.nextDeadline();
    if (particleDue && (!externalDue || *particleDue<*externalDue)) externalDue=particleDue;
    const bool animating=presentation_.animating();
    clock_.synchronizeDriver(closing_ || !desktopPlayback_.anyRunning(screen_),animating || indicatorBarTransitioning_ || slotHoverFramePending_,
        externalDue,animating?presentationStartedAt:std::nullopt);
}

void Probe::animationTick(WPARAM generation) {
    if (closing_ || !desktopPlayback_.anyRunning(screen_) || !clock_.ready(generation)) return;
    const auto now=std::chrono::steady_clock::now();
    const bool particleEnded=advanceParticleEffect(now,false);
    const bool clockChanged=clock_.sampleDueWallClocks(now);
    const bool barDue=indicatorBarNextDue_ && now>=*indicatorBarNextDue_;
    clock_.timerFired(generation,now);
    if (barDue) configureIndicatorBarSampler(indicatorBarTargets_);
    const bool gifChanged=advanceAnimations();
    const bool presentationChanged=presentation_.advance(now);
    const bool hoverChanged=advanceHoverReleases(now) || slotHoverFramePending_;
    const bool changed=clockChanged || gifChanged || presentationChanged || hoverChanged || indicatorBarTransitioning_ || particleEnded;
    if (presentationChanged && !(desktopPlayback_.restricted() && presentation_.changes().transform) &&
        !sceneResizeGesture_ && !clockChanged && !gifChanged && !hoverChanged && !indicatorBarTransitioning_ &&
        !particleEnded && !presentation_.changes().lifetime &&
        !(presentation_.changes().transform && !presentation_.animating()) &&
        !(presentation_.changes().inputGeometry && canRehitNormalHover() && hoverTargetChanged(*input_.hoverPoint())) &&
        patchPresentationVisuals()) {
        synchronizePlaybackDriver();
        return;
    }
    // Bar fractions are applied to copied render items after composition, so
    // their in-flight frames can reuse unchanged object compositions like GIFs.
    const bool runtimeFrameOnly=(gifChanged || indicatorBarTransitioning_ || particleEnded) &&
        !clockChanged && !presentationChanged && !hoverChanged;
    if (changed && !synchronizeScene(runtimeFrameOnly?SceneSync::RuntimeFrameOnly:SceneSync::Playback)) {
        setAnimationLoopBlocker(LoopBlocker::Device,true);
        cancelParticleEffect(false);
        if (renderer_) renderer_->flushComposition();
        clock_.configure(clock_.fps(), false);
        status(L"애니메이션 표시를 중단했습니다. GPU 자원을 다시 준비하려면 이미지를 선택하세요.");
    } else {
        if (renderer_ && renderer_->flushComposition()!=S_OK) cancelParticleEffect(false);
        synchronizePlaybackDriver();
    }
}

void Probe::applyProjectFps() {
#if WALLPAPER_HUD_STUDIO
    nativeFields_.commit(projectFps_);
#endif
}
bool Probe::setPlaybackSpeed(double value) {
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    auto* target=editableImageObject();
    if (!target || !target->basic.image->animation || !Playback::validSpeed(value)) {
        status(L"애니메이션 객체와 0~100 범위의 배속이 필요합니다."); return false;
    }
    advanceAnimations();
    const auto previous=*target->basic.image->animation;
    const auto now=std::chrono::steady_clock::now();
    auto next=previous;
    if (target->image()) next.advanceTo(now,*target->image());
    else next.updated=now;
    next.playback.speed=value;
    sceneManager_.setAnimationState(target->id,std::move(next));
    clock_.invalidateSet();
    if (!synchronizeScene()) {
        sceneManager_.setAnimationState(target->id,previous); clock_.invalidateSet(); synchronizeScene();
        status(L"배속 변경을 표시하지 못했습니다."); return false;
    }
    fields(); saveState(); status(L"객체 배속 "+editableNumber(value)+L" 적용 · 1 = 원래 속도, 0 = 일시 정지");
    return true;
}

void Probe::commitDrag() {
    if (sceneResizeGesture_) { cancelDrag(false); return; }
    const ObjectEditorMovePreviewEnd previewEnd{*this};
    if (presentation_.pointerUp(ScenePresentation::Clock::now(),ScenePresentation::PointerRelease::Cancel) && stateReady_ && !closing_ && !restoring_) synchronizeScene();
    if (items_.dragActive()) {
        finishItemDrag(true);
        if (!editingMode()) sceneCache_.releaseSelectionBounds();
        selectionManager_.clearMarqueeSnapshots();
        return;
    }
    dragSnapGuides_={};
    dragSnapPointer_.reset();
    input_.cancelClick();
    pendingReadOnlyClick_.reset();
    pendingDragSelection_.reset(); dragInputOwner_.reset();
    resetPointerSelectionGestures();
    const bool marquee=selectionManager_.marqueeActive(); selectionManager_.setMarqueeActive(false); selectionManager_.clearMarqueeRect();
    const bool moving=input_.dragActive(),moved=moving && input_.dragMoved();
    if (moving) input_.commitDrag();
    finishPlacementDrag(false);
    groupDragWorld_.clear(); groupDragLocal_.clear();
    // Mark the gesture committed before releasing capture: the synchronous
    // WM_CAPTURECHANGED must not restore the old parent/local coordinates.
    if (ownsSurface(GetCapture())) ReleaseCapture();
    if (moving) { dragFields(true); endIsolatedDrag(false); }
    if (marquee) { selectionInformation(); fields(); actionFields(); }
    if (marquee || moving) synchronizeSelection();
    if (moved) {
        const auto before=sceneHistory_.acceptedGeneration();
        saveState(editMode_);
        if (editMode_) noteCanvasTransformCommit(before);
    }
    if (marquee || moving) followSceneSelection();
    selectionManager_.clearMarqueeSnapshots();
    if (!editingMode()) sceneCache_.releaseSelectionBounds();
}

void Probe::cancelDrag(bool publishEditorSelection) {
    if (cancelingDrag_) return;
    if (!releasingLeftPointerCapture_ && leftPointerSelection_.objectEditorClick)
        previousObjectEditorClick_.reset();
    cancelingDrag_=true;
    struct Scope { bool& flag; ~Scope(){flag=false;} } scope{cancelingDrag_};
    const bool resizeCanceled=discardSceneResize();
    const bool animationCanceled=presentation_.pointerUp(ScenePresentation::Clock::now(),ScenePresentation::PointerRelease::Cancel);
    const auto finishEditor=[&] {
        cancelingDrag_=false;
        if (publishEditorSelection) flushObjectEditorCaptureSelection();
        else objectEditorCaptureDeferred_=false;
        if ((animationCanceled || resizeCanceled) && stateReady_ && !closing_ && !restoring_)
            synchronizeScene(resizeCanceled?SceneSync::EditorPreview:SceneSync::Full);
        queuePreparedEditModeChange();
    };
    if (items_.dragActive()) {
        finishItemDrag(false);
        if (!editingMode()) sceneCache_.releaseSelectionBounds();
        selectionManager_.clearMarqueeSnapshots();
        finishEditor();
        return;
    }
    dragSnapGuides_={};
    dragSnapPointer_.reset();
    input_.cancelClick();
    pendingReadOnlyClick_.reset();
    pendingDragSelection_.reset(); dragInputOwner_.reset();
    resetPointerSelectionGestures();
    const bool marquee=selectionManager_.marqueeActive(); selectionManager_.setMarqueeActive(false); selectionManager_.clearMarqueeRect();
    const bool moving=input_.dragActive();
    if (moving) {
        input_.cancelDrag();
        endCanvasTransformPreview();
        finishPlacementDrag(true);
    }
    groupDragWorld_.clear(); groupDragLocal_.clear();
    if (ownsSurface(GetCapture())) ReleaseCapture();
    const bool restoreMarquee=marquee && !selectionManager_.marqueePreview();
    if (restoreMarquee) changeSelection(selectionManager_.marqueePrevious(),{},true,true,editingMode());
    if (moving) { dragFields(true); endIsolatedDrag(true); }
    if (marquee || moving) synchronizeSelection();
    if (restoreMarquee || moving) followSceneSelection();
    selectionManager_.clearMarqueeSnapshots();
    if (!editingMode()) sceneCache_.releaseSelectionBounds();
    finishEditor();
}

void Probe::resetSceneInteraction(bool edit) {
    clearSlotItemMoveMode();
    previousObjectEditorClick_.reset();
    editorHover_={};
    normalHoverSurface_.reset();
    input_.clearHoverPoint();
    input_.clearHover();
    if (objectEditorSectionClipboard_ && (!edit || objectEditorSectionClipboard_->scene!=workspaceSceneId_ ||
        objectEditorSectionClipboard_->epoch!=workspaceEpoch_)) clearObjectEditorSectionClipboard();
    if (editMode_==edit) return;
    offscreenPlacementPending_.reset();
    offscreenPlacementDrafts_.clear();
    if (controls_) KillTimer(controls_,offscreenPlacementTimer);
    const auto before=sceneEffects();
    editMode_=edit;
    ++detailSceneRevision_;
    if (!edit) {
        clearEditModeClipboard();
        resetObjectEditorAppPickerCatalog();
    }
    const auto after=sceneEffects();
    if (before.clickAudio && !after.clickAudio) stopClickAudio();
    if (before.particles && !after.particles) particleSystem_.suspend(*this);
    if (before.animation && !after.animation) {
        indicatorBarDisplays_.clear();
        indicatorBarTransitioning_=false;
        airPreviousFractions_.clear();
        airEmptyUntil_.clear();
        if (loadingAirEmptyRequest_ && loadingAirEmptyRequest_->generation==generation_ && loader_) {
            loader_->cancel();
            ++generation_;
        }
        loadingAirEmptyRequest_.reset();
    }
}

void Probe::requestExitEditMode() {
    if (!editMode_ || closing_ || closeRequested_ || pendingEditModeCutPlacement_) return;
    if (objectEditorWindow_ && objectEditorWindow_->requestClose()) return;
    setEditMode(false);
}

void Probe::setEditMode(bool edit,std::optional<ObjectId> editTarget,std::optional<Point> sceneInputPoint) {
    if (closing_ || closeRequested_ || (!edit && pendingEditModeCutPlacement_)) return;
    if (!edit && objectLibraryPlacementRollback_) objectLibraryPlacementRollback_->editMode=false;
    if (!edit && libraryRollbackEditMode_) {
        // An explicit exit also applies if an in-flight scene change rolls back.
        libraryRollbackEditMode_.reset();
        refreshAssetPins();
    }
    if (edit==editMode_ || (edit && !canEditObjectWorkspace())) return;
    if (!edit) clearSceneButtonTooltip();
    if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
    cancelDrag(false);
    resetHoverCalls();
    const auto detail=edit?std::nullopt:activeDetailSceneId();
    auto thumbnail=detail?captureDetailSceneThumbnail(*detail):std::nullopt;
    if (!edit) {
        sceneHistory_.endObjectGroupSession();
        refreshAssetPins();
    }
    resetSceneInteraction(edit);
    // A normal-mode Desktop surface is passive. Take keyboard ownership from
    // the explicit menu gesture before publishing edit UI or warming WebView.
    if (edit && sceneInputPoint && !librarySceneBusy() && !uiFrozen_ && IsWindowEnabled(controls_))
        activateSceneInput(*sceneInputPoint);
    if (edit && (sceneHistory_.undoCount() || sceneHistory_.redoCount())) {
        sceneHistory_.clear();
        refreshAssetPins();
        refreshHistoryButtons();
    }
    if (!edit) resetObjectEditor(false);
    else try {
        ensureObjectEditorWindow();
        objectEditorWindow_->preload();
    } catch (...) {
        objectEditorWindow_.reset();
        try { HUD_LOG_EVENT(LogLevel::Error,"object_editor","prewarm_failed"); } catch (...) {}
    }
    try { HUD_LOG_EVENT(LogLevel::Info,"scene","editing_mode_changed",{{"edit",edit},{"sceneId",workspaceSceneId_}}); } catch (...) {}
    if (!edit) {
        const bool cancelIsolation=isolationEnabled_ || isolationPendingEnable_;
        isolationPendingEnable_=false;
        if (cancelIsolation) configureIsolation(false);
        resetStudioIsolationControl();
        editorRenderCache_.clear();
        selectionManager_.clearMarqueeSnapshots();
        sceneCache_.releaseSelectionBounds();
    }
    if (!edit && sceneInputFocus_ && GetForegroundWindow()==sceneInputFocus_) {
        if (IsWindowVisible(controls_) && !IsIconic(controls_) && IsWindowEnabled(controls_)) SetFocus(controls_);
        ShowWindow(sceneInputFocus_,SW_HIDE);
    }
    if (edit && editTarget) {
        auto targets=editGroupSelection(*editTarget);
        const auto primary=targets.contains(*editTarget)?*editTarget:editGroupDragAnchor(*editTarget);
        changeSelection(std::move(targets),primary,true,false);
        followSceneSelection();
    } else {
        if (edit) changeSelection(expandEditGroupSelection(selectionManager_.ids()),{},true,false);
        synchronizeSelection();
#if WALLPAPER_HUD_STUDIO
        refreshParticlePanel();
#endif
    }
    status(edit ? L"편집 모드 · 노출 객체 선택·드래그 · Ctrl: 추가 선택" : L"일반 모드 · 클릭: 실행");
    // A prepared library scene belongs to the operation that will accept or roll it back.
    if (!librarySceneBusy()) saveState();
    if (edit) {
        input_.requestHoverResume(true);
        queueSelectionRefresh();
    } else {
        queueInteractiveSave(true);
        if (thumbnail) queueDetailSceneThumbnail(std::move(*thumbnail));
    }
}

void Probe::failTrayRestart() {
    if (!std::exchange(restartOnClose_,false)) return;
    closeRequested_=libraryClosing_=false;
    stateUi(true);
    MessageBoxW(controls_,objectLibraryEnglish()?
        L"DMeloper's Wallpaper HUD could not save your changes. Resolve the save error before restarting.":
        L"변경을 저장하지 못했습니다. 저장 문제를 해결한 뒤 다시 시작하세요.",
        L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONWARNING);
}

void Probe::close(bool trayQuit) {
    if (closing_) return;
    if (trayQuit) restartOnClose_=false;
    const bool requestedTrayRestart=restartOnClose_;
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    if (trayQuit) trayQuitRequested_=true;
    const auto requestedAppUpdate=appUpdateHandoff_.has_value();
    if (appUpdateWork_) {
        appUpdateCloseDeferred_=true;
        appUpdateWorker_.request_stop();
    }
    if (publicCatalogWork_) {
        publicCatalogCloseDeferred_=true;
        publicCatalogWorker_.request_stop();
    }
    publicCatalogPreviewWorker_.request_stop();
    if (appUpdateWork_ || publicCatalogWork_) return;
    // Once the ordinary close path owns the request, its save flags track it.
    if (!requestedAppUpdate) trayQuitRequested_=false;
#elif WALLPAPER_HUD_STUDIO
    publicCatalogPreviewWorker_.request_stop();
    if (publicCatalogWork_) {
        if (trayQuit) trayQuitRequested_=true;
        publicCatalogCloseDeferred_=true;
        publicCatalogWorker_.request_stop();
        return;
    }
#endif
    finishObjectLibraryPreview();
    clearSceneButtonTooltip();
    clearObjectEditorGallery();
    if (libraryService_ && libraryService_->gallerySaveStatus()==S_FALSE) libraryService_->flushGalleryLayouts();
    try { HUD_LOG_EVENT(LogLevel::Info,"app","close_requested",{{"sceneId",workspaceSceneId_},{"dirty",stateDirty_}}); } catch (...) {}
    closeStudioEditors();
    cancelProjectPreviews(); cancelFpsPreview();
    input_.clearHoverPoint();
    receiveSavedStates();
    if (closing_ || (requestedTrayRestart && !restartOnClose_)) return;
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    if (requestedAppUpdate && !appUpdateHandoff_) return;
#endif
    if (interactivePreparation_ && !interactivePreparation_->idle()) {
        closeRequested_=true; status(L"마지막 이미지·텍스트 변경을 준비한 뒤 저장하고 종료합니다…"); return;
    }
    if (environmentQueue_.pending()) {
        libraryClosing_=true;
        dispatchEnvironment();
        if (libraryClosing_) status(L"환경 저장을 마친 뒤 종료합니다…");
        return;
    }
    if (libraryService_ && !libraryService_->idle()) {
        libraryClosing_=true; status(L"라이브러리 저장을 마친 뒤 종료합니다…"); return;
    }
    if (libraryService_) {
        const auto gallerySave=libraryService_->gallerySaveStatus();
        if (FAILED(gallerySave)) {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
            if (appUpdateHandoff_) { rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED"); return; }
#endif
            const auto choice=MessageBoxW(controls_,
                L"이미지 보관함 변경을 저장하지 못했습니다. 변경은 유지되어 있습니다.\n\n다시 시도하거나 종료를 취소하세요.",
                L"DMeloper's Wallpaper HUD · 저장 확인",MB_RETRYCANCEL|MB_ICONWARNING);
            if (choice!=IDRETRY) { restartOnClose_=closeRequested_=false; return; }
        }
        if (gallerySave!=S_OK && libraryService_->flushGalleryLayouts()) {
            libraryClosing_=true; status(L"이미지 보관함 변경을 저장한 뒤 종료합니다…"); return;
        }
    }
    bool captureSettings=settingsWindow_ && settingsWindow_->isOpen();
    bool keepSettingsOpenForApproval=false;
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    keepSettingsOpenForApproval=requestedAppUpdate;
    captureSettings=captureSettings && (!keepSettingsOpenForApproval || !appUpdateNavigationQueued_);
    if (captureSettings && keepSettingsOpenForApproval) appUpdateNavigationQueued_=true;
#endif
    if (captureSettings) {
        presetUpload_.reset();
        settingsSceneInventory_.reset();
        settingsNavigation_=settingsWindow_->navigation();
        if (!keepSettingsOpenForApproval) settingsWindow_->close();
        if (libraryService_) {
            libraryClosing_=true;
            queueNavigation(settingsNavigation_);
            return;
        }
    }
    cancelDrag();
    if (sceneHistory_.interactiveDirty() && FAILED(sceneHistory_.interactiveSaveError())) {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        if (appUpdateHandoff_) { rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED"); return; }
#endif
        const auto choice=MessageBoxW(controls_,
            L"마지막 변경을 저장하지 못했습니다. 현재 화면은 유지되어 있습니다.\n\n"
            L"다시 시도하거나 종료를 취소하세요.",
            L"DMeloper's Wallpaper HUD · 저장 확인",MB_RETRYCANCEL|MB_ICONWARNING);
        if (choice==IDRETRY) {
            if (sceneHistory_.retryInteractiveSave(GetTickCount64())) { closeRequested_=true; queueInteractiveSave(true); }
            else { restartOnClose_=closeRequested_=false; status(L"외부 변경·복구 필요 상태를 해결한 뒤 저장하세요. 화면 변경은 유지합니다."); }
            return;
        }
        restartOnClose_=closeRequested_=false; return;
    }
    if (state_ && stateDirty_ && stateWritable_ && !restoring_) {
        closeRequested_=true;
        stateUi(false);
        status(L"object를 저장한 뒤 종료합니다…");
        if (!uiFrozen_) { queueStateSave(); queueInteractiveSave(true); }
        return;
    }
    if (state_ && stateDirty_ && !stateWritable_) {
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        if (appUpdateHandoff_) { rejectAppUpdateShutdown("APP_UPDATE_SAVE_FAILED"); return; }
#endif
        if (restartOnClose_) { failTrayRestart(); return; }
        if (sceneHistory_.interactiveDirty()) {
            closeRequested_=false;
            MessageBoxW(controls_,L"변경을 저장할 수 없습니다. 저장 문제를 해결한 뒤 다시 종료하세요.",
                L"DMeloper's Wallpaper HUD · 저장 확인",MB_OK|MB_ICONWARNING);
            return;
        }
        if (MessageBoxW(controls_,L"저장 파일을 읽지 못해 현재 변경을 저장할 수 없습니다.\n저장하지 않고 종료하시겠습니까?",
                        L"DMeloper's Wallpaper HUD · 저장 확인",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
    }
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    if (!permitAppUpdateShutdown()) return;
#endif
    closing_ = true;
    clearObjectEditorSectionClipboard();
    clearEditModeClipboard();
    resetObjectEditorAppPickerCatalog();
    clearAnimationLoopBindings(ScenePresentation::Clock::now(),false);
    presentation_.setLoopBlocker(LoopBlocker::Device,true,ScenePresentation::Clock::now());
    audio_.requestStop();
    audioBindings_.clear();
    cancelParticleEffect(false);
    if (renderer_) renderer_->releaseParticleEffect(false);
    particleSystem_.reset(*this);
    try { HUD_LOG_EVENT(LogLevel::Info,"app","closing",{{"sceneId",workspaceSceneId_}}); } catch (...) {}
    if (indicatorBarSampler_) indicatorBarSampler_->stop();
    indicatorBarFlight_.reset();indicatorBarNextDue_.reset();
    sceneHistory_.clear();
    {
        const auto root=stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path();
        registerProfileResources(root,"scene.undo",{});
    }
    KillTimer(controls_,desktopRetryTimer);
    KillTimer(controls_,trayRetryTimer);
    trayRetryAttempts_=0;
    KillTimer(controls_,desktopStackConfirmTimer);
    KillTimer(controls_,desktopIconRetryTimer);
    KillTimer(controls_,interactiveSaveTimer);
    KillTimer(controls_,sceneSettingsRefreshTimer);
    presetUpload_.reset();
    settingsSceneInventory_.reset();
    if (interactivePreparation_) interactivePreparation_->stop();
    desktopWatch_.reset();
    desktopPlayback_.unbind();
    pendingDesktopMenuRetarget_.reset();
    desktopIconLookup_.reset();
    resetObjectEditor();
    if (settingsWindow_) settingsWindow_->close();
    if (trayCreated_) {
        NOTIFYICONDATAW tray{sizeof(tray)}; tray.hWnd=controls_; tray.uID=trayIconId;
        Shell_NotifyIconW(NIM_DELETE,&tray);
        trayCreated_=false;
        trayVersion4_=false;
        trayRelease_.reset();
    }
    if (trayIcon_) { DestroyIcon(trayIcon_); trayIcon_=nullptr; }
    clock_.configure(clock_.fps(), false);
    KillTimer(controls_, smokeTimer);
    for (unsigned index=0;index<DesktopSurfaceSystem::hostCount;++index)
        if (const auto window=desktopSurfaces_.hostWindow(index)) ShowWindow(window,SW_HIDE);
    selectionOverlay_.hide(desktopSurfaces_.selectionWindow());
    editModeOverlay_.hide();
    if (sceneInputFocus_) DestroyWindow(sceneInputFocus_);
    for (unsigned index=0;index<layerInputs_.size();++index) {
        const auto window=desktopSurfaces_.layerInputWindow(index);
        layerInputs_[index].hide(window);
        if (IsWindow(window)) DestroyWindow(window);
        desktopSurfaces_.setLayerInputWindow(index,nullptr);
    }
    for (auto window : children_) EnableWindow(window, FALSE);
    status(L"이미지 작업을 정리하고 종료합니다…");
    // Keep processing messages while WIC finishes; no UI-thread join on I/O.
    stopHostWorkers();
    finishClose();
}

void Probe::finishClose() {
    if (!closing_ || !hostWorkersStopped() || !audio_.stopped()) return;
    releaseHostWorkers();
    objectEditorWindow_.reset();
    settingsWindow_.reset(); libraryService_.reset();
    presentation_.clear();
    renderer_.reset();
    selectionOverlay_.hide(desktopSurfaces_.selectionWindow());
    editModeOverlay_.hide();
    if (IsWindow(desktopSurfaces_.selectionWindow())) DestroyWindow(desktopSurfaces_.selectionWindow());
    for (unsigned index=0;index<DesktopSurfaceSystem::hostCount;++index)
        if (const auto window=desktopSurfaces_.hostWindow(index);IsWindow(window)) DestroyWindow(window);
    DestroyWindow(controls_);
}

#if !WALLPAPER_HUD_STUDIO
void Probe::startSmoke() {}
void Probe::finishSmoke(bool,std::wstring) {}
bool Probe::handleStudioDecodeProbe(const std::shared_ptr<const DecodedImage>&) { return false; }
#endif
LRESULT CALLBACK Probe::controlsProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    Probe* app = reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        app = static_cast<Probe*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        app->controls_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(window, message, wp, lp);
    try { return app->controlsMessage(message, wp, lp); }
    catch (...) {
        app->status(L"검증 처리 중 오류가 발생했습니다. 종료 후 다시 실행하세요.");
        if (!app->smokeImage_.empty()) app->finishSmoke(false, L"unhandled native exception");
        return 0;
    }
}

LRESULT CALLBACK Probe::imageProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    Probe* app = reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        app = static_cast<Probe*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(window, message, wp, lp);
    try { return app->imageMessage(window,message, wp, lp); }
    catch (...) { app->cancelDrag(); return 0; }
}

LRESULT Probe::controlsMessage(UINT message, WPARAM wp, LPARAM lp) {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_ && (message==trayMessage ||
        (taskbarCreatedMessage && message==taskbarCreatedMessage))) return 0;
#endif
    if (sceneHistory_.traversalPending() && (message==WM_COMMAND || message==WM_CONTEXTMENU || message==WM_KEYDOWN || message==WM_DROPFILES)) return 0;
    if (taskbarCreatedMessage && message==taskbarCreatedMessage) {
        if (!closing_) {
            desktopRetryAttempts_=0; invalidateDesktopIcons();
            desktopParent_={};
            queueDesktopRefresh();
            // Explorer also discarded our notification-area icon.
            trayCreated_=false;
            KillTimer(controls_,trayRetryTimer);
            trayRetryAttempts_=0;
            trayVersion4_=false;
            trayRelease_.reset();
            if (smokeImage_.empty()) createTray();
        }
        return 0;
    }
    if (const auto result=studioControlQuery(message,wp,lp)) return *result;
    // SendMessage from another process can enter during SetWindowText/EnableWindow.
    // Readiness means the entire restoration handler has finished, including drafts.
    struct UiWork { unsigned& depth; UiWork(unsigned& value):depth(value) { ++depth; } ~UiWork() { --depth; } } work{uiWorkDepth_};
    if (message==editModeOverlayEvent) {
        if (closing_ || closeRequested_) return 0;
        switch (static_cast<EditModeOverlay::Event>(wp)) {
        case EditModeOverlay::Event::ExitRequested:
            requestExitEditMode();
            break;
        case EditModeOverlay::Event::PositionChanged:
            if (const auto& position=editModeOverlay_.editBannerPosition();position)
                queueSettingField({{"field",editModePanelPositionField},{"internal",true},{"value",{
                    {"monitorId",libraryUtf8(position->monitorId)},{"x",position->offset.x},{"y",position->offset.y}}}});
            break;
        }
        return 0;
    }
    if (const auto result=studioControlMessage(message,wp,lp)) return *result;
    switch (message) {
    case audioReady: receiveAudioResults(); return 0;
    case audioStopped: receiveAudioResults(); finishClose(); return 0;
    case settingsIntent: {
        std::unique_ptr<nlohmann::json> command(reinterpret_cast<nlohmann::json*>(lp));
        if (command && !closing_) {
            try { settingsCommand(std::move(*command),true); }
            catch (...) { libraryMessage_=L"요청을 처리하지 못했습니다."; updateSettings(); }
        }
        return 0;
    }
    case libraryReady: receiveLibrary(); return 0;
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
    case publicCatalogReady: receivePublicCatalogWork(); return 0;
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    case appUpdateReady: receiveAppUpdateWork(); return 0;
#endif
    case trayMessage: handleTrayNotification(wp,lp); return 0;
    case WM_COMMAND:
        if (LOWORD(wp)==libraryOpenId) openSettings();
        return 0;
    case imageReady: receiveImage(); return 0;
    case indicatorBarReady:
        if (indicatorBarSampler_) if (auto result=indicatorBarSampler_->take()) {
            if (indicatorBarFlight_ && result->generation==indicatorBarFlight_->generation) {
                const auto flight=std::move(*indicatorBarFlight_);
                indicatorBarFlight_.reset();
                bool outputChanged=false;
                if (flight.sceneId==workspaceSceneId_ && flight.epoch==workspaceEpoch_) {
                    const auto sampledAt=std::chrono::steady_clock::now();
                    for (const auto& [id,drive]:flight.drives) {
                        const auto* object=sceneManager_.find(id);
                        const auto found=indicatorBarSamples_.find(id);
                        if (!object || !object->custom.indicatorBar ||
                            object->custom.indicatorBar->drive!=drive ||
                            found==indicatorBarSamples_.end() || !found->second.pending ||
                            found->second.config!=*object->custom.indicatorBar ||
                            found->second.updateMs!=object->object.updateMs) continue;
                        auto& state=found->second;
                        const auto before=indicatorBarFraction(*object->custom.indicatorBar,
                            state.snapshot?&*state.snapshot:nullptr);
                        if (const auto sample=result->samples.find(drive);sample!=result->samples.end())
                            state.snapshot=sample->second;
                        else state.snapshot.reset();
                        state.attempted=true;state.pending=false;state.sampledAt=sampledAt;
                        outputChanged=outputChanged || before!=indicatorBarFraction(*object->custom.indicatorBar,
                            state.snapshot?&*state.snapshot:nullptr);
                    }
                }
                if (!closing_ && stateReady_ && !restoring_) {
                    configureIndicatorBarSampler(indicatorBarTargets_);
                    if (outputChanged) { synchronizeScene();refreshProjectStatus(); }
                    else synchronizePlaybackDriver();
                }
            }
        }
        return 0;
    case playbackReady: animationTick(wp); return 0;
    case fullscreenPlaybackChanged:
        if (!desktopPlayback_.deferRefresh()) refreshDesktopPlayback();
        return 0;
    case assetCollectionReady: if (!closing_) refreshAssetPins(); return 0;
    case objectEditorAppPickerReady: receiveObjectEditorAppPicker(); return 0;
    case stateLoaded: receiveState(); return 0;
    case stateSaved:
        receiveSavedStates(); isolationReadiness(); return 0;
    case stateStopped:
        stateStopped_=true; finishClose(); return 0;
    case launchReady:
        if (action_.hasWorker()) if (auto result = action_.takeResult()) {
            action_.finish();
            try { HUD_LOG_EVENT(FAILED(result->code)?LogLevel::Error:LogLevel::Info,"action","launch_completed",
                {{"objectId",result->objectId},{"accepted",result->accepted},
                    {"hresult",static_cast<std::int32_t>(result->code)},
                    {"errorCode",FAILED(result->code)?"ACTION_LAUNCH_FAILED":""}}); } catch (...) {}
            if (!closing_ && !restoring_ && !closeRequested_) {
                const auto prefix = L"object " + std::to_wstring(result->objectId+1) + L" · ";
                status(SUCCEEDED(result->code) ?
                    prefix + L"실행 요청 전달 완료 (" + std::to_wstring(result->accepted) + L"개)" :
                    prefix + result->error + L" " + hresultText(result->code) +
                        (result->accepted ? L" · 앞선 요청 " + std::to_wstring(result->accepted) + L"개는 이미 전달했습니다." : L""));
            }
        }
        return 0;
    case launchStopped:
        action_.notifyWorkerStopped();
        finishClose();
        return 0;
    case loaderStopped:
        loaderStopped_ = true;
        finishClose();
        return 0;
    case offscreenPlacementReady:
        showOffscreenPlacementPrompt();
        return 0;
    case WM_TIMER:
        if (wp==fullscreenPlaybackTimer) { desktopPlayback_.cancelRefresh();refreshDesktopPlayback();return 0; }
#if WALLPAPER_HUD_STUDIO || HUD_DISTRIBUTION_BUILD
        if (wp==publicCatalogTimer) { receivePublicCatalogWork(); return 0; }
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
        if (wp==appUpdateTimer) { receiveAppUpdateWork(); return 0; }
#endif
        if (wp==offscreenPlacementTimer) {
            KillTimer(controls_,offscreenPlacementTimer);
            showOffscreenPlacementPrompt();
            return 0;
        }
        if (wp==sceneButtonTooltipTimer) { updateSceneButtonTooltipVisibility(); return 0; }
        if (wp==canvasTransformPreviewTimer) {
            if (canvasTransformPreviewQueued_) publishCanvasTransformPreview();
            return 0;
        }
        if (wp==sceneSettingsRefreshTimer) {
            if (sceneSettingsRefreshPending_ && !closing_) flushSceneSettingsRefresh();
            return 0;
        }
        if (wp==interactiveSaveTimer) {
            queueInteractiveSave(); finishInteractiveBarrier();
            return 0;
        }
        if (wp==desktopRetryTimer) { queueDesktopRefresh(); return 0; }
        if (wp==trayRetryTimer) {
            KillTimer(controls_,trayRetryTimer);
            if (trayRetryAttempts_ && !closing_ && !trayCreated_) createTray();
            return 0;
        }
        if (wp==desktopIconRetryTimer) {
            KillTimer(controls_,desktopIconRetryTimer);
            if (std::exchange(desktopIconRetryQueued_,false) && !closing_) synchronizeSelectionInput();
            return 0;
        }
        if (wp==desktopStackConfirmTimer) {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
            if (isolatedDesktopForTests_) return 0;
#endif
            KillTimer(controls_,desktopStackConfirmTimer);
            editModeOverlay_.restack();
            if (!closing_ && IsWindowVisible(desktopSurfaces_.selectionWindow()))
                positionDesktopSurface(desktopSurfaces_.selectionWindow());
            return 0;
        }
        return handleHostSmokeTimer(wp);
    case interactivePreparedMessage:
        receiveInteractivePreparation(); resumeEditModePreparation(); return 0;
    case WM_TIMECHANGE:
        clock_.invalidateWallClock();
        if (!closing_ && stateReady_ && !restoring_) synchronizeScene();
        return 0;
    case WM_POWERBROADCAST:
        if (desktopPlayback_.displayPower(wp,lp)) { refreshDesktopPlayback();return TRUE; }
        if (wp==PBT_APMSUSPEND) {
            desktopPlayback_.systemSuspended(true);refreshDesktopPlayback();
            setAnimationLoopBlocker(LoopBlocker::Power,true);audio_.suspend();return TRUE;
        }
        // The user-present notification follows the automatic resume.
        // Display power changes still arrive through the independent setting notice above.
        if (wp==PBT_APMRESUMESUSPEND) return TRUE;
        if (wp==PBT_APMRESUMEAUTOMATIC) {
            desktopPlayback_.systemSuspended(false);refreshDesktopPlayback();
            audio_.resumeFromSuspend();
            setAnimationLoopBlocker(LoopBlocker::Power,false);
            invalidateAnimationLoopAdmission(true);
            clock_.invalidateWallClock();
            if (!closing_ && stateReady_ && !restoring_) synchronizeScene();
            return TRUE;
        }
        break;
    case WM_SETTINGCHANGE:
        if (!closing_) {
            editOverlayDark_.reset();
            if (!detail_scene::automaticEntranceAllowed()) presentation_.finishAutomaticEntrances();
            invalidateAnimationLoopAdmission(true);
            clock_.invalidateWallClock();
            if (stateReady_ && !restoring_) synchronizeScene();
            if (trayCreated_) createTray();
            invalidateDesktopIcons();
            editModeOverlay_.invalidateWorkArea();
            appbarHolesDirty_=true; desktopGeometryDirty_=true; queueDesktopRefresh();
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (!closing_) invalidateAnimationLoopAdmission(true);
        if (!closing_ && trayCreated_) createTray();
        if (!closing_) {
            invalidateDesktopIcons();
            editModeOverlay_.invalidateWorkArea();
            desktopGeometryDirty_=true; queueDesktopRefresh();
        }
        return 0;
    case desktopChanged: recoverDesktopSurfaces(); return 0;
    case desktopIconsReady: receiveDesktopIcons(); return 0;
    case desktopMenuRetargetReady: return imageMessage(controls_,message,wp,lp);
    case WM_WINDOWPOSCHANGED:
        if (const auto position=reinterpret_cast<const WINDOWPOS*>(lp);
            position && (position->flags&(SWP_SHOWWINDOW|SWP_HIDEWINDOW))) {
            // WM_SHOWWINDOW arrives before WS_VISIBLE is committed. A posted
            // refresh can otherwise run early and reopen the edit surface.
            if (position->flags&SWP_HIDEWINDOW) selectionOverlay_.hide(desktopSurfaces_.selectionWindow());
            queueSelectionRefresh(true);
        }
        break;
    case WM_MOVE: case WM_SIZE:
        if (!closing_) synchronizeSelection();
        break;
    case WM_SHOWWINDOW:
        if (!wp) selectionOverlay_.hide(desktopSurfaces_.selectionWindow());
        break;
    case WM_ENABLE:
        if (!wp) { clearNormalHover(); selectionOverlay_.hide(desktopSurfaces_.selectionWindow()); }
        queueSelectionRefresh(true);
        break;
    case windowInputRefresh:
        if ((!settingsWindow_ || !settingsWindow_->isOpen()) && libraryBusyAction_!="objectLibrary.save") {
            finishObjectLibraryPreview();
            if (libraryBusyAction_!="objectLibrary.save") objectLibrarySavePrompt_.reset();
        }
        if (!objectEditorVisible()) {
            clearObjectEditorAppPicker();
            clearObjectEditorImageStylePreview();
            clearObjectEditorRotationPreview();
            if (objectEditorGallery_) objectEditorGallery_->viewOpen=false;
            if (objectEditorGallery_ && objectEditorGallery_->attached) {
                detachObjectEditorGallery();
                if (libraryService_) libraryService_->flushGalleryLayouts();
                queueInteractiveSave(true);
            }
        } else if (objectEditorFormPreviewDeferred_ && (!objectEditorGallery_ || !objectEditorGallery_->viewOpen)) {
            refreshObjectEditor(true);
        }
        if (!closing_) synchronizeSelectionInput();
        return 0;
    case loopHostRefresh:
        loopHostRefreshQueued_=false;
        refreshAnimationLoopHosts();
        return 0;
    case selectionRefresh:
        selectionRefreshQueued_=false;
        if (std::exchange(selectionRefreshAppbars_,false)) appbarHolesDirty_=true;
        if (!closing_) {
            PresentationStart hoverStartedAt;
            const auto hoverChanged=resumePointerHover(hoverStartedAt);
            synchronizeSelection(hoverChanged?SceneSync::Hover:SceneSync::Full,hoverStartedAt);
            finishObjectLibraryPreview();
            resumeEditModePreparation();
            resumeInstalledPrefabPlacement();
        }
        return 0;
    case WM_ACTIVATEAPP:
        if (!wp) {
            clearSlotItemMoveMode();
            clearNormalHover(); suspendEditorHover(); cancelDrag();
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
            if (!isolatedDesktopForTests_) {
#endif
            for (const auto surface:{0u,desktopFrontSurface})
                if (IsWindowVisible(desktopSurfaces_.hostWindow(surface)))
                    positionDesktopSurface(desktopSurfaces_.hostWindow(surface),surface==desktopFrontSurface?&desktopParent_:nullptr);
            if (IsWindowVisible(desktopSurfaces_.selectionWindow())) positionDesktopSurface(desktopSurfaces_.selectionWindow());
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
            }
#endif
        }
        break;
    case WM_DPICHANGED: {
        if (!closing_ && trayCreated_) createTray();
        invalidateDesktopIcons();
        queueDesktopRefresh();
        if (uiFrozen_) { deferredLayout_ = true; if (!closing_) { desktopGeometryDirty_=true; queueDesktopRefresh(); } return 0; }
        auto bounds = reinterpret_cast<RECT*>(lp);
        SetWindowPos(controls_, nullptr, bounds->left, bounds->top,
                      bounds->right - bounds->left, bounds->bottom - bounds->top,
                      SWP_NOZORDER | SWP_NOACTIVATE);
        if (studioValidationLive()) layout(true);
        if (!closing_) { desktopGeometryDirty_=true; queueDesktopRefresh(); }
        return 0;
    }
    case WM_CLOSE:
        if (studioValidationFixture()) close();
#if WALLPAPER_HUD_STUDIO
        else hideStudioValidation();
#endif
        return 0;
    case WM_DESTROY:
        clearSceneButtonTooltip();
        if (const auto tooltip=std::exchange(sceneButtonTooltip_,nullptr)) DestroyWindow(tooltip);
        PostQuitMessage(exitCode_); return 0;
    }
    return DefWindowProcW(controls_, message, wp, lp);
}

LRESULT Probe::imageMessage(HWND window,UINT message, WPARAM wp, LPARAM lp) {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_ && (message==WM_CONTEXTMENU || message==WM_MOUSEACTIVATE || message==WM_SETCURSOR))
        return message==WM_MOUSEACTIVATE?MA_NOACTIVATE:0;
#endif
    switch (message) {
    case WM_MOUSELEAVE: case WM_NCDESTROY:
        clearSceneButtonTooltip(window); break;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_CONTEXTMENU:
    case WM_CANCELMODE: case WM_CAPTURECHANGED: case WM_KILLFOCUS:
        clearSceneButtonTooltip(); break;
    }
    if (ignoreSceneInputKey(window,message,lp)) return 0;
    if (sceneHistory_.traversalPending() && ((message>=WM_MOUSEFIRST && message<=WM_MOUSELAST) ||
        message==WM_CONTEXTMENU || message==WM_KEYDOWN || message==WM_KEYUP || message==WM_DROPFILES)) return 0;
    if (message==WM_NCDESTROY) {
        if (window==sceneInputFocus_) sceneInputFocus_=nullptr;
        for (unsigned index=0;index<layerInputs_.size();++index) if (window==desktopSurfaces_.layerInputWindow(index)) {
            layerInputs_[index].invalidate(); desktopSurfaces_.setLayerInputWindow(index,nullptr);
        }
        for (const auto surface:{0u,desktopFrontSurface}) if (window==desktopSurfaces_.hostWindow(surface)) {
            desktopSurfaces_.retireWindow(window); desktopSurfaces_.clearHost(surface); desktopSurfaces_.clearInputRegions(surface);
            selectionOverlay_.hide(desktopSurfaces_.selectionWindow());
            queueDesktopRefresh();
        }
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        return DefWindowProcW(window,message,wp,lp);
    }
    // Window procedures inherit the receiving HWND's context. Keep the model,
    // controller and shared renderer in physical PMv2 coordinates instead.
    ScopedDesktopDpiContext sceneDpi(controls_);
    if ((leftPointerSelection_.active && !pointerGestureCurrent(leftPointerSelection_)) ||
        (rightPointerSelection_.active && !pointerGestureCurrent(rightPointerSelection_)) ||
        (sceneResizeGesture_ && !sceneResizeGestureCurrent(*sceneResizeGesture_))) cancelDrag();
    const bool libraryBlocksInput=sceneInputBlockedByLibrary();
    if (libraryBlocksInput && message>=WM_MOUSEFIRST && message<=WM_MOUSELAST) {
        clearSceneButtonTooltip();
        previousObjectEditorClick_.reset();
        if (input_.actualDrag() && !items_.dragActive()) endCanvasTransformPreview();
        // A writer may start after the press. Cancel the old gesture on
        // release without applying it against the scene being written.
        if (editMode_ && (message==WM_LBUTTONUP || message==WM_RBUTTONUP) &&
            (editModePointerActive() || ownsSurface(GetCapture()))) cancelDrag();
        return 0;
    }
    if (libraryBlocksInput && (message==WM_KEYDOWN || message==WM_CONTEXTMENU)) return 0;
    auto pointer=[&] {
        // Queued input carries the screen position from its timestamp. This
        // stays stable even when the host moved after the event was queued.
        if (InSendMessageEx(nullptr)==ISMEX_NOSEND) {
            const auto position=static_cast<LPARAM>(GetMessagePos());
            return Point{double(GET_X_LPARAM(position)),double(GET_Y_LPARAM(position))};
        }
        // A sent message has no queued pointer position; use its client point.
        const auto point=desktopClientToPhysical(window,{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
        return point?Point{double(point->x),double(point->y)}:Point{};
    };
    const auto updateMarqueePreview=[&](Point point) {
        const auto& gesture=leftPointerSelection_;
        if (!gesture.marqueeOrigin || !pointerGestureCurrent(gesture)) return;
        if (exceedsPointerDragThreshold(*gesture.marqueeOrigin,point,gesture.dragThreshold)) {
            InputSystem::PresentedHit presentedHit;
            const auto hit=input_.clickActive()?hitEditInput(point,presentedHit):std::nullopt;
            if (!input_.clickMatches(hit?std::optional(sceneManager_.objects()[presentedHit.owner].id):std::nullopt)) {
                if (!selectionManager_.marqueeActive()) beginMarquee(*gesture.marqueeOrigin,gesture.modifier,true);
                return;
            }
        }
        if (selectionManager_.marqueeActive()) {
            selectionManager_.setMarqueeActive(false);
            selectionManager_.clearMarqueeRect();
            selectionManager_.clearMarqueeSnapshots();
            synchronizeScene();
        }
    };
    const auto clearEmptyRightClickSelection=[&] {
        if (closing_ || restoring_ || closeRequested_ || isolationEnabled_ || uiFrozen_ ||
            input_.contextMenuOpen() || input_.dragActive() || input_.clickActive() ||
            selectionManager_.marqueeActive() || !IsWindowEnabled(controls_)) return;
        const bool sceneSelected=!selectionManager_.ids().empty();
        if (!sceneSelected && !studioHasSelection()) return;
        if (sceneSelected) changeSelection({});
        followSceneSelection();
    };
    const auto clearSlotItemMoveModeOutsideHit=[&](const InputSystem::PresentedHit* hit) {
        if (!slotItemMoveMode_) return;
        if (hit) {
            const auto id=sceneManager_.objects()[hit->physical].id;
            if (id==slotItemMoveMode_->displayedSlot || id==slotItemMoveMode_->item) return;
        }
        clearSlotItemMoveMode();
    };
    const auto clearSlotItemMoveModeOutsidePoint=[&](Point point) {
        if (!slotItemMoveMode_) return;
        InputSystem::PresentedHit hit;
        clearSlotItemMoveModeOutsideHit(hitEditInput(point,hit)?&hit:nullptr);
    };
    const auto openDesktopMenu=[&](POINT point) {
        if (closing_ || restoring_ || closeRequested_ || isolationEnabled_ || uiFrozen_ ||
            input_.contextMenuOpen() || input_.dragActive() || input_.clickActive() ||
            selectionManager_.marqueeActive() || !IsWindowEnabled(controls_)) return;
        if (editingMode()) clearEmptyRightClickSelection();
        {
            input_.setContextMenuOpen(true);
            struct FinishMenu {
                InputSystem& input;
                ~FinishMenu() { input.setContextMenuOpen(false); }
            } finish{input_};
            showDesktopContextMenu(controls_,point,&canvasMenuRetarget_);
        }
        queueSelectionRefresh();
    };
    const auto dispatchContextMenu=[&](HWND surface,Point point,bool keyboard,bool retargeted) -> LRESULT {
        if (!keyboard && rightMenuConsumed_) return 0;
        std::optional<ObjectId> menuTarget,menuSurface;
        bool exactHierarchyPick=false,groupBody=false;
        const auto publicGroupFor=[&](ObjectId id) {
            const auto& objects=sceneManager_.objects();
            const auto& graph=sceneManager_.graph();
            const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
            return publicObjectGroupSelectionOwner(objects,graph,hierarchy.indices,id);
        };
        if (keyboard) {
            if (!hasSelection() || ownsSurface(GetCapture())) return 0;
            menuTarget=selected().id;exactHierarchyPick=editingMode();
            const auto world=worldTransforms(); if (!world) return 0;
            const auto& objects=sceneManager_.objects();
            const auto& graph=sceneManager_.graph();
            const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
            auto index=selectionManager_.primaryIndex();
            if (const auto group=publicGroupFor(*menuTarget)) {
                index=hierarchy.indices.at(*group);
                if (!InputSystem::captureAllowed({index,index,index},objects,graph,sceneCache_,presentation_) ||
                    !objectAcceptsPointer(objects[index].object,Hit::RightClick)) return 0;
                menuTarget=group;
            }
            const auto& g=sceneCache_.geometries(objects,graph,screen_)[index];
            if (g) point={double(g->window.left+g->window.width()/2),double(g->window.top+g->window.height()/2)};
            else { POINT cursor{};if (!GetCursorPos(&cursor)) return 0;point={double(cursor.x),double(cursor.y)}; }
        } else {
            if (!rightPointerSelection_.active) {
                rightPointerSelection_=makePointerGesture((GetKeyState(VK_CONTROL)&0x8000)!=0);
            }
            if (!sceneHistory_.previewApplying()) cancelProjectPreviews();
            if (!pointerGestureCurrent(rightPointerSelection_)) { resetPointerSelectionGestures();return 0; }
            InputSystem::PresentedHit presentedHit{};
            if (const auto hit=hitContextMenuInput(point,presentedHit,&groupBody)) {
                menuTarget=sceneManager_.objects()[*hit].id;
                if (!groupBody) menuSurface=sceneManager_.objects()[presentedHit.physical].id;
                if (retargeted) focusSceneInput(surface,point,presentedHit.physical,false);
            } else if (editMode_) {
                if (const auto left=hitObject(point,Hit::LeftClick)) {
                    const auto id=sceneManager_.objects()[*left].id;
                    if (!publicGroupFor(id) && editGroupForObject(id)) menuTarget=id;
                }
            }
            exactHierarchyPick=true;
        }
        struct FinishRightMenu {
            PointerGestureSelection& gesture;bool& consumed;bool pointer;
            ~FinishRightMenu() {
                if (!pointer) return;
                gesture={};consumed=true;
            }
        } finishRight{rightPointerSelection_,rightMenuConsumed_,!keyboard};
        if (editMode_) {
            if (menuTarget || (surface==desktopSurfaces_.selectionWindow() && !capturesPointer(point))) {
                runEditModeMenu(point,menuTarget,{},{},menuSurface);
                return 0;
            }
        }
        if (!keyboard && editingMode() && !menuTarget) {
            if (!capturesPointer(point)) openDesktopMenu({static_cast<LONG>(point.x),static_cast<LONG>(point.y)});
            return 0;
        }
        if (menuTarget) showObjectMenu(point,*menuTarget,exactHierarchyPick);
        return 0;
    };
    const auto followContextMenuRetarget=[&](canvas_menu::Retarget next,bool desktopOnly) {
        // The first popup has returned and released capture. Recalculate
        // ownership at the new screen point before using the same menu route.
        for (;next.requested;
            next=std::exchange(canvasMenuRetarget_,{})) {
            if (closing_ || restoring_ || closeRequested_ || sceneInputBlockedByLibrary() || isolationEnabled_ ||
                uiFrozen_ || input_.contextMenuOpen() || input_.dragActive() || input_.clickActive() ||
                selectionManager_.marqueeActive() || !stateReady_ || !IsWindowEnabled(controls_)) break;
            const auto surface=WindowFromPoint(next.point);
            if (!surface) break;
            if (surface==desktopSurfaces_.selectionWindow() || surface==sceneInputFocus_ ||
                desktopSurfaces_.ownsLayerInput(surface) || desktopSurfaces_.ownsHost(surface)) {
                if (desktopOnly) break;
                previousObjectEditorClick_.reset();
                clearObjectGroupCountPreview();
                rightPointerSelection_=makePointerGesture(next.control);
                rightMenuConsumed_=false;
                dispatchContextMenu(surface,{double(next.point.x),double(next.point.y)},false,true);
                continue;
            }
            const bool onDesktop=surface==desktopParent_.window || surface==desktopParent_.frontWindow ||
                surface==desktopParent_.iconView || (desktopParent_.iconView && IsChild(desktopParent_.iconView,surface));
            if (editingMode() || !onDesktop || !desktopSurfaceParentAlive(desktopParent_)) break;
            if (!desktopIconsReadable_) {
                LASTINPUTINFO inputTime{sizeof(inputTime),0};
                if (desktopIconLookupPending_ && GetLastInputInfo(&inputTime))
                    pendingDesktopMenuRetarget_=PendingDesktopMenuRetarget{
                        next,desktopIconRevision_,workspaceEpoch_,workspaceGeneration_,inputTime.dwTime};
                break;
            }
            const Point target{double(next.point.x),double(next.point.y)};
            if (std::ranges::any_of(desktopIconHoles_,[&](PixelRect icon){return contains(icon,target);})) break;
            openDesktopMenu(next.point);
            desktopOnly=false;
        }
    };
    const auto contextMenu=[&](Point point,bool keyboard) -> LRESULT {
        pendingDesktopMenuRetarget_.reset();
        canvasMenuRetarget_={};
        const auto result=dispatchContextMenu(window,point,keyboard,false);
        followContextMenuRetarget(std::exchange(canvasMenuRetarget_,{}),false);
        return result;
    };
    switch (message) {
    case desktopMenuRetargetReady: {
        if (!pendingDesktopMenuRetarget_ || pendingDesktopMenuRetarget_->revision!=wp ||
            desktopIconRevision_!=wp || !desktopIconsReadable_) return 0;
        const auto pending=std::exchange(pendingDesktopMenuRetarget_,std::nullopt);
        LASTINPUTINFO inputTime{sizeof(inputTime),0};
        if (pending->sceneEpoch==workspaceEpoch_ && pending->sceneGeneration==workspaceGeneration_ &&
            !sceneHistory_.traversalPending() && GetLastInputInfo(&inputTime) &&
            inputTime.dwTime==pending->lastInputTime)
            followContextMenuRetarget(pending->target,true);
        return 0;
    }
    case WM_WINDOWPOSCHANGED:
        if (const auto position=reinterpret_cast<const WINDOWPOS*>(lp);
            position && (position->flags&(SWP_SHOWWINDOW|SWP_HIDEWINDOW))) queueAnimationLoopHostRefresh();
        break;
    case WM_SHOWWINDOW: case WM_SIZE:
        queueAnimationLoopHostRefresh();
        break;
    case WM_NCHITTEST: {
        const auto physical=desktopScreenToPhysical(window,{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
        if (!physical) return HTTRANSPARENT;
        const Point point{double(physical->x),double(physical->y)};
        if (desktopPlayback_.mode(screen_,point)!=FullscreenPlayback::Continue) return HTTRANSPARENT;
        if (hitSceneResizeHandle(point)) return HTCLIENT;
        if (capturesPointer(point,nullptr,InputSystem::PointCoverage::Bounds)) return HTCLIENT;
        if (desktopSurfaces_.ownsLayerInput(window) && emptyPublicGroupGapAt(point)) return HTCLIENT;
        // The separate editor surface also accepts empty-space marquee gestures.
        return editingMode() && window==desktopSurfaces_.selectionWindow()?HTCLIENT:HTTRANSPARENT;
    }
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR:
        if (LOWORD(lp)==HTCLIENT) {
            LPCWSTR cursor=IDC_ARROW; POINT point{};
            if (!closing_ && !restoring_ && !input_.contextMenuOpen() && GetCursorPos(&point)) {
                const Point cursorPoint{double(point.x),double(point.y)};
                if (const auto resize=sceneResizeCursor(cursorPoint)) {
                    SetCursor(LoadCursorW(nullptr,resize)); return TRUE;
                }
                const auto query=preparePointerQuery();
                InputSystem::PresentedHit presentedHit;
                bool covered=false;
                std::optional<ObjectId> groupBody;
                const auto hit=hitEditInput(cursorPoint,presentedHit,&covered,&query,&groupBody);
                InputSystem::PresentedHit dragHit;
                const bool selectionModifier=(GetKeyState(VK_CONTROL)&0x8000)!=0;
                const auto drag=groupBody?std::nullopt:hitObject(cursorPoint,Hit::Drag,nullptr,true,&dragHit,selectionModifier,&query);
                const auto hasAction=[&](ObjectId id) {
                    const auto surface=id;
                    if (!query.ready) return false;
                    if (const auto source=query.slots->sourceSlot(id))
                        id=*source;
                    return sceneAction(sceneManager_.objects(),sceneManager_.graph(),id,&sceneCache_,surface,query.slots.get())!=nullptr;
                };
                const bool empty=editingMode() && !hit && !covered && !capturesPointer(cursorPoint,&query);
                const auto groupHandle=editMode_ && hit?std::optional(sceneManager_.objects()[*hit].id):groupBody;
                if (groupHandle && editGroupForObject(*groupHandle)) {
                    if (canMoveObject(editGroupDragAnchor(*groupHandle))) cursor=IDC_SIZEALL;
                } else if (drag) cursor=IDC_SIZEALL;
                else if (empty && !drag && !selectionModifier && hitMultiSelectionGap(cursorPoint) && multiSelectionDragAnchor())
                    cursor=IDC_SIZEALL;
                else if (hit && ((!editingMode() && hasAction(sceneManager_.objects()[*hit].id)) ||
                    (editMode_ && clickActionAllowed(sceneManager_.objects()[*hit].id)))) cursor=IDC_HAND;
            }
            SetCursor(LoadCursorW(nullptr,cursor)); return TRUE;
        }
        break;
    case WM_RBUTTONDOWN: {
        if (sceneResizeGesture_) return 0;
        const auto point=pointer();
        clearSlotItemMoveModeOutsidePoint(point);
        previousObjectEditorClick_.reset();
        clearObjectEditorRotationPreview();
        clearObjectGroupCountPreview();
        rightMenuConsumed_=false;
        auto gesture=makePointerGesture((wp&MK_CONTROL)!=0);
        rightPointerSelection_=gesture;
        InputSystem::PresentedHit presentedHit{};
        const auto hit=hitContextMenuInput(point,presentedHit);
        // Centre snapping can place a narrow object's grabbed point outside
        // its rectangle; capture still owns a free-placement commit. Transfers
        // from a Slot retain their existing hit guard.
        const auto* dragOwner=dragInputOwner_?sceneManager_.find(*dragInputOwner_):nullptr;
        const bool captureCommit=input_.dragActive() && !items_.dragActive() && dragOwner &&
            (editGroupForObject(dragOwner->id) || (exactPointerGesture()?objectAcceptsPointer(dragOwner->object,Hit::RightClick):
                graphInputAllowed(sceneManager_.objects(),sceneManager_.graph(),dragOwner->id,Hit::RightClick)));
        if (!captureCommit && !hit) {
            if (editingMode() && !capturesPointer(point)) clearEmptyRightClickSelection();
            return 0;
        }
        if (hit && !input_.dragActive() && !input_.clickActive() && !items_.dragActive() &&
            !selectionManager_.marqueeActive()) focusSceneInput(window,point,presentedHit.physical,false);
        if (items_.dragActive()) {
            items_.setPointer(point);
            if (!items_.drag()->slot && input_.dragActive()) {
                dragSnapPointer_=point;
                const auto final=input_.moveDrag(point);
                if (input_.dragMoved() && !moveItemDrag(final,point,(wp&MK_SHIFT)!=0)) { cancelDrag(); return 0; }
            }
        }
        else if (input_.dragActive()) {
            dragSnapPointer_=point;
            const auto final=input_.moveDrag(point);
            if (input_.dragMoved() && !moveSelection(final,(wp&MK_SHIFT)!=0)) { cancelDrag(); return 0; }
        }
        const bool confirmingEditDrag=editMode_ && input_.actualDrag();
        commitDrag();
        if (confirmingEditDrag) { rightMenuConsumed_=true;updateEditorHover(point); }
        else if (pointerGestureCurrent(gesture)) { rightPointerSelection_=std::move(gesture);rightMenuConsumed_=false; }
        return 0;
    }
    case WM_RBUTTONUP: {
        if (sceneResizeGesture_) return 0;
        // DefWindowProc turns this release into WM_CONTEXTMENU, whose (-1,-1)
        // keyboard sentinel also is a valid physical point on a second monitor.
        const auto point=pointer();
        if (point.x==-1 && point.y==-1) return contextMenu(point,false);
        if (editingMode() && window==desktopSurfaces_.selectionWindow()) return contextMenu(point,false);
        break;
    }
    case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
        if (slotItemMoveMode_) clearSlotItemMoveModeOutsidePoint(pointer());
        previousObjectEditorClick_.reset();
        break;
    case WM_CONTEXTMENU: {
        if (sceneResizeGesture_) return 0;
        const bool keyboard=GET_X_LPARAM(lp)==-1 && GET_Y_LPARAM(lp)==-1;
        if (keyboard) return contextMenu({},true);
        const auto physical=desktopScreenToPhysical(window,{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
        return physical?contextMenu({double(physical->x),double(physical->y)},false):contextMenu({},true);
    }
    case WM_LBUTTONDOWN: {
        const auto downTime=static_cast<DWORD>(GetMessageTime());
        clearObjectEditorRotationPreview();
        clearObjectGroupCountPreview();
        cancelProjectPreviews();
        if (!closing_ && !restoring_ && !closeRequested_) {
            if (isolationEnabled_ && (!isolationReady_ || uiFrozen_)) {
                previousObjectEditorClick_.reset();
                return 0;
            }
            cancelDrag(); const auto point=pointer();
            if (beginSceneResize(window,point)) return 0;
            const auto previousItemMoveMode=slotItemMoveMode_;
            const bool selectionModifier=(wp&MK_CONTROL)!=0;
            auto gesture=makePointerGesture(selectionModifier);
            leftPointerSelection_=gesture;
            const bool exactHierarchyPick=true; // The paint-order receiver is always literal.
            InputSystem::PresentedHit presentedHit{},dragHit{};
            bool covered=false;
            std::optional<ObjectId> groupBody;
            auto hit=hitEditInput(point,presentedHit,&covered,nullptr,&groupBody);
            clearSlotItemMoveModeOutsideHit(hit?&presentedHit:nullptr);
            const bool plainClick=!(wp&(MK_CONTROL|MK_SHIFT|MK_RBUTTON|MK_MBUTTON)) && !(GetKeyState(VK_MENU)&0x8000);
            if (const auto gap=plainClick && !hit && !groupBody?emptyPublicGroupGapAt(point):std::nullopt)
                gesture.publicGroupGap=PublicGroupGapClick{*gap,point};
            const bool empty=!hit && (gesture.publicGroupGap || (!covered && !capturesPointer(point)));
            if (groupBody) {
                const auto& hierarchy=sceneCache_.hierarchy(sceneManager_.objects(),sceneManager_.graph());
                hit=hierarchy.indices.at(*groupBody);
                presentedHit=InputSystem::surfaceHit(*hit,hierarchy);
            }
            const auto drag=groupBody || gesture.publicGroupGap?std::nullopt:
                hitObject(point,Hit::Drag,nullptr,true,&dragHit,selectionModifier);
            const auto& visibleSelection=editorSelectionIds();
            const bool selectedSomething=!visibleSelection.empty() || objectEditorInspectedId_.has_value();
            if (!hit && !drag && (!editingMode() || isolationEnabled_)) {
                previousObjectEditorClick_.reset();
                leftPointerSelection_={};
                setEditorHover({});
                return 0;
            }
            setEditorHover({});
            const bool selectionGap=empty && !drag && !selectionModifier && hitMultiSelectionGap(point);
            const auto pressedId=hit?std::optional(sceneManager_.objects()[*hit].id):std::nullopt;
            const auto pressSurface=hit?std::optional(sceneManager_.objects()[presentedHit.owner].id):std::nullopt;
            const auto dragSurface=drag?std::optional(sceneManager_.objects()[dragHit.owner].id):std::nullopt;
            const bool readOnlyClick=editMode_ && !groupBody && pressedId && !editExposed(*pressedId);
            const auto pressedGroup=pressedId && !readOnlyClick?editGroupForObject(*pressedId):std::nullopt;
            const auto groupAnchor=pressedGroup?std::optional(editGroupDragAnchor(*pressedId)):std::nullopt;
            auto groupMembers=pressedGroup?editGroupSelection(*pressedId):std::set<ObjectId>{};
            if ((wp&MK_LBUTTON) && pressSurface && !groupBody && (!editMode_ || plainClick) &&
                liveDetailSceneRegistry().root && detailSceneCanvasPointAdmitted(point)) {
                gesture.detailClick=detail_scene::CanvasPress{detailSceneInput(detail_scene::TransitionSource::CanvasClick),
                    {*pressedId,sceneManager_.objects()[presentedHit.physical].id,*pressSurface}};
            }
            if (editMode_ && plainClick && !groupBody && pressedId && (!readOnlyClick || editModeMember(*pressedId)) &&
                objectEditorWindow_ && objectEditorWindow_->isOpen() && objectEditorWindow_->sceneId()==workspaceSceneId_) {
                const auto editor=objectEditorWindow_->handle();
                if (editor && IsIconic(editor))
                    gesture.objectEditorClick=ObjectEditorClick{editor,*pressedId,
                        sceneManager_.objects()[presentedHit.physical].id,workspaceEpoch_,point,downTime};
            }
            if (!gesture.objectEditorClick) previousObjectEditorClick_.reset();
            std::optional<PublicObjectGroupClickSelection> publicGroupClick,bundleClick;
            if (editingMode() && pressedId && !groupBody && !readOnlyClick) {
                const auto& objects=sceneManager_.objects();
                auto click=preparePublicGroupClick(objects[presentedHit.physical].id,*pressedId);
                if (!pressedGroup || selectionModifier) publicGroupClick=std::move(click);
                else if (click && groupAnchor==click->group)
                    bundleClick=std::move(click);
            }
            const bool deferGroupMemberClick=pressedGroup && plainClick && !groupBody && !bundleClick;
            auto dragTarget=drag && !readOnlyClick?dragTargetAt(exactHierarchyPick?*drag:dragHit.owner,selectionModifier,
                dragSurface,exactHierarchyPick):DragTarget{};
            bool retainSelection=false;
            if (!selectionModifier && !readOnlyClick && pressedId && visibleSelection.size()>1) {
                retainSelection=pressedGroup?std::ranges::includes(visibleSelection,groupMembers):visibleSelection.contains(*pressedId);
            }
            if (groupAnchor) {
                dragTarget=canMoveObject(*groupAnchor)?DragTarget{DragKind::Object,*groupAnchor}:DragTarget{};
            } else if (selectionGap) {
                if (const auto anchor=multiSelectionDragAnchor()) dragTarget={DragKind::Object,*anchor};
            } else if (retainSelection && dragTarget.kind==DragKind::ItemTransfer) {
                dragTarget=dragTargetAt(*drag,true,dragSurface,exactHierarchyPick);
            }
            if (selectionModifier && publicGroupClick && selectionManager_.ids().contains(publicGroupClick->target))
                dragTarget={};
            if (previousItemMoveMode && dragTarget.kind==DragKind::ItemTransfer && dragTarget.object==previousItemMoveMode->item)
                dragTarget={};
            const bool noLeftHandler=!hit && !drag && dragTarget.kind==DragKind::None;
            const bool clearOnClick=editingMode() && selectedSomething && noLeftHandler && !gesture.publicGroupGap;
            // Keep the selection until the pointer commits a click or starts a marquee.
            const bool deferMarquee=!isolationEnabled_ &&
                (readOnlyClick || (noLeftHandler && (clearOnClick || gesture.publicGroupGap || (editMode_ && !empty))));
            if (hit || (editMode_ && noLeftHandler && desktopSurfaces_.ownsLayerInput(window)))
                focusSceneInput(window,point,hit?std::optional(presentedHit.physical):std::nullopt,true);
            // The focused window can keep capture across input regions.
            // Capture also defers Object Editor updates until mouse-up.
            const auto capture=sceneInputFocus_ && GetForegroundWindow()==sceneInputFocus_?sceneInputFocus_:window;
            SetCapture(capture);
            if (GetCapture()!=capture) {
                previousObjectEditorClick_.reset();
                leftPointerSelection_={};updateEditorHover(point);status(L"마우스 capture를 얻지 못했습니다."); return 0;
            }
            if (!pointerGestureCurrent(gesture) || (pressedId && !sceneManager_.find(*pressedId)) ||
                (pressSurface && !sceneManager_.find(*pressSurface)) ||
                (dragSurface && !sceneManager_.find(*dragSurface))) { cancelDrag();return 0; }
            // Focus/capture notifications can clean the previous gesture.
            // Restore this press's original anchor before selection changes.
            gesture.detailClickCapture=capture;
            leftPointerSelection_=gesture;
            leftPointerSelection_.publicGroupClick=publicGroupClick;
            if (readOnlyClick) pendingReadOnlyClick_=pressedId;
            leftPointerSelection_.clearSelectionOnClick=clearOnClick;
            const auto width=GetSystemMetricsForDpi(SM_CXDRAG,static_cast<UINT>(screen_.dpi));
            const auto height=GetSystemMetricsForDpi(SM_CYDRAG,static_cast<UINT>(screen_.dpi));
            leftPointerSelection_.dragThreshold={width/2.0,height/2.0};
            if (deferMarquee) leftPointerSelection_.marqueeOrigin=point;
            if (editingMode()) {
                const bool add=selectionModifier;
                if (noLeftHandler) {
                    if (!deferMarquee) {
                        beginMarquee(point,add);
                        synchronizeSelection();
                    }
                    return 0;
                }
                if (hit && !readOnlyClick && !retainSelection && !publicGroupClick && !bundleClick && !deferGroupMemberClick) {
                    auto ids=selectionManager_.ids();
                    const auto id=groupAnchor.value_or(*pressedId);
                    const auto picked=pressedGroup?std::move(groupMembers):std::set<ObjectId>{id};
                    if (selectionModifier && std::ranges::all_of(picked,[&](ObjectId pickedId){return ids.contains(pickedId);})) {
                        for (const auto pickedId:picked) ids.erase(pickedId);
                        ids=expandEditGroupSelection(ids);
                        changeSelection(std::move(ids),{},true); followSceneSelection();
                        return 0;
                    }
                    if (!add) ids.clear();
                    ids.insert(picked.begin(),picked.end());
                    if (selectionModifier) ids=expandEditGroupSelection(ids);
                    if (ids!=selectionManager_.ids() || !hasSelection() || selected().id!=id)
                        changeSelection(std::move(ids),id,true,true,exactHierarchyPick);
                    followSceneSelection();
                }
            }
            if (bundleClick || deferGroupMemberClick || (retainSelection && pressedGroup))
                leftPointerSelection_.editGroupClick=EditGroupClick{*pressedGroup,*groupAnchor,point,bundleClick,
                    deferGroupMemberClick?pressedId:std::nullopt};
            else if (retainSelection && !publicGroupClick) leftPointerSelection_.clickSelection=pressedId;
            if (pressSurface && !groupBody) {
                input_.beginClick(*pressSurface);
                if (sceneEffects().animation && presentation_.pointerDown(*pressSurface,ScenePresentation::Clock::now())) synchronizeScene();
            }
            if (dragTarget.kind!=DragKind::None) {
                if (dragTarget.kind==DragKind::ItemTransfer) {
                    if (beginItemDrag(dragTarget.object,point,width,height,dragSurface)) {
                        if (exactHierarchyPick) pendingDragSelection_=dragTarget.object;
                        if (!editingMode() && presentation_.usesTransforms() && !synchronizeScene()) cancelDrag();
                    }
                    return 0;
                }
                if (dragTarget.kind!=DragKind::Object) return 0;
                const auto dragOwner=dragTarget.object;
                // The click leaves the old selection in place until release. A
                // drag from a new group still starts with that group's members.
                const bool replaceSelection=deferGroupMemberClick && !retainSelection;
                const auto& ids=replaceSelection?groupMembers:selectionManager_.ids();
                const bool keepSelection=selectionGap || retainSelection ||
                    (!replaceSelection && !groupBody && ids.size()>1 && ids.contains(dragOwner));
                if (!beginSelectedObjectsDrag(dragOwner,point,width,height,ids,keepSelection)) return 0;
                if (const auto& cellClick=bundleClick?bundleClick:publicGroupClick;
                    pendingDragSelection_ && cellClick && cellClick->group==dragOwner)
                    pendingDragSelection_=cellClick->target;
                if (isolationEnabled_ && !beginIsolatedDrag()) cancelDrag();
                else if (!editingMode() && presentation_.usesTransforms() && !synchronizeScene()) cancelDrag();
            }
        } else previousObjectEditorClick_.reset();
        return 0;
    }
    case WM_MOUSEMOVE: {
        // A move can arrive without MK_LBUTTON while the same press still
        // owns capture. Drop that sample before any gesture can cancel on it.
        const auto capture=sceneResizeGesture_?sceneResizeGesture_->capture:leftPointerSelection_.detailClickCapture;
        if (!(wp&MK_LBUTTON) && capture && GetCapture()==capture &&
            GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON)?VK_RBUTTON:VK_LBUTTON)<0) return 0;
        const auto point=pointer();
        if (sceneResizeGesture_) {
            if (wp&MK_LBUTTON) updateSceneResize(point,(wp&MK_SHIFT)!=0);
            else cancelDrag();
            return 0;
        }
        if ((leftPointerSelection_.marqueeOrigin || leftPointerSelection_.clearSelectionOnClick ||
            leftPointerSelection_.editGroupClick) && !(wp&MK_LBUTTON)) {
            cancelDrag();return 0;
        }
        updateMarqueePreview(point);
        if (selectionManager_.marqueeActive()) {
            previousObjectEditorClick_.reset();
            if (!(wp&MK_LBUTTON)) cancelDrag(); else selectMarquee(point);
            return 0;
        }
        if (editingMode()) {
            if (!items_.dragActive()) updateEditorHover(point);
            updateSceneButtonTooltip(window,wp,point);
            if (editorHover_.outline) {
                TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,window,0}; TrackMouseEvent(&tracking);
            }
        } else if (sceneEffects().objectHover && !input_.dragActive() && !closing_ && !restoring_ && !uiFrozen_ && !input_.contextMenuOpen()) {
            // Passive moves can outlive the surface they crossed. Keep message coordinates
            // for sent input, presses and captured gestures. Arm leave before rendering.
            auto hoverPoint=point;
            auto hoverWindow=window;
            POINT physical{};
            const bool passiveMove=InSendMessageEx(nullptr)==ISMEX_NOSEND &&
                !(wp&(MK_LBUTTON|MK_RBUTTON|MK_MBUTTON|MK_XBUTTON1|MK_XBUTTON2)) &&
                !input_.clickActive() && !rightPointerSelection_.active && !GetCapture();
            if (passiveMove && GetPhysicalCursorPos(&physical) && (physical.x!=point.x || physical.y!=point.y)) {
                hoverWindow=WindowFromPoint(physical);
                if (!hoverWindow || !(hoverWindow==desktopSurfaces_.selectionWindow() ||
                    desktopSurfaces_.ownsLayerInput(hoverWindow) || desktopSurfaces_.ownsHost(hoverWindow))) {
                    clearNormalHover(HoverResetReason::SurfaceChange);
                    return 0;
                }
                hoverPoint={double(physical.x),double(physical.y)};
            }
            TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,hoverWindow,0}; TrackMouseEvent(&tracking);
            updatePointerHover(hoverPoint,passiveMove);
        }
        if (input_.clickActive() && !(wp&MK_LBUTTON)) cancelDrag();
        if (input_.dragActive()) {
            if (!(wp&MK_LBUTTON)) cancelDrag();
            else {
                const auto moved=input_.moveDrag(point);
                if (input_.actualDrag()) {
                    dragSnapPointer_=point;
                    dragSnapShiftDown_=(wp&MK_SHIFT)!=0;
                    if (presentation_.pointerUp(ScenePresentation::Clock::now(),ScenePresentation::PointerRelease::Drag)) synchronizeScene();
                    if (items_.dragActive()) { if (!moveItemDrag(moved,point,dragSnapShiftDown_)) cancelDrag(); }
                    else if (moveSelection(moved,dragSnapShiftDown_)) {
                        if (objectEditorMovePreviewCurrent()) queueCanvasTransformPreview();
                        dragFields();
                    } else cancelDrag();
                }
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        // This handler publishes its final selection after releasing capture.
        // Do not let the synchronous capture-change callback publish it twice.
        objectEditorCaptureDeferred_=false;
        struct LeftRelease {
            bool& active;
            explicit LeftRelease(bool& value):active(value) { active=true; }
            ~LeftRelease() { active=false; }
        } release{releasingLeftPointerCapture_};
        const auto point=pointer();
        if (sceneResizeGesture_) { finishSceneResize(point,(wp&MK_SHIFT)!=0); return 0; }
        const ObjectEditorMovePreviewEnd previewEnd{*this};
        updateMarqueePreview(point);
        if (selectionManager_.marqueeActive()) {
            previousObjectEditorClick_.reset();
            selectMarquee(point);
            auto ids=selectionManager_.marqueePreview().value_or(selectionManager_.ids());
#if WALLPAPER_HUD_STUDIO
            if (selectionManager_.marqueePreview()) showProjectTreeSelection_=false;
#endif
            selectionManager_.setMarqueeActive(false);
            selectionManager_.clearMarqueeRect();
            selectionManager_.clearMarqueeSnapshots();
            input_.cancelClick();
            pendingReadOnlyClick_.reset();
            objectEditorCaptureDeferred_=false;
            if (GetCapture()==window) ReleaseCapture();
            changeSelection(std::move(ids),{},true,true,false,MultiSelectionIds::Exact);
            resetPointerSelectionGestures();
            followSceneSelection();
            updateEditorHover(point); return 0;
        }
        bool clearedBackground=false;
        std::optional<ObjectId> releasedSurface,releasedGroupMember;
        std::optional<detail_scene::TransitionInput> detailInput;
        const auto releaseClick=[&]() {
            const bool current=pointerGestureCurrent(leftPointerSelection_);
            const bool canClear=current && leftPointerSelection_.clearSelectionOnClick && !input_.actualDrag();
            const bool groupClick=current && leftPointerSelection_.editGroupClick && !input_.actualDrag();
            InputSystem::PresentedHit presentedHit;
            std::optional<ObjectId> groupBody;
            const auto hit=current && (canClear || groupClick || input_.clickActive())?
                hitEditInput(point,presentedHit,nullptr,nullptr,&groupBody):std::nullopt;
            if (canClear) clearedBackground=!hit && !groupBody;
            // Resolve against the pre-Up geometry before the release effect can move it.
            const auto released=input_.releaseClick(hit?std::optional(sceneManager_.objects()[presentedHit.owner].id):std::nullopt);
            const auto target=released?std::optional(sceneManager_.objects()[*hit].id):std::nullopt;
            if (groupClick) {
                if (leftPointerSelection_.editGroupClick->pressedMember) releasedGroupMember=target;
                else releasedGroupMember=hit?std::optional(sceneManager_.objects()[*hit].id):groupBody;
            }
            if (released) {
                releasedSurface=sceneManager_.objects()[presentedHit.physical].id;
                const auto& gesture=leftPointerSelection_;
                if (gesture.detailClick && !input_.actualDrag() && detailSceneCanvasPointAdmitted(point))
                    detailInput=detail_scene::completeCanvasClick(*gesture.detailClick,{*target,*releasedSurface,*released},
                        detailSceneInput(detail_scene::TransitionSource::CanvasClick),
                        window==gesture.detailClickCapture && GetCapture()==window);
            }
            // Click validity belongs to the captured input target; its emphasis
            // owner may be an ancestor. Only a valid click gets the rebound.
            const auto outcome=input_.actualDrag()?ScenePresentation::PointerRelease::Drag:
                released?ScenePresentation::PointerRelease::Click:ScenePresentation::PointerRelease::Outside;
            if (presentation_.pointerUp(ScenePresentation::Clock::now(),outcome)) synchronizeScene();
            return target;
        };
        const auto applyClickSelection=[&](std::optional<ObjectId> clicked) {
            // A confirmed left click can keep the same IDs as the context menu.
            if (clicked && pointerGestureCurrent(leftPointerSelection_)) objectEditorContextMenuSelection_=false;
            if (completePublicGroupGapClick(point)) return;
            if (clearedBackground) {changeSelection({});return;}
            if (completeEditGroupClick(releasedGroupMember,point,releasedSurface)) return;
            if (completePublicGroupClick(clicked,releasedSurface)) return;
            if (!clicked || !pointerGestureCurrent(leftPointerSelection_)) return;
            if (clicked==leftPointerSelection_.clickSelection) {
                changeSelection({*clicked},clicked,true,true,true);
            }
        };
        const auto finishClick=[&](std::optional<ObjectId> clicked,std::optional<ObjectId> marked,
            const std::optional<ObjectEditorClick>& restore,bool selectionFollowed=false) {
            if (!restore) dispatchReleasedClick(clicked,marked,detailInput);
            if (editingMode()) updateEditorHover(point);
            if (!selectionFollowed) followSceneSelection();
            if (restore && editMode_ && workspaceEpoch_==restore->epoch && objectEditorWindow_ &&
                objectEditorWindow_->isOpen() && objectEditorWindow_->sceneId()==workspaceSceneId_ &&
                objectEditorWindow_->handle()==restore->window && IsIconic(restore->window))
                (void)objectEditorWindow_->open(workspaceSceneId_,true,appSettings_);
        };
        if (items_.dragActive()) {
            dragSnapPointer_=point;
            const auto final=input_.moveDrag(point);
            const bool moved=input_.dragMoved();
            if (!moved || moveItemDrag(final,point,(wp&MK_SHIFT)!=0)) {
                auto activate=releaseClick();
                if (moved) activate.reset();
                else applyClickSelection(activate);
                const auto markedPress=pendingReadOnlyClick_;
                const auto restore=completeObjectEditorClick(activate,releasedSurface);
                const bool selectionFollowed=finishItemDrag(true);
                finishClick(activate,markedPress,restore,selectionFollowed);
            } else {
                previousObjectEditorClick_.reset();
                cancelDrag();
                finishClick({}, {}, {});
            }
            return 0;
        }
        std::optional<ObjectId> activate;
        std::optional<ObjectEditorClick> restore;
        if (input_.dragActive()) {
            dragSnapPointer_=point;
            const auto final=input_.moveDrag(point);
            if (!input_.dragMoved() || moveSelection(final,(wp&MK_SHIFT)!=0)) {
                const bool moved=input_.dragMoved();
                activate=releaseClick();
                if (moved) activate.reset();
                const bool hadSnapGuides=dragSnapGuides_.x || dragSnapGuides_.y;
                input_.commitDrag(); dragSnapGuides_={}; dragSnapPointer_.reset();
                finishPlacementDrag(false); groupDragWorld_.clear(); groupDragLocal_.clear(); pendingDragSelection_.reset();
                if (!moved) applyClickSelection(activate);
                restore=completeObjectEditorClick(activate,releasedSurface);
                if (GetCapture()==window) ReleaseCapture();
                if (moved) dragFields(true);
                endIsolatedDrag(false);
                if (hadSnapGuides) synchronizeScene(SceneSync::EditorPreview);
                if (moved) {
                    const auto before=sceneHistory_.acceptedGeneration();
                    saveState(true);
                    if (editMode_) noteCanvasTransformCommit(before);
                }
            } else {
                previousObjectEditorClick_.reset();
                cancelDrag();
            }
        }
        else {
            activate=releaseClick();
            applyClickSelection(activate);
            restore=completeObjectEditorClick(activate,releasedSurface);
        }
        const auto markedPress=pendingReadOnlyClick_;
        if (GetCapture()==window) ReleaseCapture();
        pendingDragSelection_.reset(); dragInputOwner_.reset();
        pendingReadOnlyClick_.reset();
        resetPointerSelectionGestures();
        finishClick(activate,markedPress,restore);
        return 0;
    }
    case WM_MOUSELEAVE: {
        if (editingMode()) {
            input_.clearHoverPoint();
            if (!items_.dragActive() && editorHover_.outline) {
                // A leave from one scene surface can arrive after a move on another.
                input_.requestHoverRecheck();
                queueSelectionRefresh();
            }
            return 0;
        }
        // A posted leave can arrive after a move on another HUD surface.
        // Recheck hover here. Rearming from a leave can immediately post
        // another leave and starve queued mouse input.
        POINT physical{};
        if (input_.hoverPoint() && sceneEffects().objectHover && !closing_ && !restoring_ &&
            !closeRequested_ && !uiFrozen_ && !input_.dragActive() && !input_.contextMenuOpen() &&
            GetPhysicalCursorPos(&physical)) {
            const auto surface=WindowFromPoint(physical);
            if (surface && (surface==desktopSurfaces_.selectionWindow() ||
                desktopSurfaces_.ownsLayerInput(surface) || desktopSurfaces_.ownsHost(surface))) {
                updatePointerHover({double(physical.x),double(physical.y)});
                return 0;
            }
        }
        clearNormalHover(HoverResetReason::SurfaceChange);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp==VK_ESCAPE && !editMode_) cancelDrag();
        return 0;
    case WM_CAPTURECHANGED: case WM_CANCELMODE: case WM_KILLFOCUS: {
        if (message==WM_KILLFOCUS && editMode_ && sceneInputFocus_ &&
            reinterpret_cast<HWND>(wp)==sceneInputFocus_ && GetFocus()==sceneInputFocus_) {
            const auto capture=leftPointerSelection_.detailClickCapture;
            // SetFocus can notify the old capture window, then the new focus window itself.
            if (capture && capture!=sceneInputFocus_ && (window==capture || window==sceneInputFocus_) &&
                GetCapture()==capture && input_.actualDrag() && dragInputOwner_ && !items_.dragActive() &&
                !sceneResizeGesture_ && !sceneInputBlockedByLibrary() &&
                pointerGestureCurrent(leftPointerSelection_)) return 0;
        }
        if (message==WM_KILLFOCUS && !ownsSurface(reinterpret_cast<HWND>(wp))) clearSlotItemMoveMode();
        if (!releasingLeftPointerCapture_ && (message!=WM_KILLFOCUS || !ownsSurface(reinterpret_cast<HWND>(wp))))
            previousObjectEditorClick_.reset();
        clearNormalHover(HoverResetReason::SurfaceChange);
        suspendEditorHover();
        cancelDrag();return 0;
    }
    case WM_ACTIVATEAPP:
        if (!wp) { clearSlotItemMoveMode();previousObjectEditorClick_.reset();clearNormalHover();suspendEditorHover();cancelDrag(); }
        return 0;
    case WM_DPICHANGED:
    case WM_DPICHANGED_AFTERPARENT:
        if (!closing_) { invalidateDesktopIcons(); desktopGeometryDirty_=true; queueDesktopRefresh(); }
        return 0;
    case WM_NCCALCSIZE:
        // These surfaces have no non-client frame and never own valid GDI
        // screen pixels to preserve when switching placement or display size.
        return wp?WVR_REDRAW:0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{}; BeginPaint(window,&paint); EndPaint(window,&paint); return 0;
    }
    case WM_CLOSE:
        if (studioValidationFixture()) close();
        return 0;
    }
    ScopedDesktopDpiContext defaultDpi(window);
    return DefWindowProcW(window,message,wp,lp);
}

int Probe::run(int show) {
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_ && smokeImage_.empty() && stateFile_.empty()) throw E_INVALIDARG;
#endif
    // Process metrics are a development control, not normal HUD work.
#if WALLPAPER_HUD_STUDIO
    prepareStudioStartup();
#elif !HUD_DISTRIBUTION_BUILD
    bundledManifest_=runningExecutableDirectory()/L"content"/L"bundle.json";
    bundleApplyPending_=std::filesystem::exists(profile_detail::ioPath(bundledManifest_));
#endif
    if (smokeImage_.empty()) runtimeLock_=std::make_unique<RuntimeLock>(
        stateFile_.empty()?favoritesPath().parent_path():std::filesystem::absolute(stateFile_).parent_path());
    if (smokeImage_.empty()) startupRegistration_.initialize(
        stateFile_.empty()?favoritesPath().parent_path():std::filesystem::absolute(stateFile_).parent_path(),stateFile_);
    prepareStudioLaunch();
#if WALLPAPER_HUD_STUDIO
    if (smokeImage_.empty()) pinPreservedParticleTemplateImages(stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path());
#endif
    WNDCLASSEXW controller{sizeof(controller)};
    controller.hInstance = instance_;
    controller.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_WALLPAPER_HUD));
    controller.hIconSm = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_WALLPAPER_HUD), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    controller.lpfnWndProc = controlsProc;
    controller.lpszClassName = controllerClass;
    controller.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    controller.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    if (!RegisterClassExW(&controller)) throw HRESULT_FROM_WIN32(GetLastError());
    WNDCLASSEXW image{sizeof(image)};
    image.hInstance = instance_;
    image.hIcon = controller.hIcon;
    image.hIconSm = controller.hIconSm;
    image.lpfnWndProc = imageProc;
    image.lpszClassName = imageClass;
    image.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    for (const auto name:{imageClass,desktopClass,topmostClass,selectionClass,sceneInputFocusClass,normalInputClass,topmostInputClass}) {
        image.lpszClassName=name;
        if (!RegisterClassExW(&image)) throw HRESULT_FROM_WIN32(GetLastError());
    }
#if WALLPAPER_HUD_STUDIO
    constexpr auto controllerTitle=L"DMeloper's Wallpaper HUD · Image 검증";
#else
    constexpr auto controllerTitle=L"DMeloper's Wallpaper HUD";
#endif
    struct StartupWindows {
        Probe& probe;
        bool ready{};
        ~StartupWindows() {
            if (ready) return;
            probe.desktopWatch_.reset();
            probe.desktopPlayback_.unbind();

            // Startup can fail before the normal shutdown path is available.
            // Detach every Probe callback before destroying any owned window.
            std::array<HWND,6+DesktopSurfaceSystem::hostCount> windows{
                probe.sceneInputFocus_,probe.desktopSurfaces_.layerInputWindow(0),probe.desktopSurfaces_.layerInputWindow(1),
                probe.desktopSurfaces_.selectionWindow(),probe.imageWindow_};
            for (unsigned index=0;index<DesktopSurfaceSystem::hostCount;++index)
                windows[5+index]=probe.desktopSurfaces_.hostWindow(index);
            windows.back()=probe.controls_;
            for (auto& window:windows) {
                if (window && GetWindowLongPtrW(window,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(&probe))
                    SetWindowLongPtrW(window,GWLP_USERDATA,0);
                else window=nullptr;
            }

            probe.settingsWindow_.reset();
            if (const auto controls=windows.back()) {
                KillTimer(controls,trayRetryTimer);
                MSG message{};
                while (PeekMessageW(&message,controls,settingsIntent,settingsIntent,PM_REMOVE))
                    if (message.message==settingsIntent) delete reinterpret_cast<nlohmann::json*>(message.lParam);
                if (probe.trayCreated_) {
                    NOTIFYICONDATAW tray{sizeof(tray)};
                    tray.hWnd=controls; tray.uID=trayIconId;
                    Shell_NotifyIconW(NIM_DELETE,&tray);
                }
            }
            if (probe.trayIcon_) DestroyIcon(probe.trayIcon_);
            for (const auto window:windows) if (window) DestroyWindow(window);
            probe.releaseStudioFonts();
        }
    } startupWindows{*this};
    if (!CreateWindowExW(WS_EX_CONTROLPARENT,controllerClass,controllerTitle,
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                          0, 0, 720, 660, nullptr, nullptr, instance_, this))
        throw HRESULT_FROM_WIN32(GetLastError());
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (isolatedDesktopForTests_) {
        isolatedDesktopHostForTests_.window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",
            L"DMeloper's Wallpaper HUD isolated native surface",WS_POPUP|WS_DISABLED,
            GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_YVIRTUALSCREEN),
            GetSystemMetrics(SM_CXVIRTUALSCREEN),GetSystemMetrics(SM_CYVIRTUALSCREEN),nullptr,nullptr,instance_,nullptr);
        if (!isolatedDesktopHostForTests_.window) throw HRESULT_FROM_WIN32(GetLastError());
    }
#endif
    imageWindow_=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP|WS_EX_LAYERED|WS_EX_TRANSPARENT,
                          imageClass, L"DMeloper's Wallpaper HUD · Image object",
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
                          isolatedDesktopForTests_?WS_CHILD:WS_POPUP,
                          0, 0, 1, 1, isolatedDesktopHostForTests_.window, nullptr, instance_, this);
#else
                          WS_POPUP,
                          0, 0, 1, 1, nullptr, nullptr, instance_, this);
#endif
    if (!imageWindow_) throw HRESULT_FROM_WIN32(GetLastError());
    if (!SetLayeredWindowAttributes(imageWindow_,0,255,LWA_ALPHA)) throw HRESULT_FROM_WIN32(GetLastError());
    desktopSurfaces_.setHostWindow(1,imageWindow_);
    desktopSurfaces_.setSelectionWindow(CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED,selectionClass,L"DMeloper's Wallpaper HUD · 편집 선택",WS_POPUP,
        0,0,1,1,nullptr,nullptr,instance_,this));
    if (!desktopSurfaces_.selectionWindow()) throw HRESULT_FROM_WIN32(GetLastError());
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    if (!isolatedDesktopForTests_) {
#endif
    desktopParent_=findDesktopSurfaceParent();
    desktopParentPreviouslyAttached_=static_cast<bool>(desktopParent_);
    desktopWatch_=std::make_unique<DesktopShellWatch>(controls_,desktopChanged,desktopParent_);
    if (!desktopParent_) queueDesktopRefresh();
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
    }
#endif
    refreshScreen();
    sceneManager_.addGraphObject(selected().id);
    auto initial=selected().object; initial.x=screen_.width()/2; initial.y=screen_.height()/2;
    sceneManager_.setTransform(selected().id,std::move(initial));
    sceneManager_.setAnimationState(selected().id,AnimationState{});
    if (studioValidationFixture()) createControls();
    clock_.bind(controls_, playbackReady);
    if (!desktopPlayback_.bind(controls_,fullscreenPlaybackChanged,fullscreenPlaybackTimer))
        HUD_LOG_EVENT(LogLevel::Warn,"render","display_power_watch_unavailable");
    audio_.bind(controls_,audioReady,audioStopped);
    if (studioValidationFixture()) positionStudioController();
    const auto assetRoot=smokeImage_.empty()?
        (stateFile_.empty()?favoritesPath().parent_path():std::filesystem::path(stateFile_).parent_path())/L"images":
        std::filesystem::path{};
    loader_ = std::make_unique<ImageLoader>(controls_, imageReady, loaderStopped,
        hostDiagnostics(),assetRoot);
    if (smokeImage_.empty()) {
        const auto dataRoot=assetRoot.parent_path();
        presetUpload_=PresetUploadSession(dataRoot);
        settingsWindow_=std::make_unique<SettingsWindow>(instance_,controls_,dataRoot,[this](nlohmann::json command) {
            auto pending=std::make_unique<nlohmann::json>(std::move(command));
            if (PostMessageW(controls_,settingsIntent,0,reinterpret_cast<LPARAM>(pending.get()))) pending.release();
        });
        settingsWindow_->setWindowChangedHandler([owner=controls_] { PostMessageW(owner,windowInputRefresh,0,0); });
        libraryService_=std::make_unique<LibraryService>(controls_,libraryReady,dataRoot,stateFile_,studioValidationLive());
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
        if (!isolatedDesktopForTests_)
#endif
        createTray();
#if WALLPAPER_HUD_STUDIO
        wchar_t uiDevUrl[128]{};
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
        if (!isolatedDesktopForTests_)
#endif
        if (GetEnvironmentVariableW(L"DMH_SETTINGS_DEV_URL",uiDevUrl,128) && std::wstring(uiDevUrl)==L"http://127.0.0.1:5173/")
            openSettings();
#endif
    }
    startStudioTelemetry();
    action_.startWorker(controls_, launchReady, launchStopped);
    telemetryInformation();
    if (smokeImage_.empty()) {
        if (studioValidationFixture()) showStudioController(show);
        try { HUD_LOG_EVENT(LogLevel::Info,"app","hud_started",{{"stateFile",profile_detail::utf8(stateFile_.empty()?
            (favoritesPath().parent_path()/L"probe-state.bin").wstring():stateFile_)}}); } catch (...) {}
        restoring_=true;
        stateUi(false);
        PersistenceSystem::AfterLoad afterLoad;
#if WALLPAPER_HUD_STUDIO
        afterLoad=migrateStudioProfileOnLoad;
#endif
#if defined(HUD_NATIVE_PROBE_TEST_HOST) && HUD_NATIVE_PROBE_TEST_HOST
        state_=std::make_unique<ProbeStateStore>(stateFile_,[window=controls_](PersistenceSystem::Notification event) {
            PostMessageW(window,event==PersistenceSystem::Notification::Loaded?stateLoaded:
                event==PersistenceSystem::Notification::Saved?stateSaved:stateStopped,0,0);
        },beforeWriteForTests_,std::move(afterLoad));
#else
        state_=std::make_unique<ProbeStateStore>(controls_,stateLoaded,stateSaved,stateStopped,stateFile_,std::move(afterLoad));
#endif
    }
    else startStudioSmokeLoad();
    startupWindows.ready=true;
    const auto result=ProjectSystem::pumpMessages([&](MSG& message) {
        if (ignoreSceneInputKey(message.hwnd,message.message,message.lParam)) return true;
        reevaluateCanvasDragShift(message);
        return routeEditModeShortcut(message) || routeStudioMessage(message);
    },controls_,playbackReady);
    releaseHostWorkers();
    try { HUD_LOG_EVENT(LogLevel::Info,"app","hud_stopped",{{"exitCode",result}}); } catch (...) {}
    releaseStudioFonts();
    return result;
}

} // namespace hud

#if !defined(HUD_NATIVE_PROBE_TEST_HOST) || !HUD_NATIVE_PROBE_TEST_HOST
#if WALLPAPER_HUD_STUDIO
namespace hud {
static void publishStudioSettingsRestart(const std::filesystem::path& executable,const std::wstring& stateFile,
    const PROCESS_INFORMATION& child) noexcept {
    try {
        constexpr wchar_t settingsUrl[]=L"http://127.0.0.1:5173/";
        wchar_t url[std::size(settingsUrl)]{},nonce[33]{};
        if (GetEnvironmentVariableW(L"DMH_SETTINGS_DEV_URL",url,static_cast<DWORD>(std::size(url)))!=std::size(url)-1 ||
            std::wstring_view(url)!=settingsUrl ||
            GetEnvironmentVariableW(L"DMH_SETTINGS_RESTART_NONCE",nonce,static_cast<DWORD>(std::size(nonce)))!=std::size(nonce)-1 ||
            !std::all_of(nonce,nonce+32,[](wchar_t c) { return (c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f'); })) return;
        const auto image=profile_detail::normalized(executable);
        const auto directory=image.parent_path()/(std::wstring(L"settings-hmr-")+nonce);
        std::wstring inheritedDirectory(directory.native().size()+1,L'\0');
        const auto length=GetEnvironmentVariableW(L"DMH_SETTINGS_RESTART_DIR",inheritedDirectory.data(),
            static_cast<DWORD>(inheritedDirectory.size()));
        if (length!=directory.native().size() ||
            CompareStringOrdinal(inheritedDirectory.c_str(),-1,directory.c_str(),-1,TRUE)!=CSTR_EQUAL) return;
        profile_detail::ordinaryPath(image.parent_path(),directory);
        const auto attributes=GetFileAttributesW(profile_detail::ioPath(directory).c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES || !(attributes&FILE_ATTRIBUTE_DIRECTORY)) return;

        FILETIME parentCreated{},childCreated{},exited{},kernel{},user{};
        if (!GetProcessTimes(GetCurrentProcess(),&parentCreated,&exited,&kernel,&user) ||
            !GetProcessTimes(child.hProcess,&childCreated,&exited,&kernel,&user)) return;
        const auto dotNetTicks=[](FILETIME created) {
            ULARGE_INTEGER ticks{}; ticks.LowPart=created.dwLowDateTime; ticks.HighPart=created.dwHighDateTime;
            return ticks.QuadPart+504911232000000000ULL;
        };
        const auto parentPid=GetCurrentProcessId();
        const auto parentTicks=dotNetTicks(parentCreated);
        const auto receipt=directory/(L"restart-"+std::to_wstring(parentPid)+L"-"+std::to_wstring(parentTicks)+L".json");
        const auto target=profile_detail::ioPath(receipt);
        const auto temporary=profile_detail::ioPath(receipt.wstring()+L".tmp");
        const auto bytes=nlohmann::json{{"schemaVersion",1},{"nonce",profile_detail::utf8(nonce)},
            {"fromPid",parentPid},{"fromStartedUtcTicks",std::to_string(parentTicks)},
            {"pid",child.dwProcessId},{"startedUtcTicks",std::to_string(dotNetTicks(childCreated))},
            {"executable",profile_detail::utf8(image.native())},{"stateFile",profile_detail::utf8(stateFile)}}.dump();
        const auto file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) return;
        const auto size=static_cast<DWORD>(bytes.size()); DWORD written{};
        const bool complete=WriteFile(file,bytes.data(),size,&written,nullptr) && written==size && FlushFileBuffers(file);
        CloseHandle(file);
        if (!complete || !MoveFileExW(temporary.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH)) DeleteFileW(temporary.c_str());
    } catch (...) {}
}
} // namespace hud
#endif

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    const hud::ProjectSystem project;
    bool restart=false;
#if WALLPAPER_HUD_STUDIO
    std::wstring restartStateFile;
#endif
    const int result=project.run([&](hud::ProjectLaunchOptions&& options) {
#if WALLPAPER_HUD_STUDIO
        // The Probe resolves its own default during startup. Keep the launch selection for a restart.
        restartStateFile=options.stateFile;
#endif
        hud::Probe probe(instance,std::move(options.smokeImage),std::move(options.smokeReport),
            options.disableGpuMetrics,std::move(options.stateFile),std::move(options.devResume));
        const int exitCode=probe.run(show);
        restart=probe.restartAfterShutdown();
        return exitCode;
    });
    if (result!=0 || !restart) return result;
    // ProjectSystem has released the profile gate and the saved scene's owners.
    try {
        const auto executable=hud::runningExecutablePath();
        LPWSTR command=nullptr;
#if WALLPAPER_HUD_STUDIO
        auto arguments=L"\""+executable.native()+L"\" --image-probe";
        if (!restartStateFile.empty()) arguments+=L" --probe-state-file \""+restartStateFile+L"\"";
        command=arguments.data();
        const auto directory=std::filesystem::current_path();
#else
        const auto directory=executable.parent_path();
#endif
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if (CreateProcessW(executable.c_str(),command,nullptr,nullptr,FALSE,0,nullptr,directory.c_str(),&startup,&process)) {
#if WALLPAPER_HUD_STUDIO
            hud::publishStudioSettingsRestart(executable,restartStateFile,process);
#endif
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            return 0;
        }
    } catch (...) {}
    const bool korean=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_KOREAN;
#if WALLPAPER_HUD_STUDIO
    MessageBoxW(nullptr,korean?L"Studio를 다시 시작하지 못했습니다. 개발 실행기로 다시 열어 주세요.":
        L"Could not restart Studio. Open it again with the development launcher.",L"DMeloper's Wallpaper HUD Studio",MB_OK|MB_ICONERROR);
#else
    MessageBoxW(nullptr,korean?L"DMeloper's Wallpaper HUD를 다시 시작하지 못했습니다. 시작 메뉴에서 앱을 열어 주세요.":
        L"Could not restart DMeloper's Wallpaper HUD. Open the app from the Start menu.",L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONERROR);
#endif
    return 1;
}
#endif
