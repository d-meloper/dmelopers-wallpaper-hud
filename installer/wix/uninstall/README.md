# Windows removal and installed acceptance

Windows Settings and Control Panel use the per-user Burn registration. The
installed removal shortcut opens `WallpaperHUDUninstall.exe`, which checks the
current user's installed MSI, Burn family, registered cache, and recorded engine
digest before forwarding the fixed `/uninstall` action. The launcher runs under
the current token and releases its executable before MSI removal.

The Burn application calls `RememberInstalledUninstaller` after the installed
bundle is registered. WiX caches the engine and its UX container separately from
the attached MSI. The helper verifies the cache against the source bundle's
engine bytes and WiX 7 signature fixups, then records the cache digest for the
shortcut. The Windows removal entry remains available if this record is missing.
The updater can start the bundle through an extended DOS drive path. The BA
converts that input to a canonical drive path before verifying the source and
passes the same path to the removal receipt verifier. File APIs still use the
extended path so the source can be opened from long Unicode paths.
See [WiX 7 cache implementation](https://github.com/wixtoolset/wix/blob/v7.0.0/src/burn/engine/cache.cpp).

The default removal preserves the profile. The interactive data deletion choice
applies to the current install channel and current user only. Before applying
removal, the BA acquires the installation gate and records the actual MSI
identity. Only confirmed removal can proceed to cleanup. Reparse points, unknown
ownership and open handles prevent unsafe removal. The native profile resolver
provides the durable root and the cache, log and WebView trees. The separate
installation gate remains available. A failed MSI transaction leaves the
profile intact. A subsequent cleanup failure has a separate outcome because the
program may already have been removed.

After confirmed removal, the BA checks the single startup shortcut name derived
from this user's active install channel. The shortcut is removed only when its
raw target, working directory and arguments match the installed program.

## Prepare isolated acceptance

Run the verifier with the candidate and reviewed extraction-tool inputs. The
scratch and report parent directories must already exist.

```powershell
& $hudPython -I -S -B .\tools\release\verify_wix_candidate.py `
  --receipt <installer-receipt.json> --core-receipt <core-receipt.json> `
  --wix <reviewed-wix.exe> --extractor <reviewed-7z.exe> --tool-lock <tool-lock.json> `
  --dotnet <reviewed-dotnet.exe> --dotnet-runtime-version <reviewed-wix-runtime> `
  --scratch-base <isolated-scratch> --report <new-report.json> --plan-acceptance
```

The verifier extracts the exact Burn, MSI and CAB afresh and inspects the
executable and both import tables for every allowed PE. It uses the producer's
schema 2 tool lock and records the exact inputs checked before and after each
extraction. A signed or rebuilt
installer has a different identity and needs evidence bound to its final bytes.
`--plan-acceptance` records scenarios as planned. The installer, application
and virtual machine are never started by this command.

Use separately approved fixtures and snapshots for an app-free install,
an upgrade from a supported public build with saved state, and genuine missing
or old WebView2. Use an actual standard user with a Hangul and non-BMP emoji
path. Exercise opt-in cleanup first with the isolated test channel. Compare the
recorded candidate and installed file hashes, the current SID's Windows and MSI
registration, and saved profile values before and after restart or reinstall.
Keep independent sentinel data for other users, Studio and the other channel.
