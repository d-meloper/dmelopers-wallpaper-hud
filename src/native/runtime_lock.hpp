#pragma once
#include <windows.h>
#include <filesystem>

namespace hud {
// Both executables and command mode own this lock while touching a profile.
class RuntimeLock {
public:
    explicit RuntimeLock(const std::filesystem::path& root);
    ~RuntimeLock();
    RuntimeLock(const RuntimeLock&)=delete;
    RuntimeLock& operator=(const RuntimeLock&)=delete;
private:
    HANDLE file_{INVALID_HANDLE_VALUE};
};
}
