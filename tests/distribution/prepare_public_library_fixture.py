"""Create synthetic public-library test archives with Studio in an isolated profile."""

import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import runpy
import shutil
import tempfile
import zipfile


PROJECT = Path(__file__).resolve().parents[2]
TOOLS = runpy.run_path(str(PROJECT / "tools" / "build-public-asset.py"))
ASSET_ID = "edd43d5b-6ca2-4f90-90a3-7fc79dba8249"
PRESET_ID = "4edc052f-3513-4590-b4d1-04a4fde0a244"
ASSET_PACKAGE = "fixture-rectangles"
PRESET_PACKAGE = "fixture-retired-rectangle"
OLD_REVISION = 500001
NEW_REVISION = 500002
OLD_VERSION = "1.0.0"
NEW_VERSION = "1.0.1"
RETIRED_PREFAB = "fixture-retired"

require = TOOLS["require"]
read_json = TOOLS["read_json"]
write_json = TOOLS["write_json"]
ordinary = TOOLS["ordinary"]
file_digest = TOOLS["file_digest"]
studio_command = TOOLS["studio_command"]


def canonical_digest(value):
    raw = json.dumps(value, ensure_ascii=False, allow_nan=False, separators=(",", ":"), sort_keys=True)
    return TOOLS["sha256"](raw.encode("utf-8"))


def object_source(object_id, updated):
    name = "Retired rectangle" if object_id == 2 else "Updated rectangle" if updated else "Original rectangle"
    return {"id": object_id, "name": name, "inputPolicyVersion": 1,
            "transform": {"dragAllowed": False, "dragEnabled": True, "dragSnapAlways": False, "hoverEnabled": True,
                          "leftClickAllowed": False, "resizePivotX": 1, "resizePivotY": 1, "rightClickAllowed": False,
                          "updateMs": -1},
            "components": {"basic": {"rectangle": {"color": 0x2255aa if updated else 0x336699,
                                                     "fillViewport": False, "opacity": 1.0},
                                     "editExposure": {}}, "custom": {}}}


def source_asset(directory, updated):
    (directory / "scripts").mkdir(parents=True)
    ids = [1] if updated else [1, 2]
    placement = {"active": True, "behindDesktopIcons": False, "height": 36.0, "loadOrder": 0, "position": 0,
                 "rotation": 0.0, "scale": 1.0, "sizeExplicit": True, "sortingLayer": 0, "width": 56.0 if updated else 48.0,
                 "x": 0.0, "y": 0.0}
    elements = {str(object_id): {**placement, "x": (object_id - 1) * 72.0, "loadOrder": object_id - 1} for object_id in ids}
    definitions = [{"objectId": 1, "prefabId": "fixture-kept"}]
    if not updated:
        definitions.append({"objectId": 2, "prefabId": RETIRED_PREFAB})
    script = {"format": "WallpaperHUD.AssetScript", "version": 4, "id": "main",
              "objects": [object_source(object_id, updated) for object_id in ids], "links": [], "userControls": [],
              "editMode": {"version": 1, "emptyMenu": [], "objectMenu": [], "anchors": [], "prefabs": [],
                           "publicObjects": definitions}}
    write_json(directory / "scripts" / "main.ascrt", script)
    logical = {"scripts": [{"id": "main", "order": 0, "path": "scripts/main.ascrt", "sha256": canonical_digest(script)}],
               "layouts": [{"id": "default", "name": "Default", "elements": elements}],
               "resources": [], "runtime": {"engine": "wallpaper-hud", "version": 1}, "nextStableId": 3, "objectOrder": ids}
    manifest = {**logical, "format": "WallpaperHUD.Asset", "version": 12, "assetId": ASSET_ID, "revision": 40,
                "devRevision": "r1.dev.40", "scene": "scene.bin", "legacyGroupFields": False,
                "name": "Public library rectangle fixture", "hash": canonical_digest(logical),
                "contentContract": {"schemaVersion": 1, "origin": {"kind": "local"},
                                    "requirements": {"engine": "wallpaper-hud", "apiVersion": 1,
                                                     "requiredCapabilities": ["native-objects", "solid-rectangles", "asset-layouts",
                                                                              "asset-object-order", "asset-script-ascrt",
                                                                              "asset-script-user-controls", "asset-public-definitions",
                                                                              "edit-exposure-component", "paint-order-input"]}}}
    write_json(directory / "manifest.json", manifest)


def published_origin(manifest, kind, package, version, revision):
    manifest["revision"] = revision
    manifest["devRevision"] = f"r1.dev.{revision}"
    manifest["contentContract"]["origin"] = {"kind": "published", "sourceRepository": TOOLS["CATALOG_REPOSITORY"],
                                             "releaseTag": f"{kind}-{package}-v{version}",
                                             "identity": {"publisherId": TOOLS["PUBLISHER_ID"], "packageId": package,
                                                          "packageVersion": version}}


def package_row(file, manifest, kind):
    contract = manifest["contentContract"]
    origin = contract["origin"]
    version = origin["identity"]["packageVersion"]
    tag = f'{kind}-{origin["identity"]["packageId"]}-v{version}'
    pin = {"id": manifest["assetId" if kind == "asset" else "id"], **{field: manifest[field] for field in ("revision", "devRevision", "hash")}}
    return {"packageVersion": version, "releaseTag": tag, "status": "active", "packagePin": pin,
            "requirements": contract["requirements"],
            "artifacts": [{"kind": kind, "url": f"{TOOLS['CATALOG_REPOSITORY']}/releases/download/{tag}/{file.name}",
                           "sizeBytes": file.stat().st_size, "archiveSha256": file_digest(file)}]}


def create_asset(studio, work, archives, profile, asset_package, version, updated=False):
    source = work / ("new-source" if updated else "old-source")
    source_asset(source, updated)
    compiled = work / ("new-compiled" if updated else "old-compiled")
    studio_command(studio, work, profile, "asset.recompileSource", path=str(source), output=str(compiled),
                   expectedManifestSha256=file_digest(source / "manifest.json"),
                   expectedScripts=[{"path": "scripts/main.ascrt", "sha256": file_digest(source / "scripts" / "main.ascrt")}])
    manifest_path = compiled / "manifest.json"
    manifest = read_json(manifest_path)
    revision = NEW_REVISION if updated else OLD_REVISION
    published_origin(manifest, "asset", asset_package, version, revision)
    manifest_path.unlink()
    write_json(manifest_path, manifest)
    (compiled / "scene.bin").unlink()
    studio_command(studio, work, profile, "asset.importSource", path=str(compiled))
    revision_suffix = f"-r{revision}" if asset_package == "sponge-hud" and updated else ""
    archive = archives / f"{asset_package}-{version}{revision_suffix}.hudasset"
    studio_command(studio, work, profile, "asset.exportLocal", id=ASSET_ID, devRevision=manifest["devRevision"], path=str(archive))
    with zipfile.ZipFile(archive) as stored:
        require(TOOLS["json_bytes"](stored.read("manifest.json")) == manifest, "Studio exported a different asset manifest.")
        definitions = TOOLS["json_bytes"](stored.read("scripts/main.ascrt"))["editMode"]["publicObjects"]
        require((RETIRED_PREFAB in {entry["prefabId"] for entry in definitions}) == (not updated),
                "The old and new archives do not exercise a removed prefab.")
    return archive, package_row(archive, manifest, "asset")


def create_preset(studio, work, archives, old_profile, old_version, asset_package):
    studio_command(studio, work, old_profile, "asset.add", id=ASSET_ID, revision=OLD_REVISION, layoutId="default")
    studio_command(studio, work, old_profile, "preset.save", name="Public library fixture with retired rectangle")
    profiles = read_json(old_profile / "library" / "catalog.json")["presets"]
    require(len(profiles) == 1, "Fixture profile did not contain a single authored preset.")
    authored = work / "authored.hudpreset"
    studio_command(studio, work, old_profile, "preset.exportLocal", id=profiles[0]["id"], path=str(authored))
    with zipfile.ZipFile(authored) as archive:
        require(archive.namelist() == ["manifest.json"], "Unexpected files in the resource-free native preset.")
        manifest = TOOLS["json_bytes"](archive.read("manifest.json"))
    require(manifest["format"] == "WallpaperHUD.HudPreset" and manifest["version"] == 5 and
            manifest["assetRequirements"] == [{"assetId": ASSET_ID, "sourceRevision": f"r1.dev.{OLD_REVISION}"}] and
            any(placement["source"]["prefabId"] == RETIRED_PREFAB for placement in manifest["placements"]),
            "Native preset did not bind the retired prefab from the intended older asset revision.")
    require(manifest.pop("hash") == canonical_digest(manifest), "Native preset canonical digest differs from the fixture writer.")
    manifest["id"] = PRESET_ID
    published_origin(manifest, "preset", PRESET_PACKAGE, OLD_VERSION, NEW_REVISION)
    del manifest["contentContract"]["origin"]["sourceRepository"]
    del manifest["contentContract"]["origin"]["releaseTag"]
    manifest["hash"] = canonical_digest(manifest)
    public_source = work / "public-preset"
    public_source.mkdir()
    write_json(public_source / "manifest.json", manifest)
    studio_command(studio, work, old_profile, "preset.importSource", path=str(public_source))
    output = archives / f"{PRESET_PACKAGE}-{OLD_VERSION}.hudpreset"
    studio_command(studio, work, old_profile, "preset.exportLocal", id=PRESET_ID, devRevision=manifest["devRevision"], path=str(output))
    with zipfile.ZipFile(output) as exported:
        require(TOOLS["json_bytes"](exported.read("manifest.json")) == manifest, "Studio exported a different preset manifest.")
    row = package_row(output, manifest, "preset")
    row["dependencies"] = [{"publisherId": TOOLS["PUBLISHER_ID"], "packageId": asset_package, "packageVersion": OLD_VERSION,
                            "packagePin": old_version["packagePin"]}]
    updated_manifest = dict(manifest)
    updated_manifest["contentContract"] = dict(manifest["contentContract"])
    published_origin(updated_manifest, "preset", PRESET_PACKAGE, NEW_VERSION, OLD_REVISION)
    del updated_manifest["hash"]
    updated_manifest["hash"] = canonical_digest(updated_manifest)
    updated = archives / f"{PRESET_PACKAGE}-{NEW_VERSION}.hudpreset"
    with zipfile.ZipFile(updated, "w") as archive:
        archive.writestr("manifest.json", json.dumps(updated_manifest, ensure_ascii=False).encode("utf-8"))
    updated_row = package_row(updated, updated_manifest, "preset")
    updated_row["dependencies"] = row["dependencies"]
    return output, row, updated, updated_row


def catalog_item(kind, package, name, versions):
    return {"publisherId": TOOLS["PUBLISHER_ID"], "packageId": package, "kind": kind,
            "displayName": {"en-US": name}, "versions": versions}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--studio-exe", type=Path, required=True)
    parser.add_argument("--output-directory", type=Path, required=True)
    parser.add_argument("--same-version", action="store_true", help="Use two Sponge HUD revisions at one displayed version")
    args = parser.parse_args()
    asset_package = "sponge-hud" if args.same_version else ASSET_PACKAGE
    updated_version = OLD_VERSION if args.same_version else NEW_VERSION
    studio_source = args.studio_exe.absolute()
    ordinary(studio_source)
    require(studio_source.name.lower() == "wallpaperhudstudio.exe", "Select a Studio build.")
    output_root = PROJECT / "out"
    ordinary(output_root, directory=True)
    ignored_root = output_root.resolve(strict=True)
    output = args.output_directory.absolute()
    ordinary(output.parent, directory=True)
    parent = output.parent.resolve(strict=True)
    require(parent.is_relative_to(ignored_root) and not os.path.lexists(output),
            "The fixture needs a new output directory under the ignored out directory.")
    work = Path(tempfile.mkdtemp(prefix="public-library-fixture-", dir=parent))
    try:
        studio = work / "WallpaperHUDStudio.exe"
        expected = file_digest(studio_source)
        shutil.copyfile(studio_source, studio)
        require(file_digest(studio) == expected, "The Studio executable changed while it was copied.")
        archives = work / "archives"
        archives.mkdir()
        old_profile = work / "old-profile"
        old_asset, old_row = create_asset(studio, work, archives, old_profile, asset_package, OLD_VERSION)
        preset, preset_row, updated_preset, updated_preset_row = create_preset(studio, work, archives, old_profile, old_row, asset_package)
        new_asset, new_row = create_asset(studio, work, archives, work / "new-profile", asset_package, updated_version, updated=True)
        generated_at = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        for generation, versions, filename in ((1, [old_row], "catalog-initial.payload.json"),
                                                (2, [old_row, new_row], "catalog.payload.json")):
            preset_versions = [preset_row] if generation == 1 else [preset_row, updated_preset_row]
            preset_item = catalog_item("preset", PRESET_PACKAGE, "Fixture preset", preset_versions)
            write_json(archives / filename, {"schemaVersion": 1, "generation": generation, "generatedAt": generated_at,
                                              "items": [catalog_item("asset", asset_package, "Fixture rectangles", versions), preset_item]})
        fixture = {"schemaVersion": 1, "publisherId": TOOLS["PUBLISHER_ID"], "assetId": ASSET_ID, "presetId": PRESET_ID,
                   "assetPackageId": asset_package, "presetPackageId": PRESET_PACKAGE, "retiredStableId": 2, "retiredPrefabId": RETIRED_PREFAB,
                   "initialCatalog": "catalog-initial.payload.json", "catalog": "catalog.payload.json",
                   "original": {"filename": old_asset.name, "version": old_row},
                   "updated": {"filename": new_asset.name, "version": new_row},
                   "preset": {"filename": preset.name, "version": preset_row},
                   "updatedPreset": {"filename": updated_preset.name, "version": updated_preset_row}}
        write_json(archives / "fixture.json", fixture)
        archives.rename(output)
        print(output / "fixture.json")
    finally:
        TOOLS["discard_owned_workspace"](work, parent)


if __name__ == "__main__":
    try:
        main()
    except OSError as failure:
        raise SystemExit(f"Public library fixture I/O failed. {failure.strerror or failure.__class__.__name__}") from None
    except (ValueError, KeyError, TypeError, zipfile.BadZipFile) as failure:
        raise SystemExit(f"Public library fixture failed. {failure}") from None
