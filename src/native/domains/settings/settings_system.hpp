#pragma once
#include <windows.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace hud {
bool settingsAppearanceDark(std::string_view appearance,bool fallback=false);

// Product-owned host: this window never persists or applies HUD settings itself.
class SettingsSystem {
public:
    using Handler = std::function<void(nlohmann::json)>;
    using WindowChangedHandler = std::function<void()>;
    enum class View { App, ObjectEditor, Message };
    enum class MessageResult { Accepted, Canceled, Unavailable };
    struct Message {
        std::wstring title,body,confirmLabel;
        bool destructive{};
    };
    using MessageCompletion = std::function<void(MessageResult)>;
    SettingsSystem(HINSTANCE instance, HWND owner, std::filesystem::path dataRoot, Handler handler,
        View view=View::App);
    ~SettingsSystem();
    SettingsSystem(const SettingsSystem&) = delete;
    SettingsSystem& operator=(const SettingsSystem&) = delete;
    void preload();
    void open(bool activate=true,const nlohmann::json& loadingSettings=nlohmann::json::object());
    bool showMessage(HWND owner,Message message,const nlohmann::json& settings,MessageCompletion completion={});
    void update(nlohmann::json model);
    void postPresetUploadAck(const nlohmann::json& operation);
    void postThumbnail(const nlohmann::json& event);
    void updateUserEditPatch(nlohmann::json patch);
    void postObjectEditorEvent(nlohmann::json event);
    bool requestObjectEditorClose();
    bool objectEditorClosePending() const;
    bool finishObjectEditorClose(std::string_view token,std::string_view session,std::string_view targetVersion,bool accept);
    void close(bool clearGalleryCache=false);
    bool isOpen() const;
    HWND handle() const;
    void setWindowChangedHandler(WindowChangedHandler handler);
    void setPlacement(std::optional<POINT> clickPosition);
    bool busy() const;
    nlohmann::json navigation() const;
    void restoreNavigation(const nlohmann::json& value);
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

// Environment candidates are separate from scene edits and from the WebView host.
// This queue owns only the in-memory settings transaction; LibraryService remains
// the sole file writer and completion owner.
class SettingsEnvironmentQueue {
public:
    struct Candidate {
        nlohmann::json fields=nlohmann::json::object();
        std::optional<nlohmann::json> navigation;
        std::vector<std::string> requests;
        std::string request;
    };
    bool pending() const { return latest_.has_value() || inFlight_.has_value(); }
    bool hasPendingFields() const {
        return (latest_ && !latest_->fields.empty()) || (inFlight_ && !inFlight_->fields.empty());
    }
    bool inFlight() const { return inFlight_.has_value(); }
    bool hasLatest() const { return latest_.has_value(); }
    std::optional<unsigned> pendingFps() const;
    std::optional<nlohmann::json> latestValue(const std::string& field) const;
    std::optional<nlohmann::json> inFlightValue(const std::string& field) const;
    void associateLatest(const std::string& request);
    void associateInFlight(const std::string& request);
    void queueField(const std::string& field,nlohmann::json value,std::string request);
    void queueNavigation(nlohmann::json navigation);
    nlohmann::json prepareCommand(std::string request);
    std::vector<std::string> latestRequests() const;
    Candidate discardLatest();
    void submitted();
    bool matchesInFlight(const std::string& request) const;
    Candidate finishInFlight();
private:
    void ensureLatest();
    std::optional<Candidate> inFlight_,latest_;
};
}
