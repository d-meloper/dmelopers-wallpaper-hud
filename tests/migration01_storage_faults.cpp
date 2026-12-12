// Test-only Win32 I/O adapter around the unchanged header implementation.
// A separate namespace prevents ODR mixing with production inline definitions.
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <string>
#include "third_party/nlohmann/json.hpp"
namespace {
const auto nativeCreateFile=&::CreateFileW;
std::filesystem::path faultRoot;
bool failNextFinalMarker{};
unsigned injectedFailures{};
}
HANDLE WINAPI migration01CreateFileW(LPCWSTR name,DWORD access,DWORD share,LPSECURITY_ATTRIBUTES security,DWORD creation,DWORD attributes,HANDLE templateFile) {
    if (failNextFinalMarker && std::filesystem::path(name).filename()==L"journal.json.pending") {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW((faultRoot/L"a").c_str(),GetFileExInfoStandard,&data) && data.nFileSizeHigh==0 && data.nFileSizeLow==7) {
            failNextFinalMarker=false; ++injectedFailures; SetLastError(ERROR_DISK_FULL); return INVALID_HANDLE_VALUE;
        }
    }
    return nativeCreateFile(name,access,share,security,creation,attributes,templateFile);
}
#define hud migration01StorageFault
#define CreateFileW migration01CreateFileW
#include "native/profile_transaction.hpp"
#undef CreateFileW
#undef hud

bool migration01TransientFinalMarkerFailure(const std::filesystem::path& root,nlohmann::json& details) {
    namespace fault=migration01StorageFault;
    const auto write=[](const std::filesystem::path& path,const std::string& value) { std::filesystem::create_directories(path.parent_path()); std::ofstream output(path,std::ios::binary); output<<value; if (!output) throw E_FAIL; };
    const auto read=[](const std::filesystem::path& path) { std::ifstream input(path,std::ios::binary); return std::string(std::istreambuf_iterator<char>(input),{}); };
    std::filesystem::create_directories(root); write(root/L"a","before-a"); write(root/L"b","before-b");
    faultRoot=root; injectedFailures=0; HRESULT returned=S_OK;
    {
        fault::ProfileTransaction transaction(root,"transient-final-marker-failure");
        write(fault::profileWritePath(root/L"a"),"after-a"); write(fault::profileWritePath(root/L"b"),"after-b"); transaction.prepare();
        failNextFinalMarker=true;
        try { transaction.commit(); } catch (HRESULT hr) { returned=hr; } catch (...) { returned=E_FAIL; }
        failNextFinalMarker=false;
    }
    const auto recovered=fault::recoverProfile(root);
    details={{"injectedFailures",injectedFailures},{"hresult",static_cast<std::int32_t>(returned)},
        {"a",read(root/L"a")},{"b",read(root/L"b")},{"recoveryReadOnly",recovered.readOnly}};
    return injectedFailures==1 && FAILED(returned) && read(root/L"a")=="before-a" && read(root/L"b")=="before-b" && !recovered.readOnly;
}
