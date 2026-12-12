#pragma once
#include "native/domains/editor/project_edit_api.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/domains/persistence/persistence_system.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/domains/editor/interactive_edit_metrics.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace probe_test {
enum class EditEffect { Changed, Unchanged, SaveFailure };
struct InteractiveBatchResult {
    std::vector<double> milliseconds;
    nlohmann::json acknowledgements=nlohmann::json::array();
    hud::InteractiveEditMetrics metrics;
};
// Actual drag-monitor body with the test carrier selecting its existing
// optional-unavailable DWM discovery branch. No synthetic metric values.
int runIsolatedDragMonitor(int count,wchar_t** arguments);
// Test-only in-process host. Calls the public native editing callback on its
// owning UI thread; it introduces no application IPC or production entry point.
class NativeProbeHost {
public:
    NativeProbeHost();
    ~NativeProbeHost();
    NativeProbeHost(const NativeProbeHost&)=delete;
    NativeProbeHost& operator=(const NativeProbeHost&)=delete;
    // Thread-only mode uses a test-owned surface and avoids the legacy
    // desktop-wide discovery fallback.
    void start(const std::filesystem::path& state,int show=SW_HIDE,bool ownThreadOnly=false,
        const std::filesystem::path& resume={},hud::PersistenceSystem::BeforeWrite beforeWrite={},bool liveValidationFixture=true);
    // Synchronous actual Probe smoke body on a test-owned isolated surface.
    // Does not use the ordinary state/status-panel readiness dispatcher.
    static int runSmoke(const std::filesystem::path& image,const std::filesystem::path& report,
        bool disableGpuMetrics=false);
    HWND controls() const;
    HWND find(const wchar_t* kind) const;
    // Return the initial response unchanged; waiting observes its own receipt.
    hud::ProjectEditResult edit(const hud::ProjectEditRequest& request,EditEffect expected=EditEffect::Changed,
        hud::FieldTarget* acceptedBefore=nullptr);
    hud::ProjectEditResult completion(const hud::FieldTarget& receipt) const;
    hud::FieldTarget target(hud::ObjectId id=0) const;
    bool focus(HWND window);
    bool keyState(int key) const;
    unsigned committedFps() const;
    HRESULT previewFps(std::int64_t value,const std::string& owner);
    void cancelFpsPreview(const std::string& owner={});
    hud::ProbeState scene() const;
    bool waitScene(const std::function<bool(const hud::ProbeState&)>& predicate,unsigned timeout=10000) const;
    // Test-owned callbacks only; no supported product command or external UI.
    void seedInteractiveBindings(std::shared_ptr<const hud::UserEditBindingPlan> bindings);
    InteractiveBatchResult interactiveInputs(std::vector<nlohmann::json> commands);
    nlohmann::json interactiveStatus() const;
    nlohmann::json nativeCommand(nlohmann::json command);
    void checkPermanentAssetDeleteHistory(const std::string& assetId);
    void checkObjectLibraryDeleteShortcut(const std::string& entry);
    hud::ProbeState liveScene() const;
    std::optional<hud::ObjectId> hoveredObject() const;
    void checkEditMarqueeBlockers(hud::ObjectId rotatedBlocker,hud::ObjectId covered,hud::ObjectId corner,
        hud::ObjectId previous,hud::ObjectId zeroBlocker,hud::ObjectId zeroTarget,hud::ObjectId alias,
        hud::ObjectId sourceItem,hud::ObjectId aliasCovered,hud::ObjectId aliasCorner);
    hud::ObjectId checkPublicEditPlacement(hud::ObjectId container,hud::ObjectId anchor,hud::ObjectId source);
    void checkPublicEditMenuPreparation(hud::ObjectId source,const std::wstring& managedImage);
    void checkEditModeCut(hud::ObjectId source,hud::ObjectId child,hud::ObjectId replacement,hud::ObjectId detail,
        std::wstring_view detailName,const std::function<void()>& rejectNextWrite);
    nlohmann::json measureEditModeCutLatency(hud::ObjectId source,hud::ObjectId detail,std::wstring_view detailName);
    void checkRenamedDetailContextMenu(hud::ObjectId opener,hud::ObjectId detail);
    void checkRetainedSlotEditContinuity(hud::ObjectId slot,hud::ObjectId item);
    void checkSubsceneSlotInputContinuity(bool assetAuthoring,const std::filesystem::path& displayImage={});
    void checkExternalOccupiedSlotFit();
    void checkObjectEditorSectionReset(hud::ObjectId source);
    void checkOffscreenPlacement(hud::ObjectId source,hud::ObjectId peer);
    void checkDetailSceneRuntimeAndHistory();
    void checkAutomaticDetailEntrance(hud::ObjectId first,hud::ObjectId delayed,hud::ObjectId authored);
    void checkSpongeDetailSceneGridInput();
    void checkSpongeDetailOpenEffects(hud::ObjectId localAudio);
    void checkDetailObjectPlacement(hud::ObjectId detail,hud::ObjectId existing,const std::string& shelfEntry);
    void checkPrefabConversionPublication(hud::ObjectId source);
    void checkObjectEditorBindingFailureFallback();
    void checkObjectEditorClosePersistence(hud::ObjectId slot,hud::ObjectId item,const std::function<void()>& failWrite);
    void checkPublicEditOrder(hud::ObjectId source,hud::ObjectId sibling);
    void checkPublicEditGrouping(hud::ObjectId first,hud::ObjectId second,hud::ObjectId third);
    void checkPublicBundleSelection(hud::ObjectId first,hud::ObjectId second,hud::ObjectId room,hud::ObjectId detail,
        hud::ObjectId sibling);
    void checkStaggeredShow(hud::ObjectId parent,hud::ObjectId item,hud::ObjectId child);
    void checkStudioValidationLifecycle();
    hud::ProbeState acceptedScene() const;
    hud::ProjectEditResult interactiveHistory(bool redo);
    void flushInteractive();
    bool beginObjectDrag(hud::ObjectId id);
    bool moveObjectDrag(double x,double y,bool shift=false);
    void cancelObjectDrag();
    void followSceneSelection(hud::ObjectId id);
    void inspect(hud::ObjectId id);
    std::wstring details() const;
    bool waitStopped(unsigned timeout=20000) const;
    bool close();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
