#include "runtime_lock.hpp"
#include "profile_transaction.hpp"

namespace hud {
RuntimeLock::RuntimeLock(const std::filesystem::path& root) {
    std::filesystem::create_directories(profile_detail::ioPath(root));
    const auto pending=profile_detail::ioPath(root/L"asset-script-migration.pending.json");
    file_=CreateFileW(profile_detail::ioPath(root/L"runtime.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file_==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    // Prepare writes its marker while holding this same exclusive lock. Check
    // after acquisition so a completed Prepare cannot slip between the check
    // and admission. A throwing constructor must release its acquired handle.
    if (GetFileAttributesW(pending.c_str())!=INVALID_FILE_ATTRIBUTES) {
        CloseHandle(file_);file_=INVALID_HANDLE_VALUE;
        throw HRESULT_FROM_WIN32(ERROR_RECOVERY_FAILURE);
    }
}
RuntimeLock::~RuntimeLock() { if (file_!=INVALID_HANDLE_VALUE) CloseHandle(file_); }
}
