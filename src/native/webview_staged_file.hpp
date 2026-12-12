#pragma once

#include "profile_transaction.hpp"

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

namespace hud {

// A staged file is retained until its native consumer finishes. Transport uses
// ordered, bounded chunks so WebView2 never sends a whole file in one message.
class StagedWebViewFile {
public:
    static constexpr std::size_t maxChunkBytes=128*1024;

    StagedWebViewFile(std::filesystem::path path,std::uint64_t size,bool removeParent=false)
        :path_(std::move(path)),ioPath_(profile_detail::ioPath(path_)),
         ioParent_(removeParent?ioPath_.parent_path():std::filesystem::path{}),size_(size) {
        file_=CreateFileW(ioPath_.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_TEMPORARY,nullptr);
        if (file_==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    }
    ~StagedWebViewFile() {
        if (file_!=INVALID_HANDLE_VALUE) CloseHandle(file_);
        DeleteFileW(ioPath_.c_str());
        if (!ioParent_.empty()) RemoveDirectoryW(ioParent_.c_str());
    }
    StagedWebViewFile(const StagedWebViewFile&)=delete;
    StagedWebViewFile& operator=(const StagedWebViewFile&)=delete;

    const std::filesystem::path& path() const { return path_; }

    void append(std::uint64_t offset,std::string_view encoded) {
        if (file_==INVALID_HANDLE_VALUE || offset!=written_) throw E_INVALIDARG;
        const auto bytes=decode(encoded);
        if (bytes.size()>size_-written_) throw E_INVALIDARG;
        DWORD written{};
        if (!WriteFile(file_,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr))
            throw HRESULT_FROM_WIN32(GetLastError());
        if (written!=bytes.size()) throw HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        written_+=written;
    }

    void finish() {
        if (file_==INVALID_HANDLE_VALUE || written_!=size_) throw E_INVALIDARG;
        if (!CloseHandle(file_)) throw HRESULT_FROM_WIN32(GetLastError());
        file_=INVALID_HANDLE_VALUE;
    }

    static std::uint64_t unsignedValue(const nlohmann::json& value) {
        if (value.is_number_unsigned()) return value.get<std::uint64_t>();
        if (value.is_number_integer()) {
            const auto number=value.get<std::int64_t>();
            if (number>=0) return static_cast<std::uint64_t>(number);
        }
        throw E_INVALIDARG;
    }

private:
    static unsigned digit(char ch) {
        if (ch>='A' && ch<='Z') return ch-'A';
        if (ch>='a' && ch<='z') return ch-'a'+26;
        if (ch>='0' && ch<='9') return ch-'0'+52;
        if (ch=='+') return 62;
        if (ch=='/') return 63;
        throw E_INVALIDARG;
    }

    static std::vector<char> decode(std::string_view encoded) {
        if (encoded.empty() || encoded.size()%4 || encoded.size()>((maxChunkBytes+2)/3)*4) throw E_INVALIDARG;
        std::vector<char> bytes;
        bytes.reserve(encoded.size()/4*3);
        for (std::size_t i=0;i<encoded.size();i+=4) {
            const auto a=digit(encoded[i]),b=digit(encoded[i+1]);
            bytes.push_back(static_cast<char>((a<<2)|(b>>4)));
            const auto c=encoded[i+2],d=encoded[i+3];
            if (c=='=') {
                if (d!='=' || i+4!=encoded.size() || (b&15)) throw E_INVALIDARG;
                break;
            }
            const auto third=digit(c);
            bytes.push_back(static_cast<char>(((b&15)<<4)|(third>>2)));
            if (d=='=') {
                if (i+4!=encoded.size() || (third&3)) throw E_INVALIDARG;
                break;
            }
            bytes.push_back(static_cast<char>(((third&3)<<6)|digit(d)));
        }
        if (bytes.size()>maxChunkBytes) throw E_INVALIDARG;
        return bytes;
    }

    std::filesystem::path path_,ioPath_,ioParent_;
    std::uint64_t size_{},written_{};
    HANDLE file_{INVALID_HANDLE_VALUE};
};

} // namespace hud
