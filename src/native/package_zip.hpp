#pragma once

// The preset format deliberately uses ZIP STORE: its .whasset payloads already
// contain lossless compression. No executable code or shell command is needed
// to create or restore a portable preset.
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace hud::library_detail {
inline void zipRequire(bool value) { if (!value) throw E_INVALIDARG; }
inline std::uint32_t crcUpdate(std::uint32_t crc, const char* data, std::size_t size) {
    static const auto table=[] {
        std::array<std::uint32_t,256> result{};
        for (std::uint32_t i=0;i<256;++i) {
            auto value=i;
            for (unsigned j=0;j<8;++j) value=(value>>1)^((value&1)?0xedb88320u:0u);
            result[i]=value;
        }
        return result;
    }();
    for (std::size_t i=0;i<size;++i) crc=(crc>>8)^table[(crc^static_cast<unsigned char>(data[i]))&255];
    return crc;
}
inline bool safePackageName(const std::string& name) {
    if (name.empty() || name.size()>4096 || name.front()=='/' || name.front()=='\\' ||
        name.find(':')!=name.npos || name.find('\\')!=name.npos || name.find('\0')!=name.npos) return false;
    std::size_t start{};
    while (start<name.size()) {
        const auto end=name.find('/',start);
        const auto part=name.substr(start,end==name.npos?name.size()-start:end-start);
        if (part.empty() || part=="." || part==".." || part.back()=='.' || part.back()==' ') return false;
        if (end==name.npos) break;
        start=end+1;
    }
    return name.back()!='/';
}
inline void zip16(std::ostream& out,std::uint16_t value) {
    const char bytes[]{char(value),char(value>>8)}; out.write(bytes,2);
}
inline void zip32(std::ostream& out,std::uint32_t value) {
    const char bytes[]{char(value),char(value>>8),char(value>>16),char(value>>24)}; out.write(bytes,4);
}
inline std::uint16_t zipRead16(std::istream& in) {
    unsigned char b[2]{}; if (!in.read(reinterpret_cast<char*>(b),2)) throw E_FAIL;
    return std::uint16_t(b[0]|(std::uint16_t(b[1])<<8));
}
inline std::uint32_t zipRead32(std::istream& in) {
    const auto a=zipRead16(in),b=zipRead16(in); return std::uint32_t(a)|(std::uint32_t(b)<<16);
}
struct ZipEntry {
    std::string name;
    std::uint32_t crc{},size{},offset{};
};
class ZipWriter {
public:
    explicit ZipWriter(const std::filesystem::path& path):out_(path,std::ios::binary|std::ios::trunc) {
        if (!out_) throw E_FAIL;
    }
    void addFile(const std::string& name,const std::filesystem::path& path) {
        zipRequire(safePackageName(name));
        const auto size=std::filesystem::file_size(path);
        zipRequire(size<=0xffffffffu && entries_.size()<65535);
        std::ifstream source(path,std::ios::binary); if (!source) throw E_FAIL;
        std::array<char,65536> buffer{};
        std::uint32_t crc=0xffffffffu;
        while (source) { source.read(buffer.data(),buffer.size()); crc=crcUpdate(crc,buffer.data(),static_cast<std::size_t>(source.gcount())); }
        if (!source.eof()) throw E_FAIL;
        source.clear(); source.seekg(0);
        const auto position=out_.tellp(); zipRequire(position>=0 && std::uint64_t(position)<=0xffffffffu);
        ZipEntry entry{name,crc^0xffffffffu,static_cast<std::uint32_t>(size),static_cast<std::uint32_t>(position)};
        zip32(out_,0x04034b50); zip16(out_,20); zip16(out_,0x0800); zip16(out_,0);
        zip16(out_,0); zip16(out_,0); zip32(out_,entry.crc); zip32(out_,entry.size); zip32(out_,entry.size);
        zip16(out_,static_cast<std::uint16_t>(name.size())); zip16(out_,0); out_.write(name.data(),name.size());
        while (source) { source.read(buffer.data(),buffer.size()); out_.write(buffer.data(),source.gcount()); }
        if (!source.eof() || !out_) throw E_FAIL;
        entries_.push_back(std::move(entry));
    }
    void finish() {
        const auto begin=out_.tellp(); zipRequire(begin>=0 && std::uint64_t(begin)<=0xffffffffu);
        for (const auto& entry:entries_) {
            zip32(out_,0x02014b50); zip16(out_,20); zip16(out_,20); zip16(out_,0x0800); zip16(out_,0);
            zip16(out_,0); zip16(out_,0); zip32(out_,entry.crc); zip32(out_,entry.size); zip32(out_,entry.size);
            zip16(out_,static_cast<std::uint16_t>(entry.name.size())); zip16(out_,0); zip16(out_,0);
            zip16(out_,0); zip16(out_,0); zip32(out_,0); zip32(out_,entry.offset);
            out_.write(entry.name.data(),entry.name.size());
        }
        const auto end=out_.tellp(); zipRequire(end>=begin && std::uint64_t(end)<=0xffffffffu);
        zip32(out_,0x06054b50); zip16(out_,0); zip16(out_,0);
        zip16(out_,static_cast<std::uint16_t>(entries_.size())); zip16(out_,static_cast<std::uint16_t>(entries_.size()));
        zip32(out_,static_cast<std::uint32_t>(end-begin)); zip32(out_,static_cast<std::uint32_t>(begin)); zip16(out_,0);
        out_.flush(); if (!out_) throw E_FAIL; out_.close();
    }
private:
    std::ofstream out_;
    std::vector<ZipEntry> entries_;
};
class ZipReader {
public:
    explicit ZipReader(const std::filesystem::path& path):path_(path),in_(path,std::ios::binary) {
        if (!in_) throw E_FAIL;
        const auto size=std::filesystem::file_size(path);
        zipRequire(size>=22 && size<=0xffffffffu);
        const auto tailSize=static_cast<std::size_t>(std::min<std::uintmax_t>(size,65557));
        std::vector<unsigned char> tail(tailSize);
        in_.seekg(static_cast<std::streamoff>(size-tailSize));
        if (!in_.read(reinterpret_cast<char*>(tail.data()),tail.size())) throw E_FAIL;
        std::size_t end=tail.size()-22;
        for (;;) {
            if (tail[end]==0x50 && tail[end+1]==0x4b && tail[end+2]==0x05 && tail[end+3]==0x06 &&
                end+22+std::size_t(tail[end+20]|(tail[end+21]<<8))==tail.size()) break;
            if (!end) throw E_INVALIDARG; --end;
        }
        in_.clear(); in_.seekg(static_cast<std::streamoff>(size-tailSize+end+4));
        zipRequire(zipRead16(in_)==0 && zipRead16(in_)==0);
        const auto count=zipRead16(in_); zipRequire(zipRead16(in_)==count);
        const auto centralSize=zipRead32(in_),centralOffset=zipRead32(in_);
        zipRequire(std::uint64_t(centralOffset)+centralSize<=size-tailSize+end);
        in_.seekg(centralOffset);
        std::uint64_t total{};
        for (unsigned i=0;i<count;++i) {
            zipRequire(zipRead32(in_)==0x02014b50); zipRead16(in_); zipRead16(in_);
            const auto flags=zipRead16(in_),method=zipRead16(in_); zipRead16(in_); zipRead16(in_);
            ZipEntry entry; entry.crc=zipRead32(in_);
            const auto compressed=zipRead32(in_); entry.size=zipRead32(in_);
            const auto nameSize=zipRead16(in_),extraSize=zipRead16(in_),commentSize=zipRead16(in_);
            const auto disk=zipRead16(in_); zipRead16(in_); zipRead32(in_); entry.offset=zipRead32(in_);
            zipRequire(!(flags&1) && method==0 && compressed==entry.size && disk==0 && nameSize && nameSize<=4096);
            entry.name.resize(nameSize); if (!in_.read(entry.name.data(),nameSize)) throw E_FAIL;
            zipRequire(safePackageName(entry.name) && std::uint64_t(entry.offset)+30+nameSize+entry.size<=centralOffset);
            zipRequire(entries_.emplace(entry.name,entry).second);
            in_.seekg(std::streamoff(extraSize)+commentSize,std::ios::cur);
            total+=entry.size; zipRequire(total<=0xffffffffu);
        }
        zipRequire(in_ && std::uint64_t(in_.tellg())==std::uint64_t(centralOffset)+centralSize);
    }
    bool contains(const std::string& name) const { return entries_.contains(name); }
    const std::map<std::string,ZipEntry>& entries() const { return entries_; }
    std::string read(const std::string& name,std::size_t limit=16*1024*1024) {
        const auto& entry=locate(name); zipRequire(entry.size<=limit);
        std::string value(entry.size,'\0'); seek(entry);
        if (!in_.read(value.data(),value.size())) throw E_FAIL;
        zipRequire((crcUpdate(0xffffffffu,value.data(),value.size())^0xffffffffu)==entry.crc);
        return value;
    }
    void extract(const std::string& name,const std::filesystem::path& destination) {
        const auto& entry=locate(name); seek(entry);
        std::filesystem::create_directories(destination.parent_path());
        std::ofstream out(destination,std::ios::binary|std::ios::trunc); if (!out) throw E_FAIL;
        readEntryChunks(entry,[&](const char* data,std::size_t size) {
            out.write(data,size); if (!out) throw E_FAIL;
        });
        out.flush(); if (!out) throw E_FAIL;
    }
    template<class Consumer>
    void readChunks(const std::string& name,Consumer&& consume) {
        const auto& entry=locate(name); seek(entry);
        readEntryChunks(entry,consume);
    }
private:
    template<class Consumer>
    void readEntryChunks(const ZipEntry& entry,Consumer&& consume) {
        std::array<char,65536> buffer{};
        std::uint32_t remaining=entry.size,crc=0xffffffffu;
        while (remaining) {
            const auto chunk=std::min<std::size_t>(remaining,buffer.size());
            if (!in_.read(buffer.data(),chunk)) throw E_FAIL;
            consume(buffer.data(),chunk);
            crc=crcUpdate(crc,buffer.data(),chunk); remaining-=static_cast<std::uint32_t>(chunk);
        }
        zipRequire((crc^0xffffffffu)==entry.crc);
    }
    const ZipEntry& locate(const std::string& name) const {
        const auto found=entries_.find(name); if (found==entries_.end()) throw E_INVALIDARG; return found->second;
    }
    void seek(const ZipEntry& entry) {
        in_.clear(); in_.seekg(entry.offset); zipRequire(zipRead32(in_)==0x04034b50);
        zipRead16(in_); const auto flags=zipRead16(in_),method=zipRead16(in_);
        zipRead16(in_); zipRead16(in_); const auto crc=zipRead32(in_);
        const auto compressed=zipRead32(in_),size=zipRead32(in_);
        const auto nameSize=zipRead16(in_),extraSize=zipRead16(in_);
        zipRequire(!(flags&1) && method==0 && compressed==entry.size && size==entry.size && crc==entry.crc && nameSize==entry.name.size());
        std::string name(nameSize,'\0'); if (!in_.read(name.data(),name.size())) throw E_FAIL;
        zipRequire(name==entry.name); in_.seekg(extraSize,std::ios::cur);
    }
    std::filesystem::path path_;
    std::ifstream in_;
    std::map<std::string,ZipEntry> entries_;
};
} // namespace hud::library_detail
