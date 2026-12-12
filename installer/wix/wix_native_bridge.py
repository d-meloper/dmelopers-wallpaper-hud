"""Translate WiX 7 single-cabinet requests to Microsoft MakeCab in the real cwd."""

from pathlib import Path
import os
import re
import runpy
import stat
import subprocess
import sys
import tempfile

environment = runpy.run_path(str(Path(__file__).resolve().with_name("release_environment.py")))


TOKEN = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}")
PATH_PART = re.compile(r"[A-Za-z0-9_. -]+")
DOS_DEVICE = re.compile(r"(?:CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])", re.IGNORECASE)
MAX_FILES = 4096
MAX_LINE = 131072


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def ordinary(path, directory):
    info = path.lstat()
    require(not (getattr(info, "st_file_attributes", 0) & 0x400), f"Reparse point is outside the build contract: {path}")
    require(stat.S_ISDIR(info.st_mode) if directory else stat.S_ISREG(info.st_mode), f"Path has unexpected type: {path}")


def real_root():
    root = Path.cwd()
    for directory in [*reversed(root.parents), root]:
        ordinary(directory, directory=True)
    return root


def relative_path(root, supplied, output=False):
    path = Path(supplied)
    require(path.is_absolute() or not path.anchor, "Drive-relative cabinet paths are unsupported")
    require(".." not in path.parts, "Parent traversal is not a cabinet input")
    relative = ((root / path) if not path.is_absolute() else path).relative_to(root)
    require(bool(relative.parts), "Expected a file path")
    # The MSI binder uses a leading '#' on the output filename for an embedded stream.
    name_without_marker = relative.name.removeprefix("#") if output else relative.name
    for name in (*relative.parts[:-1], name_without_marker):
        require(PATH_PART.fullmatch(name) and name[-1] not in ". " and not DOS_DEVICE.fullmatch(name.split(".")[0]),
                f"Only ordinary ASCII member paths under the real cwd can be passed to MakeCab: {relative}")
    for directory in reversed(relative.parents):
        ordinary(root / directory, directory=True)
    if output:
        require(relative.suffix.casefold() == ".cab" and TOKEN.fullmatch(name_without_marker), "Invalid cabinet output name")
        require(not os.path.lexists(root / relative), "Cabinet output already exists")
    else:
        ordinary(root / relative, directory=False)
    return relative


def read_line(stream):
    raw = stream.readline(MAX_LINE + 1)
    require(bool(raw) and len(raw) <= MAX_LINE and raw.endswith(b"\n"), "Incomplete or oversized WiX cabinet protocol line")
    return raw[:-1].removesuffix(b"\r").decode("utf-8", errors="strict")


def read_members(root, stream, count):
    require(read_line(stream) == ":", "Unexpected WiX standard-input preamble")
    names = set()
    result = []
    for _ in range(count):
        row = read_line(stream).split("\t")
        require(len(row) in (2, 6), "WiX member must contain path, token, and optional MSI hash words")
        source, token = row[:2]
        require(TOKEN.fullmatch(token) and not DOS_DEVICE.fullmatch(token.split(".")[0]) and token[-1] != "." and token.casefold() not in names,
                f"Invalid or duplicate cabinet member token: {token}")
        for word in row[2:]:
            require(re.fullmatch(r"-?(?:0|[1-9][0-9]{0,9})", word) and -(2**31) <= int(word) < 2**31, "Invalid MSI hash word")
        result.append((relative_path(root, source), token))
        names.add(token.casefold())
    require(read_line(stream) == "", "Unexpected trailing WiX cabinet data")
    return result


def cabinet_directives(scratch, name, members, compression):
    # MakeCab's .ddf reader is ANSI. All directives and paths are constrained to
    # ASCII within the process's actual, potentially Unicode working directory.
    result = [
        ".OPTION EXPLICIT",
        ".Set Cabinet=ON",
        f".Set Compress={'OFF' if compression == 0 else 'ON'}",
        ".Set MaxCabinetSize=0",
        ".Set MaxDiskSize=0",
        f'.Set CabinetNameTemplate="{name}"',
        f'.Set DiskDirectoryTemplate="{scratch}"',
        f'.Set RptFileName="{scratch / "makecab.rpt"}"',
        f'.Set InfFileName="{scratch / "makecab.inf"}"',
    ]
    if compression in (1, 2, 3):
        memory = {1: 15, 2: 18, 3: 21}[compression]
        result += [".Set CompressionType=LZX", f".Set CompressionMemory={memory}"]
    elif compression == 4:
        result += [".Set CompressionType=MSZIP"]
    result.extend(f'"{source}" "{token}"' for source, token in members)
    return "\r\n".join(result) + "\r\n"


def create_cabinet(root, output, members, compression):
    makecab = Path(os.environ["HUD_WIX_MAKECAB"])
    require(makecab == environment["windows_system_directory"]() / "makecab.exe", "Expected the Windows system MakeCab executable")
    ordinary(makecab, directory=False)
    with tempfile.TemporaryDirectory(prefix=".wix-cab-", dir=root) as temporary:
        scratch = Path(temporary).relative_to(root)
        directive_file = scratch / "cabinet.ddf"
        (root / directive_file).write_bytes(cabinet_directives(scratch, output.name, members, compression).encode("ascii"))
        process = subprocess.run([str(makecab), "/F", str(directive_file)], cwd=root, stdin=subprocess.DEVNULL,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=900, check=False,
                                 env=environment["windows_tool_environment"](Path(".")))
        if process.returncode != 0:
            sys.stderr.buffer.write(process.stdout)
            raise ValueError(f"MakeCab failed with status {process.returncode}")
        created = root / scratch / output.name
        ordinary(created, directory=False)
        with created.open("rb") as stream:
            require(stream.read(4) == b"MSCF", "MakeCab did not produce a CAB archive")
        created.rename(root / output)


def main(args, stream):
    require(len(args) == 6 and args[0] == "smartcab", "Expected the WiX 7 smartcab argument vector")
    output_arg, compression_arg, count_arg, split_size, folder_threshold = args[1:]
    require(all(re.fullmatch(r"(?:0|[1-9][0-9]{0,9})", field) for field in (compression_arg, count_arg, split_size, folder_threshold)),
            "Cabinet compression and size inputs must be unsigned decimal integers")
    compression = int(compression_arg)
    count = int(count_arg)
    require(0 <= compression <= 4 and 0 < count <= MAX_FILES and split_size == "0" and folder_threshold == "0",
            "Only populated, single-cabinet WiX requests without split thresholds are supported")
    root = real_root()
    output = relative_path(root, output_arg, output=True)
    members = read_members(root, stream, count)
    create_cabinet(root, output, members, compression)
    print(f"{output.name}\t{output.name}\t{members[0][1]}", flush=True)


if __name__ == "__main__":
    try:
        require(sys.flags.isolated and sys.flags.no_site and sys.dont_write_bytecode, "Run the cabinet bridge with Python -I -S -B")
        main(sys.argv[1:], sys.stdin.buffer)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        print(f"Wallpaper HUD WiX cabinet bridge: {error}", file=sys.stderr)
        sys.exit(1)
