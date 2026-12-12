"""Capture only the typed held-geometry consumer closure and exact function.

This does not execute/build Probe or change product source. The generated excerpt
is byte-identical function text inside a test namespace wrapper.
"""
from pathlib import Path
import hashlib
import json
import posixpath
import re
import shutil
import sys

sys.stdout.reconfigure(encoding="utf-8")
repo = Path.cwd()
task = repo / ".cache/hud-feature-workflow/rect-outline-compact-implementation-20261117"
base = task / "worker3/native-v2/source"
initial = task / "initial-boundary/before"
ready = task / "worker2/retained-offscreen-05/ready.json"
assert hashlib.sha256(ready.read_bytes()).hexdigest() == "b3b18f0f4d8fa9a4b8dba421a21b4ed3f53f7f9651dcfdbbd1b62592503849a7"
record = json.loads(ready.read_text(encoding="utf-8"))
controller = Path(record["source"]["snapshot"])
raw = controller.read_bytes()
assert hashlib.sha256(raw).hexdigest() == "1a1dbe654bd4ec3c46b601b66c1d6d35b1cb96226fc4d7291a945605476490dc"
text = raw.decode("utf-8")
start = text.index("std::optional<Geometry> retainedPresentationGeometry(")
opening = text.index("{", start)
depth = 1
end = opening + 1
while depth:
    if text[end] == "{":
        depth += 1
    elif text[end] == "}":
        depth -= 1
    end += 1
function = text[start:end]
probe = task / "worker2/staged-04/source/src/native/image_probe.cpp"
probe_raw = probe.read_bytes()
probe_text = probe_raw.decode("utf-8")
call = "retainedPresentationGeometry(part.item,binding,displayed,screen_)"
assert probe_text.count(call) == 1
out = task / "worker3/held-v1"
assert not out.exists(), "preserve the prior capture"
source = out / "source"
project = out / "project"
todo = ["src/native/group_outline.hpp", "src/native/presentation_frame_cache.hpp"]
seen = {}
while todo:
    relative = posixpath.normpath(todo.pop())
    if relative in seen:
        continue
    origin = base / relative
    if not origin.is_file():
        origin = initial / relative
    assert origin.is_file(), relative
    data = origin.read_bytes()
    seen[relative] = {"path": relative, "sha256": hashlib.sha256(data).hexdigest(),
                      "bytes": len(data), "origin": str(origin)}
    for include in re.findall(r'^\s*#\s*include\s*"([^"\n]+)"', data.decode("utf-8-sig"), re.M):
        candidates = [posixpath.normpath(str(Path(relative).parent / include).replace("\\", "/")),
                      "src/" + include, "src/native/" + include, "src/third_party/" + include]
        found = next((p for p in candidates if (base / p).is_file() or (initial / p).is_file()), None)
        assert found, (relative, include)
        todo.append(found)
for relative, item in seen.items():
    destination = source / relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(item["origin"], destination)
    destination.chmod(0o444)
fixtures = ["tests/rect_outline_raster_tests.cpp"] + [str(p.relative_to(repo)).replace("\\", "/")
    for p in (repo / "tests/rect_outline_rendering_harness").glob("*")
    if p.is_file() and p.suffix in (".cpp", ".hpp", ".txt")]
fixture_inputs = []
for relative in fixtures:
    destination = project / relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(repo / relative, destination)
    data = destination.read_bytes()
    fixture_inputs.append({"path": relative, "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data)})
    destination.chmod(0o444)
generated = out / "generated/retained_geometry_excerpt.hpp"
generated.parent.mkdir(parents=True)
generated.write_text("#pragma once\nnamespace hud { namespace {\n" + function + "\n} }\n", encoding="utf-8")
generated.chmod(0o444)
packet = {"sourceRoot": str(source), "projectRoot": str(project / "tests/rect_outline_rendering_harness"),
          "sources": [v for k, v in sorted(seen.items())], "fixture": fixture_inputs,
          "controller": {"path": str(controller), "sha256": hashlib.sha256(raw).hexdigest(),
                         "firstLine": text[:start].count("\n") + 1, "lastLine": text[:end].count("\n") + 1,
                         "functionSha256": hashlib.sha256(function.encode("utf-8")).hexdigest()},
          "generated": {"path": str(generated), "sha256": hashlib.sha256(generated.read_bytes()).hexdigest()},
          "actualProbeCallerSourceOnly": {"path": str(probe), "sha256": hashlib.sha256(probe_raw).hexdigest(),
                                         "line": probe_text[:probe_text.index(call)].count("\n") + 1,
                                         "call": call, "compiledOrExecuted": False},
          "scope": "exact extracted function + actual typed Binding/current RenderItem + independent projected-corner oracle; no full Probe PASS",
          "execution": "not started"}
manifest = out / "inputs.json"
manifest.write_text(json.dumps(packet, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
print(json.dumps({"manifest": str(manifest), "sha256": hashlib.sha256(manifest.read_bytes()).hexdigest(),
                  "sourceFiles": len(seen), "controllerRange": [packet["controller"]["firstLine"], packet["controller"]["lastLine"]]}, ensure_ascii=False))
