#pragma once

#include "probe_state.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "third_party/nlohmann/json.hpp"
#include <array>
#include <memory>
#include <string_view>
#include <unordered_map>

namespace hud {

// Uses the existing object record writer, without encoding/copying a scene.
std::size_t savedObjectEncodedBytes(const SavedObject& object);

// The accepted edit state shares unchanged object pages and instance metadata.
// The disk codec still consumes ProbeState; only persistence/legacy boundaries
// flatten this representation. No runtime image or WebView owner is retained.
class SceneSnapshot {
public:
    using Ref=std::shared_ptr<const SceneSnapshot>;
    using Json=nlohmann::json;
    static constexpr std::size_t pageSize=64;
    struct Page { std::vector<SavedObject> objects; std::vector<std::size_t> bytes; };

    static Ref fromState(const ProbeState& state) {
        auto result=std::shared_ptr<SceneSnapshot>(new SceneSnapshot);
        auto header=std::make_shared<ProbeState>();
        // Deliberately do not first copy the full object vector into the header.
        header->selectedId=state.selectedId;
        header->topmost=state.topmost;
        header->framesPerSecond=state.framesPerSecond; header->links=state.links;
        header->imageVisuals=state.imageVisuals;
        header->particleDefinitions=state.particleDefinitions;header->eventBindings=state.eventBindings;header->audio=state.audio;
        header->settingsTab=state.settingsTab;
        header->selectedHighlight=state.selectedHighlight;
        header->responsiveLayout=state.responsiveLayout;
        header->sceneId=state.sceneId; header->generation=state.generation;
        header->nextObjectId=state.nextObjectId;
        result->header_=std::move(header);
        result->generation_=state.generation;
        result->imageVisuals_=std::shared_ptr<const ImageVisualMap>(result->header_,&result->header_->imageVisuals);
        auto index=std::make_shared<ObjectIndex>();
        result->size_=state.objects.size();
        for (std::size_t at=0;at<state.objects.size();at+=pageSize) {
            auto page=std::make_shared<Page>();
            const auto count=std::min(pageSize,state.objects.size()-at);
            page->objects.reserve(count);
            for (std::size_t i=0;i<count;++i) {
                const auto& object=state.objects[at+i];
                if (!index->emplace(object.id,at+i).second) throw E_INVALIDARG;
                page->objects.push_back(object);
                page->bytes.push_back(savedObjectEncodedBytes(object));
                result->serializedBytes_+=page->bytes.back();
            }
            result->pages_.push_back(std::move(page));
        }
        result->index_=std::move(index);
        result->setMetadata(state.libraryMetadata);
        if (result->editModeEdits_) edit_mode::validateGroupStructure(state,result->editModeEdits_->groups);
        result->serializedBytes_+=headerBytes(*result->header_)+result->metadataBytes_;
        result->checkBudget();
        return result;
    }

    const ProbeState& header() const { return *header_; }
    // Generation and image values are overlays. The shared header keeps the
    // cold baseline, including potentially large link/group arrays.
    std::uint64_t generation() const { return generation_; }
    const ImageVisualMap& imageVisuals() const { return *imageVisuals_; }
    const std::vector<AssetParticleDefinition>& particleDefinitions() const { return header_->particleDefinitions; }
    const std::vector<ParticleEventBinding>& eventBindings() const { return header_->eventBindings; }
    const AudioSceneState& audioState() const { return header_->audio; }
    std::size_t size() const { return size_; }
    const SavedObject* object(ObjectId id) const {
        const auto found=index_->find(id);
        if (found==index_->end()) return nullptr;
        return &pages_[found->second/pageSize]->objects[found->second%pageSize];
    }
    template<class Visitor> void forEachObject(Visitor&& visitor) const {
        for (const auto& page:pages_) for (const auto& value:page->objects) visitor(value);
    }
    bool hasSameLocalActivity(const SceneSnapshot& other) const {
        if (size_!=other.size_) return false;
        for (std::size_t page=0;page<pages_.size();++page) {
            if (pages_[page]==other.pages_[page]) continue;
            const auto& left=pages_[page]->objects;
            const auto& right=other.pages_[page]->objects;
            for (std::size_t index=0;index<left.size();++index) {
                if (left[index].id!=right[index].id || left[index].transform.active!=right[index].transform.active)
                    return false;
            }
        }
        return true;
    }
    // Managed files must remain readable while an immutable save owns these
    // records. Visiting resource paths does not flatten or encode the scene.
    void appendResourcePaths(std::vector<std::wstring>& paths) const {
        appendPersonalGalleryUnderlayPaths(metadataRoot(),paths);
        for (const auto& playlist:header_->audio.playlists) for (const auto& path:playlist.tracks) paths.push_back(path);
        for (const auto& definition:header_->particleDefinitions) if (!definition.config.imagePath.empty())
            paths.push_back(definition.config.imagePath);
        forEachObject([&](const SavedObject& object) {appendObjectResourcePaths(object,paths);});
        const auto utf8Path=[&](const Json& value) {
            if (!value.is_string()) return;
            const auto& text=value.get_ref<const std::string&>();
            if (!text.empty()) paths.push_back(std::filesystem::path(std::u8string(text.begin(),text.end())).wstring());
        };
        forEachInstance([&](const Json& instance) {
            if (instance.contains("packagePath")) utf8Path(instance["packagePath"]);
            const auto baseline=instance.find("baseline");
            if (baseline==instance.end() || !baseline->is_object()) return;
            if (const auto playlists=baseline->find("audioPlaylists");playlists!=baseline->end())
                for (const auto& playlist:*playlists)
                    for (const auto& path:playlist.at("tracks")) utf8Path(path);
            if (const auto particles=baseline->find("particleDefinitions");particles!=baseline->end())
                for (const auto& definition:*particles)
                    if (definition.is_object() && definition.contains("config") && definition["config"].is_object() &&
                        definition["config"].contains("imagePath")) utf8Path(definition["config"]["imagePath"]);
            const auto objects=baseline->find("objects");
            if (objects==baseline->end()) return;
            for (const auto& object:*objects) {
                if (!object.contains("components") || !object["components"].is_object() ||
                    !object["components"].contains("basic") || !object["components"]["basic"].is_object()) continue;
                const auto& basic=object["components"]["basic"];
                if (basic.contains("audioPlayback") && basic["audioPlayback"].is_object() &&
                    basic["audioPlayback"].contains("path")) utf8Path(basic["audioPlayback"]["path"]);
                if (basic.contains("image") && basic["image"].is_object() && basic["image"].contains("path")) utf8Path(basic["image"]["path"]);
                if (basic.contains("text") && basic["text"].is_object() && basic["text"].contains("font") &&
                    basic["text"]["font"].is_object() && basic["text"]["font"].contains("path")) utf8Path(basic["text"]["font"]["path"]);
            }
        });
    }
    const Json* instance(std::string_view id) const {
        const auto found=instanceIndex_->find(std::string(id));
        return found==instanceIndex_->end()?nullptr:instances_[found->second].get();
    }
    const Json* instanceDefinition(std::string_view id) const { return instance(id); }
    const Json* instanceOptions(std::string_view id) const {
        const auto found=instanceIndex_->find(std::string(id));
        return found==instanceIndex_->end()?nullptr:options_[found->second].get();
    }
    template<class Visitor> void forEachInstance(Visitor&& visitor) const {
        for (const auto& value:instances_) visitor(*value);
    }
    const Json& metadataRoot() const { return *metadataRoot_; }
    const edit_mode::SceneEdits& editModeEdits() const {
        static const edit_mode::SceneEdits empty;
        return editModeEdits_?*editModeEdits_:empty;
    }
    const edit_mode::EditGroupIndex& editGroupIndex() const {
        static const edit_mode::EditGroupIndex empty(edit_mode::EditGroups{});
        return editGroupIndex_?*editGroupIndex_:empty;
    }
    std::size_t serializedBytes() const { return serializedBytes_; }
    // Pointer identity is also useful to prove that a scalar edit retained all
    // unaffected pages, rather than comparing/encoding the complete scene.
    const void* pageIdentity(std::size_t page) const {
        return page<pages_.size()?pages_[page].get():nullptr;
    }
    std::size_t pageCount() const { return pages_.size(); }

    // Rejected native creation can consume an allocator ID without accepting
    // an object. Preserve that fence without flattening or copying object pages.
    Ref withAllocatorHighwater(ObjectId nextObjectId) const {
        auto result=std::shared_ptr<SceneSnapshot>(new SceneSnapshot(*this));
        auto header=std::make_shared<ProbeState>(*header_);
        header->nextObjectId=std::max(header->nextObjectId,nextObjectId);
        result->replaceHeader(std::move(header));
        return result;
    }
    // Interactive history replays object properties without changing selection
    // or display settings. Keep the latest accepted values in the save too.
    Ref replayInteractiveHistory(const ProbeState& current,std::uint64_t generation) const {
        return patchWithEditorState({},current,generation);
    }
    Ref patchWithEditorState(const std::vector<SavedObject>& replacements,
        const ProbeState& current,std::uint64_t generation) const {
        auto result=changed(replacements,generation);
        const auto nextObjectId=std::max(header_->nextObjectId,current.nextObjectId);
        const auto selectedHighlight=current.selectedHighlight && object(*current.selectedHighlight)?
            current.selectedHighlight:std::nullopt;
        if (header_->nextObjectId==nextObjectId && header_->selectedId==current.selectedId &&
            header_->framesPerSecond==current.framesPerSecond && header_->settingsTab==current.settingsTab &&
            header_->selectedHighlight==selectedHighlight) {
            result->checkBudget();
            return result;
        }

        auto header=std::make_shared<ProbeState>(*header_);
        header->nextObjectId=nextObjectId;
        header->selectedId=current.selectedId;
        header->framesPerSecond=current.framesPerSecond;
        header->settingsTab=current.settingsTab;
        header->selectedHighlight=selectedHighlight;
        result->serializedBytes_=result->serializedBytes_-(header_->selectedHighlight?sizeof(ObjectId):0)+
            (selectedHighlight?sizeof(ObjectId):0);
        result->replaceHeader(std::move(header));
        result->checkBudget();
        return result;
    }
    Ref withImageVisuals(ImageVisualMap visuals,std::uint64_t generation) const {
        auto result=std::shared_ptr<SceneSnapshot>(new SceneSnapshot(*this));
        result->generation_=generation;
        result->serializedBytes_=result->serializedBytes_-imageVisualBytes(*imageVisuals_)+imageVisualBytes(visuals);
        result->imageVisuals_=std::make_shared<const ImageVisualMap>(std::move(visuals));
        result->checkBudget();
        return result;
    }
    Ref withPersonalGallery(Json layer,std::uint64_t generation) const {
        if (!layer.is_object()) throw E_INVALIDARG;
        const auto prior=metadataRoot_->find(personalGalleryMetadataKey);
        const auto memberBytes=[](const Json& value) {
            // Count the comma, quotes and colon next to the fixed key. The
            // serialized root already contains the instance array.
            return sizeof(personalGalleryMetadataKey)-1+4+value.dump().size();
        };
        const auto baseBytes=metadataEmpty_?serializeLibraryMetadata(*metadataRoot_).size():metadataBytes_;
        const auto oldBytes=prior==metadataRoot_->end()?0:memberBytes(*prior);
        const auto newBytes=baseBytes-oldBytes+memberBytes(layer);
        auto root=std::make_shared<Json>(Json::object());
        for (const auto& [key,value]:metadataRoot_->items())
            if (key!=personalGalleryMetadataKey) root->emplace(key,value);
        (*root)[personalGalleryMetadataKey]=std::move(layer);
        auto result=std::shared_ptr<SceneSnapshot>(new SceneSnapshot(*this));
        result->generation_=generation;
        result->metadataRoot_=std::move(root);
        result->metadataEmpty_=false;
        result->metadataBytes_=newBytes;
        result->serializedBytes_=result->serializedBytes_-metadataBytes_+newBytes;
        result->checkBudget();
        return result;
    }
    Ref patch(const std::vector<SavedObject>& replacements,
        std::optional<std::string> libraryMetadata,std::uint64_t generation) const {
        auto result=changed(replacements,generation);
        if (libraryMetadata) {
            const auto oldBytes=result->metadataBytes_;
            result->setMetadata(*libraryMetadata);
            result->serializedBytes_=result->serializedBytes_-oldBytes+result->metadataBytes_;
        }
        result->checkBudget();
        return result;
    }
    Ref patchObjectsAndOptions(const std::vector<SavedObject>& replacements,
        std::string_view instanceId,
        Json options,std::uint64_t generation) const {
        const auto found=instanceIndex_->find(std::string(instanceId));
        if (found==instanceIndex_->end() || !options.is_object()) throw E_INVALIDARG;
        for (const auto& item:options.items())
            if ((item.key()!="userOverrides" && item.key()!="controlOverrides" &&
                item.key()!="commonOptionOverrides" && item.key()!="commonOptionExclusions") || !item.value().is_object()) throw E_INVALIDARG;
        auto result=changed(replacements,generation);
        const auto index=found->second;
        // The immutable body can contain a large baseline; never clone or dump
        // it for an option value. Only the small override dictionaries move.
        const auto oldOptionsBytes=optionsBytes_[index];
        const auto newOptionsBytes=options.empty()?0:options.dump().size()-1;
        result->metadataBytes_=metadataBytes_-oldOptionsBytes+newOptionsBytes;
        result->serializedBytes_=result->serializedBytes_-oldOptionsBytes+newOptionsBytes;
        result->optionsBytes_[index]=newOptionsBytes;
        result->options_[index]=std::make_shared<const Json>(std::move(options));
        result->checkBudget();
        return result;
    }
    std::string libraryMetadata() const {
        return metadataEmpty_?std::string{}:serializeLibraryMetadata(*metadataRoot_);
    }
    // A root edit retains the snapshot's separately stored instances and options.
    std::string serializeLibraryMetadata(Json root) const {
        auto& instances=root["instances"]=Json::array();
        for (std::size_t i=0;i<instances_.size();++i) {
            auto instance=*instances_[i];
            instance.update(*options_[i]);
            instances.push_back(std::move(instance));
        }
        return root.dump();
    }
    ProbeState materialize() const {
        auto state=*header_;
        state.generation=generation_; state.imageVisuals=*imageVisuals_;
        state.objects.reserve(size_);
        forEachObject([&](const SavedObject& object){state.objects.push_back(object);});
        state.libraryMetadata=libraryMetadata();
        return state;
    }
private:
    using ObjectIndex=std::unordered_map<ObjectId,std::size_t>;
    using InstanceIndex=std::unordered_map<std::string,std::size_t>;
    SceneSnapshot()=default;
    void replaceHeader(std::shared_ptr<ProbeState> header) {
        if (imageVisuals_.get()==&header_->imageVisuals)
            imageVisuals_=std::shared_ptr<const ImageVisualMap>(header,&header->imageVisuals);
        header_=std::move(header);
    }
    std::shared_ptr<SceneSnapshot> changed(const std::vector<SavedObject>& replacements,
        std::uint64_t generation) const {
        auto result=std::shared_ptr<SceneSnapshot>(new SceneSnapshot(*this));
        result->generation_=generation;
        std::unordered_map<std::size_t,std::shared_ptr<Page>> changedPages;
        for (const auto& replacement:replacements) {
            const auto found=index_->find(replacement.id);
            if (found==index_->end()) throw E_INVALIDARG;
            const auto pageIndex=found->second/pageSize;
            auto& page=changedPages[pageIndex];
            if (!page) {
                page=std::make_shared<Page>(*pages_[pageIndex]);
                result->pages_[pageIndex]=page;
            }
            const auto offset=found->second%pageSize;
            const auto bytes=savedObjectEncodedBytes(replacement);
            result->serializedBytes_=result->serializedBytes_-page->bytes[offset]+bytes;
            page->objects[offset]=replacement; page->bytes[offset]=bytes;
        }
        return result;
    }
    void setMetadata(const std::string& text) {
        metadataEmpty_=text.empty();
        auto root=std::make_shared<Json>(text.empty()?Json{{"version",2},{"instances",Json::array()}}:Json::parse(text));
        if (!root->is_object() || !root->contains("instances") || !root->at("instances").is_array()) throw E_INVALIDARG;
        editModeEdits_.reset();
        editGroupIndex_.reset();
        if (root->contains("editMode")) {
            editModeEdits_=std::make_shared<const edit_mode::SceneEdits>(edit_mode::readSceneEditsFromJson(*root));
            if (!editModeEdits_->groups.empty())
                editGroupIndex_=std::make_shared<const edit_mode::EditGroupIndex>(editModeEdits_->groups);
        }
        metadataBytes_=metadataEmpty_?0:root->dump().size();
        auto index=std::make_shared<InstanceIndex>();
        instances_.clear(); options_.clear(); optionsBytes_.clear();
        for (const auto& instance:root->at("instances")) {
            const auto id=instance.at("id").get<std::string>();
            if (!index->emplace(id,instances_.size()).second) throw E_INVALIDARG;
            auto body=instance;
            auto options=extractOptions(body);
            optionsBytes_.push_back(options.empty()?0:options.dump().size()-1);
            options_.push_back(std::make_shared<const Json>(std::move(options)));
            instances_.push_back(std::make_shared<const Json>(std::move(body)));
        }
        root->erase("instances");
        metadataRoot_=std::move(root); instanceIndex_=std::move(index);
    }
    static Json extractOptions(Json& instance) {
        Json options=Json::object();
        for (const auto* name:{"userOverrides","controlOverrides","commonOptionOverrides","commonOptionExclusions"}) if (instance.contains(name)) {
            options[name]=std::move(instance[name]); instance.erase(name);
        }
        return options;
    }
    static std::size_t headerBytes(const ProbeState& state) {
        // Fixed records excluding object records,
        // metadata payload and all optional/variable-length payloads.
        std::size_t bytes=80+state.sceneId.size()*sizeof(wchar_t)+state.links.size()*16;
        if (state.selectedHighlight) bytes+=8;
        if (state.responsiveLayout) bytes+=16;
        return bytes+imageVisualBytes(state.imageVisuals)+
            assetParticleStateEncodedBytes(state.particleDefinitions,state.eventBindings)+state.audio.encodedBytes();
    }
    static std::size_t imageVisualBytes(const ImageVisualMap& visuals) {
        std::size_t bytes=4;
        for (const auto& [key,_]:visuals) bytes+=4+key.size()*sizeof(wchar_t)+3*sizeof(double);
        return bytes;
    }
    void checkBudget() const {
        if (imageVisuals_->size()>stateLimits::objects) throw E_INVALIDARG;
        if (metadataBytes_>stateLimits::metadataBytes || serializedBytes_>stateLimits::sceneBytes)
            throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    std::shared_ptr<const ProbeState> header_;
    std::shared_ptr<const ImageVisualMap> imageVisuals_;
    std::uint64_t generation_{};
    std::vector<std::shared_ptr<const Page>> pages_;
    std::shared_ptr<const ObjectIndex> index_;
    std::size_t size_{};
    std::shared_ptr<const Json> metadataRoot_;
    std::shared_ptr<const edit_mode::SceneEdits> editModeEdits_;
    std::shared_ptr<const edit_mode::EditGroupIndex> editGroupIndex_;
    std::vector<std::shared_ptr<const Json>> instances_;
    std::vector<std::shared_ptr<const Json>> options_;
    std::vector<std::size_t> optionsBytes_;
    std::shared_ptr<const InstanceIndex> instanceIndex_;
    std::size_t metadataBytes_{};
    std::size_t serializedBytes_{};
    bool metadataEmpty_{true};
};

} // namespace hud
