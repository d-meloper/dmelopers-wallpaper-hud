#pragma once

#include "preset_package_format.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "native/webview_staged_file.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace hud {

// A completed upload is owned by its library job until native import has
// settled. The original name is display text and never selects a disk path.
class StagedPresetUpload {
public:
    StagedPresetUpload(const StagedPresetUpload&)=delete;
    StagedPresetUpload& operator=(const StagedPresetUpload&)=delete;
    const std::filesystem::path& path() const { return file_.path(); }

private:
    friend class PresetUploadSession;

    StagedPresetUpload(std::filesystem::path path,std::uint64_t size):file_(std::move(path),size) {}
    StagedWebViewFile file_;
};

class PresetUploadSession {
public:
    static constexpr std::size_t maxChunkBytes=StagedWebViewFile::maxChunkBytes;
    static constexpr std::uint64_t maxFileBytes=0xffffffffu; // Native ZIP32 container limit.

    explicit PresetUploadSession(std::filesystem::path scratch={}):scratch_(std::move(scratch)) {}
    void reset() { active_.reset(); }
    void expire() {
        if (active_ && Clock::now()-active_->lastActivity>=std::chrono::minutes(5)) reset();
    }

    std::shared_ptr<const StagedPresetUpload> receive(const nlohmann::json& command) {
        expire();
        const auto& transfer=command.at("transferId").get_ref<const std::string&>();
        if (!validRequestIdentity(transfer)) throw E_INVALIDARG;
        const auto& phase=command.at("phase").get_ref<const std::string&>();
        if (phase=="begin") { begin(transfer,command); return {}; }
        if (phase=="abort") {
            if (active_ && active_->id==transfer) reset();
            return {};
        }
        if (phase!="chunk" && phase!="finish") throw E_INVALIDARG;
        if (!active_ || active_->id!=transfer) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        try {
            if (phase=="chunk") {
                active_->file->file_.append(StagedWebViewFile::unsignedValue(command.at("offset")),
                    command.at("data").get_ref<const std::string&>());
                active_->lastActivity=Clock::now();
                return {};
            }
            active_->file->file_.finish();
            auto file=std::move(active_->file);
            reset();
            return std::shared_ptr<const StagedPresetUpload>(std::move(file));
        } catch (...) {
            reset();
            throw;
        }
    }

private:
    using Clock=std::chrono::steady_clock;
    struct ActiveUpload {
        std::string id;
        Clock::time_point lastActivity;
        std::unique_ptr<StagedPresetUpload> file;
    };

    void begin(const std::string& transfer,const nlohmann::json& command) {
        if (active_) throw HRESULT_FROM_WIN32(ERROR_BUSY);
        const auto size=StagedWebViewFile::unsignedValue(command.at("size"));
        if (size<22 || size>maxFileBytes) throw E_INVALIDARG;
        const auto& name=command.at("name").get_ref<const std::string&>();
        if (name.empty() || name.size()>1024 || name.find_first_of("\\/:")!=name.npos ||
            name.find('\0')!=name.npos) throw E_INVALIDARG;
        const auto namePath=profile_detail::path(name);
        if (_wcsicmp(namePath.extension().c_str(),preset_format::packageExtension)!=0) throw E_INVALIDARG;
        const auto directory=scratch_.empty()?std::filesystem::temp_directory_path():scratch_;
        auto path=profile_detail::normalized(directory)/profile_detail::path("wallpaper-hud-preset-"+profile_detail::token());
        path+=preset_format::packageExtension;
        auto file=std::unique_ptr<StagedPresetUpload>(new StagedPresetUpload(std::move(path),size));
        active_=ActiveUpload{transfer,Clock::now(),std::move(file)};
    }

    std::filesystem::path scratch_;
    std::optional<ActiveUpload> active_;
};

} // namespace hud
