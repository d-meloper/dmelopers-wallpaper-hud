#include "../burn_cache_image.hpp"

#include <cstdlib>
#include <vector>

namespace {
constexpr GUID bundle{0x12345678, 0x1234, 0x1234, {0x12, 0x34, 1, 2, 3, 4, 5, 6}};
constexpr size_t peAt = 64;
constexpr size_t burnAt = 512;
constexpr size_t stubSize = 1024;
constexpr size_t uxSize = 32;
constexpr size_t certificateAt = stubSize + uxSize;
constexpr size_t certificateSize = 16;

void check(bool condition) {
    if (!condition) std::exit(1);
}

template<class T> void put(std::vector<std::byte>& bytes, size_t at, const T& value) {
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}

std::vector<std::byte> fixture() {
    std::vector<std::byte> bytes(1536, std::byte{0});
    put<WORD>(bytes, 0, IMAGE_DOS_SIGNATURE);
    put<DWORD>(bytes, offsetof(IMAGE_DOS_HEADER, e_lfanew), peAt);
    IMAGE_NT_HEADERS64 pe{};
    pe.Signature = IMAGE_NT_SIGNATURE;
    pe.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    pe.FileHeader.NumberOfSections = 1;
    pe.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    pe.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    pe.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    pe.OptionalHeader.SizeOfHeaders = burnAt;
    put(bytes, peAt, pe);
    IMAGE_SECTION_HEADER section{};
    std::memcpy(section.Name, ".wixburn", sizeof(section.Name));
    section.PointerToRawData = burnAt;
    section.SizeOfRawData = 512;
    put(bytes, peAt + sizeof(pe), section);
    put<DWORD>(bytes, burnAt, 0x00f14300);
    put<DWORD>(bytes, burnAt + 4, 2);
    put(bytes, burnAt + 8, bundle);
    put<DWORD>(bytes, burnAt + 24, stubSize);
    put<DWORD>(bytes, burnAt + 40, 1);
    put<DWORD>(bytes, burnAt + 44, 2);
    put<DWORD>(bytes, burnAt + 48, uxSize);
    put<DWORD>(bytes, burnAt + 52, 100);
    bytes[stubSize] = std::byte{17};
    return bytes;
}
}

int main() {
    using hud::setup::MatchesBurnCache;
    auto source = fixture();
    std::vector<std::byte> stripped(source.begin(), source.begin() + certificateAt);
    check(MatchesBurnCache(source, stripped, bundle));
    check(!MatchesBurnCache(source, source, bundle));
    auto damaged = stripped;
    damaged[stubSize] = std::byte{7};
    check(!MatchesBurnCache(source, damaged, bundle));
    check(!MatchesBurnCache(source, stripped, GUID{}));
    put<DWORD>(source, burnAt + 44, 4096);
    check(!MatchesBurnCache(source, stripped, bundle));

    source = fixture();
    constexpr DWORD checksum = 0x12345678;
    put<DWORD>(source, burnAt + 28, checksum);
    put<DWORD>(source, burnAt + 32, certificateAt);
    put<DWORD>(source, burnAt + 36, certificateSize);
    source[certificateAt] = std::byte{19};
    std::vector<std::byte> signedEngine(source.begin(), source.begin() + certificateAt + certificateSize);
    constexpr auto optional = peAt + offsetof(IMAGE_NT_HEADERS64, OptionalHeader);
    put<DWORD>(signedEngine, optional + offsetof(IMAGE_OPTIONAL_HEADER64, CheckSum), checksum);
    put(signedEngine, optional + offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory) +
        IMAGE_DIRECTORY_ENTRY_SECURITY * sizeof(IMAGE_DATA_DIRECTORY),
        IMAGE_DATA_DIRECTORY{certificateAt, certificateSize});
    std::memset(signedEngine.data() + burnAt + 28, 0, 12);
    check(MatchesBurnCache(source, signedEngine, bundle));
    signedEngine[certificateAt] = std::byte{0};
    check(!MatchesBurnCache(source, signedEngine, bundle));
    return 0;
}
