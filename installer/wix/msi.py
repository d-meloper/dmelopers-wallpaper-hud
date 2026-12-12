"""Read Windows Installer tables without running or editing the package."""

from contextlib import contextmanager
import ctypes as c
from ctypes import wintypes as w
import re

def inspect_msi(path, version, identity, files, product_code, component_codes):
    load_from_system32 = 0x00000800  # LOAD_LIBRARY_SEARCH_SYSTEM32
    msi = c.WinDLL("msi.dll", use_last_error=True, winmode=load_from_system32)
    handle = w.UINT

    def bind(name, *args):
        function = getattr(msi, name)
        function.argtypes = args
        function.restype = w.UINT
        return function

    pointer = c.POINTER(handle)
    open_database = bind("MsiOpenDatabaseW", w.LPCWSTR, w.LPCWSTR, pointer)
    open_summary = bind("MsiGetSummaryInformationW", handle, w.LPCWSTR, w.UINT, pointer)
    summary_property = bind("MsiSummaryInfoGetPropertyW", handle, w.UINT, pointer, c.POINTER(w.INT),
                            c.POINTER(w.FILETIME), w.LPWSTR, c.POINTER(w.DWORD))
    open_view = bind("MsiDatabaseOpenViewW", handle, w.LPCWSTR, pointer)
    execute_view = bind("MsiViewExecute", handle, handle)
    get_columns = bind("MsiViewGetColumnInfo", handle, w.INT, pointer)
    field_count = bind("MsiRecordGetFieldCount", handle)
    read_field = bind("MsiRecordGetStringW", handle, w.UINT, w.LPWSTR, c.POINTER(w.DWORD))
    fetch = bind("MsiViewFetch", handle, pointer)
    close = bind("MsiCloseHandle", handle)

    def checked(result):
        if result != 0:
            raise OSError(f"Read-only MSI query failed: {result}")

    @contextmanager
    def query_handle(function, *args):
        value = handle()
        checked(function(*args, c.byref(value)))
        try:
            yield value
        finally:
            close(value)

    def string(function, *args):
        count = w.DWORD(0)
        code = function(*args, None, c.byref(count))
        if code != 234:
            checked(code)
        if count.value > 65536:
            raise ValueError("MSI field exceeds inspection limit")
        value = c.create_unicode_buffer(count.value + 1)
        count.value += 1
        checked(function(*args, value, c.byref(count)))
        return value.value

    def query(database, table):
        with query_handle(open_view, database, f"SELECT * FROM `{table}`") as view:
            checked(execute_view(view, 0))
            with query_handle(get_columns, view, 0) as column_record:
                columns = [string(read_field, column_record, index) for index in range(1, field_count(column_record) + 1)]
            rows = []
            while True:
                record = handle()
                code = fetch(view, c.byref(record))
                if code == 259:
                    return rows
                checked(code)
                try:
                    rows.append({name: string(read_field, record, index) for index, name in enumerate(columns, 1)})
                    if len(rows) > 10000:
                        raise ValueError(f"MSI table exceeds inspection limit: {table}")
                finally:
                    close(record)

    with query_handle(open_database, str(path), None) as database:
        names = {item["Name"] for item in query(database, "_Tables")}
        tables = {table: query(database, table) if table in names else [] for table in (
            "Property", "File", "Component", "Directory", "Media", "Registry", "Shortcut", "Upgrade", "CustomAction",
            "ServiceInstall", "ServiceControl", "MsiEmbeddedUI", "EmbeddedChainer", "RemoveFile", "InstallExecuteSequence")}
        with query_handle(open_summary, database, None, 0) as summary:
            field_type = handle()
            number = w.INT()
            date = w.FILETIME()
            args = (c.byref(field_type), c.byref(number), c.byref(date))
            package = string(summary_property, summary, 9, *args)
            if field_type.value != 30 or not re.fullmatch(r"\{[0-9A-F]{8}(?:-[0-9A-F]{4}){3}-[0-9A-F]{12}\}", package):
                raise ValueError("Invalid MSI PackageCode")
            template = string(summary_property, summary, 7, *args)
            if template.split(";")[0].lower() != "x64":
                raise ValueError("MSI architecture summary is not x64")

    verify_tables(tables, version, identity, files, product_code, component_codes)
    return package, tables


def verify_tables(tables, version, identity, files, product_code, component_codes):
    properties = {row["Property"]: row["Value"] for row in tables["Property"]}
    expected = {"ProductCode": product_code, "UpgradeCode": identity["msi"], "ProductVersion": version,
                "ProductName": identity["display"], "Manufacturer": "DMeloper", "ARPSYSTEMCOMPONENT": "1",
                "MSIRESTARTMANAGERCONTROL": "Disable", "REBOOT": "ReallySuppress",
                "HUDDESKTOP": "0", "HUDSTARTMENU": "1"}
    if any(properties.get(name) != value for name, value in expected.items()) or properties.get("ALLUSERS"):
        raise ValueError("MSI product or per-user identity differs")
    for name in ("ServiceInstall", "ServiceControl", "MsiEmbeddedUI", "EmbeddedChainer"):
        if tables[name]:
            raise ValueError(f"Unexpected MSI table: {name}")
    actions = {(row["Action"], row["Type"], row["Source"], row["Target"]) for row in tables["CustomAction"]}
    if actions != {("SetHudArpInstallLocation", "51", "ARPINSTALLLOCATION", "[INSTALLFOLDER]")}:
        raise ValueError("Unexpected MSI custom action")
    cabinet = [row["Cabinet"] for row in tables["Media"]]
    if cabinet != ["#hud.cab"]:
        raise ValueError("MSI does not have one embedded application cabinet")
    if any(row["Root"] != "1" or row["Key"] not in (identity["registry"], identity["registry"] + r"\Components")
           for row in tables["Registry"]):
        raise ValueError("MSI registry rows escape per-user setup identity")
    directories = {row["Directory"]: row for row in tables["Directory"]}
    if (directories["INSTALLFOLDER"]["Directory_Parent"] != "UserPrograms"
            or directories["UserPrograms"]["Directory_Parent"] != "LocalAppDataFolder"
            or directories["INSTALLFOLDER"]["DefaultDir"].split("|")[-1] != identity["folder"]
            or directories["HudProgramMenu"]["Directory_Parent"] != "ProgramMenuFolder"):
        raise ValueError("MSI directory scope differs")
    expected_files = {row["fileId"]: row for row in files}
    if {row["File"] for row in tables["File"]} != set(expected_files):
        raise ValueError("Unexpected MSI file table")
    components = {row["Component"]: row for row in tables["Component"]}
    registry = {row["Registry"]: row for row in tables["Registry"]}
    if any(row["Name"] == "RecommendedAssets" for row in tables["Registry"]):
        raise ValueError("MSI must not own the recommended asset choice; setup records it after installation")
    for row in tables["File"]:
        expected_file = expected_files[row["File"]]
        name = expected_file["path"]
        component = components[row["Component_"]]
        if (row["FileName"].split("|")[-1] != name or int(row["FileSize"]) != expected_file["sizeBytes"]
                or component["ComponentId"] != component_codes[name] or component["Directory_"] != "INSTALLFOLDER"
                or int(component["Attributes"]) != 260 or registry[component["KeyPath"]]["Name"] != name):
            raise ValueError(f"MSI file or component differs: {name}")
    shortcuts = {(row["Directory_"], row["Target"]) for row in tables["Shortcut"]}
    if len(tables["Shortcut"]) != 3 or shortcuts != {
        ("HudProgramMenu", "[#HudFile1]"), ("HudProgramMenu", "[#HudFile2]"), ("DesktopFolder", "[#HudFile1]")
    }:
        raise ValueError("MSI shortcuts do not point to the owned installed binaries")
    for shortcut in tables["Shortcut"]:
        component = components[shortcut["Component_"]]
        choice = "HUDDESKTOP" if shortcut["Directory_"] == "DesktopFolder" else "HUDSTARTMENU"
        if component["Condition"] != f'{choice} = "1"' or shortcut["WkDir"] != "INSTALLFOLDER":
            raise ValueError("MSI shortcut does not honor the authored user choice")
