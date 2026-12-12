#include "audio_assets.hpp"
#include "native/domains/audio/audio_decode.hpp"
#include "profile_transaction.hpp"
#include "native/domains/persistence/state_resources.hpp"

#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <set>
#include <vector>

namespace hud {
namespace {
using Path=std::filesystem::path;
void require(bool value) {if(!value)throw E_INVALIDARG;}
void checkStop(std::stop_token stop) {
    profileCancellationPoint();
    if(stop.stop_requested())throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
}
bool validHash(std::string_view hash) {
    return hash.size()==64 && std::all_of(hash.begin(),hash.end(),[](char c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');});
}
class Handle {
public:
    explicit Handle(HANDLE handle):value_(handle) {if(value_==INVALID_HANDLE_VALUE)throw HRESULT_FROM_WIN32(GetLastError());}
    ~Handle(){CloseHandle(value_);}
    operator HANDLE() const noexcept{return value_;}
private:
    HANDLE value_;
};
std::size_t readHeader(HANDLE file,std::uint64_t offset,std::span<unsigned char> bytes) {
    LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
    if(!SetFilePointerEx(file,position,nullptr,FILE_BEGIN))throw HRESULT_FROM_WIN32(GetLastError());
    DWORD count{};
    if(!ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr))throw HRESULT_FROM_WIN32(GetLastError());
    return count;
}
bool adtsSignature(std::span<const unsigned char> header) {
    return header.size()>=2 && header[0]==0xff && (header[1]&0xf6)==0xf0;
}
bool aacSignature(HANDLE file,std::span<const unsigned char> header) {
    if(adtsSignature(header))return true;
    constexpr std::size_t tagHeaderSize=10;
    if(header.size()<tagHeaderSize || std::memcmp(header.data(),"ID3",3)!=0)return false;

    const auto version=header[3];
    if(version<2 || version>4 || header[4]==0xff || (header[5]&(0xffu>>version)))return false;
    // The size is synchsafe and excludes both the header and optional v2.4 footer.
    std::uint64_t tagSize{};
    for(const auto byte:header.subspan(6,4)) {
        if(byte&0x80)return false;
        tagSize=(tagSize<<7)|byte;
    }
    auto offset=tagHeaderSize+tagSize;
    std::array<unsigned char,tagHeaderSize> data{};
    if(version==4 && (header[5]&0x10)) {
        if(readHeader(file,offset,data)!=data.size() || std::memcmp(data.data(),"3DI",3)!=0 ||
            std::memcmp(data.data()+3,header.data()+3,tagHeaderSize-3)!=0)return false;
        offset+=tagHeaderSize;
    }
    return adtsSignature(std::span(data).first(readHeader(file,offset,data)));
}
std::uint64_t bigEndianLength(std::span<const unsigned char> bytes) {
    std::uint64_t size{};
    for(const auto byte:bytes)size=(size<<8)|byte;
    return size;
}
bool m4aSignature(HANDLE file) {
    LARGE_INTEGER length{};
    if(!GetFileSizeEx(file,&length))throw HRESULT_FROM_WIN32(GetLastError());
    const auto fileSize=static_cast<std::uint64_t>(length.QuadPart);
    std::array<unsigned char,4096> window{};
    std::uint64_t offset{},windowStart{};
    std::size_t available{};
    // Follow declared padding box sizes. Reuse nearby headers without reading
    // the contents of large padding boxes.
    while(fileSize-offset>=8) {
        const auto windowOffset=offset-windowStart;
        if(windowOffset>=available || available-windowOffset<16) {
            profileCancellationPoint();
            windowStart=offset;
            available=readHeader(file,offset,window);
        }
        const auto box=std::span(window).first(available).subspan(static_cast<std::size_t>(offset-windowStart));
        if(box.size()<8)return false;
        auto boxSize=bigEndianLength(box.first(4));
        std::uint64_t headerSize=8;
        if(boxSize==1) {
            headerSize=16;
            if(box.size()<headerSize)return false;
            boxSize=bigEndianLength(box.subspan(8,8));
        }
        if(boxSize<headerSize || boxSize>fileSize-offset)return false;
        const auto* type=box.data()+4;
        if(std::memcmp(type,"ftyp",4)==0)return boxSize>=headerSize+8;
        if(std::memcmp(type,"free",4)!=0 && std::memcmp(type,"skip",4)!=0 && std::memcmp(type,"wide",4)!=0)return false;
        offset+=boxSize;
    }
    return false;
}
bool signature(const Path& path) {
    Handle file(CreateFileW(profile_detail::ioPath(profileReadPath(path)).c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    const auto extension=canonicalAudioExtension(path);
    if(extension==L".m4a")return m4aSignature(file);
    std::array<unsigned char,16> bytes{};
    const auto count=readHeader(file,0,bytes);
    if(extension==L".wav")return count>=12 &&
        std::memcmp(bytes.data(),"RIFF",4)==0 && std::memcmp(bytes.data()+8,"WAVE",4)==0;
    if(extension==L".flac")return count>=4 && std::memcmp(bytes.data(),"fLaC",4)==0;
    if(extension==L".mp3")return (count>=3 && std::memcmp(bytes.data(),"ID3",3)==0) ||
        (count>=2 && bytes[0]==0xff && (bytes[1]&0xe0)==0xe0);
    if(extension==L".aac")return aacSignature(file,std::span(bytes).first(count));
    return false;
}
void copyBytes(HANDLE input,const Path& target,std::stop_token stop) {
    Handle output(CreateFileW(profile_detail::ioPath(target).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,nullptr));
    LARGE_INTEGER begin{};
    if(!SetFilePointerEx(input,begin,nullptr,FILE_BEGIN))throw HRESULT_FROM_WIN32(GetLastError());
    std::array<unsigned char,65536> buffer{};
    for(;;) {
        checkStop(stop);DWORD count{};
        if(!ReadFile(input,buffer.data(),static_cast<DWORD>(buffer.size()),&count,nullptr))throw HRESULT_FROM_WIN32(GetLastError());
        if(!count)break;
        DWORD written{};
        if(!WriteFile(output,buffer.data(),count,&written,nullptr)||written!=count)throw HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    }
    if(!FlushFileBuffers(output))throw HRESULT_FROM_WIN32(GetLastError());
}
} // namespace

std::wstring canonicalAudioExtension(const Path& path) {
    auto extension=path.extension().wstring();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towlower(c));});
    if(extension==L".wav"||extension==L".mp3"||extension==L".flac"||extension==L".aac"||extension==L".m4a")return extension;
    return {};
}
bool supportedAudioExtension(const Path& path){return !canonicalAudioExtension(path).empty();}
bool validAudioResourceFileName(std::wstring_view name) {
    if(name.size()<68 || name.find_first_of(L"/\\:")!=name.npos)return false;
    const Path path(name);
    if(!supportedAudioExtension(path) || path.extension().wstring()!=canonicalAudioExtension(path))return false;
    const auto stem=path.stem().wstring();
    return stem.size()==64 && std::all_of(stem.begin(),stem.end(),[](wchar_t c){return(c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f');});
}
std::optional<std::string> managedAudioKey(const Path& profileRoot,const Path& path) {
    try {
        const auto root=profile_detail::normalized(profileRoot),file=profile_detail::normalized(path);
        if(!profile_detail::same(file.parent_path(),root/L"audio") || !validAudioResourceFileName(file.filename().wstring()))return {};
        profile_detail::ordinaryPath(root,file);
        const auto stem=file.stem().wstring();std::string key;key.reserve(stem.size());
        for(const auto c:stem)key.push_back(static_cast<char>(c));return key;
    } catch(...){return {};}
}
std::shared_ptr<void> leaseAudioAsset(const Path& path) {
    const auto source=profileReadPath(path);
    const bool staged=!profile_detail::same(profile_detail::normalized(source),profile_detail::normalized(path));
    const auto file=CreateFileW(profile_detail::ioPath(source).c_str(),GENERIC_READ,
        FILE_SHARE_READ|(staged?FILE_SHARE_DELETE:0),nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)throw HRESULT_FROM_WIN32(GetLastError());
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(file,&info) || (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))) {
        const auto code=GetLastError();CloseHandle(file);throw HRESULT_FROM_WIN32(code?code:ERROR_INVALID_DATA);
    }
    return std::shared_ptr<void>(file,[](void* handle){CloseHandle(handle);});
}
std::string audioFileHash(const Path& path,std::stop_token stop) {
    checkStop(stop);
    const auto held=leaseAudioAsset(path);
    BCRYPT_ALG_HANDLE algorithm{};BCRYPT_HASH_HANDLE hash{};
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)throw E_FAIL;
    struct Close {
        BCRYPT_ALG_HANDLE& algorithm;BCRYPT_HASH_HANDLE& hash;
        ~Close(){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);}
    } close{algorithm,hash};
    if(BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)<0)throw E_FAIL;
    std::array<unsigned char,65536> bytes{};
    for(;;) {
        checkStop(stop);DWORD count{};
        if(!ReadFile(held.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr))throw HRESULT_FROM_WIN32(GetLastError());
        if(!count)break;
        if(BCryptHashData(hash,bytes.data(),count,0)<0)throw E_FAIL;
    }
    std::array<unsigned char,32> digest{};
    if(BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)<0)throw E_FAIL;
    constexpr char hex[]="0123456789abcdef";
    std::string result;result.reserve(64);
    for(const auto value:digest){result+=hex[value>>4];result+=hex[value&15];}
    return result;
}
bool verifyAudioAsset(const Path& path,std::string_view expectedHash) {
    try {
        if(!validAudioResourceFileName(path.filename().wstring()) || !signature(path))return false;
        const auto stem=path.stem().wstring();std::string nameHash;nameHash.reserve(stem.size());
        for(const auto c:stem)nameHash.push_back(static_cast<char>(c));
        if(!expectedHash.empty() && (!validHash(expectedHash)||expectedHash!=nameHash))return false;
        return audioFileHash(path)==nameHash;
    } catch(...){return false;}
}
Path importAudioAsset(const Path& profileRoot,const Path& source,std::stop_token stop) {
    checkStop(stop);require(!profileRoot.empty()&&source.is_absolute()&&supportedAudioExtension(source));
    const auto root=profile_detail::normalized(profileRoot);
    const auto mutex=profileMutex(root);std::lock_guard lock(*mutex);
    const auto sourceLease=leaseAudioAsset(source);
    LARGE_INTEGER sourceSize{};
    if(!GetFileSizeEx(sourceLease.get(),&sourceSize))throw HRESULT_FROM_WIN32(GetLastError());
    require(sourceSize.QuadPart>0 && static_cast<unsigned long long>(sourceSize.QuadPart)<=0xffffffffull);
    const auto hash=audioFileHash(source,stop);
    const auto target=root/L"audio"/(std::wstring(hash.begin(),hash.end())+canonicalAudioExtension(source));
    profile_detail::ordinaryPath(root,target);
    std::unique_ptr<ProfileTransaction> own;
    if(!std::filesystem::exists(profile_detail::ioPath(profileReadPath(target)))) {
        if(!activeProfileTransaction())own=std::make_unique<ProfileTransaction>(root,"audio.import");
        else require(profile_detail::same(activeProfileTransaction()->root(),root));
        const auto staged=profileWritePath(target,true);
        std::filesystem::create_directories(profile_detail::ioPath(staged.parent_path()));
        copyBytes(sourceLease.get(),staged,stop);
    }
    const auto verified=verifyAudioAsset(target,hash);
    // The offline verifier also returns false when the active operation stops.
    checkStop(stop);
    if(!verified)throw HRESULT_FROM_WIN32(ERROR_CRC);
    static_cast<void>(probeAudioFile(target,stop));checkStop(stop);
    if(own){own->prepare();own->commit();}
    return target;
}
void collectAudioAssets(const Path& profileRoot,std::span<const std::wstring> suppliedPins) {
    if(profileRoot.empty())return;
    const auto root=profile_detail::normalized(profileRoot),directory=root/L"audio";
    const auto mutex=profileMutex(root);std::lock_guard lock(*mutex);
    std::vector<std::wstring> pins(suppliedPins.begin(),suppliedPins.end());
    if(!appendProfileResources(root,pins))return;
    std::set<std::wstring> names;
    for(const auto& path:pins) {
        if(managedAudioKey(root,path))names.insert(profile_detail::normalized(path).filename().wstring());
    }
    std::error_code error;
    for(std::filesystem::directory_iterator it(profile_detail::ioPath(directory),error),end;!error&&it!=end;it.increment(error)) {
        try {
            const auto path=profile_detail::normalized(it->path());
            if(!managedAudioKey(root,path)||names.contains(path.filename().wstring()))continue;
            profile_detail::ordinaryPath(root,path);
            if(!it->is_regular_file()||!verifyAudioAsset(path))continue;
            // Live decoders/cache entries retain a read lease without delete
            // sharing. Failed deletion retains that still-owned resource.
            DeleteFileW(profile_detail::ioPath(path).c_str());
        } catch(...){/* Preserve inaccessible, corrupt or unknown files. */}
    }
}
} // namespace hud
