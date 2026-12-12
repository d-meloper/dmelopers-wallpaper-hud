"""Verify Studio layout authoring and package round trips with temporary profiles."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import uuid
import zipfile


SLOT_PREFAB_ID = "bubble-slot"


def write_json(path: Path, value: dict) -> None:
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")


def read_json(path: Path) -> dict:
    return json.loads(path.read_bytes())


def fixture_layout() -> dict:
    return {
        "format": "WallpaperHUD.ObjectEditorLayouts",
        "version": 1,
        "prefabs": {
            SLOT_PREFAB_ID: {
                "editor": [{
                    "id": "slot-mixed",
                    "title": {"ko-KR": "슬롯 설정", "en-US": "Slot settings"},
                    "icon": "package",
                    "items": [
                        {"row": [{"field": "object.x"}, {"field": "object.y"}]},
                        {"divider": True},
                        {"action": "image.preview"},
                        {"field": "item.name"},
                        {"action": "slot.empty"},
                        {"action": "slot.createItem"},
                        {"action": "image.openAdjustment"},
                    ],
                }, {
                    "id": "slot-image",
                    "title": {"ko-KR": "슬롯 이미지", "en-US": "Slot image"},
                    "items": [
                        {"group": "image.basic", "target": "slot"},
                        {"group": "transform.size", "target": "slot"},
                    ],
                }],
                "imageAdjustment": [{
                    "id": "adjustment",
                    "title": {"ko-KR": "이미지 조정", "en-US": "Image adjustment"},
                    "items": [
                        {"action": "image.adjustment.preview"},
                        {"field": "image.offsetX", "hidden": True},
                        {"field": "image.scale"},
                        {"action": "image.adjustment.reset"},
                    ],
                }],
                "resetFields": ["image.offsetX", "image.scale"],
            }
        },
    }


def exercise(studio: Path, repository: Path, directory: Path) -> dict:
    studio_copy = directory / studio.name
    shutil.copy2(studio, studio_copy)
    shutil.copy2(repository / "CMakeLists.txt", directory)
    source_contract = directory / "contracts/content/source.json"
    source_contract.parent.mkdir(parents=True)
    shutil.copy2(repository / source_contract.relative_to(directory), source_contract)
    source = directory / "content/assets/sponge-hud/revisions/r1.dev.40"
    shutil.copytree(repository / source.relative_to(directory), source)
    default_resources = directory / "@AssetResources/sponge-hud/default"
    shutil.copytree(repository / default_resources.relative_to(directory), default_resources)
    original = read_json(source / "manifest.json")
    asset_id = original["assetId"]
    revision = original["devRevision"]
    profile = directory / "author"
    consumer = directory / "consumer"
    steps: list[dict] = []

    def command(owner: Path, action: str, *, success: bool = True, **fields) -> dict:
        request_id = uuid.uuid4().hex
        request = directory / f"{request_id}.request.json"
        response = directory / f"{request_id}.response.json"
        write_json(request, {"action": action, "requestId": request_id, **fields})
        process = subprocess.run(
            [
                str(studio_copy), "--command-file", str(request), "--command-result",
                str(response), "--probe-state-file", str(owner / "probe-state.bin"),
            ],
            cwd=directory,
            creationflags=subprocess.CREATE_NO_WINDOW,
            capture_output=True,
            timeout=90,
            check=False,
        )
        assert response.is_file(), (action, process.returncode, process.stderr)
        result = read_json(response)
        assert result["requestId"] == request_id and result["terminal"] is True, result
        assert result["ok"] is success and (process.returncode == 0) is success, (action, result)
        steps.append({"action": action, "ok": success, "profile": owner.name})
        return result

    command(profile, "asset.importSource", path=str(source))
    opened = command(profile, "asset.openForEditing", id=asset_id, decision="discard")
    scene = opened["snapshot"]["scene"]
    context = {"assetId": asset_id, "sceneId": scene["sceneId"], "expectedGeneration": scene["generation"]}
    document = fixture_layout()
    layout_file = directory / "배치 😶.json"
    write_json(layout_file, document)

    state_file = profile / "probe-state.bin"
    before = state_file.read_bytes()
    stale_context = {**context, "expectedGeneration": int(scene["generation"]) + 1}
    command(profile, "asset.editorLayouts.apply", success=False, path=str(layout_file), **stale_context)
    assert state_file.read_bytes() == before, "Stale apply must preserve the saved scene"

    bad_file = directory / "bad-layout.json"
    invalid = fixture_layout()
    invalid["prefabs"]["unknown-prefab"] = invalid["prefabs"].pop(SLOT_PREFAB_ID)
    write_json(bad_file, invalid)
    command(profile, "asset.editorLayouts.apply", success=False, path=str(bad_file), **context)
    assert state_file.read_bytes() == before, "Unknown prefab must preserve the saved scene"

    for index in (0, 1):
        duplicate = fixture_layout()
        items = duplicate["prefabs"][SLOT_PREFAB_ID]["editor"][1]["items"]
        items.insert(index, {"action": "image.preview", "target": "slot"})
        write_json(bad_file, duplicate)
        command(profile, "asset.editorLayouts.apply", success=False, path=str(bad_file), **context)
        assert state_file.read_bytes() == before, "A duplicated scoped image preview must preserve the saved scene"

    applied = command(profile, "asset.editorLayouts.apply", path=str(layout_file), **context)
    assert applied["operation"]["durable"] is True
    command(profile, "studio.saveCurrent")
    assert read_json(source / "object-editor-layouts.json") == document
    command(profile, "asset.openForEditing", id=asset_id, decision="discard")
    output = directory / "layout.hudasset"
    command(profile, "asset.exportLocal", id=asset_id, devRevision=revision, path=str(output))
    with zipfile.ZipFile(output) as package:
        manifest = json.loads(package.read("manifest.json"))
        assert manifest["assetId"] == asset_id and manifest["devRevision"] == revision
        layout_member = manifest["objectEditorLayouts"]["path"]
        assert layout_member == "object-editor-layouts.json"
        layout_bytes = package.read(layout_member)
        assert json.loads(layout_bytes) == document
        assert hashlib.sha256(layout_bytes).hexdigest() == manifest["objectEditorLayouts"]["sha256"]
        capabilities = manifest["contentContract"]["requirements"]["requiredCapabilities"]
        assert "asset-object-editor-layouts" in capabilities
        assert "public-object-group-prefab" in capabilities
        assert manifest["hash"] != original["hash"], "Layout must be part of the package identity"
        tampered = directory / "tampered.hudasset"
        with zipfile.ZipFile(tampered, "w") as modified:
            for name in package.namelist():
                content = package.read(name)
                if name == layout_member:
                    content = content.replace(b'"Slot settings"', b'"Changed settings"')
                    assert content != layout_bytes
                modified.writestr(name, content)

    command(consumer, "asset.importLocal", success=False, path=str(tampered))
    command(consumer, "asset.importLocal", path=str(output))
    reopened = command(consumer, "asset.openForEditing", id=asset_id, decision="discard")
    reexport = directory / "layout-roundtrip.hudasset"
    command(consumer, "asset.exportLocal", id=asset_id, devRevision=revision, path=str(reexport))
    with zipfile.ZipFile(reexport) as package:
        roundtrip = json.loads(package.read("manifest.json"))
        assert roundtrip["hash"] == manifest["hash"]
        assert roundtrip["objectEditorLayouts"] == manifest["objectEditorLayouts"]
        assert json.loads(package.read(layout_member)) == document

    cleared_file = directory / "clear-layouts.json"
    write_json(cleared_file, {**document, "prefabs": {}})
    reopened_scene = reopened["snapshot"]["scene"]
    command(
        consumer, "asset.editorLayouts.apply", assetId=asset_id, path=str(cleared_file),
        sceneId=reopened_scene["sceneId"], expectedGeneration=reopened_scene["generation"],
    )
    command(consumer, "studio.saveCurrent")
    assert not (source / layout_member).exists()
    cleared = directory / "layout-cleared.hudasset"
    command(consumer, "asset.exportLocal", id=asset_id, devRevision=revision, path=str(cleared))
    with zipfile.ZipFile(cleared) as package:
        cleared_manifest = json.loads(package.read("manifest.json"))
        assert layout_member not in package.namelist()
        assert "objectEditorLayouts" not in cleared_manifest
        assert "asset-object-editor-layouts" not in cleared_manifest["contentContract"]["requirements"]["requiredCapabilities"]
        assert "public-object-group-prefab" in cleared_manifest["contentContract"]["requirements"]["requiredCapabilities"]

    return {"studioSha256": hashlib.sha256(studio.read_bytes()).hexdigest(), "steps": steps}


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: python tests/object_editor_layout_package_tests.py <studio-executable>")
    studio_executable = Path(sys.argv[1]).resolve(strict=True)
    repo = Path(__file__).resolve().parents[1]
    fixture_parent = (repo / "out").resolve()
    assert fixture_parent.is_relative_to(repo), "The fixture parent must belong to this checkout"
    fixture_parent.mkdir(exist_ok=True)
    fixture_path = Path(tempfile.mkdtemp(prefix="editor-layout-", dir=fixture_parent)).resolve(strict=True)
    assert fixture_path.parent == fixture_parent and fixture_path.name.startswith("editor-layout-")
    try:
        print(json.dumps(exercise(studio_executable, repo, fixture_path), ensure_ascii=False, indent=2))
    finally:
        assert fixture_path.resolve(strict=True) == fixture_path, "The temporary fixture must not be redirected"
        shutil.rmtree("\\\\?\\" + str(fixture_path))
