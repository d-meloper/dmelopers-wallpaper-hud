using System;
using System.IO;

internal static class StartupHook
{
    public static void Initialize()
    {
        const string searchKey = "NATIVE_DLL_SEARCH_DIRECTORIES";
        string shim = Environment.GetEnvironmentVariable("HUD_WIX_BRIDGE_SHIM");
        string nativeDirectories = AppContext.GetData(searchKey) as string;
        if (String.IsNullOrEmpty(shim) || !Path.IsPathFullyQualified(shim) ||
            Path.GetFileName(shim) != "wixnative.exe" || !File.Exists(shim) ||
            String.IsNullOrEmpty(nativeDirectories))
        {
            throw new InvalidOperationException("Cannot select the Wallpaper HUD WiX cabinet adapter.");
        }

        // WiX 7.0.0 consults this setting when its native executable is in the runtime directory.
        AppContext.SetData(searchKey, Path.GetDirectoryName(shim) + Path.PathSeparator + nativeDirectories);
        Environment.SetEnvironmentVariable("DOTNET_STARTUP_HOOKS", null);
        Environment.SetEnvironmentVariable("HUD_WIX_BRIDGE_SHIM", null);
    }
}
