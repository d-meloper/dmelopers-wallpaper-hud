// Studio-only authoring adapter. Runtime packages contain managed copies only.
namespace asset_resources {
// Include the installed-layout migration in the launcher receipt even when the source is already current.
inline constexpr auto slotImageFollowLayoutMigration="slot-image-follow-layout-v1";
inline constexpr auto standaloneLaunchOriginMigration="standalone-launch-origin-v1";

constexpr unsigned converterVersion=1;
Path checkedProject(const Json& command) {
    const auto project=profile_detail::normalized(pathValue(command.at("projectRoot").get<std::string>()));
    if (!project.is_absolute() ||
        !std::filesystem::is_regular_file(profile_detail::ioPath(project/L"CMakeLists.txt")) ||
        !std::filesystem::is_regular_file(profile_detail::ioPath(project/L"contracts/content/source.json")))
        throw E_INVALIDARG;
    return project;
}
Path child(const Path& base,const std::string& relative) {
    if (!safePackageName(relative)) throw E_INVALIDARG;
    const auto result=profile_detail::normalized(base/pathValue(relative));
    profile_detail::ordinaryPath(profile_detail::normalized(base),result);
    return result;
}
Path originalPath(const Path& project,const Path& folder,const Json& resource) {
    const auto base=resource.value("sourceBase",std::string("asset"));
    if (base!="asset" && base!="default" && base!="resources") throw E_INVALIDARG;
    return child(base=="resources"?project/L"@AssetResources":folder,resource.at("source").get<std::string>());
}
std::vector<Path> linkedImageSources(const Path& project,const Path& folder,const Json& index) {
    std::vector<Path> paths;
    for (const auto& resource:index.at("resources"))
        if (resource.at("kind")=="image") paths.push_back(originalPath(project,folder,resource));
    const auto gallery=folder/L"gallery.json";
    if (std::filesystem::is_regular_file(profile_detail::ioPath(gallery))) {
        const auto document=readJson(gallery);
        for (const auto& image:document.at("images"))
            paths.push_back(child(folder,image.at("source").get_ref<const std::string&>()));
    }
    return paths;
}
void copyFile(const Path& from,const Path& to) {
    std::filesystem::create_directories(profile_detail::ioPath(to.parent_path()));
    std::filesystem::copy_file(profile_detail::ioPath(profileReadPath(from)),profile_detail::ioPath(to),
        std::filesystem::copy_options::overwrite_existing);
}
std::string bytesKey(const std::string& hex) {
    if (hex.size()!=64) throw E_INVALIDARG;
    std::string result(32,'\0');
    for (unsigned i=0;i<32;++i) {
        unsigned value{};
        for (unsigned j=0;j<2;++j) {
            const auto c=hex[2*i+j]; const unsigned nibble=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:16;
            if (nibble>15) throw E_INVALIDARG;value=value*16+nibble;
        }
        result[i]=static_cast<char>(value);
    }
    return result;
}
void png(const Path& output,unsigned width,unsigned height,bool objectPlaceholder) {
    using Microsoft::WRL::ComPtr;
    if (!width || !height || width>16384 || height>16384 ||
        std::uint64_t(width)*height*4>512ull*1024*1024) throw E_INVALIDARG;
    const auto mark=objectPlaceholder?nullptr:missingResourceImage();
    constexpr std::array<std::uint8_t,4> teal{0xaa,0xb2,0x20,0xff};
    std::vector<std::uint8_t> pixels(std::size_t(width)*height*4);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        auto* dest=pixels.data()+(std::size_t(y)*width+x)*4;
        if (objectPlaceholder) std::memcpy(dest,teal.data(),4);
        else {
            const auto source=(std::size_t(y)*mark->height/height*mark->width+std::size_t(x)*mark->width/width)*4;
            std::memcpy(dest,mark->pixels.data()+source,4);
        }
    }
    const auto check=[](HRESULT code){if (FAILED(code)) throw code;};
    std::filesystem::create_directories(profile_detail::ioPath(output.parent_path()));
    ComPtr<IWICImagingFactory> factory;check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> stream;check(factory->CreateStream(&stream));
    check(stream->InitializeFromFilename(profile_detail::ioPath(output).c_str(),GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;check(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;ComPtr<IPropertyBag2> options;check(encoder->CreateNewFrame(&frame,&options));
    check(frame->Initialize(options.Get()));check(frame->SetSize(width,height));
    auto format=GUID_WICPixelFormat32bppBGRA;check(frame->SetPixelFormat(&format));
    if (format!=GUID_WICPixelFormat32bppBGRA) throw E_FAIL;
    check(frame->WritePixels(height,width*4,static_cast<UINT>(pixels.size()),pixels.data()));
    check(frame->Commit());check(encoder->Commit());
}
void silentWave(const Path& output) {
    // 10 ms of mono 16-bit PCM. The declaration remains valid and non-empty.
    std::string bytes;const auto u16=[&](unsigned v){bytes.push_back(static_cast<char>(v));bytes.push_back(static_cast<char>(v>>8));};
    const auto u32=[&](unsigned v){for (unsigned i=0;i<4;++i)bytes.push_back(static_cast<char>(v>>(i*8)));};
    bytes+="RIFF";u32(36+960);bytes+="WAVEfmt ";u32(16);u16(1);u16(1);u32(48000);u32(96000);u16(2);u16(16);
    bytes+="data";u32(960);bytes.append(960,'\0');writeText(output,bytes);
}
Json& objectPath(Json& document,const Json& binding) {
    const auto field=binding.at("field").get<std::string>();
    if (field=="particle-definition") {
        const auto id=binding.at("definitionId").get<std::string>();
        for (auto& value:document.at("particleDefinitions"))
            if (value.at("id")==id) return value.at("config").at("imagePath");
        throw E_INVALIDARG;
    }
    if (field=="prefab-image") {
        const auto& id=binding.at("prefabId").get_ref<const std::string&>();
        for (auto& value:document.at("editMode").at("prefabs"))
            if (value.at("id")==id) return value.at("image").at("path");
        throw E_INVALIDARG;
    }
    const auto id=stateUnsigned(binding.at("objectId"));
    for (auto& value:document.at("objects")) if (stateUnsigned(value.at("id"))==id) {
        auto& components=value.at("components");
        if (field=="image" || field=="indicator-full") return components.at("basic").at("image").at("path");
        if (field=="indicator-empty") return components.at("custom").at("indicatorBar").at("emptyImagePath");
        if (field=="audio") return components.at("basic").at("audioPlayback").at("path");
        throw E_INVALIDARG;
    }
    throw E_INVALIDARG;
}
void collectReferences(const Json& value,std::set<std::string>& references) {
    if (value.is_string()) {
        const auto& text=value.get_ref<const std::string&>();
        if (text.starts_with("resources/")) references.insert(text);
    } else if (value.is_array() || value.is_object()) for (const auto& item:value) collectReferences(item,references);
}

bool replacePublicImagePrefabs(Json* declaration,const Json& previous,const Json& index,
    const std::set<std::string>& detached) {
    bool changed=false;
    const auto revision=revisionField(previous,"revision");
    for (const auto& resource:index.at("resources")) {
        if (!resource.contains("replacementPrefabId")) continue;
        const auto nextId=resource.at("replacementPrefabId").get<std::string>();
        const auto& bindings=resource.at("bindings");
        if (!declaration || !safeId(nextId) || resource.at("kind")!="image" || bindings.size()!=1 ||
            bindings.front().at("field")!="image") throw E_INVALIDARG;
        const auto& binding=bindings.front();
        if (detached.contains(binding.dump())) continue;
        const auto stableId=stateUnsigned(binding.at("objectId"));
        auto& entries=declaration->at("publicObjects");
        const auto entry=std::find_if(entries.begin(),entries.end(),[&](const Json& value) {
            return stateUnsigned(value.at("objectId"))==stableId;
        });
        if (entry==entries.end()) throw E_INVALIDARG;
        const auto currentId=entry->at("prefabId").get<std::string>();
        if (currentId==nextId) continue;
        const auto assetId=previous.at("assetId").get<std::string>();
        const auto* retained=publicDefinitionRecord(previous,{assetId,revision,currentId});
        if (!retained || publicDefinitionRecord(previous,{assetId,revision,nextId})) throw E_INVALIDARG;
        if (!declaration->contains("retainedDefinitions")) (*declaration)["retainedDefinitions"]=Json::array();
        declaration->at("retainedDefinitions").push_back(*retained);
        (*entry)["prefabId"]=nextId;
        changed=true;
    }
    return changed;
}

void remapVisuals(Json& document,const std::map<std::string,std::set<std::string>>& replacements,
    const std::set<std::string>& referencedImageKeys) {
    if (!document.contains("imageVisuals")) return;
    Json visuals=Json::array();std::map<std::string,Json> seen;
    for (const auto& visual:document.at("imageVisuals")) {
        const auto old=visual.at("imageKey").get<std::string>();
        const auto found=replacements.find(old);
        auto keys=found==replacements.end()?std::set<std::string>{old}:found->second;
        if (referencedImageKeys.contains(old)) keys.insert(old);
        for (const auto& key:keys) {
            auto copy=visual;copy["imageKey"]=key;
            const auto [at,added]=seen.emplace(key,copy);
            if (!added && at->second!=copy) throw E_INVALIDARG;
            if (added) visuals.push_back(std::move(copy));
        }
    }
    document["imageVisuals"]=std::move(visuals);
}
void validateData(const Json& data,const std::string& assetId) {
    if (!data.is_object() || data.value("format",std::string{})!="WallpaperHUD.AssetResourceData" ||
        exactVersion(data)!=1 || data.at("assetId")!=assetId ||
        !data.at("objects").is_object() || !data.at("imageVisuals").is_object() ||
        !data.at("audioPlaylists").is_object() || !data.value("particleImages",Json::object()).is_object()) throw E_INVALIDARG;
    for (const auto& field:data.items()) if (field.key()!="format" && field.key()!="version" && field.key()!="assetId" &&
        field.key()!="objects" && field.key()!="imageVisuals" && field.key()!="audioPlaylists" && field.key()!="particleImages") throw E_INVALIDARG;
    if (!data.value("particleImages",Json::object()).empty()) throw E_INVALIDARG; // File bindings have one owner: resources.json.
}
void applySourceData(std::map<std::string,Json>& documents,const Json& data) {
    for (const auto& item:data.at("objects").items()) {
        const auto id=stateUnsigned(Json(item.key()));bool found=false;
        for (auto& [_,document]:documents) for (auto& object:document.at("objects")) if (stateUnsigned(object.at("id"))==id) {
            resource_data::applyScriptObject(object,item.value());found=true;
        }
        if (!found) throw E_INVALIDARG;
    }
    for (const auto& item:data.at("audioPlaylists").items()) {
        if (!item.value().is_object() || item.value().size()!=1 || !item.value().contains("name")) throw E_INVALIDARG;
        const auto slash=item.key().find('/');if (slash==std::string::npos) throw E_INVALIDARG;
        const auto script=item.key().substr(0,slash),id=item.key().substr(slash+1);bool found=false;
        for (auto& playlist:documents.at(script).at("audioPlaylists")) if (playlist.at("id")==id) {playlist["name"]=item.value().at("name");found=true;}
        if (!found) throw E_INVALIDARG;
    }
}
std::map<std::wstring,ImageVisualTransform> dataVisuals(const Json& index,const Json& data,const Json& resolved) {
    std::map<std::wstring,ImageVisualTransform> values;
    for (const auto& item:data.at("imageVisuals").items()) {
        const auto resource=std::find_if(index.at("resources").begin(),index.at("resources").end(),[&](const Json& entry){return entry.at("id")==item.key() && entry.at("kind")=="image";});
        if (resource==index.at("resources").end()) throw E_INVALIDARG;
        const auto visual=resource_data::readVisual(item.value());if (visual.isDefault()) continue;
        const auto key=pathValue(resolved.at(item.key()).at("runtimeFile").get<std::string>()).stem().wstring();
        const auto [found,added]=values.emplace(key,visual);if (!added && found->second!=visual) throw E_INVALIDARG;
    }
    return values;
}
void applySourceVisualData(std::map<std::string,Json>& documents,const Json& index,const Json& data,const Json& resolved,
    const std::map<std::string,std::set<std::string>>& replacements,const std::string& owner) {
    std::set<std::string> tracked;
    for (const auto& resource:index.at("resources")) if (resource.at("kind")=="image")
        tracked.insert(pathText(pathValue(resolved.at(resource.at("id").get<std::string>()).at("runtimeFile").get<std::string>()).stem()));
    for (const auto& [before,after]:replacements) {tracked.insert(before);tracked.insert(after.begin(),after.end());}
    for (auto& [_,document]:documents) if (document.contains("imageVisuals")) {
        auto& values=document["imageVisuals"];
        values.erase(std::remove_if(values.begin(),values.end(),[&](const Json& value){return tracked.contains(value.at("imageKey").get<std::string>());}),values.end());
        if (values.empty()) document.erase("imageVisuals");
    }
    const auto values=dataVisuals(index,data,resolved);
    for (const auto& [key,visual]:values) {
        auto value=resource_data::visual(visual);value["imageKey"]=narrow(key);
        if (!documents.at(owner).contains("imageVisuals")) documents.at(owner)["imageVisuals"]=Json::array();
        documents.at(owner)["imageVisuals"].push_back(std::move(value));
    }
}
void applyStableData(ProbeState& stable,const Json& index,const Json& data,const Json& resolved) {
    (void)index;(void)resolved;
    for (const auto& item:data.at("objects").items()) {
        const auto id=stateUnsigned(Json(item.key()));
        const auto found=std::find_if(stable.objects.begin(),stable.objects.end(),[&](const auto& value){return value.id==id;});
        if (found!=stable.objects.end()) resource_data::applyObject(*found,item.value());
    }
    for (const auto& item:data.at("audioPlaylists").items()) for (auto& playlist:stable.audio.playlists)
        if (playlist.scriptId+"/"+playlist.id==item.key()) playlist.name=wide(item.value().at("name").get<std::string>());
}
void applyStableVisualData(ProbeState& stable,const Json& index,const Json& data,const Json& resolved) {
    for (const auto& resource:index.at("resources")) if (resource.at("kind")=="image")
        stable.imageVisuals.erase(pathValue(resolved.at(resource.at("id").get<std::string>()).at("runtimeFile").get<std::string>()).stem().wstring());
    for (const auto& [key,visual]:dataVisuals(index,data,resolved)) stable.imageVisuals.insert_or_assign(key,visual);
}
void inheritData(Json& current,const Json& before,const Json& after) {
    if (current==before) {current=after;return;}
    if (!current.is_object() || !before.is_object() || !after.is_object()) return;
    for (const auto& item:after.items()) {
        if (!before.contains(item.key())) {if (!current.contains(item.key())) current[item.key()]=item.value();continue;}
        if (current.contains(item.key())) inheritData(current[item.key()],before.at(item.key()),item.value());
    }
}
bool retainImageSelection(const Json& info,const std::string& instance,ObjectId stableId) {
    const auto selections=info.value("resourceLayerSelections",Json::object());
    if (!selections.is_object() || !selections.contains("instances") || !selections.at("instances").contains(instance)) return false;
    const auto& entry=selections.at("instances").at(instance);
    const auto key=std::to_string(stableId);
    if (!entry.contains("objects") || !entry.at("objects").contains(key) || !entry.at("objects").at(key).contains("image")) return false;
    const auto& image=entry.at("objects").at(key).at("image");
    const auto layer=image.value("layer",std::string{});
    return layer=="custom" || layer=="default-draft";
}
void sourceGuards(Json& guards,const Path& source,const Json& manifest) {
    const auto add=[&](const Path& path){guards.push_back({{"path",pathText(path)},{"hash",fileHash(path)}});};
    add(source/L"manifest.json");
    for (const auto& entry:manifest.at("scripts")) add(child(source,entry.at("path").get<std::string>()));
    for (const auto& entry:manifest.at("resources")) add(child(source,entry.at("path").get<std::string>()));
    if (objectEditorLayoutMember(manifest)) add(child(source,editor_layouts::member));
    if (std::filesystem::is_regular_file(profile_detail::ioPath(source/L"resource-bindings.json"))) add(source/L"resource-bindings.json");
}
void repairPreparedAsset(const Path& candidate,const Path& retained) {
    const auto manifest=readJson(child(candidate,"manifest.json"));
    const auto repair=[&](const std::string& relative,const std::string& expected={}) {
        const auto from=child(candidate,relative),to=child(retained,relative);
        if (std::filesystem::is_regular_file(profile_detail::ioPath(to)) &&
            fileHash(to)==(expected.empty()?fileHash(from):expected)) return;
        profile_detail::move(from,to);
    };
    for (const auto& script:manifest.at("scripts")) repair(script.at("path").get_ref<const std::string&>());
    for (const auto& resource:manifest.at("resources"))
        repair(resource.at("path").get_ref<const std::string&>(),resource.at("sha256").get_ref<const std::string&>());
    if (objectEditorLayoutMember(manifest)) repair(editor_layouts::member);
    repair("resource-bindings.json");
    repair("manifest.json");
}

std::optional<std::string> verifiedCacheDigest(const Path& path,const Path& receipt) {
    try {
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(path)) ||
            !std::filesystem::is_regular_file(profile_detail::ioPath(receipt))) return std::nullopt;
        const auto receiptData=readJson(receipt);
        const auto& expected=receiptData.at("hash");
        auto digest=fileHash(path);
        if (expected==digest) return digest;
    } catch (...) {}
    return std::nullopt;
}
Json imageHeader(const Path& path) {
    // The artifact SHA is checked before this small metadata read. Reusing a
    // conversion must not decode the entire image again just to validate size.
    std::ifstream input(profile_detail::ioPath(profileReadPath(path)),std::ios::binary);
    char signature[8]{};input.read(signature,8);
    if (!input || std::memcmp(signature,"WHUDIMG2",sizeof(signature))) throw E_INVALIDARG;
    input.seekg(32,std::ios::cur);
    std::uint32_t units{};input.read(reinterpret_cast<char*>(&units),sizeof(units));
    if (!input || !units || units>255) throw E_INVALIDARG;
    input.seekg(static_cast<std::streamoff>(units)*sizeof(wchar_t),std::ios::cur);
    std::array<std::uint32_t,5> values{};input.read(reinterpret_cast<char*>(values.data()),sizeof(values));
    if (!input || !values[0] || !values[1]) throw E_INVALIDARG;
    return {{"width",values[0]},{"height",values[1]},{"atlas",values[3]!=0},{"frames",values[4]}};
}
Json sliceJson(const ImageNineSlice& value) {
    return imageNineSliceJson(value);
}
ImageNineSlice proportionalSlice(ImageNineSlice value,const Json& before,const Json& after) {
    const auto pair=[&](std::uint32_t& first,std::uint32_t& second,std::uint32_t previous,std::uint32_t next) {
        if (!previous || !next) throw E_INVALIDARG;
        const auto scale=[&](std::uint32_t input) {
            const auto number=std::round(double(input)*next/previous);
            if (number<0 || number>(std::numeric_limits<std::uint32_t>::max)()) throw E_INVALIDARG;
            return static_cast<std::uint32_t>(number);
        };
        first=scale(first);second=scale(second);
        const auto sum=std::uint64_t(first)+second;
        if (value.enabled && sum>=next) {
            const auto budget=next-1;
            first=static_cast<std::uint32_t>(std::uint64_t(first)*budget/sum);
            second=budget-first;
        }
    };
    pair(value.left,value.right,before.at("width").get<std::uint32_t>(),after.at("width").get<std::uint32_t>());
    pair(value.top,value.bottom,before.at("height").get<std::uint32_t>(),after.at("height").get<std::uint32_t>());
    return value;
}
bool proportionalBinding(const Json& index,ObjectId objectId) {
    for (const auto& resource:index.at("resources")) if (resource.value("resizeNineSlice",std::string{})=="proportional")
        for (const auto& binding:resource.at("bindings"))
            if ((binding.at("field")=="image" || binding.at("field")=="indicator-full") &&
                stateUnsigned(binding.at("objectId"))==objectId) return true;
    return false;
}
std::optional<Json> resizeSourceSlice(Json& document,const Json& binding,const Json& result,
    const Json& resource,const Path& source) {
    if (resource.value("resizeNineSlice",std::string{})!="proportional" ||
        (binding.at("field")!="image" && binding.at("field")!="indicator-full")) return {};
    const auto id=stateUnsigned(binding.at("objectId"));
    for (auto& saved:document.at("objects")) if (stateUnsigned(saved.at("id"))==id) {
        auto& image=saved.at("components").at("basic").at("image");
        const auto slice=jsonImageNineSlice(image.at("nineSlice"));
        const auto previous=imageHeader(child(source,image.at("path").get<std::string>()));
        const auto next=proportionalSlice(slice,previous,result);
        if (next==slice) return {};
        saved["components"]["basic"]["image"]["nineSlice"]=sliceJson(next);
        return Json{{"before",sliceJson(slice)},{"after",sliceJson(next)},
            {"previousSize",{{"width",previous.at("width")},{"height",previous.at("height")}}},
            {"nextSize",{{"width",result.at("width")},{"height",result.at("height")}}}};
    }
    throw E_INVALIDARG;
}
void validateImageBinding(const Json& document,const Json& binding,const Json& result,
    const Json& asset,const Json& resource,const Path& source) {
    const auto field=binding.at("field").get<std::string>();
    const auto width=result.at("width").get<std::uint32_t>(),height=result.at("height").get<std::uint32_t>();
    const bool atlas=result.at("atlas").get<bool>();
    Json diagnostic={{"kind","asset-resource-incompatible"},{"assetId",asset.at("assetId")},
        {"resourceId",resource.at("id")},{"scriptId",binding.at("scriptId")},{"field",field},
        {"path",pathText(source)},{"width",width},{"height",height}};
    if (field=="particle-definition") {
        if (!atlas && width<=512 && height<=512) return;
        diagnostic["reason"]="particle-image-limits";
        if (binding.contains("objectId")) diagnostic["objectId"]=binding.at("objectId");
        if (binding.contains("definitionId")) diagnostic["definitionId"]=binding.at("definitionId");
        throw LibraryFailure{E_INVALIDARG,L"파티클 원본은 512px 이하의 정적 이미지여야 합니다: "+source.wstring(),
            "failed",Json::array({diagnostic}),"ASSET_RESOURCE_INCOMPATIBLE"};
    }
    if (field!="image" && field!="indicator-full") return;
    const auto id=stateUnsigned(binding.at("objectId"));
    for (const auto& saved:document.at("objects")) if (stateUnsigned(saved.at("id"))==id) {
        const auto& image=saved.at("components").at("basic").at("image");
        const auto slice=jsonImageNineSlice(image.at("nineSlice"));
        if (!slice.enabled || (!atlas && validImageNineSlice(slice,width,height))) return;
        diagnostic["reason"]=atlas?"animated-nine-slice":"nine-slice-borders";
        diagnostic["objectId"]=id;
        diagnostic["borders"]={{"left",slice.left},{"top",slice.top},{"right",slice.right},{"bottom",slice.bottom}};
        throw LibraryFailure{E_INVALIDARG,L"에셋 "+wide(asset.at("assetId").get<std::string>())+
            L" · 리소스 "+wide(resource.at("id").get<std::string>())+L" · 객체 "+std::to_wstring(id)+
            L": 원본 "+std::to_wstring(width)+L"×"+std::to_wstring(height)+
            L"px에 기존 9슬라이스 경계를 적용할 수 없습니다. 원본이나 경계 설정을 수정하세요. "+source.wstring(),
            "failed",Json::array({diagnostic}),"ASSET_RESOURCE_INCOMPATIBLE"};
    }
    throw E_INVALIDARG;
}
void publishDirectory(const Path& from,const Path& to) {
    // Source directories can be held by editors and file watchers. Keep the
    // directory identity and unrelated originals; enlist only changed files.
    const auto publish=[&](const std::string& relative) {
        const auto original=profileReadPath(child(from,relative)),target=child(to,relative);
        const auto existing=profileReadPath(target);
        if (std::filesystem::is_regular_file(profile_detail::ioPath(existing)) &&
            fileHash(existing)==fileHash(original)) return;
        copyFile(original,profileWritePath(target,false));
    };
    const auto manifest=readJson(profileReadPath(from/L"manifest.json"));
    const auto* layouts=objectEditorLayoutMember(manifest);
    const auto previousManifest=profileReadPath(to/L"manifest.json");
    if (!layouts && std::filesystem::is_regular_file(profile_detail::ioPath(previousManifest))) {
        const auto previous=readJson(previousManifest);
        if (objectEditorLayoutMember(previous)) {
            (void)readObjectEditorLayouts(previousManifest.parent_path(),previous);
            activeProfileTransaction()->retirePath(child(to,editor_layouts::member));
        }
    }
    publish("manifest.json");
    for (const auto& entry:manifest.at("scripts")) publish(entry.at("path").get<std::string>());
    for (const auto& entry:manifest.at("resources")) publish(entry.at("path").get<std::string>());
    if (layouts) publish(editor_layouts::member);
    if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(from/L"resource-bindings.json"))))
        publish("resource-bindings.json");
}
std::wstring* resourcePath(SavedObject& value,const std::string& field) {
    if ((field=="image" || field=="indicator-full") && value.basic.image) return &value.basic.image->path;
    if (field=="indicator-empty" && value.custom.indicatorBar) return &value.custom.indicatorBar->emptyImagePath;
    if (field=="audio" && value.basic.audioPlayback && value.basic.audioPlayback->playlistId.empty()) return &value.basic.audioPlayback->path;
    return nullptr;
}
bool sameFile(const std::wstring& left,const std::string& right) {
    return _wcsicmp(Path(left).filename().c_str(),pathValue(right).filename().c_str())==0;
}
std::string fileName(const Json& value) {return pathText(pathValue(value.get<std::string>()).filename());}
bool acceptedFile(const std::wstring& current,const Json& accepted) {
    return std::any_of(accepted.begin(),accepted.end(),[&](const Json& value){return sameFile(current,value.get<std::string>());});
}
void accept(Json& values,const Json& value) {
    if (!values.is_array()) values=Json::array();
    if (std::find(values.begin(),values.end(),value)==values.end()) values.push_back(value);
}
void patchStable(ProbeState& stable,const Json& index,const Json& resolved,const Path& root,
    std::set<std::string>& detached,const Json& previousBindings,const Json& previousPlaylists) {
    for (const auto& resource:index.at("resources")) {
        const auto& result=resolved.at(resource.at("id").get<std::string>());
        const auto kind=resource.at("kind").get<std::string>();
        const auto runtime=asset_resource_repository::managedPath(root,kind,
            result.at("runtimeFile").get_ref<const std::string&>(),result.at("sha256").get_ref<const std::string&>()).wstring();
        for (const auto& binding:resource.at("bindings")) {
            const auto bindingKey=binding.dump();
            if (detached.contains(bindingKey)) continue;
            const auto& expected=previousBindings.at(bindingKey);
            if (binding.at("field")=="particle-definition") {
                const auto id=binding.at("definitionId").get<std::string>();
                for (auto& definition:stable.particleDefinitions) if (definition.id==id) {
                    if (!acceptedFile(definition.config.imagePath,expected)) detached.insert(bindingKey);
                    else definition.config.imagePath=runtime;
                }
            } else if (binding.at("field")!="prefab-image") {
                const auto id=stateUnsigned(binding.at("objectId"));const auto field=binding.at("field").get<std::string>();
                for (auto& value:stable.objects) if (value.id==id) if (auto* path=resourcePath(value,field)) {
                    if (!acceptedFile(*path,expected)) {detached.insert(bindingKey);continue;}
                    if (kind=="image" && value.basic.image && path==&value.basic.image->path) {
                        if (resource.value("resizeNineSlice",std::string{})=="proportional") {
                            const auto previous=imageHeader(Path(*path)),next=imageHeader(Path(runtime));
                            value.basic.image->nineSlice=proportionalSlice(value.basic.image->nineSlice,previous,next);
                        }
                        const auto before=imageVisualIdentity(*path),after=imageVisualIdentity(runtime);
                        if (const auto visual=stable.imageVisuals.find(before);visual!=stable.imageVisuals.end() && before!=after)
                            stable.imageVisuals.insert_or_assign(after,visual->second);
                    }
                    *path=runtime;
                }
            }
        }
    }
    for (const auto& playlist:index.value("playlists",Json::array())) {
        const auto id=playlist.at("playlistId").get<std::string>();
        const auto playlistKey="playlist/"+playlist.at("scriptId").get<std::string>()+"/"+id;
        if (detached.contains(playlistKey)) continue;
        std::vector<std::wstring> tracks;std::set<std::wstring> unique;
        for (const auto& key:playlist.at("tracks")) {
            const auto& entry=resolved.at(key.get<std::string>());
            if (entry.at("missing").get<bool>()) continue;
            auto path=(root/L"audio"/pathValue(entry.at("runtimeFile").get<std::string>())).wstring();
            if (unique.insert(path).second) tracks.push_back(std::move(path));
        }
        if (tracks.empty()) tracks.push_back((root/L"audio"/pathValue(resolved.at("_silence").at("runtimeFile").get<std::string>())).wstring());
        for (auto& value:stable.audio.playlists) if (value.id==id) {
            const auto& expected=previousPlaylists.at(playlistKey);bool same=false;
            for (const auto& variant:expected) {
                bool matches=value.tracks.size()==variant.size();
                for (std::size_t i=0;matches && i<value.tracks.size();++i) matches=sameFile(value.tracks[i],variant.at(i).get<std::string>());
                same=same||matches;
            }
            if (!same) detached.insert(playlistKey);else value.tracks=tracks;
        }
    }
}
bool applyRefreshedGalleryImage(const Path& root,ProbeState& scene,Json& info,SavedObject& object,
    const std::string& assetId,const asset_gallery::Image& source,const ImageNineSlice* previousSlice) {
    if (!object.basic.image) return false;
    auto next=object;
    auto& image=*next.basic.image;
    image.path=asset_resource_paths::retainedImagePath(root,source.runtimeFile,source.sha256).wstring();
    if (image.path==object.basic.image->path) return false;
    if (previousSlice && image.nineSlice==*previousSlice && source.nineSlice) image.nineSlice=*source.nineSlice;
    if (image.nineSlice.enabled) {
        const auto header=imageHeader(Path(image.path));
        if (header.at("atlas").get<bool>() || !validImageNineSlice(image.nineSlice,
            header.at("width").get<std::uint32_t>(),header.at("height").get<std::uint32_t>()))
            throw LibraryFailure{E_INVALIDARG,L"개별 9슬라이스 설정이 갱신할 이미지 크기와 맞지 않습니다.",
                "conflict",Json::array({{{"kind","asset-resource-incompatible"},{"objectId",object.id}}}),
                "ASSET_RESOURCE_INCOMPATIBLE"};
    }
    const auto visual=imageVisualFor(scene.imageVisuals,object.basic.image->path);
    if (!visual.isDefault()) {
        const auto imageKey=imageVisualIdentity(image.path);
        const auto [existing,inserted]=scene.imageVisuals.try_emplace(imageKey,visual);
        if (!inserted && existing->second!=visual) throw E_INVALIDARG;
    }
    gallery_scene::record(info,std::vector<SavedObject>{next},std::set<ObjectId>{object.id},
        Json{{"galleryAssetId",assetId},{"galleryKey",gallery_profile::qualify(assetId,source.id)}},
        [&](ObjectId){return &object;});
    object=std::move(next);
    return true;
}

struct RetainedGalleryReplacement {
    Path current;
    std::string sha256;
    std::optional<ImageNineSlice> previousSlice,currentSlice;
};
using RetainedGalleryReplacements=std::map<Path,RetainedGalleryReplacement>;

Path retainedGalleryPathKey(Path path) {
    return path.lexically_normal().make_preferred();
}

RetainedGalleryReplacements retainedGalleryReplacements(const Path& root,const Json& manifest,
    const asset_gallery::Defaults& gallery) {
    RetainedGalleryReplacements replacements;
    const auto add=[&](const std::string& file,const std::string& id,const ImageNineSlice* previous) {
        const auto* image=gallery.byId(id);
        if (!image || file==image->runtimeFile) return;
        const auto member=std::ranges::find(manifest.at("resources"),file,
            [](const Json& row){return row.at("runtimeFile").get<std::string>();});
        if (member==manifest.at("resources").end() || member->at("kind")!="image") throw E_INVALIDARG;
        const auto old=asset_resource_paths::retainedImagePath(root,file,member->at("sha256").get<std::string>());
        const auto next=asset_resource_paths::retainedImagePath(root,image->runtimeFile,image->sha256);
        auto [entry,inserted]=replacements.try_emplace(retainedGalleryPathKey(old),RetainedGalleryReplacement{next,image->sha256,
            previous?std::optional<ImageNineSlice>(*previous):std::nullopt,image->nineSlice});
        if (!inserted && entry->second.current!=next) throw E_INVALIDARG;
    };
    for (const auto& [file,skin]:gallery.retainedSlotSkins) add(file,skin.imageId,&skin.nineSlice);
    for (const auto& [_,linked]:gallery.linkedObjectImages) add(linked.runtimeFile,linked.imageId,nullptr);
    for (const auto& [_,linked]:gallery.linkedPrefabImages) add(linked.runtimeFile,linked.imageId,nullptr);
    return replacements;
}

std::size_t refreshRetainedGalleryImages(ProbeState& scene,const RetainedGalleryReplacements& replacements) {
    if (replacements.empty()) return 0;
    auto info=metadata(scene);
    const auto layer=info.find(gallery_scene::metadataKey);
    std::size_t changed=0;
    const auto replace=[&](std::wstring& path,ImageNineSlice* slice) {
        const auto found=replacements.find(retainedGalleryPathKey(Path(path)));
        if (found==replacements.end()) return false;
        const auto& next=found->second;
        if (slice && next.previousSlice && next.currentSlice && *slice==*next.previousSlice)
            *slice=*next.currentSlice;
        if (slice && slice->enabled) {
            const auto header=imageHeader(next.current);
            if (header.at("atlas").get<bool>() || !validImageNineSlice(*slice,
                header.at("width").get<std::uint32_t>(),header.at("height").get<std::uint32_t>()))
                throw LibraryFailure{E_INVALIDARG,L"개별 9슬라이스 설정이 갱신할 이미지 크기와 맞지 않습니다.",
                    "conflict",Json::array(),"ASSET_RESOURCE_INCOMPATIBLE"};
        }
        const auto visual=imageVisualFor(scene.imageVisuals,path);
        if (!visual.isDefault()) {
            const auto [entry,inserted]=scene.imageVisuals.try_emplace(imageVisualIdentity(next.current.wstring()),visual);
            if (!inserted && entry->second!=visual) throw E_INVALIDARG;
        }
        path=next.current.wstring();
        return true;
    };
    for (auto& object:scene.objects) {
        bool refreshed=false;
        if (object.basic.image) {
            auto& image=*object.basic.image;
            const auto prior=retainedGalleryPathKey(Path(image.path));
            refreshed=replace(image.path,&image.nineSlice);
            if (refreshed && layer!=info.end()) {
                auto& images=layer->at("images");
                const auto choice=images.find(std::to_string(object.id));
                if (choice!=images.end() && retainedGalleryPathKey(pathValue(choice->at("applied").get<std::string>()))==prior) {
                    (*choice)["applied"]=gallery_scene::imagePath(object);
                    if (choice->contains("appliedNineSlice"))
                        (*choice)["appliedNineSlice"]=resource_data::nineSlice(image.nineSlice);
                }
            }
        }
        if (object.custom.indicatorBar)
            refreshed|=replace(object.custom.indicatorBar->emptyImagePath,nullptr);
        if (refreshed) ++changed;
    }
    // A gallery selection can display the current image while still retaining
    // an older default to restore when the selection is cleared.
    if (layer!=info.end()) for (auto& choice:layer->at("images")) {
        auto base=wide(choice.at("base").get<std::string>());
        auto slice=choice.contains("baseNineSlice")?
            std::optional(resource_data::readNineSlice(choice.at("baseNineSlice"))):std::nullopt;
        if (!replace(base,slice?&*slice:nullptr)) continue;
        choice["base"]=narrow(base);
        if (slice) choice["baseNineSlice"]=resource_data::nineSlice(*slice);
        ++changed;
    }
    for (auto& definition:scene.particleDefinitions)
        if (replace(definition.config.imagePath,nullptr)) ++changed;
    if (changed) scene.libraryMetadata=info.dump();
    return changed;
}
} // namespace asset_resources

template<class Replacements>
std::size_t LibraryManager::Impl::refreshLocalPresetImages(const std::string& id,const std::string& expectedHash,
    const Replacements& replacements,Json& sceneInfo) {
    auto& card=findHudPack(id);
    if (!presetWritable(card) || revisionField(card,"latestRevision")!=developmentContentRevision) throw E_ACCESSDENIED;
    const auto target=hudPackPath(id,developmentContentRevision);
    const auto stage=makeStage();
    ZipReader archive(profile_detail::ioPath(profileReadPath(target)));
    auto manifest=readPresetArchiveManifest(archive);
    if (manifest.at("hash")!=expectedHash || !manifest.contains(localPresetKey) ||
        !canWritePublicPreset(developmentContentRevision,manifest)) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    (void)validatePresetArchive(archive,manifest);
    auto& local=manifest.at(localPresetKey);
    const auto sourceRoot=profile_detail::normalized(pathValue(local.at("sourceRoot").get<std::string>()));
    if (!profile_detail::same(sourceRoot,root)) throw E_INVALIDARG;

    auto scene=readLocalPresetState(archive,stage,localSceneFile);
    const auto sceneChanges=asset_resources::refreshRetainedGalleryImages(scene,replacements);
    auto changed=sceneChanges;
    std::map<std::string,object_library::Store::Fragment> fragments;
    for (const auto& item:local.at("objectLibrary")) {
        auto fragment=readLocalPresetItem(archive,item);
        const auto count=asset_resources::refreshRetainedGalleryImages(fragment.scene,replacements);
        if (count) fragments.emplace(localItemFile(item,"item.json"),std::move(fragment));
        changed+=count;
    }
    if (!changed) return 0;

    const auto temporary=profileWritePath(target);
    ZipWriter zip(profile_detail::ioPath(temporary));
    const auto scratch=stage/L"preset-reused-member";
    const auto copy=[&](const std::string& member) {
        profileCancellationPoint();
        archive.extract(member,profile_detail::ioPath(scratch));
        zip.addFile(member,profile_detail::ioPath(scratch));
    };
    const auto oldResources=local.at("resources");
    std::set<std::string> used;
    collectLocalResourceNames(used,scene,sourceRoot);
    if (sceneChanges) local["sceneHash"]=writeLocalPresetState(zip,stage,localSceneFile,scene);
    else copy(localSceneFile);
    for (auto& item:local.at("objectLibrary")) {
        const auto member=localItemFile(item,"item.json");
        const auto found=fragments.find(member);
        if (found==fragments.end()) {
            collectLocalResourceNames(used,readLocalPresetItem(archive,item).scene,sourceRoot);
            copy(member);
        } else {
            auto& [fragment,context]=found->second;
            const auto names=localResourceReferences(fragment,sourceRoot);
            used.insert(names.begin(),names.end());
            auto& contextResources=context.at("resources");
            for (const auto& [before,after]:replacements) {
                const auto oldName=localResourceRelative(sourceRoot,before),newName=localResourceRelative(sourceRoot,after.current);
                if (contextResources.contains(oldName) && names.contains(newName)) {
                    contextResources[newName]=after.sha256;
                    if (!names.contains(oldName)) contextResources.erase(oldName);
                }
            }
            writeLocalPresetItem(zip,scratch,item,fragment,context);
        }
        if (item.contains("previewHash")) copy(localItemFile(item,"preview.png"));
    }
    auto& resources=local["resources"];
    resources=Json::object();
    std::set<std::string> written;
    for (const auto& name:used) {
        if (const auto old=oldResources.find(name);old!=oldResources.end()) {
            const auto hash=old->get<std::string>();
            if (written.insert(hash).second) copy("local/resources/"+hash);
            resources[name]=hash;
        } else {
            const auto file=sourceRoot/pathValue(name);
            profile_detail::ordinaryPath(root,file);
            const auto hash=fileHash(file);
            if (written.insert(hash).second)
                zip.addFile("local/resources/"+hash,profile_detail::ioPath(profileReadPath(file)));
            resources[name]=hash;
        }
    }
    if (manifest.contains("settings")) copy("settings.json");
    if (manifest.contains("thumbnail")) copy(preset_thumbnail::member);
    manifest.erase("hash");
    manifest["hash"]=textHash(manifest.dump());
    writeText(scratch,manifest.dump(2));
    zip.addFile("manifest.json",profile_detail::ioPath(scratch));
    zip.finish();
    ZipReader verified(profile_detail::ioPath(temporary));
    (void)validatePresetArchive(verified,readPresetArchiveManifest(verified));
    storeRevisionDescriptor(card.at("revisions"),publicPresetDescriptor(manifest,target));
    card["updatedAt"]=now();
    if (const auto binding=sceneInfo.find("presetBinding");binding!=sceneInfo.end() &&
        binding->at("id")==id && binding->at("hash")==expectedHash)
        (*binding)["hash"]=manifest.at("hash");
    return changed;
}

void applyDevelopmentGalleryDefaults(const Path& root,ProbeState& scene,const Json& manifest,
    const std::map<ObjectId,ObjectId>& objects) {
    if (!mutableDevelopmentHead(developmentContentRevision,manifest) || !manifest.contains(asset_gallery::manifestField)) return;
    const auto gallery=asset_gallery::readPackage(manifest);
    if (gallery.linkedObjectImages.empty() && gallery.retainedSlotSkins.empty()) return;
    auto info=metadata(scene);
    for (const auto& [stable,runtime]:objects) {
        const auto object=std::ranges::find(scene.objects,runtime,&SavedObject::id);
        if (object==scene.objects.end() || !object->basic.image) continue;
        const auto path=Path(object->basic.image->path);
        const asset_gallery::Image* latest=nullptr;
        const ImageNineSlice* slice=nullptr;
        if (const auto linked=gallery.linkedObjectImages.find(stable);linked!=gallery.linkedObjectImages.end() &&
            asset_resources::sameFile(object->basic.image->path,linked->second.runtimeFile))
            latest=gallery.byId(linked->second.imageId);
        else if (object->custom.slot) if (const auto* retained=gallery.retainedSlotSkin(path)) {
            latest=gallery.byId(retained->imageId);
            slice=&retained->nineSlice;
        }
        if (latest) asset_resources::applyRefreshedGalleryImage(root,scene,info,*object,gallery.assetId,*latest,slice);
    }
    scene.libraryMetadata=info.dump();
}

std::optional<std::filesystem::path> linkedAssetImageSource(const std::filesystem::path& project,
    const std::string& libraryMetadata,ObjectId objectId,const std::wstring& imagePath,DWORD sourceLockWaitMs,
    const std::filesystem::path& galleryImages) {
    using namespace asset_resources;
    if (libraryMetadata.empty() || imagePath.empty()) return {};
    const auto info=Json::parse(libraryMetadata);
    const auto origins=edit_mode::readSceneEditsFromJson(info);
    const auto origin=origins.objects.find(objectId);
    const auto sources=profile_detail::normalized(project/L"@AssetResources");
    const auto selections=info.value("resourceLayerSelections",Json::object());
    const auto selectedSource=[&](const Json& image)->std::optional<Path> {
        if (image.value("layer",std::string{})!="default-draft" || image.value("state",std::string{})!="selected" ||
            !image.contains("sourceImage")) return {};
        const auto& source=image.at("sourceImage");
        if (!source.contains("managedFile") ||
            !sameFile(imagePath,source.at("managedFile").get<std::string>())) return {};
        if (source.contains("assetResourceSource")) return child(sources,source.at("assetResourceSource").get<std::string>());
        if (!galleryImages.empty() && source.value("galleryCustom",false)) {
            const auto file=pathValue(source.at("managedFile").get<std::string>());
            if (file==file.filename() && managedImageKey(galleryImages,galleryImages/file))
                return child(galleryImages,pathText(file));
        }
        return {};
    };
    if (selections.contains("authoredObjects") && selections.at("authoredObjects").contains(std::to_string(objectId))) {
        const auto& entry=selections.at("authoredObjects").at(std::to_string(objectId));
        if (origin!=origins.objects.end() && entry.value("assetId",std::string{})==origin->second.source.assetId)
            return selectedSource(entry.at("image"));
        const auto authoring=info.value("assetScriptWorkspace",Json::object());
        if (entry.value("assetId",std::string{})==authoring.value("assetId",std::string{}))
            for (const auto& script:authoring.value("scripts",Json::array()))
                for (const auto& object:script.value("objectIds",Json::array()))
                    if (stateUnsigned(object)==objectId) return selectedSource(entry.at("image"));
    }
    std::optional<std::pair<std::string,ObjectId>> owner;
    std::optional<Json> explicitImage;
    for (const auto& instance:info.value("instances",Json::array()))
        for (const auto& element:instance.at("elements").items())
            if (stateUnsigned(element.value())==objectId) {
                if (owner) throw E_INVALIDARG;
                owner=std::pair{instance.at("assetId").get<std::string>(),stateUnsigned(Json(element.key()))};
                const auto instanceId=instance.at("id").get<std::string>();
                if (selections.contains("instances") && selections.at("instances").contains(instanceId)) {
                    const auto& entry=selections.at("instances").at(instanceId);
                    if (entry.contains("objects") && entry.at("objects").contains(element.key()) &&
                        entry.at("objects").at(element.key()).contains("image"))
                        explicitImage=entry.at("objects").at(element.key()).at("image");
                }
            }
    if (explicitImage) return selectedSource(*explicitImage);
    if (!owner && origin==origins.objects.end()) return {};
    const auto& assetId=owner?owner->first:origin->second.source.assetId;
    if (!std::filesystem::is_directory(profile_detail::ioPath(sources))) return {};
    profile_detail::ProjectSourceLock sourceReadLock(project,sourceLockWaitMs);
    std::optional<Path> result;
    for (const auto& folder:std::filesystem::directory_iterator(profile_detail::ioPath(sources))) {
        if (!folder.is_directory()) continue;
        const auto slug=pathText(folder.path().filename());if (!safeId(slug)) continue;
        const auto defaultFolder=profile_detail::normalized(folder.path()/L"default");
        const auto indexPath=defaultFolder/L"resources.json";
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(indexPath))) continue;
        profile_detail::ordinaryPath(sources,profile_detail::normalized(indexPath));
        const auto index=readJson(indexPath);
        if (index.value("assetId",std::string{})!=assetId) continue;
        if (index.value("format",std::string{})!="WallpaperHUD.AssetResourceSources" || exactVersion(index)!=1) throw E_INVALIDARG;
        const auto bindingPath=project/L"content/assets"/wide(slug)/L"revisions/r1.dev.40/resource-bindings.json";
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(bindingPath))) continue;
        const auto bindings=readJson(bindingPath);
        if (bindings.value("indexHash",std::string{})!=textHash(index.dump())) continue;
        for (const auto& resource:index.at("resources")) {
            if (resource.value("kind",std::string{})!="image") continue;
            for (const auto& binding:resource.at("bindings")) {
                const auto field=binding.value("field",std::string{});
                const bool matches=owner?
                    ((field=="image" || field=="indicator-full") && stateUnsigned(binding.at("objectId"))==owner->second):
                    (field=="prefab-image" && binding.value("prefabId",std::string{})==origin->second.source.prefabId);
                if (!matches) continue;
                const auto key=binding.dump();
                if (std::find(bindings.at("detached").begin(),bindings.at("detached").end(),key)!=bindings.at("detached").end()) continue;
                const auto& accepted=bindings.at("acceptedBindings");
                if (!accepted.contains(key) || !acceptedFile(imagePath,accepted.at(key))) continue;
                const auto path=originalPath(project,defaultFolder,resource);
                if (result && !profile_detail::same(*result,path)) throw E_INVALIDARG;
                result=path;
            }
        }
    }
    return result;
}

std::filesystem::path assetResourceImagePath(const std::filesystem::path& project,const std::filesystem::path& supplied) {
    (void)project;
    const auto path=profile_detail::normalized(supplied);
    if (!supplied.is_absolute() || supplied.wstring().find(L'\0')!=std::wstring::npos) throw E_INVALIDARG;
    // Selected external originals are imported into the draft cache, then
    // copied into the owning default layer only on explicit Studio Save.
    profile_detail::ordinaryPath(path.parent_path(),path);
    const auto extension=path.extension().wstring();
    if (_wcsicmp(extension.c_str(),L".png") && _wcsicmp(extension.c_str(),L".jpg") &&
        _wcsicmp(extension.c_str(),L".jpeg") && _wcsicmp(extension.c_str(),L".bmp") && _wcsicmp(extension.c_str(),L".gif")) throw E_INVALIDARG;
    if (!std::filesystem::is_regular_file(profile_detail::ioPath(path))) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    return path;
}

LibraryResult LibraryManager::Impl::setAssetImageSource(const Json& command,const ProbeState& current) {
    using namespace asset_resources;
    const auto project=checkedProject(command);
    const auto original=assetResourceImagePath(project,pathValue(command.at("sourcePath").get<std::string>()));
    const auto workspace=studioWorkspaceModel(current);
    if (workspace.value("kind",std::string{})!="asset" || workspace.value("id",std::string{})!=command.at("assetId").get<std::string>())
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    const auto managed=pathValue(command.at("path").get<std::string>());
    if (!managedImageKey(root/L"images",managed.wstring())) throw E_INVALIDARG;
    auto candidate=current;std::set<ObjectId> targets;
    for (const auto& value:command.at("targetIds")) if (!targets.insert(stateUnsigned(value)).second) throw E_INVALIDARG;
    if (targets.empty() || targets.size()>stateLimits::objects) throw E_INVALIDARG;
    for (const auto id:targets) {
        const auto object=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& entry){return entry.id==id;});
        if (object==candidate.objects.end() || !object->basic.image) throw E_INVALIDARG;
        object->basic.image->path=managed.wstring();
    }
    const auto message=profile_detail::within(profile_detail::normalized(project/L"@AssetResources"),original)?
        L"선택한 파일을 기본 원본으로 연결했습니다. Studio 저장 시 이 경로를 유지합니다.":
        L"이미지 초안을 변경했습니다. Studio 저장 시 default에 반영됩니다.";
    return {S_OK,message,std::move(candidate),Json::array(),
        Json::array({{{"kind","asset-image-source-draft"},{"assetId",command.at("assetId")},{"targetIds",command.at("targetIds")}}})};
}

void LibraryManager::Impl::persistDefaultAssetResources(ProbeState& saved,const ProbeState& draft,Json& resultDiagnostics) {
    using namespace asset_resources;
    const auto project=profile_detail::normalized(localContentAssets().parent_path().parent_path());
    auto* transaction=activeProfileTransaction();if (!transaction) throw E_UNEXPECTED;
    transaction->enlistProjectSources(project);
    const auto draftInfo=metadata(draft);auto savedInfo=metadata(saved);
    const auto selections=draftInfo.value("resourceLayerSelections",Json::object());
    std::set<std::string> assetIds;
    for (const auto& instance:savedInfo.at("instances"))
        if (instance.value("devRevision",std::string{})=="r1.dev.40") assetIds.insert(instance.at("assetId").get<std::string>());
    std::set<std::string> refreshed;
    for (const auto& id:assetIds) {
        const auto native=versionPath(id,40);
        auto [stable,manifest]=readPackage(native);if (!mutableDevelopmentHead(40,manifest)) continue;
        std::string slug=id;
        const auto assetsRoot=localContentAssets();
        for (const auto& folder:std::filesystem::directory_iterator(profile_detail::ioPath(assetsRoot))) {
            if (!folder.is_directory()) continue;
            const auto path=folder.path()/L"revisions/r1.dev.40/manifest.json";
            if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path))) &&
                readJson(path).value("assetId",std::string{})==id) {slug=pathText(folder.path().filename());break;}
        }
        if (!safeId(slug)) throw E_INVALIDARG;
        const auto folder=project/L"@AssetResources"/wide(slug)/L"default";
        const auto indexPath=folder/L"resources.json",dataPath=folder/L"data.json";
        Json oldIndex={{"format","WallpaperHUD.AssetResourceSources"},{"version",1},{"assetId",id},{"resources",Json::array()},{"playlists",Json::array()}};
        if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(indexPath)))) oldIndex=readJson(indexPath);
        if (oldIndex.at("assetId")!=id || oldIndex.value("format",std::string{})!="WallpaperHUD.AssetResourceSources" ||
            exactVersion(oldIndex)!=1) throw E_INVALIDARG;
        Json oldData=Json::object();
        if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(dataPath)))) oldData=readJson(dataPath);
        struct Media {std::string kind,hint,id;Path path;Json bindings=Json::array(),resource=Json::object();std::set<std::string> tags;bool explicitSelection{};};
        struct OriginalImage {Json binding,resource;Path source,managed;};
        struct SourceLess {bool operator()(const Path& left,const Path& right) const {return _wcsicmp(left.c_str(),right.c_str())<0;}};
        std::vector<OriginalImage> originals;
        std::map<Path,std::set<std::string>,SourceLess> originalFiles;
        std::map<std::string,Media> media;
        std::map<std::string,Json> beforeDocuments;
        const auto canonicalSource=profile_detail::normalized(project/L"content/assets"/wide(slug)/L"revisions/r1.dev.40");
        if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(canonicalSource/L"manifest.json")))) {
            const auto sourceManifest=readJson(canonicalSource/L"manifest.json");
            for (const auto& script:sourceManifest.at("scripts"))
                beforeDocuments.emplace(script.at("id").get<std::string>(),readJson(canonicalSource/pathValue(script.at("path").get<std::string>())));
        }
        std::map<ObjectId,Json> chosenImages;
        for (const auto& instance:savedInfo.at("instances")) {
            if (instance.at("assetId")!=id) continue;
            const auto instanceId=instance.at("id").get<std::string>();
            for (const auto& mapping:instance.at("elements").items()) {
                const auto stableId=stateUnsigned(Json(mapping.key())),runtimeId=stateUnsigned(mapping.value());
                if (selections.contains("instances") && selections.at("instances").contains(instanceId)) {
                    const auto& entry=selections.at("instances").at(instanceId);
                    if (entry.contains("objects") && entry.at("objects").contains(mapping.key()) && entry.at("objects").at(mapping.key()).contains("image"))
                        chosenImages[stableId]=entry.at("objects").at(mapping.key()).at("image");
                }
                if (selections.contains("authoredObjects") && selections.at("authoredObjects").contains(std::to_string(runtimeId))) {
                    const auto& entry=selections.at("authoredObjects").at(std::to_string(runtimeId));
                    if (entry.value("assetId",std::string{})==id) chosenImages[stableId]=entry.at("image");
                }
            }
        }
        std::map<ObjectId,std::string> scripts;
        for (const auto& descriptor:manifest.at("assetScripts"))
            for (const auto& object:descriptor.at("objectIds")) scripts.emplace(stateUnsigned(object),descriptor.at("id").get<std::string>());
        std::set<ObjectId> inheritedSlotImages;
        if (const auto* menu=assetEditModeDeclaration(manifest.at("assetScripts"))) {
            std::set<ObjectId> cells;
            for (const auto& prefab:parseAssetMenuDeclaration(*menu).prefabs) if (prefab.slotAppearance)
                cells.insert(prefab.slotAppearance->authoredSlots.begin(),prefab.slotAppearance->authoredSlots.end());
            if (!cells.empty()) for (const auto& descriptor:manifest.at("assetScripts")) {
                const auto document=readJson(native/pathValue(descriptor.at("path").get<std::string>()));
                for (const auto& object:document.at("objects")) {
                    const auto stableId=stateUnsigned(object.at("id"));
                    if (cells.contains(stableId) && !object.at("components").at("basic").contains("image"))
                        inheritedSlotImages.insert(stableId);
                }
            }
        }
        const auto keyFor=[](const std::string& kind,const std::wstring& path){return kind+"/"+narrow(Path(path).filename().wstring());};
        const auto add=[&](const std::string& kind,const std::wstring& path,Json binding,const std::string& hint,const std::string& tag=std::string{}) {
            if (path.empty()) return;
            const auto key=keyFor(kind,path);auto [at,inserted]=media.try_emplace(key);
            if (inserted) {at->second.kind=kind;at->second.path=Path(path);at->second.hint=hint;}
            if (!binding.is_null()) {
                try {
                    const auto previous=objectPath(beforeDocuments.at(binding.at("scriptId").get<std::string>()),binding).get<std::string>();
                    if (!sameFile(path,previous)) at->second.explicitSelection=true;
                } catch (...) {at->second.explicitSelection=true;}
                at->second.tags.insert(binding.dump());at->second.bindings.push_back(std::move(binding));
            }
            if (!tag.empty()) at->second.tags.insert(tag);
        };
        for (const auto& object:stable.objects) {
            const auto script=scripts.at(object.id),hint=script+"-"+std::to_string(object.id);
            const auto binding=[&](const char* field){return Json{{"scriptId",script},{"objectId",object.id},{"field",field}};};
            if (object.basic.image && !object.basic.image->path.empty() && !inheritedSlotImages.contains(object.id)) {
                const auto imageBinding=binding("image");
                std::optional<Path> original;Json resource=Json::object();
                const auto choice=chosenImages.find(object.id);
                if (choice!=chosenImages.end()) {
                    const auto& image=choice->second;
                    if (image.value("layer",std::string{})=="default-draft" && image.value("state",std::string{})=="selected" && image.contains("sourceImage")) {
                        const auto& selected=image.at("sourceImage");
                        if (selected.contains("assetResourceSource") && sameFile(object.basic.image->path,selected.at("managedFile").get<std::string>())) {
                            original=child(project/L"@AssetResources",selected.at("assetResourceSource").get<std::string>());
                            if (!std::filesystem::is_regular_file(profile_detail::ioPath(*original)) || fileHash(*original)!=selected.at("sha256").get<std::string>())
                                throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                                    L"선택한 내부 원본 파일이 변경되거나 없어졌습니다. 이미지를 다시 불러온 뒤 저장하세요.",
                                    "failed",Json::array(),"ASSET_RESOURCE_ORIGINAL_CHANGED"};
                        }
                    }
                } else if (beforeDocuments.contains(script)) {
                    for (const auto& entry:oldIndex.at("resources")) {
                        if (entry.at("kind")!="image") continue;
                        for (const auto& previous:entry.at("bindings")) {
                            const auto field=previous.value("field",std::string{});
                            if ((field!="image" && field!="indicator-full") || stateUnsigned(previous.at("objectId"))!=object.id || previous.at("scriptId")!=script) continue;
                            try {
                                const auto path=objectPath(beforeDocuments.at(script),previous).get<std::string>();
                                if (sameFile(object.basic.image->path,path)) {original=originalPath(project,folder,entry);resource=entry;}
                            } catch (const Json::exception&) {}
                        }
                    }
                }
                if (original) {
                    originals.push_back({imageBinding,std::move(resource),*original,Path(object.basic.image->path)});
                    originalFiles[*original].insert(pathText(Path(object.basic.image->path).filename()));
                } else add("image",object.basic.image->path,imageBinding,hint);
            }
            if (object.custom.indicatorBar) add("image",object.custom.indicatorBar->emptyImagePath,binding("indicator-empty"),hint+"-empty");
            if (object.basic.audioPlayback && object.basic.audioPlayback->playlistId.empty())
                add("audio",object.basic.audioPlayback->path,binding("audio"),hint);
        }
        for (const auto& definition:stable.particleDefinitions)
            add("image",definition.config.imagePath,{{"scriptId",definition.scriptId},{"definitionId",definition.id},{"field","particle-definition"}},
                definition.scriptId+"-"+definition.id);
        for (const auto& script:manifest.at("assetScripts")) if (script.contains("editMode")) {
            const auto scriptId=script.at("id").get<std::string>();
            for (const auto& prefab:parseAssetMenuDeclaration(script.at("editMode")).prefabs) if (prefab.image) {
                auto definition=assetPublicDefinition(stable,manifest,{id,40,prefab.id});
                if (!definition || !definition->object.basic.image) throw E_INVALIDARG;
                materializePublicDefinition(*definition,manifest);
                add("image",definition->object.basic.image->path,
                    {{"scriptId",scriptId},{"prefabId",prefab.id},{"field","prefab-image"}},prefab.id);
            }
        }
        for (const auto& playlist:stable.audio.playlists) for (std::size_t i=0;i<playlist.tracks.size();++i)
            add("audio",playlist.tracks[i],nullptr,playlist.id+"-"+std::to_string(i+1),
                "playlist/"+playlist.scriptId+"/"+playlist.id+"/"+std::to_string(i));
        for (const auto& playlist:stable.audio.playlists) for (std::size_t i=0;i<playlist.tracks.size();++i) {
            bool previous=false;
            if (beforeDocuments.contains(playlist.scriptId)) for (const auto& entry:beforeDocuments.at(playlist.scriptId).value("audioPlaylists",Json::array()))
                if (entry.at("id")==playlist.id && i<entry.at("tracks").size() && sameFile(playlist.tracks[i],entry.at("tracks").at(i).get<std::string>())) previous=true;
            if (!previous) media.at(keyFor("audio",playlist.tracks[i])).explicitSelection=true;
        }
        std::map<std::string,Json> captured;
        if (selections.is_object() && selections.contains("instances")) for (const auto& instance:selections.at("instances").items()) {
            if (instance.value().value("assetId",std::string{})!=id) continue;
            const auto objects=instance.value().value("objects",Json::object());
            for (const auto& entry:objects.items()) {
                const auto image=entry.value().value("image",Json::object());
                if (image.value("layer",std::string{})!="default-draft" || image.value("state",std::string{})!="selected" ||
                    !image.contains("sourceImage") || image.at("sourceImage").is_null()) continue;
                const auto& source=image.at("sourceImage");
                if (!source.contains("assetResourceSource")) captured[source.at("managedFile").get<std::string>()]=source;
            }
        }
        // A shared resource split keeps the old logical ID for the unchanged
        // bytes (or the largest remaining use); a changed subset gets its own ID.
        std::set<std::string> usedIds;
        for (const auto& resource:oldIndex.at("resources")) {
            std::set<std::string> tags;
            for (const auto& binding:resource.at("bindings")) tags.insert(binding.dump());
            for (const auto& playlist:oldIndex.value("playlists",Json::array()))
                for (std::size_t i=0;i<playlist.at("tracks").size();++i) if (playlist.at("tracks").at(i)==resource.at("id"))
                    tags.insert("playlist/"+playlist.at("scriptId").get<std::string>()+"/"+playlist.at("playlistId").get<std::string>()+"/"+std::to_string(i));
            std::string expected;
            const auto original=originalPath(project,folder,resource);
            if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(original)))) expected=fileHash(profileReadPath(original));
            Media* selected=nullptr;std::size_t score=0;
            for (auto& [_,item]:media) if (item.id.empty() && item.kind==resource.at("kind").get<std::string>()) {
                std::size_t candidate=0;for (const auto& tag:item.tags) if (tags.contains(tag)) ++candidate;
                if (!candidate) continue;
                if (const auto retained=originalFiles.find(original);retained!=originalFiles.end() &&
                    !retained->second.contains(pathText(item.path.filename()))) continue;
                if (!expected.empty() && pathText(item.path.stem())==expected) candidate+=stateLimits::objects+1;
                if (candidate>score) {score=candidate;selected=&item;}
            }
            if (selected) {selected->id=resource.at("id").get<std::string>();selected->resource=resource;usedIds.insert(selected->id);}
        }
        auto index=oldIndex;index["resources"]=Json::array();index["playlists"]=Json::array();
        Json data={{"format","WallpaperHUD.AssetResourceData"},{"version",1},{"assetId",id},{"objects",Json::object()},
            {"imageVisuals",Json::object()},{"audioPlaylists",Json::object()},{"particleImages",Json::object()}};
        Json state={{"version",1},{"detached",Json::array()},{"acceptedBindings",Json::object()},{"acceptedPlaylists",Json::object()}};
        unsigned filesWritten=0;
        const auto gallery=manifest.contains(asset_gallery::manifestField)?
            std::optional{asset_gallery::readPackage(manifest)}:std::nullopt;
        std::vector<edit_mode::PrefabDefinition> galleryPrefabs;
        if (gallery && (!gallery->linkedPrefabImages.empty() || !gallery->retainedSlotSkins.empty()))
            if (const auto* menu=assetEditModeDeclaration(manifest.at("assetScripts")))
                galleryPrefabs=parseAssetMenuDeclaration(*menu).prefabs;
        std::optional<Json> galleryLayout;
        const auto recordBinding=[&](const Json& binding,const std::string& managedFile,const Path& source) {
            auto& accepted=state["acceptedBindings"][binding.dump()];
            accepted=Json::array({managedFile});
            if (!gallery) return;
            const asset_gallery::Image* current=nullptr;
            if (binding.at("field")=="image") {
                const auto linked=gallery->linkedObjectImages.find(stateUnsigned(binding.at("objectId")));
                if (linked!=gallery->linkedObjectImages.end() && linked->second.runtimeFile==managedFile)
                    current=gallery->byId(linked->second.imageId);
            } else if (binding.at("field")=="prefab-image") {
                const auto prefab=std::ranges::find(galleryPrefabs,binding.at("prefabId").get_ref<const std::string&>(),
                    &edit_mode::PrefabDefinition::id);
                if (prefab!=galleryPrefabs.end() && prefab->image &&
                    pathValue(prefab->image->path).filename()==pathValue(managedFile))
                    current=gallery->prefabImage(prefab->id,pathValue(prefab->image->path),prefab->slotAppearance.has_value());
            }
            if (!current || current->runtimeFile==managedFile) return;
            if (!galleryLayout) {
                const auto file=child(folder,"gallery.json");
                galleryLayout=std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(file)))?
                    Json::parse(readText(file),nullptr,false):Json::object();
            }
            const auto images=galleryLayout->find("images");
            if (images==galleryLayout->end() || !images->is_array()) return;
            for (const auto& image:*images) {
                if (!image.contains("id") || image.at("id")!=current->id) continue;
                const auto relative=image.find("source");
                if (relative!=image.end() && relative->is_string() &&
                    safePackageName(relative->get_ref<const std::string&>()) &&
                    profile_detail::same(child(folder,relative->get<std::string>()),source)) {
                    accept(accepted,current->runtimeFile);
                    break;
                }
            }
        };
        for (auto& [_,item]:media) {
            if (item.id.empty()) {
                auto candidate=item.kind+"-"+item.hint;if (!safeId(candidate) || usedIds.contains(candidate)) candidate=item.kind+"-"+uuid();
                item.id=candidate;usedIds.insert(candidate);
            }
            const auto managedFile=pathText(item.path.filename()),hash=pathText(item.path.stem());
            const bool retainRootSource=!item.resource.empty() && item.resource.value("sourceBase",std::string{})=="resources" &&
                !item.explicitSelection && !captured.contains(managedFile);
            Path original;std::optional<ImageAssetSource> encoded;std::wstring name;
            bool preserveExternalEdit=false;
            if (!item.resource.empty() && !item.explicitSelection && !captured.contains(managedFile)) {
                const auto existing=originalPath(project,folder,item.resource);
                if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(existing))) && fileHash(profileReadPath(existing))!=hash) {
                    preserveExternalEdit=true;original=profileReadPath(existing);
                    name=wide(item.resource.value("originalName",pathText(existing.filename())));
                }
            }
            if (preserveExternalEdit) {}
            else if (item.kind=="audio") {original=profileReadPath(item.path);name=wide(item.resource.value("originalName",managedFile));}
            else if (const auto capture=captured.find(managedFile);capture!=captured.end() && !capture->second.value("deferred",false)) {
                original=child(root,capture->second.at("capturedPath").get<std::string>());
                original=profileReadPath(original);
                if (!std::filesystem::is_regular_file(profile_detail::ioPath(original)) ||
                    fileHash(original)!=capture->second.at("sha256").get<std::string>() ||
                    capture->second.at("sha256").get<std::string>()!=hash) throw HRESULT_FROM_WIN32(ERROR_CRC);
                name=wide(capture->second.at("originalName").get<std::string>());
            } else if (!item.resource.empty()) {
                const auto existing=originalPath(project,folder,item.resource);
                if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(existing))) && fileHash(profileReadPath(existing))==hash) {
                    original=profileReadPath(existing);name=existing.filename().wstring();
                }
            }
            if (item.kind=="image" && original.empty()) {
                const auto imports=child(root,"asset-resources/.imports/images");
                if (std::filesystem::is_directory(profile_detail::ioPath(imports)))
                    for (const auto& file:std::filesystem::directory_iterator(profile_detail::ioPath(imports))) {
                        if (!file.is_regular_file() || pathText(file.path().stem())!=hash) continue;
                        const auto path=profile_detail::normalized(file.path());profile_detail::ordinaryPath(root,path);
                        if (fileHash(path)!=hash) throw HRESULT_FROM_WIN32(ERROR_CRC);
                        original=path;name=imageAssetOriginalName(profileReadPath(item.path));
                        if (const auto capture=captured.find(managedFile);capture!=captured.end() && capture->second.contains("originalName"))
                            name=wide(capture->second.at("originalName").get<std::string>());
                        break;
                    }
            }
            if (item.kind=="image" && original.empty()) {
                encoded=readImageAssetSource(profileReadPath(item.path));
                if (!encoded) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
                    L"이 GIF의 편집 원본을 찾을 수 없습니다. 원본을 다시 선택한 뒤 Studio 저장을 다시 요청하세요.",
                    "failed",Json::array({{{"kind","asset-default-original-missing"},{"assetId",id},{"resourceId",item.id}}}),"ASSET_DEFAULT_ORIGINAL_MISSING"};
                name=encoded->originalName;
            }
            auto extension=Path(name).extension().wstring();
            std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
            if (extension.empty()) throw E_INVALIDARG;
            std::string relative;
            if (!item.resource.empty() && (retainRootSource || item.resource.value("sourceBase",std::string{})!="resources")) {
                auto path=pathValue(item.resource.at("source").get<std::string>());path.replace_extension(extension);relative=narrow(path.generic_wstring());
            } else relative=(item.kind=="image"?"images/":"audio/")+item.hint+"/"+item.id+narrow(extension);
            const auto target=child(retainRootSource?project/L"@AssetResources":folder,relative);
            if (!preserveExternalEdit && !retainRootSource && (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(target))) || fileHash(profileReadPath(target))!=hash)) {
                const auto stage=profileWritePath(target,false);
                if (!original.empty()) copyFile(original,stage);
                else {
                    std::filesystem::create_directories(profile_detail::ioPath(stage.parent_path()));
                    std::ofstream out(profile_detail::ioPath(stage),std::ios::binary|std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(encoded->bytes.data()),static_cast<std::streamsize>(encoded->bytes.size()));
                    out.flush();if (!out) throw E_FAIL;
                }
                if (fileHash(stage)!=hash) throw HRESULT_FROM_WIN32(ERROR_CRC);++filesWritten;
            }
            auto resource=item.resource;
            resource["id"]=item.id;resource["kind"]=item.kind;resource["source"]=relative;
            resource["originalName"]=narrow(name);resource["bindings"]=item.bindings;resource.erase("sourceBase");
            if (retainRootSource) resource["sourceBase"]="resources";
            index["resources"].push_back(resource);
            for (const auto& binding:item.bindings) recordBinding(binding,managedFile,target);
            if (item.kind=="image") {
                const auto visual=imageVisualFor(stable.imageVisuals,item.path.wstring());
                if (!visual.isDefault()) data["imageVisuals"][item.id]=resource_data::visual(visual);
            }
        }
        std::map<Path,std::size_t,SourceLess> emittedImages;
        for (std::size_t offset=0;offset<index["resources"].size();++offset) {
            const auto& resource=index["resources"][offset];
            if (resource.at("kind")=="image") emittedImages.emplace(originalPath(project,folder,resource),offset);
        }
        for (const auto& image:originals) {
            auto found=emittedImages.find(image.source);
            if (found==emittedImages.end()) {
                auto resource=image.resource;
                if (resource.empty()) for (const auto& old:oldIndex.at("resources"))
                    if (old.at("kind")=="image" && profile_detail::same(originalPath(project,folder,old),image.source)) {resource=old;break;}
                auto resourceId=resource.value("id",std::string{});
                if (resourceId.empty() || usedIds.contains(resourceId)) resourceId="image-"+uuid();
                usedIds.insert(resourceId);
                const bool local=profile_detail::within(profile_detail::normalized(folder),image.source);
                const auto base=profile_detail::normalized(local?folder:project/L"@AssetResources");
                auto part=image.source.begin();for (auto at=base.begin();at!=base.end();++at) ++part;
                Path relative;for (;part!=image.source.end();++part) relative/=*part;
                resource["id"]=resourceId;resource["kind"]="image";resource["source"]=narrow(relative.generic_wstring());
                resource["originalName"]=pathText(image.source.filename());resource["bindings"]=Json::array();resource.erase("sourceBase");
                if (!local) resource["sourceBase"]="resources";
                const auto offset=index["resources"].size();index["resources"].push_back(std::move(resource));
                found=emittedImages.emplace(image.source,offset).first;
            }
            auto& resource=index["resources"][found->second];resource["bindings"].push_back(image.binding);
            recordBinding(image.binding,pathText(image.managed.filename()),image.source);
            const auto visual=imageVisualFor(stable.imageVisuals,image.managed.wstring());
            if (!visual.isDefault()) data["imageVisuals"][resource.at("id").get<std::string>()]=resource_data::visual(visual);
        }
        for (const auto& object:stable.objects) if (!inheritedSlotImages.contains(object.id) && (object.basic.image ||
            (oldData.contains("objects") && oldData.at("objects").contains(std::to_string(object.id)))))
            data["objects"][std::to_string(object.id)]=resource_data::object(object);
        for (const auto& playlist:stable.audio.playlists) {
            Json tracks=Json::array(),files=Json::array();
            for (const auto& path:playlist.tracks) {tracks.push_back(media.at(keyFor("audio",path)).id);files.push_back(pathText(Path(path).filename()));}
            index["playlists"].push_back({{"scriptId",playlist.scriptId},{"playlistId",playlist.id},{"tracks",tracks}});
            data["audioPlaylists"][playlist.scriptId+"/"+playlist.id]={{"name",narrow(playlist.name)}};
            state["acceptedPlaylists"]["playlist/"+playlist.scriptId+"/"+playlist.id]=Json::array({files});
        }
        state["indexHash"]=textHash(index.dump());validateData(data,id);
        publishDirectory(profileReadPath(native),project/L"content/assets"/wide(slug)/L"revisions/r1.dev.40");
        const auto writeJson=[&](const Path& path,const Json& value) {
            if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path))) && readJson(path)==value) return;
            writeText(profileWritePath(path,false),value.dump(2));
        };
        writeJson(indexPath,index);writeJson(dataPath,data);
        writeJson(project/L"content/assets"/wide(slug)/L"revisions/r1.dev.40/resource-bindings.json",state);
        refreshed.insert(id);
        resultDiagnostics.push_back({{"kind","asset-default-resources-saved"},{"assetId",id},{"slug",slug},{"filesWritten",filesWritten}});
    }
    if (savedInfo.contains("resourceLayerSelections") && savedInfo["resourceLayerSelections"].contains("instances")) {
        auto& entries=savedInfo["resourceLayerSelections"]["instances"];
        for (auto instance=entries.begin();instance!=entries.end();) {
            if (!refreshed.contains(instance.value().value("assetId",std::string{}))) {++instance;continue;}
            auto& objects=instance.value()["objects"];
            for (auto object=objects.begin();object!=objects.end();) {
                if (object.value().contains("image") && object.value()["image"].value("layer",std::string{})=="default-draft") object.value().erase("image");
                if (object.value().empty()) object=objects.erase(object);else ++object;
            }
            if (objects.empty()) instance=entries.erase(instance);else ++instance;
        }
        auto& layers=savedInfo["resourceLayerSelections"];
        if (layers.contains("authoredObjects")) {
            auto& authored=layers["authoredObjects"];
            for (auto object=authored.begin();object!=authored.end();) {
                if (refreshed.contains(object.value().value("assetId",std::string{}))) object=authored.erase(object);else ++object;
            }
            if (authored.empty()) layers.erase("authoredObjects");
        }
        if (entries.empty() && !layers.contains("authoredObjects")) savedInfo.erase("resourceLayerSelections");
        setMetadata(saved,savedInfo);
    }
}

LibraryResult LibraryManager::Impl::prepareAssetResources(const Json& command) {
    using namespace asset_resources;
    Json inputContext=Json::object();
    try {
    const auto project=checkedProject(command);
    profile_detail::ProjectSourceLock sourceReadLock(project);
    const auto recovery=recoverProjectSources(project,root);
    if (recovery.readOnly || FAILED(recovery.code)) throw E_ACCESSDENIED;
    const auto sources=project/L"@AssetResources",cache=profile_detail::normalized(project/L".cache/asset-resources");
    const auto output=cache/L"prepared"/wide(uuid()),converted=cache/(L"converted-v"+std::to_wstring(converterVersion));
    std::filesystem::create_directories(profile_detail::ioPath(output));
    struct TemporaryCandidate {
        Path cache,output;
        ~TemporaryCandidate() {try {if (std::filesystem::exists(profile_detail::ioPath(output))) profile_detail::removeOwned(cache,output);}catch(...){}}
    } temporary{cache,output};
    const auto requested=command.value("asset",std::string{});if (!requested.empty() && !safeId(requested)) throw E_INVALIDARG;
    const auto requestedId=command.value("assetId",std::string{});if (!requestedId.empty() && !safeId(requestedId)) throw E_INVALIDARG;
    std::vector<Path> sharedSources;
    if (command.value("includeSharedSources",false) && !requestedId.empty()) {
        for (const auto& folder:std::filesystem::directory_iterator(profile_detail::ioPath(sources))) {
            const auto defaults=profile_detail::normalized(folder.path()/L"default");
            const auto file=defaults/L"resources.json";
            if (!folder.is_directory() || !safeId(pathText(folder.path().filename())) ||
                !std::filesystem::is_regular_file(profile_detail::ioPath(file))) continue;
            profile_detail::ordinaryPath(sources,file);
            const auto index=readJson(file);
            if (index.value("assetId",std::string{})!=requestedId) continue;
            sharedSources=linkedImageSources(project,defaults,index);
            break;
        }
        for (const auto& path:command.value("draftImageSources",Json::array()))
            sharedSources.push_back(child(sources,path.get_ref<const std::string&>()));
    }
    const auto sharesImageSource=[&](const Path& path) {
        return std::ranges::any_of(sharedSources,[&](const Path& shared){return profile_detail::same(path,shared);});
    };
    Json plan={{"format","WallpaperHUD.PreparedAssetResources"},{"version",1},{"projectRoot",pathText(project)},
        {"assets",Json::array()},{"guards",Json::array()},{"diagnostics",Json::array()}};
    std::map<Path,std::string> originalHashes;
    const auto observeOriginal=[&](const Path& original) -> const std::string& {
        const auto [found,inserted]=originalHashes.try_emplace(original);
        auto& digest=found->second;
        if (inserted) {
            if (std::filesystem::is_regular_file(profile_detail::ioPath(original))) digest=fileHash(original);
            plan["guards"].push_back({{"path",pathText(original)},{"hash",digest},{"missing",digest.empty()}});
        }
        return digest;
    };
    unsigned convertedCount=0,reused=0,missingCount=0;bool changed=false,matched=requested.empty() && requestedId.empty();
    if (std::filesystem::is_directory(profile_detail::ioPath(sources))) for (const auto& folder:std::filesystem::directory_iterator(profile_detail::ioPath(sources))) {
        if (!folder.is_directory()) continue;
        const auto slug=pathText(folder.path().filename());if (!safeId(slug) || (!requested.empty() && requested!=slug)) continue;
        const auto defaultFolder=profile_detail::normalized(folder.path()/L"default");
        const auto indexPath=defaultFolder/L"resources.json";
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(indexPath))) continue;
        inputContext={{"asset",slug},{"indexPath",pathText(indexPath)}};
        profile_detail::ordinaryPath(project,profile_detail::normalized(indexPath));
        const auto index=readJson(indexPath);
        const bool requestedAsset=requestedId.empty() || index.value("assetId",std::string{})==requestedId;
        if (!requestedAsset) {
            if (sharedSources.empty()) continue;
            if (!std::ranges::any_of(linkedImageSources(project,defaultFolder,index),sharesImageSource)) continue;
        } else matched=true;
        if (index.value("format",std::string{})!="WallpaperHUD.AssetResourceSources" || exactVersion(index)!=1 ||
            !index.at("resources").is_array() || index.at("resources").size()>stateLimits::objects) throw E_INVALIDARG;
        const auto dataPath=defaultFolder/L"data.json";
        const auto data=readJson(dataPath);validateData(data,index.at("assetId").get<std::string>());
        const auto dataHash=textHash(data.dump());
        const auto source=profile_detail::normalized(project/L"content/assets"/wide(slug)/L"revisions/r1.dev.40");
        auto manifest=readJson(source/L"manifest.json");
        if (manifest.at("assetId")!=index.at("assetId") || !mutableDevelopmentHead(40,manifest) || manifest.at("devRevision")!="r1.dev.40") throw E_INVALIDARG;
        Json before=Json::array();sourceGuards(before,source,manifest);
        const auto previousBundle=compileAssetScripts(source,manifest);
        const auto previousManifest=enrichScriptManifest(manifest,previousBundle);
        const auto galleryPath=profile_detail::normalized(defaultFolder/L"gallery.json");
        profile_detail::ordinaryPath(defaultFolder,galleryPath);
        const bool hasGallery=std::filesystem::is_regular_file(profile_detail::ioPath(galleryPath));
        const auto rawGallery=hasGallery?readJson(galleryPath):Json();
        const auto priorPackaged=previousManifest.value(asset_gallery::manifestField,Json::object());
        auto linkedObjectImages=requestedAsset?Json::object():
            priorPackaged.value(asset_gallery::linkedObjectImagesField,Json::object());
        auto linkedPrefabImages=requestedAsset?Json::object():
            priorPackaged.value(asset_gallery::linkedPrefabImagesField,Json::object());
        std::vector<std::pair<Path,std::string>> gallerySources;
        if (hasGallery) for (const auto& image:rawGallery.at("images"))
            gallerySources.emplace_back(child(defaultFolder,image.at("source").get_ref<const std::string&>()),
                image.at("id").get<std::string>());
        const auto indexHash=textHash(index.dump());
        std::set<std::string> detached;
        Json acceptedBindings=Json::object(),acceptedPlaylists=Json::object();
        const auto bindingState=source/L"resource-bindings.json";
        if (std::filesystem::is_regular_file(profile_detail::ioPath(bindingState))) {
            const auto state=readJson(bindingState);
            if (state.value("indexHash",std::string{})==indexHash) {
                for (const auto& value:state.at("detached")) detached.insert(value.get<std::string>());
                acceptedBindings=state.value("acceptedBindings",Json::object());
                acceptedPlaylists=state.value("acceptedPlaylists",Json::object());
            }
        }
        plan["guards"].push_back({{"path",pathText(indexPath)},{"hash",fileHash(indexPath)}});
        plan["guards"].push_back({{"path",pathText(dataPath)},{"hash",fileHash(dataPath)}});
        const auto destination=output/wide(slug);std::filesystem::create_directories(profile_detail::ioPath(destination));
        std::map<std::string,Json> documents;std::map<std::string,Json> descriptors;
        for (const auto& script:manifest.at("scripts")) {
            const auto id=script.at("id").get<std::string>();documents.emplace(id,readJson(source/pathValue(script.at("path").get<std::string>())));
        }
        auto editorLayouts=previousBundle.objectEditorLayouts;
        const auto variants=requestedAsset?readAuthoringPrefabVariants(source,manifest):std::nullopt;
        if (variants) {
            for (auto& [_,document]:documents) variants->apply(document);
            variants->applyLayouts(editorLayouts);
            manifest.at(editor_layouts::manifestKey)["sha256"]=textHash(editorLayouts.dump());
        }
        for (const auto& resource:manifest.at("resources")) {
            const auto path=resource.at("path").get<std::string>();descriptors.emplace(path,resource);
        }
        if (requestedAsset) applySourceData(documents,data);
        Json resolved=Json::object();std::set<std::string> identities,usedBindings;
        Json previousBindings=Json::object(),previousPlaylists=Json::object(),nineSliceUpdates=Json::object();
        Json preservedGalleryBindings=Json::object();
        std::map<std::string,std::set<std::string>> visuals;
        std::map<std::string,std::string> refreshedSlotSkins;
        std::map<std::string,std::map<std::string,std::string>> resourceNames;
        const auto addResourceName=[&](const std::string& relative,const Path& original) {
            const auto name=pathText(original.filename());
            resourceNames[relative].try_emplace(asset_resource_repository::normalizeName(name),name);
        };
        const auto resolve=[&](const std::string& kind,const Path& original,const std::string& key) -> Json {
            Path artifact;bool wasReused=false;
            std::optional<std::string> verifiedDigest;
            if (kind=="image") {
                artifact=imageAssetPath(converted/L"images",bytesKey(key));
                const auto receipt=Path(artifact.wstring()+L".json");
                verifiedDigest=verifiedCacheDigest(artifact,receipt);
                wasReused=verifiedDigest.has_value();
                const auto existing="resources/"+pathText(artifact.filename());
                if (!wasReused && descriptors.contains(existing)) {
                    const auto candidate=source/pathValue(existing);
                    if (std::filesystem::is_regular_file(profile_detail::ioPath(candidate)) &&
                        fileHash(candidate)==descriptors.at(existing).at("sha256").get<std::string>()) {
                        static_cast<void>(readImageAsset(candidate,{}));copyFile(candidate,artifact);
                        writeText(receipt,Json{{"hash",fileHash(artifact)}}.dump());wasReused=true;
                    }
                }
                if (!wasReused) {
                    auto decoded=decodeImage(original.wstring());
                    if (!decoded->atlas.empty() && fileHash(original)!=key) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    writeImageAsset(artifact,original,bytesKey(key),decoded,{});
                    writeText(receipt,Json{{"hash",fileHash(artifact)}}.dump());
                }
            } else {
                if (!supportedAudioExtension(original)) throw E_INVALIDARG;
                artifact=converted/L"audio"/(wide(key)+canonicalAudioExtension(original));
                const auto receipt=Path(artifact.wstring()+L".json");
                verifiedDigest=verifiedCacheDigest(artifact,receipt);
                wasReused=verifiedDigest.has_value();
                const auto existing="resources/audio/"+pathText(artifact.filename());
                if (!wasReused && descriptors.contains(existing)) {
                    const auto candidate=source/pathValue(existing);
                    if (std::filesystem::is_regular_file(profile_detail::ioPath(candidate)) &&
                        fileHash(candidate)==descriptors.at(existing).at("sha256").get<std::string>() && verifyAudioAsset(candidate,key)) {
                        copyFile(candidate,artifact);writeText(receipt,Json{{"hash",fileHash(artifact)}}.dump());wasReused=true;
                    }
                }
                if (!wasReused) {
                    static_cast<void>(probeAudioFile(original,{}));
                    copyFile(original,artifact);
                    if (!verifyAudioAsset(artifact,key)) throw E_INVALIDARG;
                    writeText(receipt,Json{{"hash",fileHash(artifact)}}.dump());
                }
            }
            if (wasReused) ++reused;else ++convertedCount;
            const auto runtimeFile=pathText(artifact.filename()),relative=(kind=="audio"?"resources/audio/":"resources/")+runtimeFile;
            Json descriptor={{"kind",kind},{"path",relative},{"runtimeFile",runtimeFile},
                {"sha256",verifiedDigest?*verifiedDigest:fileHash(artifact)}};
            descriptors[relative]=descriptor;copyFile(artifact,destination/pathValue(relative));
            resourceNames.try_emplace(relative);
            Json value={{"path",relative},{"runtimeFile",runtimeFile},{"artifact",pathText(artifact)},{"sha256",descriptor.at("sha256")}};
            if (kind=="image") {
                const auto header=imageHeader(artifact);
                for (const auto& field:header.items()) value[field.key()]=field.value();
            }
            return value;
        };
        const auto silence=converted/L"silence.wav";
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(silence))) silentWave(silence);
        const auto silentHash=fileHash(silence);
        for (const auto& resource:index.at("resources")) {
            profileCancellationPoint();
            if (resource.contains("id") && resource.at("id").is_string()) inputContext["resourceId"]=resource.at("id");
            const auto id=resource.at("id").get<std::string>(),kind=resource.at("kind").get<std::string>();
            if (!safeId(id) || !identities.insert(id).second || (kind!="image" && kind!="audio") ||
                !resource.at("bindings").is_array()) throw E_INVALIDARG;
            const auto resize=resource.value("resizeNineSlice",std::string("preserve"));
            if (resize!="preserve" && resize!="proportional") throw E_INVALIDARG;
            auto original=originalPath(project,defaultFolder,resource);
            if (!requestedAsset && (kind!="image" || !sharesImageSource(original))) continue;
            const auto& sourceHash=observeOriginal(original);
            const bool missing=sourceHash.empty();
            if (missing) {
                ++missingCount;
                Json warning={{"kind","asset-resource-missing"},{"assetId",index.at("assetId")},{"resourceId",id},
                    {"path",pathText(original)},{"message","원본 리소스가 없어 대체 표시 또는 무음으로 갱신합니다."}};
                plan["diagnostics"].push_back(warning);
                try {HUD_LOG_EVENT(LogLevel::Warn,"asset-resource","source_missing",warning);}catch(...){}
                if (kind=="audio") original=silence;
                else {
                    unsigned width=64,height=64;
                    for (const auto& binding:resource.at("bindings")) {
                        const auto scriptId=binding.at("scriptId").get<std::string>();
                        const auto previous=objectPath(documents.at(scriptId),binding).get<std::string>();
                        if (!previous.empty() && std::filesystem::is_regular_file(profile_detail::ioPath(source/pathValue(previous)))) {
                            auto image=readImageAsset(source/pathValue(previous),{});width=image->width;height=image->height;break;
                        }
                    }
                    const auto& bindings=resource.at("bindings");
                    const bool objectPlaceholder=std::any_of(bindings.begin(),bindings.end(),[](const Json& binding){
                        return binding.at("field")=="image" || binding.at("field")=="prefab-image";
                    });
                    const auto prefix=objectPlaceholder?L"missing-object-v1-":L"missing-";
                    original=converted/(prefix+std::to_wstring(width)+L"x"+std::to_wstring(height)+L".png");
                    if (!std::filesystem::is_regular_file(profile_detail::ioPath(original))) png(original,width,height,objectPlaceholder);
                }
            }
            auto value=resolve(kind,original,missing?fileHash(original):sourceHash);value["missing"]=missing;resolved[id]=value;
            if (!missing) addResourceName(value.at("path").get_ref<const std::string&>(),original);
            for (const auto& binding:resource.at("bindings")) {
                const auto identity=binding.dump();if (!usedBindings.insert(identity).second) throw E_INVALIDARG;
                const auto scriptId=binding.at("scriptId").get<std::string>();
                auto& path=objectPath(documents.at(scriptId),binding);const auto previous=path.get<std::string>();
                previousBindings[identity]=previous;
                if (detached.contains(identity)) continue;
                const auto& replacement=value.at("path").get_ref<const std::string&>();
                const auto replacesDefinition=resource.contains("replacementPrefabId") &&
                    std::ranges::none_of(previousBundle.publicDefinitions,[&](const Json& definition) {
                        return definition.at("prefabId")==resource.at("replacementPrefabId") &&
                            definition.contains("sourceObjectId") && definition.at("sourceObjectId")==binding.at("objectId");
                    });
                if (binding.at("field")=="image")
                    linkedObjectImages.erase(std::to_string(stateUnsigned(binding.at("objectId"))));
                if (binding.at("field")=="prefab-image")
                    linkedPrefabImages.erase(binding.at("prefabId").get_ref<const std::string&>());
                if (kind=="image" && !missing && binding.at("field")=="image" && previous!=replacement &&
                    !replacesDefinition) {
                    const auto galleryImage=std::ranges::find_if(gallerySources,[&](const auto& entry){
                        return profile_detail::same(entry.first,original);
                    });
                    if (galleryImage!=gallerySources.end()) {
                        // An image can be part of the exact definition of another
                        // object through a shared helper. Keep the authored image
                        // and apply the gallery image only to current use.
                        accept(acceptedBindings[identity],fileName(previous));
                        accept(acceptedBindings[identity],value.at("runtimeFile"));
                        preservedGalleryBindings[identity]=galleryImage->second;
                        linkedObjectImages[std::to_string(stateUnsigned(binding.at("objectId")))]=
                            {{"imageId",galleryImage->second},{"runtimeFile",fileName(previous)}};
                        continue;
                    }
                }
                if (kind=="image") if (const auto update=resizeSourceSlice(documents.at(scriptId),binding,value,resource,source))
                    nineSliceUpdates[identity]=*update;
                if (kind=="image") validateImageBinding(documents.at(scriptId),binding,value,index,resource,
                    originalPath(project,defaultFolder,resource));
                accept(acceptedBindings[identity],fileName(previous));
                accept(acceptedBindings[identity],value.at("runtimeFile"));
                bool retainPrefabImage=false;
                if (!missing && previous!=replacement && binding.at("field")=="prefab-image") {
                    const auto& prefabs=documents.at(scriptId).at("editMode").at("prefabs");
                    const auto prefab=std::ranges::find_if(prefabs,[&](const Json& row) {
                        return row.at("id")==binding.at("prefabId");
                    });
                    if (prefab!=prefabs.end() && prefab->contains("slotAppearance")) {
                        // The published prefab keeps its exact image and slice boundaries.
                        // The gallery entry can publish the new pixels under its stable image ID.
                        const auto [found,inserted]=refreshedSlotSkins.emplace(previous,replacement);
                        if (!inserted && found->second!=replacement) throw E_INVALIDARG;
                        retainPrefabImage=true;
                    } else {
                        const auto galleryImage=std::ranges::find_if(gallerySources,[&](const auto& entry) {
                            return profile_detail::same(entry.first,original);
                        });
                        if (prefab!=prefabs.end() && galleryImage!=gallerySources.end()) {
                            linkedPrefabImages[binding.at("prefabId").get_ref<const std::string&>()]=
                                {{"imageId",galleryImage->second},{"runtimeFile",fileName(previous)}};
                            retainPrefabImage=true;
                        }
                    }
                }
                if (!retainPrefabImage) path=replacement;
                if (kind=="image" && !previous.empty())
                    visuals[pathText(pathValue(previous).stem())].insert(pathText(pathValue(replacement).stem()));
            }
        }
        bool needsSilence=false;
        if (requestedAsset) for (const auto& playlist:index.value("playlists",Json::array())) {
            const auto scriptId=playlist.at("scriptId").get<std::string>(),id=playlist.at("playlistId").get<std::string>();
            const auto playlistKey="playlist/"+scriptId+"/"+id;
            for (const auto& value:documents.at(scriptId).at("audioPlaylists")) if (value.at("id")==id) {
                Json files=Json::array();for (const auto& path:value.at("tracks")) files.push_back(fileName(path));
                previousPlaylists[playlistKey]=files;
            }
            if (detached.contains(playlistKey)) continue;
            accept(acceptedPlaylists[playlistKey],previousPlaylists.at(playlistKey));
            Json tracks=Json::array();std::set<std::string> unique;
            for (const auto& key:playlist.at("tracks")) {
                const auto& value=resolved.at(key.get<std::string>());
                if (!value.at("missing").get<bool>() && unique.insert(value.at("path").get<std::string>()).second) tracks.push_back(value.at("path"));
            }
            if (tracks.empty()) {
                if (!resolved.contains("_silence")) {auto value=resolve("audio",silence,silentHash);value["missing"]=true;resolved["_silence"]=value;}
                tracks.push_back(resolved.at("_silence").at("path"));needsSilence=true;
            }
            bool found=false;for (auto& value:documents.at(scriptId).at("audioPlaylists")) if (value.at("id")==id) {value["tracks"]=tracks;found=true;}
            if (!found) throw E_INVALIDARG;
            Json files=Json::array();for (const auto& path:tracks) files.push_back(fileName(path));
            accept(acceptedPlaylists[playlistKey],files);
        }
        (void)needsSilence;
        Json* editMode=nullptr;
        for (auto& [_,document]:documents) if (document.contains("editMode")) editMode=&document.at("editMode");
        auto appliedIndex=index;
        if (!requestedAsset) {
            auto& resources=appliedIndex.at("resources");
            std::erase_if(resources.get_ref<Json::array_t&>(),[&](const Json& row) {
                return !resolved.contains(row.at("id").get_ref<const std::string&>());
            });
            appliedIndex.erase("playlists");
        }
        for (auto& resource:appliedIndex.at("resources"))
            if (resource.contains("replacementPrefabId") && resource.at("bindings").size()==1 &&
                preservedGalleryBindings.contains(resource.at("bindings").front().dump()))
                resource.erase("replacementPrefabId");
        replacePublicImagePrefabs(editMode,previousManifest,appliedIndex,detached);
        std::set<std::string> finalReferences,referencedImageKeys;
        for (const auto& [_,document]:documents) collectReferences(document,finalReferences);
        for (const auto& relative:finalReferences) {
            const auto found=descriptors.find(relative);
            if (found!=descriptors.end() && found->second.value("kind",std::string{})=="image")
                referencedImageKeys.insert(pathText(pathValue(relative).stem()));
        }
        for (auto& [_,document]:documents) remapVisuals(document,visuals,referencedImageKeys);
        if (requestedAsset)
            applySourceVisualData(documents,index,data,resolved,visuals,manifest.at("scripts").at(0).at("id").get<std::string>());
        std::set<std::string> references;
        for (auto& script:manifest.at("scripts")) {
            auto& document=documents.at(script.at("id").get<std::string>());
            collectReferences(document,references);script["sha256"]=textHash(document.dump());
            writeText(destination/pathValue(script.at("path").get<std::string>()),document.dump(2));
        }
        bool hasSlotSkins=false;
        plan["guards"].push_back({{"path",pathText(galleryPath)},{"hash",hasGallery?fileHash(galleryPath):std::string{}},
            {"missing",!hasGallery}});
        if (hasGallery) {
            inputContext["galleryPath"]=pathText(galleryPath);
            const auto& raw=rawGallery;
            const auto gallery=asset_gallery::readLayout(raw);
            hasSlotSkins=gallery.hasSlotSkins();
            Json packaged={{"version",1},{"folders",raw.at("folders")},{"images",Json::array()}};
            const auto priorImages=priorPackaged.value("images",Json::array());
            std::array<Json,asset_resource_localization::locales.size()> names;
            if (std::ranges::any_of(gallery.folders,&asset_gallery::Folder::localizedNames)) {
                for (std::size_t i=0;i<names.size();++i) {
                    const auto locale=asset_resource_localization::locales[i];
                    const auto file=child(defaultFolder,"locales/"+std::string(locale)+".json");
                    observeOriginal(file);
                    names[i]=asset_resource_localization::load(defaultFolder,locale);
                }
            }
            std::set<std::string_view> localizedFolders;
            for (std::size_t i=0;i<gallery.folders.size();++i) {
                const auto& folder=gallery.folders[i];
                if (folder.localizedNames) localizedFolders.insert(folder.id);
                packaged["folders"].at(i).erase("localizedNames");
            }
            std::set<std::wstring> sourceKeys;
            for (std::size_t i=0;i<gallery.images.size();++i) {
                profileCancellationPoint();
                const auto& entry=gallery.images[i];
                const auto& relative=raw.at("images").at(i).at("source").get_ref<const std::string&>();
                inputContext["galleryImageId"]=entry.id;
                if (!relative.starts_with("images/") || !asset_gallery::text(relative,2048)) throw E_INVALIDARG;
                const auto original=child(defaultFolder,relative);
                const auto prior=std::ranges::find_if(priorImages,[&](const Json& row){return row.at("id")==entry.id;});
                auto key=original.wstring();
                std::transform(key.begin(),key.end(),key.begin(),[](wchar_t value){return static_cast<wchar_t>(towlower(value));});
                if (!sourceKeys.insert(std::move(key)).second) throw E_INVALIDARG;
                if (!requestedAsset && !sharesImageSource(original)) {
                    if (prior!=priorImages.end()) {
                        references.insert(prior->at("resource").get<std::string>());
                        packaged["images"].push_back(*prior);
                    }
                    continue;
                }
                const auto extension=original.extension().wstring();
                if (_wcsicmp(extension.c_str(),L".png") && _wcsicmp(extension.c_str(),L".jpg") &&
                    _wcsicmp(extension.c_str(),L".jpeg") && _wcsicmp(extension.c_str(),L".bmp") &&
                    _wcsicmp(extension.c_str(),L".gif")) throw E_INVALIDARG;
                const auto& sourceHash=observeOriginal(original);
                const bool missing=sourceHash.empty();
                if (missing) {
                    ++missingCount;
                    plan["diagnostics"].push_back({{"kind","asset-gallery-source-missing"},{"assetId",manifest.at("assetId")},
                        {"imageId",entry.id},{"path",pathText(original)}});
                    if (entry.isSlotSkin() || entry.highlightOnly) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
                    continue;
                }
                const auto resourcePath="resources/"+sourceHash+".whasset";
                if (!descriptors.contains(resourcePath) ||
                    !std::filesystem::is_regular_file(profile_detail::ioPath(destination/pathValue(resourcePath))))
                    (void)resolve("image",original,sourceHash);
                addResourceName(resourcePath,original);
                references.insert(resourcePath);
                Json image={{"id",entry.id},{"folderId",entry.folderId},{"name",entry.name},{"resource",resourcePath},
                    {"resourceName",pathText(original.filename())}};
                if (localizedFolders.contains(entry.folderId)) {
                    asset_gallery::LocalizedName labels{asset_resource_localization::nameFor(names[0],relative),
                        asset_resource_localization::nameFor(names[1],relative)};
                    if (!labels.ko.empty() && !labels.en.empty()) image["labels"]=asset_gallery::writeLabels(labels);
                }
                if (entry.isSlotSkin()) image["highlightId"]=entry.highlightId;
                if (entry.nineSlice) {
                    const auto header=imageHeader(destination/pathValue(resourcePath));
                    const auto compatible=[&](const ImageNineSlice& slice) {
                        return !header.at("atlas").get<bool>() && validImageNineSlice(slice,
                            header.at("width").get<std::uint32_t>(),header.at("height").get<std::uint32_t>());
                    };
                    auto slice=*entry.nineSlice;
                    if (!compatible(slice) && !header.at("atlas").get<bool>() &&
                        prior!=priorImages.end() && prior->contains("nineSlice")) {
                        const auto authored=prior->value("sourceNineSlice",prior->at("nineSlice"));
                        if (resource_data::readNineSlice(authored)==slice) {
                            const auto priorPath=child(source,prior->at("resource").get<std::string>());
                            const auto oldHeader=imageHeader(priorPath);
                            const auto oldSlice=resource_data::readNineSlice(prior->at("nineSlice"));
                            slice=proportionalSlice(oldSlice,oldHeader,header);
                            image["sourceNineSlice"]=authored;
                        }
                    }
                    if (!compatible(slice))
                        throw LibraryFailure{E_INVALIDARG,L"이미지 보관함의 9슬라이스 경계가 새 원본 크기에 맞지 않습니다. "+original.wstring(),
                            "failed",Json::array({{{"kind","asset-resource-incompatible"},{"assetId",manifest.at("assetId")},
                                {"imageId",entry.id},{"path",pathText(original)},{"width",header.at("width")},{"height",header.at("height")}}}),
                            "ASSET_RESOURCE_INCOMPATIBLE"};
                    image["nineSlice"]=resource_data::nineSlice(slice);
                }
                packaged["images"].push_back(std::move(image));
            }
            auto retained=priorPackaged.value(asset_gallery::retainedSlotSkinsField,Json::object());
            for (const auto& row:priorImages) if (row.contains("highlightId")) {
                const auto& fallback=row.at("resource").get_ref<const std::string&>();
                if (!finalReferences.contains(fallback)) continue;
                if (std::ranges::any_of(packaged.at("images"),[&](const Json& next) {
                    return next.at("id")==row.at("id") && next.at("resource")!=fallback && next.contains("highlightId");
                })) retained[fileName(row.at("resource"))]={{"imageId",row.at("id")},{"nineSlice",row.at("nineSlice")}};
            }
            if (!refreshedSlotSkins.empty()) {
                const auto previousGallery=asset_gallery::readPackage(previousManifest);
                for (const auto& [fallback,replacement]:refreshedSlotSkins) {
                    const auto path=pathValue(fallback);
                    const auto* skin=previousGallery.slotSkin(path);
                    const auto* slice=previousGallery.nineSliceForImage(path);
                    if (!skin || !slice || !std::ranges::any_of(packaged.at("images"),[&](const Json& row) {
                        return row.at("id")==skin->id && row.at("resource")==replacement && row.contains("highlightId");
                    })) throw E_INVALIDARG;
                    retained[pathText(path.filename())]={{"imageId",skin->id},{"nineSlice",resource_data::nineSlice(*slice)}};
                }
            }
            for (auto entry=retained.begin();entry!=retained.end();) {
                const auto fallback="resources/"+entry.key();
                const bool stillUsed=finalReferences.contains(fallback) && std::ranges::any_of(packaged.at("images"),[&](const Json& row) {
                    return row.at("id")==entry.value().at("imageId") && row.at("resource")!=fallback && row.contains("highlightId");
                });
                if (stillUsed) ++entry;
                else entry=retained.erase(entry);
            }
            if (!retained.empty()) packaged[asset_gallery::retainedSlotSkinsField]=std::move(retained);
            if (!linkedObjectImages.empty()) packaged[asset_gallery::linkedObjectImagesField]=std::move(linkedObjectImages);
            if (!linkedPrefabImages.empty()) packaged[asset_gallery::linkedPrefabImagesField]=std::move(linkedPrefabImages);
            manifest[asset_gallery::manifestField]=std::move(packaged);
        } else {
            if (!refreshedSlotSkins.empty()) throw E_INVALIDARG;
            manifest.erase(asset_gallery::manifestField);
        }
        auto contract=contentContract(manifest);
        setGalleryRequirement(contract,hasGallery,hasSlotSkins);
        manifest["contentContract"]=content::toJson(contract);
        auto originalResources=manifest.at("resources");manifest["resources"]=Json::array();
        std::vector<std::string> resourceOrder;std::set<std::string> emitted;
        for (const auto& descriptor:originalResources) {
            const auto relative=descriptor.at("path").get<std::string>();
            if (references.contains(relative) && emitted.insert(relative).second) resourceOrder.push_back(relative);
        }
        for (const auto& relative:references) if (emitted.insert(relative).second) resourceOrder.push_back(relative);
        for (const auto& relative:resourceOrder) {
            auto& descriptor=descriptors.at(relative);
            if (const auto found=resourceNames.find(relative);found!=resourceNames.end()) {
                auto& names=descriptor["names"]=Json::array();
                for (const auto& [_,name]:found->second) names.push_back(name);
            }
            manifest["resources"].push_back(descriptor);
            const auto target=destination/pathValue(relative);
            if (!std::filesystem::is_regular_file(profile_detail::ioPath(target))) copyFile(source/pathValue(relative),target);
            if (fileHash(target)!=descriptor.at("sha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
        }
        if (!editorLayouts.is_null()) writeText(child(destination,editor_layouts::member),editorLayouts.dump());
        if (variants) variants->verifyInputs();
        manifest["hash"]=textHash(assetScriptLogical(manifest).dump());
        const auto preparedBundle=compileAssetScripts(destination,manifest);
        requirePreservedPublicDefinitions(previousManifest,enrichScriptManifest(manifest,preparedBundle));
        writeText(destination/L"manifest.json",manifest.dump(2));
        const Json nextBindings={{"version",1},{"indexHash",indexHash},{"detached",detached},
            {"acceptedBindings",acceptedBindings},{"acceptedPlaylists",acceptedPlaylists}};
        writeText(destination/L"resource-bindings.json",nextBindings.dump(2));
        const bool assetChanged=manifest.at("hash")!=readJson(source/L"manifest.json").at("hash") ||
            !std::filesystem::is_regular_file(profile_detail::ioPath(bindingState)) || readJson(bindingState)!=nextBindings;changed=changed||assetChanged;
        plan["assets"].push_back({{"slug",slug},{"assetId",index.at("assetId")},{"index",index},{"resolved",resolved},
            {"source",pathText(source)},{"prepared",pathText(destination)},{"before",before},{"hash",manifest.at("hash")},
            {"previousBindings",acceptedBindings},{"previousPlaylists",acceptedPlaylists},{"detached",detached},
            {"nineSliceUpdates",nineSliceUpdates},{"preservedGalleryBindings",preservedGalleryBindings},
            {"data",data},{"dataHash",dataHash}});
        if (variants) plan["assets"].back()["prefabVariantInputs"]=variants->inputFingerprint();
        if (!requestedAsset) plan["assets"].back()["sharedImagesOnly"]=true;
    }
    if (!matched) throw LibraryFailure{HRESULT_FROM_WIN32(ERROR_NOT_FOUND),
        L"현재 에셋에 연결된 개발 리소스 원본이 없습니다.","failed",Json::array(),"ASSET_RESOURCE_SOURCE_NOT_FOUND"};
    Json fingerprint=Json::array({slotImageFollowLayoutMigration,standaloneLaunchOriginMigration});
    for (const auto& asset:plan.at("assets")) fingerprint.push_back({{"assetId",asset.at("assetId")},{"hash",asset.at("hash")},
        {"index",textHash(asset.at("index").dump())},{"dataHash",asset.at("dataHash")},
        {"bindings",textHash(readJson(pathValue(asset.at("prepared").get<std::string>())/L"resource-bindings.json").dump())}});
    plan["fingerprint"]=textHash(fingerprint.dump());plan["changed"]=changed;
    const auto finalOutput=cache/L"prepared"/wide(plan.at("fingerprint").get<std::string>());
    for (auto& asset:plan["assets"]) asset["prepared"]=pathText(finalOutput/wide(asset.at("slug").get<std::string>()));
    const auto preparedPath=finalOutput/L"prepared.json",receipt=output/L"prepared.json";
    writeText(receipt,plan.dump(2));
    profile_detail::ordinaryPath(cache,finalOutput);
    if (std::filesystem::exists(profile_detail::ioPath(finalOutput))) {
        if (!std::filesystem::is_directory(profile_detail::ioPath(finalOutput))) throw E_INVALIDARG;
        // Keep the fingerprint path available and replace only members verified by this preparation.
        for (const auto& asset:plan.at("assets")) {
            const auto slug=wide(asset.at("slug").get_ref<const std::string&>());
            repairPreparedAsset(output/slug,finalOutput/slug);
        }
        profile_detail::ordinaryPath(cache,preparedPath);
        profile_detail::move(receipt,preparedPath);
    } else profile_detail::move(output,finalOutput,false);
    auto details=plan.at("diagnostics");details.push_back({{"kind","asset-resources-prepared"},{"preparedPath",pathText(preparedPath)},
        {"changed",changed},{"fingerprint",plan.at("fingerprint")},{"converted",convertedCount},{"reused",reused},{"missing",missingCount}});
    return {S_OK,L"변경된 에셋 리소스 후보를 준비했습니다.",{},Json::array(),std::move(details)};
    } catch (const Json::exception& error) {
        inputContext["kind"]="asset-resource-invalid-json";inputContext["message"]=error.what();
        throw LibraryFailure{E_INVALIDARG,L"에셋 리소스 연결 JSON을 읽지 못했습니다: "+wide(error.what()),
            "failed",Json::array({inputContext}),"ASSET_RESOURCE_INVALID_JSON"};
    }
}

LibraryResult LibraryManager::Impl::mergePreparedEditMode(const Json& command,const ProbeState& current,
    const std::string& id,const Path& prepared,const Json& preparedManifest) {
    using namespace asset_resources;
    const auto mismatch=[] { throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH); };
    const auto oldHash=command.at("expectedEditModeBaseHash").get<std::string>();
    if (!isPrefabDigest(oldHash) || command.at("assetId")!=id) throw E_INVALIDARG;
    if (command.at("sceneId")!=current.sceneId || stateUnsigned(command.at("expectedGeneration"))!=current.generation)
        mismatch();
    const auto workspace=studioWorkspaceModel(current);
    auto info=metadata(current);
    auto& instances=info.at("instances");
    if (workspace.at("kind")!="asset" || workspace.at("id")!=id || workspace.at("baseDevRevision")!="r1.dev.40" ||
        instances.size()!=1 || instances.front().at("assetId")!=id || instances.front().at("devRevision")!="r1.dev.40" ||
        instances.front().at("hash")!=oldHash) mismatch();
    auto& instance=instances.front();
    const auto& asset=findAsset(id);
    if (revisionField(asset,"latestRevision")!=developmentContentRevision ||
        std::none_of(asset.at("revisions").begin(),asset.at("revisions").end(),[&](const Json& revision) {
            return revision.at("devRevision")=="r1.dev.40" && revision.at("hash")==oldHash;
        })) mismatch();

    const auto native=versionPath(id,developmentContentRevision);
    const auto installedPath=profileReadPath(native);
    auto manifest=readJson(installedPath/L"manifest.json");
    const auto installed=inspectAssetRevision(native,AssetRevisionStorage::Installed);
    if (manifest.at("hash")!=oldHash || installed.second.at("hash")!=oldHash ||
        installed.second.at("assetId")!=id || !mutableDevelopmentHead(developmentContentRevision,manifest) ||
        preparedManifest.at("devRevision")!="r1.dev.40") mismatch();
    auto authoring=asset_script::readWorkspace(current);
    asset_script::validateWorkspace(current,authoring);
    auto scripts=installed.second.at("assetScripts");
    if (assetEditModeDeclaration(scripts) || assetEditModeDeclaration(authoring.at("scripts"))) mismatch();

    const auto incoming=compileAssetScripts(prepared,preparedManifest);
    const auto incomingManifest=enrichScriptManifest(preparedManifest,incoming);
    const auto* declaration=assetEditModeDeclaration(incoming.descriptors);
    if (!declaration || !declaration->value("retainedDefinitions",Json::array()).empty()) throw E_INVALIDARG;
    const auto descriptor=*std::find_if(incoming.descriptors.begin(),incoming.descriptors.end(),
        [](const Json& value){return value.contains("editMode");});
    const auto scriptId=descriptor.at("id").get<std::string>(), relative=descriptor.at("path").get<std::string>();
    auto document=readJson(child(prepared,relative));
    if (!descriptor.at("objectIds").empty() || !descriptor.at("userControls").empty() ||
        !asset_common::options(descriptor).empty() || !document.at("links").empty() ||
        !document.value("particleDefinitions",Json::array()).empty() || !document.value("audioPlaylists",Json::array()).empty())
        throw E_INVALIDARG;
    const auto menu=parseAssetMenuDeclaration(*declaration);
    if (menu.prefabs.empty()) throw E_INVALIDARG;
    const auto appendScript=[&](Json& list,Json value) {
        unsigned order=0;
        for (const auto& script:list) {
            if (script.at("id")==scriptId || asset_script::pathKey(script.at("path").get<std::string>())==asset_script::pathKey(relative))
                mismatch();
            const auto used=script.at("order").get<unsigned>();
            if (used==UINT_MAX) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
            order=std::max(order,used+1);
        }
        value["order"]=order;
        list.push_back(std::move(value));
    };
    appendScript(scripts,descriptor);
    declareAuthoredPublicObjects(installed.first,scripts);
    auto& mergedDeclaration=scripts.back().at("editMode");
    // The old local package can differ from Git at the same development head.
    const auto definitionNamespace=textHash(oldHash+":"+preparedManifest.at("hash").get<std::string>());
    for (auto& entry:mergedDeclaration.at("publicObjects"))
        entry["prefabId"]="local-"+definitionNamespace+"-"+std::to_string(stateUnsigned(entry.at("objectId")));
    document["editMode"]=mergedDeclaration;

    const auto stagePath=makeStage();
    copyAssetScriptFiles(installedPath,stagePath,manifest);
    for (const auto& resource:manifest.at("resources")) {
        const auto path=resource.at("path").get<std::string>();
        copyFile(child(installedPath,path),child(stagePath,path));
    }
    auto candidate=current;
    const auto stableObjects=objectIndex(installed.first),sourceObjects=objectIndex(incoming.scene);
    std::map<ObjectId,ObjectId> mapping;
    for (const auto& [stable,runtime]:instance.at("elements").items())
        mapping.emplace(stateUnsigned(Json(stable)),stateUnsigned(runtime));
    const auto parent=[](const ProbeState& state,ObjectId id) -> std::optional<ObjectId> {
        for (const auto& link:state.links) if (link.child==id) return link.parent;
        return {};
    };
    Json anchors=Json::array();
    for (const auto stable:menu.anchors) {
        if (!stableObjects.contains(stable) || !sourceObjects.contains(stable) || !mapping.contains(stable)) mismatch();
        const auto* approved=sourceObjects.at(stable);
        const auto* local=stableObjects.at(stable);
        const auto stableParent=parent(incoming.scene,stable);
        if (parent(installed.first,stable)!=stableParent || (stableParent && !mapping.contains(*stableParent))) mismatch();
        const auto runtime=mapping.at(stable);
        const auto live=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const SavedObject& object){return object.id==runtime;});
        if (live==candidate.objects.end() || !approved->transform.rightClickAllowed ||
            directEditExposure(*local)!=directEditExposure(*approved) || directEditExposure(*live)!=directEditExposure(*approved) ||
            parent(candidate,runtime)!=(stableParent?std::optional(mapping.at(*stableParent)):std::nullopt)) mismatch();
        live->transform.rightClickAllowed=true;
        anchors.push_back(stateWireUnsigned(runtime));
        if (local->transform.rightClickAllowed) continue;
        const auto owner=std::find_if(scripts.begin(),scripts.end(),[&](const Json& script) {
            return asset_script::ids(script.at("objectIds")).contains(stable);
        });
        if (owner==scripts.end()) mismatch();
        const auto path=child(stagePath,owner->at("path").get<std::string>());
        auto body=readJson(path);
        const auto object=std::find_if(body.at("objects").begin(),body.at("objects").end(),
            [&](const Json& value){return stateUnsigned(value.at("id"))==stable;});
        if (object==body.at("objects").end()) mismatch();
        (*object)["transform"]["rightClickAllowed"]=true;
        for (auto& index:manifest.at("scripts")) if (index.at("id")==owner->at("id")) index["sha256"]=textHash(body.dump());
        writeText(path,body.dump(2));
    }

    Json prefabs=Json::array();
    for (const auto& prefab:menu.prefabs) {
        prefabs.push_back(prefab.id);
        if (!prefab.image) continue;
        const auto& resources=preparedManifest.at("resources");
        const auto matchesImage=[&](const Json& row) {
            return row.at("path").get_ref<const std::string&>()==prefab.image->path;
        };
        const auto source=std::find_if(resources.begin(),resources.end(),matchesImage);
        if (source==resources.end() || source->at("kind")!="image") throw E_INVALIDARG;
        const auto& filename=source->at("runtimeFile").get_ref<const std::string&>();
        const auto& expectedImageHash=source->at("sha256").get_ref<const std::string&>();
        if (filename!=pathText(pathValue(prefab.image->path).filename())) throw E_INVALIDARG;
        const auto target=asset_resource_paths::retainedImagePath(root,filename,expectedImageHash);
        if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(target))) &&
            fileHash(profileReadPath(target))!=expectedImageHash) mismatch();
        auto& existing=manifest.at("resources");
        const auto saved=std::find_if(existing.begin(),existing.end(),matchesImage);
        if (saved!=existing.end()) {
            if (saved->at("sha256").get_ref<const std::string&>()!=expectedImageHash || saved->at("kind")!="image" ||
                saved->at("runtimeFile").get_ref<const std::string&>()!=filename) mismatch();
        } else {
            copyFile(child(prepared,prefab.image->path),child(stagePath,prefab.image->path));
            existing.push_back(*source);
        }
    }
    writeText(child(stagePath,relative),document.dump(2));
    manifest.at("scripts").push_back({{"id",scriptId},{"path",relative},{"order",scripts.back().at("order")},
        {"sha256",textHash(document.dump())}});
    auto contract=contentContract(manifest);
    addScriptOptionRequirements(contract,scripts);
    if (const auto* layouts=objectEditorLayoutMember(preparedManifest)) {
        manifest[editor_layouts::manifestKey]=*layouts;
        setObjectEditorLayoutRequirement(contract,true);
        writeText(child(stagePath,editor_layouts::member),incoming.objectEditorLayouts.dump());
    }
    manifest["contentContract"]=content::toJson(contract);
    manifest["hash"]=textHash(assetScriptLogical(manifest).dump());
    const auto compiled=compileAssetScripts(stagePath,manifest);
    const auto mergedManifest=enrichScriptManifest(manifest,compiled);
    for (const auto& prefab:menu.prefabs) {
        const edit_mode::PrefabSource key{id,developmentContentRevision,prefab.id};
        const auto* original=publicDefinitionRecord(incomingManifest,key);
        const auto* merged=publicDefinitionRecord(mergedManifest,key);
        if (!original || !merged || original->at("hash")!=merged->at("hash")) mismatch();
    }
    writeText(stagePath/L"manifest.json",manifest.dump(2));
    (void)installAssetDirectory(stagePath);
    const auto [replacement,verified]=readPackage(native);
    const auto newHash=verified.at("hash").get<std::string>();
    appendScript(authoring.at("scripts"),asset_script::remapDescriptors(Json::array({scripts.back()}),mapping).front());
    if (verified.contains(editor_layouts::dataKey)) authoring[editor_layouts::workspaceKey]=verified.at(editor_layouts::dataKey);
    asset_script::validateWorkspace(candidate,authoring);
    instance["hash"]=newHash;
    instance["baseline"]=sceneJson(replacement);
    instance["baseline"]["commonOptions"]=asset_common::declarations(verified.at("assetScripts"));
    copyContract(verified,instance);
    for (auto& definition:candidate.particleDefinitions)
        if (definition.assetId==id && definition.revisionHash==oldHash) definition.revisionHash=newHash;
    for (auto& playlist:candidate.audio.playlists)
        if (playlist.assetId==id && playlist.revisionHash==oldHash) playlist.revisionHash=newHash;
    candidate.libraryMetadata=info.dump();
    asset_script::writeWorkspace(candidate,authoring);
    const auto bindings=compileUserEditBindings(candidate);
    const auto policy=bindings->editModePolicies.find(instance.at("id").get<std::string>());
    if (policy==bindings->editModePolicies.end() || policy->second->creationScript!=scriptId ||
        policy->second->anchors.size()!=menu.anchors.size() || policy->second->declaration.prefabs.size()!=menu.prefabs.size()) mismatch();
    if (!workspace.at("dirty").get<bool>()) {
        catalog["studioWorkspace"]["baselineHash"]=studioWorkspaceFingerprint(candidate,"asset");
        saveCatalog();
    }
    return {S_OK,L"현재 에셋의 편집 모드 메뉴를 추가했습니다.",std::move(candidate),Json::array(),
        Json::array({{{"kind","asset-edit-mode-merged"},{"assetId",id},{"devRevision","r1.dev.40"},
            {"previousHash",oldHash},{"hash",newHash},{"prefabs",std::move(prefabs)},{"anchors",std::move(anchors)},
            {"workspaceWasDirty",workspace.at("dirty")}}})};
}

// Merge prepared prefab changes into installed and draft declarations while
// preserving other authoring work.
static bool mergePreparedPrefabEditors(Json& destination,const AssetScriptBundle& prepared) {
    const auto* incoming=assetEditModeDeclaration(prepared.descriptors);
    if (!incoming || !destination.contains("assetScripts")) return false;
    auto& scripts=destination.at("assetScripts");
    const auto script=std::ranges::find_if(scripts,[](const Json& entry){return entry.contains("editMode");});
    if (script==scripts.end()) return false;
    auto& editMode=script->at("editMode");
    auto& prefabs=editMode.at("prefabs");
    const auto& preparedPrefabs=incoming->at("prefabs");
    bool changed=edit_mode::mergeDefaultSlotItemRecipes(prefabs,preparedPrefabs);
    if (const auto layouts=destination.find(editor_layouts::workspaceKey);layouts!=destination.end() && layouts->is_object())
        changed|=editor_layouts::migrateSlotImageFollowLayouts(layouts->at("prefabs"));
    for (const auto& recipe:preparedPrefabs) {
        const auto previous=recipe.find("replacesPrefab");
        if (previous==recipe.end()) continue;
        const auto id=recipe.at("id").get<std::string>();
        const auto replaced=std::ranges::find_if(prefabs,[&](const Json& entry){return entry.at("id")==*previous;});
        if (replaced==prefabs.end()) throw E_INVALIDARG;
        const auto existing=std::ranges::find_if(prefabs,[&](const Json& entry){return entry.at("id")==id;});
        if (existing==prefabs.end()) {
            prefabs.insert(std::next(replaced),recipe);
            const auto controls=incoming->find("prefabControls");
            if (controls!=incoming->end() && controls->contains(id))
                editMode["prefabControls"][id]=controls->at(id);
            changed=true;
        } else if (!existing->contains("replacesPrefab") || existing->at("replacesPrefab")!=*previous) {
            throw E_INVALIDARG;
        }
        if (!prepared.objectEditorLayouts.is_null() && prepared.objectEditorLayouts.at("prefabs").contains(id)) {
            auto& layout=destination[editor_layouts::workspaceKey];
            if (layout.is_null()) {
                layout=prepared.objectEditorLayouts;
                layout["prefabs"]=Json::object();
            }
            auto& current=layout.at("prefabs")[id];
            const auto& next=prepared.objectEditorLayouts.at("prefabs").at(id);
            if (current!=next) {
                current=next;
                changed=true;
            }
        }
    }
    return changed;
}

#include "asset_slot_migration.inl"

LibraryResult LibraryManager::Impl::refreshAssetResources(const Json& command,const ProbeState& current,
    const ProbeState* galleryProjection) {
    using namespace asset_resources;
    const bool mergeEditMode=command.contains("expectedEditModeBaseHash");
    const bool refreshPreset=command.contains("presetId");
    if (refreshPreset!=command.contains("expectedPresetHash") ||
        (refreshPreset && (mergeEditMode || command.value("sourceOnly",false) || !command.contains("preparedPath"))))
        throw E_INVALIDARG;
    if (mergeEditMode && (!command.contains("preparedPath") || !command.contains("assetId") ||
        !command.contains("sceneId") || !command.contains("expectedGeneration") || command.contains("projectRoot") ||
        command.value("sourceOnly",false))) throw E_INVALIDARG;
    auto input=command;
    if (!input.contains("preparedPath")) {
        const auto workspace=studioWorkspaceModel(current);
        const auto assetId=input.value("assetId",std::string{});
        if (assetId.empty() || workspace.value("kind",std::string{})!="asset" ||
            workspace.value("id",std::string{})!=assetId || workspace.value("sceneId",std::string{})!=current.sceneId)
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        auto prepare=input;
        prepare["includeSharedSources"]=true;
        auto& drafts=prepare["draftImageSources"]=Json::array();
        const auto selections=metadata(current).value(resource_layers::selectionKey,Json::object());
        const auto addDraft=[&](const Json& image) {
            if (image.value("layer",std::string{})!="default-draft" || image.value("state",std::string{})!="selected") return;
            const auto source=image.value("sourceImage",Json::object());
            if (source.contains("assetResourceSource")) drafts.push_back(source.at("assetResourceSource"));
        };
        const auto instanceSelections=selections.value("instances",Json::object());
        for (const auto& [_,selection]:instanceSelections.items())
            if (selection.value("assetId",std::string{})==assetId)
                for (const auto& [objectId,object]:selection.at("objects").items())
                    if (object.contains("image")) addDraft(object.at("image"));
        const auto authored=selections.value("authoredObjects",Json::object());
        for (const auto& [_,object]:authored.items())
            if (object.value("assetId",std::string{})==assetId) addDraft(object.at("image"));
        const auto prepared=prepareAssetResources(prepare);
        if (FAILED(prepared.code)) return prepared;
        for (const auto& diagnostic:prepared.diagnostics)
            if (diagnostic.value("kind",std::string{})=="asset-resources-prepared") {
                input["preparedPath"]=diagnostic.at("preparedPath"); break;
            }
    }
    const auto preparedPath=profile_detail::normalized(pathValue(input.at("preparedPath").get<std::string>()));
    if (!preparedPath.is_absolute()) throw E_INVALIDARG;
    const auto plan=readJson(preparedPath);
    if (plan.value("format",std::string{})!="WallpaperHUD.PreparedAssetResources" || exactVersion(plan)!=1) throw E_INVALIDARG;
    if (refreshPreset && plan.at("assets").size()!=1) throw E_INVALIDARG;
    const auto project=checkedProject(plan),cache=profile_detail::normalized(project/L".cache/asset-resources");
    const auto stage=[&](const char* value,const std::string& assetId=std::string{}) {
        try {HUD_LOG_EVENT(LogLevel::Info,"asset-resource","refresh_stage",{{"requestId",command.value("requestId",std::string{})},
            {"stage",value},{"assetId",assetId}});}catch(...){}
    };
    stage("prepared-validation");
    profile_detail::ordinaryPath(cache/L"prepared",preparedPath);
    auto* transaction=activeProfileTransaction();if (!transaction) throw E_UNEXPECTED;
    if (mergeEditMode) {
        if (!plan.at("assets").is_array() || plan.at("assets").size()!=1) throw E_INVALIDARG;
    } else {
        stage("enlist-project-sources");
        transaction->enlistProjectSources(project);
    }
    const bool sourceOnly=command.value("sourceOnly",false);
    for (const auto& guard:plan.at("guards")) {
        const auto file=profile_detail::normalized(pathValue(guard.at("path").get<std::string>()));
        profile_detail::ordinaryPath(project/L"@AssetResources",file);
        const bool exists=std::filesystem::is_regular_file(profile_detail::ioPath(file));
        if (exists==guard.value("missing",false) || (exists && fileHash(file)!=guard.at("hash").get<std::string>()))
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }
    Json details=plan.at("diagnostics"),effective=Json::array({slotImageFollowLayoutMigration,standaloneLaunchOriginMigration});auto candidate=current;bool sceneChanged=false;
    const bool workspaceWasDirty=sourceOnly || studioWorkspaceModel(current).at("dirty").get<bool>();
    auto info=metadata(candidate);
    auto editOrigins=edit_mode::readSceneEditsFromJson(info);
    std::set<ObjectId> standaloneItems;
    if (!sourceOnly && !editOrigins.objects.empty()) {
        std::set<ObjectId> slots;
        for (const auto& object:current.objects) {
            if (object.custom.slot) slots.insert(object.id);
            else if (object.custom.item && object.componentEnabled(ComponentType::Item) && directEditExposure(object) &&
                editOrigins.objects.contains(object.id)) standaloneItems.insert(object.id);
        }
        for (const auto& link:current.links)
            if (slots.contains(link.parent)) standaloneItems.erase(link.child);
    }
    // Keep existing group members tied to the definition that supplies the
    // group's logical type, even when stand-alone creation uses a newer recipe.
    std::set<ObjectId> publicGroupMembers;
    if (!sourceOnly) for (const auto& object:candidate.objects) {
        const auto& group=object.custom.objectGroup;
        if (!group || !group->publicPrefab) continue;
        publicGroupMembers.insert(group->templateId);
        for (const auto& [_,cell]:group->cells) publicGroupMembers.insert(cell);
    }
    std::optional<ProbeState> migratedGalleryProjection;
    struct GalleryRefresh {
        std::string assetId;
        asset_gallery::Image image;
        std::optional<ImageNineSlice> previousSlice;
    };
    std::map<ObjectId,GalleryRefresh> galleryRefreshes;
    std::vector<Path> migratedSlotPresets;
    std::optional<Json> replacedSlotAsset;
    const auto galleryInfo=galleryProjection?gallery_scene::metadata(*galleryProjection):Json();
    std::map<ObjectId,const SavedObject*> displayedGalleryObjects;
    std::map<ObjectId,ImageNineSliceBorderMode> galleryBorderModes;
    if (galleryProjection)
        for (const auto& object:galleryProjection->objects)
            if (gallery_scene::selection(galleryInfo,object.id))
                displayedGalleryObjects.emplace(object.id,&object);
    bool changedOrigins=false;
    std::size_t migratedStandaloneItems=0;
    std::set<std::string> refreshedIds;
    RetainedGalleryReplacements retainedReplacements;
    for (const auto& item:plan.at("assets")) {
        profileCancellationPoint();
        const auto slug=item.at("slug").get<std::string>(),id=item.at("assetId").get<std::string>();
        if (!safeId(slug) || !safeId(id)) throw E_INVALIDARG;
        const auto source=profile_detail::normalized(project/L"content/assets"/wide(slug)/L"revisions/r1.dev.40");
        const auto prepared=profile_detail::normalized(preparedPath.parent_path()/wide(slug));
        if (!profile_detail::same(source,profile_detail::normalized(pathValue(item.at("source").get<std::string>()))) ||
            !profile_detail::same(prepared,profile_detail::normalized(pathValue(item.at("prepared").get<std::string>()))) ||
            readJson(project/L"@AssetResources"/wide(slug)/L"default/resources.json")!=item.at("index")) throw E_INVALIDARG;
        if (readJson(project/L"@AssetResources"/wide(slug)/L"default/data.json")!=item.at("data")) throw E_INVALIDARG;
        const auto preparedManifest=readJson(prepared/L"manifest.json");
        if (preparedManifest.at("hash")!=item.at("hash") || preparedManifest.at("assetId")!=id ||
            textHash(assetScriptLogical(preparedManifest).dump())!=item.at("hash").get<std::string>()) throw E_INVALIDARG;
        for (const auto& resource:preparedManifest.at("resources"))
            if (fileHash(child(prepared,resource.at("path").get<std::string>()))!=resource.at("sha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
        // A BuildOnly run may already have published this exact prepared source.
        // In every other case each consumed source file must still match.
        bool matchesPrepared=true;
        const auto currentSourceManifest=readJson(source/L"manifest.json");
        if (const auto fingerprint=item.find("prefabVariantInputs");fingerprint!=item.end()) {
            const auto variants=readAuthoringPrefabVariants(source,currentSourceManifest);
            if (!variants || variants->inputFingerprint()!=fingerprint->get_ref<const std::string&>())
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        }
        if (currentSourceManifest.at("hash")==preparedManifest.at("hash")) {
            (void)compileAssetScripts(source,currentSourceManifest);
            for (const auto& resource:currentSourceManifest.at("resources"))
                if (fileHash(child(source,resource.at("path").get<std::string>()))!=resource.at("sha256").get<std::string>()) throw HRESULT_FROM_WIN32(ERROR_CRC);
        } else for (const auto& guard:item.at("before")) {
            const auto file=pathValue(guard.at("path").get<std::string>());
            const auto relative=file.lexically_relative(source);
            const auto after=prepared/relative;
            const auto actual=std::filesystem::is_regular_file(profile_detail::ioPath(file))?fileHash(file):std::string{};
            if (actual==guard.at("hash").get<std::string>()) continue;
            if (!std::filesystem::is_regular_file(profile_detail::ioPath(after)) || actual!=fileHash(after)) {matchesPrepared=false;break;}
        }
        if (!matchesPrepared) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        if (mergeEditMode) return mergePreparedEditMode(command,current,id,prepared,preparedManifest);
        const auto bindingState=readJson(prepared/L"resource-bindings.json");
        const bool sharedImagesOnly=item.value("sharedImagesOnly",false);
        auto appliedIndex=item.at("index");
        if (sharedImagesOnly) {
            auto& resources=appliedIndex.at("resources");
            std::erase_if(resources.get_ref<Json::array_t&>(),[&](const Json& row) {
                return !item.at("resolved").contains(row.at("id").get_ref<const std::string&>());
            });
            appliedIndex.erase("playlists");
        }
        const auto preservedGalleryBindings=item.value("preservedGalleryBindings",Json::object());
        std::map<ObjectId,std::pair<std::string,std::string>> defaultGalleryImages;
        for (auto& resource:appliedIndex.at("resources")) {
            auto& bindings=resource.at("bindings").get_ref<Json::array_t&>();
            const auto preserved=std::erase_if(bindings,[&](const Json& binding) {
                const auto identity=binding.dump();
                const auto found=preservedGalleryBindings.find(identity);
                if (found==preservedGalleryBindings.end()) return false;
                defaultGalleryImages.emplace(stateUnsigned(binding.at("objectId")),
                    std::pair{found->get<std::string>(),identity});
                return true;
            });
            if (preserved) resource.erase("replacementPrefabId");
        }
        std::optional<SpongeSlotMigration> slotMigration;
        std::optional<asset_gallery::Defaults> previousGallery;
        std::set<std::string> detached;
        for (const auto& value:bindingState.at("detached")) detached.insert(value.get<std::string>());
        if (!sourceOnly) {
            stage("managed-import",id);
            const auto bundle=compileAssetScripts(prepared,preparedManifest);
            auto materialized=bundle.scene;
            materialize(materialized,prepared,enrichScriptManifest(preparedManifest,bundle.descriptors));
            Json* registered=nullptr;
            for (auto& asset:catalog.at("assets")) if (asset.at("id")==id && !asset.value("deleted",false)) {registered=&asset;break;}
            const auto native=versionPath(id,40);
            if (registered && std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(native/L"manifest.json")))) {
                stage("native-package",id);
                auto [previous,manifest]=readPackage(native);
                if (!mutableDevelopmentHead(40,manifest)) throw E_ACCESSDENIED;
                if (manifest.contains(asset_gallery::manifestField)) previousGallery=asset_gallery::readPackage(manifest);
                asset_resource_repository::retainInstalled(root,native,manifest);
                slotMigration=planSpongeSlotMigration(bundle,manifest);
                auto stable=previous;
                if (!sharedImagesOnly) applyStableData(stable,appliedIndex,item.at("data"),item.at("resolved"));
                patchStable(stable,appliedIndex,item.at("resolved"),root,detached,item.at("previousBindings"),item.at("previousPlaylists"));
                if (!sharedImagesOnly) applyStableVisualData(stable,appliedIndex,item.at("data"),item.at("resolved"));
                pruneImageVisuals(stable);
                auto write=revisionCommand(manifest,profileReadPath(native),Json{{"name",manifest.value("name",id)}});
                if (slotMigration) {
                    stage("slot-prefab-migration",id);
                    const auto gallery=asset_gallery::readPackage(preparedManifest);
                    std::size_t migrated=0;
                    for (auto& object:stable.objects) if (slotMigration->authored.contains(object.id)) {
                        migrateSpongeSlotSurface(object,*slotMigration,gallery,root,
                            slotMigration->prefab.slotAppearance->hoverReceiver);
                        ++migrated;
                    }
                    if (migrated!=slotMigration->authored.size()) throw E_INVALIDARG;
                    mergeSpongeSlotDeclarations(write,*slotMigration);
                    pruneImageVisuals(stable);
                }
                const bool prefabEditorsChanged=mergePreparedPrefabEditors(write,bundle) || slotMigration.has_value();
                Json* editMode=nullptr;
                if (write.contains("assetScripts")) for (auto& script:write.at("assetScripts"))
                    if (script.contains("editMode")) editMode=&script.at("editMode");
                const bool prefabChanged=replacePublicImagePrefabs(editMode,manifest,appliedIndex,detached);
                const bool hadGallery=manifest.contains(asset_gallery::manifestField);
                const bool hasGallery=preparedManifest.contains(asset_gallery::manifestField);
                bool galleryChanged=manifest.value(asset_gallery::manifestField,Json())!=
                    preparedManifest.value(asset_gallery::manifestField,Json());
                if (!galleryChanged && hadGallery && hasGallery) {
                    const auto before=asset_gallery::readPackage(manifest),after=asset_gallery::readPackage(preparedManifest);
                    galleryChanged=!std::equal(before.images.begin(),before.images.end(),after.images.begin(),after.images.end(),
                        [](const asset_gallery::Image& left,const asset_gallery::Image& right){return left.sha256==right.sha256;});
                }
                std::map<std::string,const Json*> preparedNames;
                for (const auto& resource:preparedManifest.at("resources")) if (resource.contains("names"))
                    preparedNames.emplace(resource.at("path").get<std::string>(),&resource);
                const bool resourceNamesChanged=std::ranges::any_of(manifest.at("resources"),[&](const Json& resource) {
                    const auto next=preparedNames.find(resource.at("path").get_ref<const std::string&>());
                    return next!=preparedNames.end() && next->second->at("sha256")==resource.at("sha256") &&
                        resource.value("names",Json())!=next->second->at("names");
                });
                if (prefabEditorsChanged || prefabChanged || galleryChanged || resourceNamesChanged ||
                    canonicalAssetScene(stable)!=canonicalAssetScene(previous)) {
                    auto contract=contentContract(manifest);
                    const auto descriptor=writeVersion(id,40,stable,manifest.at("layouts"),write,contract,
                        stateUnsigned(manifest.at("nextStableId")),&preparedManifest,prepared,&manifest,
                        slotMigration?&slotMigration->definitionIds:nullptr);
                    storeRevisionDescriptor(registered->at("revisions"),descriptor);
                    registered->at("latestRevision")=40;
                    (*registered)["updatedAt"]=now();
                }
            } else {
                static_cast<void>(installAssetDirectory(prepared));
            }
            const auto authoring=info.find(asset_script::workspaceKey);
            if (authoring!=info.end() && authoring->value("assetId",std::string{})==id) {
                Json draft={{"assetScripts",authoring->at("scripts")},
                    {editor_layouts::workspaceKey,authoring->value(editor_layouts::workspaceKey,Json())}};
                if (slotMigration) {
                    const auto& instances=info.at("instances");
                    if (instances.size()!=1 || !snapshotPackageMatches(instances.front(),slotMigration->previous))
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    std::map<ObjectId,ObjectId> runtimeToStable;
                    for (const auto& [stable,runtime]:instances.front().at("elements").items())
                        runtimeToStable.emplace(stateUnsigned(runtime),stateUnsigned(Json(stable)));
                    mergeSpongeSlotDeclarations(draft,*slotMigration,&runtimeToStable);
                }
                const bool changed=mergePreparedPrefabEditors(draft,bundle);
                if (changed || slotMigration) {
                    authoring->at("scripts")=std::move(draft.at("assetScripts"));
                    if (!draft.at(editor_layouts::workspaceKey).is_null())
                        (*authoring)[editor_layouts::workspaceKey]=std::move(draft.at(editor_layouts::workspaceKey));
                    asset_script::validateWorkspace(candidate,*authoring);
                    sceneChanged=true;
                }
            }
            refreshedIds.insert(id);
        }
        // Refresh each authoring input from its own prepared configuration.
        // Profile-local settings and detached bindings must not replace source edits.
        const auto existing=readJson(source/L"manifest.json");
        const bool bindingChanged=!std::filesystem::is_regular_file(profile_detail::ioPath(source/L"resource-bindings.json")) ||
            readJson(source/L"resource-bindings.json")!=bindingState;
        if (existing.at("hash")!=preparedManifest.at("hash") || bindingChanged) {
            stage("source-publish",id);
            publishDirectory(prepared,source);
            if (bindingChanged) writeText(profileWritePath(source/L"resource-bindings.json",false),bindingState.dump(2));
        }
        effective.push_back({{"assetId",id},{"hash",preparedManifest.at("hash")},
            {"index",textHash(item.at("index").dump())},{"dataHash",item.at("dataHash")},{"bindings",textHash(bindingState.dump())}});
        if (!sourceOnly) {
            auto [replacement,replacementManifest]=readPackage(versionPath(id,40));
            const auto* editMode=assetEditModeDeclaration(replacementManifest.at("assetScripts"));
            const auto menus=editMode?parseAssetMenuDeclaration(*editMode):edit_mode::Declaration{};
            const auto& recipes=menus.prefabs;
            const auto* standalone=edit_mode::standaloneLaunchRecipe(menus);
            const auto standaloneSource=standalone?edit_mode::PrefabSource{id,developmentContentRevision,standalone->id}:
                edit_mode::PrefabSource{};
            const auto* standaloneDefinition=standalone?publicDefinitionRecord(replacementManifest,standaloneSource):nullptr;
            const auto gallery=replacementManifest.contains(asset_gallery::manifestField)?
                asset_gallery::readPackage(replacementManifest):asset_gallery::Defaults{};
            if (mutableDevelopmentHead(developmentContentRevision,replacementManifest) &&
                sameContentOrigin(preparedManifest,replacementManifest)) {
                asset_resource_repository::refreshGalleryVisibility(root,gallery,versionPath(id,40));
                auto retained=retainedGalleryReplacements(root,replacementManifest,gallery);
                retainedReplacements.merge(retained);
            }
            if (previousGallery) for (const auto& [objectId,displayed]:displayedGalleryObjects) {
                const auto* choice=gallery_scene::selection(galleryInfo,objectId);
                if (!choice || choice->value("assetId",std::string{})!=id || !displayed->basic.image ||
                    choice->at("applied")!=gallery_scene::imagePath(*displayed)) continue;
                const auto previous=std::ranges::find_if(previousGallery->images,[&](const auto& image) {
                    return choice->at("key")==gallery_profile::qualify(id,image.id);
                });
                if (previous==previousGallery->images.end()) continue;
                const auto* next=gallery.byId(previous->id);
                if (next && previous->runtimeFile!=next->runtimeFile &&
                    sameFile(displayed->basic.image->path,previous->runtimeFile))
                    galleryRefreshes.emplace(objectId,GalleryRefresh{id,*next,previous->nineSlice});
            }
            for (auto& instance:info.at("instances")) {
                if (instance.at("assetId")!=id || instance.value("devRevision",std::string{})!="r1.dev.40") continue;
                const auto instanceId=instance.at("id").get<std::string>();
                if (!standaloneItems.empty() && standaloneDefinition && !standaloneDefinition->contains("sourceObjectId")) {
                    for (auto& [objectId,origin]:editOrigins.objects) {
                        if (origin.instanceId!=instanceId || origin.source.assetId!=id ||
                            origin.source.revision!=developmentContentRevision || !standaloneItems.contains(objectId) ||
                            !menus.isCreationItemPrefab(origin.source.prefabId)) continue;
                        origin.source=standaloneSource;
                        changedOrigins=sceneChanged=true;
                        ++migratedStandaloneItems;
                    }
                }
                if (instance.value("hash",std::string{})==replacementManifest.at("hash").get<std::string>()) continue;
                const auto oldHash=instance.value("hash",std::string{});
                if (slotMigration && !snapshotPackageMatches(instance,slotMigration->previous))
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                if (previousGallery || !defaultGalleryImages.empty()) {
                    for (const auto& [stable,runtime]:instance.at("elements").items()) {
                        const auto objectId=stateUnsigned(runtime);
                        const auto stableId=stateUnsigned(Json(stable));
                        if (displayedGalleryObjects.contains(objectId) ||
                            retainImageSelection(info,instanceId,stableId)) continue;
                        const auto object=std::ranges::find(candidate.objects,objectId,&SavedObject::id);
                        if (object==candidate.objects.end() || !object->basic.image) continue;
                        const asset_gallery::Image* before=nullptr;
                        const asset_gallery::Image* after=nullptr;
                        if (const auto linked=defaultGalleryImages.find(stableId);linked!=defaultGalleryImages.end() &&
                            acceptedFile(object->basic.image->path,item.at("previousBindings").at(linked->second.second))) {
                            if (previousGallery) before=previousGallery->byId(linked->second.first);
                            after=gallery.byId(linked->second.first);
                        } else if (previousGallery && object->custom.slot) {
                            before=previousGallery->slotSkin(Path(object->basic.image->path));
                            if (before) after=gallery.byId(before->id);
                        }
                        if (after && (before ? before->runtimeFile!=after->runtimeFile :
                            !sameFile(object->basic.image->path,after->runtimeFile)))
                            galleryRefreshes.emplace(objectId,GalleryRefresh{id,*after,
                                before?before->nineSlice:std::optional<ImageNineSlice>{}});
                    }
                }
                if (previousGallery) for (const auto& recipe:recipes) if (recipe.image) {
                    const auto fallback=pathValue(recipe.image->path);
                    const auto slot=recipe.slotAppearance.has_value();
                    const auto* previousDefault=previousGallery->prefabImage(recipe.id,fallback,slot);
                    const auto* currentDefault=gallery.prefabImage(recipe.id,fallback,slot);
                    if (!previousDefault && !currentDefault) continue;
                    const auto* before=previousDefault?previousDefault:previousGallery->byId(currentDefault->id);
                    const auto* after=currentDefault?currentDefault:gallery.byId(previousDefault->id);
                    if (!before || !after || before->id!=after->id || before->runtimeFile==after->runtimeFile) continue;
                    const auto queue=[&](ObjectId objectId) {
                        if (displayedGalleryObjects.contains(objectId)) return;
                        const auto object=std::ranges::find(candidate.objects,objectId,&SavedObject::id);
                        if (object!=candidate.objects.end() && object->basic.image &&
                            (sameFile(object->basic.image->path,before->runtimeFile) || sameFile(object->basic.image->path,recipe.image->path)))
                            galleryRefreshes.emplace(objectId,GalleryRefresh{id,*after,before->nineSlice});
                    };
                    const auto selections=info.value(resource_layers::selectionKey,Json::object());
                    const auto authored=selections.value("authoredObjects",Json::object());
                    for (const auto& [objectId,origin]:editOrigins.objects)
                        if (origin.instanceId==instanceId && origin.source.assetId==id &&
                            origin.source.prefabId==recipe.id && !authored.contains(std::to_string(objectId))) queue(objectId);
                }
                std::set<ObjectId> migratedSlots;
                const auto migrateSlot=[&](SavedObject& object,std::optional<ObjectId> stable) {
                    if (!slotMigration || !migratedSlots.insert(object.id).second) return;
                    const auto receiver=stateUnsigned(instance.at("elements").at(
                        std::to_string(slotMigration->prefab.slotAppearance->hoverReceiver)));
                    if (std::ranges::find(candidate.objects,receiver,&SavedObject::id)==candidate.objects.end())
                        throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                    migrateSpongeSlotSurface(object,*slotMigration,gallery,root,receiver);
                    clearSpongeSlotResourceChoice(info,instanceId,stable,object.id);
                    if (!galleryProjection) return;
                    if (!migratedGalleryProjection) migratedGalleryProjection=*galleryProjection;
                    const auto displayed=std::ranges::find(migratedGalleryProjection->objects,object.id,&SavedObject::id);
                    if (displayed==migratedGalleryProjection->objects.end()) throw E_INVALIDARG;
                    auto metadata=gallery_scene::metadata(*migratedGalleryProjection);
                    if (const auto* before=gallery_scene::selection(metadata,object.id)) {
                        auto choice=*before;
                        if (choice.at("assetId")!=id) throw E_INVALIDARG;
                        const auto& skin=migrateSpongeSlotSurface(*displayed,*slotMigration,gallery,root,receiver);
                        auto& images=metadata.at(gallery_scene::metadataKey).at("images");
                        if (displayed->basic.image->path==object.basic.image->path &&
                            displayed->basic.image->nineSlice==object.basic.image->nineSlice)
                            images.erase(std::to_string(object.id));
                        else {
                            choice["key"]=gallery_profile::qualify(id,skin.id);
                            choice["applied"]=gallery_scene::imagePath(*displayed);
                            choice["appliedNineSlice"]=resource_data::nineSlice(displayed->basic.image->nineSlice);
                            choice["missing"]=false;
                            gallery_scene::setImageUnderlay(choice,object);
                            images[std::to_string(object.id)]=std::move(choice);
                        }
                        migratedGalleryProjection->libraryMetadata=metadata.dump();
                    }
                };
                std::map<ObjectId,SavedObject> beforeObjects;
                for (const auto& saved:instance.at("baseline").at("objects")) {
                    auto value=jsonObject(saved);beforeObjects.emplace(value.id,std::move(value));
                }
                for (const auto& mapping:instance.at("elements").items()) {
                    const auto stableId=static_cast<ObjectId>(std::stoull(mapping.key())),runtimeId=stateUnsigned(mapping.value());
                    const auto before=beforeObjects.find(stableId);
                    const auto after=std::find_if(replacement.objects.begin(),replacement.objects.end(),[&](const auto& value){return value.id==stableId;});
                    auto active=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& value){return value.id==runtimeId;});
                    if (before==beforeObjects.end() || after==replacement.objects.end() || active==candidate.objects.end()) continue;
                    if (slotMigration && slotMigration->authored.contains(stableId)) migrateSlot(*active,stableId);
                    auto next=*after;
                    const bool retainSelection=retainImageSelection(info,instance.at("id").get<std::string>(),stableId) ||
                        (active->basic.image && before->second.basic.image && active->basic.image->path!=before->second.basic.image->path);
                    if (!retainSelection && active->basic.image && before->second.basic.image && next.basic.image) {
                        const auto beforeKey=imageVisualIdentity(before->second.basic.image->path),nextKey=imageVisualIdentity(next.basic.image->path);
                        const auto baselineVisuals=instance.at("baseline").value("imageVisuals",Json::object());
                        const auto baselineVisual=baselineVisuals.contains(narrow(beforeKey))?
                            resource_data::readVisual(baselineVisuals.at(narrow(beforeKey))):ImageVisualTransform{};
                        auto desired=imageVisualFor(candidate.imageVisuals,active->basic.image->path);
                        if (desired==baselineVisual) desired=imageVisualFor(replacement.imageVisuals,next.basic.image->path);
                        const auto existingVisual=candidate.imageVisuals.find(nextKey);
                        if (beforeKey!=nextKey && existingVisual!=candidate.imageVisuals.end() && existingVisual->second!=desired)
                            throw E_INVALIDARG;
                        if (desired.isDefault()) candidate.imageVisuals.erase(nextKey);
                        else candidate.imageVisuals.insert_or_assign(nextKey,desired);
                        auto settings=resource_data::fullImageSettings(*active->basic.image);
                        inheritData(settings,resource_data::fullImageSettings(*before->second.basic.image),
                            resource_data::fullImageSettings(*next.basic.image));
                        resource_data::applyImageSettings(*active->basic.image,settings);
                    } else if (!retainSelection && !active->basic.image && !before->second.basic.image && next.basic.image) {
                        active->basic.image=next.basic.image;
                        active->basic.image->width=active->transform.width;active->basic.image->height=active->transform.height;
                    } else if (!retainSelection && active->basic.image && before->second.basic.image && !next.basic.image &&
                        active->basic.image->path==before->second.basic.image->path &&
                        resource_data::imageSettings(*active->basic.image)==resource_data::imageSettings(*before->second.basic.image))
                        active->basic.image.reset();
                    for (const auto* field:{"image","indicator-empty","audio"}) {
                        if (retainSelection && std::string_view(field)=="image") continue;
                        auto old=before->second;auto* oldPath=resourcePath(old,field);auto* nextPath=resourcePath(next,field);auto* path=resourcePath(*active,field);
                        if (!path || !oldPath || !nextPath || *path!=*oldPath || *path==*nextPath) continue;
                        if (std::string_view(field)=="image") {
                            const auto nextHeader=imageHeader(Path(*nextPath));
                            if (proportionalBinding(appliedIndex,stableId) &&
                                active->basic.image->nineSlice==old.basic.image->nineSlice) {
                                const auto previousHeader=imageHeader(Path(*oldPath));
                                active->basic.image->nineSlice=proportionalSlice(active->basic.image->nineSlice,previousHeader,nextHeader);
                            }
                            const auto& slice=active->basic.image->nineSlice;
                            if (slice.enabled && (nextHeader.at("atlas").get<bool>() ||
                                !validImageNineSlice(slice,nextHeader.at("width").get<std::uint32_t>(),nextHeader.at("height").get<std::uint32_t>()))) {
                                const Json diagnostic={{"kind","asset-resource-incompatible"},{"reason","scene-nine-slice-override"},
                                    {"assetId",id},{"objectId",runtimeId},{"stableId",stableId},{"instanceId",instance.at("id")},
                                    {"width",nextHeader.at("width")},{"height",nextHeader.at("height")},{"borders",sliceJson(slice)}};
                                throw LibraryFailure{E_INVALIDARG,L"객체 "+std::to_wstring(runtimeId)+
                                    L"의 개별 9슬라이스 경계가 새 이미지 크기와 맞지 않습니다. 개별 설정을 보존하고 갱신을 중단했습니다.",
                                    "conflict",Json::array({diagnostic}),"ASSET_RESOURCE_INCOMPATIBLE"};
                            }
                        }
                        *path=*nextPath;
                    }
                }
                // Definitions belong to the asset/hash scope. Keep edited values
                // and only replace paths which still equal their old baseline.
                for (const auto& incoming:replacement.particleDefinitions) {
                    auto value=incoming;
                    const auto currentDefinition=std::find_if(candidate.particleDefinitions.begin(),candidate.particleDefinitions.end(),[&](const auto& entry) {
                        return entry.assetId==id && entry.revisionHash==oldHash && entry.id==incoming.id;
                    });
                    if (currentDefinition!=candidate.particleDefinitions.end()) {
                        value=*currentDefinition;
                        for (const auto& baseline:instance.at("baseline").value("particleDefinitions",Json::array()))
                            if (baseline.at("id")==incoming.id && textWide(baseline.at("config").at("imagePath").get<std::string>())==value.config.imagePath)
                                value.config.imagePath=incoming.config.imagePath;
                    }
                    value.assetId=id;value.revisionHash=replacementManifest.at("hash").get<std::string>();
                    const auto found=std::find_if(candidate.particleDefinitions.begin(),candidate.particleDefinitions.end(),[&](const auto& entry) {
                        return entry.assetId==value.assetId && entry.revisionHash==value.revisionHash && entry.id==value.id;
                    });
                    if (found==candidate.particleDefinitions.end()) candidate.particleDefinitions.push_back(value);
                    else if (*found!=value) throw E_INVALIDARG;
                }
                for (const auto& incoming:replacement.audio.playlists) {
                    auto value=incoming;
                    const auto currentPlaylist=std::find_if(candidate.audio.playlists.begin(),candidate.audio.playlists.end(),[&](const auto& entry) {
                        return entry.assetId==id && entry.revisionHash==oldHash && entry.id==incoming.id;
                    });
                    if (currentPlaylist!=candidate.audio.playlists.end()) {
                        value=*currentPlaylist;
                        for (const auto& baseline:instance.at("baseline").value("audioPlaylists",Json::array())) if (baseline.at("id")==incoming.id) {
                            std::vector<std::wstring> paths;
                            for (const auto& path:baseline.at("tracks")) paths.push_back(wide(path.get<std::string>()));
                            if (paths==value.tracks) value.tracks=incoming.tracks;
                            if (wide(baseline.at("name").get<std::string>())==value.name) value.name=incoming.name;
                        }
                    }
                    value.assetId=id;value.revisionHash=replacementManifest.at("hash").get<std::string>();
                    const auto found=std::find_if(candidate.audio.playlists.begin(),candidate.audio.playlists.end(),[&](const auto& entry) {
                        return entry.assetId==value.assetId && entry.revisionHash==value.revisionHash && entry.id==value.id;
                    });
                    if (found==candidate.audio.playlists.end()) candidate.audio.playlists.push_back(value);
                    else if (*found!=value) throw E_INVALIDARG;
                }
                for (auto& [objectId,origin]:editOrigins.objects) {
                    if (origin.instanceId!=instanceId || origin.source.assetId!=id ||
                        origin.source.revision!=developmentContentRevision) continue;
                    if (slotMigration && slotMigration->retired.contains(origin.source.prefabId)) {
                        const auto object=std::ranges::find(candidate.objects,objectId,&SavedObject::id);
                        if (object==candidate.objects.end()) throw E_INVALIDARG;
                        migrateSlot(*object,std::nullopt);
                        const auto stable=slotMigration->retired.at(origin.source.prefabId);
                        const auto& elements=instance.at("elements");
                        const auto mapping=stable?elements.find(std::to_string(*stable)):elements.end();
                        const bool original=mapping!=elements.end() && stateUnsigned(*mapping)==objectId;
                        origin.source.prefabId=slotMigration->destination(origin.source.prefabId,original);
                        if (!publicDefinitionRecord(replacementManifest,origin.source)) throw E_INVALIDARG;
                        changedOrigins=true;
                        continue;
                    }
                    auto recipe=std::ranges::find(recipes,origin.source.prefabId,&edit_mode::PrefabDefinition::id);
                    if (recipe==recipes.end() || !recipe->editAttachedItemThroughSlot)
                        recipe=std::ranges::find(recipes,origin.source.prefabId,&edit_mode::PrefabDefinition::replacesPrefab);
                    if (recipe==recipes.end()) continue;
                    const auto object=std::ranges::find(candidate.objects,objectId,&SavedObject::id);
                    if (object==candidate.objects.end()) continue;
                    if (object->basic.image && object->custom.slot && object->componentEnabled(ComponentType::Slot)) {
                        auto& image=*object->basic.image;
                        if (const auto* defaults=gallery.nineSliceForImage(image.path)) {
                            if (recipe->image && image.nineSlice==ImageNineSlice{} &&
                                Path(image.path).filename()==pathValue(recipe->image->path).filename() &&
                                origin.source.prefabId!=recipe->id) asset_gallery::applyNineSliceDefault(*object,gallery);
                            else image.nineSlice.borderMode=defaults->borderMode;
                        }
                    }
                    if (const auto displayed=displayedGalleryObjects.find(objectId);displayed!=displayedGalleryObjects.end()) {
                        const auto* choice=gallery_scene::selection(galleryInfo,objectId);
                        if (displayed->second->basic.image && choice &&
                            gallery_scene::usesImage(*displayed->second,*choice,id,choice->at("key").get_ref<const std::string&>()))
                            if (const auto* defaults=gallery.nineSliceForImage(displayed->second->basic.image->path))
                                galleryBorderModes.emplace(objectId,defaults->borderMode);
                    }
                    if (origin.source.prefabId!=recipe->id && !publicGroupMembers.contains(objectId)) {
                        origin.source.prefabId=recipe->id;
                        changedOrigins=true;
                    }
                }
                instance["baseline"]=sceneJson(replacement);
                instance["baseline"]["commonOptions"]=asset_common::declarations(replacementManifest.at("assetScripts"));
                instance["hash"]=replacementManifest.at("hash");
                instance["packagePath"]=pathText(versionPath(id,40));copyContract(replacementManifest,instance);
                sceneChanged=true;
            }
            if (slotMigration) {
                stage("slot-preset-migration",id);
                replacedSlotAsset=slotMigration->previous;
                for (auto& card:catalog.at("presets")) {
                    if (card.value("deleted",false)) continue;
                    const auto presetId=card.at("id").get<std::string>();
                    auto& revisions=card.at("revisions");
                    const auto revision=std::ranges::find_if(revisions,[&](const auto& row) {
                        return canWritePublicPreset(revisionField(row,"revision"),row) &&
                            preset_format::supportsPackageVersion(row.value("packageVersion",0u));
                    });
                    if (revision==revisions.end()) continue;
                    const auto requirements=revision->value("assetRequirements",Json::array());
                    if (!std::ranges::any_of(requirements,[&](const Json& row) {return row.at("assetId")==id;})) continue;
                    const auto target=hudPackPath(presetId,developmentContentRevision);
                    auto preset=readHudPackManifest(target);
                    if (!canWritePublicPreset(developmentContentRevision,preset)) throw E_ACCESSDENIED;
                    std::size_t placements=0;
                    for (auto& placement:preset.at("placements")) {
                        auto& origin=placement.at("source");
                        if (origin.at("assetId")!=id || origin.at("sourceRevision")!="r1.dev.40") continue;
                        const auto key=origin.at("prefabId").get<std::string>();
                        if (!slotMigration->retired.contains(key)) continue;
                        const auto destination=slotMigration->destination(key,placement.at("bindOriginal").get<bool>());
                        const auto* definition=publicDefinitionRecord(replacementManifest,{id,developmentContentRevision,destination});
                        if (!definition) throw E_INVALIDARG;
                        origin["prefabId"]=destination;
                        ++placements;
                    }
                    if (!placements) continue;
                    const auto beforeHash=preset.at("hash").get<std::string>();
                    if (fileHash(target)!=preset.at("_fileHash").get<std::string>())
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    preset.erase("_settings");
                    preset.erase("_fileHash");
                    preset.erase("hash");
                    validatePresetStructure(preset);
                    preset["hash"]=textHash(preset.dump());
                    const auto scratch=makeStage();
                    writeText(scratch/L"manifest.json",preset.dump(2));
                    ZipReader previous(profile_detail::ioPath(profileReadPath(target)));
                    ZipWriter rewritten(profile_detail::ioPath(profileWritePath(target)));
                    rewritten.addFile("manifest.json",profile_detail::ioPath(scratch/L"manifest.json"));
                    for (const auto& [member,_]:previous.entries()) {
                        if (member=="manifest.json") continue;
                        if (!safePackageName(member)) throw E_INVALIDARG;
                        const auto file=scratch/L"member";
                        previous.extract(member,profile_detail::ioPath(file));
                        rewritten.addFile(member,profile_detail::ioPath(file));
                    }
                    rewritten.finish();
                    (*revision)["hash"]=preset.at("hash");
                    migratedSlotPresets.push_back(target);
                    if (const auto binding=info.find("presetBinding");binding!=info.end() &&
                        binding->value("id",std::string{})==presetId && binding->at("hash")==beforeHash &&
                        binding->at("devRevision")=="r1.dev.40") {
                        (*binding)["hash"]=preset.at("hash");
                        sceneChanged=true;
                    }
                }
            }
        }
    }
    if (!sourceOnly) {
        stage("scene-and-diagnostics");
        if (refreshPreset) {
            const auto presetId=command.at("presetId").get<std::string>();
            const auto expectedHash=command.at("expectedPresetHash").get<std::string>();
            if (!safeId(presetId) || !presetDigest(expectedHash)) throw E_INVALIDARG;
            const auto count=refreshLocalPresetImages(presetId,expectedHash,retainedReplacements,info);
            if (count) {
                sceneChanged=true;
                details.push_back({{"kind","preset-default-images-refreshed"},{"id",presetId},{"references",count}});
            }
        }
        Json saved=Json::array();
        for (const auto& value:catalog.value("assetResourceDiagnostics",Json::array()))
            if (!refreshedIds.contains(value.value("assetId",std::string{}))) saved.push_back(value);
        for (const auto& value:plan.at("diagnostics")) saved.push_back(value);
        catalog["assetResourceDiagnostics"]=saved;saveCatalog();
        if (sceneChanged || !galleryRefreshes.empty() || !retainedReplacements.empty()) {
            const auto nextMetadata=info.dump();
            candidate.libraryMetadata=nextMetadata;
            if (changedOrigins) edit_mode::writeSceneEdits(candidate,editOrigins);
            pruneAssetParticleScopes(candidate);
            pruneAssetAudioScopes(candidate);
            pruneImageVisuals(candidate);
            if (!workspaceWasDirty) {
                catalog["studioWorkspace"]["baselineHash"]=studioWorkspaceFingerprint(candidate,catalog["studioWorkspace"].value("kind",std::string("unsaved-preset")));
                saveCatalog();
            }
            if (galleryProjection)
                gallery_scene::restoreAfterAuthoringSave(candidate,
                    migratedGalleryProjection?*migratedGalleryProjection:*galleryProjection,current,galleryBorderModes);
            auto effectiveInfo=metadata(candidate);
            for (const auto& [objectId,refresh]:galleryRefreshes) {
                const auto object=std::ranges::find(candidate.objects,objectId,&SavedObject::id);
                if (object!=candidate.objects.end() && applyRefreshedGalleryImage(root,candidate,effectiveInfo,*object,
                    refresh.assetId,refresh.image,refresh.previousSlice?&*refresh.previousSlice:nullptr))
                    sceneChanged=true;
            }
            candidate.libraryMetadata=effectiveInfo.dump();
            if (const auto count=refreshRetainedGalleryImages(candidate,retainedReplacements)) {
                sceneChanged=true;
                details.push_back({{"kind","scene-default-images-refreshed"},{"references",count}});
            }
        }
        if (replacedSlotAsset) {
            const auto asset=replacedSlotAsset->at("assetId").get<std::string>();
            stage("slot-migration-verify",asset);
            const auto& previous=*replacedSlotAsset;
            const auto oldHash=previous.at("hash").get<std::string>();
            for (const auto& target:migratedSlotPresets) {
                const auto verified=planHudPack(target,candidate);
                if (verified.at("diagnostics").front().at("skippedPlacements")!=0)
                    throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            }
            const auto matches=[&](const Json& item) {
                return item.value("assetId",std::string{})==asset && item.value("hash",std::string{})==oldHash;
            };
            bool pinned=std::ranges::any_of(info.at("instances"),matches);
            for (const auto& card:catalog.at("presets")) for (const auto& revision:card.at("revisions"))
                pinned=pinned || std::ranges::any_of(revision.value("assetPins",Json::array()),matches);
            const auto recoveries=library/L"recovery-scenes";
            if (std::filesystem::is_directory(profile_detail::ioPath(profileReadPath(recoveries))))
                for (const auto& entry:std::filesystem::directory_iterator(profile_detail::ioPath(profileReadPath(recoveries)))) {
                    if (entry.path().extension()!=L".bin") continue;
                    const auto state=loadProbeState(recoveries/entry.path().filename());
                    if (FAILED(state.code) || !state.found) {pinned=true;break;}
                    pinned=pinned || std::ranges::any_of(metadata(state.state).at("instances"),matches);
                }
            std::size_t retired=0;
            std::vector<std::wstring> savedObjectPaths;
            if (!pinned) try {
                const object_library::Store objects(root);
                pinned=objects.referencesPackage(asset,oldHash);
                if (!pinned) savedObjectPaths=objects.pins();
            } catch (HRESULT code) {
                if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
                pinned=true;
            } catch (...) {
                // An unreadable object library cannot establish that an old package is unused.
                pinned=true;
            }
            if (!pinned) {
                auto paths=sceneResourcePaths(candidate);
                paths.insert(paths.end(),savedObjectPaths.begin(),savedObjectPaths.end());
                const auto referenced=[&](const Path& old) {
                    return std::ranges::any_of(paths,[&](const auto& path) {
                        return profile_detail::within(old,profile_detail::normalized(root/Path(path)));
                    });
                };
                const auto archive=developmentSnapshotPath(previous);
                if (!referenced(archive) && std::filesystem::exists(profile_detail::ioPath(profileReadPath(archive)))) {
                    if (!snapshotPackageMatches(previous,readPackage(archive).second))
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    transaction->retirePath(archive);
                    ++retired;
                }
                const auto defaults=root/L"asset-resources"/wide(asset)/L"default"/wide("r1.dev.40-"+oldHash);
                if (!referenced(defaults) && std::filesystem::exists(profile_detail::ioPath(profileReadPath(defaults)))) {
                    const auto index=readJson(defaults/L"resources.json");
                    if (index.at("format")!="WallpaperHUD.AssetResourceSources" || exactVersion(index)!=1 ||
                        index.at("assetId")!=asset || index.at("devRevision")!="r1.dev.40" || index.at("hash")!=oldHash)
                        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                    transaction->retirePath(defaults);
                    ++retired;
                }
            }
            details.push_back({{"kind","asset-slot-prefab-migrated"},{"assetId",asset},
                {"presets",migratedSlotPresets.size()},{"retiredCopies",retired},{"priorPackagePinned",pinned}});
        }
        for (const auto& value:plan.at("diagnostics")) try {HUD_LOG_EVENT(LogLevel::Warn,"asset-resource","source_missing",value);}catch(...){}
    }
    const auto fingerprint=textHash(effective.dump());
    stage("candidate-ready");
    if (migratedStandaloneItems)
        details.push_back({{"kind","standalone-launch-origins-migrated"},{"objects",migratedStandaloneItems}});
    details.push_back({{"kind","asset-resources-refreshed"},{"fingerprint",fingerprint},{"sourceOnly",sourceOnly},
        {"changed",sceneChanged},{"assets",plan.at("assets").size()}});
    return {S_OK,L"에셋 리소스를 갱신했습니다.",sceneChanged?std::optional<ProbeState>{std::move(candidate)}:std::nullopt,Json::array(),std::move(details)};
}
