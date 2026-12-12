"""Populate editable sources for resources actually referenced by development assets.

Explicit authoring operation, never part of normal builds. Existing destinations
are preserved. Images use the latest unambiguously identified working original,
or are recovered from the managed image when that original no longer exists.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import io
import json
import re
import struct
from collections import defaultdict
from pathlib import Path


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def read_image(data: bytes):
    if data[:8] != b"WHUDIMG2":
        raise ValueError("Unsupported managed image")
    key = data[8:40].hex()
    units = struct.unpack_from("<I", data, 40)[0]
    if not 1 <= units <= 255:
        raise ValueError("Invalid image name")
    name = data[44:44 + units * 2].decode("utf-16le")
    offset = 44 + units * 2
    width, height, loop, pages, count = struct.unpack_from("<5I", data, offset)
    offset += 20
    frames = [struct.unpack_from("<4I", data, offset + 16 * i) for i in range(count)]
    offset += 16 * count
    sizes = [struct.unpack_from("<2I", data, offset + 8 * i) for i in range(pages)]
    offset += pages * 8
    if hashlib.sha256(data[8:offset]).digest() != data[offset:offset + 32]:
        raise ValueError("Managed image header hash differs")
    offset += 32

    def block():
        nonlocal offset
        raw, stored, fmt = struct.unpack_from("<QQI", data, offset)
        expected = data[offset + 20:offset + 52]
        payload = data[offset + 52:offset + 52 + stored]
        offset += 52 + stored
        algorithm, transform = fmt & 65535, fmt >> 16
        if not 0 < stored <= raw <= 512 * 1024 * 1024 or len(payload) != stored:
            raise ValueError("Managed image block size differs")
        if algorithm:
            cabinet = ctypes.WinDLL("cabinet", use_last_error=True)
            cabinet.CreateDecompressor.argtypes = [ctypes.c_ulong, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
            cabinet.Decompress.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                          ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
            cabinet.CloseDecompressor.argtypes = [ctypes.c_void_p]
            handle = ctypes.c_void_p()
            if algorithm not in (4, 5) or transform > 2 or not cabinet.CreateDecompressor(algorithm, None, ctypes.byref(handle)):
                raise ValueError("Unsupported image compression")
            try:
                size = ctypes.c_size_t(raw)
                if transform == 2:
                    cabinet.Decompress(handle, payload, len(payload), None, 0, ctypes.byref(size))
                    if not 4 + raw // 2 <= size.value < raw:
                        raise ValueError("Invalid indexed image block")
                output = ctypes.create_string_buffer(size.value)
                actual = ctypes.c_size_t()
                if not cabinet.Decompress(handle, payload, len(payload), output, len(output), ctypes.byref(actual)):
                    raise ctypes.WinError(ctypes.get_last_error())
                payload = output.raw[:actual.value]
            finally:
                cabinet.CloseDecompressor(handle)
        elif transform:
            raise ValueError("Invalid image transform")
        if transform == 1:
            count = len(payload) // 4
            payload = bytes(payload[c * count + i] for i in range(count) for c in range(4))
        elif transform == 2:
            colors = struct.unpack_from("<I", payload)[0]
            count, start = raw // 4, 4 + colors * 4
            if not 0 < colors <= 4096 or len(payload) != start + count * 2:
                raise ValueError("Invalid image palette")
            palette = [payload[4 + i * 4:8 + i * 4] for i in range(colors)]
            payload = b"".join(palette[payload[start + i] + 256 * payload[start + count + i]] for i in range(count))
        if len(payload) != raw or hashlib.sha256(payload).digest() != expected:
            raise ValueError("Managed image block hash differs")
        return payload

    encoded = block() if not pages else None
    if encoded is not None and digest(encoded) != key:
        raise ValueError("Image original hash differs")
    atlas = [block() for _ in range(pages)]
    if offset != len(data):
        raise ValueError("Unexpected managed image tail")
    return key, name, encoded, (width, height, loop, frames, sizes, atlas)


def recover_gif(animation) -> bytes:
    # Authoring helper only; the native runtime continues to use WIC and managed
    # atlas data. Exact per-frame palettes avoid quantizing the current artwork.
    from PIL import Image
    width, height, loop, frames, sizes, atlas = animation
    images = []
    for page, x, y, delay in frames:
        stride = sizes[page][0] * 4
        pixels = b"".join(atlas[page][(y + row) * stride + x * 4:(y + row) * stride + (x + width) * 4]
                          for row in range(height))
        palette, indices = [0, 0, 0], []
        opaque = {}
        for offset in range(0, len(pixels), 4):
            blue, green, red, alpha = pixels[offset:offset + 4]
            if alpha not in (0, 255):
                raise ValueError("Cannot recover partially transparent animation as a lossless GIF")
            color = (red, green, blue)
            if not alpha:
                indices.append(0)
                continue
            if color not in opaque:
                opaque[color] = len(palette) // 3
                palette.extend(color)
            indices.append(opaque[color])
        if len(palette) > 768:
            raise ValueError("Cannot recover this animation without palette loss")
        image = Image.new("P", (width, height))
        image.putpalette(palette + [0] * (768 - len(palette)))
        image.putdata(indices)
        images.append(image)
    output = io.BytesIO()
    images[0].save(output, format="GIF", save_all=True, append_images=images[1:],
                   duration=[f[3] for f in frames], loop=loop, transparency=0, disposal=2, optimize=False)
    return output.getvalue()


def normalized_name(value: str) -> str:
    return "".join(c for c in Path(value).stem.casefold() if c.isalnum())


def friendly_stem(name: str) -> str:
    explicit = {"늑대": "wolf", "21516-256x256x32": "league-of-legends",
                "exec-3295e4fe-475d-4487-b362-e8358503dd40_square": "jellyfish-net"}
    value = explicit.get(Path(name).stem, Path(name).stem)
    return re.sub(r"[^a-z0-9]+", "-", value.lower()).strip("-") or "image"


def source_data(source: Path, index):
    manifest = json.loads((source / "manifest.json").read_text(encoding="utf-8"))
    scripts = {s["id"]: json.loads((source / s["path"]).read_text(encoding="utf-8")) for s in manifest["scripts"]}
    objects, visual_keys, playlists = {}, {}, {}
    for resource in index["resources"]:
        if resource["kind"] != "image":
            continue
        for binding in resource.get("bindings", []):
            script = scripts[binding["scriptId"]]
            field = binding["field"]
            if field == "particle-definition":
                definition = next(d for d in script.get("particleDefinitions", []) if d["id"] == binding["definitionId"])
                path = definition["config"]["imagePath"]
            else:
                obj = next(o for o in script["objects"] if o["id"] == binding["objectId"])
                if field in ("image", "indicator-full"):
                    path = obj["components"]["basic"]["image"]["path"]
                elif field == "indicator-empty":
                    path = obj["components"]["custom"]["indicatorBar"]["emptyImagePath"]
                elif field == "particle-emitter":
                    path = obj["components"]["basic"]["particleEmitter"]["imagePath"]
                else:
                    continue
            visual_keys.setdefault(Path(path).stem.lower(), []).append(resource["id"])
    visuals = {}
    for script in scripts.values():
        for obj in script["objects"]:
            image = obj["components"]["basic"].get("image")
            if image is not None:
                settings = {k: v for k, v in image.items() if k not in ("path", "width", "height", "offsetX", "offsetY", "scale")}
                objects[str(obj["id"])] = {"image": settings}
        for value in script.get("imageVisuals", []):
            keys = visual_keys.get(value["imageKey"].lower(), [])
            if not keys:
                raise ValueError(f"Shared image setting has no source resource: {value['imageKey']}")
            for key in keys:
                visuals[key] = {k: value[k] for k in ("offsetX", "offsetY", "scale")}
        for playlist in script.get("audioPlaylists", []):
            playlists[script["id"] + "/" + playlist["id"]] = {"name": playlist["name"]}
    return {"format": "WallpaperHUD.AssetResourceData", "version": 1, "assetId": manifest["assetId"],
            "objects": objects, "imageVisuals": visuals, "audioPlaylists": playlists, "particleImages": {}}


def initialize(project: Path, slug: str, originals, by_hash, by_name):
    source = project / "content/assets" / slug / "revisions/r1.dev.40"
    manifest = json.loads((source / "manifest.json").read_text(encoding="utf-8"))
    destination = project / "@AssetResources" / slug / "default"
    index_path = destination / "resources.json"
    if index_path.exists():
        raise ValueError(f"Preserving existing source index: {index_path}")
    descriptors = {r["path"]: r for r in manifest.get("resources", [])}
    uses, playlists = defaultdict(list), []
    for descriptor in manifest["scripts"]:
        script = json.loads((source / descriptor["path"]).read_text(encoding="utf-8"))
        script_id = script["id"]
        for obj in script.get("objects", []):
            basic, custom = obj["components"]["basic"], obj["components"]["custom"]
            for component, key, field in [(basic.get("image"), "path", "image"),
                                          (basic.get("particleEmitter"), "imagePath", "particle-emitter"),
                                          (basic.get("audioPlayback"), "path", "audio"),
                                          (custom.get("indicatorBar"), "emptyImagePath", "indicator-empty")]:
                if component and component.get(key):
                    uses[component[key]].append({"scriptId": script_id, "objectId": obj["id"], "field": field})
        for definition in script.get("particleDefinitions", []):
            uses[definition["config"]["imagePath"]].append(
                {"scriptId": script_id, "definitionId": definition["id"], "field": "particle-definition"})
        for playlist in script.get("audioPlaylists", []):
            playlists.append({"scriptId": script_id, "playlistId": playlist["id"], "tracks": playlist["tracks"]})
            for path in playlist["tracks"]:
                uses.setdefault(path, [])
    asset_originals = [p for p in originals if slug.replace("-", "").casefold() in
                       "".join(c for c in p.as_posix().casefold() if c.isalnum())]
    audio_paths = [path for path in uses if descriptors[path].get("kind") == "audio"]
    audio_candidates = [p for p in asset_originals if p.suffix.lower() in {".wav", ".mp3", ".flac", ".aac", ".m4a"}]
    matched_audio = {p for path in audio_paths for p in by_hash.get(descriptors[path]["sha256"], [])}
    unmatched_audio = [path for path in audio_paths if not by_hash.get(descriptors[path]["sha256"])]
    remaining_audio = [p for p in audio_candidates if p not in matched_audio]
    latest_audio = {unmatched_audio[0]: remaining_audio[0]} if len(unmatched_audio) == len(remaining_audio) == 1 else {}
    entries, resolved, names, writes = [], {}, set(), []
    for ordinal, (path, bindings) in enumerate(uses.items(), 1):
        descriptor = descriptors[path]
        raw = (source / path).read_bytes()
        if digest(raw) != descriptor["sha256"]:
            raise ValueError(f"Package resource hash differs: {path}")
        kind = descriptor.get("kind", "image")
        if kind == "image":
            key, original_name, encoded, animation = read_image(raw)
            name_candidates = by_name.get(normalized_name(original_name), [])
            local_candidates = [p for p in name_candidates if p in asset_originals]
            candidates = local_candidates or name_candidates
            exact = by_hash.get(key, [])
            chosen = candidates[0] if len(candidates) == 1 else (exact[0] if exact else None)
            data = chosen.read_bytes() if chosen else (encoded if encoded is not None else recover_gif(animation))
            suffix = (chosen.suffix if chosen else Path(original_name).suffix).lower()
            stem = friendly_stem(original_name)
            owners = {b["scriptId"] for b in bindings}
            folder = "images/" + (next(iter(owners)) if len(owners) == 1 else "shared")
        elif kind == "audio":
            playlist = next((p for p in playlists if path in p["tracks"]), None)
            number = playlist["tracks"].index(path) + 1 if playlist else ordinal
            stem = (playlist["playlistId"] if playlist else "single") + f"-{number:02}"
            exact = by_hash.get(descriptor["sha256"], [])
            chosen = latest_audio.get(path) or (exact[0] if exact else None)
            original_name = chosen.name if chosen else Path(path).name
            data = chosen.read_bytes() if chosen else raw
            suffix = (chosen.suffix if chosen else Path(path).suffix).lower()
            folder = "audio/" + (playlist["playlistId"] if playlist else "single")
        else:
            raise ValueError(f"Unsupported referenced source: {kind}")
        resource_id = kind + "-" + stem
        base, count = resource_id, 1
        while resource_id in names:
            count += 1
            resource_id = base + f"-{count}"
        names.add(resource_id)
        filename = resource_id.removeprefix(kind + "-") + suffix
        relative = folder + "/" + filename
        target = destination / relative
        if target.exists() and target.read_bytes() != data:
            raise ValueError(f"Preserving existing file: {target}")
        entries.append({"id": resource_id, "kind": kind, "source": relative,
                        "originalName": original_name, "bindings": bindings})
        resolved[path] = resource_id
        writes.append((target, data))
    for playlist in playlists:
        playlist["tracks"] = [resolved[p] for p in playlist["tracks"]]
    # Validate every entry before publishing any of this asset's files. An
    # existing source index always prevents an accidental reset on later runs.
    for target, data in writes:
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists():
            target.write_bytes(data)
    index = {"format": "WallpaperHUD.AssetResourceSources", "version": 1, "assetId": manifest["assetId"],
             "resources": entries, "playlists": playlists}
    destination.mkdir(parents=True, exist_ok=True)
    index_path.write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    data = source_data(source, index)
    (destination / "data.json").write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    custom = destination.parent / "custom"
    custom.mkdir(parents=True, exist_ok=True)
    (custom / ".gitkeep").touch(exist_ok=True)
    return {"asset": slug, "images": sum(e["kind"] == "image" for e in entries),
            "audio": sum(e["kind"] == "audio" for e in entries), "copied": len(writes)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--asset", action="append")
    args = parser.parse_args()
    project = args.project_root.resolve()
    originals = sorted(p for p in (project / "@Resources").rglob("*") if p.is_file())
    originals += sorted(p for p in (project / "content/assets").glob("*/authoring/resources/**/*") if p.is_file())
    by_hash, by_name = defaultdict(list), defaultdict(list)
    for path in originals:
        by_hash[digest(path.read_bytes())].append(path)
        by_name[normalized_name(path.name)].append(path)
    slugs = args.asset or sorted(p.name for p in (project / "content/assets").iterdir()
                                if (p / "revisions/r1.dev.40/manifest.json").is_file())
    results = [initialize(project, slug, originals, by_hash, by_name) for slug in slugs]
    print(json.dumps(results, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
