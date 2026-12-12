#pragma once
#include "native/domains/settings/settings_system.hpp"
#include <memory>
#include <string>
#include <utility>

namespace hud {
// A presentation adapter only. The native controller owns selection and edits.
class ObjectEditorWindow {
public:
    using Json=nlohmann::json;
    using Submit=SettingsSystem::Handler;
    ObjectEditorWindow(HINSTANCE instance,HWND owner,std::filesystem::path dataRoot)
        :instance_(instance),owner_(owner),dataRoot_(std::move(dataRoot)) {}
    void setSubmitHandler(Submit submit) { submit_=std::move(submit); }
    void setWindowChangedHandler(SettingsSystem::WindowChangedHandler handler) {
        windowChanged_=std::move(handler);
        if (host_) host_->setWindowChangedHandler(windowChanged_);
    }
    void preload() { ensureHost(); host_->preload(); }
    bool open(std::string sceneId,bool activate=false,const Json& settings=Json::object(),std::optional<POINT> placement={}) {
        if (sceneId.empty()) return false;
        sceneId_=std::move(sceneId);
        ensureHost();
        POINT point{};
        // Automatic placement is only for the first open. A menu request may supply its own pointer anchor.
        if (!placement && !hasOpened_ && GetPhysicalCursorPos(&point)) placement=point;
        host_->setPlacement(placement);
        host_->open(activate,settings);
        const bool opened=host_->isOpen();
        if (opened) hasOpened_=true;
        return opened;
    }
    void update(Json model) {
        ensureHost();
        if (const auto window=handle();window && model.contains("objectEditor") && model["objectEditor"].is_object()) {
            const auto title=model["objectEditor"].value("title",std::string{});
            if (!title.empty()) {
                const auto size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,title.data(),static_cast<int>(title.size()),nullptr,0);
                if (size>0) {
                    std::wstring wide(static_cast<std::size_t>(size),L'\0');
                    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,title.data(),static_cast<int>(title.size()),wide.data(),size);
                    SetWindowTextW(window,wide.c_str());
                }
            }
        }
        host_->update(std::move(model));
    }
    void updateUserEditPatch(Json patch) { if (host_) host_->updateUserEditPatch(std::move(patch)); }
    void postEvent(Json event) { if (host_) host_->postObjectEditorEvent(std::move(event)); }
    bool requestClose() { return host_ && host_->requestObjectEditorClose(); }
    bool closePending() const { return host_ && host_->objectEditorClosePending(); }
    bool finishClose(std::string_view token,std::string_view session,std::string_view targetVersion,bool accept) {
        return host_ && host_->finishObjectEditorClose(token,session,targetVersion,accept);
    }
    void close(bool clearGalleryCache=false) { if (host_) host_->close(clearGalleryCache); sceneId_.clear(); }
    bool isOpen() const { return host_ && host_->isOpen(); }
    HWND handle() const { return host_?host_->handle():nullptr; }
    const std::string& sceneId() const { return sceneId_; }
private:
    void ensureHost() {
        if (!host_) {
            host_=std::make_unique<SettingsSystem>(instance_,owner_,dataRoot_,submit_,SettingsSystem::View::ObjectEditor);
            host_->setWindowChangedHandler(windowChanged_);
        }
    }
    HINSTANCE instance_{}; HWND owner_{};
    std::filesystem::path dataRoot_;
    Submit submit_;
    SettingsSystem::WindowChangedHandler windowChanged_;
    std::unique_ptr<SettingsSystem> host_;
    std::string sceneId_;
    bool hasOpened_{};
};
}
