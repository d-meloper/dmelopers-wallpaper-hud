#include "image_assets.hpp"
#include "image.hpp"
#include "profile_transaction.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include "native/domains/assets/asset_resource_paths.hpp"

#include <bcrypt.h>
#include <compressapi.h>
#include <array>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_map>
#include <set>
#include <string_view>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>

namespace hud {
namespace {
constexpr char magic[] = "WHUDIMG2";
bool readImageAssetSignature(std::istream& input) {
    char signature[sizeof(magic)-1];
    return input.read(signature,sizeof(signature)) && std::memcmp(signature,magic,sizeof(signature))==0;
}
constexpr std::uint64_t maxPixels = 512ull * 1024 * 1024;
void require(bool value) { if (!value) throw std::wstring(L"내부 이미지 파일이 손상되었거나 지원 범위를 벗어납니다. 원본을 다시 선택하세요."); }
void checkStop(std::stop_token stop) {
    profileCancellationPoint();
    if (stop.stop_requested()) throw std::wstring(L"이미지 가져오기를 취소했습니다.");
}

std::string digest(std::span<const std::uint8_t> bytes) {
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw E_FAIL;
    struct Close { BCRYPT_ALG_HANDLE value; ~Close() { BCryptCloseAlgorithmProvider(value,0); } } close{algorithm};
    std::string result(32,'\0');
    if (bytes.size()>ULONG_MAX || BCryptHash(algorithm,nullptr,0,const_cast<PUCHAR>(bytes.data()),
        static_cast<ULONG>(bytes.size()),reinterpret_cast<PUCHAR>(result.data()),32)<0) throw E_FAIL;
    return result;
}
void requireImageHeaderDigest(std::istream& input) {
    constexpr auto signatureSize=static_cast<std::streamoff>(sizeof(magic)-1);
    const auto size=static_cast<std::streamoff>(input.tellg())-signatureSize;
    require(size>0 && size<128*1024);
    input.seekg(signatureSize);
    std::vector<std::uint8_t> header(static_cast<std::size_t>(size));
    require(static_cast<bool>(input.read(reinterpret_cast<char*>(header.data()),header.size())));
    std::string expected(32,'\0');
    require(static_cast<bool>(input.read(expected.data(),expected.size())) && digest(header)==expected);
}
std::wstring hex(const std::string& key) {
    require(key.size()==32);
    constexpr wchar_t digits[]=L"0123456789abcdef";
    std::wstring result;
    for (unsigned char value:key) { result.push_back(digits[value>>4]); result.push_back(digits[value&15]); }
    return result;
}
std::optional<std::string> unhex(std::wstring value) {
    if (value.size()!=64) return {};
    std::string result;
    for (std::size_t index=0;index<64;index+=2) {
        unsigned byte{};
        for (unsigned offset=0;offset<2;++offset) {
            auto c=value[index+offset];
            if (c>=L'A' && c<=L'F') c+=L'a'-L'A';
            const unsigned n=c>=L'0'&&c<=L'9'?c-L'0':c>=L'a'&&c<=L'f'?c-L'a'+10:16;
            if (n>=16) return {};
            byte=byte*16+n;
        }
        result.push_back(static_cast<char>(byte));
    }
    return result;
}
template<class T> void put(std::ostream& output,T value) {
    output.write(reinterpret_cast<const char*>(&value),sizeof(value));
    if (!output) throw E_FAIL;
}
template<class T> T get(std::istream& input) {
    T value{};
    require(static_cast<bool>(input.read(reinterpret_cast<char*>(&value),sizeof(value))));
    return value;
}

struct Compressed { unsigned algorithm{}; std::vector<std::uint8_t> bytes; };
std::vector<std::uint8_t> compress(std::span<const std::uint8_t> source,unsigned algorithm) {
    COMPRESSOR_HANDLE compressor{};
    if (!CreateCompressor(algorithm,nullptr,&compressor)) throw HRESULT_FROM_WIN32(GetLastError());
    struct Close { COMPRESSOR_HANDLE value; ~Close() { CloseCompressor(value); } } close{compressor};
    SIZE_T required{};
    if (!Compress(compressor,source.data(),source.size(),nullptr,0,&required) && GetLastError()!=ERROR_INSUFFICIENT_BUFFER)
        throw HRESULT_FROM_WIN32(GetLastError());
    std::vector<std::uint8_t> result(required);
    if (!Compress(compressor,source.data(),source.size(),result.data(),result.size(),&required))
        throw HRESULT_FROM_WIN32(GetLastError());
    if (required>=source.size()) return {};
    result.resize(required);
    return result;
}
void writeBlock(std::ostream& out,std::span<const std::uint8_t> source,std::stop_token stop,bool pixels=false) {
    checkStop(stop);
    Compressed best;
    best.bytes=compress(source,COMPRESS_ALGORITHM_XPRESS_HUFF);
    if (!best.bytes.empty()) best.algorithm=COMPRESS_ALGORITHM_XPRESS_HUFF;
    const auto bestSize=best.algorithm?best.bytes.size():source.size();
    // LZMS is an import-time option for small blocks. Prefer the fast codec
    // whenever the extra compression saves less than five percent.
    if (source.size()<=4*1024*1024) {
        checkStop(stop);
        auto compact=compress(source,COMPRESS_ALGORITHM_LZMS);
        if (!compact.empty() && compact.size()<bestSize*0.95) {
            best.algorithm=COMPRESS_ALGORITHM_LZMS; best.bytes=std::move(compact);
        }
    }
    if (pixels && source.size()%4==0 && source.size()<=64*1024*1024) {
        checkStop(stop);
        std::vector<std::uint8_t> planes(source.size());
        const auto count=source.size()/4;
        for (std::size_t pixel=0;pixel<count;++pixel)
            for (unsigned channel=0;channel<4;++channel) planes[channel*count+pixel]=source[pixel*4+channel];
        auto planar=compress(planes,COMPRESS_ALGORITHM_XPRESS_HUFF);
        unsigned algorithm=COMPRESS_ALGORITHM_XPRESS_HUFF;
        if (source.size()<=4*1024*1024) {
            auto compact=compress(planes,COMPRESS_ALGORITHM_LZMS);
            if (!compact.empty() && (planar.empty() || compact.size()<planar.size()*0.95)) {
                planar=std::move(compact); algorithm=COMPRESS_ALGORITHM_LZMS;
            }
        }
        if (!planar.empty() && planar.size()<(best.algorithm?best.bytes.size():source.size())) {
            best.bytes=std::move(planar); best.algorithm=algorithm|0x10000;
        }
    }
    if (pixels && source.size()%4==0 && source.size()<=4*1024*1024) {
        // Exact palettes keep pixel-art atlases compact without quantization.
        // A 16-bit index also supports GIFs whose frames use different palettes.
        std::unordered_map<std::uint32_t,std::uint16_t> colors;
        std::vector<std::uint32_t> palette;
        std::vector<std::uint16_t> indices;
        const auto count=source.size()/4;
        indices.reserve(count);
        for (std::size_t pixel=0;pixel<count;++pixel) {
            std::uint32_t color{}; std::memcpy(&color,source.data()+pixel*4,4);
            const auto found=colors.find(color);
            if (found!=colors.end()) indices.push_back(found->second);
            else {
                if (palette.size()>=4096) break;
                const auto index=static_cast<std::uint16_t>(palette.size());
                colors.emplace(color,index); palette.push_back(color); indices.push_back(index);
            }
        }
        const auto size=4+palette.size()*4+count*2;
        if (indices.size()==count && size<source.size()) {
            std::vector<std::uint8_t> indexed(size);
            const auto entries=static_cast<unsigned>(palette.size());
            std::memcpy(indexed.data(),&entries,4);
            std::memcpy(indexed.data()+4,palette.data(),palette.size()*4);
            const auto offset=4+palette.size()*4;
            for (std::size_t pixel=0;pixel<count;++pixel) {
                indexed[offset+pixel]=static_cast<std::uint8_t>(indices[pixel]);
                indexed[offset+count+pixel]=static_cast<std::uint8_t>(indices[pixel]>>8);
            }
            auto packed=compress(indexed,COMPRESS_ALGORITHM_XPRESS_HUFF);
            unsigned algorithm=COMPRESS_ALGORITHM_XPRESS_HUFF;
            auto compact=compress(indexed,COMPRESS_ALGORITHM_LZMS);
            if (!compact.empty() && (packed.empty() || compact.size()<packed.size()*0.95)) {
                packed=std::move(compact); algorithm=COMPRESS_ALGORITHM_LZMS;
            }
            if (!packed.empty() && packed.size()<(best.algorithm?best.bytes.size():source.size())) {
                best.bytes=std::move(packed); best.algorithm=algorithm|0x20000;
            }
        }
    }
    checkStop(stop);
    const auto data=best.algorithm?std::span<const std::uint8_t>(best.bytes):source;
    put(out,static_cast<std::uint64_t>(source.size()));
    put(out,static_cast<std::uint64_t>(data.size()));
    put(out,best.algorithm);
    const auto hash=digest(source); out.write(hash.data(),hash.size());
    out.write(reinterpret_cast<const char*>(data.data()),data.size());
    if (!out) throw E_FAIL;
}
std::vector<std::uint8_t> readBlock(std::istream& in,std::uint64_t maximum,std::stop_token stop) {
    checkStop(stop);
    const auto raw=get<std::uint64_t>(in),stored=get<std::uint64_t>(in);
    const auto format=get<unsigned>(in),algorithm=format&0xffff,transform=format>>16;
    require(raw>0 && raw<=maximum && stored>0 && stored<=raw &&
        (algorithm==0 || algorithm==COMPRESS_ALGORITHM_XPRESS_HUFF || algorithm==COMPRESS_ALGORITHM_LZMS) &&
        transform<=2 && (!transform || (algorithm && raw%4==0 && raw<=64*1024*1024)) &&
        (transform!=2 || raw<=4*1024*1024));
    std::string expected(32,'\0'); require(static_cast<bool>(in.read(expected.data(),32)));
    std::vector<std::uint8_t> data(static_cast<std::size_t>(stored));
    require(static_cast<bool>(in.read(reinterpret_cast<char*>(data.data()),data.size())));
    if (algorithm) {
        DECOMPRESSOR_HANDLE decompressor{};
        if (!CreateDecompressor(algorithm,nullptr,&decompressor)) throw HRESULT_FROM_WIN32(GetLastError());
        struct Close { DECOMPRESSOR_HANDLE value; ~Close() { CloseDecompressor(value); } } close{decompressor};
        SIZE_T expanded=static_cast<SIZE_T>(raw);
        if (transform==2) {
            require(!Decompress(decompressor,data.data(),data.size(),nullptr,0,&expanded) && GetLastError()==ERROR_INSUFFICIENT_BUFFER);
            require(expanded<raw && expanded>=4+raw/2);
        }
        std::vector<std::uint8_t> pixels(expanded);
        SIZE_T actual{};
        require(Decompress(decompressor,data.data(),data.size(),pixels.data(),pixels.size(),&actual) && actual==expanded);
        data=std::move(pixels);
    } else require(raw==stored);
    if (transform==1) {
        std::vector<std::uint8_t> pixels(data.size());
        const auto count=data.size()/4;
        for (std::size_t pixel=0;pixel<count;++pixel)
            for (unsigned channel=0;channel<4;++channel) pixels[pixel*4+channel]=data[channel*count+pixel];
        data=std::move(pixels);
    } else if (transform==2) {
        unsigned colors{}; std::memcpy(&colors,data.data(),4);
        const auto count=static_cast<std::size_t>(raw/4),offset=std::size_t(4)+std::size_t(colors)*4;
        require(colors>0 && colors<=4096 && data.size()==offset+count*2);
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(raw));
        for (std::size_t pixel=0;pixel<count;++pixel) {
            const auto index=unsigned(data[offset+pixel])|(unsigned(data[offset+count+pixel])<<8);
            require(index<colors);
            std::memcpy(pixels.data()+pixel*4,data.data()+4+index*4,4);
        }
        data=std::move(pixels);
    }
    checkStop(stop);
    require(digest(data)==expected);
    return data;
}
std::shared_ptr<void> lease(const std::filesystem::path& path) {
    // The package repository is protected by verified references and the
    // profile journal. During an explicit retirement the old scene keeps its
    // decoded pixels for rollback while the journal moves the retained file.
    const auto store=path.parent_path().parent_path();
    const auto profile=store.parent_path().parent_path().parent_path();
    const bool retained=asset_resource_paths::retainedImageCacheKey(profile,path).has_value();
    const auto handle=CreateFileW(profile_detail::ioPath(path).c_str(),GENERIC_READ,
        FILE_SHARE_READ|(retained?FILE_SHARE_DELETE:0),nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (handle==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    return std::shared_ptr<void>(handle,[](void* value) { CloseHandle(value); });
}
} // namespace

std::filesystem::path imageAssetPath(const std::filesystem::path& root,const std::string& key) {
    return root/(hex(key)+L".whasset");
}
std::optional<std::string> managedImageKey(const std::filesystem::path& root,const std::filesystem::path& path) {
    if (root.empty()) return {};
    std::error_code error;
    const auto parent=std::filesystem::weakly_canonical(profile_detail::ioPath(path.parent_path()),error);
    if (error) return {};
    const auto owned=std::filesystem::weakly_canonical(profile_detail::ioPath(root),error);
    if (error || _wcsicmp(parent.c_str(),owned.c_str()) || _wcsicmp(path.extension().c_str(),L".whasset")) return {};
    return unhex(path.stem().wstring());
}

std::wstring imageAssetOriginalName(const std::filesystem::path& path) {
    const auto fallback=path.filename().wstring();
    if (_wcsicmp(path.extension().c_str(),L".whasset")) return fallback;
    // Original names can be read without decoding the image payload.
    try {
        std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
        require(readImageAssetSignature(input));
        input.seekg(32,std::ios::cur);
        const auto count=get<unsigned>(input); require(count>0 && count<=255);
        std::wstring name(count,L'\0');
        require(static_cast<bool>(input.read(reinterpret_cast<char*>(name.data()),count*sizeof(wchar_t))));
        require(name.find_first_of(L"\\/:\0",0,4)==std::wstring::npos);
        return name;
    } catch (...) { return fallback; }
}

std::filesystem::path retainImageAssetSource(const std::filesystem::path& profileRoot,
    const std::filesystem::path& source,const std::string& sourceKey,std::stop_token stop) {
    checkStop(stop);
    const auto root=profile_detail::normalized(profileRoot);
    auto extension=source.extension().wstring();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
    if (extension.empty() || extension.size()>16) extension=L".bin";
    require(extension!=L".whasset");
    const auto key=hex(sourceKey);
    const auto target=profile_detail::normalized(root/L"asset-resources"/L".imports"/L"images"/(key+extension));
    profile_detail::ordinaryPath(root,target);
    const auto expected=profile_detail::utf8(key);
    if (std::filesystem::exists(profile_detail::ioPath(target))) {
        require(profile_detail::hash(target)==expected);return target;
    }
    const auto size=std::filesystem::file_size(profile_detail::ioPath(source));require(size>0 && size<=maximumImageSourceBytes);
    std::filesystem::create_directories(profile_detail::ioPath(target.parent_path()));
    const auto temporary=std::filesystem::path(target.wstring()+L".pending-"+profile_detail::path(profile_detail::token()).wstring());
    struct Cleanup {std::filesystem::path path;~Cleanup(){if(!path.empty())DeleteFileW(profile_detail::ioPath(path).c_str());}} cleanup{temporary};
    if (!CopyFileW(profile_detail::ioPath(source).c_str(),profile_detail::ioPath(temporary).c_str(),TRUE)) throw HRESULT_FROM_WIN32(GetLastError());
    checkStop(stop);require(profile_detail::hash(temporary)==expected);
    if (!MoveFileExW(profile_detail::ioPath(temporary).c_str(),profile_detail::ioPath(target).c_str(),MOVEFILE_WRITE_THROUGH)) {
        const auto error=GetLastError();
        if (error!=ERROR_ALREADY_EXISTS && error!=ERROR_FILE_EXISTS) throw HRESULT_FROM_WIN32(error);
        require(profile_detail::hash(target)==expected);
    } else cleanup.path.clear();
    return target;
}

std::optional<ImageAssetSource> readImageAssetSource(const std::filesystem::path& path,std::stop_token stop) {
    checkStop(stop);const auto held=lease(path);
    require(std::filesystem::file_size(profile_detail::ioPath(path))<=maxPixels+maximumImageSourceBytes+1024*1024);
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
    require(readImageAssetSignature(input));
    std::string sourceKey(32,'\0');
    require(static_cast<bool>(input.read(sourceKey.data(),32)));
    require(_wcsicmp(path.filename().c_str(),imageAssetPath(path.parent_path(),sourceKey).filename().c_str())==0);
    const auto units=get<unsigned>(input);require(units>0 && units<=255);
    std::wstring name(units,L'\0');require(static_cast<bool>(input.read(reinterpret_cast<char*>(name.data()),units*sizeof(wchar_t))));
    require(name.find_first_of(L"\\/:\0",0,4)==std::wstring::npos);
    const auto width=get<unsigned>(input),height=get<unsigned>(input),loop=get<unsigned>(input),pages=get<unsigned>(input),frames=get<unsigned>(input);
    require(width>0 && height>0 && width<=16384 && height<=16384 && std::uint64_t(width)*height*4<=maxPixels &&
        pages<=4096 && frames<=4096 && loop<=65536 && ((pages==0)==(frames==0)));
    input.seekg(static_cast<std::streamoff>(frames*4+pages*2)*sizeof(unsigned),std::ios::cur);
    requireImageHeaderDigest(input);
    if (pages) return {};
    auto encoded=readBlock(input,maximumImageSourceBytes,stop);require(digest(encoded)==sourceKey);
    require(input.peek()==std::char_traits<char>::eof());
    return ImageAssetSource{std::move(name),std::move(encoded),std::move(sourceKey)};
}

std::shared_ptr<const DecodedImage> readImageAsset(const std::filesystem::path& path,std::stop_token stop,
    std::uint64_t maxStaticPixels,ImageDecodeIntent intent) {
    checkStop(stop);
    const auto held=lease(path); // keeps GC from deleting an asset used by any process
    require(std::filesystem::file_size(profile_detail::ioPath(path))<=maxPixels+maximumImageSourceBytes+1024*1024);
    std::ifstream in(profile_detail::ioPath(path),std::ios::binary);
    require(readImageAssetSignature(in));
    std::string sourceKey(32,'\0'); require(static_cast<bool>(in.read(sourceKey.data(),32)));
    require(_wcsicmp(path.filename().c_str(),imageAssetPath(path.parent_path(),sourceKey).filename().c_str())==0);
    const auto nameSize=get<unsigned>(in); require(nameSize>0 && nameSize<=255);
    std::wstring name(nameSize,L'\0'); require(static_cast<bool>(in.read(reinterpret_cast<char*>(name.data()),nameSize*sizeof(wchar_t))));
    require(name.find_first_of(L"\\/:\0",0,4)==std::wstring::npos);
    auto image=std::make_shared<DecodedImage>();
    image->width=get<unsigned>(in); image->height=get<unsigned>(in); image->loopCount=get<unsigned>(in);
    const auto pages=get<unsigned>(in),frames=get<unsigned>(in);
    require(image->width>0 && image->height>0 && image->width<=16384 && image->height<=16384 &&
        std::uint64_t(image->width)*image->height*4<=maxPixels && pages<=4096 && frames<=4096 &&
        image->loopCount<=65536 && ((pages==0)==(frames==0)));
    if (maxStaticPixels)
        require(!pages && std::uint64_t(image->width)*image->height<=maxStaticPixels);
    image->stride=image->width*4;
    for (unsigned index=0;index<frames;++index) {
        AtlasFrame frame;
        frame.page=get<unsigned>(in); frame.x=get<unsigned>(in); frame.y=get<unsigned>(in); frame.delayMs=get<unsigned>(in);
        require(frame.page<pages && frame.delayMs<=655350);
        image->frames.push_back(frame);
        image->durationMs+=frame.delayMs; image->frameEndsMs.push_back(image->durationMs);
    }
    std::vector<std::pair<unsigned,unsigned>> pageSizes;
    for (unsigned index=0;index<pages;++index) {
        const auto width=get<unsigned>(in),height=get<unsigned>(in);
        pageSizes.emplace_back(width,height);
    }
    requireImageHeaderDigest(in);
    if (!pages) {
        const auto encodedLimit=maxStaticPixels?
            std::min(maximumImageSourceBytes,std::min(maxStaticPixels,maxPixels/4)*4+1024*1024):maximumImageSourceBytes;
        const auto encoded=readBlock(in,encodedLimit,stop);
        require(digest(encoded)==sourceKey);
        auto decoded=decodeStaticImageBytes(encoded,stop,intent,sourceKey);
        require(decoded->atlas.empty() && decoded->originalWidth()==image->width && decoded->originalHeight()==image->height);
        image->sourceWidth=image->width;image->sourceHeight=image->height;
        image->width=decoded->width;image->height=decoded->height;image->stride=decoded->stride;
        image->pixels=std::move(decoded->pixels);
        image->displayFallback=std::move(decoded->displayFallback);
    }
    std::uint64_t total{};
    for (unsigned index=0;index<pages;++index) {
        AtlasPage page;
        page.width=pageSizes[index].first;
        page.height=pageSizes[index].second;
        const auto bytes=std::uint64_t(page.width)*page.height*4;
        total+=bytes;
        require(page.width>0 && page.height>0 && page.width<=16384 && page.height<=16384 && total<=maxPixels);
        page.stride=page.width*4;
        page.pixels=readBlock(in,bytes,stop); require(page.pixels.size()==bytes);
        image->atlas.push_back(std::move(page));
    }
    require(in.peek()==std::char_traits<char>::eof());
    for (const auto& frame:image->frames) {
        const auto& page=image->atlas[frame.page];
        require(frame.x<=page.width && image->width<=page.width-frame.x && frame.y<=page.height && image->height<=page.height-frame.y);
    }
    image->storagePath=path.wstring(); image->originalName=std::move(name); image->storageLease=held;
    image->sourceKey=std::move(sourceKey);
    return image;
}

std::shared_ptr<const DecodedImage> writeImageAsset(const std::filesystem::path& path,
    const std::filesystem::path& source,const std::string& key,
    std::shared_ptr<DecodedImage> image,std::stop_token stop,ImageDecodeIntent intent) {
    checkStop(stop);
    const auto sourceSize=std::filesystem::file_size(profile_detail::ioPath(source));
    require(sourceSize>0 && sourceSize<=maximumImageSourceBytes);
    std::vector<std::uint8_t> encoded;
    if (image->atlas.empty()) {
        encoded.resize(static_cast<std::size_t>(sourceSize));
        std::ifstream input(profile_detail::ioPath(source),std::ios::binary);
        require(static_cast<bool>(input.read(reinterpret_cast<char*>(encoded.data()),encoded.size())));
        require(digest(encoded)==key);
    }
    std::filesystem::create_directories(profile_detail::ioPath(path.parent_path()));
    static std::atomic<unsigned> sequence{};
    const auto temporary=path.parent_path()/(L".pending-image-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++sequence));
    struct Cleanup { std::filesystem::path path; ~Cleanup() { try { if (!path.empty()) DeleteFileW(profile_detail::ioPath(path).c_str()); } catch (...) {} } } cleanup{temporary};
    {
        std::ofstream out(profile_detail::ioPath(temporary),std::ios::binary|std::ios::trunc);
        out.write(magic,8);
        std::ostringstream metadata(std::ios::binary);
        metadata.write(key.data(),key.size());
        const auto name=source.filename().wstring(); require(!name.empty() && name.size()<=255);
        put(metadata,static_cast<unsigned>(name.size())); metadata.write(reinterpret_cast<const char*>(name.data()),name.size()*sizeof(wchar_t));
        put(metadata,image->originalWidth());put(metadata,image->originalHeight());put(metadata,image->loopCount);
        put(metadata,static_cast<unsigned>(image->atlas.size())); put(metadata,static_cast<unsigned>(image->frames.size()));
        for (const auto& frame:image->frames) { put(metadata,frame.page); put(metadata,frame.x); put(metadata,frame.y); put(metadata,frame.delayMs); }
        for (const auto& page:image->atlas) { put(metadata,page.width); put(metadata,page.height); }
        const auto header=metadata.str();
        const auto headerHash=digest({reinterpret_cast<const std::uint8_t*>(header.data()),header.size()});
        out.write(header.data(),header.size()); out.write(headerHash.data(),headerHash.size());
        if (!encoded.empty()) writeBlock(out,encoded,stop);
        for (const auto& page:image->atlas) {
            writeBlock(out,page.pixels,stop,true);
        }
        out.flush(); if (!out) throw E_FAIL;
    }
    checkStop(stop);
    const auto durable=CreateFileW(profile_detail::ioPath(temporary).c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (durable==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    const auto flushed=FlushFileBuffers(durable);
    const auto flushError=GetLastError();
    CloseHandle(durable);
    if (!flushed) throw HRESULT_FROM_WIN32(flushError);
    if (!MoveFileExW(profile_detail::ioPath(temporary).c_str(),profile_detail::ioPath(path).c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        const auto error=GetLastError();
        if (error==ERROR_SHARING_VIOLATION && std::filesystem::exists(profile_detail::ioPath(path)))
            return readImageAsset(path,stop,0,intent);
        throw HRESULT_FROM_WIN32(error);
    }
    cleanup.path.clear();
    // Reuse the prepared pixels on first import. The stored static payload
    // is the encoded original and its header always describes that original.
    image->storagePath=path.wstring(); image->originalName=source.filename().wstring(); image->storageLease=lease(path);
    image->sourceKey=key;
    return image;
}

std::shared_ptr<void> leaseImageAsset(const std::filesystem::path& path) { return lease(path); }
void collectImageAssets(const std::filesystem::path& root,std::span<const std::wstring> pinnedPaths) {
    if (root.empty()) return;
    const auto writerMutex=profileMutex(root.parent_path()); std::lock_guard writerLock(*writerMutex);
    std::vector<std::wstring> durableRoots(pinnedPaths.begin(),pinnedPaths.end());
    if (!appendProfileResources(root.parent_path(),durableRoots)) return;
    std::error_code rootError;
    const auto canonicalRoot=std::filesystem::weakly_canonical(profile_detail::ioPath(root),rootError);
    if (rootError) return;
    // Resource owners can publish many pins with the same parent. Resolve each
    // raw parent once while this collection holds the profile lock.
    std::map<std::filesystem::path,bool> ownedParents;
    std::set<std::wstring> pinned;
    for (const std::filesystem::path path:durableRoots) {
        if (_wcsicmp(path.extension().c_str(),L".whasset")) continue;
        const auto key=unhex(path.stem().wstring());
        if (!key) continue;
        const auto parent=path.parent_path();
        auto owned=ownedParents.find(parent);
        if (owned==ownedParents.end()) {
            std::error_code error;
            const auto canonical=std::filesystem::weakly_canonical(profile_detail::ioPath(parent),error);
            if (error) continue;
            owned=ownedParents.emplace(parent,_wcsicmp(canonical.c_str(),canonicalRoot.c_str())==0).first;
        }
        if (owned->second) pinned.insert(imageAssetPath(root,*key).filename().wstring());
    }
    std::error_code error;
    for (std::filesystem::directory_iterator iterator(profile_detail::ioPath(root),error),end; !error && iterator!=end; iterator.increment(error)) {
        const auto path=profile_detail::normalized(iterator->path());
        if (!iterator->is_regular_file(error) || error) continue;
        const auto key=managedImageKey(root,path);
        if (!key || pinned.contains(imageAssetPath(root,*key).filename().wstring())) continue;
        std::ifstream in(profile_detail::ioPath(path),std::ios::binary);
        std::string stored(32,'\0');
        if (!readImageAssetSignature(in) || !in.read(stored.data(),32) || stored!=*key) continue;
        in.close();
        // This collector visits ordinary profile images, whose live read
        // leases prevent deletion while an object, result, or renderer uses them.
        DeleteFileW(profile_detail::ioPath(path).c_str());
    }
}
} // namespace hud
