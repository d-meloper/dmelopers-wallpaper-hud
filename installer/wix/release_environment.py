"""Environment for the Windows processes that produce and inspect the installer."""

import ctypes
from ctypes import wintypes
import os
from pathlib import Path


def _windows_path(api_name: str) -> Path:
    if os.name != "nt":
        raise ValueError("Installer tools require Windows")
    get_directory = getattr(ctypes.WinDLL("kernel32.dll", use_last_error=True), api_name)
    get_directory.argtypes = (wintypes.LPWSTR, wintypes.UINT)
    get_directory.restype = wintypes.UINT
    directory = ctypes.create_unicode_buffer(32768)
    length = get_directory(directory, len(directory))
    if not 0 < length < len(directory):
        raise ctypes.WinError(ctypes.get_last_error())
    path = Path(directory.value)
    if not path.is_absolute() or not path.drive:
        raise ValueError(f"Windows returned an invalid tool directory from {api_name}")
    return path


def windows_system_directory() -> Path:
    return _windows_path("GetSystemDirectoryW")


def windows_tool_environment(temp: Path, *, path_dirs=()) -> dict[str, str]:
    windows = _windows_path("GetSystemWindowsDirectoryW")
    search = (windows_system_directory(), *(Path(directory) for directory in path_dirs))
    if any(not directory.is_absolute() or os.pathsep in str(directory) for directory in search):
        raise ValueError("Tool search directories must be absolute paths")
    if temp != Path(".") and not temp.is_absolute():
        raise ValueError("Tool temporary directory must be absolute or the private working directory")
    return {"SystemRoot": str(windows), "WINDIR": str(windows), "SystemDrive": windows.drive,
            "PATH": os.pathsep.join(map(str, search)), "TEMP": str(temp), "TMP": str(temp)}


def dotnet_tool_environment(temp: Path) -> dict[str, str]:
    env = windows_tool_environment(temp)
    fallback = temp / "empty-dotnet-lookup"
    fallback.mkdir()
    return {**env, "DOTNET_SERVICING": str(fallback), "DOTNET_SHARED_STORE": str(fallback)}
