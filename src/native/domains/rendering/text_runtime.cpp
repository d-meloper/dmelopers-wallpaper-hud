#include "text_runtime.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include <dwrite_3.h>
#include <array>
#include <atomic>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#pragma comment(lib,"dwrite.lib")

namespace hud {
namespace {
using Microsoft::WRL::ComPtr;
using Path=std::filesystem::path;
constexpr std::uint64_t maxFontBytes=256ull*1024*1024;
constexpr float automaticLimit=1048576.0f;
void require(bool value) { if (!value) throw E_INVALIDARG; }
void checked(HRESULT result) { if (FAILED(result)) throw result; }
bool fontExtension(const Path& path) {
    const auto extension=path.extension().wstring();
    return !_wcsicmp(extension.c_str(),L".ttf") || !_wcsicmp(extension.c_str(),L".otf") ||
        !_wcsicmp(extension.c_str(),L".ttc") || !_wcsicmp(extension.c_str(),L".otc");
}
bool validHash(const std::string& hash) {
    return hash.size()==64 && std::all_of(hash.begin(),hash.end(),[](char c) {
        return (c>='0' && c<='9') || (c>='a' && c<='f');
    });
}
std::wstring localeName() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
    return GetUserDefaultLocaleName(name,LOCALE_NAME_MAX_LENGTH)?std::wstring(name):L"en-US";
}
std::wstring localized(IDWriteLocalizedStrings* strings) {
    require(strings && strings->GetCount());
    UINT32 index{}; BOOL exists{};
    checked(strings->FindLocaleName(localeName().c_str(),&index,&exists));
    if (!exists) checked(strings->FindLocaleName(L"en-US",&index,&exists));
    if (!exists) index=0;
    UINT32 length{}; checked(strings->GetStringLength(index,&length));
    require(length>0 && length<=32767);
    std::wstring result(static_cast<std::size_t>(length)+1,L'\0');
    checked(strings->GetString(index,result.data(),length+1)); result.resize(length);
    return result;
}
ComPtr<IDWriteFactory5> newFactory(DWRITE_FACTORY_TYPE type) {
    ComPtr<IDWriteFactory5> value;
    checked(DWriteCreateFactory(type,__uuidof(IDWriteFactory5),reinterpret_cast<IUnknown**>(value.GetAddressOf())));
    return value;
}
IDWriteFactory5* systemFactory() {
    static const auto value=newFactory(DWRITE_FACTORY_TYPE_SHARED);
    return value.Get();
}
std::wstring familyName(IDWriteFontCollection* collection,UINT32 index) {
    ComPtr<IDWriteFontFamily> family; checked(collection->GetFontFamily(index,&family));
    ComPtr<IDWriteLocalizedStrings> names; checked(family->GetFamilyNames(&names));
    return localized(names.Get());
}
std::wstring pathKey(const Path& path) {
    auto result=profile_detail::normalized(path).wstring();
    std::transform(result.begin(),result.end(),result.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
    return result;
}
}

namespace text_runtime_detail {
class FontBytes final : public IUnknown {
public:
    std::vector<unsigned char> data;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** object) override {
        if (!object) return E_POINTER;
        *object=nullptr;
        if (iid!=__uuidof(IUnknown)) return E_NOINTERFACE;
        *object=static_cast<IUnknown*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto remaining=--references_; if (!remaining) delete this; return remaining;
    }
private:
    std::atomic<ULONG> references_{1};
};
struct FontFileData {
    // A private loader has one file. Releasing this owner unregisters the loader
    // and frees its bytes, rather than growing a process-wide in-memory font set.
    ComPtr<IDWriteFactory5> factory;
    ComPtr<IDWriteInMemoryFontFileLoader> loader;
    ComPtr<FontBytes> bytes;
    ComPtr<IDWriteFontFile> file;
    std::shared_ptr<void> lease;
    std::string hash;
    UINT32 faceCount{};
    bool registered{};
    ~FontFileData() {
        file.Reset();
        if (registered) factory->UnregisterFontFileLoader(loader.Get());
        loader.Reset(); bytes.Reset();
    }
};
}

namespace {
using text_runtime_detail::FontFileData;
using text_runtime_detail::FontBytes;
std::shared_ptr<FontFileData> fontFile(const Path& supplied,const std::string& expected={}) {
    require(!supplied.empty() && supplied.is_absolute() && fontExtension(supplied));
    if (!expected.empty()) require(validHash(expected));
    const auto physical=profileReadPath(supplied);
    const auto key=pathKey(physical);
    static std::mutex cacheMutex;
    static std::map<std::wstring,std::weak_ptr<FontFileData>> cache;
    {
        std::lock_guard lock(cacheMutex);
        std::erase_if(cache,[](const auto& entry){return entry.second.expired();});
        if (const auto found=cache.find(key);found!=cache.end()) if (auto value=found->second.lock()) {
            require(expected.empty() || expected==value->hash); return value;
        }
    }
    auto value=std::make_shared<FontFileData>();
    const auto readLease=leaseTextFont(supplied);
    // A staged payload is already owned by the journal. Keep its in-memory
    // font bytes alive and allow prepare to flush and publish the file.
    if (profile_detail::same(profile_detail::normalized(supplied),profile_detail::normalized(physical)))
        value->lease=readLease;
    const auto length=std::filesystem::file_size(profile_detail::ioPath(physical));
    require(length>=12 && length<=maxFontBytes);
    value->bytes.Attach(new FontBytes()); value->bytes->data.resize(static_cast<std::size_t>(length));
    std::ifstream input(profile_detail::ioPath(physical),std::ios::binary);
    require(static_cast<bool>(input));
    profile_detail::Digest digest;
    for (std::size_t at=0;at<value->bytes->data.size();) {
        profileCancellationPoint();
        const auto amount=std::min<std::size_t>(65536,value->bytes->data.size()-at);
        auto* destination=reinterpret_cast<char*>(value->bytes->data.data()+at);
        require(static_cast<bool>(input.read(destination,static_cast<std::streamsize>(amount))));
        digest.add(destination,amount); at+=amount;
    }
    require(input.peek()==std::char_traits<char>::eof());
    value->hash=digest.finish(); require(expected.empty() || expected==value->hash);
    value->factory=newFactory(DWRITE_FACTORY_TYPE_ISOLATED);
    checked(value->factory->CreateInMemoryFontFileLoader(&value->loader));
    checked(value->factory->RegisterFontFileLoader(value->loader.Get())); value->registered=true;
    checked(value->loader->CreateInMemoryFontFileReference(value->factory.Get(),value->bytes->data.data(),
        static_cast<UINT32>(value->bytes->data.size()),value->bytes.Get(),&value->file));
    BOOL supported{}; DWRITE_FONT_FILE_TYPE fileType{}; DWRITE_FONT_FACE_TYPE faceType{};
    checked(value->file->Analyze(&supported,&fileType,&faceType,&value->faceCount));
    require(supported && value->faceCount>0 && value->faceCount<=65536);
    {
        std::lock_guard lock(cacheMutex);
        if (const auto found=cache.find(key);found!=cache.end()) if (auto existing=found->second.lock()) {
            require(existing->hash==value->hash); return existing;
        }
        cache[key]=value;
    }
    return value;
}
ComPtr<IDWriteFontFaceReference> faceReference(const FontFileData& file,UINT32 index) {
    require(index<file.faceCount);
    ComPtr<IDWriteFontFaceReference> reference;
    checked(file.factory->CreateFontFaceReference(file.file.Get(),index,DWRITE_FONT_SIMULATIONS_NONE,&reference));
    return reference;
}
std::wstring faceFamily(const FontFileData& file,UINT32 index,std::wstring* faceName=nullptr) {
    auto reference=faceReference(file,index);
    ComPtr<IDWriteFontFace3> face; checked(reference->CreateFontFace(&face));
    ComPtr<IDWriteLocalizedStrings> names; checked(face->GetFamilyNames(&names));
    auto family=localized(names.Get());
    if (faceName) { names.Reset(); checked(face->GetFaceNames(&names)); *faceName=localized(names.Get()); }
    return family;
}
ComPtr<IDWriteFontCollection1> faceCollection(const FontFileData& file,UINT32 index) {
    ComPtr<IDWriteFontSetBuilder1> builder; checked(file.factory->CreateFontSetBuilder(&builder));
    const auto reference=faceReference(file,index);
    checked(builder->AddFontFaceReference(reference.Get()));
    ComPtr<IDWriteFontSet> set; checked(builder->CreateFontSet(&set));
    ComPtr<IDWriteFontCollection1> collection;
    checked(file.factory->CreateFontCollectionFromFontSet(set.Get(),&collection)); return collection;
}
DWRITE_TEXT_ALIGNMENT horizontal(TextAlignment alignment) {
    return alignment==TextAlignment::Centre?DWRITE_TEXT_ALIGNMENT_CENTER:
        alignment==TextAlignment::End?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING;
}
DWRITE_PARAGRAPH_ALIGNMENT vertical(TextAlignment alignment) {
    return alignment==TextAlignment::Centre?DWRITE_PARAGRAPH_ALIGNMENT_CENTER:
        alignment==TextAlignment::End?DWRITE_PARAGRAPH_ALIGNMENT_FAR:DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
}
ComPtr<IDWriteTextLayout> makeLayout(IDWriteFactory* factory,IDWriteTextFormat* format,
    const TextComponent& value,const std::wstring& content,float width,float height) {
    ComPtr<IDWriteTextLayout> layout;
    checked(factory->CreateTextLayout(content.data(),static_cast<UINT32>(content.size()),format,width,height,&layout));
    const DWRITE_TEXT_RANGE range{0,static_cast<UINT32>(content.size())};
    if (value.underline) checked(layout->SetUnderline(TRUE,range));
    if (value.strikeout) checked(layout->SetStrikethrough(TRUE,range));
    if (value.characterSpacing!=0) {
        ComPtr<IDWriteTextLayout1> tracking; checked(layout.As(&tracking));
        checked(tracking->SetCharacterSpacing(0,static_cast<FLOAT>(value.characterSpacing),0,range));
    }
    return layout;
}
// DirectWrite trimming applies to width. Vertical overflow also needs a final
// visible-line marker; choose its cut at shaped cluster boundaries in O(log n)
// layout preparations, once at the edit/load boundary.
ComPtr<IDWriteTextLayout> trimHeight(IDWriteFactory* factory,IDWriteTextFormat* format,
    const TextComponent& value,ComPtr<IDWriteTextLayout> layout) {
    DWRITE_TEXT_METRICS metrics{}; checked(layout->GetMetrics(&metrics));
    if (metrics.height<=value.height || value.content.empty()) return layout;
    UINT32 clusterCount{};
    const auto queried=layout->GetClusterMetrics(nullptr,0,&clusterCount);
    if (queried!=E_NOT_SUFFICIENT_BUFFER) checked(queried);
    require(clusterCount<=value.content.size());
    std::vector<DWRITE_CLUSTER_METRICS> clusters(clusterCount);
    if (clusterCount) checked(layout->GetClusterMetrics(clusters.data(),clusterCount,&clusterCount));
    std::vector<std::size_t> boundaries{0}; std::size_t position{};
    for (const auto& cluster:clusters) { position+=cluster.length; boundaries.push_back(position); }
    require(position==value.content.size());
    std::size_t low{},high=boundaries.size()-1;
    auto result=makeLayout(factory,format,value,L"\x2026",static_cast<FLOAT>(value.width),static_cast<FLOAT>(value.height));
    while (low<=high) {
        const auto middle=low+(high-low)/2;
        auto count=boundaries[middle];
        while (count && (value.content[count-1]==L'\r' || value.content[count-1]==L'\n')) --count;
        // The only positions removed above are newline code units, never a glyph cluster.
        auto content=value.content.substr(0,count); content.push_back(L'\x2026');
        auto candidate=makeLayout(factory,format,value,content,static_cast<FLOAT>(value.width),static_cast<FLOAT>(value.height));
        checked(candidate->GetMetrics(&metrics));
        if (metrics.height<=value.height) { result=std::move(candidate); low=middle+1; }
        else { if (!middle) break; high=middle-1; }
    }
    return result;
}
}

std::shared_ptr<void> TextSystem::leaseTextFont(const Path& supplied) {
    const auto path=profileReadPath(supplied);
    const bool staged=!profile_detail::same(profile_detail::normalized(path),profile_detail::normalized(supplied));
    // In-memory font data keeps staged fonts independent from the publication
    // filename. Staged handles permit transaction rename; final leases prevent GC.
    const auto handle=CreateFileW(profile_detail::ioPath(path).c_str(),GENERIC_READ,
        FILE_SHARE_READ|(staged?FILE_SHARE_DELETE:0),nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (handle==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    return std::shared_ptr<void>(handle,[](void* value){CloseHandle(value);});
}

std::vector<std::wstring> TextSystem::installedTextFonts() {
    ComPtr<IDWriteFontCollection1> collection;
    checked(systemFactory()->GetSystemFontCollection(FALSE,&collection,TRUE));
    std::vector<std::wstring> result; result.reserve(collection->GetFontFamilyCount());
    for (UINT32 index=0;index<collection->GetFontFamilyCount();++index) result.push_back(familyName(collection.Get(),index));
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return _wcsicmp(a.c_str(),b.c_str())<0;});
    result.erase(std::unique(result.begin(),result.end(),[](const auto& a,const auto& b){return !_wcsicmp(a.c_str(),b.c_str());}),result.end());
    return result;
}

std::vector<TextFontFace> TextSystem::textFontFileFaces(const Path& path) {
    const auto file=fontFile(path);
    std::vector<TextFontFace> result; result.reserve(file->faceCount);
    for (UINT32 index=0;index<file->faceCount;++index) {
        profileCancellationPoint();
        std::wstring face;
        auto family=faceFamily(*file,index,&face);
        result.push_back({TextFont{family,profile_detail::normalized(path).wstring(),file->hash,index},family+L" · "+face});
    }
    return result;
}

TextFont TextSystem::importTextFont(const Path& root,const TextFont& candidate) {
    require(!root.empty() && !candidate.path.empty() && validHash(candidate.hash));
    const auto file=fontFile(candidate.path,candidate.hash);
    require(candidate.faceIndex<file->faceCount);
    const auto fonts=profile_detail::normalized(root)/L"fonts";
    auto extension=Path(candidate.path).extension().wstring();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
    const auto target=fonts/(std::wstring(file->hash.begin(),file->hash.end())+extension);
    profile_detail::ordinaryPath(profile_detail::normalized(root),target);
    TextFont result{faceFamily(*file,candidate.faceIndex),target.wstring(),file->hash,candidate.faceIndex};
    if (std::filesystem::exists(profile_detail::ioPath(profileReadPath(target)))) {
        require(verifyTextFont(target,file->hash)); return result;
    }
    std::unique_ptr<ProfileTransaction> transaction;
    if (!activeProfileTransaction()) transaction=std::make_unique<ProfileTransaction>(root,"font.import");
    else require(profile_detail::same(activeProfileTransaction()->root(),profile_detail::normalized(root)));
    const auto staged=profileWritePath(target,true);
    std::filesystem::create_directories(profile_detail::ioPath(staged.parent_path()));
    {
        std::ofstream output(profile_detail::ioPath(staged),std::ios::binary|std::ios::trunc);
        if (!output) throw E_FAIL;
        for (std::size_t at=0;at<file->bytes->data.size();) {
            profileCancellationPoint();
            const auto amount=std::min<std::size_t>(65536,file->bytes->data.size()-at);
            output.write(reinterpret_cast<const char*>(file->bytes->data.data()+at),static_cast<std::streamsize>(amount));
            if (!output) throw E_FAIL;
            at+=amount;
        }
        output.flush(); if (!output) throw E_FAIL;
    }
    if (transaction) { transaction->prepare(); transaction->commit(); }
    return result;
}

bool TextSystem::verifyTextFont(const Path& path,const std::string& expectedHash,
    std::shared_ptr<const void>* retained) {
    if (retained) retained->reset();
    try {
        if (!validHash(expectedHash)) return false;
        const auto file=fontFile(path,expectedHash);
        if (retained && file->lease) *retained=file;
        return file->hash==expectedHash;
    } catch (...) { return false; }
}

HRESULT TextSystem::prepareText(const TextComponent& value,std::shared_ptr<const PreparedText>& result,
    std::wstring& error,const PreparedText* previous,std::optional<AutomaticTextLimits> limits) {
    error.clear();
    try {
        require(value.valid());
        auto prepared=std::make_shared<PreparedText>(); prepared->value=value;
        ComPtr<IDWriteFontCollection1> collection;
        IDWriteFactory5* factory=systemFactory();
        auto family=value.font.family;
        if (!value.font.path.empty()) {
            auto file=previous && previous->fontLease && previous->value.font==value.font?
                previous->fontLease:fontFile(value.font.path,value.font.hash);
            collection=faceCollection(*file,value.font.faceIndex);
            family=familyName(collection.Get(),0);
            factory=file->factory.Get(); prepared->fontLease=std::move(file);
        } else {
            checked(factory->GetSystemFontCollection(FALSE,&collection,FALSE));
            UINT32 index{}; BOOL exists{};
            checked(collection->FindFamilyName(family.c_str(),&index,&exists));
            if (!exists) {
                family=L"Segoe UI";
                checked(collection->FindFamilyName(family.c_str(),&index,&exists));
                if (!exists) { require(collection->GetFontFamilyCount()>0); family=familyName(collection.Get(),0); }
                prepared->warning=L"설치되지 않은 폰트 '"+value.font.family+L"' 대신 '"+family+L"'로 표시합니다.";
            }
        }
        ComPtr<IDWriteTextFormat> format;
        checked(factory->CreateTextFormat(family.c_str(),collection.Get(),static_cast<DWRITE_FONT_WEIGHT>(value.weight),
            value.italic?DWRITE_FONT_STYLE_ITALIC:DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,
            static_cast<FLOAT>(value.fontSize),localeName().c_str(),&format));
        const bool automatic=value.sizeMode==TextSizeMode::Automatic;
        checked(format->SetWordWrapping(automatic || !value.wrap?DWRITE_WORD_WRAPPING_NO_WRAP:DWRITE_WORD_WRAPPING_WRAP));
        if (value.lineSpacing>0) {
            UINT32 index{}; BOOL exists{};
            checked(collection->FindFamilyName(family.c_str(),&index,&exists)); require(exists);
            ComPtr<IDWriteFontFamily> fontFamily; checked(collection->GetFontFamily(index,&fontFamily));
            ComPtr<IDWriteFont> font;
            checked(fontFamily->GetFirstMatchingFont(static_cast<DWRITE_FONT_WEIGHT>(value.weight),DWRITE_FONT_STRETCH_NORMAL,
                value.italic?DWRITE_FONT_STYLE_ITALIC:DWRITE_FONT_STYLE_NORMAL,&font));
            DWRITE_FONT_METRICS metrics{}; font->GetMetrics(&metrics);
            const auto height=static_cast<FLOAT>(value.fontSize*value.lineSpacing);
            const auto units=std::max<unsigned>(1,static_cast<unsigned>(metrics.ascent)+metrics.descent);
            checked(format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,height,height*metrics.ascent/units));
        }
        const auto enableEllipsis=[&] {
            ComPtr<IDWriteInlineObject> marker; checked(factory->CreateEllipsisTrimmingSign(format.Get(),&marker));
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            checked(format->SetTrimming(&trimming,marker.Get()));
        };
        if (!automatic && value.overflow==TextOverflow::Ellipsis) enableEllipsis();
        auto layout=makeLayout(factory,format.Get(),value,value.content,
            automatic?automaticLimit:static_cast<FLOAT>(value.width),automatic?automaticLimit:static_cast<FLOAT>(value.height));
        if (automatic) {
            DWRITE_TEXT_METRICS metrics{}; checked(layout->GetMetrics(&metrics));
            prepared->width=std::max(1.0,static_cast<double>(metrics.widthIncludingTrailingWhitespace));
            prepared->height=std::max(1.0,static_cast<double>(metrics.height));
            if (limits && (prepared->width>limits->width || prepared->height>limits->height)) {
                // Use the fixed renderer's clipping and ellipsis for the constrained
                // presentation only. Short names retain their natural glyph bounds.
                auto& bounded=prepared->value;
                prepared->boundedAutomatic=true;
                bounded.sizeMode=TextSizeMode::Fixed;
                bounded.wrap=true;
                bounded.overflow=TextOverflow::Ellipsis;
                bounded.width=std::clamp(prepared->width,1.0,std::clamp(limits->width,1.0,double(automaticLimit)));
                bounded.height=std::clamp(limits->height,1.0,double(automaticLimit));
                checked(format->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK));
                layout=makeLayout(factory,format.Get(),bounded,bounded.content,
                    static_cast<FLOAT>(bounded.width),static_cast<FLOAT>(bounded.height));
                checked(layout->GetMetrics(&metrics));
                // Horizontal trimming can suppress emergency wrapping. Enable
                // it only if even a shaped cluster cannot fit the chosen width.
                if (metrics.width>static_cast<FLOAT>(bounded.width)) {
                    enableEllipsis();
                    layout=makeLayout(factory,format.Get(),bounded,bounded.content,
                        static_cast<FLOAT>(bounded.width),static_cast<FLOAT>(bounded.height));
                }
                layout=trimHeight(factory,format.Get(),bounded,std::move(layout));
                checked(layout->GetMetrics(&metrics));
                bounded.height=std::clamp(static_cast<double>(metrics.height),1.0,bounded.height);
                prepared->width=bounded.width;prepared->height=bounded.height;
            }
            require(std::isfinite(prepared->width) && std::isfinite(prepared->height) &&
                prepared->width<=automaticLimit && prepared->height<=automaticLimit);
            checked(layout->SetMaxWidth(static_cast<FLOAT>(prepared->width)));
            checked(layout->SetMaxHeight(static_cast<FLOAT>(prepared->height)));
        } else {
            prepared->width=value.width; prepared->height=value.height;
            if (value.overflow==TextOverflow::Ellipsis) layout=trimHeight(factory,format.Get(),value,std::move(layout));
        }
        checked(layout->SetTextAlignment(horizontal(value.horizontal)));
        checked(layout->SetParagraphAlignment(vertical(value.vertical)));
        if (prepared->value.sizeMode==TextSizeMode::Automatic) {
            DWRITE_OVERHANG_METRICS overhang{}; checked(layout->GetOverhangMetrics(&overhang));
            prepared->overhangLeft=std::max(0.0,static_cast<double>(overhang.left));
            prepared->overhangTop=std::max(0.0,static_cast<double>(overhang.top));
            prepared->overhangRight=std::max(0.0,static_cast<double>(overhang.right));
            prepared->overhangBottom=std::max(0.0,static_cast<double>(overhang.bottom));
        }
        prepared->layout=std::move(layout); result=std::move(prepared); return S_OK;
    } catch (HRESULT code) {
        error=code==E_INVALIDARG?L"텍스트 값이나 폰트 파일이 올바르지 않습니다.":L"텍스트 배치 또는 폰트 준비에 실패했습니다.";
        return code;
    } catch (const std::bad_alloc&) { error=L"텍스트를 준비할 메모리가 부족합니다."; return E_OUTOFMEMORY; }
      catch (...) { error=L"텍스트 또는 폰트 파일을 읽을 수 없습니다."; return E_FAIL; }
}

void TextSystem::collectTextFonts(const Path& root,std::span<const std::wstring> pinnedPaths) {
    if (root.empty()) return;
    const auto normalized=profile_detail::normalized(root);
    const auto mutex=profileMutex(normalized); std::lock_guard lock(*mutex);
    std::vector<std::wstring> durable(pinnedPaths.begin(),pinnedPaths.end());
    if (!appendProfileResources(normalized,durable)) return;
    const auto directory=normalized/L"fonts";
    std::set<std::wstring> pinned;
    for (const auto& path:durable) {
        try {
            const auto file=profile_detail::normalized(path);
            if (profile_detail::same(file.parent_path(),directory)) pinned.insert(pathKey(file));
        } catch (...) { return; }
    }
    std::error_code failure;
    for (std::filesystem::directory_iterator at(profile_detail::ioPath(directory),failure),end;
        !failure && at!=end;at.increment(failure)) {
        try {
            const auto path=profile_detail::normalized(at->path());
            profile_detail::ordinaryPath(normalized,path);
            if (!at->is_regular_file() || !fontExtension(path) || pinned.contains(pathKey(path))) continue;
            const auto name=path.stem().wstring();
            if (name.size()!=64 || !std::all_of(name.begin(),name.end(),[](wchar_t c) {
                return (c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f');
            })) continue;
            std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
            std::array<unsigned char,4> signature{};
            if (!input.read(reinterpret_cast<char*>(signature.data()),signature.size())) continue;
            const bool known=(signature==std::array<unsigned char,4>{0,1,0,0}) ||
                (signature==std::array<unsigned char,4>{'O','T','T','O'}) ||
                (signature==std::array<unsigned char,4>{'t','t','c','f'});
            input.close(); if (!known) continue;
            // Active PreparedText resources own no-delete final file leases.
            DeleteFileW(profile_detail::ioPath(path).c_str());
        } catch (...) { /* Unknown ownership or inaccessible files are retained. */ }
    }
}
std::shared_ptr<void> leaseTextFont(const Path& path) { return TextSystem::leaseTextFont(path); }
std::vector<std::wstring> installedTextFonts() { return TextSystem::installedTextFonts(); }
std::vector<TextFontFace> textFontFileFaces(const Path& path) { return TextSystem::textFontFileFaces(path); }
TextFont importTextFont(const Path& root,const TextFont& candidate) { return TextSystem::importTextFont(root,candidate); }
bool verifyTextFont(const Path& path,const std::string& expectedHash,std::shared_ptr<const void>* retained) {
    return TextSystem::verifyTextFont(path,expectedHash,retained);
}
HRESULT prepareText(const TextComponent& value,std::shared_ptr<const PreparedText>& result,
    std::wstring& error,const PreparedText* previous) {
    return TextSystem::prepareText(value,result,error,previous);
}
void collectTextFonts(const Path& root,std::span<const std::wstring> pinnedPaths) {
    TextSystem::collectTextFonts(root,pinnedPaths);
}
}
