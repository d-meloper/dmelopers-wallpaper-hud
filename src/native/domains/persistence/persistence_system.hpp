#pragma once

#include "probe_state.hpp"
#include <windows.h>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace hud {

class SceneSnapshot;

// Owns the existing scene codec admission and single coalescing save worker.
class PersistenceSystem {
public:
    enum class Notification { Loaded, Saved, Stopped };
    using Notify=std::function<void(Notification)>;
    using BeforeWrite=std::function<HRESULT(const ProbeState&)>;
    using AfterLoad=std::function<void(const std::filesystem::path&,ProbeState&,std::stop_token)>;
    PersistenceSystem(HWND window,UINT loaded,UINT saved,UINT stopped,std::filesystem::path path = {},AfterLoad afterLoad={});
    explicit PersistenceSystem(std::filesystem::path path,Notify notify={},BeforeWrite beforeWrite={},AfterLoad afterLoad={});
    ~PersistenceSystem();
    std::optional<ProbeStateLoad> takeLoad();
    std::optional<ProbeStateSave> takeSave();
    std::uint64_t request(ProbeState state);
    std::uint64_t requestPrepared(ProbeState state,std::vector<unsigned char> bytes);
    // Admission only takes immutable ownership. Flattening, validation and the
    // complete disk codec run on the single worker, never on the input thread.
    std::uint64_t requestSnapshot(std::shared_ptr<const SceneSnapshot> snapshot);
    // A successful library transaction is another authorized writer. This
    // admits only its exact durable identity; it performs no caller-side I/O.
    void acknowledgeDurable(std::string sceneId,std::uint64_t generation);
    bool idle() const;
    void stop();
private:
    void run(std::stop_token stop);
    std::uint64_t enqueue(ProbeState state,std::vector<unsigned char> bytes,
        std::shared_ptr<const SceneSnapshot> snapshot={});
    Notify notify_;
    BeforeWrite beforeWrite_;
    AfterLoad afterLoad_;
    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<ProbeStateLoad> load_;
    std::deque<ProbeStateSave> saves_;
    struct SaveJob {
        std::uint64_t sequence{}; ProbeState state; std::vector<unsigned char> bytes;
        std::shared_ptr<const SceneSnapshot> snapshot;
    };
    std::optional<SaveJob> pending_;
    std::uint64_t sequence_{};
    std::size_t admitted_{}; // Includes in-flight, latest and unconsumed results; max 64.
    bool working_{true};
    std::optional<std::pair<std::string,std::uint64_t>> acknowledgedDurable_;
    std::jthread worker_;
};

} // namespace hud
