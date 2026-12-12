// Included by asset_library.cpp after the common profile and scene helpers.
namespace object_library {

#include "object_library_item.inl"

class Store {
public:
    using PackagePins=std::set<std::pair<std::string,std::string>>;
    using Fragment=StoredItem;

    explicit Store(const Path& root):root_(profile_detail::normalized(root)),directory_(root_/L"library"/L"object-library-v2") {}

    Json model() const {
        const auto index=readIndex();
        auto rows=Json::array();
        for (const auto& entry:index.at("entries")) rows.push_back(row(entry));
        return rows;
    }

    static bool validStoredName(const std::string& name) {
        return checkedName(name)==name;
    }

    static std::string availableName(const Json& entries,const std::string& proposed) {
        const auto name=checkedName(proposed);
        if (!nameUsed(entries,name)) return name;
        for (std::size_t number=2;number<=entries.size()+2;++number) {
            const auto suffix=" "+std::to_string(number);
            auto prefix=std::min(name.size(),nameBytes-suffix.size());
            while (prefix<name.size() && (static_cast<unsigned char>(name[prefix])&0xc0)==0x80) --prefix;
            auto candidate=name.substr(0,prefix)+suffix;
            if (!nameUsed(entries,candidate)) return candidate;
        }
        throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }

    Json save(const std::string& rawName,bool grouped,std::size_t memberCount,const ProbeState& fragment,
        const Json& fragmentContext,std::span<const std::uint8_t> png={}) const {
        requireTransaction();
        auto index=readIndex();
        auto& entries=index.at("entries");
        if (entries.size()>=stateLimits::objects) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        const auto name=checkedName(rawName);
        if (nameUsed(entries,name)) throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        if (!validMemberCount(grouped,memberCount) || memberCount>fragment.objects.size() || !fragmentContext.is_object())
            throw E_INVALIDARG;
        const auto id=uuid();
        const auto item=itemPath(id);
        profileWritePath(item,true);
        Json entry={{"id",id},{"name",name},{"kind",grouped?"group":"object"},{"memberCount",memberCount}};
        writeItem(item,entry,fragment,fragmentContext);
        entry["hasPreview"]=writePreview(item,png);
        entries.insert(entries.begin(),entry);
        writeIndex(index);
        return row(entry);
    }

    Fragment load(const std::string& id) const {
        const auto mutex=profileMutex(root_);
        std::lock_guard lock(*mutex);
        const auto index=readIndex();
        const auto& entries=index.at("entries");
        const auto found=find(entries,id);
        if (found==entries.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        return readItem(itemPath(id),*found);
    }

    void replaceFragment(const std::string& id,const ProbeState& scene,const Json& context) const {
        requireTransaction();
        auto index=readIndex();
        auto& entries=index.at("entries");
        const auto found=find(entries,id);
        if (found==entries.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        writeItem(itemPath(id),*found,scene,context);
        writeIndex(index);
    }

    void replaceContext(const std::string& id,const Json& context) const {
        replaceFragment(id,load(id).scene,context);
    }

    Json rename(const std::string& id,const std::string& rawName) const {
        requireTransaction();
        auto index=readIndex();
        auto& entries=index.at("entries");
        const auto found=find(entries,id);
        if (found==entries.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const auto name=checkedName(rawName);
        if (nameUsed(entries,name,id)) throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        if (found->at("name")!=name) {
            (*found)["name"]=name;
            writeIndex(index);
        }
        return row(*found);
    }

    void erase(const std::string& id) const {
        auto& transaction=requireTransaction();
        auto index=readIndex();
        auto& entries=index.at("entries");
        const auto found=find(entries,id);
        if (found==entries.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        transaction.retirePath(itemPath(id));
        entries.erase(found);
        writeIndex(index);
    }

    std::vector<std::uint8_t> preview(const std::string& id) const {
        const auto mutex=profileMutex(root_);
        std::lock_guard lock(*mutex);
        // The caller admits the ID from the published list. Read only the
        // small optional file so each visible card does not parse the index.
        const auto path=itemPath(id)/L"preview.png";
        try {
            profile_detail::ordinaryPath(root_,path);
            const auto contents=readText(path,previewBytes);
            std::vector<std::uint8_t> png(contents.begin(),contents.end());
            if (validPreview(png)) return png;
        } catch (const std::bad_alloc&) { throw; }
        catch (...) {} // An unreadable optional preview leaves the saved entry usable.
        return {};
    }

    std::vector<std::wstring> pins() const {
        const auto index=readIndex();
        std::set<std::wstring,OrdinalLess> paths;
        for (const auto& entry:index.at("entries")) for (const auto& value:entry.at("resources"))
            paths.insert(resourcePath(value.get_ref<const std::string&>()).wstring());
        return {paths.begin(),paths.end()};
    }

    PackagePins packagePins() const {
        // These are exact dependencies, including a captured mutable head
        // subsequently moved to the native developmental snapshot archive.
        const auto index=readIndex();
        PackagePins packages;
        for (const auto& entry:index.at("entries")) for (const auto& value:entry.at("packages")) {
            if (!value.is_array() || value.size()!=2) throw E_INVALIDARG;
            const auto& asset=value.at(std::size_t{0}).get_ref<const std::string&>();
            const auto& hash=value.at(std::size_t{1}).get_ref<const std::string&>();
            if (!safeId(asset) || !validHash(hash)) throw E_INVALIDARG;
            packages.emplace(asset,hash);
        }
        return packages;
    }

    bool referencesPackage(const std::string& assetId,const std::string& hash) const {
        return packagePins().contains({assetId,hash});
    }

    std::vector<std::string> itemsForPackage(std::string_view assetId,std::string_view hash) const {
        const auto index=readIndex();
        const auto package=Json::array({assetId,hash});
        std::vector<std::string> ids;
        for (const auto& entry:index.at("entries")) {
            if (std::ranges::find(entry.at("packages"),package)!=entry.at("packages").end())
                ids.push_back(entry.at("id").get<std::string>());
        }
        return ids;
    }

private:
    static constexpr char format[]="WallpaperHUD.ObjectLibrary";
    static constexpr std::size_t nameBytes=1024;
    static constexpr std::size_t previewBytes=128*1024;
    static constexpr unsigned previewSide=160;

    Fragment readItem(const Path& directory,const Json& entry) const {
        const auto path=directory/L"item.json";
        profile_detail::ordinaryPath(root_,path);
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path))))
            throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        const auto bytes=readText(path,stateLimits::sceneBytes);
        if (textHash(bytes)!=entry.at("itemHash").get_ref<const std::string&>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
        auto item=decodeItem(Json::parse(bytes));
        if (item.context.at("roots").size()!=entry.at("memberCount").get<std::size_t>() ||
            Json(scenePins(item.scene))!=entry.at("resources") || Json(scenePackages(item.scene))!=entry.at("packages"))
            throw E_INVALIDARG;
        return item;
    }

    void writeItem(const Path& directory,Json& entry,const ProbeState& scene,const Json& context) const {
        const auto resources=scenePins(scene);
        const auto packages=scenePackages(scene);
        if (resources.size()>stateLimits::links || packages.size()>stateLimits::objects)
            throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        const auto bytes=encodeItem(scene,context).dump();
        writeText(profileWritePath(directory/L"item.json"),bytes);
        entry["itemHash"]=textHash(bytes);
        entry["resources"]=resources;
        entry["packages"]=packages;
        (void)readItem(directory,entry);
    }

    struct OrdinalLess {
        bool operator()(const std::wstring& left,const std::wstring& right) const {
            return CompareStringOrdinal(left.data(),static_cast<int>(left.size()),right.data(),
                static_cast<int>(right.size()),TRUE)==CSTR_LESS_THAN;
        }
    };
    static bool lowerHex(char value) {
        return (value>='0' && value<='9') || (value>='a' && value<='f');
    }

    static bool validId(const std::string& id) {
        if (id.size()!=36) return false;
        for (std::size_t index=0;index<id.size();++index) {
            if (index==8 || index==13 || index==18 || index==23) {
                if (id[index]!='-') return false;
            } else if (!lowerHex(id[index])) return false;
        }
        return true;
    }

    static bool validHash(const std::string& value) {
        return value.size()==64 && std::ranges::all_of(value,lowerHex);
    }

    static std::string checkedName(const std::string& raw) {
        if (raw.size()>nameBytes) throw E_INVALIDARG;
        const auto value=wide(raw);
        constexpr wchar_t whitespace[]=L" \t\r\n\v\f\x0085\x00a0\x1680\x2000\x2001\x2002\x2003\x2004"
            L"\x2005\x2006\x2007\x2008\x2009\x200a\x2028\x2029\x202f\x205f\x3000\xfeff";
        const auto first=value.find_first_not_of(whitespace);
        if (first==value.npos) throw E_INVALIDARG;
        const auto trimmed=value.substr(first,value.find_last_not_of(whitespace)-first+1);
        if (std::ranges::any_of(trimmed,[](wchar_t character){return character<0x20 || character==0x7f;})) throw E_INVALIDARG;
        return narrow(trimmed);
    }

    static bool nameUsed(const Json& entries,const std::string& name,const std::string& exempt={}) {
        const auto value=wide(name);
        return std::ranges::any_of(entries,[&](const Json& entry) {
            if (entry.at("id")==exempt) return false;
            const auto current=wide(entry.at("name").get_ref<const std::string&>());
            return CompareStringOrdinal(current.data(),static_cast<int>(current.size()),value.data(),
                static_cast<int>(value.size()),TRUE)==CSTR_EQUAL;
        });
    }

    template<class Entries>
    static auto find(Entries& entries,const std::string& id) -> decltype(entries.begin()) {
        if (!validId(id)) throw E_INVALIDARG;
        return std::ranges::find_if(entries,[&](const Json& entry){return entry.at("id")==id;});
    }

    static bool validMemberCount(bool grouped,std::uint64_t count) {
        return grouped?(count>=2 && count<=stateLimits::objects):count==1;
    }

    static bool validPreview(std::span<const std::uint8_t> bytes) {
        constexpr std::array<std::uint8_t,16> header={137,80,78,71,13,10,26,10,0,0,0,13,'I','H','D','R'};
        if (bytes.size()<33 || bytes.size()>previewBytes || !std::equal(header.begin(),header.end(),bytes.begin())) return false;
        const auto dimension=[&](std::size_t at) {
            return (std::uint32_t{bytes[at]}<<24) | (std::uint32_t{bytes[at+1]}<<16) |
                (std::uint32_t{bytes[at+2]}<<8) | bytes[at+3];
        };
        const auto width=dimension(16),height=dimension(20);
        return width!=0 && width<=previewSide && height!=0 && height<=previewSide;
    }

    static bool writePreview(const Path& item,std::span<const std::uint8_t> bytes) {
        if (!validPreview(bytes)) return false;
        const auto path=profileWritePath(item/L"preview.png");
        try {
            writeText(path,std::string(reinterpret_cast<const char*>(bytes.data()),bytes.size()));
            return true;
        } catch (...) {
            // The preview is inside the same staged directory as the item.
            // Remove a partial optional file before that directory is published.
            std::error_code error;
            std::filesystem::remove(profile_detail::ioPath(path),error);
            if (error) throw;
        }
        return false;
    }

    Path itemPath(const std::string& id) const {
        if (!validId(id)) throw E_INVALIDARG;
        return directory_/L"items"/wide(id);
    }

    Path resourcePath(const std::string& relative) const {
        if (!safePackageName(relative)) throw E_INVALIDARG;
        const auto path=pathValue(relative);
        if (path.empty() || path.has_root_path()) throw E_INVALIDARG;
        const auto absolute=profile_detail::normalized(root_/path);
        if (!profile_detail::within(root_,absolute) || profile_detail::same(root_,absolute)) throw E_ACCESSDENIED;
        return absolute;
    }

    std::vector<std::string> scenePins(const ProbeState& scene) const {
        std::set<std::string> pins;
        for (const auto& value:sceneResourcePaths(scene)) {
            if (value.empty()) continue;
            const auto absolute=profile_detail::normalized(root_/Path(value));
            profile_detail::ordinaryPath(root_,absolute);
            auto component=absolute.begin();
            std::advance(component,std::distance(root_.begin(),root_.end()));
            Path child;
            for (;component!=absolute.end();++component) child/=*component;
            const auto relative=narrow(child.generic_wstring());
            (void)resourcePath(relative);
            pins.insert(relative);
        }
        return {pins.begin(),pins.end()};
    }

    static std::vector<PackagePins::value_type> scenePackages(const ProbeState& scene) {
        PackagePins references;
        if (!scene.libraryMetadata.empty()) {
            const auto metadata=parseSceneLibraryMetadata(scene.libraryMetadata);
            for (const auto& instance:metadata.at("instances")) {
                const auto& asset=instance.at("assetId").get_ref<const std::string&>();
                const auto& hash=instance.at("hash").get_ref<const std::string&>();
                if (!safeId(asset) || !validHash(hash)) throw E_INVALIDARG;
                references.emplace(asset,hash);
            }
        }
        return {references.begin(),references.end()};
    }

    ProfileTransaction& requireTransaction() const {
        auto* transaction=activeProfileTransaction();
        if (!transaction || !profile_detail::same(root_,transaction->root())) throw E_UNEXPECTED;
        return *transaction;
    }

    static Json row(const Json& entry) {
        return {{"id",entry.at("id")},{"name",entry.at("name")},{"kind",entry.at("kind")},
            {"memberCount",entry.at("memberCount")},{"hasPreview",entry.at("hasPreview")}};
    }

    Json readIndex() const {
        const auto mutex=profileMutex(root_);
        std::lock_guard lock(*mutex);
        const auto path=directory_/L"index.json";
        profile_detail::ordinaryPath(root_,path);
        if (!std::filesystem::exists(profile_detail::ioPath(profileReadPath(path))))
            return {{"format",format},{"version",itemVersion},{"entries",Json::array()}};
        auto index=readJson(path);
        if (index.value("format",std::string{})!=format || exactVersion(index)!=itemVersion) throw E_INVALIDARG;
        const auto& entries=index.at("entries");
        if (!entries.is_array() || entries.size()>stateLimits::objects) throw E_INVALIDARG;
        std::set<std::string> ids;
        std::set<std::wstring,OrdinalLess> names;
        for (const auto& entry:entries) {
            const auto& id=entry.at("id").get_ref<const std::string&>();
            const auto& name=entry.at("name").get_ref<const std::string&>();
            const auto& kind=entry.at("kind").get_ref<const std::string&>();
            const auto& members=entry.at("memberCount");
            if (!validId(id) || !ids.insert(id).second || !validStoredName(name) || !names.insert(wide(name)).second ||
                (kind!="group" && kind!="object") || !members.is_number_unsigned() ||
                !validMemberCount(kind=="group",members.get<std::uint64_t>()) || !entry.at("hasPreview").is_boolean() ||
                !validHash(entry.at("itemHash").get_ref<const std::string&>())) throw E_INVALIDARG;
            const auto& pins=entry.at("resources");
            const auto& packages=entry.at("packages");
            if (!pins.is_array() || pins.size()>stateLimits::links ||
                !packages.is_array() || packages.size()>stateLimits::objects) throw E_INVALIDARG;
        }
        return index;
    }

    void writeIndex(const Json& index) const {
        writeText(profileWritePath(directory_/L"index.json"),index.dump());
    }

    const Path root_,directory_;
};

} // namespace object_library
