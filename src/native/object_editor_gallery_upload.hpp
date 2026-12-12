#pragma once

#include "image_assets.hpp"
#include "object_editor_gallery.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "webview_staged_file.hpp"

#include <chrono>
#include <memory>
#include <optional>

namespace hud::object_editor_gallery {

struct ImportFile {
    Path path;
    std::size_t index{};
    std::shared_ptr<const StagedWebViewFile> staged;
};

class UploadSession {
public:
    explicit UploadSession(Path scratch={}):scratch_(std::move(scratch)) {}

    void reset() { active_.reset(); }

    std::optional<std::vector<ImportFile>> receive(const Json& command) {
        expire();
        const auto& id=command.at("batchId").get_ref<const std::string&>();
        const auto& gallery=command.at("galleryId").get_ref<const std::string&>();
        const auto& phase=command.at("phase").get_ref<const std::string&>();
        if (id.size()>128 || gallery.size()>128 || !validRequestIdentity(id) || !validRequestIdentity(gallery))
            throw E_INVALIDARG;
        if (phase=="begin") {
            if (active_) throw HRESULT_FROM_WIN32(ERROR_BUSY);
            const auto count=StagedWebViewFile::unsignedValue(command.at("count"));
            if (!count || count>gallery_profile::limit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            active_.emplace(Batch{id,gallery,static_cast<std::size_t>(count),Clock::now()});
            active_->files.reserve(static_cast<std::size_t>(count));
            return {};
        }
        const bool matches=active_ && active_->id==id && active_->gallery==gallery;
        if (phase=="abort") {
            if (matches) reset();
            return {};
        }
        if (!matches) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        auto& batch=*active_;
        if (phase=="commit") {
            if (batch.current || batch.next!=batch.count || batch.files.empty()) throw E_INVALIDARG;
            auto files=std::move(batch.files);
            reset();
            return files;
        }
        const auto index=StagedWebViewFile::unsignedValue(command.at("fileIndex"));
        if (index!=batch.next || index>=batch.count) throw E_INVALIDARG;
        if (phase=="fileBegin") {
            if (batch.current) throw HRESULT_FROM_WIN32(ERROR_BUSY);
            batch.current=beginFile(command);
        } else if (phase=="fileAbort") {
            batch.current.reset();
            ++batch.next;
        } else if (phase=="chunk" && batch.current) {
            batch.current->append(StagedWebViewFile::unsignedValue(command.at("offset")),
                command.at("data").get_ref<const std::string&>());
        } else if (phase=="fileFinish" && batch.current) {
            batch.current->finish();
            batch.files.push_back({batch.current->path(),batch.next,std::move(batch.current)});
            ++batch.next;
        } else throw E_INVALIDARG;
        batch.lastActivity=Clock::now();
        return {};
    }

private:
    using Clock=std::chrono::steady_clock;
    struct Batch {
        std::string id,gallery;
        std::size_t count{};
        Clock::time_point lastActivity;
        std::size_t next{};
        std::shared_ptr<StagedWebViewFile> current;
        std::vector<ImportFile> files;
    };

    void expire() {
        if (active_ && Clock::now()-active_->lastActivity>=std::chrono::minutes(5)) reset();
    }

    std::shared_ptr<StagedWebViewFile> beginFile(const Json& command) const {
        const auto& name=command.at("name").get_ref<const std::string&>();
        if (name.size()>1024 || !custom_resources::validName(name)) throw HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        const auto filename=profile_detail::path(name);
        if (!imageExtension(filename)) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        const auto size=StagedWebViewFile::unsignedValue(command.at("size"));
        if (!size) throw HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
        if (size>maximumImageSourceBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        const auto scratch=scratch_.empty()?std::filesystem::temp_directory_path():scratch_;
        const auto directory=profile_detail::normalized(scratch)/profile_detail::path("wallpaper-hud-image-"+profile_detail::token());
        const auto ioDirectory=profile_detail::ioPath(directory);
        if (!CreateDirectoryW(ioDirectory.c_str(),nullptr)) throw HRESULT_FROM_WIN32(GetLastError());
        try {
            return std::make_shared<StagedWebViewFile>(directory/filename,size,true);
        } catch (...) {
            RemoveDirectoryW(ioDirectory.c_str());
            throw;
        }
    }

    Path scratch_;
    std::optional<Batch> active_;
};

} // namespace hud::object_editor_gallery
