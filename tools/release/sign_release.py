"""Sign frozen HUD release inputs with a purpose-specific DPAPI CurrentUser key."""

import argparse
import base64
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
import subprocess
import sys
import tempfile


PURPOSES = ("app", "content", "app-test", "content-test")
DIGEST = re.compile(r"[0-9a-f]{64}\Z")
SECRET = re.compile(rb"Private:\s*\(Keep it secret!\)\s*([A-Za-z0-9+/=]+)")
PUBLIC = re.compile(rb"Public:\s*([A-Za-z0-9+/=]+)")
TAURI_NODE_LAUNCHER = (
    'const [addon, ...args] = process.argv.slice(1); '
    'require(addon).run(args, "tauri", error => { if (error) process.exitCode = 1; });'
)


class SigningError(RuntimeError):
    pass


def require(condition, message):
    if not condition:
        raise SigningError(message)


def checked_path(path):
    path = path.absolute()
    require(".." not in path.parts, "Signing paths may not contain parent traversal.")
    for parent in (path, *path.parents):
        try:
            info = parent.lstat()
        except FileNotFoundError:
            continue
        require(not stat.S_ISLNK(info.st_mode) and not (getattr(info, "st_file_attributes", 0) & 0x400),
                "Signing paths may not use links or reparse points.")
    return path


def file_digest(path):
    with checked_path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require_digest(path, digest):
    require(DIGEST.fullmatch(digest) and file_digest(path) == digest, "A signing input differs from its approved SHA-256.")


class Blob(ctypes.Structure):
    _fields_ = [("length", wintypes.DWORD), ("data", ctypes.POINTER(ctypes.c_ubyte))]


def protected(data, purpose, decrypt=False):
    require(os.name == "nt", "Windows DPAPI CurrentUser is required.")
    source = ctypes.create_string_buffer(data)
    separation = ctypes.create_string_buffer(("DMeloper.WallpaperHUD.Signing.v1/" + purpose).encode("ascii"))
    incoming = Blob(len(data), ctypes.cast(source, ctypes.POINTER(ctypes.c_ubyte)))
    entropy = Blob(len(separation) - 1, ctypes.cast(separation, ctypes.POINTER(ctypes.c_ubyte)))
    output = Blob()
    api = ctypes.WinDLL("crypt32", use_last_error=True)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.LocalFree.argtypes = [ctypes.c_void_p]
    kernel.LocalFree.restype = ctypes.c_void_p
    operation = api.CryptUnprotectData if decrypt else api.CryptProtectData
    operation.argtypes = [
        ctypes.POINTER(Blob), ctypes.c_void_p, ctypes.POINTER(Blob), ctypes.c_void_p,
        ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(Blob)
    ]
    operation.restype = wintypes.BOOL
    try:
        require(operation(ctypes.byref(incoming), None, ctypes.byref(entropy), None,
                          None, 1, ctypes.byref(output)), "DPAPI could not access this user's protected signing key.")
        return ctypes.string_at(output.data, output.length)
    finally:
        if output.data:
            ctypes.memset(output.data, 0, output.length)
            kernel.LocalFree(output.data)
        ctypes.memset(source, 0, len(source))


def key_path(purpose):
    require(os.name == "nt" and os.environ.get("LOCALAPPDATA"), "Windows LocalAppData is unavailable.")
    return checked_path(Path(os.environ["LOCALAPPDATA"]) / "DMeloper" / "WallpaperHUD-Publisher" / (purpose + ".dpapi"))


def public_body(encoded):
    try:
        decoded = base64.b64decode(encoded, validate=True).decode("ascii").splitlines()
        body = decoded[-1].strip()
        raw = base64.b64decode(body, validate=True)
    except (binascii.Error, UnicodeDecodeError, IndexError):
        raise SigningError("The signer returned an invalid public key.") from None
    require(len(body) == 56 and len(raw) == 42 and raw[:2] == b"Ed", "Invalid Minisign public key.")
    return body


def record(path, purpose):
    try:
        with checked_path(path).open("rb") as stream:
            sealed = stream.read(8193)
        require(0 < len(sealed) <= 8192, "Invalid protected signing record length.")
        key = json.loads(protected(sealed, purpose, decrypt=True))
        require(set(key) == {"purpose", "privateKey", "publicKey"} and key["purpose"] == purpose and
                isinstance(key["privateKey"], str) and 0 < len(key["privateKey"]) <= 4096 and
                isinstance(key["publicKey"], str) and len(key["publicKey"]) == 56,
                "Invalid protected signing record.")
        return key
    except (ValueError, TypeError, OSError):
        raise SigningError("The protected signing record is unavailable or malformed.") from None


def ensure_distinct(purpose, body):
    for other in PURPOSES:
        if other != purpose and key_path(other).exists():
            require(record(key_path(other), other)["publicKey"] != body, "Signing purposes must use separate keys.")


def signing_environment(cwd):
    windows = ctypes.create_unicode_buffer(32768)
    get_windows = ctypes.WinDLL("kernel32", use_last_error=True).GetSystemWindowsDirectoryW
    get_windows.argtypes = [wintypes.LPWSTR, wintypes.UINT]
    get_windows.restype = wintypes.UINT
    require(0 < get_windows(windows, len(windows)) < len(windows), "Windows system directory is unavailable.")
    return {"SystemRoot": windows.value, "WINDIR": windows.value,
            "PATH": str(Path(windows.value) / "System32"), "TEMP": str(cwd), "TMP": str(cwd), "CI": "true"}


def invoke(command, cwd, args, private_key=None):
    env = signing_environment(cwd)
    if private_key is not None:
        env["TAURI_SIGNING_PRIVATE_KEY"] = private_key
        env["TAURI_SIGNING_PRIVATE_KEY_PASSWORD"] = ""
    try:
        result = subprocess.run([*command, *args], cwd=cwd, env=env, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=300, check=False)
    except (OSError, subprocess.SubprocessError):
        raise SigningError("The signing tool did not finish.") from None
    require(result.returncode == 0, "The signing tool rejected the operation. Its raw output is private.")
    return result.stdout


def freeze_tool(source, digest, destination):
    require(DIGEST.fullmatch(digest), "Supply the signing tool's approved SHA-256.")
    with checked_path(source).open("rb") as input_file, destination.open("xb") as output_file:
        shutil.copyfileobj(input_file, output_file)
    require_digest(destination, digest)
    return str(destination)


def tauri_command(args, tools):
    suffix = args.tauri_cli.suffix.casefold()
    if suffix == ".exe":
        return [freeze_tool(args.tauri_cli, args.tauri_sha256, tools / "cargo-tauri.exe")]
    require(suffix == ".node" and args.node and args.node.suffix.casefold() == ".exe" and args.node_sha256,
            "Supply a pinned Tauri CLI executable or its native .node addon and a pinned Node executable.")
    addon = freeze_tool(args.tauri_cli, args.tauri_sha256, tools / "tauri.node")
    node = freeze_tool(args.node, args.node_sha256, tools / "node.exe")
    return [node, "-e", TAURI_NODE_LAUNCHER, "--", addon]


def provision(args):
    path = key_path(args.purpose)
    pending = path.with_suffix(".pending")
    if path.exists():
        require(not pending.exists(), "Two protected key records exist. Resolve the pending operation before signing.")
        return record(path, args.purpose)["publicKey"]
    if not pending.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        # The donor CLI returns the private key on its captured output when run
        # without a file argument. Keep plaintext inside this local process.
        with tempfile.TemporaryDirectory(prefix="hud-key-", dir=path.parent) as isolated:
            tools = Path(isolated)
            new_key = invoke(tauri_command(args, tools), tools, ["signer", "generate", "--ci"])
        secret = SECRET.search(new_key)
        public = PUBLIC.search(new_key)
        require(secret and public, "The signer returned an unrecognized key record.")
        body = public_body(public[1])
        ensure_distinct(args.purpose, body)
        value = {"purpose": args.purpose, "privateKey": secret[1].decode("ascii"), "publicKey": body}
        with checked_path(pending).open("xb") as stream:
            stream.write(protected(json.dumps(value, separators=(",", ":")).encode("ascii"), args.purpose))
            stream.flush()
            os.fsync(stream.fileno())
    saved = record(pending, args.purpose)
    ensure_distinct(args.purpose, saved["publicKey"])
    pending.rename(path)
    return saved["publicKey"]


def verify(verifier, payload, signature, public_key):
    with checked_path(signature).open("rb") as stream:
        check_signature_shape(stream.read(8193))
    # The Windows Minisign CLI can open ASCII relative arguments under a
    # Unicode working directory, even when its absolute path parser fails.
    directory = verifier.parent
    message = os.path.relpath(payload, directory) if payload.drive == directory.drive else str(payload)
    detached = os.path.relpath(signature, directory) if signature.drive == directory.drive else str(signature)
    invoke([str(verifier)], directory, ["-V", "-H", "-m", message, "-x", detached, "-P", public_key])


def check_signature_shape(raw):
    try:
        require(0 < len(raw) <= 8192, "Invalid Minisign sidecar length.")
        lines = raw.decode("ascii").splitlines()
        require(len(lines) == 4 and lines[0] == "untrusted comment: signature from tauri secret key" and
                re.fullmatch(r"trusted comment: timestamp:[0-9]{1,20}\tfile:payload", lines[2]),
                "The Minisign sidecar has unexpected public comments.")
        packet = base64.b64decode(lines[1], validate=True)
        global_signature = base64.b64decode(lines[3], validate=True)
        require(len(packet) == 74 and packet[:2] == b"ED" and len(global_signature) == 64,
                "The signer must produce a prehashed Minisign signature.")
    except (UnicodeDecodeError, binascii.Error):
        raise SigningError("Invalid Minisign sidecar.") from None


def sign(args):
    key = record(key_path(args.purpose), args.purpose)
    ensure_distinct(args.purpose, key["publicKey"])
    require(args.public_key == key["publicKey"], "The protected key does not match the approved public key.")
    payload = checked_path(args.input)
    signature = checked_path(args.output)
    require(payload != signature and signature.suffix == ".minisig", "Choose a distinct .minisig output.")
    require_digest(payload, args.sha256)
    require(args.minisign.suffix.casefold() == ".exe", "Supply a pinned Minisign executable.")
    with tempfile.TemporaryDirectory(prefix="hud-sign-", dir=signature.parent) as scratch:
        root = Path(scratch)
        tools = root / "tools"
        tools.mkdir()
        verifier = Path(freeze_tool(args.minisign, args.minisign_sha256, tools / "minisign.exe"))
        if signature.exists():
            verify(verifier, payload, signature, args.public_key)
            require_digest(payload, args.sha256)
            return signature
        copied = root / "payload"
        shutil.copyfile(payload, copied)
        require_digest(copied, args.sha256)
        invoke(tauri_command(args, tools), tools, ["signer", "sign", str(copied)], key["privateKey"])
        try:
            with checked_path(copied.with_suffix(".sig")).open("rb") as stream:
                encoded = stream.read(8193)
            require(0 < len(encoded) <= 8192, "Invalid signer sidecar length.")
            raw = base64.b64decode(encoded.strip(), validate=True)
        except (OSError, binascii.Error):
            raise SigningError("The signer did not produce a valid sidecar.") from None
        check_signature_shape(raw)
        staged = root / "signature.minisig"
        with staged.open("xb") as stream:
            stream.write(raw)
            stream.flush()
            os.fsync(stream.fileno())
        verify(verifier, copied, staged, args.public_key)
        require_digest(payload, args.sha256)
        staged.rename(signature)
        verify(verifier, payload, signature, args.public_key)
        require_digest(payload, args.sha256)
    return signature


def read_args():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    for name in ("status", "provision", "sign"):
        command = modes.add_parser(name)
        command.add_argument("--purpose", required=True, choices=PURPOSES)
        if name != "status":
            command.add_argument("--tauri-cli", required=True, type=Path)
            command.add_argument("--tauri-sha256", required=True)
            command.add_argument("--node", type=Path)
            command.add_argument("--node-sha256")
        if name == "sign":
            command.add_argument("--input", required=True, type=Path)
            command.add_argument("--sha256", required=True)
            command.add_argument("--output", required=True, type=Path)
            command.add_argument("--public-key", required=True)
            command.add_argument("--minisign", required=True, type=Path)
            command.add_argument("--minisign-sha256", required=True)
    return parser.parse_args()


def main():
    args = read_args()
    if args.mode == "status":
        path = key_path(args.purpose)
        body = record(path, args.purpose)["publicKey"] if path.exists() else None
        result = {"purpose": args.purpose, "publicKey": body, "pending": path.with_suffix(".pending").exists()}
    elif args.mode == "provision":
        result = {"purpose": args.purpose, "publicKey": provision(args)}
    else:
        sign(args)
        result = {"purpose": args.purpose, "status": "verified", "sha256": args.sha256}
    print(json.dumps(result))


if __name__ == "__main__":
    try:
        main()
    except (SigningError, OSError) as error:
        print(str(error) if isinstance(error, SigningError) else "The signing operation could not read or write a local file.",
              file=sys.stderr)
        raise SystemExit(1) from None
