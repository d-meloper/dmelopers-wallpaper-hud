#include "native_probe_host.hpp"
#include <atomic>
#include <chrono>
#include <deque>
#include <future>
#include <fstream>
#include <iterator>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

// Compile the actual Probe and its public API into this test-only library.
// The application executable and its entry point are otherwise unchanged.
#define HUD_NATIVE_PROBE_TEST_HOST 1
#include "../src/native/image_probe.cpp"
#undef HUD_NATIVE_PROBE_TEST_HOST

namespace probe_test {
namespace {
template<class F> bool until(F&& predicate,unsigned timeout=10000) {
    const auto deadline=GetTickCount64()+timeout;
    do { if (predicate()) return true; Sleep(10); } while (GetTickCount64()<deadline);
    return false;
}
std::wstring windowText(HWND window) {
    std::wstring value(131073,L'\0');
    value.resize(SendMessageW(window,WM_GETTEXT,value.size(),reinterpret_cast<LPARAM>(value.data())));
    return value;
}
std::vector<char> sceneBytes(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("read isolated native scene bytes");
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
    if (input.bad()) throw std::runtime_error("read complete isolated native scene bytes");
    return bytes;
}
std::optional<hud::ProbeState> readDurableScene(const std::filesystem::path& path,std::recursive_mutex& writerMutex) {
    // The fixture reader must release the scene file before the atomic writer can replace it.
    std::unique_lock lock(writerMutex,std::try_to_lock);
    if (!lock) return {};
    auto saved=hud::loadProbeState(path);
    if (FAILED(saved.code) || !saved.found) return {};
    return std::move(saved.state);
}
struct OwnThreadSearch {
    DWORD thread{};
    const wchar_t* kind{};
    HWND found{};
    static BOOL CALLBACK child(HWND candidate,LPARAM data) noexcept {
        auto& search=*reinterpret_cast<OwnThreadSearch*>(data);
        DWORD process{};
        if (GetWindowThreadProcessId(candidate,&process)!=search.thread || process!=GetCurrentProcessId()) return TRUE;
        wchar_t name[128]{};
        if (GetClassNameW(candidate,name,128) && std::wstring_view(name)==search.kind) {
            search.found=candidate;return FALSE;
        }
        return TRUE;
    }
    static BOOL CALLBACK root(HWND candidate,LPARAM data) noexcept {
        auto& search=*reinterpret_cast<OwnThreadSearch*>(data);
        DWORD process{};
        if (GetWindowThreadProcessId(candidate,&process)!=search.thread || process!=GetCurrentProcessId()) return TRUE;
        child(candidate,data);
        if (!search.found) EnumChildWindows(candidate,child,data);
        return !search.found;
    }
};
HWND findOwnThreadWindow(DWORD thread,const wchar_t* kind) noexcept {
    OwnThreadSearch search{thread,kind};
    EnumThreadWindows(thread,OwnThreadSearch::root,reinterpret_cast<LPARAM>(&search));
    return search.found;
}
struct SmokeSurfaceObserver {
    HWND image{},parent{};
    unsigned observations{},geometryObservations{};
    bool invalid{};
    RECT imageRect{};
    void sample() noexcept {
        const auto candidate=findOwnThreadWindow(GetCurrentThreadId(),L"DMeloper.WallpaperHUD.ImageProbe.Image");
        if (!candidate) return;
        ++observations;
        DWORD imageProcess{},parentProcess{};
        const auto owner=GetParent(candidate);
        const auto thread=GetCurrentThreadId();
        if (GetWindowThreadProcessId(candidate,&imageProcess)!=thread || imageProcess!=GetCurrentProcessId() ||
            !owner || GetWindowThreadProcessId(owner,&parentProcess)!=thread || parentProcess!=GetCurrentProcessId()) {
            invalid=true;return;
        }
        if ((image && image!=candidate) || (parent && parent!=owner)) invalid=true;
        image=candidate;parent=owner;
        wchar_t name[32]{};
        if (!GetClassNameW(owner,name,32) || CompareStringOrdinal(name,-1,L"STATIC",-1,TRUE)!=CSTR_EQUAL ||
            (GetWindowLongPtrW(owner,GWL_STYLE)&WS_CHILD) || GetAncestor(candidate,GA_ROOT)!=owner ||
            !(GetWindowLongPtrW(candidate,GWL_STYLE)&WS_CHILD) || !IsChild(owner,candidate) ||
            IsWindowVisible(owner) || IsWindowVisible(candidate)) invalid=true;
        RECT parentClient{},imageClient{},bounds{};
        if (GetClientRect(owner,&parentClient) && GetClientRect(candidate,&imageClient) && GetWindowRect(candidate,&bounds) &&
            parentClient.right>0 && parentClient.bottom>0 && imageClient.right>0 && imageClient.bottom>0 &&
            bounds.right>bounds.left && bounds.bottom>bounds.top) {++geometryObservations;imageRect=bounds;}
        else invalid=true;
    }
};
thread_local SmokeSurfaceObserver* smokeSurfaceObserver{};
void CALLBACK observeSmokeSurface(HWND,UINT,UINT_PTR,DWORD) noexcept {
    if (smokeSurfaceObserver) smokeSurfaceObserver->sample();
}
void unregisterProbeClasses() {
    for (const auto* name:{L"DMeloper.WallpaperHUD.ImageProbe.Controls",L"DMeloper.WallpaperHUD.ImageProbe.Image",
        L"DMeloper.WallpaperHUD.ImageProbe.Desktop",L"DMeloper.WallpaperHUD.ImageProbe.Topmost",
        L"DMeloper.WallpaperHUD.ImageProbe.Selection",hud::sceneInputFocusClass,L"DMeloper.WallpaperHUD.ImageProbe.NormalInput",
        L"DMeloper.WallpaperHUD.ImageProbe.TopmostInput"}) UnregisterClassW(name,GetModuleHandleW(nullptr));
}
}
struct NativeProbeHost::Impl {
    using Work=std::function<void(hud::Probe&,HWND)>;
    static thread_local Impl* current;
    std::filesystem::path path;
    std::thread thread;
    std::atomic<DWORD> threadId{};
    std::atomic<HWND> window{};
    std::atomic<bool> stopped{true};
    std::atomic<bool> shutdownRequested{};
    bool ownThreadOnly{};
    bool liveValidationFixture{true};
    std::mutex mutex;
    std::deque<Work> work;
    std::exception_ptr failure;
    hud::Probe* probe{};
    std::optional<hud::FieldTarget> completionOwner;
    HWND find(const wchar_t* kind) const {
        if (ownThreadOnly) return findOwnThreadWindow(threadId.load(),kind);
        struct Search { DWORD thread; const wchar_t* kind; HWND found{}; } search{threadId.load(),kind};
        const auto visit=[](HWND candidate,LPARAM data)->BOOL {
            auto& value=*reinterpret_cast<Search*>(data); wchar_t name[128]{};
            GetClassNameW(candidate,name,128);
            if (GetWindowThreadProcessId(candidate,nullptr)==value.thread && std::wstring_view(name)==value.kind)
                value.found=candidate;
            return TRUE;
        };
        EnumThreadWindows(search.thread,visit,reinterpret_cast<LPARAM>(&search));
        if (!search.found && !ownThreadOnly) EnumChildWindows(GetDesktopWindow(),visit,reinterpret_cast<LPARAM>(&search));
        return search.found;
    }
    static void CALLBACK tick(HWND,UINT,UINT_PTR,DWORD) {
        auto* self=current;
        if (!self || !self->probe) return;
        const auto controls=self->find(L"DMeloper.WallpaperHUD.ImageProbe.Controls");
        if (!controls) return;
        self->window=controls;
        std::deque<Work> pending;
        { std::lock_guard lock(self->mutex); pending.swap(self->work); }
        for (auto& action:pending) action(*self->probe,controls);
        auto& probe=*self->probe;
        if (!self->shutdownRequested || probe.uiWorkDepth_ || probe.closing_ || probe.closeRequested_ ||
            probe.libraryClosing_ || !IsWindowEnabled(controls) || (probe.state_ && !probe.state_->idle())) return;
        self->shutdownRequested=false;
        SendMessageW(controls,WM_CANCELMODE,0,0);
        if (probe.input_.contextMenuOpen()) {
            self->shutdownRequested=true;
            return;
        }
        const auto saveError=probe.sceneHistory_.interactiveSaveError();
        if (probe.sceneHistory_.interactiveDirty() && FAILED(saveError)) {
            std::cerr<<"native test host could not save before shutdown (HRESULT 0x"<<std::hex
                <<static_cast<std::uint32_t>(saveError)<<std::dec<<")\n";
            { std::lock_guard lock(self->mutex); self->failure=std::make_exception_ptr(saveError); }
            // Keep the failure as the test result and close from the last durable state.
            probe.sceneHistory_.restoreAcceptedFromDurable();
            probe.sceneHistory_.resetInteractiveSave();
            probe.stateDirty_=false;
        }
        // A failed fixture may still be restoring. The UI owner can drain its work and close it.
        probe.close();
        self->shutdownRequested=probe.closeRequested_ || probe.libraryClosing_;
    }
    template<class F> auto invoke(F action) {
        using Result=std::invoke_result_t<F,hud::Probe&,HWND>;
        auto promise=std::make_shared<std::promise<Result>>(); auto future=promise->get_future();
        {
            std::lock_guard lock(mutex);
            if (stopped) throw std::runtime_error("native test host is stopped");
            work.emplace_back([promise=std::move(promise),action=std::move(action)](hud::Probe& value,HWND controls) mutable {
                try {
                    if constexpr (std::is_void_v<Result>) { action(value,controls); promise->set_value(); }
                    else promise->set_value(action(value,controls));
                } catch (...) { promise->set_exception(std::current_exception()); }
            });
        }
        // The caller must keep its captures alive until the UI action completes.
        return future.get();
    }
    bool releaseCompletion() {
        if (!completionOwner) return true;
        const auto receipt=*completionOwner;
        const auto released=invoke([receipt](hud::Probe& probe,HWND) {
            const auto result=probe.projectCompletions()(receipt);
            if (!result.durable && SUCCEEDED(result.code) && result.phase!=hud::ProjectEditPhase::Rejected) return false;
            probe.consumeProjectCompletion(receipt); return true;
        });
        if (released) completionOwner.reset();
        return released;
    }
};
thread_local NativeProbeHost::Impl* NativeProbeHost::Impl::current=nullptr;
NativeProbeHost::NativeProbeHost():impl_(std::make_unique<Impl>()) {}
NativeProbeHost::~NativeProbeHost() { close(); }
void NativeProbeHost::start(const std::filesystem::path& state,int show,bool ownThreadOnly,const std::filesystem::path& resume,
    hud::PersistenceSystem::BeforeWrite beforeWrite,bool liveValidationFixture) {
    if (impl_->thread.joinable()) throw std::runtime_error("native test host already started");
    impl_->path=std::filesystem::absolute(state); impl_->ownThreadOnly=ownThreadOnly; impl_->stopped=false;
    impl_->shutdownRequested=false;
    impl_->liveValidationFixture=liveValidationFixture;
    impl_->thread=std::thread([self=impl_.get(),show,resume,beforeWrite=std::move(beforeWrite)] {
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
        UINT_PTR timer{};
        self->threadId=GetCurrentThreadId(); Impl::current=self;
        try {
            if (FAILED(com)) throw std::runtime_error("native fixture COM initialization");
            timer=SetTimer(nullptr,0,10,Impl::tick);
            if (!timer) throw std::runtime_error("native fixture UI dispatcher");
            {
                hud::Probe probe(GetModuleHandleW(nullptr),{},{},false,self->path.wstring(),resume.wstring(),self->ownThreadOnly,beforeWrite);
                probe.studioValidationFixtureForTests_=self->liveValidationFixture;
                self->probe=&probe;
                const auto result=probe.run(show); self->probe=nullptr;
                if (result) throw std::runtime_error("native fixture message loop failed");
            }
        } catch (...) { std::lock_guard lock(self->mutex); self->failure=std::current_exception(); }
        if (timer) KillTimer(nullptr,timer);
        // Probe registers these classes on each run. Unregister only this test
        // module's classes after every normally closed fixture and worker join.
        unregisterProbeClasses();
        Impl::current=nullptr;
        if (SUCCEEDED(com)) CoUninitialize();
        self->window=nullptr;
        std::deque<Impl::Work> abandoned;
        {
            std::lock_guard lock(self->mutex);
            self->stopped=true;
            abandoned.swap(self->work);
        }
    });
    if (!until([&] {
        if (impl_->stopped) return true;
        const auto window=impl_->window.load();
        return window && SendMessageW(window,hud::devReadyQuery,0,0)==1 &&
            (!liveValidationFixture || (GetDlgItem(window,hud::ProjectStatusPanel::treeId) &&
                GetDlgItem(window,hud::ProjectStatusPanel::detailsId)));
    },20000)) throw std::runtime_error("native status panel readiness");
    if (impl_->stopped) {
        std::lock_guard lock(impl_->mutex);
        if (impl_->failure) std::rethrow_exception(impl_->failure);
        throw std::runtime_error("native fixture exited before readiness");
    }
}
int NativeProbeHost::runSmoke(const std::filesystem::path& image,const std::filesystem::path& report,bool disableGpuMetrics) {
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    if (FAILED(com)) throw std::runtime_error("native smoke fixture COM initialization");
    SmokeSurfaceObserver observer;
    const auto timer=SetTimer(nullptr,0,10,observeSmokeSurface);
    if (!timer) {CoUninitialize();throw std::runtime_error("native smoke own-surface observer timer");}
    const auto previousObserver=smokeSurfaceObserver;smokeSurfaceObserver=&observer;
    int result=1;
    std::exception_ptr failure;
    try {
        {
            hud::Probe probe(GetModuleHandleW(nullptr),image.wstring(),report.wstring(),disableGpuMetrics,{},{},true);
            result=probe.run(SW_HIDE);
        }
    } catch (...) {failure=std::current_exception();}
    KillTimer(nullptr,timer);smokeSurfaceObserver=previousObserver;
    const bool reclaimed=observer.image && observer.parent && !IsWindow(observer.image) && !IsWindow(observer.parent);
    std::cout<<"NATIVE_SURFACE_OBSERVER {\"schemaVersion\":1,\"scope\":\"smoke\",\"observations\":"<<observer.observations
        <<",\"ownershipAndHidden\":\""<<(observer.observations?(observer.invalid?"fail":"pass"):"not_observed")
        <<"\",\"geometryObservations\":"<<observer.geometryObservations<<",\"lastImageRect\":["<<observer.imageRect.left
        <<','<<observer.imageRect.top<<','<<observer.imageRect.right<<','<<observer.imageRect.bottom
        <<"],\"cleanup\":\""<<(observer.observations?(reclaimed?"pass":"fail"):"not_observed")
        <<"\",\"probeExitCode\":"<<(failure?"null":std::to_string(result))<<",\"probeException\":"<<(failure?"true":"false")<<"}\n";
    unregisterProbeClasses();CoUninitialize();
    if (failure) std::rethrow_exception(failure);
    if (observer.invalid || (observer.observations && !reclaimed) ||
        (result==0 && (!observer.observations || !observer.geometryObservations)))
        throw std::runtime_error("native smoke own-surface ownership, visibility, geometry or cleanup observation failed");
    return result;
}
HWND NativeProbeHost::controls() const { return impl_->window.load(); }
HWND NativeProbeHost::find(const wchar_t* kind) const { return impl_->find(kind); }
hud::ProjectEditResult NativeProbeHost::completion(const hud::FieldTarget& receipt) const {
    return impl_->invoke([receipt](hud::Probe& probe,HWND) { return probe.projectCompletions()(receipt); });
}
hud::FieldTarget NativeProbeHost::target(hud::ObjectId id) const {
    return impl_->invoke([id](hud::Probe& probe,HWND) { return probe.projectEditTarget(id); });
}
bool NativeProbeHost::focus(HWND window) {
    return impl_->invoke([window](hud::Probe&,HWND controls) {
        if (!window || !IsChild(controls,window)) return false;
        SetForegroundWindow(controls);
        return SetFocus(window)==window || GetFocus()==window;
    });
}
bool NativeProbeHost::keyState(int key) const {
    return impl_->invoke([key](hud::Probe&,HWND) { return (GetKeyState(key)&0x8000)!=0; });
}
hud::ProjectEditResult NativeProbeHost::edit(const hud::ProjectEditRequest& request,EditEffect expected,hud::FieldTarget* acceptedBefore) {
    if (!impl_->releaseCompletion()) throw std::runtime_error("previous native edit completion is still pending");
    hud::ProbeState previous;
    hud::FieldTarget before;
    std::vector<char> beforeBytes;
    hud::ProjectEditResult result;
    if (!until([&] {
        result=impl_->invoke([&](hud::Probe& probe,HWND) {
            // A busy retry may overlap startup/import saves. Keep the baseline
            // of the attempt actually accepted by the owning UI thread.
            before=probe.projectEditTarget(0);
            if (expected==EditEffect::Unchanged || expected==EditEffect::SaveFailure) {
                const auto baseline=probe.projectCompletions()(before);
                if (FAILED(baseline.code) || baseline.phase==hud::ProjectEditPhase::Rejected)
                    throw std::runtime_error("native no-op baseline save failed");
                if (!baseline.durable)
                    return hud::ProjectEditResult{HRESULT_FROM_WIN32(ERROR_BUSY),hud::ProjectEditPhase::Rejected,false,L"no-op baseline save pending"};
            }
            previous=scene();
            if (expected==EditEffect::Unchanged || expected==EditEffect::SaveFailure) {
                if (previous.sceneId!=before.sceneId || previous.generation!=before.generation)
                    throw std::runtime_error("native no-op baseline does not match persisted scene");
                beforeBytes=sceneBytes(impl_->path);
            }
            const auto initial=probe.projectEditor()(request);
            if (SUCCEEDED(initial.code) && initial.phase==hud::ProjectEditPhase::Queued) {
                if (!initial.receipt.operation || initial.durable)
                    throw std::runtime_error("queued native edit has no non-durable operation receipt");
                const auto sameTurn=probe.projectCompletions()(initial.receipt);
                if (FAILED(sameTurn.code) || sameTurn.phase!=hud::ProjectEditPhase::Queued || sameTurn.durable)
                    throw std::runtime_error("queued native edit completed before returning to the UI loop");
            }
            return initial;
        });
        return result.code!=HRESULT_FROM_WIN32(ERROR_BUSY);
    })) throw std::runtime_error("native editing API remained busy");
    if (acceptedBefore) *acceptedBefore=before;
    // Draft responses are synchronous and intentionally non-durable.
    if (request.intent!=hud::FieldEditIntent::Commit) return result;
    if (expected==EditEffect::SaveFailure &&
        (FAILED(result.code) || result.phase!=hud::ProjectEditPhase::Queued || !result.receipt.operation || result.durable))
        throw std::runtime_error("save-failure fixture did not reach an accepted queued native edit");
    if (SUCCEEDED(result.code)) {
        // Keep an async terminal owner available for callers' completion query;
        // release it before the next edit or normal host shutdown.
        if (result.receipt.operation) impl_->completionOwner=result.receipt;
        hud::ProjectEditResult completed;
        const auto matched=until([&] {
            completed=completion(result.receipt);
            if (FAILED(completed.code) || completed.phase==hud::ProjectEditPhase::Rejected) return true;
            if (!completed.durable || completed.phase!=hud::ProjectEditPhase::Applied) return false;
            const auto saved=hud::loadProbeState(impl_->path);
            return completed.receipt.sameOwner(result.receipt) && completed.receipt.generation==result.receipt.generation &&
                completed.receipt.operation==result.receipt.operation && SUCCEEDED(saved.code) && saved.found &&
                saved.state.sceneId==result.receipt.sceneId && saved.state.generation>=result.receipt.generation;
        });
        if (expected==EditEffect::SaveFailure) {
            const auto after=scene();
            if (!matched || SUCCEEDED(completed.code) || completed.phase!=hud::ProjectEditPhase::Rejected || completed.durable ||
                !completed.receipt.sameOwner(result.receipt) || completed.receipt.operation!=result.receipt.operation ||
                completed.receipt.generation!=result.receipt.generation || sceneBytes(impl_->path)!=beforeBytes ||
                after.sceneId!=previous.sceneId || after.generation!=previous.generation)
                throw std::runtime_error("accepted queued save failure did not reject its own receipt and preserve original durable bytes");
            return result;
        }
        if (!matched || FAILED(completed.code) || completed.phase==hud::ProjectEditPhase::Rejected) {
            const auto after=hud::loadProbeState(impl_->path);
            std::ostringstream trace;
            trace<<"accepted native edit did not become durable: variant="<<request.value.index()
                <<" code="<<result.code<<" phase="<<static_cast<unsigned>(result.phase)<<" durable="<<result.durable
                <<" receiptGeneration="<<result.receipt.generation<<" completion={code="<<completed.code
                <<",phase="<<static_cast<unsigned>(completed.phase)<<",durable="<<completed.durable<<"}"
                <<" before={scene="<<previous.sceneId<<",generation="<<previous.generation<<",selected="<<previous.selectedId
                <<"} after={load="<<after.code<<",found="<<after.found<<",scene="<<after.state.sceneId
                <<",generation="<<after.state.generation<<",selected="<<after.state.selectedId<<"}";
            for (const auto id:request.targets) {
                trace<<" target="<<id;
                const auto append=[&](const char* label,const hud::ProbeState& state) {
                    const auto found=std::find_if(state.objects.begin(),state.objects.end(),[=](const auto& object){return object.id==id;});
                    if (found!=state.objects.end()) trace<<' '<<label<<"={x="<<found->transform.x<<",y="<<found->transform.y
                        <<",scale="<<found->transform.scale<<",active="<<found->transform.active
                        <<",position="<<static_cast<unsigned>(found->transform.position)<<"}";
                };
                append("beforeTarget",previous); append("afterTarget",after.state);
            }
            if (const auto* transform=std::get_if<hud::ProjectSetTransform>(&request.value))
                trace<<" requestedTransform={x="<<transform->x<<",y="<<transform->y<<",scale="<<transform->scale<<"}";
            if (const auto* active=std::get_if<hud::ProjectSetActive>(&request.value)) trace<<" requestedActive="<<active->value;
            throw std::runtime_error(trace.str());
        }
        if (expected==EditEffect::Unchanged) {
            const auto saved=scene();
            if (result.phase!=hud::ProjectEditPhase::Applied || result.receipt.sceneId!=before.sceneId ||
                result.receipt.epoch!=before.epoch || result.receipt.generation!=before.generation ||
                saved.sceneId!=previous.sceneId || saved.generation!=previous.generation || sceneBytes(impl_->path)!=beforeBytes)
                throw std::runtime_error("expected native no-op changed the persisted scene");
        }
    }
    return result;
}
unsigned NativeProbeHost::committedFps() const {
    return impl_->invoke([](hud::Probe& probe,HWND) { return probe.committedFps(); });
}
HRESULT NativeProbeHost::previewFps(std::int64_t value,const std::string& owner) {
    return impl_->invoke([value,owner](hud::Probe& probe,HWND) { return probe.previewFps(nlohmann::json(value),owner); });
}
void NativeProbeHost::cancelFpsPreview(const std::string& owner) {
    impl_->invoke([owner](hud::Probe& probe,HWND) { probe.cancelFpsPreview(owner); });
}
hud::ProbeState NativeProbeHost::scene() const {
    const auto writerMutex=hud::profileMutex(impl_->path.parent_path());
    std::optional<hud::ProbeState> loaded;
    if (!until([&] { loaded=readDurableScene(impl_->path,*writerMutex); return loaded.has_value(); }))
        throw std::runtime_error("read isolated native scene");
    return std::move(*loaded);
}
bool NativeProbeHost::waitScene(const std::function<bool(const hud::ProbeState&)>& predicate,unsigned timeout) const {
    const auto writerMutex=hud::profileMutex(impl_->path.parent_path());
    return until([&] {
        const auto saved=readDurableScene(impl_->path,*writerMutex);
        return saved && predicate(*saved);
    },timeout);
}
void NativeProbeHost::seedInteractiveBindings(std::shared_ptr<const hud::UserEditBindingPlan> bindings) {
    if (!until([&] {return impl_->invoke([&](hud::Probe& probe,HWND) {
        if (!probe.stateReady_ || probe.restoring_ || probe.loading_ || probe.libraryBusy_ ||
            (probe.state_ && !probe.state_->idle()) || (probe.libraryService_ && !probe.libraryService_->idle())) return false;
        if (!bindings || bindings->sceneId!=probe.workspaceSceneId_) throw std::runtime_error("binding fixture scene mismatch");
        probe.libraryModel_["userEdit"]=bindings->model;
        probe.installInteractiveBindings(bindings); return true;
    });})) throw std::runtime_error("isolated native binding seed remained busy");
}
InteractiveBatchResult NativeProbeHost::interactiveInputs(std::vector<nlohmann::json> commands) {
    InteractiveBatchResult aggregate;
    for (std::size_t at=0;at<commands.size();at+=100) {
        const auto end=std::min(commands.size(),at+100);
        std::vector<nlohmann::json> chunk;
        for (auto index=at;index<end;++index) chunk.push_back(std::move(commands[index]));
        auto part=impl_->invoke([commands=std::move(chunk)](hud::Probe& probe,HWND) mutable {
        using Json=nlohmann::json;
        InteractiveBatchResult result; result.milliseconds.reserve(commands.size());
        hud::InteractiveEditMetricScope metrics(result.metrics);
        for (auto& command:commands) {
            if (!command.contains("action")) command["action"]="userEdit.set";
            command["intent"]="interactive";
            if (!command.contains("sceneId")) command["sceneId"]=probe.workspaceSceneId_;
            if (!command.contains("targetEpoch")) command["targetEpoch"]=hud::stateWireUnsigned(probe.workspaceEpoch_);
            if (!command.contains("bindingToken")) command["bindingToken"]=probe.userEditBindings_?probe.userEditBindings_->token:std::string{};
            if (!command.contains("requestId")) command["requestId"]="isolated-interactive-"+
                command.value("controlId",std::string("retry"))+"-"+command.value("sequence",std::string("0"));
            const auto began=std::chrono::steady_clock::now();
            probe.settingsCommand(command);
            result.milliseconds.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count());
            if (command.at("action")=="userEdit.set") {
                const hud::Probe::InteractiveKey key{command.at("clientId").get<std::string>(),
                    command.at("instanceId").get<std::string>(),command.at("controlId").get<std::string>()};
                const auto stream=probe.interactiveStreams_.find(key);
                result.acknowledgements.push_back(stream==probe.interactiveStreams_.end()?Json():stream->second.ack);
            }
        }
        return result;
        });
        aggregate.milliseconds.insert(aggregate.milliseconds.end(),part.milliseconds.begin(),part.milliseconds.end());
        for (auto& acknowledgement:part.acknowledgements) aggregate.acknowledgements.push_back(std::move(acknowledgement));
        aggregate.metrics.wholeSceneEncodes+=part.metrics.wholeSceneEncodes;
        aggregate.metrics.packageReads+=part.metrics.packageReads;
        aggregate.metrics.fullSceneRestores+=part.metrics.fullSceneRestores;
        aggregate.metrics.workspaceSnapshots+=part.metrics.workspaceSnapshots;
        aggregate.metrics.bindingCompiles+=part.metrics.bindingCompiles;
        aggregate.metrics.imageVisualProjectionComparisons+=part.metrics.imageVisualProjectionComparisons;
    }
    return aggregate;
}
nlohmann::json NativeProbeHost::interactiveStatus() const {
    return impl_->invoke([](hud::Probe& probe,HWND) {
        return nlohmann::json{{"acceptedGeneration",probe.sceneHistory_.acceptedGeneration()},
            {"durableGeneration",probe.sceneHistory_.durableGeneration()},{"dirty",probe.sceneHistory_.interactiveDirty()},
            {"inFlight",probe.sceneHistory_.interactiveSaveInFlight()},{"error",static_cast<std::int32_t>(probe.sceneHistory_.interactiveSaveError())},
            {"conflict",probe.sceneHistory_.interactiveConflict()},{"barrier",probe.sceneHistory_.editBarrier()},
            {"undoCount",probe.sceneHistory_.undoCount()},{"redoCount",probe.sceneHistory_.redoCount()},
            {"unpreparedText",std::count_if(probe.sceneManager_.objects().begin(),probe.sceneManager_.objects().end(),[](const auto& object){
                return object.basic.text && (!object.preparedText || object.preparedText->value!=*object.basic.text);
            })},
            {"streamCount",probe.interactiveStreams_.size()},{"busy",probe.libraryBusy_ || probe.loading_ || probe.restoring_},
            {"lastOperation",probe.libraryOperation_}};
    });
}
nlohmann::json NativeProbeHost::nativeCommand(nlohmann::json command) {
    return impl_->invoke([command=std::move(command)](hud::Probe& probe,HWND) mutable {
        if (!command.contains("requestId")) command["requestId"]="isolated-command-"+std::to_string(GetTickCount64());
        if (!command.contains("sceneId")) command["sceneId"]=probe.workspaceSceneId_;
        if (!command.contains("expectedGeneration")) command["expectedGeneration"]=hud::stateWireUnsigned(probe.workspaceGeneration_);
        probe.settingsCommand(std::move(command));return probe.libraryOperation_;
    });
}
void NativeProbeHost::checkPermanentAssetDeleteHistory(const std::string& assetId) {
    using Json=nlohmann::json;
    const auto require=[](bool condition,const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    const auto generation=impl_->invoke([&](hud::Probe& probe,HWND) {
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        require(accepted && accepted->size()>0 && probe.settingsWindow_,"initialize the isolated asset settings context");
        auto previous=accepted->materialize(),next=previous;
        previous.objects.front().transform.x-=8;
        next.objects.front().transform.x+=8;
        probe.sceneHistory_.recordSnapshot(hud::SceneSnapshot::fromState(previous),accepted);
        probe.sceneHistory_.recordSnapshot(accepted,hud::SceneSnapshot::fromState(next));
        probe.sceneHistory_.complete(false);
        // Exercise the real settings admission checks without startup WebView messages competing for receipts.
        probe.settingsWindow_=std::make_unique<hud::SettingsWindow>(probe.instance_,probe.controls_,
            std::filesystem::path(probe.stateFile_).parent_path(),[](Json) {});
        probe.settingsWindow_->open(false,probe.appSettings_);
        require(probe.settingsWindow_->isOpen(),"open the isolated settings host without taking focus");
        return accepted->generation();
    });
    const auto run=[&](const char* action,const char* requestId,const std::string& token={}) {
        impl_->invoke([&](hud::Probe& probe,HWND) {
            Json command={{"action",action},{"requestId",requestId},{"id",assetId},{"sceneId",probe.workspaceSceneId_},
                {"expectedGeneration",hud::stateWireUnsigned(generation)}};
            if (!token.empty()) command["planToken"]=token;
            probe.settingsCommand(std::move(command),true);
        });
        Json operation;
        require(until([&] {
            operation=interactiveStatus().at("lastOperation");
            return operation.value("requestId",std::string{})==requestId && operation.value("terminal",false);
        },30000),"receive the matching terminal asset deletion operation");
        return operation;
    };
    const auto checkHistory=[&](unsigned count) {
        const auto status=interactiveStatus();
        require(status.at("undoCount")==count && status.at("redoCount")==count && status.at("acceptedGeneration")==generation,
            "catalog-only asset deletion changes history only after durable success and preserves scene generation");
    };
    checkHistory(1);
    const auto plan=run(hud::planPermanentAssetDeleteAction,"isolated-history-delete-plan");
    require(SUCCEEDED(static_cast<HRESULT>(plan.at("hresult").get<std::int32_t>())) && !plan.at("durable").get<bool>(),
        "query the permanent deletion plan without persisting it");
    const auto& summary=plan.at("diagnostics").front();
    require(summary.at("canApply")==true,"the independent fixture asset can be retired");
    auto token=summary.at("planToken").get<std::string>();
    checkHistory(1);
    auto changed=token;
    changed.front()=changed.front()=='0'?'1':'0';
    const auto stale=run(hud::permanentAssetDeleteAction,"isolated-history-delete-stale",changed);
    require(stale.at("errorCode")=="ASSET_PERMANENT_DELETE_PLAN_CHANGED" && !stale.at("durable").get<bool>(),
        "a stale plan does not durably delete the asset");
    checkHistory(1);
    const auto deleted=run(hud::permanentAssetDeleteAction,"isolated-history-delete-apply",token);
    require(SUCCEEDED(static_cast<HRESULT>(deleted.at("hresult").get<std::int32_t>())) && deleted.at("durable")==true,
        "the asset deletion reaches durable completion through the actual settings adapter");
    checkHistory(0);
}

void NativeProbeHost::checkObjectLibraryDeleteShortcut(const std::string& entry) {
    using namespace hud;
    using Json=nlohmann::json;
    const auto require=[](bool result,const char* message) {
        if (!result) throw std::runtime_error(message);
    };
    const auto key=[](Probe& probe,HWND window,WPARAM value,edit_mode::ShortcutKeys keys={},
        LPARAM flags=1,HWND focus=nullptr,HWND foreground=nullptr) {
        MSG message{window,WM_KEYDOWN,value,flags};
        return probe.dispatchEditModeShortcut(message,focus?focus:window,foreground?foreground:window,keys);
    };
    require(until([&] {
        return impl_->invoke([](Probe& probe,HWND) {
            return probe.objectLibraryRows() && probe.librarySnapshotRequest_.empty() && probe.objectLibrarySceneAdmitted();
        });
    }),"wait for actual saved-object admission in the isolated profile");
    impl_->invoke([&](Probe& probe,HWND) {
        probe.setEditMode(true);
        require(probe.editMode_,"enter edit mode before opening the canvas object library");
        // This hidden scene has no live asset instance yet. The shelf can admit
        // edit mode before the library has compiled bindings for that scene.
        probe.requestLibrarySnapshot(true);
    });
    if (!until([&] {
        return impl_->invoke([](Probe& probe,HWND) {
            return probe.librarySnapshotRequest_.empty() && probe.editModeChangeReady();
        });
    })) {
        const auto state=impl_->invoke([](Probe& probe,HWND) {
            return Json{{"editMode",probe.editMode_},{"scene",probe.workspaceSceneId_},
                {"bindings",probe.userEditBindings_?probe.userEditBindings_->sceneId:std::string{}},
                {"generation",probe.workspaceGeneration_},{"accepted",probe.sceneHistory_.acceptedGeneration()},
                {"snapshot",probe.librarySnapshotRequest_},{"libraryBusy",probe.librarySceneBusy()},
                {"barrier",probe.sceneHistory_.editBarrier()},{"pointer",probe.editModePointerActive()},
                {"loading",probe.loading_ || probe.restoring_},{"writable",probe.stateWritable_}}.dump();
        });
        throw std::runtime_error("wait for the real library binding response for the edit-mode scene: "+state);
    }

    std::set<ObjectId> placed;
    for (const auto ordinal:{1,2}) {
        const auto generation=impl_->invoke([&](Probe& probe,HWND window) {
            const auto before=probe.sceneHistory_.acceptedSnapshot();
            probe.settingsCommand(Json{{"action","objectLibrary.add"},{"id",entry},{"objectLibraryCanvas",true},
                {"requestId","native-delete-shortcut-placement-"+std::to_string(ordinal)},{"sceneId",probe.workspaceSceneId_},
                {"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},{"expectedGeneration",stateWireUnsigned(probe.workspaceGeneration_)},
                {"expectedDetailRevision",stateWireUnsigned(probe.detailSceneRevision_)},
                {"placement",{{"x",120.0*ordinal},{"y",160.0},{"monitor",""}}}});
            require(probe.librarySceneBusy(),"the real canvas placement reserves the scene");
            if (ordinal==2)
                require(key(probe,window,VK_DELETE) && probe.sceneHistory_.acceptedSnapshot()==before,
                    "Delete during the second placement consumes the keystroke without changing the previous selection");
            return before->generation();
        });
        require(until([&] {
            return impl_->invoke([&](Probe& probe,HWND) {
                return !probe.librarySceneBusy() && probe.sceneHistory_.acceptedGeneration()>generation;
            });
        },15000),"the native library placement reaches its matching durable scene");
        const auto id=impl_->invoke([&](Probe& probe,HWND) {
            require(probe.selectionManager_.ids().size()==1 && probe.hasSelection() && probe.editExposed(probe.selected().id),
                "each library receipt selects its new verified object");
            return probe.selected().id;
        });
        require(placed.insert(id).second,"the library created two different objects");
    }

    const auto deletionGeneration=impl_->invoke([&](Probe& probe,HWND window) {
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={probe.selected().id};
        probe.setEditMode(false);
        probe.setEditMode(true);
        require(probe.editModeChangeReady(),"reenter edit mode after both library placements");
        const auto before=probe.sceneHistory_.acceptedSnapshot();
        for (const auto id:placed)
            require(before->object(id) && probe.editExposed(id),"no earlier blocked keystroke can delete a settled placement");
        const auto history=probe.sceneHistory_.undoCount();
        probe.objectEditorSuppressedIds_=placed;
        require(key(probe,window,'A',{true}) && probe.selectionManager_.ids()==placed,
            "focused Ctrl+A selects both eligible shelf objects and excludes the non-exposed object");
        require(probe.sceneHistory_.acceptedSnapshot()==before && probe.sceneHistory_.undoCount()==history,
            "selecting all does not commit a scene edit");
        const auto scope=probe.editModeSceneScope();
        const auto* policy=probe.editModeAssetPolicy(scope.owners.at(probe.selected().id));
        require(policy && std::ranges::find(policy->declaration.objectMenu,edit_mode::MenuAction::Remove)==policy->declaration.objectMenu.end(),
            "the actual primary object's context menu would have rejected the Delete key before native validation");
        const auto allowed=edit_mode::deleteObjects(probe.workspaceSnapshot(),scope,placed,SceneCandidateEncoding::DeferToCommit);
        require(SUCCEEDED(allowed.code) && allowed.candidate && allowed.affected==placed,
            "the same selection is authorized for deletion by the native scene owner");

        const auto field=CreateWindowExW(0,L"EDIT",L"",WS_CHILD,0,0,1,1,window,nullptr,probe.instance_,nullptr);
        require(field!=nullptr,"create an isolated text field for focus admission");
        const auto fieldForwarded=!key(probe,field,VK_DELETE,{},1,field,window);
        const auto canvasUnfocused=!key(probe,window,VK_DELETE,{},1,field,window);
        DestroyWindow(field);
        require(fieldForwarded && canvasUnfocused && probe.sceneHistory_.acceptedSnapshot()==before,
            "a text field owns its Delete and a queued canvas key cannot run after focus moves");
        require(key(probe,window,VK_DELETE) && probe.sceneHistory_.undoCount()==history+1,
            "focused Delete commits one structural history entry for the full selection");
        const auto after=probe.sceneHistory_.acceptedSnapshot();
        for (const auto id:placed) require(!after->object(id),"the selected library object was deleted");
        require(after->size()+placed.size()==before->size() && key(probe,window,VK_DELETE,{},LPARAM(1)<<30) &&
            probe.sceneHistory_.acceptedSnapshot()==after,"a repeated Delete never removes a second target");
        return after->generation();
    });
    require(waitScene([&](const ProbeState& scene) {return scene.generation==deletionGeneration;}),
        "the combined deletion becomes durable");
    require(impl_->invoke([&](Probe& probe,HWND window) {return key(probe,window,'Z',{true});}),
        "the same focused native route admits Undo");
    require(waitScene([&](const ProbeState& scene) {
        return scene.generation>deletionGeneration && std::ranges::all_of(placed,[&](ObjectId id) {
            return std::ranges::any_of(scene.objects,[=](const auto& object) {return object.id==id;});
        });
    }),"one Undo restores both original object IDs durably");
}
hud::ProbeState NativeProbeHost::liveScene() const {
    return impl_->invoke([](hud::Probe& probe,HWND) {return probe.workspaceSnapshot();});
}
std::optional<hud::ObjectId> NativeProbeHost::hoveredObject() const {
    return impl_->invoke([](hud::Probe& probe,HWND) {return probe.input_.hoveredObject();});
}
void NativeProbeHost::checkEditMarqueeBlockers(hud::ObjectId rotatedBlocker,hud::ObjectId covered,hud::ObjectId corner,
    hud::ObjectId previous,hud::ObjectId zeroBlocker,hud::ObjectId zeroTarget,hud::ObjectId alias,
    hud::ObjectId sourceItem,hud::ObjectId aliasCovered,hud::ObjectId aliasCorner) {
    using namespace hud;
    impl_->invoke([=](Probe& probe,HWND) {
        const auto require=[](bool result,const char* message) {
            if (!result) throw std::runtime_error(message);
        };
        probe.resetSceneInteraction(true);
        auto bindings=std::make_shared<UserEditBindingPlan>();
        bindings->sceneId=probe.workspaceSceneId_;
        for (const auto& object:probe.sceneManager_.objects()) bindings->editWorkspaceMembers.insert(object.id);
        probe.userEditBindings_=std::move(bindings);
        const auto& objects=probe.sceneManager_.objects();
        const auto& graph=probe.sceneManager_.graph();
        const auto& hierarchy=probe.sceneCache_.hierarchy(objects,graph);
        const auto& geometry=probe.sceneCache_.geometries(objects,graph,probe.screen_);
        const auto body=[&](ObjectId id) -> const Geometry& {
            const auto& value=geometry.at(hierarchy.indices.at(id));
            require(value.has_value(),"the marquee fixture has its native input geometry");
            return *value;
        };
        const auto midpoint=[](PixelRect bounds) {
            return Point{(double(bounds.left)+bounds.right)*0.5,(double(bounds.top)+bounds.bottom)*0.5};
        };
        const auto encloses=[](PixelRect outer,PixelRect inner) {
            return outer.left<=inner.left && outer.top<=inner.top && outer.right>=inner.right && outer.bottom>=inner.bottom;
        };
        const auto marquee=[&](PixelRect bounds,bool add) {
            probe.beginMarquee({double(bounds.left),double(bounds.top)},add);
            probe.selectMarquee({double(bounds.right),double(bounds.bottom)});
        };

        const auto hiddenIndex=hierarchy.indices.at(zeroBlocker);
        const auto& hidden=objects[hiddenIndex];
        const auto hiddenTarget=body(zeroTarget).window;
        require(probe.editMode_ && hidden.image() && hidden.basic.image->scale==0 &&
            hidden.object.blockEditInput && probe.presentation_.present(hiddenIndex) &&
            encloses(body(zeroBlocker).window,hiddenTarget),"prepare the zero-scale marquee blocker over the ordinary target");
        marquee(hiddenTarget,false);
        const auto& selection=probe.selectionManager_.ids();
        require(selection==std::set<ObjectId>{zeroTarget},"a zero-scale image does not mask a rear marquee target");
        probe.cancelDrag();

        const auto& rotated=body(rotatedBlocker);
        const auto centreBounds=body(covered).window,cornerBounds=body(corner).window;
        require(rotated.rotation==45 && objects[hierarchy.indices.at(rotatedBlocker)].object.blockEditInput &&
            encloses(rotated.window,centreBounds) && encloses(rotated.window,cornerBounds) &&
            containsGeometry(rotated,midpoint(centreBounds),probe.screen_) &&
            !containsGeometry(rotated,midpoint(cornerBounds),probe.screen_) &&
            !objects[hierarchy.indices.at(previous)].object.active,
            "prepare covered and visible targets in the same rotated bounds and an inactive tree selection");
        InputSystem::PresentedHit hit;
        bool inputCovered=false;
        require(!probe.hitEditInput(midpoint(centreBounds),hit,&inputCovered) && inputCovered &&
            objects[hit.bodySource].id==rotatedBlocker,
            "the exposed input blocker owns and rejects the covered click");
        const auto blockedHover=probe.editorHoverAt(midpoint(centreBounds));
        require(!blockedHover.outline,
            "hover neither highlights the exposed input blocker nor reaches the covered object");
        require(probe.editorHoverAt(midpoint(cornerBounds)).outline==corner,
            "hover still highlights an exposed object outside the blocker");
        probe.changeSelection({covered,previous},previous,true,false,true);
        marquee({std::min(centreBounds.left,cornerBounds.left),std::min(centreBounds.top,cornerBounds.top),
            std::max(centreBounds.right,cornerBounds.right),std::max(centreBounds.bottom,cornerBounds.bottom)},true);
        require(selection==std::set<ObjectId>{corner,previous},
            "Ctrl-add selects the exposed corner, removes the covered member and retains the inactive selection");
        probe.cancelDrag();
        require(selection==std::set<ObjectId>{covered,previous},"cancel restores the exact original selection");

        const auto underAlias=body(aliasCovered).window,outsideAlias=body(aliasCorner).window;
        const auto aliasPoint=midpoint(underAlias);
        inputCovered=false;
        require(!probe.hitEditInput(aliasPoint,hit,&inputCovered) && inputCovered &&
            objects[hit.physical].id==alias && objects[hit.bodySource].id==sourceItem &&
            objects[hit.physical].object.blockEditInput && !objects[hit.bodySource].object.blockEditInput,
            "the blocked unpainted Slot consumes clicks through its protruding linked Item");
        require(!probe.editorHoverAt(aliasPoint).outline && !probe.hitObject(aliasPoint,Probe::Hit::Drag),
            "the blocked alias cannot highlight or receive an edit drag");
        require(probe.hitObject(aliasPoint,Probe::Hit::RightClick,nullptr,true,&hit) && objects[hit.physical].id==alias,
            "an edit blocker preserves right-click admission");
        marquee({std::min(underAlias.left,outsideAlias.left),std::min(underAlias.top,outsideAlias.top),
            std::max(underAlias.right,outsideAlias.right),std::max(underAlias.bottom,outsideAlias.bottom)},false);
        require(selection==std::set<ObjectId>{aliasCorner},
            "the protruding alias masks the rear object only inside the rotated projection");
        probe.cancelDrag();
        probe.resetSceneInteraction(false);
    });
}
hud::ObjectId NativeProbeHost::checkPublicEditPlacement(hud::ObjectId container,hud::ObjectId anchor,hud::ObjectId source) {
    using namespace hud;
    using namespace hud::edit_mode;
    const auto require=[](bool value,const char* message) {
        if (!value) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.isolatedDesktopForTests_ && probe.libraryInitialized_ && probe.stateWritable_ &&
                !probe.libraryBusy_ && probe.librarySnapshotRequest_.empty() && probe.studioWorkspaceDirty_ &&
                probe.userEditBindings_ && probe.userEditBindings_->editModeSources.contains(source);
        });
    }),"install the original edit plan from the isolated inventory asset");

    impl_->invoke([&](Probe& probe,HWND) {
        // Keep all consumer windows out of the test so native canvas demand must
        // drive the binding handoff. The hit tests use physical coordinates directly.
        probe.settingsTab_=1;
        probe.changeSelection({},std::nullopt,true,false);
        probe.setEditMode(true);
        require(probe.editMode_ && probe.editExposed(source),"enter edit mode on the verified public asset");
    });
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return !probe.environmentQueue_.pending() && !probe.libraryBusy_ && probe.librarySnapshotRequest_.empty();
        });
    }),"let the edit-mode environment update finish before queuing the catalog-only command");

    const auto [copy,editToken,copyPoint,backdropPoint]=impl_->invoke([&](Probe& probe,HWND) {
        const auto bindings=probe.userEditBindings_;
        const auto& authoredOrigin=bindings->editModeSources.at(source);
        const auto* policy=probe.editModeAssetPolicy(authoredOrigin.instanceId);
        require(policy && policy->anchors.contains(anchor),"the verified package admits this backdrop as an anchor");
        const auto snapshot=probe.sceneHistory_.acceptedSnapshot();
        const auto* sourceObject=snapshot->object(source);
        require(sourceObject!=nullptr,"find the public inventory source");
        const auto* definition=policy->publicCopy(authoredOrigin.source);
        require(definition!=nullptr,"resolve the exact inventory copy definition");
        const auto origin=authoredOrigin;
        auto clipboard=captureClipboard(*bindings,*snapshot,std::array{source},
            [&](ObjectId id) {return id==source?std::optional(origin):std::nullopt;});
        require(clipboard.size()==1,"copy only the public inventory object");
        auto& node=clipboard.front();
        editModeUsePrefabShape(node,definition->components);
        const auto world=probe.worldTransforms(true);
        require(bool(world) && world->contains(container) && world->contains(anchor) && world->contains(source),
            "resolve the open inventory presentation");
        const auto& basis=world->at(anchor);
        const auto& inventory=world->at(container);
        const auto& original=world->at(source);
        const Point destination{original.x+128,original.y+64};
        const auto pixel=probe.screen_.toPixels(destination,basis.monitorId);
        const auto objectAt=[&](std::optional<std::size_t> index) -> std::optional<ObjectId> {
            return index?std::optional(probe.sceneManager_.objects()[*index].id):std::nullopt;
        };
        require(objectAt(probe.hitObject(pixel,Probe::Hit::RightClick))==anchor &&
            probe.sceneManager_.graph().parent(anchor)==container,"the open inventory backdrop receives the destination right hit");
        const auto relative=unrotateScenePoint({destination.x-inventory.x,destination.y-inventory.y},inventory.rotation);
        Placement placement{origin.instanceId,container,
            {relative.x/inventory.scale,relative.y/inventory.scale},
            basis.position,basis.sortingLayer,basis.behindDesktopIcons,basis.monitorId,policy->creationScript};
        const std::array nodes{PreparedNode{instantiatePublicObjectCopy(node,0,*definition),origin,node.parent}};
        auto change=insertObjects(probe.workspaceSnapshot(),probe.editModeSceneScope(),nodes,placement,{},
            SceneCandidateEncoding::DeferToCommit);
        require(SUCCEEDED(change.code) && change.selected.has_value(),"allocate the Inventory sibling through the public scene mutation");
        const auto copy=*change.selected;

        InteractiveEditMetrics preparationMetrics;
        auto candidate=*change.candidate;
        candidate.generation=snapshot->generation()+1;
        const auto prepared=[&] {
            const InteractiveEditMetricScope count(preparationMetrics);
            return probe.sceneHistory_.prepareCandidate(candidate);
        }();
        require(SUCCEEDED(prepared.code),"prepare an actual publishing-path candidate");
        if (preparationMetrics.sceneMetadataParses!=1 || preparationMetrics.wholeSceneEncodes!=1)
            throw std::runtime_error("structural preparation must parse metadata and encode once; observed parses="+
                std::to_string(preparationMetrics.sceneMetadataParses)+", encodes="+
                std::to_string(preparationMetrics.wholeSceneEncodes));
        std::vector<unsigned char> independentlyEncoded;
        require(SUCCEEDED(encodeProbeState(prepared.edit.candidate,independentlyEncoded)) &&
            independentlyEncoded==prepared.edit.encodedCandidate,
            "the ordinary codec produces the same bytes as the prepared structural candidate");

        const auto durable=probe.sceneHistory_.durableGeneration();
        const auto undoCount=probe.sceneHistory_.undoCount();
        const auto rejectBeforePresentation=[&](ProbeState rejected,const char* message) {
            rejected.generation=snapshot->generation();
            InteractiveEditMetrics metrics;
            const InteractiveEditMetricScope count(metrics);
            require(probe.commitEditModeChange({S_OK,std::move(rejected),{copy}})==E_INVALIDARG &&
                metrics.sceneSynchronizations==0 && !probe.sceneManager_.find(copy) &&
                probe.sceneHistory_.acceptedSnapshot()==snapshot && probe.sceneHistory_.undoCount()==undoCount &&
                probe.sceneHistory_.durableGeneration()==durable,message);
        };
        auto malformed=candidate;
        malformed.libraryMetadata="{";
        rejectBeforePresentation(std::move(malformed),"malformed metadata cannot publish a structural change");
        auto badGraph=candidate;
        badGraph.links.push_back({copy,copy});
        rejectBeforePresentation(std::move(badGraph),"a cyclic graph cannot publish a structural change");
        auto oversized=candidate;
        const auto newObject=std::ranges::find(oversized.objects,copy,&SavedObject::id);
        require(newObject!=oversized.objects.end(),"find the new object for the writer-limit check");
        newObject->name.assign(stateLimits::stringUnits+1,L'a');
        rejectBeforePresentation(std::move(oversized),"a writer-limit failure cannot publish a structural change");

        probe.librarySnapshotDirty_=true;
        probe.requestLibrarySnapshot(true);
        const auto staleRequest=probe.librarySnapshotRequest_;
        require(!staleRequest.empty(),"queue a real binding snapshot of the scene before insertion");
        probe.settingsCommand({{"action","asset.favorite"},{"id",policy->assetId},{"value",true},
            {"requestId","edit-mode-catalog-reply"}});
        if (!probe.libraryBusy_ || probe.libraryBusyRequest_!="edit-mode-catalog-reply") {
            const auto worker=probe.libraryService_->operation("edit-mode-catalog-reply");
            const nlohmann::json admission={{"bridge",probe.libraryOperation_},{"worker",worker},
                {"environmentPending",probe.environmentQueue_.pending()},
                {"historyTraversalPending",probe.sceneHistory_.traversalPending()}};
            throw std::runtime_error("queue a catalog-only command with the same earlier scene: "+admission.dump());
        }
        require(probe.editModeChangeReady() && !probe.librarySceneBusy(),"the real catalog command leaves the scene editable");
        const auto sourcePoint=probe.screen_.toPixels({original.x,original.y},original.monitorId);
        InputSystem::PresentedHit focusHit{};
        require(objectAt(probe.hitEditInput(sourcePoint,focusHit))==source,
            "the editable canvas object remains a valid click target during the catalog command");
        const auto releasePendingClick=[&] {
            probe.input_.beginClick(source);
            probe.imageMessage(probe.imageWindow_,WM_LBUTTONUP,0,0);
            return !probe.editModePointerActive();
        };
        const auto focusRequests=probe.sceneInputFocusRequestsForTests_;
        probe.focusSceneInput(probe.imageWindow_,sourcePoint,focusHit.physical,true);
        const bool pointerReleased=releasePendingClick();
        const bool focusRequested=probe.sceneInputFocusRequestsForTests_==focusRequests+1;
        if (!focusRequested || !pointerReleased)
            throw std::runtime_error("a catalog-only command blocked canvas input: focus requested="+
                std::to_string(focusRequested)+", pointer released="+std::to_string(pointerReleased));
        const auto generationBeforeRelease=probe.sceneHistory_.acceptedGeneration();
        probe.libraryBusyWritesScene_=true;
        probe.focusSceneInput(probe.imageWindow_,sourcePoint,focusHit.physical,true);
        const bool writerReleased=releasePendingClick();
        probe.libraryBusyWritesScene_=false;
        require(writerReleased && probe.sceneInputFocusRequestsForTests_==focusRequests+1 &&
            probe.sceneHistory_.acceptedGeneration()==generationBeforeRelease,
            "a scene writer still blocks focus and edits while canceling an earlier press on release");
        const auto approveStructure=[&](std::string_view operation,auto&& apply) {
            const auto previousGeneration=probe.sceneHistory_.acceptedGeneration();
            InteractiveEditMetrics metrics;
            {
                const InteractiveEditMetricScope count(metrics);
                apply();
            }
            if (metrics.wholeSceneEncodes!=1 || metrics.fullSceneRestores>1 || metrics.sceneSynchronizations!=1 ||
                probe.sceneHistory_.acceptedGeneration()!=previousGeneration+1 ||
                probe.sceneHistory_.durableGeneration()!=durable || probe.librarySnapshotRequest_!=staleRequest)
                throw std::runtime_error(std::string(operation)+" did not encode, present and accept once before background replies; encodes="+
                    std::to_string(metrics.wholeSceneEncodes)+", restores="+std::to_string(metrics.fullSceneRestores)+
                    ", synchronizations="+std::to_string(metrics.sceneSynchronizations));
        };
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={copy};
        approveStructure("public insertion",[&] {
            require(SUCCEEDED(probe.prepareEditModeChange(std::move(change))),"commit the inserted object to the real native scene");
        });
        require(probe.editMode_ && probe.librarySnapshotRequest_==staleRequest && probe.selectionManager_.ids()==std::set<ObjectId>{copy},
            "the accepted copy becomes the edit selection before the worker can publish");
        const auto& immediate=*probe.userEditBindings_;
        require(immediate.editWorkspaceMembers.contains(copy) && immediate.editModeSources.contains(copy),
            "accepted insertion publishes its verified editor membership and source before the worker can publish");
        const auto model=objectEditorModel(immediate,*probe.sceneHistory_.acceptedSnapshot(),{copy});
        require(std::ranges::any_of(model.at("rows"),[](const auto& row) {
            return row.value("field",std::string{})=="rectangle.opacity" && !row.value("disabled",false);
        }),"the immediate editor can display the copy's portable public control");
        probe.runEditModeMenu(pixel,copy,MenuAction::Copy);
        require(probe.editModeClipboard_ && probe.editModeClipboard_->nodes.size()==1 &&
            std::ranges::any_of(probe.editModeClipboard_->nodes.front().fields.scalars,[](const auto& field) {
                return field.field=="rectangle.opacity";
            }),"copy the accepted object's current public fields without waiting for a catalog response");

        const auto duplicate=probe.sceneManager_.nextObjectId();
        probe.objectEditorSuppressedIds_={duplicate};
        approveStructure("public duplication",[&] {probe.runEditModeMenu(pixel,copy,MenuAction::Duplicate);});
        require(probe.sceneHistory_.acceptedSnapshot()->object(duplicate) &&
            probe.userEditBindings_->editModeSources.contains(duplicate) &&
            probe.selectionManager_.ids()==std::set<ObjectId>{duplicate},
            "duplicate the accepted copy directly while the original catalog request remains unresolved");
        const auto replayDuplicate=[&](bool redo) {
            const auto previousGeneration=probe.sceneHistory_.acceptedGeneration();
            InteractiveEditMetrics metrics;
            const InteractiveEditMetricScope count(metrics);
            const auto result=probe.applySceneHistory(redo);
            if (SUCCEEDED(result.code)) require(metrics.sceneSynchronizations==1 && !result.durable &&
                probe.sceneHistory_.acceptedGeneration()==previousGeneration+1 &&
                probe.sceneHistory_.durableGeneration()==durable && probe.librarySnapshotRequest_==staleRequest,
                "structural history presents once and accepts the new generation before background replies");
            return result;
        };
        probe.objectEditorSuppressedIds_={copy};
        require(SUCCEEDED(replayDuplicate(false).code) &&
            !probe.sceneHistory_.acceptedSnapshot()->object(duplicate) &&
            !probe.userEditBindings_->editModeSources.contains(duplicate) &&
            probe.selectionManager_.ids()==std::set<ObjectId>{copy},
            "structural Undo removes the duplicate's editor authorization before republishing selection");
        probe.objectEditorSuppressedIds_={duplicate};
        require(SUCCEEDED(replayDuplicate(true).code) &&
            probe.userEditBindings_->editModeSources.contains(duplicate) &&
            probe.selectionManager_.ids()==std::set<ObjectId>{duplicate},
            "structural Redo immediately restores the verified duplicate source");
        probe.objectEditorSuppressedIds_.clear();
        approveStructure("public deletion",[&] {probe.runEditModeMenu(pixel,duplicate,MenuAction::Remove);});
        require(!probe.sceneHistory_.acceptedSnapshot()->object(duplicate) && !probe.sceneManager_.find(duplicate) &&
            probe.userEditBindings_ && !probe.userEditBindings_->editModeSources.contains(duplicate),
            "deletion removes the duplicate from the accepted and live scene with its verified authority");
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={duplicate};
        require(SUCCEEDED(replayDuplicate(false).code) && probe.sceneHistory_.acceptedSnapshot()->object(duplicate) &&
            probe.userEditBindings_ && probe.userEditBindings_->editModeSources.contains(duplicate),
            "Undo immediately restores the deleted duplicate and its authority");
        probe.objectEditorSuppressedIds_={copy};
        require(SUCCEEDED(probe.applySceneHistory(false).code) &&
            probe.selectionManager_.ids()==std::set<ObjectId>{copy},
            "undo the second duplicate before testing inventory reaches");
        InputSystem::PresentedHit leftHit;
        require(objectAt(probe.hitEditInput(pixel,leftHit))==copy,"the open Inventory gives the accepted copy its left input");
        probe.updateEditorHover(pixel);
        require(probe.editorHover_.outline==copy,"the open Inventory gives the accepted copy immediate edit hover");

        const auto backdropPixel=probe.screen_.toPixels({destination.x+100,destination.y},basis.monitorId);
        bool backdropCovered=false;
        require(!probe.hitEditInput(backdropPixel,leftHit,&backdropCovered) && backdropCovered,
            "the backdrop contributes coverage without a left-click receiver");
        probe.controlsMessage(editModeOverlayEvent,static_cast<WPARAM>(EditModeOverlay::Event::ExitRequested),0);
        require(!probe.editMode_ && probe.canEditObjectWorkspace(),
            "the overlay exit dispatcher leaves edit mode during binding refresh and keeps menu entry available");
        return std::tuple{copy,probe.userEditBindings_->token,pixel,backdropPixel};
    });
    const auto catalogReplySettled=until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            const auto reply=probe.libraryService_->operation("edit-mode-catalog-reply");
            return !probe.libraryBusy_ && reply.value("consumed",false) && reply.value("terminal",false) &&
                reply.value("hresult",std::int32_t{E_FAIL})==S_OK &&
                probe.librarySnapshotRequest_.empty() && probe.userEditBindings_ && probe.userEditBindings_->token==editToken &&
                probe.userEditBindings_->editModeSources.contains(copy) && probe.editExposed(copy);
        });
    });
    if (!catalogReplySettled) {
        const auto details=impl_->invoke([&](Probe& probe,HWND) {
            const auto& bindings=probe.userEditBindings_;
            return nlohmann::json{{"busy",probe.libraryBusy_},
                {"catalogReply",probe.libraryService_->operation("edit-mode-catalog-reply")},
                {"snapshotPending",!probe.librarySnapshotRequest_.empty()},
                {"matchingToken",bindings && bindings->token==editToken},
                {"verifiedCopy",bindings && bindings->editModeSources.contains(copy)},
                {"copyExposed",probe.editExposed(copy)}}.dump();
        });
        throw std::runtime_error("the verified catalog reply did not preserve equivalent edit authority: "+details);
    }
    impl_->invoke([&](Probe& probe,HWND) {
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={copy};
        probe.setEditMode(true,copy);
        require(probe.editMode_ && probe.selectionManager_.ids()==std::set<ObjectId>{copy},
            "reenter edit mode and select the verified copy without a restart");
        InputSystem::PresentedHit hit;
        bool covered=false;
        require(!probe.hitEditInput(backdropPoint,hit,&covered) && covered,
            "the open Inventory still covers its backdrop after the catalog operation");
        probe.activateObject(anchor);
        require(probe.sceneManager_.find(container)->object.active && probe.editMode_,
            "an input-blocking backdrop cannot dispatch its normal-mode close action during editing");
        require(probe.setObjectsActive({container},false) && !probe.hitEditInput(copyPoint,hit),
            "closing Inventory hides the copy without ending edit mode");
        require(probe.setObjectsActive({container},true),"reopen the Inventory");
        const auto reopened=probe.hitEditInput(copyPoint,hit);
        require(reopened && probe.sceneManager_.objects()[*reopened].id==copy && probe.editMode_,
            "reopening Inventory restores the copy's edit input within the same session");
        probe.setEditMode(false);
    });
    return copy;
}
void NativeProbeHost::checkEditModeCut(hud::ObjectId source,hud::ObjectId child,hud::ObjectId replacement,hud::ObjectId detail,
    std::wstring_view detailName,const std::function<void()>& rejectNextWrite) {
    using namespace hud;
    using edit_mode::MenuAction;
    const auto require=[](bool result,const char* message) {
        if (!result) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.libraryInitialized_ && probe.librarySnapshotRequest_.empty() && !probe.libraryBusy_ &&
                probe.canEditObjectWorkspace() && probe.userEditBindings_ &&
                probe.userEditBindings_->editModeSources.contains(source);
        });
    }),"wait for the isolated cut fixture to publish verified ownership");
    impl_->invoke([&](Probe& probe,HWND) {
        probe.setEditMode(true,source);
        require(probe.editModeChangeReady() && probe.editExposed(source) && probe.editExposed(replacement),
            "enter root edit mode with the fixture's source and replacement");
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        probe.runEditModeMenu({},source,MenuAction::Cut);
        require(probe.editModeClipboard_ && probe.editModeClipboard_->cut && probe.editModeCutOpacity(source)==0.5f &&
            probe.editModeCutOpacity(child)==0.5f && probe.editModeCutOpacity(replacement)==1.0f &&
            probe.sceneHistory_.acceptedSnapshot()==accepted,"cut dims the whole subtree without accepting a scene edit");
        probe.runEditModeMenu({},std::nullopt,MenuAction::Copy);
        require(probe.editModeCutOpacity(source)==0.5f,"an unavailable Copy command leaves the cut armed");
        probe.changeSelection({replacement},replacement,true,false,true);
        probe.runEditModeMenu({},replacement,MenuAction::Copy);
        require(probe.editModeClipboard_ && !probe.editModeClipboard_->cut && probe.editModeCutOpacity(source)==1.0f,
            "copying a real object replaces the pending cut and restores the original appearance");
        probe.changeSelection({source},source,true,false,true);
        probe.runEditModeMenu({},source,MenuAction::Cut);
        require(probe.handleEditModeEscape() && probe.editMode_ && !probe.editModeClipboard_ &&
            probe.editModeCutOpacity(source)==1.0f && probe.sceneHistory_.acceptedSnapshot()==accepted,
            "the first otherwise unhandled Escape cancels only the cut");
        probe.runEditModeMenu({},source,MenuAction::Cut);
        require(probe.editModeClipboard_ && probe.editModeClipboard_->cut,"arm the cut before resizing another object");
        probe.changeSelection({replacement},replacement,true,false,true);
        require(probe.synchronizeScene(Probe::SceneSync::EditorPreview) && probe.sceneResizeControls_ &&
            probe.sceneResizeControls_->basis,"compose the replacement's real canvas resize controls");
        const auto controls=*probe.sceneResizeControls_;
        const auto handle=std::ranges::find_if(controls.handles,[](const auto& circle) {
            return circle.hit.handle.x==1 && circle.hit.handle.y==0;
        });
        require(handle!=controls.handles.end(),"find the replacement's right resize handle");
        const auto press=handle->center;
        probe.sceneResizeGesture_=Probe::SceneResizeGesture{
            controls,probe.screen_,handle->hit,nullptr,probe.workspaceEpoch_,press,press,{}};
        probe.updateSceneResize({press.x+30,press.y},false);
        require(probe.sceneResizeGesture_ && probe.editModeResizePreview_ &&
            !probe.sceneResizeGesture_->candidate.objects.empty() && probe.sceneHistory_.acceptedSnapshot()==accepted,
            "preview a real resize without changing the accepted scene while the cut is armed");
        require(probe.handleEditModeEscape() && probe.editMode_ && !probe.editModeClipboard_ &&
            !probe.sceneResizeGesture_ && !probe.editModeResizePreview_ && probe.editModeCutOpacity(source)==1.0f &&
            probe.sceneHistory_.acceptedSnapshot()==accepted && probe.sceneHistory_.undoCount()==0,
            "Escape clears an armed cut and its concurrent resize preview without accepting an edit");
        require(probe.handleEditModeEscape() && !probe.editMode_,"the next Escape exits edit mode");
        probe.setEditMode(true,source);
        require(probe.editModeChangeReady(),"return to the same root edit scope");
    });
    const auto baseline=impl_->invoke([&](Probe& probe,HWND) {
        probe.runEditModeMenu({},source,MenuAction::Cut);
        require(probe.editModeClipboard_ && probe.editModeClipboard_->cut,"arm the native cut before switching scenes");
        require(probe.switchDetailScene(probe.detailSceneInput(detail_scene::TransitionSource::EditModeMenu),detailName) &&
            probe.activeDetailSceneId()==detail && probe.editMode_ && probe.editModeCutOpacity(source)==0.5f,
            "opening the detail scene keeps the cut in the same editing session");
        return probe.sceneHistory_.acceptedSnapshot();
    });
    const auto paste=[&] {
        require(until([&] {
            return impl_->invoke([](Probe& probe,HWND) {
                return !probe.sceneHistory_.interactiveSaveInFlight() && !probe.sceneHistory_.hasInFlightSave() &&
                    !probe.sceneHistory_.hasLatestSave() && probe.editModeChangeReady();
            });
        }),"wait for the preceding writer to release the cut's placement window");
        impl_->invoke([&](Probe& probe,HWND) {
            const auto world=probe.worldTransforms(true);
            require(world && world->contains(detail),"resolve the destination's displayed position");
            const auto& position=world->at(detail);
            const auto point=probe.screen_.toPixels({position.x+120,position.y+80},position.monitorId);
            probe.runEditModeMenu(point,std::nullopt,MenuAction::Paste);
            require(probe.pendingEditModeCutPlacement_.has_value(),"send the one native cut candidate to the scene writer");
        });
        require(until([&] {
            return impl_->invoke([](Probe& probe,HWND) { return !probe.pendingEditModeCutPlacement_; });
        }),"observe the terminal result of the cut's own write");
    };
    rejectNextWrite();
    paste();
    impl_->invoke([&](Probe& probe,HWND) {
        require(probe.activeDetailSceneId()==detail && probe.sceneHistory_.acceptedSnapshot()==baseline &&
            !probe.sceneManager_.graph().parent(source) && probe.sceneManager_.graph().parent(child)==source &&
            probe.editModeClipboard_ && probe.editModeClipboard_->cut && probe.editModeCutOpacity(source)==0.5f &&
            probe.sceneHistory_.undoCount()==0,"save failure restores the original placement, children, history and armed cut");
    });
    paste();
    impl_->invoke([&](Probe& probe,HWND) {
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        require(accepted->size()==baseline->size() && accepted->object(source) && accepted->object(child) &&
            probe.sceneManager_.graph().parent(source)==detail && probe.sceneManager_.graph().parent(child)==source &&
            accepted->object(source)->basic.rectangle==baseline->object(source)->basic.rectangle &&
            accepted->object(child)->name==baseline->object(child)->name &&
            probe.sceneHistory_.durableGeneration()==accepted->generation() && probe.sceneHistory_.undoCount()==1 &&
            !probe.editModeClipboard_ && probe.editModeCutOpacity(source)==1.0f,
            "a successful retry keeps IDs and values, persists the new parent and consumes the cut");
        probe.runEditModeMenu({},std::nullopt,MenuAction::Paste);
        require(!probe.pendingEditModeCutPlacement_ && probe.sceneHistory_.acceptedSnapshot()==accepted,
            "repeating Paste cannot duplicate a consumed cut");
        require(probe.handleEditModeEscape() && !probe.editMode_ && probe.sceneHistory_.acceptedSnapshot()==accepted,
            "Escape exits without undoing an approved move");
    });
}

void NativeProbeHost::checkRenamedDetailContextMenu(hud::ObjectId opener,hud::ObjectId detail) {
    using namespace hud;
    impl_->invoke([=](Probe& probe,HWND) {
        const auto require=[](bool ok,const char* description) {
            if (!ok) throw std::runtime_error(description);
        };
        const auto closeToken=probe.detailSceneInput(detail_scene::TransitionSource::EditModeMenu);
        require(probe.switchDetailScene(closeToken,{}) && probe.editMode_ && !probe.activeDetailSceneId(),
            "return to the edit canvas for the authored detail opener");
        const auto* initial=probe.sceneHistory_.acceptedSnapshot()->object(detail);
        require(initial && !probe.editModeMember(detail) && !probe.editExposed(detail),
            "the installed detail root is structural and stays outside the editable members");
        const auto initialName=initial->name;
        const bool english=objectEditorEnglish(probe.appSettings_);
        const auto observeOpenRow=[&](ObjectId surface,std::optional<std::wstring_view> name,bool choose) {
            std::wstring expected;
            if (name) expected=english?L"Open "+std::wstring(*name):std::wstring(*name)+L" 열기";
            bool observedMenu=false;
            unsigned matchingRows{};
            auto openRows=nlohmann::json::array();
            ScopedEditModePopupProbe capture([&](std::span<const canvas_menu::Item> rows) {
                observedMenu=true;
                if (name) require(!rows.empty() && rows.front().icon==canvas_menu::Icon::OpenDetailScene &&
                    rows.front().enabled && rows.front().label==expected,
                    "the detail-open action is the first row of the edit-mode menu");
                UINT command{};
                for (const auto& row:rows) {
                    if (row.icon!=canvas_menu::Icon::OpenDetailScene) continue;
                    openRows.push_back({{"label",profile_detail::utf8(row.label)},{"enabled",row.enabled}});
                    if (!row.enabled || row.label!=expected) continue;
                    ++matchingRows;
                    command=row.command;
                }
                return choose?command:0u;
            });
            probe.runEditModeMenu({},surface,{},{},surface);
            if (!observedMenu || (name?matchingRows!=1:!openRows.empty()))
                throw std::runtime_error("detail-open menu mismatch for surface "+std::to_string(surface)+
                    " expected "+(name?profile_detail::utf8(expected):"no open row")+" found "+openRows.dump()+
                    (observedMenu?"":" (menu did not open)"));
        };
        const auto slot=probe.sceneManager_.graph().parent(opener);
        const auto hotbar=slot?probe.sceneManager_.graph().parent(*slot):std::nullopt;
        require(hotbar.has_value(),"resolve the same owner's undeclared Hotbar surface");
        observeOpenRow(*hotbar,std::nullopt,false);
        observeOpenRow(opener,initialName,false);
        require(!probe.activeDetailSceneId(),"leave the scene closed when its menu is dismissed");

        const std::wstring renamed=L"우클릭 열기 검증 🧪";
        auto change=detail_scene::rename(*probe.sceneHistory_.acceptedState(),detail,renamed);
        require(SUCCEEDED(probe.prepareEditModeChange(std::move(change),Probe::SceneChangeSource::AppSettings)),
            "rename the content through the existing native settings transaction");
        observeOpenRow(opener,renamed,true);
        require(probe.activeDetailSceneId()==detail && probe.editMode_,
            "the renamed menu opens the same detail content in the current edit session");
    });
}

nlohmann::json NativeProbeHost::measureEditModeCutLatency(hud::ObjectId source,hud::ObjectId detail,
    std::wstring_view detailName) {
    using namespace hud;
    using edit_mode::MenuAction;
    using Clock=EditModeCutTimings::Clock;
    const auto require=[](bool passed,const char* message) {
        if (!passed) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.libraryInitialized_ && !probe.libraryBusy_ && probe.librarySnapshotRequest_.empty() &&
                probe.canEditObjectWorkspace() && probe.userEditBindings_ && probe.editModeMember(source);
        });
    },45000),"load the verified CUT timing fixture");
    impl_->invoke([&](Probe& probe,HWND) {
        probe.setEditMode(true,source);
        require(probe.editMode_ && probe.editExposed(source),"select the movable root in the isolated CUT timing fixture");
    });
    const auto waitForWriter=[&] {
        require(until([&] {
            return impl_->invoke([](Probe& probe,HWND) {
                return probe.editModeChangeReady() && !probe.pendingEditModeCutPlacement_ &&
                    !probe.sceneHistory_.interactiveSaveInFlight() && !probe.sceneHistory_.hasInFlightSave() &&
                    !probe.sceneHistory_.hasLatestSave() && !probe.sceneHistory_.interactiveDirty();
            });
        },45000),"settle the CUT fixture writer at the current generation");
    };
    const auto invokeCutCommand=[&](Probe& probe,bool popup,MenuAction action,Point point,
        std::optional<ObjectId> hit,const std::shared_ptr<EditModeCutTimings>& timings,
        InteractiveEditMetrics& counters) {
        measuredEditModeCut=timings;
        const bool cut=action==MenuAction::Cut;
        InteractiveEditMetricScope observe(counters);
        if (popup) {
            const ScopedEditModePopupProbe choose([&](std::span<const canvas_menu::Item> items) {
                const auto icon=cut?canvas_menu::Icon::Cut:canvas_menu::Icon::Paste;
                const auto selected=std::ranges::find_if(items,[&](const auto& item) {
                    return item.kind==canvas_menu::Kind::Command && item.icon==icon && item.enabled;
                });
                require(selected!=items.end(),"offscreen native popup publishes the enabled CUT/Paste command");
                return selected->command;
            });
            timings->start=Clock::now();
            const auto surface=hit?hit:std::optional(probe.liveDetailSceneRegistry().backdrop);
            probe.runEditModeMenu(point,hit,{},{},surface);
        } else {
            MSG message{};
            message.message=WM_KEYDOWN;
            message.wParam=cut?'X':'V';
            timings->start=Clock::now();
            const auto* binding=edit_mode::findShortcut(message,{true,false,false});
            require(binding && binding->action==action,"resolve Ctrl+X/Ctrl+V in the native command table");
            probe.runEditModeMenu(point,hit,binding->action,binding->order);
        }
        if (cut && probe.editModeChangeReady()) markEditModeCut(EditModeCutStage::InputReady);
    };
    const auto json=[](const EditModeCutTimings& timings,const InteractiveEditMetrics& counters) {
        constexpr std::array fields{"menuReady","command","liveSnapshot","plan","prepared","acceptedSnapshot",
            "displayStart","presented","saveQueued","pins","durableReceipt","inputReady"};
        static_assert(fields.size()==static_cast<std::size_t>(EditModeCutStage::Count));
        nlohmann::json values=nlohmann::json::object();
        for (std::size_t i=0;i<fields.size();++i) if (timings.stages[i]!=Clock::time_point{})
            values[fields[i]]=std::chrono::duration<double,std::milli>(timings.stages[i]-timings.start).count();
        values["workspaceSnapshots"]=counters.workspaceSnapshots;
        values["sceneSynchronizations"]=counters.sceneSynchronizations;
        values["fullSceneRestores"]=counters.fullSceneRestores;
        values["wholeSceneEncodes"]=counters.wholeSceneEncodes;
        values["sceneMetadataParses"]=counters.sceneMetadataParses;
        return values;
    };
    constexpr unsigned warmup=2,repetitions=10;
    nlohmann::json samples=nlohmann::json::array();
    for (unsigned i=0;i<warmup+repetitions;++i) for (const bool popup:{false,true}) {
        auto cutTimings=std::make_shared<EditModeCutTimings>();
        auto pasteTimings=std::make_shared<EditModeCutTimings>();
        InteractiveEditMetrics cutCounters,pasteCounters;
        waitForWriter();
        const auto [generation,undoCount,objectCount,subtree]=impl_->invoke([&](Probe& probe,HWND) {
            require(probe.switchDetailScene(probe.detailSceneInput(detail_scene::TransitionSource::EditModeMenu),{}) &&
                !probe.sceneManager_.graph().parent(source),"begin each warmed comparison at the same root placement");
            probe.changeSelection({source},source,true,false,true);
            const auto world=probe.worldTransforms(true);
            require(world && world->contains(source),"resolve the source on the root canvas");
            const auto& pose=world->at(source);
            const auto point=probe.screen_.toPixels({pose.x,pose.y},pose.monitorId);
            const auto accepted=probe.sceneHistory_.acceptedSnapshot();
            const auto subtree=SlotManager::sceneSubtree(probe.sceneManager_.graph(),source);
            invokeCutCommand(probe,popup,MenuAction::Cut,point,source,cutTimings,cutCounters);
            measuredEditModeCut.reset();
            require(probe.editModeClipboard_ && probe.editModeClipboard_->cut &&
                std::ranges::all_of(subtree,[&](ObjectId id){return probe.editModeCutOpacity(id)==0.5f;}) &&
                probe.sceneHistory_.acceptedSnapshot()==accepted,"CUT submits half-opacity without mutating its accepted scene");
            require(probe.switchDetailScene(probe.detailSceneInput(detail_scene::TransitionSource::EditModeMenu),detailName) &&
                probe.activeDetailSceneId()==detail,"open the verified destination without folding transition time into Paste");
            const auto destination=probe.worldTransforms(true);
            require(destination && destination->contains(detail),"resolve the destination on the subscene canvas");
            const auto& position=destination->at(detail);
            const auto pastePoint=probe.screen_.toPixels({position.x+120,position.y+80},position.monitorId);
            const auto undoBefore=probe.sceneHistory_.undoCount();
            invokeCutCommand(probe,popup,MenuAction::Paste,pastePoint,std::nullopt,pasteTimings,pasteCounters);
            require(probe.pendingEditModeCutPlacement_ && probe.sceneManager_.graph().parent(source)==detail &&
                probe.sceneHistory_.acceptedSnapshot()==accepted && !probe.editModeChangeReady(),
                "Paste submits the placement while the durable edit and next input are pending");
            return std::tuple{accepted->generation()+1,undoBefore,accepted->size(),subtree};
        });
        waitForWriter();
        auto value=impl_->invoke([&](Probe& probe,HWND) {
            measuredEditModeCut.reset();
            const auto accepted=probe.sceneHistory_.acceptedSnapshot();
            require(accepted->size()==objectCount && probe.sceneHistory_.durableGeneration()==generation &&
                probe.sceneHistory_.undoCount()==undoCount+1 && !probe.editModeClipboard_ &&
                SlotManager::sceneSubtree(probe.sceneManager_.graph(),source)==subtree,
                "durable CUT keeps the subtree IDs, records one Undo, and consumes the clipboard");
            probe.runEditModeMenu({},std::nullopt,MenuAction::Paste);
            require(probe.sceneHistory_.acceptedSnapshot()==accepted && !probe.pendingEditModeCutPlacement_,
                "repeated Paste is a no-op after CUT is consumed");
            auto cut=json(*cutTimings,cutCounters);
            auto paste=json(*pasteTimings,pasteCounters);
            require(cut.contains("presented") && cut.contains("inputReady") && paste.contains("presented") &&
                paste.contains("saveQueued") && paste.contains("durableReceipt") && paste.contains("inputReady"),
                "observe distinct presentation, writer admission, durable receipt and input readiness");
            const auto reverted=probe.applySceneHistory(false);
            require(SUCCEEDED(reverted.code) && !probe.sceneManager_.graph().parent(source) &&
                SlotManager::sceneSubtree(probe.sceneManager_.graph(),source)==subtree,
                "one Undo restores the original root and descendants");
            probe.queueInteractiveSave(true);
            return nlohmann::json{{"input",popup?"popup":"keyboard"},{"objects",objectCount},{"subtree",subtree.size()},
                {"cut",std::move(cut)},{"paste",std::move(paste)}};
        });
        waitForWriter();
        if (i>=warmup) samples.push_back(std::move(value));
    }
    return {{"warmupPerInput",warmup},{"repetitionsPerInput",repetitions},{"samples",std::move(samples)}};
}

void NativeProbeHost::checkPrefabConversionPublication(hud::ObjectId source) {
    using namespace hud;
    if (!until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.librarySnapshotRequest_.empty() && probe.userEditBindings_ && probe.canEditObjectWorkspace() &&
                probe.userEditBindings_->editorPrefabFor(source);
        });
    })) throw std::runtime_error("wait for the authoring fixture's verified prefab plan");
    impl_->invoke([&](Probe& probe,HWND) {
        const auto require=[](bool result,const char* message) {
            if (!result) throw std::runtime_error(message);
        };
        probe.settingsTab_=1;
        probe.setEditMode(true,source);
        require(probe.objectEditorLastModel_.contains("objectEditor"),"open the native object editor model");
        probe.librarySnapshotDirty_=true;
        probe.requestLibrarySnapshot(true);
        const auto queuedSnapshot=probe.librarySnapshotRequest_;
        require(!queuedSnapshot.empty(),"leave an earlier library snapshot in flight");
        const auto durable=probe.sceneHistory_.durableGeneration();
        unsigned sequence=0;
        for (const auto* type:{"general-object","bubble-slot","object-group","bubble-slot","image-object"}) {
            const auto generation=probe.sceneHistory_.acceptedGeneration();
            const auto& model=probe.objectEditorLastModel_.at("objectEditor");
            InteractiveEditMetrics metrics;
            const InteractiveEditMetricScope count(metrics);
            require(probe.objectEditorCommand({
                {"action","objectEditor.set"},{"field","object.prefabType"},{"value",type},
                {"session",model.at("session")},{"targetVersion",model.at("targetVersion")},
                {"sceneId",probe.workspaceSceneId_},{"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},
                {"bindingToken",probe.userEditBindings_->token},{"selectionIds",model.at("selectionIds")},
                {"expectedGeneration",stateWireUnsigned(generation)},{"clientId","prefab-publication-fixture"},
                {"sequence",stateWireUnsigned(++sequence)},{"interactionId","prefab-fixture-"+std::to_string(sequence)},
                {"requestId","prefab-fixture-request-"+std::to_string(sequence)}}),
                "submit the type through the real editor command");
            const auto& receipts=probe.objectEditorLastModel_.at("objectEditor").at("acks");
            const auto receipt=std::ranges::find_if(receipts,[&](const auto& ack) {
                return ack.at("sequence")==stateWireUnsigned(sequence);
            });
            if (receipt==receipts.end() || receipt->at("status")!="applied") {
                const auto& published=probe.objectEditorLastModel_.at("objectEditor");
                const nlohmann::json context={{"receipt",receipt==receipts.end()?nlohmann::json():*receipt},
                    {"ready",probe.editModeChangeReady()},{"editorReady",published.value("ready",false)},
                    {"windowOpen",probe.objectEditorWindow_ && probe.objectEditorWindow_->isOpen()},
                    {"emptyView",published.value("emptyView",std::string{})},{"pending",probe.objectEditorPending_},
                    {"waitingForBindings",probe.objectEditorWaitingForBindings_},
                    {"inspected",probe.objectEditorInspectedId_.has_value()},
                    {"selectsSource",probe.objectEditorIds_==std::set<ObjectId>{source}},
                    {"canvasSelectionMatches",probe.selectionManager_.ids()==probe.objectEditorIds_},
                    {"editExposed",probe.editExposed(source)},
                    {"prefabConversion",published.value("prefabConversion",nlohmann::json())}};
                throw std::runtime_error("prefab conversion to "+std::string(type)+" was not accepted: "+context.dump());
            }
            require(metrics.sceneSynchronizations==1,"compose the accepted prefab and selection once");
            const auto& snapshot=*probe.sceneHistory_.acceptedSnapshot();
            const auto& editor=probe.objectEditorLastModel_.at("objectEditor");
            require(snapshot.generation()==generation+1 && editor.at("ready")==true &&
                editor.at("prefabConversion").at("prefabId")==type && !probe.editModeSelectionAfterBindings_,
                "publish the new enabled editor with the accepted scene on the same native callback");
            require(std::ranges::any_of(editor.at("acks"),[&](const auto& ack) {
                return ack.at("sequence")==stateWireUnsigned(sequence) && ack.at("status")=="applied";
            }),"publish the command completion alongside the ready editor");
            const auto menu=editModePrefabConversion(*probe.userEditBindings_,snapshot,probe.sceneManager_.graph(),source);
            require(menu && menu->prefabId==type,"keep the right-click type actions available for the accepted type");
            require(probe.sceneHistory_.durableGeneration()==durable && probe.librarySnapshotRequest_==queuedSnapshot,
                "publish both consumers before persistence or queued library work returns");
        }
        probe.setEditMode(false);
    });
}

void NativeProbeHost::checkObjectEditorBindingFailureFallback() {
    using namespace hud;
    using nlohmann::json;
    const auto require=[](bool result,const char* message) {
        if (!result) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([](Probe& probe,HWND) {
            return probe.activeDetailSceneId() && probe.editMode_ && probe.librarySnapshotRequest_.empty() &&
                probe.userEditBindings_ && probe.editModeChangeReady();
        });
    }),"wait for an authorized subscene edit and its verified plan");
    impl_->invoke([&](Probe& probe,HWND) {
        const auto verified=probe.userEditBindings_;
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        std::vector<ObjectId> targets;
        for (const auto& object:probe.sceneManager_.objects()) {
            if (!probe.editExposed(object.id) || probe.editSelectionOwner(object.id)!=object.id ||
                !verified->editWorkspaceMembers.contains(object.id)) continue;
            const auto form=objectEditorModel(*verified,*accepted,{object.id});
            if (form.value("emptyView",std::string{})=="readOnly" || form.at("rows").empty()) continue;
            targets.push_back(object.id);
            if (targets.size()==2) break;
        }
        require(targets.size()==2,"find two declared editable targets in the active subscene");
        const auto select=[&](ObjectId id) {
            probe.changeSelection({id},id,true,false,true);
            probe.refreshObjectEditor(true);
        };
        const auto editor=[&]() -> const json& { return probe.objectEditorLastModel_.at("objectEditor"); };
        probe.resetObjectEditor(false);
        select(targets.front());
        require(probe.objectEditorWindow_ && probe.objectEditorWindow_->isOpen() && editor().at("ready")==true,
            "open an editor whose first native model uses the verified declarations");
        const auto original=editor();
        probe.noteObjectEditorBindingResult(false);
        probe.refreshObjectEditor(true);
        require(editor().at("targetVersion")==original.at("targetVersion") && editor().at("ready")==true,
            "a failed refresh leaves an applicable verified binding plan available");
        probe.noteObjectEditorBindingResult(true);

        select(targets.back());
        require(probe.objectEditorPending_ && editor().contains("pendingSelection"),"publish a selection awaiting its handoff");
        const json lateSelection={{"action","objectEditor.selectionReady"},{"session",editor().at("session")},
            {"targetVersion",editor().at("targetVersion")},{"pendingVersion",editor().at("pendingSelection").at("version")}};
        probe.userEditBindings_.reset();
        probe.refreshObjectEditor(true);
        require(probe.objectEditorWaitingForBindings_ && editor().value("waitingForBindings",false),
            "the existing editor holds while the next plan is unavailable");
        // Supply the terminal result at the same point used by the admitted
        // library snapshot. No synthetic WebView messages or pointer input.
        probe.noteObjectEditorBindingResult(false);
        probe.refreshObjectEditor(true);
        const auto fallback=editor();
        require(fallback.at("session")==original.at("session") && fallback.at("targetVersion")!=original.at("targetVersion") &&
            fallback.at("emptyView")=="readOnly" && !fallback.value("waitingForBindings",false) &&
            !fallback.contains("pendingSelection") && !probe.objectEditorWaitingForBindings_,
            "a terminal failure retires the waiting editor scope and presents its read-only model");
        require(probe.objectEditorCommand(lateSelection) && editor()==fallback,
            "the previous selection acknowledgment cannot reenter the held scope");

        probe.noteObjectEditorBindingResult(true);
        probe.installInteractiveBindings(verified,true);
        const auto recovered=editor();
        require(recovered.at("targetVersion")!=fallback.at("targetVersion") && recovered.at("ready")==true &&
            recovered.value("emptyView",std::string{})!="readOnly" && !recovered.contains("pendingSelection") &&
            probe.objectEditorIds_==std::set<ObjectId>{targets.back()} && probe.sceneHistory_.acceptedSnapshot()==accepted,
            "verified bindings recover the latest selected object without editing the scene");
        require(probe.objectEditorCommand({{"action","objectEditor.closed"},{"session",recovered.at("session")},
            {"targetVersion",recovered.at("targetVersion")}}) && !probe.objectEditorWindow_->isOpen(),
            "close the recovered native session");
        probe.userEditBindings_.reset();
        probe.noteObjectEditorBindingResult(false);
        probe.refreshObjectEditor(true);
        require(probe.objectEditorCommand(lateSelection) && !probe.objectEditorWindow_->isOpen() && probe.objectEditorSession_.empty(),
            "a terminal result and late selection acknowledgment leave a closed editor closed");
        probe.noteObjectEditorBindingResult(true);
        probe.installInteractiveBindings(verified,true);
    });
}

void NativeProbeHost::checkObjectEditorClosePersistence(hud::ObjectId slot,hud::ObjectId item,
    const std::function<void()>& failWrite) {
    using namespace hud;
    using nlohmann::json;
    constexpr std::wstring_view name=L"닫기 저장 🧪";
    constexpr double rotation=73;
    const auto require=[](bool ok,const char* description) {if (!ok) throw std::runtime_error(description);};
    require(until([&] {return impl_->invoke([](Probe& probe,HWND) {
        if (!probe.editMode_) probe.setEditMode(true);
        if (probe.activeDetailSceneId() && !probe.switchDetailScene(
            probe.detailSceneInput(detail_scene::TransitionSource::EditModeMenu),{})) return false;
        return probe.editModeChangeReady() && !probe.sceneHistory_.interactiveDirty() &&
            !probe.sceneHistory_.hasInFlightSave() && probe.librarySnapshotRequest_.empty();
    });},30000),"load the unchanged root-scene fixture before verifying close");

    const auto [file,generation]=impl_->invoke([&](Probe& probe,HWND) {
        probe.resetObjectEditor(false);
        probe.changeSelection({slot},slot,true,false,true);
        probe.refreshObjectEditor(true);
        const auto model=probe.objectEditorLastModel_.at("objectEditor");
        require(model.value("itemId",json())==stateWireUnsigned(item),"open the declared slot Item editor");
        const auto durable=probe.sceneHistory_.durableGeneration();
        const auto commit=[&](std::string field,json value,unsigned sequence) {
            require(probe.objectEditorCommand({{"action","objectEditor.set"},{"field",std::move(field)},{"value",std::move(value)},
                {"target","item"},{"clientId","close-save-fixture"},{"sequence",stateWireUnsigned(sequence)},
                {"requestId","close-save-"+std::to_string(sequence)},{"session",model.at("session")},
                {"targetVersion",model.at("targetVersion")},{"sceneId",probe.workspaceSceneId_},
                {"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},{"bindingToken",probe.userEditBindings_->token},
                {"selectionIds",model.at("selectionIds")}}),"submit a valid close-time draft to the native editor");
            const auto& receipts=probe.objectEditorLastModel_.at("objectEditor").at("acks");
            require(std::ranges::any_of(receipts,[&](const json& receipt) {
                return receipt.at("sequence")==stateWireUnsigned(sequence) && receipt.at("status")=="applied";
            }),"the exact draft is acknowledged before the close receipt");
        };
        commit("item.name",libraryUtf8(std::wstring(name)),1);
        commit("object.rotation",rotation,2);
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        const auto* changed=accepted->object(item);
        require(changed && changed->custom.item->name==name && changed->transform.rotation==rotation &&
            accepted->generation()>durable && probe.sceneHistory_.durableGeneration()==durable &&
            !probe.sceneHistory_.interactiveSaveInFlight(),"the accepted name and number are still in the debounce window");
        require(probe.objectEditorCommand({{"action","objectEditor.closed"},{"session",model.at("session")},
            {"targetVersion","0"}}) && !probe.objectEditorSession_.empty() && !probe.sceneHistory_.interactiveSaveInFlight(),
            "a stale close receipt cannot close or dispatch a newer editor");
        failWrite();
        require(probe.objectEditorCommand({{"action","objectEditor.closed"},{"session",model.at("session")},
            {"targetVersion",model.at("targetVersion")}}) && probe.objectEditorSession_.empty() && !probe.editMode_ &&
            probe.sceneHistory_.interactiveSaveInFlight(),"the current close receipt exits edit mode and dispatches the queued generation immediately");
        return std::pair(std::filesystem::path(probe.stateFile_),accepted->generation());
    });
    require(until([&] {return impl_->invoke([](Probe& probe,HWND) {
        return FAILED(probe.sceneHistory_.interactiveSaveError());
    });}),"observe the injected disk failure after the accepted close");

    const auto [retryScene,retryEpoch,retryGeneration]=impl_->invoke([&](Probe& probe,HWND) {
        require(probe.sceneHistory_.interactiveDirty() && probe.sceneHistory_.durableGeneration()<generation &&
            probe.sceneHistory_.acceptedSnapshot()->object(item)->custom.item->name==name,
            "leaving edit mode retains the accepted draft after a save failure");
        probe.setEditMode(true,slot);
        probe.refreshObjectEditor(true,POINT{});
        const auto model=probe.objectEditorLastModel_.at("objectEditor");
        const json retry={{"action","objectEditor.retrySave"},{"session",model.at("session")},
            {"targetVersion",model.at("targetVersion")},{"sceneId",probe.workspaceSceneId_},
            {"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},{"bindingToken",probe.userEditBindings_->token}};
        require(probe.objectEditorInputCurrent(retry),"admit save retry for the reopened editor's current target");
        const auto expected=probe.sceneHistory_.acceptedSnapshot();
        const auto* retained=expected->object(item);
        require(expected->generation()>=generation && retained && retained->custom.item &&
            retained->custom.item->name==name && retained->transform.rotation==rotation,
            "the accepted generation after reopening retains both close-time values");
        require(probe.objectEditorCommand(retry) && probe.sceneHistory_.interactiveSaveInFlight(),
            "the accepted save retry dispatches a write immediately");
        return std::tuple{probe.workspaceSceneId_,probe.workspaceEpoch_,expected->generation()};
    });
    std::uint64_t savedGeneration{};
    const bool settled=until([&] {return impl_->invoke([&](Probe& probe,HWND) {
        const auto& accepted=probe.sceneHistory_.acceptedSnapshot();
        const auto& durable=probe.sceneHistory_.durableSnapshot();
        if (!accepted || !durable || probe.workspaceEpoch_!=retryEpoch ||
            accepted->header().sceneId!=retryScene || durable->header().sceneId!=retryScene ||
            durable->generation()<retryGeneration || durable->generation()!=accepted->generation() ||
            probe.sceneHistory_.interactiveDirty() || probe.sceneHistory_.interactiveSaveInFlight()) return false;
        savedGeneration=durable->generation();
        return true;
    });},30000);
    if (!settled) throw std::runtime_error("wait for the isolated persistence worker to acknowledge the latest retry: "+
        interactiveStatus().dump());
    const auto reloaded=loadProbeState(file);
    const auto saved=std::ranges::find(reloaded.state.objects,item,&SavedObject::id);
    require(SUCCEEDED(reloaded.code) && reloaded.found && reloaded.state.sceneId==retryScene &&
        reloaded.state.generation==savedGeneration && saved!=reloaded.state.objects.end() && saved->custom.item &&
        saved->custom.item->name==name && saved->transform.rotation==rotation,
        "reload the settled generation and both values from the saved Unicode profile");
    impl_->invoke([&](Probe& probe,HWND) {
        const auto model=probe.objectEditorLastModel_.at("objectEditor");
        require(probe.objectEditorCommand({{"action","objectEditor.presentationFailed"},{"session",model.at("session")},
            {"targetVersion",model.at("targetVersion")}}) && probe.editMode_ && probe.objectEditorSession_.empty(),
            "a current presentation failure hides only the editor");
    });
}

void NativeProbeHost::checkPublicEditMenuPreparation(hud::ObjectId source,const std::wstring& managedImage) {
    using namespace hud;
    using namespace hud::edit_mode;
    const auto require=[](bool result,const char* message) {
        if (!result) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([](Probe& probe,HWND) {
            return probe.librarySnapshotRequest_.empty() && probe.canEditObjectWorkspace();
        });
    }),"wait for native menu authority in the isolated edit scene");
    const auto [created,generation]=impl_->invoke([&](Probe& probe,HWND) {
        probe.settingsTab_=1;
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={source};
        probe.setEditMode(true,source);
        require(probe.editMode_ && probe.editExposed(source),"select the verified source for the menu test");
        bool observedAddMenu=false;
        {
            using canvas_menu::Item;
            using canvas_menu::Kind;
            const bool english=objectEditorEnglish(probe.appSettings_);
            const ScopedEditModePopupProbe popup([&](std::span<const Item> rows) {
                const auto add=std::ranges::find_if(rows,[&](const Item& row) {
                    return row.label==(english?L"Add object":L"객체 추가");
                });
                require(add!=rows.end() && add->kind==Kind::Submenu && add->children.size()==3,
                    "the one-asset authoring fixture shows a title, divider and direct recipe in Add object");
                const auto& asset=add->children[0];
                const auto& recipe=add->children[2];
                require(asset.kind==Kind::Header && asset.label==L"Native edit-mode fixture" && asset.children.empty() &&
                    add->children[1].kind==Kind::Separator && recipe.kind==Kind::Command && recipe.label==L"Rectangle" &&
                    recipe.enabled && recipe.command!=0 && recipe.children.empty(),
                    "the asset title and divider lead directly to its enabled Rectangle recipe");
                observedAddMenu=true;
                return 0u;
            });
            probe.runEditModeMenu({},std::nullopt,{});
        }
        require(observedAddMenu,"the native canvas emitted the inline asset section in Add object");
        const auto captured=probe.userEditBindings_;
        const auto scene=probe.workspaceSceneId_;
        const auto epoch=probe.workspaceEpoch_;
        const auto capturedGeneration=probe.workspaceGeneration_;
        probe.installInteractiveBindings(std::make_shared<UserEditBindingPlan>(*captured));
        require(probe.userEditBindings_!=captured && probe.editModeMenuContextCurrent(scene,epoch,capturedGeneration,captured.get()),
            "republishing the same native binding authority preserves an open menu command");
        auto obsolete=*captured;
        obsolete.token+="stale";
        require(!probe.editModeMenuContextCurrent(scene,epoch,capturedGeneration,&obsolete) &&
            !probe.editModeMenuContextCurrent(scene,epoch,capturedGeneration+1,captured.get()) &&
            !probe.editModeMenuContextCurrent(scene,epoch+1,capturedGeneration,captured.get()),
            "new scene generations, epochs and verified authority invalidate an older menu command");
        require(!probe.libraryBusy_,"start the held-library admission check with no outstanding transaction");
        const auto readyDuring=[&](const char* action) {
            probe.libraryBusy_=true;
            probe.libraryBusyWritesScene_=hud::libraryActionWritesScene(action,nlohmann::json::object());
            const bool ready=probe.editModeChangeReady();
            probe.libraryBusyWritesScene_=false;
            probe.libraryBusy_=false;
            return ready;
        };
        require(readyDuring("asset.delete") && readyDuring("preset.delete") && readyDuring("preset.planApply") &&
            !readyDuring("asset.removeInstance") && !readyDuring("preset.apply") && !readyDuring("app.applyBundledPreset"),
            "catalog removal and read-only plans leave edit commands ready, while scene writers reserve the scene");

        auto object=*probe.sceneHistory_.acceptedSnapshot()->object(source);
        object.basic.image=SavedImage{managedImage,object.transform.width,object.transform.height};
        const auto& origin=captured->editModeSources.at(source);
        const auto parent=probe.sceneManager_.graph().parent(source);
        const auto* policy=probe.editModeAssetPolicy(origin.instanceId);
        require(policy!=nullptr,"resolve the existing public edit policy for the cold resource test");
        auto change=insertObjects(probe.workspaceSnapshot(),probe.editModeSceneScope(),
            std::array{PreparedNode{object,origin}},
            Placement{origin.instanceId,parent,{object.transform.x+96,object.transform.y+36},
                object.transform.position,object.transform.sortingLayer,object.transform.behindDesktopIcons,
                object.transform.monitorId,policy->creationScript});
        require(SUCCEEDED(change.code) && change.selected.has_value(),"make a candidate with a cold managed image");
        const auto createdId=*change.selected;
        require(SUCCEEDED(probe.prepareEditModeChange(std::move(change))) && probe.pendingEditModeChange_,
            "submit the real worker for the cold managed image");
        require(!probe.editModeChangeReady() && probe.editModeChangeReady(true),
            "a prepared scene writer reserves structural mutation while clipboard capture stays ready");
        probe.runEditModeMenu({},source,MenuAction::Copy);
        require(probe.editModeClipboard_ && !probe.editModeClipboard_->nodes.empty(),
            "copy uses the accepted scene while the cold insertion is being prepared");
        probe.input_.setContextMenuOpen(true,false);
        return std::pair{createdId,capturedGeneration};
    });
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            const auto& pending=probe.pendingEditModeChange_;
            return pending && pending->result && SUCCEEDED(*pending->result) && probe.workspaceGeneration_==generation &&
                !probe.sceneHistory_.acceptedSnapshot()->object(created);
        });
    }),"keep a successful worker result while the menu owns pointer input");
    impl_->invoke([&](Probe& probe,HWND) {
        probe.input_.setContextMenuOpen(false);
        SendMessageW(probe.controls_,selectionRefresh,0,0);
        require(!probe.pendingEditModeChange_ && probe.workspaceGeneration_==generation+1 &&
            probe.sceneHistory_.acceptedSnapshot()->object(created) && probe.sceneManager_.find(created)->image(),
            "the menu-close dispatcher commits the prepared image and object exactly once");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && !probe.sceneHistory_.acceptedSnapshot()->object(created),
            "the resumed native insertion has one ordinary Undo boundary");
        probe.setEditMode(false);
    });
}
void NativeProbeHost::checkOffscreenPlacement(hud::ObjectId source,hud::ObjectId peer) {
    using namespace hud;
    const auto require=[](bool result,const char* message) {
        if (!result) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.librarySnapshotRequest_.empty() && probe.canEditObjectWorkspace() && probe.editExposed(source);
        });
    }),"wait for verified authority in the offscreen fixture");
    impl_->invoke([&](Probe& probe,HWND) {
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={source};
        probe.setEditMode(true,source);
        require(probe.editModeChangeReady(),"offscreen fixture accepts edit-mode changes");
        const auto originalX=probe.sceneHistory_.acceptedSnapshot()->object(source)->transform.x;
        const auto originalPeer=probe.sceneHistory_.acceptedSnapshot()->object(peer)->transform;
        bool confirm=false;
        bool changeSelectionDuringConfirmation=false;
        unsigned promptCount=0;
        const std::function<bool(bool)> answer=[&](bool many) {
            require(!many,"one offscreen unit uses the singular confirmation");
            require(probe.applySceneHistory(false).code==HRESULT_FROM_WIN32(ERROR_BUSY),
                "Undo waits while the offscreen decision is still pending");
            ++promptCount;
            if (changeSelectionDuringConfirmation) {
                auto ids=probe.selectionManager_.ids();
                if (!ids.erase(peer)) ids.insert(peer);
                probe.selectionManager_.setIds(std::move(ids));
            }
            return confirm;
        };
        struct RestoreConfirmation {
            const std::function<bool(bool)>* previous;
            ~RestoreConfirmation() { offscreenDeletionProbe=previous; }
        } restore{std::exchange(offscreenDeletionProbe,&answer)};
        const auto change=[&](double x) {
            const auto before=probe.sceneHistory_.acceptedSnapshot();
            auto edited=*before->object(source);
            edited.transform.x=x;
            auto candidate=before->patch({edited},std::nullopt,before->generation())->materialize();
            require(probe.commitEditModeChange({S_OK,std::move(candidate),{source}})==S_OK,
                "approve the offscreen fixture position through scene history");
        };
        const auto outside=probe.screen_.width()+5000;
        const Probe::InteractiveKey key{"offscreen-fixture","@object-editor","offscreen-x"};
        probe.interactiveStreams_.try_emplace(key);
        const nlohmann::json sample={{"action","objectEditor.set"},{"placementGesture","continue"},
            {"placementInteraction","offscreen-test"},{"clientId",std::get<0>(key)},{"instanceId",std::get<1>(key)},
            {"controlId",std::get<2>(key)},{"field","x"}};
        const auto beforeSample=probe.sceneHistory_.acceptedSnapshot();
        UserEditPatch patch;
        patch.value=outside;
        patch.objects.push_back(*beforeSample->object(source));
        patch.objects.front().transform.x=outside;
        require(probe.applyInteractiveUserEdit(std::move(patch),sample)==S_OK,
            "approve the local ObjectEditor position sample");
        const auto afterSample=probe.sceneHistory_.acceptedSnapshot();
        require(afterSample->generation()==beforeSample->generation()+1 && afterSample->object(source)->transform.x==outside,
            "the local position sample advances scene history before confirmation");
        probe.interactiveStreams_.erase(key);
        probe.showOffscreenPlacementPrompt();
        require(!promptCount && probe.sceneHistory_.acceptedSnapshot()->object(source),
            "an accepted intermediate sample cannot open the prompt");
        probe.finishOffscreenPlacement("offscreen-test",false);
        probe.showOffscreenPlacementPrompt();
        const auto canceled=probe.sceneHistory_.acceptedSnapshot();
        require(promptCount==1 && canceled->object(source) && canceled->object(source)->transform.x==outside,
            "cancel keeps the newly approved placement");
        probe.recordOffscreenPlacement(canceled,canceled);
        probe.showOffscreenPlacementPrompt();
        require(promptCount==1,"snapshot no-op cannot reopen a canceled confirmation");
        require(canceled->object(peer)->transform==originalPeer,"an independent object's transform stays unchanged");
        const auto position=[&] {
            const auto* object=probe.sceneHistory_.acceptedSnapshot()->object(source);
            return object?std::optional(object->transform.x):std::nullopt;
        };
        const auto traverse=[&](bool redo) {
            return SUCCEEDED(probe.applyProjectEdit({{},redo?ProjectEditValue{ProjectRedo{}}:ProjectEditValue{ProjectUndo{}}}).code);
        };
        require(traverse(false) && position()==originalX,"Undo after Cancel restores the original placement");
        require(traverse(true) && position()==outside,"Redo after Cancel restores the accepted offscreen placement");
        probe.showOffscreenPlacementPrompt();
        require(promptCount==1,"placement history after Cancel cannot prompt again");

        confirm=true;
        change(outside+2);
        const auto stableSelection=probe.selectionManager_.ids();
        const auto beforeStaleReply=probe.sceneHistory_.acceptedSnapshot();
        const auto undoBeforeStaleReply=probe.sceneHistory_.undoCount();
        changeSelectionDuringConfirmation=true;
        probe.showOffscreenPlacementPrompt();
        changeSelectionDuringConfirmation=false;
        require(promptCount==2 && probe.selectionManager_.ids()!=stableSelection &&
            probe.sceneHistory_.acceptedSnapshot()==beforeStaleReply && probe.sceneHistory_.undoCount()==undoBeforeStaleReply,
            "a changed selection invalidates a positive offscreen response without another edit");
        probe.selectionManager_.setIds(stableSelection);
        require(traverse(false) && position()==outside,"Undo after a stale response still reverses the placement");

        change(outside+5);
        const auto beforeDelete=probe.sceneHistory_.undoCount();
        probe.showOffscreenPlacementPrompt();
        require(promptCount==3 && !probe.sceneHistory_.acceptedSnapshot()->object(source) &&
            probe.sceneHistory_.undoCount()==beforeDelete+1,"confirm uses a separate deletion history entry");
        require(!probe.canEditObjectWorkspace(),"deleting the sole exposed object leaves no edit targets");
        require(probe.librarySnapshotRequest_.empty(),"the library refresh is queued after the offscreen edit");
        const bool bindingsRefreshPending=std::exchange(probe.librarySnapshotDirty_,false);
        probe.updateSettings(false);
        probe.librarySnapshotDirty_=bindingsRefreshPending;
        require(probe.editMode_,"the scene keeps its keyboard history after deleting the final edit target");
        require(traverse(false) && position()==outside+5,
            "Undo restores the last offscreen placement");
        require(traverse(false) && position()==outside,"a second Undo reverses the placement before Delete");
        require(traverse(true) && position()==outside+5,"Redo restores the placement as its own change");
        require(traverse(true) && !position(),
            "Redo restores the confirmed deletion");
        probe.showOffscreenPlacementPrompt();
        require(promptCount==3,"history replay cannot prompt");
        probe.setEditMode(false);
    });
}
void NativeProbeHost::checkObjectEditorSectionReset(hud::ObjectId source) {
    using namespace hud;
    const auto require=[](bool result,const char* message) {
        if (!result) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.librarySnapshotRequest_.empty() && probe.canEditObjectWorkspace() && probe.editExposed(source);
        });
    }),"wait for verified authority in the isolated section reset fixture");

    constexpr double editedOpacity=0.25,editedRotation=17;
    const auto [restored,generation]=impl_->invoke([&](Probe& probe,HWND) {
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={source};
        probe.setEditMode(true,source);
        require(!probe.objectEditorVisible(),"the section reset fixture does not use the editor window");
        const auto before=probe.sceneHistory_.acceptedSnapshot();
        const auto* saved=before->object(source);
        require(saved && saved->basic.rectangle && saved->basic.rectangle->opacity!=editedOpacity,
            "the fixture starts with a different authored opacity");
        auto edited=*saved;
        edited.basic.rectangle->opacity=editedOpacity;
        edited.transform.rotation=editedRotation;
        auto candidate=before->patch({edited},std::nullopt,before->generation())->materialize();
        require(SUCCEEDED(probe.commitEditModeChange({S_OK,std::move(candidate),{source}})),
            "seed the two nondefault properties through native scene approval");

        probe.objectEditorIds_={source};
        const nlohmann::json command={{"action","objectEditor.sectionClipboard.reset"},{"surface","editor"},
            {"fields",nlohmann::json::array({{{"field","rectangle.opacity"}},{{"field","object.rotation"}}})}};
        const auto rows=probe.objectEditorSectionRows(command);
        const auto position=probe.sceneHistory_.undoCount();
        const auto previous=probe.sceneHistory_.acceptedGeneration();
        auto reset=probe.planObjectEditorSectionReset(command,rows);
        require(rows.size()==2 && reset.applicable==2 && reset.change.candidate,
            "the exposed opacity and rotation share one reset candidate");
        require(SUCCEEDED(probe.prepareEditModeChange(std::move(reset.change))) &&
            probe.sceneHistory_.undoCount()==position+1 && probe.sceneHistory_.acceptedGeneration()==previous+1,
            "approve the entire reset in one native history generation");
        const auto approved=probe.sceneHistory_.acceptedSnapshot();
        const auto* result=approved->object(source);
        require(result && sameSavedObject(*result,*saved),"restore the authored values and preserve the remaining object fields");
        return std::pair{*result,approved->generation()};
    });
    flushInteractive();
    require(waitScene([&](const ProbeState& state) {
        const auto result=std::ranges::find(state.objects,source,&SavedObject::id);
        return state.generation==generation && result!=state.objects.end() && sameSavedObject(*result,restored);
    }),"reopen the saved native reset and read both restored properties");
    impl_->invoke([&](Probe& probe,HWND) {
        require(SUCCEEDED(probe.applySceneHistory(false).code),"one Undo reverses the section reset");
        const auto* modified=probe.sceneHistory_.acceptedSnapshot()->object(source);
        require(modified && modified->basic.rectangle && modified->basic.rectangle->opacity==editedOpacity &&
            modified->transform.rotation==editedRotation,"one Undo restores both values from before the reset");
        require(SUCCEEDED(probe.applySceneHistory(false).code),"return the fixture to its original edit state");
        probe.setEditMode(false);
    });
}
void NativeProbeHost::checkRetainedSlotEditContinuity(hud::ObjectId slot,hud::ObjectId item) {
    using namespace hud;
    using namespace hud::edit_mode;
    const auto require=[](bool value,const char* message) {
        if (!value) throw std::runtime_error(message);
    };
    if (!until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.stateReady_ && probe.stateWritable_ && !probe.restoring_ &&
                probe.libraryInitialized_ && probe.librarySnapshotRequest_.empty() && probe.userEditBindings_ &&
                probe.userEditBindings_->editModeSources.contains(item) && probe.canEditObjectWorkspace();
        });
    },30000)) {
        const auto readiness=impl_->invoke([&](Probe& probe,HWND) {
            const auto& plan=probe.userEditBindings_;
            return nlohmann::json{{"stateReady",probe.stateReady_},{"stateWritable",probe.stateWritable_},
                {"restoring",probe.restoring_},{"libraryInitialized",probe.libraryInitialized_},
                {"snapshotPending",!probe.librarySnapshotRequest_.empty()},{"bound",bool(plan)},
                {"authoring",plan && !plan->editorAuthoringInstance.empty()},
                {"itemSource",plan && plan->editModeSources.contains(item)},
                {"canEdit",probe.canEditObjectWorkspace()}};
        });
        throw std::runtime_error("load verified Sponge Hotbar Item authority: "+readiness.dump());
    }
    impl_->invoke([&](Probe& probe,HWND) {
        probe.changeSelection({},std::nullopt,true,false);
        probe.setEditMode(true);
        require(probe.editMode_,"enter edit mode on the installed Sponge asset");
    });
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return !probe.environmentQueue_.pending() && probe.editModeChangeReady();
        });
    }),"settle edit-mode entry before testing the following input");

    impl_->invoke([&](Probe& probe,HWND) {
        const auto start=probe.sceneHistory_.acceptedGeneration();
        const auto durable=probe.sceneHistory_.durableGeneration();
        require(probe.sceneManager_.graph().parent(item)==slot,"the authored Item starts attached to its Slot");
        const auto owner=probe.userEditBindings_->editModeSources.at(item).instanceId;
        const auto apply=[&](auto&& operation,std::optional<ObjectId> parent,const char* message) {
            const auto previous=probe.userEditBindings_->token;
            const auto generation=probe.sceneHistory_.acceptedGeneration();
            InteractiveEditMetrics metrics;
            InteractiveEditMetricScope sample(metrics);
            require(SUCCEEDED(operation()),message);
            require(probe.sceneManager_.graph().parent(item)==parent &&
                probe.sceneHistory_.acceptedGeneration()==generation+1 &&
                probe.sceneHistory_.durableGeneration()==durable && metrics.sceneSynchronizations==1,
                "accept and submit the Item's new parent once before any durable response");
            require(probe.editModeChangeReady() && !probe.editModeSelectionAfterBindings_ &&
                probe.userEditBindings_->locallyProjected && probe.userEditBindings_->token!=previous &&
                probe.libraryModel_.at("userEdit").at("bindingToken")==probe.userEditBindings_->token,
                "publish the new authority with acceptance before the library worker returns");
        };
        const auto beforeToken=probe.userEditBindings_->token;
        apply([&] {return probe.commitEditModeChange(probe.planEditModeSlotItemEjection(slot,item));},
            std::nullopt,"eject the registered Hotbar Item through the product transaction");

        const nlohmann::json stale={{"action","userEdit.set"},{"intent","interactive"},{"sceneId",probe.workspaceSceneId_},
            {"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},{"bindingToken",beforeToken},
            {"clientId","stale-slot-origin"},{"instanceId",owner},{"controlId","stale-control"},
            {"sequence","1"},{"requestId","before-slot-origin"},{"value",false}};
        require(probe.interactiveUserEditCommand(stale,false) &&
            probe.interactiveStreams_.at({"stale-slot-origin",owner,"stale-control"}).ack.at("hresult")
                ==static_cast<std::int32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            probe.sceneHistory_.acceptedGeneration()==start+1,
            "a request carrying the previous authority cannot affect the newly accepted scene");

        apply([&] {return probe.applySceneHistory(false).code;},slot,"immediately undo the ejection");
        apply([&] {return probe.applySceneHistory(true).code;},std::nullopt,"immediately redo the ejection");
        apply([&] {return probe.applySceneHistory(false).code;},slot,"restore the authored Slot again");

        const auto* policy=probe.editModeAssetPolicy(owner);
        require(policy!=nullptr,"the restored authority retains the same verified Sponge policy");
        const auto* prefab=editModePrefab(*policy,"general-object");
        require(prefab!=nullptr,"find the same general object a subsequent Add can use");
        auto object=instantiatePrefab(*prefab,0,editModeManagedImage(*policy,*prefab),false,policy->galleryDefaults.get());
        auto next=insertObjects(probe.workspaceSnapshot(),probe.editModeSceneScope(),
            std::array{PreparedNode{std::move(object),{owner,{policy->assetId,policy->revision,prefab->id}}}},
            Placement{owner,{}, {30,40},ObjectPosition::Desktop,SortingLayer::Desktop,false,{},policy->creationScript},
            {},SceneCandidateEncoding::DeferToCommit);
        const auto created=next.selected;
        require(created && SUCCEEDED(probe.prepareEditModeChange(std::move(next))) && !probe.pendingEditModeChange_ &&
            probe.sceneHistory_.acceptedSnapshot()->object(*created) &&
            probe.sceneHistory_.acceptedGeneration()==start+5,
            "the next ordinary object creation succeeds in the same callback after restoring the Slot");
        require(SUCCEEDED(probe.applySceneHistory(false).code) &&
            !probe.sceneHistory_.acceptedSnapshot()->object(*created) && probe.sceneManager_.graph().parent(item)==slot,
            "undo the unrelated edit independently of the restored Slot");
    });
}

void NativeProbeHost::checkDetailObjectPlacement(hud::ObjectId detail,hud::ObjectId existing,const std::string& shelfEntry) {
    using namespace hud;
    using nlohmann::json;
    const auto require=[](bool succeeded,const char* message) {
        if (!succeeded) throw std::runtime_error(message);
    };
    const auto ready=[&] {
        return until([&] { return impl_->invoke([](Probe& probe,HWND) {
            return probe.stateReady_ && probe.stateWritable_ && probe.libraryInitialized_ && probe.userEditBindings_ &&
                !probe.libraryBusy_ && !probe.environmentQueue_.pending() && probe.librarySnapshotRequest_.empty() &&
                (!probe.editMode_ || probe.editModeChangeReady());
        }); },30000);
    };
    require(ready(),"load the installed Sponge preset and its verified edit bindings");
    impl_->invoke([&](Probe& probe,HWND) {
        const auto* section=probe.sceneManager_.find(detail);
        require(section && probe.switchDetailScene(probe.detailSceneInput(detail_scene::TransitionSource::AppSettings),
            section->name,true),"open the actual Sponge More detail");
    });
    require(ready(),"settle the isolated More edit session");

    const auto [point,originalGeneration]=impl_->invoke([&](Probe& probe,HWND) {
        const auto world=probe.worldTransforms(true);
        require(world && world->contains(existing),"resolve the existing sand object's centre");
        const auto& pose=world->at(existing);
        const auto point=probe.screen_.toPixels({pose.x,pose.y},pose.monitorId);
        const auto backdrop=probe.liveDetailSceneRegistry().backdrop;
        const auto generation=probe.workspaceGeneration_;
        const ScopedEditModePopupProbe choose([&](std::span<const canvas_menu::Item> rows) {
            const auto add=std::ranges::find_if(rows,[](const auto& row) {
                return row.label==L"Add object" || row.label==L"객체 추가";
            });
            require(add!=rows.end(),"publish the canvas Add object menu over the detail backdrop");
            const auto recipe=std::ranges::find_if(add->children,[](const auto& row) {
                return row.enabled && (row.label==L"Burger Launch Object" || row.label==L"버거 실행 객체");
            });
            require(recipe!=add->children.end(),"offer the exact installed Sponge launch prefab");
            return recipe->command;
        });
        probe.runEditModeMenu(point,std::nullopt,{},{},backdrop);
        return std::pair{point,generation};
    });
    require(until([&] { return impl_->invoke([&](Probe& probe,HWND) {
        return probe.workspaceGeneration_>originalGeneration && !probe.libraryBusy_;
    }); },30000),"publish the new object from the real Add object command");
    require(ready(),"settle the new launch object's bindings");
    const auto added=impl_->invoke([&](Probe& probe,HWND) {
        require(probe.hasSelection(),"select the new launch object");
        const auto& object=probe.selected();
        const auto* sand=probe.sceneManager_.find(existing);
        require(object.id!=existing && probe.sceneManager_.graph().parent(object.id)==detail && sand &&
            object.object.sortingLayer==SortingLayer::Inventory && sand->object.sortingLayer==SortingLayer::Inventory &&
            object.object.loadOrder>sand->object.loadOrder,"the new launch object inherits More's Inventory layer and starts in front");
        return object.id;
    });
    const auto frontAtPoint=[&](ObjectId expected) {
        return until([&] { return impl_->invoke([&](Probe& probe,HWND) {
            const auto front=probe.hitObject(point,Probe::Hit::RightClick);
            return front && probe.sceneManager_.objects()[*front].id==expected;
        }); });
    };
    require(frontAtPoint(added),"the new object's visible front position agrees with right-click targeting");
    impl_->invoke([&](Probe& probe,HWND) {
        probe.runEditModeMenu(point,existing,edit_mode::MenuAction::Order,ObjectReorderOperation::Front,existing);
        require(probe.sceneManager_.find(existing)->object.loadOrder>probe.sceneManager_.find(added)->object.loadOrder,
            "bring the existing sand object in front using the existing managed order command");
    });
    require(frontAtPoint(existing),"right-click targeting follows the changed order");
    require(ready(),"settle the changed order before copying the new object");
    const auto beforePaste=impl_->invoke([&](Probe& probe,HWND) {
        probe.runEditModeMenu(point,added,edit_mode::MenuAction::Copy,{},added);
        require(probe.editModeClipboard_ && !probe.editModeClipboard_->nodes.empty(),"copy the added launch object");
        const auto generation=probe.workspaceGeneration_;
        probe.runEditModeMenu({point.x+120,point.y},std::nullopt,edit_mode::MenuAction::Paste);
        return generation;
    });
    require(until([&] { return impl_->invoke([&](Probe& probe,HWND) {
        return probe.workspaceGeneration_>beforePaste && probe.hasSelection() && probe.selected().id!=added;
    }); }),"paste a fresh launch object into the blank detail scene");
    impl_->invoke([&](Probe& probe,HWND) {
        const auto& pasted=probe.selected();
        require(probe.sceneManager_.graph().parent(pasted.id)==detail && pasted.object.sortingLayer==SortingLayer::Inventory,
            "the pasted copy inherits the same Inventory layer");
    });
    flushInteractive();

    Point placementPoint=point;
    const auto addFromShelf=[&](bool settings,std::optional<ObjectId> expectedParent) {
        require(ready(),"wait for shelf placement admission");
        const auto before=impl_->invoke([&](Probe& probe,HWND) {
            const auto before=probe.sceneHistory_.acceptedSnapshot();
            json request={{"action","objectLibrary.add"},{"id",shelfEntry},{"sceneId",probe.workspaceSceneId_},
                {"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},{"expectedGeneration",stateWireUnsigned(probe.workspaceGeneration_)}};
            if (!settings) {
                request["objectLibraryCanvas"]=true;
                request["expectedDetailRevision"]=stateWireUnsigned(probe.detailSceneRevision_);
                request["placement"]=probe.objectLibraryPlacement(placementPoint);
            }
            probe.settingsCommand(std::move(request),settings);
            return before;
        });
        require(until([&] { return impl_->invoke([&](Probe& probe,HWND) {
            return !probe.libraryBusy_ && probe.sceneHistory_.durableGeneration()>before->generation();
        }); },30000),"commit the Object Library placement");
        impl_->invoke([&](Probe& probe,HWND) {
            require(probe.activeDetailSceneId()==expectedParent && !probe.selectionManager_.ids().empty(),
                "the original placement destination remains active");
            for (const auto id:probe.selectionManager_.ids()) {
                const auto* restored=probe.sceneManager_.find(id);
                require(!before->object(id) && restored && probe.sceneManager_.graph().parent(id)==expectedParent &&
                    restored->object.sortingLayer==(expectedParent?SortingLayer::Inventory:SortingLayer::Desktop),
                    "each new shelf root uses the active destination layer for both canvas and settings requests");
            }
        });
    };
    addFromShelf(false,detail);
    impl_->invoke([&](Probe& probe,HWND) {
        probe.settingsWindow_=std::make_unique<SettingsWindow>(probe.instance_,probe.controls_,
            std::filesystem::path(probe.stateFile_).parent_path(),[](json) {});
        probe.settingsWindow_->open(false,probe.appSettings_);
        require(probe.settingsWindow_->isOpen(),"open the isolated Settings admission endpoint");
    });
    addFromShelf(true,detail);
    impl_->invoke([&](Probe& probe,HWND) {
        const auto placement=probe.objectLibraryPlacement(point);
        const auto revision=probe.detailSceneRevision_;
        require(probe.switchDetailScene(probe.detailSceneInput(detail_scene::TransitionSource::AppSettings),{}),
            "close the active detail before a later Object Library request");
        const auto before=probe.sceneHistory_.acceptedSnapshot();
        for (const auto requestRevision:{revision,probe.detailSceneRevision_}) {
            probe.settingsCommand({{"action","objectLibrary.add"},{"id",shelfEntry},{"sceneId",probe.workspaceSceneId_},
                {"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},{"expectedGeneration",stateWireUnsigned(probe.workspaceGeneration_)},
                {"objectLibraryCanvas",true},{"expectedDetailRevision",stateWireUnsigned(requestRevision)},{"placement",placement}});
            require(!probe.libraryBusy_ && probe.sceneHistory_.acceptedSnapshot()==before,
                "a request targeting the closed detail is rejected without retargeting to the root");
        }
    });
    require(ready(),"settle the closed detail before exercising root stacking");
    const auto hotbar=impl_->invoke([&](Probe& probe,HWND) {
        const auto& objects=probe.sceneManager_.objects();
        // The asset owns the runtime group name. Locate the root by its grid.
        const auto hotbarGrid=[&](const auto& object) {
            const auto* group=object.slotGroup();
            return group && group->countX==9 && group->countY==1 &&
                !probe.sceneManager_.graph().parent(object.id);
        };
        require(std::ranges::count_if(objects,hotbarGrid)==1,"find a unique nine-slot Sponge HUD root");
        const auto bar=std::ranges::find_if(objects,hotbarGrid);
        const auto world=probe.worldTransforms(true);
        require(world && world->contains(bar->id),"read the first slot's display origin");
        const auto& pose=world->at(bar->id);
        placementPoint=probe.screen_.toPixels({pose.x,pose.y},pose.monitorId);
        return bar->id;
    });
    std::set<ObjectId> restoredRoots;
    const auto waitForOwner=[&](bool expectHotbar) {
        return until([&] {return impl_->invoke([&](Probe& probe,HWND) {
            const auto hit=probe.hitObject(placementPoint,Probe::Hit::RightClick);
            if (!hit) return false;
            auto id=probe.sceneManager_.objects()[*hit].id;
            while (const auto parent=probe.sceneManager_.graph().parent(id)) id=*parent;
            return expectHotbar?id==hotbar:restoredRoots.contains(id);
        });});
    };
    require(waitForOwner(true),"the root probe starts on a visible hotbar slot");
    addFromShelf(false,std::nullopt);
    impl_->invoke([&](Probe& probe,HWND) {restoredRoots=probe.selectionManager_.ids();});
    require(waitForOwner(false),"the newly placed shelf group initially receives the overlapping right click");
    for (const auto op:{ObjectReorderOperation::Front,ObjectReorderOperation::Back,ObjectReorderOperation::Front}) {
        require(ready(),"settle the previous order before moving the hotbar");
        impl_->invoke([&](Probe& probe,HWND) {
            probe.runEditModeMenu(placementPoint,hotbar,edit_mode::MenuAction::Order,op,hotbar);
        });
        require(waitForOwner(op==ObjectReorderOperation::Front),
            "the overlapping hotbar and restored root group exchange visible and pointer order");
    }
    addFromShelf(true,std::nullopt);
}

void NativeProbeHost::checkSubsceneSlotInputContinuity(bool assetAuthoring,const std::filesystem::path& displayImage) {
    using namespace hud;
    using namespace hud::edit_mode;
    const auto require=[](bool condition,const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    if (!until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.stateReady_ && probe.stateWritable_ && !probe.restoring_ && probe.libraryInitialized_ &&
                probe.librarySnapshotRequest_.empty() && probe.userEditBindings_ && probe.canEditObjectWorkspace();
        });
    },30000)) {
        const auto readiness=impl_->invoke([&](Probe& probe,HWND) {
            return nlohmann::json{{"ready",probe.stateReady_},{"writable",probe.stateWritable_},
                {"restoring",probe.restoring_},{"library",probe.libraryInitialized_},
                {"snapshotPending",!probe.librarySnapshotRequest_.empty()},
                {"bindings",bool(probe.userEditBindings_)},{"canEdit",probe.canEditObjectWorkspace()}};
        });
        throw std::runtime_error("load the verified Sponge subscene authority: "+readiness.dump());
    }

    const auto [content,slot,item]=impl_->invoke([&](Probe& probe,HWND) {
        const auto& plan=*probe.userEditBindings_;
        require(plan.editModePolicies.size()==1 && (!plan.editorAuthoringInstance.empty())==assetAuthoring,
            "use the intended installed or authoring workspace");
        const auto& [owner,policy]=*plan.editModePolicies.begin();
        const auto contents=probe.liveDetailSceneRegistry().contents;
        require(contents.size()==1,"the Sponge fixture has one declared subscene");
        const auto content=contents.front();
        const auto input=probe.detailSceneInput(detail_scene::TransitionSource::AppSettings);
        require(probe.switchDetailScene(input,probe.sceneManager_.find(content)->name,true) && probe.editModeChangeReady(),
            "enter the declared subscene in edit mode");
        const auto world=probe.worldTransforms(true);
        require(world && world->contains(content),"resolve the subscene placement frame");
        const auto& parent=world->at(content);
        const auto viewport=probe.screen_.workArea(parent.monitorId);
        const auto logical=probe.screen_.toLogical({viewport.left+viewport.width()*0.45,
            viewport.top+viewport.height()*0.45},parent.monitorId);
        const auto relative=unrotateScenePoint({logical.x-parent.x,logical.y-parent.y},parent.rotation);
        const auto create=[&](const char* id) {
            const auto* prefab=editModePrefab(*policy,id);
            require(prefab!=nullptr,"resolve a verified Sponge prefab for the subscene fixture");
            return instantiatePrefab(*prefab,0,editModeManagedImage(*policy,*prefab),false,policy->galleryDefaults.get());
        };
        auto slotObject=create("bubble-slot");
        slotObject.basic.hoverSend.reset();
        slotObject.transform.dragEnabled=true;
        auto itemObject=create("general-object");
        itemObject.transform.scale=0.2;
        const std::array nodes{
            PreparedNode{std::move(slotObject),{owner,{policy->assetId,policy->revision,"bubble-slot"}}},
            PreparedNode{std::move(itemObject),{owner,{policy->assetId,policy->revision,"general-object"}},0},
        };
        auto insert=insertObjects(probe.workspaceSnapshot(),probe.editModeSceneScope(),nodes,
            {owner,content,{relative.x/parent.scale,relative.y/parent.scale},parent.position,parent.sortingLayer,
                parent.behindDesktopIcons,parent.monitorId,policy->creationScript},{},SceneCandidateEncoding::DeferToCommit);
        require(SUCCEEDED(insert.code) && insert.selected && insert.candidate,"prepare a directly editable populated Slot in the subscene");
        const auto slot=*insert.selected;
        const auto item=insert.candidate->objects.back().id;
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={slot};
        require(SUCCEEDED(probe.prepareEditModeChange(std::move(insert))),"admit fixture creation through the edit transaction");
        return std::tuple{content,slot,item};
    });
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            return probe.librarySnapshotRequest_.empty() && probe.editModeChangeReady() &&
                probe.sceneManager_.graph().parent(item)==slot && probe.editExposed(slot);
        });
    }),"settle fixture preparation and the initial binding plan");

    impl_->invoke([&](Probe& probe,HWND) {
        const auto* link=activeSlotItemSizeLink(*probe.sceneHistory_.acceptedSnapshot(),probe.sceneManager_.graph(),slot);
        require(link && link->sizeEnabled,"a newly inserted compatible Slot starts with size linking on");
        require(probe.applySlotItemSizeLinkEdit(slot,item,false)==S_OK,
            "deliberately unlink the fixture for the independent resize and movement cases");
    });

    if (!displayImage.empty()) {
        const auto oldPath=impl_->invoke([&](Probe& probe,HWND) {
            const auto path=probe.sceneManager_.find(item)->basic.image->path;
            probe.load(displayImage.wstring(),item);
            return path;
        });
        require(until([&] {
            return impl_->invoke([&](Probe& probe,HWND) {
                const auto* current=probe.sceneManager_.find(item);
                return !probe.loading_ && current && current->basic.image && current->basic.image->path!=oldPath &&
                    current->image() && current->image()->width==128 && probe.editModeChangeReady();
            });
        },30000),"admit the 10K PNG as a 128px scene raster through the real ImageLoader");

        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        require(SUCCEEDED(com),"initialize the isolated exact decode control");
        struct Uninitialize { ~Uninitialize() { CoUninitialize(); } } lifetime;
        const auto exact=decodeImage(displayImage.wstring());
        require(exact && exact->width==10240 && exact->height==10240 && exact->sourceKey.empty(),
            "prepare the actual original pixels without display-tier projection for the timing control");

        const auto metrics=impl_->invoke([&](Probe& probe,HWND) {
            const auto base=probe.sceneManager_.find(item)->image();
            require(base->originalWidth()==10240 && base->originalHeight()==10240 && base->decodedBytes()==65536 &&
                !base->storagePath.empty(),"keep original metadata and only the initial 128px pixels on the accepted item");
            const auto bytes=readImageAssetSource(base->storagePath);
            require(bytes && bytes->bytes.size()==std::filesystem::file_size(displayImage),
                "the native managed asset retains the complete input bytes");
            const auto digest=base->sourceKey;
            const auto unchanged=probe.sceneHistory_.acceptedSnapshot();
            require(probe.renderer_!=nullptr,"measure the actual isolated native renderer");
            probe.changeSelection({slot},slot,true,false,true);
            require(probe.synchronizeScene(Probe::SceneSync::EditorPreview) && probe.sceneResizeControls_ &&
                probe.sceneResizeControls_->itemTarget,"prepare the Item move mode for the resize benchmark");
            probe.slotItemMoveMode_=probe.sceneResizeControls_->itemTarget;
            const auto run=[&](const std::shared_ptr<const DecodedImage>& source) {
                require(probe.sceneManager_.setVisualImage(item,source) && probe.synchronizeScene(Probe::SceneSync::EditorPreview) &&
                    probe.sceneResizeControls_ && probe.sceneResizeControls_->itemBasis && probe.sceneResizeControls_->itemFrame,
                    "prepare the same visible Slot Item and independent resize handles for both samples");
                const auto controls=*probe.sceneResizeControls_;
                const auto handle=std::ranges::find_if(controls.handles,[](const auto& value) {
                    return value.hit.slotItem && !value.hit.movesItem() && value.hit.handle.corner();
                });
                require(handle!=controls.handles.end(),"resolve the picked Item resize corner");
                const auto start=handle->center;
                const auto frame=controls.itemFrame->geometry.center;
                const auto distance=std::hypot(start.x-frame.x,start.y-frame.y);
                require(distance>0,"the resize corner is outside the Item centre");
                const Point direction{(start.x-frame.x)/distance,(start.y-frame.y)/distance};
                const auto queued=probe.nextDisplayRaster_;
                const auto draws=probe.renderer_->bitmapDrawCalls();
                probe.sceneResizeGesture_=Probe::SceneResizeGesture{controls,probe.screen_,handle->hit,nullptr,
                    probe.workspaceEpoch_,start,start,{}};
                std::vector<double> milliseconds;
                for (unsigned index=1;index<=14;++index) {
                    const Point sample{start.x+direction.x*index*2,start.y+direction.y*index*2};
                    const auto tick=std::chrono::steady_clock::now();
                    probe.updateSceneResize(sample,false);
                    const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-tick).count();
                    require(probe.sceneResizeGesture_ && !probe.sceneResizeGesture_->candidate.objects.empty(),
                        "the matched native handle sample presents a candidate");
                    if (index>2) milliseconds.push_back(elapsed);
                }
                const auto updates=probe.renderer_->bitmapDrawCalls()-draws;
                const auto requests=probe.nextDisplayRaster_-queued;
                probe.cancelDrag();
                require(!probe.sceneResizeGesture_ && probe.sceneHistory_.acceptedSnapshot()==unchanged,
                    "cancel keeps the accepted layout and original reference");
                std::ranges::sort(milliseconds);
                return nlohmann::json{{"medianMs",(milliseconds[5]+milliseconds[6])/2},
                    {"p95Ms",milliseconds.back()},{"samples",milliseconds},{"bitmapDraws",updates},{"variantRequests",requests}};
            };
            const auto control=run(exact);
            const auto candidate=run(base);
            if (candidate.at("variantRequests")!=0 || probe.sceneManager_.find(item)->image()->sourceKey!=digest)
                throw std::runtime_error("the 10K slot changed source or queued a variant during its gesture: "+candidate.dump());
            return nlohmann::json{{"exactControl",control},{"tieredGesture",candidate},{"pixelsBefore",exact->decodedBytes()},
                {"initialPixels",base->decodedBytes()}};
        });
        std::cout<<"NATIVE_IMAGE_DISPLAY "<<metrics.dump()<<'\n';
        return;
    }

    impl_->invoke([&](Probe& probe,HWND) {
        const auto pixel=[&](ObjectId id,double offset=0) {
            const auto world=probe.worldTransforms(true);
            require(world && world->contains(id),"resolve the current Slot or Item geometry");
            const auto& pose=world->at(id);
            const auto delta=rotateScenePoint({offset*pose.width*pose.scale,0},pose.rotation);
            return probe.screen_.toPixels({pose.x+delta.x,pose.y+delta.y},pose.monitorId);
        };
        const auto slotInput=[&](const char* phase) {
            const auto edge=pixel(slot,-0.4);
            InputSystem::PresentedHit hit{};
            const auto pick=probe.hitEditInput(edge,hit);
            const auto drag=probe.hitObject(edge,Probe::Hit::Drag,nullptr,true,&hit);
            if (!pick || probe.sceneManager_.objectAt(*pick).id!=slot || !drag ||
                probe.dragTargetAt(*drag,false,probe.sceneManager_.objectAt(hit.owner).id,true).object!=slot)
                throw std::runtime_error(std::string(phase)+" must immediately pick the actual Slot and admit its drag");
            probe.changeSelection({slot},slot,true,false,true);
            require(probe.selectionManager_.ids()==std::set<ObjectId>{slot} && probe.canMoveObject(slot),
                "the verified Slot remains selected and spatially movable");
        };
        slotInput("the initial subscene Slot");
        const auto controls=[&]() -> const Probe::SceneResizeControls& {
            require(probe.synchronizeScene(Probe::SceneSync::EditorPreview) && probe.sceneResizeControls_.has_value(),
                "compose the native canvas controls for the selected Sponge Slot");
            return *probe.sceneResizeControls_;
        };
        const auto beforeMove=probe.sceneHistory_.acceptedSnapshot();
        const auto* initialLink=activeSlotItemSizeLink(*beforeMove,probe.sceneManager_.graph(),slot);
        require(initialLink && !initialLink->sizeEnabled,"the fixture starts these gestures with an explicitly unlinked Item");
        const auto off=controls();
        const auto toggleCenter=[](const Probe::SceneResizeControls& current) {
            const auto toggle=std::ranges::find_if(current.handles,[](const auto& hit) { return hit.hit.togglesItemMove(); });
            if (toggle==current.handles.end()) throw std::runtime_error("locate the occupied Slot's one move toggle");
            return toggle->center;
        };
        const auto togglePoint=toggleCenter(off);
        const auto pressToggle=[&](Point release) {
            const auto current=controls();
            const auto point=toggleCenter(current);
            const auto hit=probe.hitSceneResizeHandle(point);
            require(hit && hit->togglesItemMove(),"the visible move toggle has its own hit region");
            probe.sceneResizeGesture_=Probe::SceneResizeGesture{current,probe.screen_,*hit,nullptr,
                probe.workspaceEpoch_,point,point,{}};
            probe.finishSceneResize(release);
        };
        const auto isOff=[&](const Probe::SceneResizeControls& current) {
            return current.itemTarget && current.itemTarget->displayedSlot==slot && current.itemTarget->item==item &&
                !current.itemMoveActive && !current.itemFrame && !current.itemBasis && !current.itemMove &&
                std::ranges::any_of(current.handles,[](const auto& value) { return !value.hit.slotItem; }) &&
                std::ranges::count_if(current.handles,[](const auto& value) { return value.hit.slotItem; })==1;
        };
        require(isOff(off) && !probe.hitSceneSlotItemBody(pixel(item)),
            "the move mode starts off with Slot grips and one Item toggle; the Item body does not enter local movement");
        pressToggle({togglePoint.x+1024,togglePoint.y});
        require(isOff(controls()),"a release outside the toggle does not latch Item mode");
        const auto beforeToggle=probe.sceneHistory_.undoCount();
        pressToggle(togglePoint);
        const auto unlinked=controls();
        require(unlinked.itemMoveActive && unlinked.itemFrame && unlinked.itemBasis && unlinked.itemMove &&
            probe.sceneHistory_.undoCount()==beforeToggle,
            "the move toggle shows the Item frame without writing a history entry");
        require(std::ranges::all_of(unlinked.handles,[](const auto& value) {
            return value.hit.slotItem && (value.hit.togglesItemMove() || value.hit.handle.corner());
        }) && std::ranges::any_of(unlinked.handles,[](const auto& value) { return value.hit.handle.corner(); }),
            "move mode replaces the Slot grips with the Item's corner grips and one move toggle");
        require(unlinked.itemMove->presentation.has_value(),"the Item move samples the displayed Slot and Item together");
        const auto startHandle=unlinked.itemMove->presentation->itemCentre;
        require(probe.hitSceneSlotItemBody(startHandle),"the occupied Item body is picked directly in move mode");
        const EditorResizeHit bodyHit{{},true};
        const auto& shown=*unlinked.itemMove->presentation;
        const auto dpi=probe.screen_.forMonitor(unlinked.itemMove->presentedSlot.monitorId).factor();
        const Point nearCentre{startHandle.x+shown.slotFrame.center.x-shown.itemCentre.x+6*dpi,
            startHandle.y+shown.slotFrame.center.y-shown.itemCentre.y-8*dpi};
        probe.sceneResizeGesture_=Probe::SceneResizeGesture{unlinked,probe.screen_,bodyHit,nullptr,
            probe.workspaceEpoch_,startHandle,startHandle,{}};
        probe.updateSceneResize(nearCentre,false);
        require(probe.sceneResizeGesture_ && !probe.dragSnapGuides_.x && !probe.dragSnapGuides_.y,
            "the Item move first displays the raw cursor proposal");
        probe.updateSceneResize(nearCentre,true);
        require(probe.dragSnapGuides_.x && probe.dragSnapGuides_.y &&
            probe.dragSnapGuides_.x->coordinate==shown.slotFrame.center.x &&
            probe.dragSnapGuides_.y->coordinate==shown.slotFrame.center.y,
            "Shift alone redraws both applied Slot-centre guides at the same cursor point");
        probe.updateSceneResize(nearCentre,false);
        require(!probe.dragSnapGuides_.x && !probe.dragSnapGuides_.y,"releasing Shift removes both guides at the same point");
        probe.cancelDrag();
        require(!probe.sceneResizeGesture_ && !probe.editModeResizePreview_ &&
            probe.sceneHistory_.acceptedSnapshot()==beforeMove,"cancel removes the preview and leaves the accepted Slot and Item intact");

        const auto& initialSlot=*beforeMove->object(slot);
        const auto& initialItem=*beforeMove->object(item);
        const auto initialRatios=sceneSlotItemPosition(initialSlot,initialItem);
        const auto moveBasis=*unlinked.itemMove;
        const auto& pose=moveBasis.presentedSlot;
        const auto factor=probe.screen_.forMonitor(pose.monitorId).layoutFactor()*pose.scale;
        const auto delta=rotateScenePoint({initialSlot.transform.width*0.25*factor,
            initialSlot.transform.height*(-0.125)*factor},pose.rotation);
        const auto move=planSceneSlotItemMoveGesture(*beforeMove,probe.sceneManager_.graph(),probe.screen_,moveBasis,
            {delta.x,-delta.y});
        const auto undoBeforeMove=probe.sceneHistory_.undoCount();
        require(SUCCEEDED(probe.presentEditModeResize(move)) && probe.sceneHistory_.acceptedSnapshot()==beforeMove,
            "the dedicated Item move only previews before its transaction commits");
        require(SUCCEEDED(probe.commitEditModeResize(move)) && probe.sceneHistory_.undoCount()==undoBeforeMove+1 &&
            probe.sceneManager_.graph().parent(item)==slot,"Item movement commits in one Undo entry without a transfer");
        const auto moved=probe.sceneHistory_.acceptedSnapshot();
        const auto movedRatios=sceneSlotItemPosition(*moved->object(slot),*moved->object(item));
        require(std::abs(movedRatios.x-initialRatios.x-0.25)<1e-8 &&
            std::abs(movedRatios.y-initialRatios.y+0.125)<1e-8 &&
            sceneObjectSize(moved->object(item)->transform)==sceneObjectSize(initialItem.transform) &&
            moved->object(slot)->transform==initialSlot.transform,
            "the canvas move writes the editable relative X/Y while preserving both sizes and the Slot pose");
        require(SUCCEEDED(probe.applySceneHistory(false).code),"Undo the Item move as one change");
        const auto restored=probe.sceneHistory_.acceptedSnapshot();
        require(sceneSlotItemPosition(*restored->object(slot),*restored->object(item))==initialRatios,
            "Undo restores both Item coordinates");
        require(SUCCEEDED(probe.applySceneHistory(true).code),"Redo the Item move as one change");
        const auto repeated=probe.sceneHistory_.acceptedSnapshot();
        require(sceneSlotItemPosition(*repeated->object(slot),*repeated->object(item))==movedRatios &&
            SUCCEEDED(probe.applySceneHistory(false).code),"Redo restores both Item coordinates");

        const auto beforeLink=probe.sceneHistory_.acceptedSnapshot();
        require(FAILED(probe.applySlotItemSizeLinkEdit(slot,slot,true)) &&
            probe.sceneHistory_.acceptedSnapshot()==beforeLink,
            "a stale or different Item cannot change the selected Slot's link");
        const auto beforeLinkUndo=probe.sceneHistory_.undoCount();
        require(probe.applySlotItemSizeLinkEdit(slot,item,true)==S_OK &&
            probe.sceneHistory_.undoCount()==beforeLinkUndo+1,
            "the editor can turn the Slot size link on while the separate move mode stays active");
        const auto isLinkedCanvas=[&](const Probe::SceneResizeControls& current) {
            const auto active=probe.sceneHistory_.acceptedSnapshot();
            const auto* link=activeSlotItemSizeLink(*active,probe.sceneManager_.graph(),slot);
            return link && link->sizeEnabled && current.itemMoveActive && current.itemFrame && current.itemBasis &&
                current.itemMove && std::ranges::any_of(current.handles,[](const auto& value) {
                    return value.hit.slotItem && value.hit.handle.corner();
                });
        };
        require(isLinkedCanvas(controls()),"the linked Item keeps its resize points and relative movement in move mode");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && controls().itemFrame,
            "Undo restores the unlinked Item while its move mode is active");
        require(SUCCEEDED(probe.applySceneHistory(true).code) && isLinkedCanvas(controls()),
            "Redo restores the link without replacing the move toggle");

        const auto linkedControls=controls();
        const auto linkedStart=linkedControls.itemMove->presentation->itemCentre;
        require(probe.hitSceneSlotItemBody(linkedStart),"pick the Item body while the size link is on");
        const auto beforeLinkedMove=probe.sceneHistory_.acceptedSnapshot();
        const auto linkedMoveUndo=probe.sceneHistory_.undoCount();
        const Point linkedDestination{nearCentre.x,nearCentre.y+36*dpi};
        probe.sceneResizeGesture_=Probe::SceneResizeGesture{linkedControls,probe.screen_,bodyHit,nullptr,
            probe.workspaceEpoch_,linkedStart,linkedStart,{}};
        probe.updateSceneResize(linkedDestination,true);
        require(probe.sceneResizeGesture_ && probe.dragSnapGuides_.x && !probe.dragSnapGuides_.y &&
            probe.dragSnapGuides_.x->coordinate==shown.slotFrame.center.x,
            "the linked Item snaps to the Slot's vertical centre line while moving along it");
        probe.finishSceneResize(linkedDestination,true);
        require(!probe.sceneResizeGesture_ && probe.sceneHistory_.undoCount()==linkedMoveUndo+1,
            "dropping the linked Item body creates one native Undo step");
        const auto afterLinkedMove=probe.sceneHistory_.acceptedSnapshot();
        const auto* movedLink=activeSlotItemSizeLink(*afterLinkedMove,probe.sceneManager_.graph(),slot);
        require(movedLink && movedLink->sizeEnabled && afterLinkedMove->object(slot)->transform==beforeLinkedMove->object(slot)->transform &&
            sceneObjectSize(afterLinkedMove->object(item)->transform)==sceneObjectSize(beforeLinkedMove->object(item)->transform) &&
            sceneSlotItemPosition(*afterLinkedMove->object(slot),*afterLinkedMove->object(item))!=initialRatios,
            "snapping the linked Item moves only its relative coordinates");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && isLinkedCanvas(controls()),
            "Undo restores the linked Item move");
        require(SUCCEEDED(probe.applySceneHistory(false).code),"restore the unlinked Slot before existing transfer checks");

        probe.objectEditorIds_={slot};
        const auto editor=probe.objectEditorProjection();
        const auto& rows=editor.at("rows");
        const auto linkRow=std::ranges::find_if(rows,[](const auto& row) {
            return row.at("field")==slotItemSizeLinkedField && row.value("target",std::string{})=="item";
        });
        require(linkRow!=rows.end(),"project the size-link row through the verified Slot editor");
        const nlohmann::json resetCommand={{"action","objectEditor.sectionClipboard.reset"},{"surface","editor"},
            {"fields",nlohmann::json::array({{{"field",slotItemSizeLinkedField},{"target","item"}}})}};
        auto reset=probe.planObjectEditorSectionReset(resetCommand,nlohmann::json::array({*linkRow}));
        require(reset.applicable==1 && reset.change.candidate &&
            SUCCEEDED(probe.prepareEditModeChange(std::move(reset.change))) && isLinkedCanvas(controls()),
            "the actual ObjectEditor section reset switches a compatible unlinked Slot to its linked default");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && controls().itemFrame,
            "Undo the section reset before testing transfer into the empty Slot");
        probe.imageMessage(probe.desktopSurfaces_.selectionWindow(),WM_KILLFOCUS,0,0);
        require(isOff(controls()) && !probe.hitSceneSlotItemBody(pixel(item)),
            "external focus loss clears move mode and requires a new toggle press");
        pressToggle(toggleCenter(controls()));
        require(controls().itemMoveActive,"the user can reactivate the mode after losing focus");
        probe.changeSelection({});
        probe.changeSelection({slot},slot,true,false,true);
        require(isOff(controls()),"reselecting the Slot does not restore its previous move mode");

        const auto token=probe.userEditBindings_->token;
        const auto generation=probe.workspaceGeneration_;
        const auto durable=probe.sceneHistory_.durableGeneration();
        require(SUCCEEDED(probe.commitEditModeChange(probe.planEditModeSlotItemEjection(slot,item))) &&
            probe.sceneManager_.graph().parent(item)==content,
            "eject the launch object to its real subscene parent");
        slotInput("an ejected subscene Slot");
        const bool ejectionReady=probe.editModeChangeReady() && !probe.editModeSelectionAfterBindings_;
        const auto start=pixel(item),destination=pixel(slot);
        require(probe.beginItemDrag(item,start,4,4) &&
            probe.moveItemDrag(probe.input_.moveDrag(destination),destination) && probe.input_.actualDrag() &&
            probe.items_.drag()->target==slot && probe.finishItemDrag(true) &&
            probe.sceneManager_.graph().parent(item)==slot,
            "return the external launch object through the native overlap and drop paths");
        slotInput("the filled subscene Slot after external insertion");
        const auto filled=probe.sceneHistory_.acceptedSnapshot();
        const auto* filledLink=activeSlotItemSizeLink(*filled,probe.sceneManager_.graph(),slot);
        require(filledLink && filledLink->sizeEnabled,"dropping into a fresh compatible Slot links the new pair by default");
        require(ejectionReady && probe.editModeChangeReady() && !probe.editModeSelectionAfterBindings_ &&
            probe.userEditBindings_->token==token && probe.workspaceGeneration_==generation+2 &&
            probe.sceneHistory_.durableGeneration()==durable,
            "both transitions accept input before a binding or persistence reply");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && probe.sceneManager_.graph().parent(item)==content,
            "undo the insertion without changing the subscene");
        slotInput("the subscene Slot immediately after Undo");
        require(SUCCEEDED(probe.applySceneHistory(true).code) && probe.sceneManager_.graph().parent(item)==slot,
            "redo the insertion without changing the subscene");
        slotInput("the subscene Slot immediately after Redo");
    });
}

void NativeProbeHost::checkExternalOccupiedSlotFit() {
    using namespace hud;
    using namespace hud::edit_mode;
    const auto require=[](bool condition,const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([](Probe& probe,HWND) {
            return probe.activeDetailSceneId() && probe.userEditBindings_ && probe.editModeChangeReady();
        });
    },30000),"load the active Sponge detail scene before testing an occupied drop");
    const auto [content,slot,incumbent,outside]=impl_->invoke([&](Probe& probe,HWND) {
        const auto content=*probe.activeDetailSceneId();
        const auto& [owner,verifiedPolicy]=*probe.userEditBindings_->editModePolicies.begin();
        const auto& policy=*verifiedPolicy;
        const auto world=probe.worldTransforms(true);
        require(world && world->contains(content),"read the occupied drop fixture's detail transform");
        const auto& parent=world->at(content);
        const auto viewport=probe.screen_.workArea(parent.monitorId);
        const auto point=probe.screen_.toLogical({viewport.left+viewport.width()*0.55,
            viewport.top+viewport.height()*0.65},parent.monitorId);
        const auto offset=unrotateScenePoint({point.x-parent.x,point.y-parent.y},parent.rotation);
        const auto make=[&](const char* type) {
            const auto* prefab=editModePrefab(policy,type);
            require(prefab!=nullptr,"find the verified occupied drop fixture prefab");
            return instantiatePrefab(*prefab,0,editModeManagedImage(policy,*prefab),false,policy.galleryDefaults.get());
        };
        auto slotObject=make("bubble-slot");
        slotObject.basic.hoverSend.reset();
        slotObject.transform.loadOrder=100000;
        setObjectSizeFields(slotObject.transform,slotObject.basic,96,72,true,false);
        auto incumbentObject=make("general-object");
        incumbentObject.transform.scale=0.35;
        auto externalObject=make("general-object");
        externalObject.transform.x=220;
        externalObject.transform.scale=1.4;
        externalObject.transform.rotation=15;
        setObjectSizeFields(externalObject.transform,externalObject.basic,180,116,true,false);
        const std::array nodes{
            PreparedNode{std::move(slotObject),{owner,{policy.assetId,policy.revision,"bubble-slot"}}},
            PreparedNode{std::move(incumbentObject),{owner,{policy.assetId,policy.revision,"general-object"}},0},
            PreparedNode{std::move(externalObject),{owner,{policy.assetId,policy.revision,"general-object"}}},
        };
        auto insertion=insertObjects(probe.workspaceSnapshot(),probe.editModeSceneScope(),nodes,
            {owner,content,{offset.x/parent.scale,offset.y/parent.scale},parent.position,SortingLayer::InventoryHighlight,
                parent.behindDesktopIcons,parent.monitorId,policy.creationScript},{},SceneCandidateEncoding::DeferToCommit);
        require(SUCCEEDED(insertion.code) && insertion.candidate,"prepare a real occupied Slot and a large outside Item");
        const auto& saved=insertion.candidate->objects;
        const auto slot=saved[saved.size()-3].id,incumbent=saved[saved.size()-2].id,outside=saved.back().id;
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={slot,outside};
        require(SUCCEEDED(probe.prepareEditModeChange(std::move(insertion))),"insert the occupied drop fixture");
        return std::tuple{content,slot,incumbent,outside};
    });
    require(until([&] {
        return impl_->invoke([&](Probe& probe,HWND) {
            const auto& graph=probe.sceneManager_.graph();
            return probe.editModeChangeReady() && probe.editExposed(slot) && probe.editExposed(outside) &&
                graph.parent(incumbent)==slot && graph.parent(outside)==content;
        });
    },30000),"wait for the occupied drop fixture and its input authority");
    impl_->invoke([&](Probe& probe,HWND) {
        const auto& graph=probe.sceneManager_.graph();
        probe.changeSelection({outside},outside,true,false,true);
        const auto before=probe.sceneHistory_.acceptedSnapshot();
        const auto world=probe.worldTransforms(true);
        require(world && world->contains(outside) && world->contains(slot),"read the occupied drop's start and destination");
        const auto& from=world->at(outside);
        const auto& to=world->at(slot);
        const auto press=probe.screen_.toPixels({from.x,from.y},from.monitorId);
        const auto release=probe.screen_.toPixels({to.x+to.width*to.scale*0.2,to.y},to.monitorId);
        require(probe.beginItemDrag(outside,press,4,4) &&
            probe.moveItemDrag(probe.input_.moveDrag(release),release) && probe.input_.actualDrag(),
            "route an off-centre drag through the native occupied Slot picker");
        const auto* drag=probe.items_.drag();
        require(drag && drag->target==slot && drag->targetSurface==slot && drag->fit &&
            drag->fit->scale < from.scale/to.scale,
            "an occupied Slot previews the incoming Item at a smaller size");
        const auto expected=drag->fit->apply(before->object(outside)->transform);
        const auto checkExchange=[&] {
            const auto accepted=probe.sceneHistory_.acceptedSnapshot();
            const auto& incoming=accepted->object(outside)->transform;
            const auto& outgoing=accepted->object(incumbent)->transform;
            const auto& start=before->object(outside)->transform;
            require(graph.parent(outside)==slot && graph.parent(incumbent)==content &&
                incoming.x==0 && incoming.y==0 && incoming.scale==expected.scale && incoming.rotation==expected.rotation &&
                incoming.width==start.width && incoming.height==start.height && outgoing.x==start.x && outgoing.y==start.y,
                "accept the preview's fitted pose and send the displaced Item to the original start point");
        };
        require(probe.finishItemDrag(true),"commit the fitted occupied Slot exchange");
        checkExchange();
        require(SUCCEEDED(probe.applySceneHistory(false).code),"undo the occupied Slot exchange in one step");
        const auto undone=probe.sceneHistory_.acceptedSnapshot();
        require(graph.parent(outside)==content && graph.parent(incumbent)==slot &&
            undone->object(outside)->transform==before->object(outside)->transform &&
            undone->object(incumbent)->transform==before->object(incumbent)->transform,
            "Undo restores both original transforms and attachments");
        require(SUCCEEDED(probe.applySceneHistory(true).code),"redo the occupied Slot exchange");
        checkExchange();
    });
}

void NativeProbeHost::checkDetailSceneRuntimeAndHistory() {
    using namespace hud;
    if (!until([&] {
        return impl_->invoke([](Probe& probe,HWND) {
            return probe.libraryInitialized_ && probe.editModeChangeReady(false,Probe::SceneChangeSource::AppSettings);
        });
    })) throw std::runtime_error("wait for the isolated detail scene's settings approval path");
    impl_->invoke([](Probe& probe,HWND) {
        const auto require=[](bool result,const char* message) {
            if (!result) throw std::runtime_error(message);
        };
        const auto submit=[&](edit_mode::SceneChange change) {
            return probe.prepareEditModeChange(std::move(change),Probe::SceneChangeSource::AppSettings);
        };
        require(SUCCEEDED(submit(detail_scene::create(*probe.sceneHistory_.acceptedState(),L"첫 장면"))),
            "approve an empty detail scene outside edit mode");
        const auto first=probe.sceneHistory_.acceptedSnapshot();
        require(SUCCEEDED(submit(detail_scene::create(*probe.sceneHistory_.acceptedState(),L"둘째 장면"))),
            "approve a second detail scene through the same settings path");
        const auto second=probe.sceneHistory_.acceptedSnapshot();
        const auto registry=detail_scene::readRegistry(*second);
        require(registry.contents.size()==2 && probe.sceneHistory_.undoCount()==0,
            "settings creation leaves two ordered scenes and no history");
        require(registry.automaticEntrance==std::set<ObjectId>(registry.contents.begin(),registry.contents.end()),
            "both settings-created scenes opt in");
        // Use two real accepted snapshots so the test can distinguish clearing
        // an older history entry from simply omitting the Settings change.
        probe.sceneHistory_.recordSnapshot(first,second,"detail-history-boundary-fixture");
        require(probe.sceneHistory_.undoCount()==1,"seed a prior accepted scene edit");
        const auto firstId=registry.contents.front(), secondId=registry.contents.back();
        using detail_scene::TransitionSource;
        const auto settings=probe.detailSceneInput(TransitionSource::AppSettings);
        require(probe.switchDetailScene(settings,L"첫 장면",false) && probe.activeDetailSceneId()==firstId &&
            !probe.switchDetailScene(settings,L"둘째 장면",false),
            "reject an older settings request even when the accepted workspace generation is unchanged");
        const auto selectSecond=probe.detailSceneInput(TransitionSource::AppSettings);
        require(probe.switchDetailScene(selectSecond,L"둘째 장면",false) && probe.activeDetailSceneId()==secondId &&
            probe.sceneHistory_.acceptedSnapshot()==second && probe.sceneHistory_.undoCount()==1,
            "switch exact names without replacing the accepted snapshot or clearing its history");
        const detail_scene::CanvasTarget backdrop{registry.backdrop,registry.backdrop,registry.backdrop};
        probe.dispatchReleasedClick(backdrop.target,{},{});
        require(probe.activeDetailSceneId()==secondId,"an unverified release cannot close a subscene");
        const auto canvas=probe.detailSceneInput(TransitionSource::CanvasClick);
        const auto backdropClick=detail_scene::completeCanvasClick({canvas,backdrop},backdrop,canvas,true);
        probe.dispatchReleasedClick(backdrop.target,{},backdropClick);
        require(!probe.activeDetailSceneId(),"an exact completed backdrop click closes the active subscene");
        require(!probe.switchDetailScene(selectSecond,L"둘째 장면",false) &&
            probe.switchDetailScene(probe.detailSceneInput(TransitionSource::AppSettings),L"둘째 장면",false),
            "a fresh explicit settings selection opens the subscene again");
        require(SUCCEEDED(submit(detail_scene::rename(*probe.sceneHistory_.acceptedState(),secondId,L"열린 장면 😶"))) &&
            probe.activeDetailSceneId()==secondId && probe.sceneHistory_.undoCount()==0 &&
            probe.sceneHistory_.redoCount()==0 && probe.applySceneHistory(false).code==HRESULT_FROM_WIN32(ERROR_NOT_FOUND),
            "an approved settings rename keeps the room open and cannot be undone");
        require(SUCCEEDED(submit(detail_scene::erase(*probe.sceneHistory_.acceptedState(),secondId))) &&
            !probe.activeDetailSceneId() && probe.sceneHistory_.undoCount()==0,
            "deleting the visible scene clears the transient activation and the history remains empty");
        const auto retained=detail_scene::readRegistry(*probe.sceneHistory_.acceptedSnapshot());
        require(retained.root==registry.root && retained.backdrop==registry.backdrop &&
            retained.contents==std::vector<ObjectId>{firstId} && retained.automaticEntrance==std::set<ObjectId>{firstId},
            "retain the same shared shell and retire only the deleted scene's entrance flag");
    });
}
void NativeProbeHost::checkAutomaticDetailEntrance(hud::ObjectId first,hud::ObjectId delayed,hud::ObjectId authored) {
    using namespace hud;
    using detail_scene::TransitionSource;
    const auto require=[](bool condition,const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    require(until([&] { return impl_->invoke([](Probe& probe,HWND) {
        return probe.stateReady_ && !probe.restoring_ && !probe.loading_ && !probe.librarySceneBusy();
    }); }),"wait for accepted automatic detail fixture");
    impl_->invoke([&](Probe& probe,HWND) {
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        const auto input=[&](TransitionSource source=TransitionSource::AppSettings) { return probe.detailSceneInput(source); };
        require(probe.switchDetailScene(input(),L"자동 등장",false),"settings Open enters the opted-in detail scene");
        const auto world=probe.worldTransforms();
        require(world && probe.activeDetailSceneId(),"use the live active detail geometry");
        const auto profiles=probe.detailEntranceProfiles(*probe.activeDetailSceneId(),*world);
        const auto& hierarchy=probe.sceneCache_.hierarchy(probe.sceneManager_.objects(),probe.sceneManager_.graph());
        const auto firstIndex=hierarchy.indices.at(first), delayedIndex=hierarchy.indices.at(delayed);
        require(profiles.size()==probe.sceneManager_.objects().size() && profiles[firstIndex].delayMs==0 &&
            profiles[delayedIndex].delayMs>0 && profiles[delayedIndex].delayMs<=250 &&
            !profiles[hierarchy.indices.at(authored)].animated(),
            "the live plan uses a visible first object, a staggered follower and an explicit Show opt-out");
        if (detail_scene::automaticEntranceAllowed())
            require(probe.presentation_.opacity(delayedIndex)<1 && probe.presentation_.animating(),
                "the first live frame submits the automatic entrance instead of a fully displayed object");
        probe.presentation_.advance(ScenePresentation::Clock::now()+std::chrono::milliseconds(550));
        require(probe.presentation_.opacity(delayedIndex)==1 && !probe.presentation_.animating(),
            "the live delayed object reaches its authored pose on the common clock");
        require(probe.switchDetailScene(input(),L"자동 등장",false) && !probe.presentation_.animating(),
            "selecting an already open detail scene does not replay the effect");
        require(probe.switchDetailScene(input(),{}) &&
            probe.switchDetailScene(input(TransitionSource::CanvasClick),L"자동 등장") &&
            probe.sceneHistory_.acceptedSnapshot()==accepted,"close and canvas re-open leave accepted state unchanged");
    });
}
void NativeProbeHost::checkSpongeDetailOpenEffects(hud::ObjectId localAudio) {
    using namespace hud;
    using detail_scene::TransitionSource;
    const auto require=[](bool condition,const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    require(until([&] {return impl_->invoke([](Probe& probe,HWND) {
        return probe.stateReady_ && !probe.restoring_ && !probe.loading_ && !probe.librarySceneBusy() &&
            probe.editModeChangeReady(false,Probe::SceneChangeSource::AppSettings);
    });}),"wait for the isolated Sponge opening-effect scene");
    ObjectId source{};
    impl_->invoke([&](Probe& probe,HWND) {
        const auto parent=probe.isolatedDesktopHostForTests_.window;
        require(probe.isolatedDesktopForTests_ && IsWindow(parent),"require a hidden parent owned by the fixture");
        const auto front=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP|
            WS_EX_LAYERED|WS_EX_TRANSPARENT,desktopClass,L"Isolated subscene effect",WS_CHILD,
            0,0,1,1,parent,nullptr,probe.instance_,&probe);
        require(front && SetLayeredWindowAttributes(front,0,255,LWA_ALPHA),"create a private front surface for the actual renderer");
        probe.desktopSurfaces_.setHostWindow(desktopFrontSurface,front);
        // The desktop outside this hidden fixture may have a maximized foreground window.
        require(probe.desktopPlayback_.configure(FullscreenPlayback::Continue),"set isolated playback to continue");
        probe.refreshDesktopPlayback();
        require(!probe.desktopPlayback_.restricted(),"the isolated opening fixture requires an active display");
        probe.audio_.setMuted(true);
        const auto open=[&](std::optional<std::wstring_view> name,bool edit=false) {
            return probe.switchDetailScene(probe.detailSceneInput(TransitionSource::AppSettings),name,edit);
        };
        const auto& particles=probe.particleSystem_;
        const auto checkPending=[&] {
            require(particles.pendingPlay_ && particles.pendingPlay_->opening &&
                    particles.pendingPlay_->objectId==source &&
                    particles.pendingPlay_->opening->detailId==probe.activeDetailSceneId() &&
                    particles.pendingPlay_->opening->revision==probe.detailSceneRevision_,
                "queue the exact Sponge emitter for the current detail, including a cold clip");
        };
        const auto checkAudio=[&](ObjectId id,Probe::ObjectAudioTrigger trigger) {
            const auto binding=probe.audioBindings_.find(id);
            return binding!=probe.audioBindings_.end() && binding->second.handles.size()==1 &&
                binding->second.handles.begin()->second==trigger;
        };
        probe.particleSystem_.discardDisplayResources(probe);
        require(open(L"더보기"),"open the authored Sponge detail");
        const auto more=probe.activeDetailSceneId();
        const auto effect=more?probe.spongeDetailOpenEffect(*more):std::nullopt;
        require(effect && effect->particles && effect->audio && probe.liveDetailSceneRegistry().openEffectEnabled(*more),
            "the original public preset defaults to both authored effect channels");
        source=effect->id;
        checkPending();
        require(checkAudio(source,Probe::ObjectAudioTrigger::DetailSceneOpen),"submit the More effect audio exactly once");
        const auto handle=probe.audioBindings_.at(source).handles.begin()->first;
        const auto revision=probe.detailSceneRevision_;
        require(open(L"더보기") && probe.detailSceneRevision_==revision &&
            probe.audioBindings_.at(source).handles.contains(handle),"same-detail selection does not replay audio");
        require(open(L"새 빈 하위 장면"),"open a new empty detail");
        checkPending();
        const auto world=probe.worldTransforms();
        require(world && !world->at(source).active &&
            probe.detailOpenPlaybackPose(source,*particles.pendingPlay_->opening,*world,ComponentType::ParticlePlayback)==
                &world->at(*probe.activeDetailSceneId()),
            "use the new scene pose while the source remains hidden");
        require(checkAudio(source,Probe::ObjectAudioTrigger::DetailSceneOpen) &&
            !probe.audioBindings_.contains(localAudio),"only the shared audio is submitted for a different scene");
        const auto prior=*particles.pendingPlay_->opening;
        require(open({}) && !particles.pendingPlay_ && !probe.audioBindings_.contains(source),
            "closing invalidates the pending request and audio owner");
        require(!probe.detailOpenPlaybackPose(source,prior,*probe.worldTransforms(),ComponentType::ParticlePlayback),
            "a worker result from the closed detail cannot replay");
        require(probe.sceneManager_.setActive(source,false),"disable the existing effect owner");
        probe.sceneCache_.invalidateObject(source);
        require(open(L"새 빈 하위 장면") && !particles.pendingPlay_ && !probe.audioBindings_.contains(source),
            "the authored toggle gates both channels");
        require(open({}) && probe.sceneManager_.setActive(source,true),"restore the fixture's authored setting");
        probe.sceneCache_.invalidateObject(source);
        require(open(L"새 빈 하위 장면",true) && !particles.pendingPlay_ && !probe.audioBindings_.contains(source),
            "opening for editing does not request playback");
        require(open({},false),"close the edit detail and leave edit mode");
        require(SUCCEEDED(probe.prepareEditModeChange(
            detail_scene::setOpenEffect(*probe.sceneHistory_.acceptedState(),*more,false),Probe::SceneChangeSource::AppSettings)),
            "apply the More card's own effect switch");
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        require(open(L"더보기") && !particles.pendingPlay_ && !probe.audioBindings_.contains(source) &&
            !probe.liveDetailSceneRegistry().openEffectEnabled(*more),
            "a disabled More card suppresses the authored event without turning off the Sponge asset option");
        probe.particleSystem_.discardDisplayResources(probe);
        require(open(L"객체가 있는 하위 장면"),"open a new detail with independent content");
        checkPending();
        require(checkAudio(source,Probe::ObjectAudioTrigger::DetailSceneOpen) &&
            checkAudio(localAudio,Probe::ObjectAudioTrigger::Click),"a scene-local audio binding keeps its own scope");
        require(probe.sceneHistory_.acceptedSnapshot()==accepted && probe.sceneManager_.graph().parent(source)==more,
            "opening scenes keeps the accepted data and the one authored effect object");
    });
    std::vector<std::string> trace;
    const auto rendered=until([&] {return impl_->invoke([&](Probe& probe,HWND) {
        const auto& particles=probe.particleSystem_;
        const auto attached=probe.renderer_ && probe.renderer_->particleEffectActive();
        const auto& loading=particles.loadingParticleImageRequest_;
        auto observation=nlohmann::json{
            {"pending",particles.pendingPlay_.has_value()},{"loading",loading?(loading->clipKey.empty()?"image":"clip"):"none"},
            {"images",particles.particleImages_.size()},{"clips",particles.particleClips_.size()},
            {"attempts",particles.particleClipAttempts_.size()},{"use",particles.particleClipUse_},
            {"seed",particles.particleEffectSeed_},{"active",particles.active()},{"attached",attached},
            {"playingDesktop",!probe.desktopPlayback_.restricted()},{"generation",probe.generation_},
            {"loadedGeneration",loading?loading->generation:0},{"sceneGeneration",probe.workspaceGeneration_}
        }.dump();
        if (trace.size()<14 && (trace.empty() || trace.back()!=observation)) trace.push_back(std::move(observation));
        if (!particles.active() || !attached || particles.surface()!=desktopFrontSurface) return false;
        const auto input=probe.detailSceneInput(TransitionSource::AppSettings);
        require(probe.switchDetailScene(input,L"더보기",false),"switch to a disabled detail while bubbles are visible");
        require(!particles.active() && !probe.renderer_->particleEffectActive(),"the previous bubbles leaked into the disabled detail");
        return true;
    });},45000);
    if (!rendered) {
        for (const auto& state:trace) std::cerr<<state<<'\n';
        throw std::runtime_error("the cold Sponge request reaches the renderer for the new detail");
    }
}

void NativeProbeHost::checkSpongeDetailSceneGridInput() {
    using namespace hud;
    using namespace hud::detail_scene;
    const auto require=[](bool result,const char* message) {
        if (!result) throw std::runtime_error(message);
    };
    require(until([&] {
        return impl_->invoke([](Probe& probe,HWND) {
            return probe.librarySnapshotRequest_.empty() && probe.userEditBindings_ &&
                probe.editModeChangeReady(false,Probe::SceneChangeSource::AppSettings);
        });
    }),"settle the isolated Sponge authority before editing the hotbar grid");

    impl_->invoke([&](Probe& probe,HWND) {
        using nlohmann::json;
        const auto& policies=probe.userEditBindings_->editModePolicies;
        require(policies.size()==1,"use one verified Sponge instance");
        const auto& instance=policies.begin()->first;
        const auto& snapshot=*probe.sceneHistory_.acceptedSnapshot();
        const auto* definition=snapshot.instanceDefinition(instance);
        require(definition!=nullptr,"resolve the installed Sponge instance definition");
        const auto& elements=definition->at("elements");
        const auto group=stateUnsigned(elements.at("45"));
        const auto launchItem=stateUnsigned(elements.at("52"));
        const auto opener=probe.sceneManager_.graph().parent(launchItem);
        const auto contents=probe.liveDetailSceneRegistry().contents;
        require(opener && contents.size()==1 && !probe.activeDetailSceneId(),"the authored More item starts in the root scene");
        const auto detail=contents.front();
        const auto* launch=sceneAction(probe.sceneManager_.objects(),probe.sceneManager_.graph(),*opener,
            &probe.sceneCache_,*opener);
        require(launch && launch->type==LaunchType::DetailScene && launch->path==probe.sceneManager_.find(detail)->name,
            "the real Sponge Slot exposes its authored named subscene action");
        const CanvasTarget target{*opener,launchItem,*opener};
        const auto click=probe.detailSceneInput(TransitionSource::CanvasClick);
        probe.dispatchReleasedClick(*opener,{},{});
        require(!probe.activeDetailSceneId(),"an owner-only release cannot open the authored More item");
        // Silence only this test host's detail-open sample for the click.
        const auto audio=probe.sceneManager_.audioState();
        probe.sceneManager_.setAudioState({});
        probe.dispatchReleasedClick(*opener,{},completeCanvasClick({click,target},target,click,true));
        probe.sceneManager_.setAudioState(audio);
        require(probe.activeDetailSceneId()==detail,"the authentic Slot action opens its declared subscene with an exact release");
        require(probe.switchDetailScene(probe.detailSceneInput(TransitionSource::AppSettings),{},false),
            "an explicit settings close returns to the root for grid editing");

        probe.setEditMode(true,group);
        const auto* settings=probe.sceneManager_.find(group)->slotGroup();
        require(settings && settings->publicPrefab && probe.objectEditorIds_==std::set<ObjectId>{group},
            "open the real ObjectEditor model for the authored Sponge hotbar group");
        const auto x=settings->countX,y=settings->countY;
        unsigned sequence=0;
        const auto editCount=[&](const char* field,unsigned value,const char* phase,std::string_view expected="applied") {
            const auto& editor=probe.objectEditorLastModel_.at("objectEditor");
            const auto version=stateWireUnsigned(++sequence);
            probe.settingsCommand({{"action","objectEditor.set"},{"field",field},{"value",value},
                {"groupCountGesture",phase},{"session",editor.at("session")},{"targetVersion",editor.at("targetVersion")},
                {"sceneId",probe.workspaceSceneId_},{"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},
                {"bindingToken",probe.userEditBindings_->token},{"selectionIds",editor.at("selectionIds")},
                {"expectedGeneration",stateWireUnsigned(probe.workspaceGeneration_)},{"clientId","sponge-detail-input-fixture"},
                {"sequence",version},{"interactionId","grid-gesture"},{"requestId","grid-request-"+std::to_string(sequence)}});
            const auto ack=probe.interactiveStreams_.find({"sponge-detail-input-fixture","@object-editor",field});
            require(ack!=probe.interactiveStreams_.end() && ack->second.ack.at("status").get<std::string>()==expected &&
                !probe.activeDetailSceneId(),
                "a real grid preview, cancel, commit or rejection must preserve the root scene");
        };
        const auto beforePreview=probe.detailSceneInput(TransitionSource::CanvasClick);
        const auto menuBeforePreview=probe.detailSceneInput(TransitionSource::EditModeMenu);
        editCount("objectGroup.countY",y+1,"preview");
        require(bool(probe.objectGroupCountPreview_) && probe.workspaceGeneration_==beforePreview.generation,
            "preview a vertical count change without replacing the accepted generation");
        const auto rootWorld=probe.worldTransforms();
        require(bool(rootWorld),"resolve the accepted root layout during the count preview");
        const auto slots=probe.sceneCache_.slotPresentation(probe.sceneManager_.objects(),probe.sceneManager_.graph());
        const auto& registry=probe.liveDetailSceneRegistry();
        std::array<std::vector<RenderItem>,sceneSurfaceCount> paint;
        std::array<std::vector<Geometry>,sceneSurfaceCount> placements;
        auto& preview=*probe.objectGroupCountPreview_;
        (void)probe.paintObjectGroupCountPreview(preview,*rootWorld,*slots,paint,placements);
        const auto& hierarchy=preview.layout.hierarchy(preview.objects,preview.graph);
        const bool paintedDetail=std::ranges::any_of(paint,[&](const auto& layer) {
            return std::ranges::any_of(layer,[&](const auto& item) {
                return registry.isStructural(item.id) || contentAncestor(registry,preview.graph,item.id).has_value();
            });
        });
        require(!preview.layout.active(hierarchy.indices.at(registry.backdrop)) && !paintedDetail,
            "a count preview never paints the closed detail scene or its backdrop");
        editCount("objectGroup.countY",y+1,"cancel");
        const auto afterPreview=probe.detailSceneInput(TransitionSource::CanvasClick);
        require(!probe.objectGroupCountPreview_ && afterPreview.generation==beforePreview.generation &&
            !completeCanvasClick({beforePreview,target},target,afterPreview,true) && probe.detailSceneInputCurrent(menuBeforePreview),
            "cancelling a real grid preview invalidates an older canvas press even for the same owner and surface");
        editCount("objectGroup.countX",0,"commit","rejected");
        editCount("objectGroup.countX",x+1,"preview");
        editCount("objectGroup.countX",x+1,"commit");
        require(probe.sceneManager_.find(group)->slotGroup()->countX==x+1 &&
            !probe.detailSceneInputCurrent(afterPreview),"commit a horizontal count change and retire the old input version");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && !probe.activeDetailSceneId() &&
            SUCCEEDED(probe.applySceneHistory(true).code) && !probe.activeDetailSceneId(),
            "Undo and Redo of the actual Sponge grid never issue a subscene transition");

        const auto menu=probe.detailSceneInput(TransitionSource::EditModeMenu);
        require(!probe.executeObjectAction({detail,ObjectActionMode::Enable},menu.scene,menu.generation,nullptr) &&
            probe.executeObjectAction({detail,ObjectActionMode::Enable},menu.scene,menu.generation,&menu) &&
            probe.activeDetailSceneId()==detail && probe.editMode_,
            "a verified special-menu ObjectAction opens the detail scene and preserves edit mode");
        {
            ObjectGroupCountPreview detailPreview;
            detailPreview.groupId=group;
            detailPreview.objects=probe.sceneManager_.copyObjects();
            detailPreview.graph=probe.sceneManager_.graph();
            const auto detailWorld=probe.worldTransforms();
            require(detailWorld && detailWorld->contains(detail),
                "resolve the active detail scene before composing preview paint");
            const auto markerId=probe.sceneHistory_.acceptedState()->nextObjectId;
            auto marker=SceneObject::create(markerId);
            marker.basic.rectangle=RectangleComponent{32,32,0xffffff,1};
            setObjectSize(marker,32,32);
            const auto& parent=detailWorld->at(detail);
            const auto viewport=probe.screen_.forMonitor(parent.monitorId);
            // Place the synthetic marker inside the monitor while keeping it in the real detail subtree.
            const auto localCenter=unrotateScenePoint(Point{
                (viewport.width()/2-parent.x)/parent.scale,(viewport.height()/2-parent.y)/parent.scale},parent.rotation);
            marker.object.x=localCenter.x;
            marker.object.y=localCenter.y;
            detailPreview.objects.push_back(std::move(marker));
            require(detailPreview.graph.add(markerId) && detailPreview.graph.connect(detail,markerId),
                "add a preview-only drawable under the open subscene");
            const auto detailSlots=probe.sceneCache_.slotPresentation(probe.sceneManager_.objects(),probe.sceneManager_.graph());
            std::array<std::vector<RenderItem>,sceneSurfaceCount> detailPaint;
            std::array<std::vector<Geometry>,sceneSurfaceCount> detailPlacements;
            (void)probe.paintObjectGroupCountPreview(detailPreview,*detailWorld,*detailSlots,detailPaint,detailPlacements);
            require(std::ranges::any_of(detailPaint,[&](const auto& layer) {
                return std::ranges::any_of(layer,[&](const auto& item) {
                    return item.id==markerId && item.detailTier==DetailPaintTier::Content;
                });
            }),"preview-only content uses the open subscene tier in front of the backdrop");
        }
        require(!probe.executeObjectAction({detail,ObjectActionMode::Disable},menu.scene,menu.generation,&menu) &&
            probe.activeDetailSceneId()==detail,"the consumed menu version cannot close the scene afterward");
        const auto closeMenu=probe.detailSceneInput(TransitionSource::EditModeMenu);
        require(probe.executeObjectAction({detail,ObjectActionMode::Disable},closeMenu.scene,closeMenu.generation,&closeMenu) &&
            !probe.activeDetailSceneId() && probe.editMode_,"a new explicit ObjectAction closes the detail and preserves edit mode");
    });
}

void NativeProbeHost::checkPublicEditOrder(hud::ObjectId source,hud::ObjectId sibling) {
    impl_->invoke([=](hud::Probe& probe,HWND) {
        using namespace hud;
        const auto require=[](bool result,const char* message) {
            if (!result) throw std::runtime_error(message);
        };
        probe.objectEditorSuppressed_=false;
        const auto focusRequests=probe.sceneInputFocusRequestsForTests_;
        probe.setEditMode(true,source,Point{0,0});
        require(probe.sceneInputFocusRequestsForTests_==focusRequests+1,
            "request scene keyboard focus on edit mode entry without another pick");
        require(probe.editModeChangeReady(),"enter edit mode with settled native authority for order changes");
        require(probe.objectEditorLastModel_.at("objectEditor").at("orderAvailable")==true,
            "publish a verified ObjectEditor selection for order changes");
        const auto original=probe.sceneHistory_.acceptedSnapshot();
        const auto order=[&](ObjectId id) {
            const auto label=probe.sceneHistory_.acceptedSnapshot()->object(id)->transform.loadOrder;
            require(probe.sceneManager_.find(id)->object.loadOrder==label,"live and accepted order labels match");
            return label;
        };
        require(order(source)<order(sibling),"start with the source behind its copied sibling");
        const auto beforeUndo=probe.sceneHistory_.undoCount();
        const auto durable=probe.sceneHistory_.durableGeneration();
        const auto bindings=probe.userEditBindings_;
        const auto countOrder=[&](auto&& action,std::uint64_t submissions) {
            InteractiveEditMetrics metrics;
            const InteractiveEditMetricScope count(metrics);
            action();
            require(metrics.wholeSceneEncodes==0 && metrics.fullSceneRestores==0 &&
                metrics.sceneSynchronizations==submissions,
                "an order edit submits at most once and avoids whole-scene encode and restore on the input thread");
        };
        countOrder([&] {
            probe.runEditModeMenu({},source,edit_mode::MenuAction::Order,ObjectReorderOperation::Front);
        },1);
        require(order(source)>order(sibling) && probe.sceneHistory_.undoCount()==beforeUndo+1 &&
            probe.sceneHistory_.acceptedGeneration()==original->generation()+1,
            "the menu command publishes the new order and one Undo immediately");
        const auto front=probe.sceneHistory_.acceptedSnapshot()->object(source)->transform.loadOrder;
        unsigned sequence=0;
        const auto webOrder=[&](std::uint64_t submissions) {
            const auto editor=probe.objectEditorLastModel_.at("objectEditor");
            const auto generation=probe.sceneHistory_.acceptedGeneration();
            ++sequence;
            countOrder([&] {
                require(probe.objectEditorCommand({
                    {"action","objectEditor.reorder"},{"field","@reorder"},{"operation","to-back"},
                    {"session",editor.at("session")},{"targetVersion",editor.at("targetVersion")},
                    {"sceneId",probe.workspaceSceneId_},{"targetEpoch",stateWireUnsigned(probe.workspaceEpoch_)},
                    {"bindingToken",bindings->token},{"selectionIds",editor.at("selectionIds")},
                    {"expectedGeneration",stateWireUnsigned(generation)},{"clientId","order-fixture"},
                    {"sequence",stateWireUnsigned(sequence)},{"requestId","order-"+std::to_string(sequence)}}),
                    "submit the real ObjectEditor order command");
            },submissions);
            require(std::ranges::any_of(probe.objectEditorAcks(),[&](const auto& ack) {
                return ack.at("sequence")==stateWireUnsigned(sequence) && ack.at("status")=="applied" &&
                    ack.at("acceptedGeneration")==stateWireUnsigned(generation+submissions);
            }),"acknowledge the order after presentation, including a no-op");
        };
        webOrder(1);
        const auto back=order(source);
        require(back<order(sibling),"the editor command changes native stacking immediately");
        webOrder(0);
        require(order(source)==back && probe.sceneHistory_.undoCount()==beforeUndo+2 &&
            probe.sceneHistory_.durableGeneration()==durable && probe.userEditBindings_==bindings &&
            probe.selectionManager_.ids()==std::set<ObjectId>{source},"retain selection and authority across a no-op and accept before saving");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && order(source)==front &&
            SUCCEEDED(probe.applySceneHistory(true).code) && order(source)==back &&
            SUCCEEDED(probe.applySceneHistory(false).code) && order(source)==front &&
            SUCCEEDED(probe.applySceneHistory(false).code) && order(source)==original->object(source)->transform.loadOrder,
            "Undo and Redo apply the accepted integer labels before the background save");

        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        const auto requireSelection=[&](ObjectId id,const char* message) {
            require(probe.selectionManager_.ids()==std::set<ObjectId>{id} &&
                probe.hasSelection() && probe.selected().id==id && probe.sceneHistory_.acceptedSnapshot()==accepted,message);
        };
        probe.deferEditModeSelection({{source},source});
        probe.changeSelection({sibling},sibling,true,false,true);
        probe.installInteractiveBindings(probe.userEditBindings_,true);
        requireSelection(sibling,"a late binding reply preserves the newer selection and accepted scene");

        probe.deferEditModeSelection({{source},source});
        probe.installInteractiveBindings(probe.userEditBindings_,true);
        requireSelection(source,"a current pending selection is settled without replacing the accepted scene");
        probe.setEditMode(false);
    });
}

void NativeProbeHost::checkPublicEditGrouping(hud::ObjectId first,hud::ObjectId second,hud::ObjectId third) {
    flushInteractive();
    if (!until([&] {
        const auto status=interactiveStatus();
        return status.at("dirty")==false && status.at("inFlight")==false;
    })) throw std::runtime_error("settle the isolated inventory before the controlled group save");
    impl_->invoke([=](hud::Probe& probe,HWND) {
        using namespace hud;
        using namespace hud::edit_mode;
        const auto require=[](bool result,const char* message) {
            if (!result) throw std::runtime_error(message);
        };
        probe.setEditMode(true);
        probe.changeSelection({first,second},first,true,false,true);
        probe.objectEditorSuppressed_=true;
        probe.objectEditorSuppressedIds_={first,second};
        const auto scope=probe.editModeSceneScope();
        require(SUCCEEDED(probe.commitEditModeChange(setEditDragEnabled(probe.workspaceSnapshot(),scope,{first},false))),
            "turn off the first member's individual drag preference before grouping");
        const auto before=probe.workspaceSnapshot();
        const auto baseline=probe.sceneHistory_.undoCount();
        require(SUCCEEDED(probe.commitEditModeChange(groupObjects(before,scope,{first,second}))),
            "accept a group through the native edit transaction");
        const auto group=probe.editGroupForObject(first);
        require(group && probe.editGroupForObject(second)==group && probe.sceneHistory_.undoCount()==baseline+1 &&
            probe.editGroupSurfaces_.contains(*group),"one history edit and one union presentation surface are accepted");
        const auto& bounds=probe.editGroupSurfaces_.at(*group).outline.bounds;
        const auto world=probe.worldTransforms(true);
        const auto firstPixel=probe.screen_.toPixels({world->at(first).x,world->at(first).y},world->at(first).monitorId);
        const auto secondPixel=probe.screen_.toPixels({world->at(second).x,world->at(second).y},world->at(second).monitorId);
        require(bounds.left<firstPixel.x && bounds.right>secondPixel.x && bounds.top<std::min(firstPixel.y,secondPixel.y) &&
            bounds.bottom>std::max(firstPixel.y,secondPixel.y),"the group rectangle contains both differently placed members");
        const auto model=objectEditorModel(*probe.userEditBindings_,*probe.sceneHistory_.acceptedSnapshot(),{first,second});
        require(model.at("mode")=="common" && model.at("editGroupId")==*group && model.at("orderAvailable")==true &&
            objectEditorModel(*probe.userEditBindings_,*probe.sceneHistory_.acceptedSnapshot(),{first}).at("orderAvailable")==false,
            "group projection is Common edit and a single member cannot reorder independently");

        const std::set<ObjectId> groupMembers{first,second};
        const std::set<ObjectId> multiple{first,second,third};
        const Point gap{(firstPixel.x+secondPixel.x)/2,(firstPixel.y+secondPixel.y)/2};
        InputSystem::PresentedHit gapHit;
        std::optional<ObjectId> gapMember;
        bool gapCovered=false;
        require(!probe.hitEditInput(gap,gapHit,&gapCovered,nullptr,&gapMember) && gapCovered && gapMember &&
            probe.editGroupForObject(*gapMember)==group,"the gap resolves to the same editable unit as the painted members");
        probe.changeSelection(multiple,third,true,false,true);
        probe.leftPointerSelection_=probe.makePointerGesture(false);
        probe.leftPointerSelection_.editGroupClick=Probe::EditGroupClick{*group,*gapMember,gap};
        probe.leftPointerSelection_.dragThreshold={2,2};
        require(probe.completeEditGroupClick(third,gap) && probe.selectionManager_.ids()==multiple &&
            probe.completeEditGroupClick(gapMember,{gap.x+3,gap.y}) && probe.selectionManager_.ids()==multiple,
            "a different receiver or drag-threshold motion keeps the prior multiselection");
        require(probe.completeEditGroupClick(gapMember,gap) && probe.selectionManager_.ids()==groupMembers &&
            !probe.input_.clickActive(),"a short click in the same gap selects the whole group without an object action");

        probe.changeSelection({first},first,true,false,true);
        const auto beforeMotion=probe.workspaceSnapshot();
        probe.leftPointerSelection_=probe.makePointerGesture(false);
        InputSystem::PresentedHit memberHit;
        const auto firstHit=probe.hitEditInput(firstPixel,memberHit);
        require(firstHit && probe.sceneManager_.objects()[*firstHit].id==first &&
            probe.sceneManager_.objects()[memberHit.owner].id==first && !probe.hitObject(firstPixel,Probe::Hit::Drag),
            "the painted member receives the press while denying its own drag");
        require(probe.beginSelectedObjectsDrag(first,firstPixel,2,2,probe.selectionManager_.ids(),false) && probe.input_.dragActive() &&
            !probe.sceneManager_.find(first)->object.dragAllowed && !probe.sceneManager_.find(first)->object.dragEnabled &&
            probe.groupDragLocal_.size()==2,"an enabled group admits drag regardless of the member's own drag flags");
        require(probe.moveSelection(probe.input_.moveDrag({firstPixel.x+41,firstPixel.y+25}),false),
            "move the real group gesture");
        const auto moved=probe.worldTransforms(true);
        require(probe.input_.actualDrag() && std::abs(moved->at(first).x-world->at(first).x)>1e-6 &&
            std::abs((moved->at(first).x-world->at(first).x)-(moved->at(second).x-world->at(second).x))<1e-6 &&
            std::abs((moved->at(first).y-world->at(first).y)-(moved->at(second).y-world->at(second).y))<1e-6,
            "both members translate by the same world displacement");
        probe.cancelDrag();
        const auto afterMotion=probe.workspaceSnapshot();
        require(!probe.dragPlacementPrepared_ && SceneEditSystem::sameContent(beforeMotion,afterMotion),
            "canceling a group drag closes placement and restores all accepted scene fields");
        const auto parent=probe.sceneManager_.graph().parent(first);
        require(parent.has_value(),"the group movement fixture has a separate object parent");
        const auto parentPose=probe.sceneManager_.find(*parent)->object;
        const auto beforeCommit=probe.sceneHistory_.acceptedSnapshot();
        probe.leftPointerSelection_=probe.makePointerGesture(false);
        require(probe.beginSelectedObjectsDrag(first,firstPixel,2,2,probe.selectionManager_.ids(),false) &&
            probe.moveSelection(probe.input_.moveDrag({firstPixel.x+41,firstPixel.y+25}),false),
            "move the selected group again for commit and history");
        probe.commitDrag();
        require(probe.sceneHistory_.acceptedSnapshot()->object(*parent)->transform==parentPose,
            "committing a group drag preserves the unrelated parent's saved transform");
        const auto committed=probe.sceneHistory_.acceptedSnapshot();
        require(committed->object(first)->transform.x!=beforeCommit->object(first)->transform.x,
            "group movement enters the native accepted history as an actual change");
        const auto replayGroupMove=[&](bool redo) {
            InteractiveEditMetrics metrics;
            const InteractiveEditMetricScope count(metrics);
            const auto result=probe.applySceneHistory(redo);
            if (SUCCEEDED(result.code)) require(metrics.sceneSynchronizations==1 && probe.editGroupSurfaces_.contains(*group),
                "group movement history submits the restored scene and group surface once");
            return result;
        };
        require(SUCCEEDED(replayGroupMove(false).code) &&
            probe.sceneHistory_.acceptedSnapshot()->object(first)->transform.x==beforeCommit->object(first)->transform.x,
            "one Undo restores the whole group's original position");
        require(SUCCEEDED(replayGroupMove(true).code) &&
            probe.sceneHistory_.acceptedSnapshot()->object(second)->transform.x==committed->object(second)->transform.x,
            "one Redo restores the whole group's new position");
        require(SUCCEEDED(probe.applySceneHistory(false).code),"return to the group creation history entry");
        const auto due=probe.sceneHistory_.interactiveSaveDue(GetTickCount64());
        require(due && !probe.sceneHistory_.nextInteractiveSave(*due-1) && probe.sceneHistory_.nextInteractiveSave(*due),
            "acceptance observes the existing five-second save boundary");
        auto pending=insertObjects(probe.workspaceSnapshot(),probe.editModeSceneScope(),
            std::array{PreparedNode{*probe.sceneHistory_.acceptedSnapshot()->object(first),
                probe.userEditBindings_->editModeSources.at(first)}},
            Placement{scope.owners.at(first),{}, {},ObjectPosition::Normal,SortingLayer::Inventory,false,{},
                probe.editModeAssetPolicy(scope.owners.at(first))->creationScript});
        if (!pending.candidate) throw std::runtime_error("make a late-resource candidate");
        for (auto& object:pending.candidate->objects) if (pending.affected.contains(object.id)) {
            object.basic.image=SavedImage{std::filesystem::path(probe.stateFile_).parent_path().wstring()+L"\\missing-group-test.whasset",64,64};
        }
        require(SUCCEEDED(probe.prepareEditModeChange(std::move(pending))) && probe.pendingEditModeChange_,
            "queue an actual structural resource preparation while the group remains accepted");
        const auto undo=probe.applySceneHistory(false);
        if (FAILED(undo.code)) throw std::runtime_error("Undo before admission failed: "+libraryUtf8(hresultText(undo.code))+
            " "+libraryUtf8(undo.message));
        require(!probe.pendingEditModeChange_,"Undo before admission retires the canceled native preparation");
        require(!probe.editGroupForObject(first) && probe.selectionManager_.ids()==std::set<ObjectId>{first,second},
            "Undo before admission restores the original selection and removes its group");
        require(SUCCEEDED(probe.applySceneHistory(true).code) && probe.editGroupForObject(second)==group &&
            probe.selectionManager_.ids()==std::set<ObjectId>{first,second},"Redo restores the exact group before saving");
        const auto innerBounds=probe.editGroupSurfaces_.at(*group).outline.bounds;
        require(SUCCEEDED(probe.commitEditModeChange(groupObjects(probe.workspaceSnapshot(),
            probe.editModeSceneScope(),{first,second,third}))),"nest the existing group with a third sibling");
        const auto outer=probe.editGroupForObject(third);
        require(outer && outer!=group && probe.editGroupForObject(first)==outer,
            "the presentation resolves a nested member to its outer group");
        const auto& outerBounds=probe.editGroupSurfaces_.at(*outer).outline.bounds;
        const auto thirdPose=probe.worldTransforms(true)->at(third);
        const auto thirdPixel=probe.screen_.toPixels({thirdPose.x,thirdPose.y},thirdPose.monitorId);
        require(outerBounds.left<=innerBounds.left && outerBounds.right>=innerBounds.right &&
            outerBounds.top<=innerBounds.top && outerBounds.bottom>=innerBounds.bottom &&
            outerBounds.left<thirdPixel.x && outerBounds.right>thirdPixel.x &&
            outerBounds.top<thirdPixel.y && outerBounds.bottom>thirdPixel.y,
            "the outer group's native surface contains the inner bounds and the new sibling");
        require(probe.editGroupSelection(first)==multiple && probe.editGroupSelection(third)==multiple,
            "clicking any member projects the newest enclosing group as one unit");
        probe.runEditModeMenu(firstPixel,first,MenuAction::GroupEdit);
        require(probe.editGroupForObject(first)==group && !probe.editGroupForObject(third) &&
            probe.selectionManager_.ids()==groupMembers && probe.selected().id==first,
            "the group shortcut peels off the outer layer and selects the anchor's remaining group");
        probe.runEditModeMenu(firstPixel,first,MenuAction::GroupEdit);
        require(!probe.editGroupForObject(first) && probe.selectionManager_.ids()==std::set<ObjectId>{first},
            "the next shortcut peels off the selected inner layer and selects its anchor");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && probe.editGroupForObject(first)==group &&
            probe.selectionManager_.ids()==groupMembers && SUCCEEDED(probe.applySceneHistory(true).code) &&
            !probe.editGroupForObject(first) && probe.selectionManager_.ids()==std::set<ObjectId>{first},
            "Undo and Redo replay one layer and its exact selection");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && SUCCEEDED(probe.applySceneHistory(false).code) &&
            probe.editGroupForObject(first)==outer && probe.selectionManager_.ids()==multiple,
            "two Undo commands restore both layers with the original whole-group selection");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && probe.editGroupForObject(first)==group &&
            !probe.editGroupForObject(third),"one Undo restores the original group and its native surface");

        const auto gridRoot=std::ranges::find_if(probe.sceneManager_.objects(),[](const auto& object) {
            const auto* grid=object.slotGroup();
            return grid && grid->fixedCells;
        });
        require(gridRoot!=probe.sceneManager_.objects().end(),"load the authored fixed bundle in the inventory fixture");
        const auto bundle=gridRoot->id;
        const auto cell=gridRoot->slotGroup()->cells.begin()->second;
        require(SUCCEEDED(probe.commitEditModeChange(groupObjects(probe.workspaceSnapshot(),
            probe.editModeSceneScope(),{first,second,bundle}))),"join an authored fixed bundle and the existing manual group");
        const auto bundleGroup=probe.editGroupForObject(bundle);
        const std::set<ObjectId> withBundle{first,second,bundle};
        require(bundleGroup && bundleGroup!=group && probe.editGroupDragAnchor(cell)==bundle &&
            probe.editGroupSelection(cell)==withBundle,"a configured cell routes movement and commands to the outer group");
        const auto cellPose=probe.worldTransforms(true)->at(cell);
        const auto cellPixel=probe.screen_.toPixels({cellPose.x,cellPose.y},cellPose.monitorId);
        InputSystem::PresentedHit cellHit{};
        const auto hit=probe.hitEditInput(cellPixel,cellHit);
        require(hit && probe.sceneManager_.objects()[*hit].id==cell,
            "the authored cell keeps the existing permitted individual edit receiver");
        const auto surface=probe.sceneManager_.objects()[cellHit.physical].id;
        const auto clickCell=[&](Point release,std::optional<ObjectId> releasedSurface) {
            probe.leftPointerSelection_=probe.makePointerGesture(false);
            probe.leftPointerSelection_.editGroupClick=Probe::EditGroupClick{*bundleGroup,bundle,cellPixel,
                PublicObjectGroupClickSelection{surface,bundle,cell}};
            probe.leftPointerSelection_.dragThreshold={2,2};
            return probe.completeEditGroupClick(cell,release,releasedSurface);
        };
        probe.changeSelection({third},third,true,false,true);
        require(clickCell({cellPixel.x+3,cellPixel.y},surface) && probe.selectionManager_.ids()==std::set<ObjectId>{third},
            "motion beyond the click threshold preserves the previous selection");
        require(clickCell(cellPixel,std::nullopt) && probe.selectionManager_.ids()==std::set<ObjectId>{third},
            "release outside the pressed surface preserves the previous selection");
        require(clickCell(cellPixel,surface) &&
            probe.selectionManager_.ids()==std::set<ObjectId>{cell} && probe.editGroupSelection(cell)==withBundle,
            "the first plain click opens the bundle's permitted cell without changing its command unit");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && !probe.editGroupForObject(bundle) &&
            SUCCEEDED(probe.applySceneHistory(true).code) && probe.editGroupForObject(cell)==bundleGroup &&
            SUCCEEDED(probe.applySceneHistory(false).code) && probe.editGroupForObject(first)==group,
            "bundle grouping is exactly one Undo and Redo step");
    });
}
void NativeProbeHost::checkPublicBundleSelection(hud::ObjectId first,hud::ObjectId second,hud::ObjectId room,hud::ObjectId detail,
    hud::ObjectId sibling) {
    impl_->invoke([=](hud::Probe& probe,HWND) {
        using namespace hud;
        const auto require=[](bool condition,const char* message) {
            if (!condition) throw std::runtime_error(message);
        };
        auto bindings=std::make_shared<UserEditBindingPlan>();
        bindings->sceneId=probe.workspaceSceneId_;
        for (const auto& object:probe.sceneManager_.objects()) bindings->editWorkspaceMembers.insert(object.id);
        probe.userEditBindings_=std::move(bindings);
        probe.resetSceneInteraction(true);
        probe.objectEditorSuppressed_=true;
        const auto ids=[&](ObjectId group) {
            const auto* root=probe.sceneManager_.find(group);
            require(root && isPublicObjectGroup(*root),"load the isolated public bundle");
            const auto cell=root->slotGroup()->cells.at({0,0});
            const auto objects=probe.sceneManager_.objects();
            const auto& graph=probe.sceneManager_.graph();
            const auto& indices=probe.sceneCache_.hierarchy(objects,graph).indices;
            const auto item=activeSlotItem(objects,graph,indices,cell);
            require(item.has_value(),"load the public bundle's direct Item");
            return std::pair{cell,*item};
        };
        const auto pointFor=[&](ObjectId id) {
            const auto world=probe.worldTransforms(true);
            const auto& pose=world->at(id);
            return probe.screen_.toPixels({pose.x,pose.y},pose.monitorId);
        };
        const auto prepare=[&](ObjectId item,bool add) {
            InputSystem::PresentedHit presented;
            const auto point=pointFor(item);
            bool covered=false;
            const auto hit=probe.hitEditInput(point,presented,&covered);
            const auto objects=probe.sceneManager_.objects();
            if (!hit || objects[*hit].id!=item || objects[presented.physical].id!=item)
                throw std::runtime_error("the prepared pointer must reach Item "+std::to_string(item)+
                    " at "+std::to_string(point.x)+","+std::to_string(point.y)+", admitted="+
                    (hit?std::to_string(objects[*hit].id):"none")+", covered="+std::to_string(covered));
            auto gesture=probe.makePointerGesture(add);
            gesture.publicGroupClick=probe.preparePublicGroupClick(item,item);
            require(gesture.publicGroupClick.has_value(),"prepare a native public-bundle click");
            probe.leftPointerSelection_=std::move(gesture);
        };
        const auto click=[&](ObjectId item,bool add) {
            prepare(item,add);
            require(probe.completePublicGroupClick(item,item),"finish the prepared public-bundle click");
            probe.resetPointerSelectionGestures();
        };

        const auto [firstCell,firstItem]=ids(first);
        const auto [secondCell,secondItem]=ids(second);
        const auto gapFor=[&](ObjectId group) {
            const auto& cells=probe.sceneManager_.find(group)->slotGroup()->cells;
            const auto a=pointFor(cells.at({0,0})),b=pointFor(cells.at({1,0}));
            return Point{(a.x+b.x)/2,(a.y+b.y)/2};
        };
        const auto finishGap=[&](Point origin,Point release,Point threshold=Point{4,4}) {
            auto gesture=probe.makePointerGesture(false);
            const auto target=probe.emptyPublicGroupGapAt(origin);
            require(target.has_value(),"prepare a public-bundle gap click");
            gesture.publicGroupGap=Probe::PublicGroupGapClick{*target,origin};
            gesture.dragThreshold=threshold;
            probe.leftPointerSelection_=std::move(gesture);
            require(probe.completePublicGroupGapClick(release),"finish against the original bundle gap");
            probe.resetPointerSelectionGestures();
        };
        const auto& selected=probe.selectionManager_.ids();
        probe.changeSelection({});
        require(probe.synchronizeScene(),"present the root selection fixture");
        const auto gap=gapFor(first);
        const auto secondGap=gapFor(second);
        require(probe.editorHoverAt(gap).outline==first && probe.editorHoverAt(secondGap).outline==second,
            "both public bundles show gap hover with no selection");
        finishGap(gap,gap);
        require(selected==std::set<ObjectId>{first},"the gap selects its bundle from an empty selection");
        probe.changeSelection({});
        click(firstItem,false);
        require(selected==std::set<ObjectId>{firstItem},"first click selects the admitted Item");
        require(probe.editorHoverAt(gap).outline==first && probe.editorHoverAt(secondGap).outline==second &&
            probe.editorHoverAt(pointFor(firstItem)).outline==firstCell,
            "any bundle can highlight in its gap while the actual Item keeps the existing Slot hover");
        finishGap(gap,{gap.x+9,gap.y});
        require(selected==std::set<ObjectId>{firstItem},"movement past the click threshold does not select the bundle");
        finishGap(gap,pointFor(firstItem),{200,200});
        require(selected==std::set<ObjectId>{firstItem},"releasing over a real Item does not complete a gap click");
        finishGap(gap,gap);
        require(selected==std::set<ObjectId>{first},"releasing in the same empty gap selects the entire bundle");
        click(firstItem,true);
        require(selected==std::set<ObjectId>{firstItem},"Ctrl-click replaces the selected bundle with its Item");
        click(secondItem,true);
        require(selected==std::set<ObjectId>{firstItem,secondItem},"Ctrl-click adds the second bundle's Item directly");
        click(firstItem,true);
        require(selected==std::set<ObjectId>{secondItem},"Ctrl-click toggles an already selected member without disturbing its peer");

        const std::set<ObjectId> movingSelection{firstItem,sibling};
        probe.changeSelection(movingSelection,firstItem,true,false,true,Probe::MultiSelectionIds::ExactExposed);
        const auto beforeMove=probe.worldTransforms(true);
        const auto siblingPoint=pointFor(sibling);
        require(selected==movingSelection && probe.canMoveObject(first) && !probe.canMoveObject(firstItem),
            "the selected Item is independently immovable while its owning bundle can move");
        probe.leftPointerSelection_=probe.makePointerGesture(false);
        require(probe.beginSelectedObjectsDrag(sibling,siblingPoint,2,2,selected,true),
            "the independently selected sibling starts a drag that retains the selection");
        require(probe.moveSelection(probe.input_.moveDrag({siblingPoint.x+31,siblingPoint.y+21})),
            "apply the retained selection drag through the native move path");
        const auto afterMove=probe.worldTransforms(true);
        const auto dx=[&](ObjectId id) { return afterMove->at(id).x-beforeMove->at(id).x; };
        const auto dy=[&](ObjectId id) { return afterMove->at(id).y-beforeMove->at(id).y; };
        const auto followsSibling=[&](ObjectId id) {
            return std::abs(dx(id)-dx(sibling))<0.001 && std::abs(dy(id)-dy(sibling))<0.001;
        };
        const bool exactDragTargets=probe.groupDragLocal_.size()==2 && probe.groupDragLocal_.contains(first);
        const bool movesTogether=std::abs(dx(sibling))>1 && followsSibling(first) && followsSibling(firstItem);
        const bool selectionPreserved=selected==movingSelection;
        probe.cancelDrag();
        if (!exactDragTargets || !movesTogether)
            throw std::runtime_error("selected sibling moved " + std::to_string(dx(sibling)) +
                ", while its selected Item's bundle moved " + std::to_string(dx(first)) + " on X");
        require(selectionPreserved,"moving the owning bundle leaves the original Item selection intact");

        const auto bundleTransform=probe.sceneManager_.find(first)->object;
        auto locked=bundleTransform;
        locked.dragEnabled=false;
        require(probe.sceneManager_.setTransform(first,locked),"disable movement of the selected Item's bundle");
        probe.leftPointerSelection_=probe.makePointerGesture(false);
        require(probe.beginSelectedObjectsDrag(sibling,siblingPoint,2,2,selected,true) &&
            probe.groupDragLocal_.size()==1 && probe.groupDragLocal_.contains(sibling),
            "a locked owning bundle remains excluded from a mixed selection drag");
        probe.cancelDrag();
        require(probe.sceneManager_.setTransform(first,bundleTransform),"restore the bundle movement preference");

        probe.changeSelection({firstItem,secondItem},firstItem,true,false,true,Probe::MultiSelectionIds::ExactExposed);
        require(probe.multiSelectionDragAnchor()==first,
            "the gap of a selection containing only bundle members can use the primary Item's owning bundle");

        probe.changeSelection({});
        prepare(firstItem,false);
        require(probe.leftPointerSelection_.publicGroupClick->target==firstItem &&
            probe.completePublicGroupClick(std::nullopt,std::nullopt) && selected.empty(),
            "a gesture ending as a drag or an outside release does not apply its captured click");
        probe.resetPointerSelectionGestures();
        click(firstItem,false);
        require(selected==std::set<ObjectId>{firstItem},"the Item remains the direct target after clearing the selection");

        const auto a=pointFor(firstCell),b=pointFor(secondCell);
        const Point start{std::min(a.x,b.x)-7,std::min(a.y,b.y)-7};
        const Point finish{std::max(a.x,b.x)+7,std::max(a.y,b.y)+7};
        const auto beginMarquee=[&](Point origin,bool add) {
            probe.leftPointerSelection_=probe.makePointerGesture(add);
            probe.beginMarquee(origin,add,true);
        };
        const auto picksBothBundlesMembers=[&](const std::set<ObjectId>& preview) {
            return !preview.contains(first) && !preview.contains(second) &&
                (preview.contains(firstCell) || preview.contains(firstItem)) &&
                (preview.contains(secondCell) || preview.contains(secondItem));
        };
        probe.changeSelection({});
        beginMarquee({gap.x-4,gap.y-4},false);
        probe.selectMarquee({gap.x+4,gap.y+4});
        require(probe.selectionManager_.marqueePreview()==std::set<ObjectId>{},
            "a marquee touching only the gap picks no objects");
        probe.cancelDrag();

        beginMarquee(start,false);
        probe.selectMarquee(finish);
        const auto initial=probe.selectionManager_.marqueePreview();
        require(initial && picksBothBundlesMembers(*initial),"a first marquee picks members of both bundles");
        probe.changeSelection({first},first,true,false,true);
        probe.selectMarquee(finish);
        require(probe.selectionManager_.marqueePreview()==initial,
            "a selection change during the marquee leaves its picks unchanged");
        probe.cancelDrag();

        probe.changeSelection({sibling},sibling,true,false,true);
        beginMarquee(start,true);
        probe.selectMarquee(finish);
        const auto& withSibling=probe.selectionManager_.marqueePreview();
        require(withSibling && withSibling->contains(sibling) && picksBothBundlesMembers(*withSibling),
            "an additive marquee retains the unrelated selection and picks members of both bundles");
        probe.cancelDrag();

        probe.changeSelection({first},first,true,false,true);
        beginMarquee({b.x-7,b.y-7},true);
        probe.selectMarquee({b.x+7,b.y+7});
        const auto& additive=probe.selectionManager_.marqueePreview();
        require(additive && (additive->contains(secondCell) || additive->contains(secondItem)) &&
            std::ranges::all_of(*additive,[&](ObjectId id) { return id==first || id==secondCell || id==secondItem; }) &&
            additive->contains(first),"an additive marquee selects only the touched cell or Item and retains the untouched bundle");
        probe.cancelDrag();

        probe.changeSelection({first},first,true,false,true);
        beginMarquee(start,true);
        probe.selectMarquee(finish);
        const auto& preview=probe.selectionManager_.marqueePreview();
        require(preview && picksBothBundlesMembers(*preview),
            "an additive marquee replaces the selected bundle with its touched members");
        probe.cancelDrag();

        probe.changeSelection({firstItem},firstItem,true,false,true,Probe::MultiSelectionIds::ExactExposed);
        beginMarquee({b.x-7,b.y-7},false);
        probe.changeSelection({});
        probe.selectMarquee({b.x+7,b.y+7});
        const auto& fromMember=probe.selectionManager_.marqueePreview();
        require(fromMember && !fromMember->contains(first) && !fromMember->contains(second) &&
            (fromMember->contains(secondCell) || fromMember->contains(secondItem)),
            "a plain marquee picks members even when the previous Item selection is cleared");
        probe.cancelDrag();

        probe.changeSelection({first},first,true,false,true);
        prepare(firstItem,false);
        const auto* content=probe.sceneManager_.find(detail);
        require(content && probe.switchDetailScene(probe.detailSceneInput(detail_scene::TransitionSource::AppSettings),content->name) &&
            probe.activeDetailSceneId()==detail && !probe.leftPointerSelection_.active && selected.empty(),
            "a detail scene transition clears the old selection and its unfinished gesture");
        const auto roomItem=ids(room).second;
        const auto roomGap=gapFor(room);
        require(probe.editorHoverAt(roomGap).outline==room,"an unselected detail-scene bundle can highlight in its gap");
        click(roomItem,false);
        require(selected==std::set<ObjectId>{roomItem},"the first detail-scene click selects the Item directly");
        InputSystem::PresentedHit detailBackground;
        bool detailCovered=false;
        require(!probe.hitEditInput(roomGap,detailBackground,&detailCovered) && detailCovered &&
            probe.isDetailSceneBackdrop(probe.sceneManager_.objects()[detailBackground.physical].id),
            "normal hit testing still sees the registered backdrop behind the detail gap");
        finishGap(roomGap,roomGap);
        require(selected==std::set<ObjectId>{room},"the gap click selects the detail-scene bundle");
        require(probe.switchDetailScene(probe.detailSceneInput(detail_scene::TransitionSource::AppSettings),{}) &&
            !probe.activeDetailSceneId() && selected.empty(),"closing the detail scene clears the selection");
        click(firstItem,false);
        require(selected==std::set<ObjectId>{firstItem},"returning to the root still allows direct Item selection");

        auto grouped=probe.workspaceSnapshot();
        auto edits=edit_mode::readSceneEdits(grouped.libraryMetadata);
        edits.groups.emplace("bundle-marquee-sibling",edit_mode::EditGroup{{first,sibling},true});
        edit_mode::writeSceneEdits(grouped,edits);
        const auto groupedSnapshot=SceneSnapshot::fromState(grouped);
        const auto peer=pointFor(sibling);
        const PixelRect withPeer{int(std::min(a.x,peer.x))-7,int(std::min(a.y,peer.y))-7,
            int(std::max(a.x,peer.x))+7,int(std::max(a.y,peer.y))+7};
        beginMarquee({double(withPeer.left),double(withPeer.top)},true);
        const auto picked=[&] {
            struct RestoreSnapshot {
                const SceneSnapshot*& presentation;
                const SceneSnapshot* previous;
                ~RestoreSnapshot() { presentation=previous; }
            } restore{probe.editModePresentationSnapshot_,std::exchange(probe.editModePresentationSnapshot_,groupedSnapshot.get())};
            return probe.marqueeSelection(withPeer,*probe.worldTransforms());
        }();
        require(picked && picked->contains(sibling) && (picked->contains(firstCell) || picked->contains(firstItem)) &&
            !picked->contains(first),"expanding the manual group's sibling keeps the bundle's admitted members");
        probe.cancelDrag();

        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        auto editorBindings=std::make_shared<UserEditBindingPlan>(*probe.userEditBindings_);
        editorBindings->editModeSources=accepted->editModeEdits().objects;
        for (const auto& [id,origin]:editorBindings->editModeSources)
            editorBindings->editModeOwners.emplace(id,origin.instanceId);
        auto policy=std::make_shared<edit_mode::InstancePolicy>();
        const auto& source=editorBindings->editModeSources.at(first);
        policy->assetId=source.source.assetId;
        policy->revision=source.source.revision;
        edit_mode::PrefabDefinition bundle;
        bundle.id=source.source.prefabId;
        bundle.components={edit_mode::PrefabComponent::ObjectGroup};
        bundle.objectGroup=edit_mode::ObjectGroupPrefab{{"bubble-slot","image-object"},"bubble-slot"};
        edit_mode::PrefabDefinition slot;
        slot.id="bubble-slot";
        slot.name={L"슬롯",L"Slot"};
        slot.components={edit_mode::PrefabComponent::Slot};
        edit_mode::PrefabDefinition image;
        image.id="image-object";
        image.name={L"이미지",L"Image"};
        image.components={edit_mode::PrefabComponent::Image};
        policy->declaration.prefabs={std::move(bundle),std::move(slot),std::move(image)};
        editorBindings->editModePolicies.emplace(source.instanceId,std::move(policy));
        probe.userEditBindings_=std::move(editorBindings);
        const auto project=[&](std::set<ObjectId> selection,bool groupMembers=false) {
            probe.changeSelection(selection,*selection.begin(),true,false,true,Probe::MultiSelectionIds::ExactExposed);
            probe.objectEditorIds_=std::move(selection);
            probe.objectEditorGroupMembers_=groupMembers;
            return probe.objectEditorProjection();
        };
        const auto fields=[](const nlohmann::json& rows) {
            std::set<std::string> result;
            for (const auto& row:rows) result.insert(row.at("field").get<std::string>());
            return result;
        };
        const auto mixed=project({first,sibling});
        require(mixed.at("emptyView")=="" && mixed.at("layoutByTarget").empty() &&
            fields(mixed.at("transformRows"))==std::set<std::string>{"object.x","object.y","object.rotation"},
            "a bundle and image with no shared declared layout still project common scene position and rotation");
        SceneTransformEditRequest align;
        align.field=ProjectProperty::X;
        align.value=410;
        const auto& graph=probe.sceneManager_.graph();
        const auto aligned=planSceneTransformEdit(*accepted,graph,
            objectEditorTransformTargets(*probe.userEditBindings_,*accepted,{first,sibling},{}),align);
        require(aligned.objects.size()==2 && std::ranges::all_of(aligned.objects,[&](const auto& replacement) {
            return replacement.transform.x==align.value && replacement.transform.y==accepted->object(replacement.id)->transform.y;
        }),"a common X edit aligns both root objects and preserves each Y coordinate");

        const auto commonRoots=project({first,second});
        require(commonRoots.value("groupMembersAvailable",false) &&
            fields(commonRoots.at("rows"))==std::set<std::string>{"objectGroup.countX","objectGroup.countY",
                "objectGroup.spaceX","objectGroup.spaceY"} &&
            commonRoots.at("objectGroupPrefab").at("options").size()==2 &&
            fields(commonRoots.at("transformRows"))==fields(mixed.at("transformRows")),
            "two public bundles project common grid settings and their own transforms");
        const auto rootIds=std::set<ObjectId>{first,second};
        const auto converted=probe.planObjectEditorCommonGroupEdit("objectGroup.prefabType","image-object");
        require(converted.candidate && converted.selection==rootIds && converted.holdObjectEditor,
            "common member-type conversion prepares both selected bundles together");
        const auto asImages=SceneSnapshot::fromState(*converted.candidate);
        require(std::ranges::all_of(rootIds,[&](ObjectId id) {
            const auto& before=*accepted->object(id)->custom.objectGroup;
            const auto& after=*asImages->object(id)->custom.objectGroup;
            return after.cells==before.cells && after.publicPrefab->prefabId=="image-object" &&
                std::ranges::all_of(after.cells,[&](const auto& cell) {
                    const auto* member=asImages->object(cell.second);
                    return member && member->basic.image && !member->custom.slot;
                });
        }),"the two managed grids keep their cell IDs while receiving the common new type");
        auto grid=probe.planObjectEditorCommonGroupEdit("objectGroup.countX",1);
        require(grid.candidate && grid.selection==rootIds && grid.groupSession &&
            probe.sceneHistory_.acceptedSnapshot()==accepted,
            "common resize prepares one candidate and keeps the accepted scene and root selection");
        const auto shrunk=SceneSnapshot::fromState(*grid.candidate);
        require(std::ranges::all_of(rootIds,[&](ObjectId id) {
            const auto& before=*accepted->object(id)->custom.objectGroup;
            const auto& after=*shrunk->object(id)->custom.objectGroup;
            return after.countX==1 && after.countY==before.countY && after.templateId==before.templateId &&
                after.cells.at({0,0})==before.cells.at({0,0}) && !shrunk->object(before.cells.at({1,0}));
        }),"both grids are resized in the same candidate with stable IDs for retained cells");
        const auto editedMembers=project(rootIds,true);
        require(editedMembers.at("editScope")=="groupMembers" && editedMembers.at("selectionIds")==commonRoots.at("selectionIds") &&
            editedMembers.value("slotEditor",false) && editedMembers.at("editorDisplayTargets").size()==4 &&
            editedMembers.at("editorItemTargets").size()==4 && !editedMembers.contains("objectGroupPrefab"),
            "the member scope resolves current slots and launch objects while retaining the raw bundle selection");
        project(rootIds);
        const auto undo=probe.sceneHistory_.undoCount();
        require(SUCCEEDED(probe.commitEditModeChange(std::move(grid))) && probe.sceneHistory_.undoCount()==undo+1 &&
            probe.selectionManager_.ids()==rootIds,"accept the common grid edit with a single Undo and unchanged selection");
        require(SUCCEEDED(probe.applySceneHistory(false).code) && std::ranges::all_of(rootIds,[&](ObjectId id) {
            return probe.sceneHistory_.acceptedSnapshot()->object(id)->custom.objectGroup->cells==
                accepted->object(id)->custom.objectGroup->cells;
        }),"one Undo restores both actual grids");
    });
}

void NativeProbeHost::checkStaggeredShow(hud::ObjectId parent,hud::ObjectId item,hud::ObjectId child) {
    impl_->invoke([=](hud::Probe& probe,HWND) {
        using namespace std::chrono_literals;
        const auto require=[](bool value,const char* message) {
            if (!value) throw std::runtime_error(message);
        };
        require(probe.isolatedDesktopForTests_ && !probe.editingMode() && !probe.restoring_ && probe.renderer_,
            "staggered Show requires a settled, isolated renderer");
        const auto visual=[&](hud::ObjectId id) -> const hud::PresentationVisual* {
            const auto visuals=probe.renderer_->presentationVisuals();
            const auto entry=std::find_if(visuals.begin(),visuals.end(),[id](const auto& value) {
                return value.objectId==id && value.part==0;
            });
            return entry==visuals.end()?nullptr:&*entry;
        };
        const auto visible=[&](hud::ObjectId id) {
            const auto* entry=visual(id);
            return entry && entry->opacity>0;
        };
        require(!visual(parent) && !visual(item) && !visual(child),"inactive tree has no admitted image visuals");
        const auto* root=probe.sceneManager_.find(parent);
        require(root && !root->object.active,"staggered Show fixture has an inactive parent");
        auto pose=root->object;
        pose.active=true;
        require(probe.sceneManager_.setTransform(parent,pose),"activate the isolated Show tree");
        probe.sceneCache_.invalidateObject(parent);
        const auto world=probe.worldTransforms();
        require(bool(world),"resolve the active tree's world transforms");
        const auto hitsAtSettledCenter=[&](hud::ObjectId id) {
            const auto& base=world->at(id);
            const auto screenPoint=probe.screen_.toPixels({base.x,base.y},base.monitorId);
            const auto hit=probe.hitObject(screenPoint,hud::Probe::Hit::LeftClick);
            return hit && probe.sceneManager_.objects()[*hit].id==id;
        };
        // Snap-to-target scale steps finish at each sampled onset. A full
        // synchronization on the real clock cannot rewind finished channels.
        auto& presentation=probe.presentation_;
        const auto start=hud::ScenePresentation::Clock::now()+1h;
        presentation.synchronize(probe.sceneManager_.objects(),probe.sceneManager_.graph(),probe.sceneCache_,
            *world,probe.restorePendingRoots_,start);
        require(probe.synchronizeScene(),"prepare the initial registry with the Show tree at scale zero");
        const auto counters=probe.renderer_->presentationCounters();
        const auto recompositions=probe.renderCompositions_.recompositions();
        for (const auto offset:{16ms,32ms}) {
            require(presentation.advance(start+offset) && presentation.changes().transform &&
                !presentation.changes().lifetime && !visual(parent) && !visual(item) && !visual(child),
                "changing opacity before scale onset queues unadmitted images without changing lifetime");
            require(probe.patchPresentationVisuals(),"zero-scale images must not force full scene composition");
            require(!hitsAtSettledCenter(parent) && !hitsAtSettledCenter(item) && !hitsAtSettledCenter(child),
                "the collapsed parent and descendants cannot receive a click during the delay");
        }
        const auto delayed=probe.renderer_->presentationCounters();
        require(delayed.batches==counters.batches+2 && delayed.fullSubmissions==counters.fullSubmissions &&
            delayed.registryRebuilds==counters.registryRebuilds && probe.renderCompositions_.recompositions()==recompositions,
            "the delayed frames use two retained batches with zero full compositions or registry rebuilds");
        require(presentation.advance(start+66ms) && !probe.patchPresentationVisuals(),
            "the parent's first positive scale requests full visual admission");
        require(probe.synchronizeScene() && visible(parent) && !visual(item) && !visual(child),
            "full synchronization admits the parent while the delayed Item subtree stays collapsed");
        require(hitsAtSettledCenter(parent) && !hitsAtSettledCenter(item) && !hitsAtSettledCenter(child),
            "the parent's first positive sample admits only its own input");
        require(presentation.advance(start+116ms) && !probe.patchPresentationVisuals(),
            "the Item's first positive scale requests admission for the newly visible subtree");
        require(probe.synchronizeScene() && visible(parent) && visible(item) && visible(child) && !presentation.animating(),
            "the Item and its child acquire visuals and settle without continuing frame work");
        const auto& objects=probe.sceneManager_.objects();
        const auto& indices=probe.sceneCache_.hierarchy(objects,probe.sceneManager_.graph()).indices;
        for (const auto id:{parent,item,child}) {
            const auto& base=world->at(id);
            const auto index=indices.at(id);
            const auto atSavedPose=[&](const hud::Object& pose) {
                return pose.x==base.x && pose.y==base.y && pose.scale==base.scale && pose.rotation==base.rotation;
            };
            require(hitsAtSettledCenter(id) && atSavedPose(presentation.transform(index,base)) &&
                atSavedPose(presentation.inputTransform(index,base)),
                "the settled tree receives clicks at the saved display and input poses");
        }
    });
}
hud::ProbeState NativeProbeHost::acceptedScene() const {
    return impl_->invoke([](hud::Probe& probe,HWND) {
        const auto accepted=probe.sceneHistory_.acceptedSnapshot();
        if (!accepted) throw std::runtime_error("isolated accepted scene missing");
        return accepted->materialize();
    });
}
void NativeProbeHost::checkStudioValidationLifecycle() {
    if (!until([&] { return impl_->invoke([](hud::Probe& probe,HWND) { return probe.libraryInitialized_; }); },20000))
        throw std::runtime_error("validation lifecycle fixture needs an initialized library");
    impl_->invoke([](hud::Probe& probe,HWND window) {
        const auto require=[](bool pass,const char* description) { if (!pass) throw std::runtime_error(description); };
        require(!probe.studioValidationLive() && !probe.settingsTabs_ && !probe.telemetry_ &&
            !IsWindowVisible(window) && IsWindowEnabled(window),"normal startup keeps the enabled message hub hidden without panel or telemetry");
        probe.openStudioValidation();
        require(probe.studioValidationOpen_ && probe.studioValidationLive() && probe.settingsTabs_,"on-demand verification creates live panels");
        const auto tabs=probe.settingsTabs_;
        probe.status(L"Validation before hiding");
        const auto before=windowText(probe.statusLabel_);
        require(before.find(L"Validation before hiding")!=std::wstring::npos,"open verification displays the live status");
        probe.controlsMessage(WM_CLOSE,0,0);
        require(!probe.studioValidationOpen_ && !probe.studioValidationLive() && !probe.closing_ && IsWindowEnabled(window),
            "verification window close keeps the HUD and its message hub active");
        probe.status(L"Validation after hiding");
        require(windowText(probe.statusLabel_)==before,"hidden verification receives no status refresh");
        probe.openStudioValidation();
        require(probe.studioValidationOpen_ && probe.settingsTabs_==tabs &&
            windowText(probe.statusLabel_).find(L"Validation after hiding")!=std::wstring::npos,
            "reopened verification reuses controls and reads current state");
        probe.hideStudioValidation();
    });
}
hud::ProjectEditResult NativeProbeHost::interactiveHistory(bool redo) {
    return impl_->invoke([redo](hud::Probe& probe,HWND) {return probe.applySceneHistory(redo);});
}
void NativeProbeHost::flushInteractive() {
    impl_->invoke([](hud::Probe& probe,HWND) {probe.queueInteractiveSave(true);});
}
bool NativeProbeHost::beginObjectDrag(hud::ObjectId id) {
    return impl_->invoke([id](hud::Probe& probe,HWND) {
        probe.cancelDrag();
        const auto* object=probe.sceneManager_.find(id); if (!object || !probe.canMoveObject(id)) return false;
        const auto thresholdWidth=static_cast<int>(object->object.width);
        const auto thresholdHeight=static_cast<int>(object->object.height);
        probe.changeSelection({id},id,false,false);
        return probe.beginSelectedObjectsDrag(id,{0,0},thresholdWidth,thresholdHeight,
            probe.selectionManager_.ids(),false);
    });
}
bool NativeProbeHost::moveObjectDrag(double x,double y,bool shift) {
    return impl_->invoke([=](hud::Probe& probe,HWND) {
        if (!probe.input_.dragActive()) return false;
        return probe.moveSelection(probe.input_.moveDrag({x,y}),shift);
    });
}
void NativeProbeHost::cancelObjectDrag() {
    impl_->invoke([](hud::Probe& probe,HWND) {probe.cancelDrag();});
}
void NativeProbeHost::followSceneSelection(hud::ObjectId id) {
    impl_->invoke([id](hud::Probe& probe,HWND) {
        probe.changeSelection({id},id,true,false,true);
        if (!probe.hasSelection() || probe.selected().id!=id) throw std::runtime_error("isolated scene selection target unavailable");
        probe.followSceneSelection();
    });
}
void NativeProbeHost::inspect(hud::ObjectId id) {
    impl_->invoke([&](hud::Probe&,HWND controls) {
        const auto tree=GetDlgItem(controls,hud::ProjectStatusPanel::treeId);
        std::vector<HTREEITEM> pending;
        if (const auto first=TreeView_GetRoot(tree)) pending.push_back(first);
        while (!pending.empty()) {
            const auto item=pending.back(); pending.pop_back();
            TVITEMW value{}; value.mask=TVIF_PARAM; value.hItem=item;
            if (!TreeView_GetItem(tree,&value)) throw std::runtime_error("native status tree row");
            if (static_cast<hud::ObjectId>(value.lParam)==id) { TreeView_SelectItem(tree,item); return; }
            if (const auto next=TreeView_GetNextSibling(tree,item)) pending.push_back(next);
            if (const auto child=TreeView_GetChild(tree,item)) pending.push_back(child);
        }
        throw std::runtime_error("native status object not listed");
    });
}
std::wstring NativeProbeHost::details() const { return windowText(GetDlgItem(controls(),hud::ProjectStatusPanel::detailsId)); }
bool NativeProbeHost::waitStopped(unsigned timeout) const {
    return until([&] { return impl_->stopped.load(); },timeout);
}
bool NativeProbeHost::close() {
    if (!impl_->thread.joinable()) return true;
    bool completionReleased=true;
    if (!impl_->stopped) {
        try { completionReleased=impl_->releaseCompletion(); }
        catch (...) { completionReleased=false; }
        impl_->shutdownRequested=true;
    }
    // The UI thread and its pending saves still own Impl until the thread exits.
    impl_->thread.join();
    impl_->completionOwner.reset();
    return !impl_->failure && completionReleased;
}
}
