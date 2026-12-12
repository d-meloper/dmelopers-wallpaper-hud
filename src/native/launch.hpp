#pragma once
#include <windows.h>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace hud {
enum class LaunchType { Text, File, Folder, Application, Object, DetailScene };
struct LaunchAction {
    std::wstring path;
    bool confirmBeforeRun{};
    LaunchType type{LaunchType::Text};
    std::vector<unsigned char> shellId;
    bool operator==(const LaunchAction&) const = default;
};
struct LaunchCommand {
    std::wstring target, arguments;
    bool rainmeterBang{};
};
struct LaunchPlan {
    std::vector<LaunchCommand> commands;
    std::wstring error;
};
// Parsing and Shell work run on the launch worker, never the input thread.
LaunchPlan parseLaunchPath(const std::wstring& path);
HRESULT sendRainmeterBang(const std::wstring& bang, HWND receiver = nullptr);
struct LaunchResult {
    std::uint64_t objectId{};
    HRESULT code{S_OK};
    unsigned accepted{}, total{};
    std::wstring error;
};
LaunchResult executeLaunch(std::uint64_t id, const std::wstring& path);
LaunchResult executeLaunch(std::uint64_t id, const LaunchAction& action);

class LaunchService {
public:
    LaunchService(HWND window, UINT ready, UINT stopped);
    ~LaunchService();
    bool submit(std::uint64_t id, LaunchAction action);
    std::optional<LaunchResult> take();
    void stop();
private:
    void run(std::stop_token token);
    HWND window_;
    UINT ready_, stopped_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<std::pair<std::uint64_t, LaunchAction>> pending_;
    std::optional<LaunchResult> result_;
    bool busy_{}, stopping_{};
    std::jthread worker_;
};
}
