"""Produce an isolated public .hudasset using the Studio compiler."""

import argparse
import binascii
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import subprocess
import tempfile
import unicodedata
import uuid
import zipfile


PROJECT = Path(__file__).resolve().parents[1]
CATALOG_REPOSITORY = "https://github.com/d-meloper/dmelopers-wallpaper-hud-assets"
PUBLISHER_ID = "dmeloper"
DEVELOPMENT_REVISION = 40
FIRST_PUBLIC_REVISION = 500001
LAST_PUBLIC_REVISION = 1000000
MAX_JSON_BYTES = 8 * 1024 * 1024
MAX_ASSET_BYTES = 512 * 1024 * 1024
MAX_PNG_BYTES = 256 * 1024 * 1024
STABLE_VERSION = re.compile(r"(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\Z")
OBJECT_ACTION = re.compile(r"hud-object://(?:toggle|on|off)/(?:missing|[0-9]{1,20})\Z")
PRIVATE_TEXT = re.compile(r"(?i)(?:(?<![\w.-])[A-Z]:[\\/]|\\\\|file:|smb:|(?:^|[/\\])Users[/\\])")
SECRET_TEXT = re.compile(r"(?i)(?:-----BEGIN [A-Z ]*PRIVATE KEY-----|gh[pousr]_[a-z0-9]{30,}|github_pat_[a-z0-9_]{30,}|"
                         r"[?&](?:token|access_token|sig|x-amz-signature|x-amz-credential)=)")
WINDOWS_DEVICE = re.compile(r"(?i)(?:CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|(?:COM|LPT)[1-9¹²³])\Z")
PRIVATE_FIELDS = {"shellid", "pidl", "arguments", "workingdirectory", "commandline", "accesstoken", "refreshtoken", "privatekey", "password"}
EMPTY_ACTION = {"confirmBeforeRun": False, "path": "", "type": 0}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def file_digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def unique_members(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "Duplicate JSON member.")
        result[key] = value
    return result


def reject_nonfinite(_):
    raise ValueError("Nonfinite JSON number.")


def json_bytes(data):
    require(len(data) <= MAX_JSON_BYTES, "JSON document exceeds the size limit.")
    value = json.loads(data.decode("utf-8"), object_pairs_hook=unique_members, parse_constant=reject_nonfinite)
    require(isinstance(value, dict), "Expected a JSON object.")
    return value


def read_json(path):
    require(path.stat().st_size <= MAX_JSON_BYTES, "JSON document exceeds the size limit.")
    return json_bytes(path.read_bytes())


def write_json(path, value):
    with path.open("x", encoding="utf-8", newline="\n") as output:
        json.dump(value, output, ensure_ascii=False, allow_nan=False, indent=2)
        output.write("\n")


def ordinary(path, directory=False):
    info = path.lstat()
    expected_type = stat.S_ISDIR if directory else stat.S_ISREG
    require(expected_type(info.st_mode) and not getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            "Input or output is not an ordinary file or directory.")


def safe_name(name):
    parts = name.split("/")
    require(len(name.encode("utf-8")) <= 4096 and unicodedata.normalize("NFC", name) == name and all(
        part not in ("", ".", "..") and not part.endswith((".", " "))
        and not WINDOWS_DEVICE.fullmatch(part.split(".", 1)[0].rstrip())
        and not re.search(r'[\\:*?"<>|\x00-\x1f]', part) for part in parts), "Unsafe package member name.")
    return parts


def package_file(root, name):
    *dirs, leaf = safe_name(name)
    for directory in dirs:
        root = root / directory
        ordinary(root, directory=True)
    path = root / leaf
    ordinary(path)
    return path


def audit_public_text(value, allow_repository=False):
    if isinstance(value, str):
        require(not PRIVATE_TEXT.search(value) and not SECRET_TEXT.search(value), "Package data contains a private value.")
        if re.search(r"(?i)https?://", value):
            require(allow_repository and value == CATALOG_REPOSITORY, "Package data contains an external address.")
    elif isinstance(value, dict):
        for key, child in value.items():
            require(key.lower() not in PRIVATE_FIELDS, "Package data contains a private field.")
            audit_public_text(key)
            audit_public_text(child, allow_repository=allow_repository)
    elif isinstance(value, list):
        for child in value:
            audit_public_text(child, allow_repository=allow_repository)


def sanitize_script(document):
    menu = document.get("editMode")
    if menu is not None and "retainedDefinitions" in menu:
        retained = [entry for entry in menu["retainedDefinitions"] if entry["sourceRevision"] >= FIRST_PUBLIC_REVISION]
        if retained:
            menu["retainedDefinitions"] = retained
        else:
            del menu["retainedDefinitions"]

    def sanitize(node):
        changed = 0
        if isinstance(node, dict):
            for key, child in node.items():
                if key == "clickAction":
                    require(isinstance(child, dict) and set(child) <= set(EMPTY_ACTION) | {"shellId"}, "Unknown click action shape.")
                    kind = child.get("type")
                    path = child.get("path")
                    require(type(kind) is int and kind in range(6) and isinstance(path, str), "Invalid click action.")
                    if kind in (4, 5):
                        require((OBJECT_ACTION.fullmatch(path) if kind == 4 else bool(path)) and not child.get("shellId"),
                                "Invalid internal HUD action.")
                    elif path or kind != 0 or "shellId" in child or child.get("confirmBeforeRun"):
                        node[key] = EMPTY_ACTION.copy()
                        changed += 1
                else:
                    changed += sanitize(child)
        elif isinstance(node, list):
            for child in node:
                changed += sanitize(child)
        return changed

    changed = sanitize(document)
    audit_public_text(document)
    return changed


def decompress_png(data, size, algorithm):
    if algorithm == 0:
        require(len(data) == size, "Invalid stored PNG size.")
        return data
    require(algorithm in (4, 5), "Unsupported embedded PNG compression.")
    cabinet = ctypes.WinDLL("cabinet.dll", winmode=0x00000800, use_last_error=True)
    cabinet.CreateDecompressor.argtypes = (wintypes.DWORD, ctypes.c_void_p, ctypes.POINTER(wintypes.HANDLE))
    cabinet.CreateDecompressor.restype = wintypes.BOOL
    cabinet.Decompress.argtypes = (wintypes.HANDLE, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                   ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t))
    cabinet.Decompress.restype = wintypes.BOOL
    cabinet.CloseDecompressor.argtypes = (wintypes.HANDLE,)
    cabinet.CloseDecompressor.restype = wintypes.BOOL
    handle = wintypes.HANDLE()
    require(cabinet.CreateDecompressor(algorithm, None, ctypes.byref(handle)), "Cannot open the Windows PNG block reader.")
    try:
        expanded = ctypes.create_string_buffer(size)
        actual = ctypes.c_size_t()
        require(cabinet.Decompress(handle, data, len(data), expanded, size, ctypes.byref(actual)) and actual.value == size,
                "Invalid compressed PNG block.")
        return expanded.raw
    finally:
        cabinet.CloseDecompressor(handle)


def inspect_png(data):
    require(data.startswith(b"\x89PNG\r\n\x1a\n"), "The embedded image is not PNG.")
    offset = 8
    while offset + 12 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, offset)
        end = offset + 12 + length
        require(end <= len(data) and kind in {b"IHDR", b"PLTE", b"tRNS", b"IDAT", b"IEND"},
                "The PNG contains an unsupported chunk or metadata. Supply a clean image source.")
        crc = struct.unpack_from(">I", data, end - 4)[0]
        require(binascii.crc32(memoryview(data)[offset + 4:end - 4]) == crc, "Invalid PNG chunk checksum.")
        offset = end
        if kind == b"IEND":
            require(length == 0 and offset == len(data), "Unexpected data after the image payload.")
            return
    raise ValueError("The embedded PNG is incomplete.")


def inspect_media(row, data):
    if row["kind"] == "audio":
        require(row["path"].endswith(".mp3") and len(data) > 128 and data[0] == 0xff and data[1] & 0xe0 == 0xe0
                and not any(tag in data for tag in (b"ID3", b"APETAGEX", b"LYRICSBEGIN", b"LYRICS200", b"TAG+"))
                and data[-128:-125] != b"TAG", "The Sponge audio contains an unsupported format or metadata tag.")
        return
    require(row["kind"] == "image" and row["path"].endswith(".whasset") and data.startswith(b"WHUDIMG2") and len(data) >= 148,
            "The Sponge candidate only supports WHUDIMG2 images and MP3 audio.")
    units = struct.unpack_from("<I", data, 40)[0]
    end_of_name = 44 + 2 * units
    require(0 < units <= 255 and end_of_name + 104 <= len(data), "Invalid WHUDIMG2 header.")
    name = data[44:end_of_name].decode("utf-16-le")
    require(len(safe_name(name)) == 1 and name.lower().endswith(".png"), "Unexpected embedded image source name.")
    audit_public_text(name)
    _, _, _, pages, frames = struct.unpack_from("<5I", data, end_of_name)
    require(pages == frames == 0, "Sponge release source must include only the static image format.")
    end_of_header = end_of_name + 20
    require(hashlib.sha256(data[8:end_of_header]).digest() == data[end_of_header:end_of_header + 32], "Image header changed.")
    raw_size, stored_size, algorithm = struct.unpack_from("<QQI", data, end_of_header + 32)
    payload = data[end_of_header + 84:]
    require(0 < stored_size <= raw_size <= MAX_PNG_BYTES and stored_size == len(payload), "Embedded image size is invalid.")
    png = decompress_png(payload, raw_size, algorithm)
    png_hash = hashlib.sha256(png).digest()
    require(png_hash == data[8:40] == data[end_of_header + 52:end_of_header + 84], "Embedded image bytes changed.")
    inspect_png(png)


def stage_resources(source, manifest, stage):
    paths = []
    seen = set()
    total = 0
    for row in manifest["resources"]:
        name = row["path"]
        require(name.startswith("resources/") and name.casefold() not in seen, "Duplicate or invalid resource name.")
        require(len(safe_name(row["runtimeFile"])) == 1, "Invalid resource runtime filename.")
        seen.add(name.casefold())
        file = package_file(source, name)
        total += file.stat().st_size
        require(total <= MAX_ASSET_BYTES, "Sponge resources exceed the packaging limit.")
        data = file.read_bytes()
        require(sha256(data) == row["sha256"], "A source resource differs from its manifest digest.")
        inspect_media(row, data)
        target = stage / name
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as output:
            output.write(data)
        paths.append(name)
    require(paths, "The source asset has no checked resources.")
    return paths


def project_slot_defaults(manifest, documents):
    """Freeze the effective Studio slot skin in public definitions and layouts."""
    gallery = manifest["imageGallery"]
    retained = gallery.get("retainedSlotSkins", {})
    gallery_images = {image["id"]: image for image in gallery["images"]}
    resources = {resource["path"] for resource in manifest["resources"] if resource["kind"] == "image"}

    def current_skin(path):
        old = retained.get(path.removeprefix("resources/"))
        if not old:
            return None, None
        current = gallery_images[old["imageId"]]
        highlight = gallery_images[current["highlightId"]]
        require(path in resources and current["resource"] in resources and highlight["resource"] in resources
                and current.get("nineSlice", {}).get("enabled") is True
                and highlight.get("nineSlice", {}).get("enabled") is True,
                "A retained slot default has no checked public skin and highlight pair.")
        return old, current

    objects = {}
    receivers = set()
    projected_recipes = 0
    projected_objects = 0
    for document in documents:
        for row in document["objects"]:
            require(row["id"] not in objects, "Duplicate stable object in the Sponge source.")
            objects[row["id"]] = row
            if "slot" not in row["components"].get("custom", {}):
                continue
            image = row["components"].get("basic", {}).get("image")
            if not image or not image["path"]:
                continue
            old, current = current_skin(image["path"])
            if current:
                require("nineSlice" in image, "A retained slot object has no authored nine-slice.")
                if image["nineSlice"] == old["nineSlice"]:
                    image["nineSlice"] = current["nineSlice"]
                image["path"] = current["resource"]
                projected_objects += 1
        for recipe in document.get("editMode", {}).get("prefabs", []):
            if "slotAppearance" not in recipe:
                continue
            receivers.add(recipe["slotAppearance"]["hoverReceiver"])
            _, current = current_skin(recipe["image"]["path"])
            if current:
                recipe["image"]["path"] = current["resource"]
                projected_recipes += 1

    for receiver_id in receivers:
        receiver = objects[receiver_id]["components"]["basic"]["hoverReceive"]
        require(receiver == {"kind": 1, "mode": 0}, "An authored slot highlight is not a shared hover receiver.")
        poses = [layout["elements"][str(receiver_id)] for layout in manifest["layouts"]
                 if str(receiver_id) in layout["elements"]]
        require(poses, "An authored slot highlight has no layout pose.")
        for pose in poses:
            pose["rotation"] = 0.0
    return {"recipes": projected_recipes, "sceneObjects": projected_objects, "sharedHighlights": len(receivers)}


def project_display_defaults(manifest, documents):
    gallery = manifest["imageGallery"]
    gallery_images = {image["id"]: image for image in gallery["images"]}
    resources = {row["path"]: row for row in manifest["resources"] if row["kind"] == "image"}
    objects = {row["id"]: row for document in documents for row in document["objects"]}
    menu = next(document["editMode"] for document in documents if "editMode" in document)
    projected = {}
    # Use the Studio gallery art and preserve each tooltip's authored border.
    for role in ("desktop", "detailScene"):
        stable_id = menu["itemTooltipTargets"][role]["displayObjectId"]
        linked = gallery["linkedObjectImages"][str(stable_id)]
        old_path = "resources/" + linked["runtimeFile"]
        current = gallery_images[linked["imageId"]]["resource"]
        basic = objects[stable_id]["components"]["basic"]
        image = basic["image"]
        require(old_path in resources and current in resources and image["path"] == old_path
                and image["nineSlice"]["enabled"] and basic["hoverReceive"] == {"kind": 1, "mode": 2},
                "An authored tooltip no longer matches its checked gallery link.")
        image["path"] = current
        linked["runtimeFile"] = resources[current]["runtimeFile"]
        projected[role] = stable_id
    return projected


def preserve_particle_resource_name(manifest, documents):
    particle = next(row for document in documents for row in document.get("particleDefinitions", [])
                    if row["id"] == "more-bubbles")
    resource = next(row for row in manifest["resources"] if row["path"] == particle["config"]["imagePath"])
    require(resource["kind"] == "image" and
            resource["sha256"] == "f5d2f86d55161a91ea2274b3b20981f8c0642d9bbb5fdc28bcf0573ee09f2d0b",
            "The detail-scene particle differs from the verified preset image.")
    alias = "bubble_cluster_01.png"
    require(not any(row is not resource and alias in row.get("names", []) for row in manifest["resources"]),
            "The saved particle image name refers to a different package resource.")
    if alias not in resource["names"]:
        resource["names"].append(alias)
    return {"name": alias, "resource": resource["path"], "sha256": resource["sha256"]}


def studio_command(executable, workspace, profile, action, **properties):
    request_id = uuid.uuid4().hex
    request = workspace / f"{request_id}.json"
    result_file = workspace / f"{request_id}-result.json"
    write_json(request, {"action": action, "requestId": request_id, **properties})
    completed = subprocess.run([str(executable), "--command-file", str(request), "--command-result", str(result_file),
                                "--probe-state-file", str(profile / "probe-state.bin")],
                               cwd=PROJECT, creationflags=subprocess.CREATE_NO_WINDOW, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, check=False)
    require(result_file.is_file(), f"Studio did not return a result for {action}.")
    result = read_json(result_file)
    operation = result.get("operation", {})
    error_id = result.get("errorCode") or result.get("hresult") or "unknown"
    require(completed.returncode == 0 and result.get("ok") is True and result.get("terminal") is True
            and result.get("requestId") == request_id and operation.get("requestId") == request_id,
            f"Studio {action} failed ({error_id}).")
    return operation


def compile_candidate(source, manifest, args, work):
    source_copy = work / "asset-source"
    source_copy.mkdir()
    staged_resources = stage_resources(source, manifest, source_copy)
    source_manifest = package_file(source, "manifest.json")
    raw_manifest = source_manifest.read_bytes()
    require(json_bytes(raw_manifest) == manifest, "The developer manifest changed before packaging started.")
    raw_manifest_hash = sha256(raw_manifest)
    manifest = json_bytes(raw_manifest)
    script_files = []
    source_script_pins = []
    documents = {}
    disabled = 0
    for script in manifest["scripts"]:
        name = script["path"]
        require(name.startswith("scripts/") and name.endswith(".ascrt"), "Invalid source script member.")
        target = source_copy / name
        target.parent.mkdir(parents=True, exist_ok=True)
        source_script = package_file(source, name)
        require(source_script.stat().st_size <= MAX_JSON_BYTES, "The source script exceeds the size limit.")
        raw_script = source_script.read_bytes()
        document = json_bytes(raw_script)
        disabled += sanitize_script(document)
        documents[name] = document
        source_script_pins.append((source_script, sha256(raw_script)))
    slot_projection = project_slot_defaults(manifest, documents.values())
    tooltip_projection = project_display_defaults(manifest, documents.values())
    particle_resource = preserve_particle_resource_name(manifest, documents.values())
    audit_public_text(manifest)
    write_json(source_copy / "manifest.json", manifest)
    for name, document in documents.items():
        target = source_copy / name
        audit_public_text(document)
        write_json(target, document)
        script_files.append({"path": name, "sha256": file_digest(target)})
    if (layout := manifest.get("objectEditorLayouts")) is not None:
        require(layout["path"] == "object-editor-layouts.json", "Invalid object editor layout member.")
        file = package_file(source, layout["path"])
        require(file.stat().st_size <= MAX_JSON_BYTES, "The source layout exceeds the size limit.")
        raw_layout = file.read_bytes()
        audit_public_text(json_bytes(raw_layout))
        (source_copy / layout["path"]).write_bytes(raw_layout)
        source_script_pins.append((file, sha256(raw_layout)))

    ordinary(args.studio_exe)
    require(args.studio_exe.name.lower() == "wallpaperhudstudio.exe", "Select the Studio authoring executable.")
    studio = work / "WallpaperHUDStudio.exe"
    studio_hash = file_digest(args.studio_exe)
    shutil.copyfile(args.studio_exe, studio)
    require(file_digest(studio) == studio_hash, "Studio changed while being copied.")
    profile = work / "authoring-profile"
    recompiled = work / "compiled-source"
    studio_command(studio, work, profile, "asset.recompileSource", path=str(source_copy), output=str(recompiled),
                   expectedManifestSha256=file_digest(source_copy / "manifest.json"), expectedScripts=script_files)

    require(file_digest(source_manifest) == raw_manifest_hash, "Developer manifest changed during package preparation.")
    require(all(file_digest(path) == digest for path, digest in source_script_pins),
            "A source script or layout changed during package preparation.")
    compiled_manifest_path = recompiled / "manifest.json"
    compiled_manifest = read_json(compiled_manifest_path)
    dev_revision = f"r1.dev.{args.revision}"
    tag = f"asset-sponge-hud-v{args.version}"
    revision_suffix = "" if (args.version, args.revision) == ("1.0.0", FIRST_PUBLIC_REVISION) else f"-r{args.revision}"
    filename = f"sponge-hud-{args.version}{revision_suffix}.hudasset"
    origin = {"kind": "published", "identity": {"publisherId": PUBLISHER_ID, "packageId": "sponge-hud",
                                               "packageVersion": args.version},
              "sourceRepository": CATALOG_REPOSITORY, "releaseTag": tag}
    compiled_manifest["contentContract"]["origin"] = origin
    requirements = compiled_manifest["contentContract"]["requirements"]
    if "minHudVersion" not in requirements:
        requirements["minHudVersion"] = "1.0.0"
    compiled_manifest.update(revision=args.revision, devRevision=dev_revision)
    audit_public_text(compiled_manifest, allow_repository=True)
    replacement = recompiled / "publication-manifest.json"
    write_json(replacement, compiled_manifest)
    replacement.replace(compiled_manifest_path)
    # Recompile at the release revision so the derivative's scoped audio and
    # particle references come from the same manifest as the source declarations.
    (recompiled / "scene.bin").unlink()
    studio_command(studio, work, profile, "asset.importSource", path=str(recompiled))
    result_directory = work / "candidate"
    result_directory.mkdir()
    package = result_directory / filename
    studio_command(studio, work, profile, "asset.exportLocal", id=manifest["assetId"], path=str(package), devRevision=dev_revision)

    expected_members = {"manifest.json", "scene.bin", *staged_resources,
                        *(row["path"] for row in script_files)}
    if manifest.get("objectEditorLayouts"):
        expected_members.add("object-editor-layouts.json")
    ordinary(package)
    size = package.stat().st_size
    require(0 < size <= MAX_ASSET_BYTES, "Archive exceeds the release transport limit.")
    with zipfile.ZipFile(package) as archive:
        require(len(archive.infolist()) == len(expected_members) and set(archive.namelist()) == expected_members
                and all(item.compress_type == zipfile.ZIP_STORED for item in archive.infolist()), "Unexpected archive members.")
        require(json_bytes(archive.read("manifest.json")) == compiled_manifest, "Exported manifest changed.")
        for name in expected_members - {"scene.bin", "manifest.json"}:
            require(sha256(archive.read(name)) == file_digest(package_file(recompiled, name)), "Exported archive member changed.")
    archive_digest = file_digest(package)
    imported = studio_command(studio, work, work / "readback-profile", "asset.importLocal", path=str(package), catalogOnly=True)
    require(imported.get("durable") is True and any(
        row.get("kind") == "asset-import" and row.get("assetId") == manifest["assetId"]
        and row.get("devRevision") == dev_revision and row.get("hash") == compiled_manifest["hash"]
        for row in imported.get("diagnostics", [])), "Fresh profile did not confirm the exact archive pin.")
    require(file_digest(package) == archive_digest, "Candidate archive changed during readback.")
    receipt = {"schemaVersion": 1, "kind": "asset", "publisherId": PUBLISHER_ID, "packageId": "sponge-hud",
               "filename": filename, "sourceManifestSha256": raw_manifest_hash, "studioSha256": studio_hash,
               "externalTargetsCleared": disabled, "resourceCount": len(staged_resources),
               "slotDefaultProjection": slot_projection,
               "tooltipDefaultProjection": tooltip_projection,
               "particleResourceAlias": particle_resource,
               "version": {"packageVersion": args.version, "requirements": requirements, "status": "active", "releaseTag": tag,
                           "packagePin": {"id": manifest["assetId"], "revision": args.revision, "devRevision": dev_revision,
                                          "hash": compiled_manifest["hash"]},
                           "artifacts": [{"kind": "asset", "url": f"{CATALOG_REPOSITORY}/releases/download/{tag}/{filename}",
                                          "sizeBytes": size, "archiveSha256": archive_digest}]}}
    return result_directory, receipt


def ensure_unpublished(catalog_file, manifest, args):
    ordinary(catalog_file)
    catalog = read_json(catalog_file)
    require(catalog.get("schemaVersion") == 1 and isinstance(catalog.get("items"), list), "Invalid local catalog.")
    for item in catalog["items"]:
        for row in item["versions"]:
            same_asset = item["kind"] == "asset" and item["publisherId"] == PUBLISHER_ID and item["packageId"] == "sponge-hud"
            pin = row.get("packagePin", {})
            if same_asset:
                require(pin.get("id") == manifest["assetId"] and type(pin.get("revision")) is int and
                        args.revision > pin["revision"],
                        "A new Sponge Pack archive must keep its UUID and use a higher internal revision.")
            elif item["kind"] == "asset":
                require(pin.get("id") != manifest["assetId"], "The Sponge Pack UUID is registered to another package.")


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    for name in ("check", "build"):
        sub = actions.add_parser(name)
        sub.add_argument("--version", required=True)
        sub.add_argument("--revision", type=int, required=True)
        sub.add_argument("--studio-exe", type=Path, required=True)
        if name == "build":
            sub.add_argument("--catalog", type=Path, required=True)
            sub.add_argument("--output-directory", type=Path, required=True)
    return parser.parse_args()


def discard_owned_workspace(work, staging_parent):
    ordinary(work, directory=True)
    resolved = work.resolve(strict=True)
    require(resolved.parent == staging_parent and resolved.name == work.name, "The staging workspace moved during packaging.")
    # Native resource paths in the test profiles can exceed MAX_PATH even when
    # the project root itself is short enough for ordinary Windows I/O.
    value = str(resolved)
    if not value.startswith("\\\\?\\"):
        value = "\\\\?\\UNC\\" + value[2:] if value.startswith("\\\\") else "\\\\?\\" + value
    shutil.rmtree(value)


def main():
    args = arguments()
    require(len(args.version) <= 64 and STABLE_VERSION.fullmatch(args.version) and not args.version.startswith("0."),
            "Use a stable public SemVer with a positive major version.")
    require(FIRST_PUBLIC_REVISION <= args.revision <= LAST_PUBLIC_REVISION, "Select an unused public revision from 500001 to 1000000.")
    source = PROJECT / "content" / "assets" / "sponge-hud" / "revisions" / f"r1.dev.{DEVELOPMENT_REVISION}"
    ordinary(source, directory=True)
    manifest = read_json(package_file(source, "manifest.json"))
    require(manifest.get("format") == "WallpaperHUD.Asset" and manifest.get("version") == 12
            and manifest.get("revision") == DEVELOPMENT_REVISION and manifest.get("devRevision") == f"r1.dev.{DEVELOPMENT_REVISION}"
            and manifest.get("contentContract", {}).get("origin") == {"kind": "local"}, "Invalid local Sponge source manifest.")
    args.studio_exe = args.studio_exe.absolute()
    if args.action == "build":
        output = args.output_directory.absolute()
        ordinary(output.parent, directory=True)
        require(not os.path.lexists(output), "Choose a new output directory to preserve the existing candidate.")
        ensure_unpublished(args.catalog, manifest, args)
        staging_parent = output.parent
    else:
        staging_parent = PROJECT / "out"
        staging_parent.mkdir(exist_ok=True)
        ordinary(staging_parent, directory=True)
    # Only this operation's newly created workspace is cleaned. The candidate
    # is moved as a complete directory after native readback succeeds.
    staging_parent = staging_parent.resolve(strict=True)
    work = Path(tempfile.mkdtemp(prefix="public-asset-", dir=staging_parent))
    try:
        require(work.resolve(strict=True).parent == staging_parent, "Unexpected staging directory location.")
        candidate, receipt = compile_candidate(source, manifest, args, work)
        if args.action == "build":
            ensure_unpublished(args.catalog, manifest, args)
            write_json(candidate / "candidate.json", receipt)
            candidate.rename(output)
    finally:
        discard_owned_workspace(work, staging_parent)
    return receipt


if __name__ == "__main__":
    try:
        print(json.dumps(main(), indent=2, ensure_ascii=False))
    except OSError as failure:
        raise SystemExit(f"Sponge public package I/O failed. {failure.strerror or failure.__class__.__name__}") from None
    except (ValueError, subprocess.SubprocessError, KeyError, TypeError, zipfile.BadZipFile) as failure:
        raise SystemExit(f"Sponge public package preparation failed. {failure}") from None
