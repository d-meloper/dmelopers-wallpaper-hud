#pragma once

#include "app_update_feed.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>

namespace hud::app_update {

[[nodiscard]] inline constexpr const wchar_t* installedRegistrationKey(Channel channel) noexcept {
    return channel == Channel::stable ? L"Software\\DMeloper\\WallpaperHUD\\Install" : L"Software\\DMeloper\\WallpaperHUD\\TestInstall";
}

[[nodiscard]] bool isRunningInstalledApplication(Channel channel) noexcept;

struct Transfer {
    std::function<bool()> canceled;
    std::function<void(std::uint64_t)> progress;
    std::function<void()> startingInstaller;
};

class Service;

class Candidate {
public:
    [[nodiscard]] Version version() const noexcept { return watermark_.feed.version; }
    [[nodiscard]] std::uint64_t sizeBytes() const noexcept { return watermark_.feed.asset.sizeBytes; }

private:
    friend class Service;
    explicit Candidate(Watermark watermark);
    Watermark watermark_;
};

class StagedUpdate {
public:
    ~StagedUpdate();
    StagedUpdate(StagedUpdate&&) noexcept;
    StagedUpdate& operator=(StagedUpdate&&) noexcept;

private:
    friend class Service;
    struct Impl;
    explicit StagedUpdate(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

class Handoff {
public:
    ~Handoff();
    Handoff(Handoff&&) noexcept;
    Handoff& operator=(Handoff&&) noexcept;

    // Await the validated BA on a worker before entering the native save barrier.
    void waitReady(std::chrono::milliseconds timeout, const std::function<bool()>& canceled = {});

    // Call from the final installed USER close callback, after the existing
    // durable barrier succeeds. A false result must veto the update shutdown.
    [[nodiscard]] bool permitAfterDurableSave() noexcept;
    [[nodiscard]] bool canceled() const noexcept;
    void cancel() noexcept;

private:
    friend class Service;
    struct Impl;
    explicit Handoff(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

class Service {
public:
    // Use only the compiled channel/version and installed USER roots.
    // No values in this constructor are supplied by the WebView or a feed.
    Service(Policy policy, Version installed, std::filesystem::path releaseRoot, std::filesystem::path cacheRoot);
    [[nodiscard]] std::optional<Candidate> check(const Transfer& transfer = {}) const;
    [[nodiscard]] StagedUpdate stage(const Candidate& candidate, const Transfer& transfer = {}) const;
    [[nodiscard]] Handoff prepareHandoff(StagedUpdate&& staged, const Transfer& transfer = {}) const;

private:
    [[nodiscard]] Watermark refresh(const Transfer& transfer) const;
    void requireInstalled() const;

    Policy policy_;
    Version installed_;
    std::filesystem::path root_;
    std::filesystem::path cache_;
};

} // namespace hud::app_update
