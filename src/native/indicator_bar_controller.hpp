#pragma once
#include <windows.h>
#include "native/domains/scene/scene_object.hpp"
#include "native/domains/animation/animation_system.hpp"
#include "systems/system_resource_system.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <thread>
#include <cstdint>

namespace hud {

inline double indicatorBarFraction(const IndicatorBarComponent& bar,
    const SystemResourceSnapshot* sample) {
    if (bar.source==IndicatorBarSource::Manual) {
        const auto usage=bar.manualPercent/100.0;
        return bar.valueMode==IndicatorBarValueMode::Remaining?1-usage:usage;
    }
    if (!sample) return -1;
    const auto* reading=bar.source==IndicatorBarSource::Cpu?&sample->cpu:
        bar.source==IndicatorBarSource::Gpu?&sample->gpu:
        bar.source==IndicatorBarSource::Ram?&sample->ram:
        bar.source==IndicatorBarSource::Disk?&sample->disk:&sample->battery;
    const auto value=bar.valueMode==IndicatorBarValueMode::Remaining?reading->remaining():reading->usage;
    return std::isfinite(value) && value>=0 && value<=1?value:-1;
}

inline double indicatorBarCellFill(double fraction,std::size_t index,std::size_t count,IndicatorBarDirection direction) {
    if (fraction<0 || !count || index>=count) return 0;
    const auto fromEnd=direction==IndicatorBarDirection::RightToLeft?count-1-index:index;
    return std::clamp(double(count)*fraction-double(fromEnd),0.0,1.0);
}

// Runtime presentation only: one value drives every cell in the bar.
struct IndicatorBarDisplay {
    using Clock=ScalarTransition::Clock;
    static constexpr auto duration=std::chrono::milliseconds(1000);
    ScalarTransition transition;
    bool transitioning() const { return transition.running(); }
    void snap(double value) { transition.snap(value); }
    double moveTo(double next,TransitionProfile style,Clock::time_point now) {
        return transition.moveTo(next,style,now);
    }
};

// Snapshot keys preserve the scene owner's per-drive lookup. Only the readings
// actually used by presented bars are collected during the worker tick.
struct IndicatorBarSampleRequest {
    bool shared{};
    std::set<std::wstring> snapshotDrives,diskDrives;
    bool cpu{},gpu{},ram{},battery{};
    void include(IndicatorBarSource source,std::wstring_view drive) {
        if (source==IndicatorBarSource::Manual) return;
        snapshotDrives.emplace(drive);
        switch (source) {
        case IndicatorBarSource::Cpu: shared=cpu=true;break;
        case IndicatorBarSource::Gpu: shared=gpu=true;break;
        case IndicatorBarSource::Ram: shared=ram=true;break;
        case IndicatorBarSource::Battery: shared=battery=true;break;
        case IndicatorBarSource::Disk: diskDrives.emplace(drive);break;
        default: break;
        }
    }
    bool empty() const { return snapshotDrives.empty(); }
    bool operator==(const IndicatorBarSampleRequest&) const = default;
};

template<class ResourceSampler>
std::map<std::wstring,SystemResourceSnapshot> sampleIndicatorBarResources(
    ResourceSampler& sampler,const IndicatorBarSampleRequest& request,std::stop_token stop={}) {
    std::map<std::wstring,SystemResourceSnapshot> samples;
    if (request.empty() || stop.stop_requested()) return samples;
    SystemResourceSnapshot shared;
    if (request.shared) {
        if constexpr (requires { sampler.sampleSelected(request.cpu,request.gpu,request.ram,request.battery); }) {
            shared=(request.cpu || request.gpu || request.ram || request.battery)?
                sampler.sampleSelected(request.cpu,request.gpu,request.ram,request.battery):
                sampler.sampleShared();
        } else shared=sampler.sampleShared();
    }
    for (const auto& drive:request.snapshotDrives) {
        if (stop.stop_requested()) break;
        auto snapshot=shared;
        if (request.diskDrives.contains(drive)) snapshot.disk=sampler.sampleDisk(drive);
        samples.emplace(drive,std::move(snapshot));
    }
    return samples;
}

// A single scene-owned sampler. It never reads or writes the scene; the owner
// copies drive requests in and takes complete snapshots on its UI thread.
class IndicatorBarSampler {
public:
    IndicatorBarSampler(HWND window,UINT ready) : window_(window),ready_(ready),worker_([this](std::stop_token stop){run(stop);}) {}
    ~IndicatorBarSampler() { stop(); }
    IndicatorBarSampler(const IndicatorBarSampler&)=delete;
    IndicatorBarSampler& operator=(const IndicatorBarSampler&)=delete;
    struct Result {
        std::uint64_t generation{};
        std::map<std::wstring,SystemResourceSnapshot> samples;
    };
    void request(IndicatorBarSampleRequest request,std::uint64_t generation) {
        if (request.empty()) return;
        std::lock_guard lock(mutex_);
        queued_=Request{std::move(request),generation};
        wake_.notify_all();
    }
    std::optional<Result> take() {
        std::lock_guard lock(mutex_);
        auto result=std::move(latest_);latest_.reset();return result;
    }
    void stop() {
        worker_.request_stop();wake_.notify_all();
        if (worker_.joinable()) worker_.join();
    }
private:
    void run(std::stop_token stop) {
        SystemResourceSystem sampler;
        std::unique_lock lock(mutex_);
        while (!stop.stop_requested()) {
            wake_.wait(lock,[&]{return stop.stop_requested() || queued_.has_value();});
            if (stop.stop_requested()) break;
            auto request=std::move(*queued_);queued_.reset();
            lock.unlock();
            auto samples=sampleIndicatorBarResources(sampler,request.resources,stop);
            lock.lock();
            if (stop.stop_requested()) break;
            latest_=Result{request.generation,std::move(samples)};
            PostMessageW(window_,ready_,0,0);
        }
    }
    struct Request { IndicatorBarSampleRequest resources;std::uint64_t generation{}; };
    HWND window_{};UINT ready_{};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Request> queued_;
    std::optional<Result> latest_;
    std::jthread worker_;
};
}
