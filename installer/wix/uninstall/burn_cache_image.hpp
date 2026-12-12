#pragma once

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <span>

namespace hud::setup {

// WiX 7 caches the engine and UX container, omitting attached packages. These
// are the v7.0.0 .wixburn and PE fields used by Burn's CopyEngineWithSignatureFixup.
inline bool MatchesBurnCache(std::span<const std::byte> source,
    std::span<const std::byte> cache, const GUID& bundle) {
    const auto contains = [&](size_t offset, size_t bytes) {
        return offset <= source.size() && bytes <= source.size() - offset;
    };
    const auto read = [&]<class T>(size_t offset, T& result) {
        if (!contains(offset, sizeof(T))) return false;
        std::memcpy(&result, source.data() + offset, sizeof(T));
        return true;
    };
    WORD dos{};
    DWORD peOffset{};
    IMAGE_NT_HEADERS64 pe{};
    if (!read(0, dos) || dos != IMAGE_DOS_SIGNATURE ||
        !read(offsetof(IMAGE_DOS_HEADER, e_lfanew), peOffset) ||
        peOffset < sizeof(IMAGE_DOS_HEADER) || !read(peOffset, pe) ||
        pe.Signature != IMAGE_NT_SIGNATURE || pe.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        pe.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        pe.FileHeader.SizeOfOptionalHeader != sizeof(IMAGE_OPTIONAL_HEADER64) ||
        pe.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_SECURITY ||
        !pe.FileHeader.NumberOfSections || pe.FileHeader.NumberOfSections > 96) return false;

    size_t burnOffset = 0;
    DWORD burnRawBytes = 0;
    const size_t table = peOffset + sizeof(IMAGE_NT_HEADERS64);
    for (unsigned index = 0; index < pe.FileHeader.NumberOfSections; ++index) {
        IMAGE_SECTION_HEADER entry{};
        if (!read(table + index * sizeof(entry), entry)) return false;
        if (std::memcmp(entry.Name, ".wixburn", sizeof(entry.Name)) != 0) continue;
        if (burnOffset || entry.PointerToRawData < pe.OptionalHeader.SizeOfHeaders ||
            !contains(entry.PointerToRawData, entry.SizeOfRawData)) return false;
        burnOffset = entry.PointerToRawData;
        burnRawBytes = entry.SizeOfRawData;
    }
    struct BurnHeader {
        DWORD magic;
        DWORD version;
        GUID id;
        DWORD stubBytes;
        DWORD engineChecksum;
        IMAGE_DATA_DIRECTORY engineCertificate;
        DWORD containerType;
        DWORD containerCount;
        DWORD uxBytes;
    } metadata{};
    static_assert(sizeof(BurnHeader) == 52);
    if (!burnOffset || burnRawBytes < sizeof(metadata) ||
        !read(burnOffset, metadata) || metadata.magic != 0x00f14300 ||
        metadata.version != 2 || !InlineIsEqualGUID(bundle, metadata.id) ||
        metadata.containerType != 1 || !metadata.containerCount ||
        metadata.containerCount > (burnRawBytes - offsetof(BurnHeader, uxBytes)) / sizeof(DWORD) ||
        metadata.stubBytes < burnOffset + burnRawBytes || !metadata.uxBytes ||
        !contains(metadata.stubBytes, metadata.uxBytes)) return false;

    const auto uxEnd = static_cast<size_t>(metadata.stubBytes) + metadata.uxBytes;
    const auto outerCertificate = pe.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
    const auto certificate = metadata.engineCertificate.VirtualAddress ?
        metadata.engineCertificate : outerCertificate;
    if (certificate.VirtualAddress &&
        (certificate.VirtualAddress < uxEnd || !certificate.Size ||
         !contains(certificate.VirtualAddress, certificate.Size))) return false;
    const auto engineBytes = certificate.VirtualAddress ?
        static_cast<size_t>(certificate.VirtualAddress) + certificate.Size : uxEnd;
    if (engineBytes != cache.size()) return false;
    if (!metadata.engineCertificate.VirtualAddress)
        return std::memcmp(source.data(), cache.data(), engineBytes) == 0;

    struct Fixup {
        size_t offset;
        std::span<const std::byte> data;
    };
    const std::array<DWORD, 3> zeros{};
    const std::array<Fixup, 3> fixups{{
        {peOffset + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + offsetof(IMAGE_OPTIONAL_HEADER64, CheckSum),
            std::as_bytes(std::span(&metadata.engineChecksum, 1))},
        {peOffset + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory) +
            IMAGE_DIRECTORY_ENTRY_SECURITY * sizeof(IMAGE_DATA_DIRECTORY),
            std::as_bytes(std::span(&metadata.engineCertificate, 1))},
        {burnOffset + offsetof(BurnHeader, engineChecksum), std::as_bytes(std::span(zeros))},
    }};
    size_t checked = 0;
    for (const auto& fixup : fixups) {
        if (fixup.offset < checked || fixup.offset > engineBytes ||
            fixup.data.size() > engineBytes - fixup.offset ||
            std::memcmp(source.data() + checked, cache.data() + checked, fixup.offset - checked) != 0 ||
            std::memcmp(fixup.data.data(), cache.data() + fixup.offset, fixup.data.size()) != 0)
            return false;
        checked = fixup.offset + fixup.data.size();
    }
    return std::memcmp(source.data() + checked, cache.data() + checked, engineBytes - checked) == 0;
}

} // namespace hud::setup
