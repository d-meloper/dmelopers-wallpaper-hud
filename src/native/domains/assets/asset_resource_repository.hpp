#pragma once

#include "asset_gallery_defaults.hpp"
#include "asset_resource_paths.hpp"
#include "native/audio_assets.hpp"
#include "native/image_assets.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "native/resource_layer_custom.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace hud::asset_resource_repository {
using Path = std::filesystem::path;
using Json = nlohmann::json;
inline constexpr char format[] = "WallpaperHUD.AssetResourceRepository";
inline constexpr std::size_t maxEntries = 65536;
inline constexpr std::size_t maxIndexBytes = 32u * 1024u * 1024u;

inline bool supportedType(std::string_view kind) {
    return kind == "image" || kind == "audio" || kind == "font";
}

inline bool validAssetId(std::string_view id) {
    return !id.empty() && id.size() <= 128 && std::ranges::all_of(id, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

inline std::string normalizeName(std::string_view name) {
    if (name.empty() || name.size() > 1020 || name.find_first_of("/\\<>:\"|?*") != name.npos ||
        name.back() == '.' || name.back() == ' ' || std::ranges::any_of(name, [](unsigned char c) {
            return c < 0x20 || c == 0x7f;
        })) throw E_INVALIDARG;
    const auto wide = profile_detail::path(std::string(name)).wstring();
    if (wide.size() > 255) throw E_INVALIDARG;
    const auto count = static_cast<int>(wide.size());
    const auto foldedSize = FoldStringW(MAP_PRECOMPOSED, wide.data(), count, nullptr, 0);
    if (!foldedSize) throw E_INVALIDARG;
    std::wstring folded(foldedSize, L'\0');
    if (!FoldStringW(MAP_PRECOMPOSED, wide.data(), count, folded.data(), foldedSize)) throw E_INVALIDARG;
    const auto upperSize = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE,
        folded.data(), foldedSize, nullptr, 0, nullptr, nullptr, 0);
    if (!upperSize) throw E_INVALIDARG;
    std::wstring upper(upperSize, L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, folded.data(), foldedSize,
        upper.data(), upperSize, nullptr, nullptr, 0)) throw E_INVALIDARG;
    return profile_detail::utf8(upper);
}

inline Path managedPath(const Path& profileRoot, std::string_view kind, const std::string& runtimeFile,
                        const std::string& sha256) {
    if (!asset_resource_paths::digest(sha256)) throw E_INVALIDARG;
    if (kind == "image") return asset_resource_paths::retainedImagePath(profileRoot, runtimeFile, sha256);
    const auto file = profile_detail::path(runtimeFile);
    if (runtimeFile.find_first_of("/\\:") != runtimeFile.npos ||
        profile_detail::utf8(file.stem().wstring()) != sha256) throw E_INVALIDARG;
    if (kind == "audio" && validAudioResourceFileName(file.native())) return profileRoot / L"audio" / file;
    const auto ext = file.extension().wstring();
    if (kind == "font" && (ext == L".ttf" || ext == L".otf" || ext == L".ttc" || ext == L".otc"))
        return profileRoot / L"fonts" / file;
    throw E_INVALIDARG;
}

struct Entry {
    std::string assetId, assetName, kind, name, normalizedName, sha256;
    std::string galleryImageId, categoryId, galleryName;
    Path path;
    bool galleryVisible{};
    std::optional<ImageNineSlice> nineSlice;
    std::optional<asset_gallery::LocalizedName> galleryLabels;
    std::optional<std::size_t> galleryOrder;
    std::vector<Path> linkedImages;
};

using Key = std::tuple<std::string, std::string, std::string>;
inline Key key(const Entry& entry) { return {entry.assetId, entry.kind, entry.normalizedName}; }

inline Entry entryFromJson(const Path& profileRoot, const Json& value) {
    Entry row;
    row.assetId = value.at("assetId").get<std::string>();
    row.assetName = value.at("assetName").get<std::string>();
    row.kind = value.at("type").get<std::string>();
    row.name = value.at("name").get<std::string>();
    row.sha256 = value.at("sha256").get<std::string>();
    if (!validAssetId(row.assetId) || !asset_gallery::text(row.assetName, 1024)) throw E_INVALIDARG;
    row.normalizedName = normalizeName(row.name);
    row.path = managedPath(profileRoot, row.kind, value.at("runtimeFile").get<std::string>(), row.sha256);
    if (const auto gallery = value.find("gallery"); gallery != value.end()) {
        row.galleryImageId = gallery->at("id").get<std::string>();
        row.categoryId = gallery->at("categoryId").get<std::string>();
        row.galleryName = gallery->at("name").get<std::string>();
        row.galleryVisible = gallery->at("visible").get<bool>();
        if (row.kind != "image" || !asset_gallery::text(row.galleryImageId, 1024) ||
            !library_detail::safePackageName(row.galleryImageId) || !asset_gallery::folderId(row.categoryId) ||
            !asset_gallery::text(row.galleryName, 256)) throw E_INVALIDARG;
        if (const auto slice = gallery->find("nineSlice"); slice != gallery->end())
            row.nineSlice = resource_data::readNineSlice(*slice);
        if (const auto labels = gallery->find("labels"); labels != gallery->end())
            row.galleryLabels = asset_gallery::readLabels(*labels);
        if (const auto linked = gallery->find("linkedResources"); linked != gallery->end()) {
            if (!linked->is_object() || linked->size() > asset_gallery::maxImages) throw E_INVALIDARG;
            for (const auto& [file, hash] : linked->items())
                row.linkedImages.push_back(managedPath(profileRoot, "image", file, hash.get_ref<const std::string&>()));
        }
        if (const auto order = gallery->find("defaultOrder"); order != gallery->end()) {
            if (!order->is_number_unsigned() || order->get<std::uint64_t>()>=asset_gallery::maxImages) throw E_INVALIDARG;
            row.galleryOrder = order->get<std::size_t>();
        }
    }
    return row;
}

inline Path indexPath(const Path& root) { return root / L"library" / L"resource-repository.json"; }

inline Json readIndex(const Path& root) {
    const auto target = indexPath(root);
    profile_detail::ordinaryPath(root, target);
    const auto physical = profile_detail::ioPath(profileReadPath(target));
    if (!std::filesystem::exists(physical)) return {{"format", format}, {"version", 1}, {"entries", Json::array()}};
    if (!std::filesystem::is_regular_file(physical) || std::filesystem::file_size(physical) > maxIndexBytes) throw E_INVALIDARG;
    std::ifstream input(physical, std::ios::binary);
    if (!input) throw E_FAIL;
    const auto index = Json::parse(input);
    if (index.at("format") != format || !index.at("version").is_number_integer() || index.at("version") != 1 ||
        !index.at("entries").is_array() || index.at("entries").size() > maxEntries) throw E_INVALIDARG;
    return index;
}

inline void writeIndex(const Path& root, const Json& index) {
    const auto bytes = index.dump();
    if (bytes.size() > maxIndexBytes) throw E_INVALIDARG;
    profile_detail::write(profileWritePath(indexPath(root)), bytes);
}

inline bool available(const Path& root, const Entry& row, const Path& logicalPath) {
    profile_detail::ordinaryPath(root, logicalPath);
    const auto physical = profileReadPath(logicalPath);
    std::error_code error;
    if (!std::filesystem::is_regular_file(profile_detail::ioPath(physical), error)) return false;
    try { return profile_detail::hash(physical) == row.sha256; }
    catch (HRESULT code) {
        if (code == HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
        return false;
    }
}

class Index {
public:
    explicit Index(const Path& profileRoot):root_(profile_detail::normalized(profileRoot)) {
        const auto stored = readIndex(root_);
        for (const auto& value : stored.at("entries")) {
            auto row = entryFromJson(root_, value);
            const auto offset = entries_.size();
            if (!byName_.emplace(key(row), offset).second) throw E_INVALIDARG;
            byFile_.emplace(row.path.filename().wstring(), offset);
            for (const auto& path : row.linkedImages) byFile_.emplace(path.filename().wstring(), offset);
            entries_.push_back(std::move(row));
        }
    }

    const std::vector<Entry>& entries() const & { return entries_; }
    std::vector<Entry> entries() && { return std::move(entries_); }

    std::optional<Entry> lookup(std::string_view assetId, std::string_view kind, std::string_view name) const {
        if (!validAssetId(assetId) || !supportedType(kind)) return {};
        const auto found = byName_.find({std::string(assetId), std::string(kind), normalizeName(name)});
        if (found == byName_.end()) return {};
        const auto& row = entries_[found->second];
        if (!available(root_, row, row.path)) return {};
        return row;
    }

    std::vector<Entry> identify(std::string_view kind, const Path& supplied) const {
        if (!supportedType(kind) || !supplied.is_absolute()) return {};
        const auto path = profile_detail::normalized(supplied);
        auto filename = path.filename().wstring();
        std::ranges::transform(filename, filename.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        const auto [first, last] = byFile_.equal_range(filename);
        std::vector<Entry> result;
        for (auto item = first; item != last; ++item) {
            const auto& row = entries_[item->second];
            if (kind != row.kind) continue;
            const bool exact = profile_detail::same(path, row.path);
            const bool legacyImage = kind == "image" && profile_detail::same(path.parent_path(), root_ / L"images") &&
                available(root_, row, path);
            if (exact || legacyImage) result.push_back(row);
            else if (std::ranges::any_of(row.linkedImages, [&](const Path& linked) {
                return profile_detail::same(path, linked);
            })) {
                // Preserve the original member identity for explicit scene provenance.
                // A new preset still refers to the current gallery image by supply key.
                auto& previous = result.emplace_back(row);
                previous.path = path;
                previous.sha256 = profile_detail::utf8(path.parent_path().filename().wstring());
            }
        }
        return result;
    }

private:
    Path root_;
    std::vector<Entry> entries_;
    std::map<Key, std::size_t> byName_;
    std::multimap<std::wstring, std::size_t> byFile_;
};

inline Index read(const Path& root) { return Index(root); }
inline std::vector<Entry> list(const Path& root) { return read(root).entries(); }

struct RetirementResource {
    std::string kind, name;
    Path path;
};

struct RetirementPlan {
    std::vector<RetirementResource> files;
    Json fingerprint;
};

struct RetirementPathLess {
    bool operator()(const Path& left, const Path& right) const {
        return _wcsicmp(left.c_str(), right.c_str()) < 0;
    }
};

inline std::string retirementPayloadHash(const Path& root, const RetirementResource& resource) {
    if (!supportedType(resource.kind) || !resource.path.is_absolute()) throw E_INVALIDARG;
    const auto path = profile_detail::normalized(resource.path);
    const auto hash = profile_detail::utf8((resource.kind == "image" ? path.parent_path().filename() : path.stem()).wstring());
    if (!profile_detail::same(path, managedPath(root, resource.kind, profile_detail::utf8(path.filename().wstring()), hash)))
        throw E_ACCESSDENIED;
    profile_detail::ordinaryPath(root, path);
    return hash;
}

inline RetirementPlan planRetirement(const Path& profileRoot, std::string_view assetId,
                                     const std::vector<RetirementResource>& packageResources,
                                     const std::set<Path>& otherPackagePaths) {
    if (!validAssetId(assetId)) throw E_INVALIDARG;
    const auto root = profile_detail::normalized(profileRoot);
    std::map<Path, RetirementResource, RetirementPathLess> proposedFiles;
    std::set<Path, RetirementPathLess> protectedFiles;
    for (const auto& path : otherPackagePaths) protectedFiles.insert(profile_detail::normalized(path));
    auto registrations = Json::array();
    std::set<Key> registrationKeys;
    const auto index = readIndex(root);
    for (const auto& row : index.at("entries")) {
        profileCancellationPoint();
        const auto entry = entryFromJson(root, row);
        if (!registrationKeys.insert(key(entry)).second) throw E_INVALIDARG;
        if (entry.assetId == assetId) {
            registrations.push_back(row);
            proposedFiles.try_emplace(entry.path, RetirementResource{entry.kind, entry.name, entry.path});
        } else protectedFiles.insert(entry.path);
    }
    // A personal resource can share a content-addressed runtime file with an
    // installed package without having a row in the asset repository index.
    for (const auto& resource : custom_resources::list(root)) protectedFiles.insert(resource.path);
    for (const auto& resource : packageResources) {
        profileCancellationPoint();
        static_cast<void>(retirementPayloadHash(root, resource));
        const auto path = profile_detail::normalized(resource.path);
        proposedFiles.try_emplace(path, RetirementResource{resource.kind, resource.name, path});
    }

    RetirementPlan plan;
    auto fingerprint = Json::array();
    for (const auto& [path, resource] : proposedFiles) {
        profileCancellationPoint();
        const auto expected = retirementPayloadHash(root, resource);
        const auto physical = profileReadPath(path);
        const bool retained = protectedFiles.contains(path);
        const bool exists = std::filesystem::exists(profile_detail::ioPath(physical));
        if (!retained && exists) {
            if (!std::filesystem::is_regular_file(profile_detail::ioPath(physical)) ||
                profile_detail::hash(physical) != expected) throw HRESULT_FROM_WIN32(ERROR_CRC);
            plan.files.push_back(resource);
        }
        fingerprint.push_back({{"path", profile_detail::utf8(path.lexically_relative(root).generic_wstring())},
            {"name", resource.name}, {"kind", resource.kind}, {"sha256", expected}, {"exists", exists}, {"retained", retained}});
    }
    plan.fingerprint = {{"registrations", std::move(registrations)}, {"files", std::move(fingerprint)}};
    return plan;
}

inline void stageRetirement(const Path& profileRoot, std::string_view assetId, const RetirementPlan& plan) {
    const auto root = profile_detail::normalized(profileRoot);
    auto* transaction = activeProfileTransaction();
    if (!transaction || !profile_detail::same(transaction->root(), root)) throw E_UNEXPECTED;
    if (!validAssetId(assetId)) throw E_INVALIDARG;
    auto index = readIndex(root);
    const auto erased = std::erase_if(index.at("entries").get_ref<Json::array_t&>(), [&](const Json& row) {
        return row.at("assetId").get_ref<const std::string&>() == assetId;
    });
    if (erased) writeIndex(root, index);
    for (const auto& resource : plan.files) {
        profileCancellationPoint();
        const auto expected = retirementPayloadHash(root, resource);
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(resource.path))) ||
            profile_detail::hash(profileReadPath(resource.path)) != expected) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        transaction->retirePath(resource.path);
    }
}

inline void verifyPayload(const Path& source, const Entry& row) {
    if (!std::filesystem::is_regular_file(profile_detail::ioPath(source)) ||
        profile_detail::hash(source) != row.sha256) throw HRESULT_FROM_WIN32(ERROR_CRC);
    if (row.kind == "image") static_cast<void>(readImageAsset(source, {}));
    else if (row.kind == "audio" && !verifyAudioAsset(source, row.sha256)) throw E_INVALIDARG;
    else if (row.kind == "font" && !verifyTextFont(source, row.sha256)) throw E_INVALIDARG;
}

inline bool stagePayload(const Path& root, const Path& source, const Entry& row, bool newRegistration) {
    profile_detail::ordinaryPath(root, row.path);
    const auto actual = profileReadPath(row.path);
    const bool present = std::filesystem::exists(profile_detail::ioPath(actual));
    if (present && available(root, row, row.path)) {
        // The package reader may already have staged matching bytes. Verify the
        // image container before exposing a new repository entry to the gallery.
        if (newRegistration && row.kind == "image") static_cast<void>(readImageAsset(actual, {}));
        // Reading the verified package can already have staged this retained file.
        return !profile_detail::same(actual, row.path);
    }
    if (present && !std::filesystem::is_regular_file(profile_detail::ioPath(actual))) throw E_INVALIDARG;
    verifyPayload(source, row);
    const auto stage = profileWritePath(row.path, !present);
    if (!CopyFileW(profile_detail::ioPath(source).c_str(), profile_detail::ioPath(stage).c_str(), FALSE))
        throw HRESULT_FROM_WIN32(GetLastError());
    if (profile_detail::hash(stage) != row.sha256) throw HRESULT_FROM_WIN32(ERROR_CRC);
    return true;
}

inline std::string galleryResourceName(const asset_gallery::Image& image) {
    if (!image.resourceName.empty()) return image.resourceName;
    return profile_detail::utf8(profile_detail::path(image.id).filename().wstring());
}

inline void applyGalleryPresentation(Json& display,const asset_gallery::Image& image) {
    if (image.labels) display["labels"]=asset_gallery::writeLabels(*image.labels);
    else display.erase("labels");
    if (image.defaultOrder) display["defaultOrder"]=*image.defaultOrder;
    else display.erase("defaultOrder");
}

inline void applyGalleryLinks(Json& display, const asset_gallery::Image& image) {
    if (image.linkedResources.empty()) display.erase("linkedResources");
    else display["linkedResources"] = image.linkedResources;
}

inline Json resourceNames(const Json& resource, const Path& actual, std::string_view kind) {
    if (const auto names = resource.find("names"); names != resource.end()) {
        if (!names->is_array() || names->size() > asset_gallery::maxImages) throw E_INVALIDARG;
        return *names;
    }
    if (resource.contains("originalName")) return Json::array({resource.at("originalName")});
    if (kind == "image") return Json::array({profile_detail::utf8(imageAssetOriginalName(actual))});
    return Json::array({resource.at("runtimeFile")});
}

// The exact asset package has already passed its own inventory and scene checks.
// The package and these new roots are published by the same profile journal.
inline void retainInstalled(const Path& profileRoot, const Path& packageRoot, const Json& manifest) {
    if (!activeProfileTransaction()) throw E_UNEXPECTED;
    const auto root = profile_detail::normalized(profileRoot);
    const auto package = profile_detail::normalized(profileReadPath(packageRoot));
    const auto assetId = manifest.at("assetId").get<std::string>();
    const auto assetName = manifest.value("name", assetId);
    auto index = readIndex(root);
    auto& entries = index.at("entries");
    bool changed = false;
    std::map<Key, std::size_t> keys;
    for (std::size_t offset = 0; offset < entries.size(); ++offset)
        if (!keys.emplace(key(entryFromJson(root, entries.at(offset))), offset).second) throw E_INVALIDARG;

    std::optional<asset_gallery::Defaults> gallery;
    std::multimap<std::string, const asset_gallery::Image*> images;
    if (manifest.contains(asset_gallery::manifestField)) {
        gallery = asset_gallery::readPackage(manifest);
        for (const auto& image : gallery->images) images.emplace(image.resourcePath, &image);
    }
    std::set<Path> checkedPayloads;
    std::size_t retainedCount = 0;
    for (const auto& resource : manifest.at("resources")) {
        profileCancellationPoint();
        profileProgress(ProfileProgressStage::retain, retainedCount++, manifest.at("resources").size());
        const auto kind = resource.value("kind", std::string{});
        if (!supportedType(kind)) continue;
        const auto relative = resource.at("path").get<std::string>();
        if (!library_detail::safePackageName(relative)) throw E_INVALIDARG;
        const auto actual = (package / profile_detail::path(relative)).lexically_normal();
        profile_detail::ordinaryPath(package, actual);
        auto names = resourceNames(resource, actual, kind);
        const auto [first, last] = images.equal_range(relative);
        std::map<std::string, const asset_gallery::Image*> galleryByName;
        for (auto item = first; item != last; ++item) {
            const auto& image = *item->second;
            const auto name = galleryResourceName(image);
            galleryByName.try_emplace(normalizeName(name), &image);
            if (!resource.contains("names") || !image.resourceName.empty()) names.push_back(name);
        }

        for (const auto& name : names) {
            Json value = {{"assetId", assetId}, {"assetName", assetName}, {"type", kind}, {"name", name},
                {"runtimeFile", resource.at("runtimeFile")}, {"sha256", resource.at("sha256")}};
            const auto normalizedName = normalizeName(name.get_ref<const std::string&>());
            if (const auto found = galleryByName.find(normalizedName); found != galleryByName.end()) {
                const auto& image = *found->second;
                const auto folder = std::ranges::find(gallery->folders, image.folderId, &asset_gallery::Folder::id);
                if (folder == gallery->folders.end()) throw E_INVALIDARG;
                value["gallery"] = {{"id", image.id}, {"name", image.name}, {"categoryId", image.folderId},
                    {"visible", !image.highlightOnly && folder->visibleInDefault()}};
                if (image.nineSlice) value["gallery"]["nineSlice"] = resource_data::nineSlice(*image.nineSlice);
                applyGalleryPresentation(value["gallery"],image);
                applyGalleryLinks(value["gallery"],image);
            }
            const auto row = entryFromJson(root, value);
            const auto [known, inserted] = keys.emplace(key(row), entries.size());
            bool newRegistration = inserted;
            if (!inserted) {
                auto& retained = entries.at(known->second);
                const bool same = retained.at("sha256") == value.at("sha256") && retained.at("runtimeFile") == value.at("runtimeFile");
                if (!same) {
                    // A retained definition can carry the very same original filename
                    // as its current image. Only a declared link to that exact member
                    // can supersede the non-gallery row, regardless of manifest order.
                    if (row.linkedImages.empty() || retained.contains("gallery")) continue;
                    const auto prior = entryFromJson(root, retained);
                    if (std::ranges::find(row.linkedImages, prior.path) == row.linkedImages.end()) continue;
                    retained = value;
                    newRegistration = true;
                    changed = true;
                } else if (!retained.contains("gallery") && value.contains("gallery")) {
                    retained["gallery"] = value.at("gallery");
                    changed = true;
                } else if (retained.contains("gallery") && value.contains("gallery") &&
                           retained.at("gallery").at("id")==value.at("gallery").at("id") &&
                           value.at("gallery").contains("linkedResources")) {
                    auto& display=retained.at("gallery");
                    const auto& links=value.at("gallery").at("linkedResources");
                    if (!display.contains("linkedResources") || display.at("linkedResources")!=links) {
                        display["linkedResources"]=links;
                        changed=true;
                    }
                }
            } else {
                if (entries.size() == maxEntries) throw E_INVALIDARG;
                entries.push_back(std::move(value));
                changed = true;
            }
            if (checkedPayloads.insert(row.path).second && stagePayload(root, actual, row, newRegistration) && kind == "image") {
                // A gallery may have scanned while the retained file was missing or damaged.
                // Publish its source index with the repair, even when registration bytes are identical.
                changed = true;
            }
        }
    }
    if (changed) writeIndex(root, index);
}

inline void refreshGalleryVisibility(const Path& profileRoot, const asset_gallery::Defaults& gallery,
                                     const Path& refreshedPackage = {}) {
    if (gallery.folders.empty()) return;
    if (!activeProfileTransaction()) throw E_UNEXPECTED;

    std::map<std::string_view, bool> folders;
    for (const auto& folder : gallery.folders) folders.emplace(folder.id, folder.visibleInDefault());
    std::map<std::pair<std::string, std::string_view>, const asset_gallery::Image*> currentImages;
    for (const auto& image : gallery.images)
        currentImages.emplace(std::pair{normalizeName(galleryResourceName(image)), std::string_view(image.id)}, &image);

    const auto root = profile_detail::normalized(profileRoot);
    auto index = readIndex(root);
    bool changed = false;
    for (auto& entry : index.at("entries")) {
        profileCancellationPoint();
        if (entry.at("assetId") != gallery.assetId || entry.at("type") != "image") continue;
        const auto display = entry.find("gallery");
        if (display == entry.end()) continue;
        const auto image = currentImages.find({normalizeName(entry.at("name").get_ref<const std::string&>()),
            display->at("id").get_ref<const std::string&>()});
        const auto& priorCategory = display->at("categoryId").get_ref<const std::string&>();
        if (image == currentImages.end() && !folders.contains(priorCategory)) continue;

        const bool visible = image != currentImages.end() && !image->second->highlightOnly &&
            folders.at(image->second->folderId);
        if (image != currentImages.end()) {
            auto presentation=*display;
            presentation["categoryId"]=image->second->folderId;
            applyGalleryPresentation(presentation,*image->second);
            if (!refreshedPackage.empty()) applyGalleryLinks(presentation,*image->second);
            if (!refreshedPackage.empty() && (entry.at("runtimeFile")!=image->second->runtimeFile ||
                entry.at("sha256")!=image->second->sha256)) {
                auto refreshed=entry;
                refreshed["runtimeFile"]=image->second->runtimeFile;
                refreshed["sha256"]=image->second->sha256;
                if (image->second->nineSlice) presentation["nineSlice"]=resource_data::nineSlice(*image->second->nineSlice);
                else presentation.erase("nineSlice");
                const auto source=refreshedPackage/profile_detail::path(image->second->resourcePath);
                profile_detail::ordinaryPath(refreshedPackage,source);
                stagePayload(root,profileReadPath(source),entryFromJson(root,refreshed),true);
                entry["runtimeFile"]=image->second->runtimeFile;
                entry["sha256"]=image->second->sha256;
                changed=true;
            }
            if (presentation!=*display) {
                *display=std::move(presentation);
                changed=true;
            }
        }
        if (display->at("visible").get<bool>() != visible) {
            (*display)["visible"] = visible;
            changed = true;
        }
    }
    if (changed) writeIndex(root, index);
}
} // namespace hud::asset_resource_repository
