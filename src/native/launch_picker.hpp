#pragma once
#include "launch.hpp"
#include <memory>
#include <span>
#include <string_view>
namespace hud {
struct InstalledApplication {
    std::wstring name;
    std::vector<unsigned char> shellId;
};
struct ApplicationCatalog {
    HRESULT code{S_OK};
    std::vector<InstalledApplication> apps;
};
ApplicationCatalog enumerateApplications(std::stop_token stop = {});

class ApplicationPickerWorker {
public:
    static constexpr std::size_t iconBatchLimit=16;
    struct Icon { std::size_t index; std::string source; };
    struct Result {
        std::uint64_t ticket{};
        bool listing{};
        std::shared_ptr<const ApplicationCatalog> catalog;
        std::vector<Icon> icons;
    };
    ApplicationPickerWorker(HWND owner,UINT readyMessage);
    ~ApplicationPickerWorker();
    std::shared_ptr<const ApplicationCatalog> open(std::uint64_t ticket);
    bool requestIcons(std::uint64_t ticket,std::shared_ptr<const ApplicationCatalog> catalog,
        std::vector<std::size_t> indices);
    void cancelView() noexcept;
    void resetCatalog() noexcept;
    std::optional<Result> take();
private:
    struct Work {
        std::uint64_t ticket;
        std::stop_token stop;
        std::shared_ptr<const ApplicationCatalog> catalog;
        std::vector<std::size_t> indices;
    };
    void cancelViewLocked() noexcept;
    void run(std::stop_token stopping);
    HWND owner_{};
    UINT readyMessage_{};
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::stop_source catalogStop_{std::nostopstate};
    std::shared_ptr<const ApplicationCatalog> catalog_;
    std::stop_source viewStop_{std::nostopstate};
    std::uint64_t activeTicket_{};
    bool busy_{};
    std::optional<Work> pending_;
    std::optional<Result> result_;
    std::jthread worker_;
};

struct LaunchPickerResult {
    HRESULT code{S_OK};
    std::optional<LaunchAction> action;
};
struct LaunchObjectChoice {
    std::uint64_t id{};
    std::wstring label;
};
LaunchPickerResult chooseLaunchTarget(HWND owner, HWND button, bool includeFavorites = true,
    std::span<const LaunchObjectChoice> objects = {}, const LaunchAction* current = nullptr,
    bool includeDirectText = false);
LaunchPickerResult chooseExternalLaunchTarget(HWND owner,std::string_view type);
}
