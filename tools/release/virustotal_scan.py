"""Exact-byte VirusTotal verification of the final Wallpaper HUD installer.

Only the delivered setup executable is a target. Evidence is append-only raw
files outside the source checkout; cache pointers are disposable. A fresh,
completed analysis of the uploaded installer bytes with zero malicious and
zero suspicious verdicts and at least one conclusive engine is PASS. Named
engine absence, timeouts and unsupported formats stay raw diagnostics.

An upload POST is sent at most once per approved hash. Intent is saved before
the POST, the acknowledgement before polling, and a resumed analysis uses GET
only. Verification recomputes every verdict from retained raw bytes.
"""

from __future__ import annotations

import argparse
import base64
import binascii
import contextlib
import dataclasses
import datetime as dt
import email.utils
import hashlib
import json
import os
from pathlib import Path
import random
import re
import secrets
import stat
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from typing import Any, Callable, Iterable, Iterator, Mapping, Optional

REPO = Path(__file__).resolve().parents[2]
POLICY_PATH = REPO / "contracts" / "release" / "virustotal-policy.json"
CONTRACT = "wallpaper-hud-virustotal-scan-v1"
VT_CONTRACT = "virustotal-v3-raw-bounded-v1"
MANIFEST_KIND = "wallpaper-hud-virustotal-manifest"
REQUEST_KIND = "wallpaper-hud-virustotal-upload-request"
APPROVAL_KIND = "wallpaper-hud-virustotal-upload-approval"
PASS, FAIL, INCOMPLETE = "PASS", "FAIL", "INCOMPLETE"
VT_CATEGORIES = ("malicious", "suspicious", "harmless", "undetected", "timeout",
                 "confirmed-timeout", "failure", "type-unsupported")
CONCLUSIVE = ("malicious", "suspicious", "harmless", "undetected")
HTTP_FRAME_LIMIT = 64 * 1024
HTTP_CHUNK_BYTES = 1024 * 1024
MAX_WAIT_SECONDS = 60
SHA256 = re.compile(r"[0-9a-f]{64}")
DISCLOSURE = ("Uploading sends the exact installer bytes to VirusTotal, where the file and "
              "its analysis become visible to the public security ecosystem.")


class SecurityError(Exception):
    def __init__(self, code: str, detail: str, status: str = FAIL):
        super().__init__(f"{code}: {detail}")
        self.code, self.detail, self.status = code, detail, status


def _require(condition, code, detail, status=FAIL):
    if not condition:
        raise SecurityError(code, detail, status)


def _issue(error: SecurityError) -> dict[str, str]:
    return {"code": error.code, "detail": error.detail, "status": error.status}


def _status(values) -> str:
    values = list(values)
    return FAIL if FAIL in values else INCOMPLETE if any(v != PASS for v in values) or not values else PASS


# ---------------------------------------------------------------- json/time

def utc_now() -> dt.datetime:
    return dt.datetime.now(dt.timezone.utc)


def format_utc(value: dt.datetime) -> str:
    return value.astimezone(dt.timezone.utc).isoformat().replace("+00:00", "Z")


def parse_utc(value: object, field: str) -> dt.datetime:
    _require(isinstance(value, str) and value, "invalid-timestamp", f"{field} must be a UTC timestamp")
    try:
        parsed = dt.datetime.fromisoformat(value.replace("Z", "+00:00"))
    except ValueError as error:
        raise SecurityError("invalid-timestamp", f"{field} is malformed") from error
    _require(parsed.tzinfo is not None, "invalid-timestamp", f"{field} must include a timezone")
    return parsed.astimezone(dt.timezone.utc)


def canonical_json_bytes(value: object) -> bytes:
    return (json.dumps(value, ensure_ascii=True, sort_keys=True, separators=(",", ":")) + "\n").encode("utf-8")


def pretty_json_bytes(value: object) -> bytes:
    return (json.dumps(value, ensure_ascii=True, sort_keys=True, indent=2) + "\n").encode("utf-8")


def _unique_pairs(pairs):
    result = dict(pairs)
    _require(len(result) == len(pairs), "json-duplicate-key", "JSON object has duplicate keys")
    return result


def load_json_bytes(raw: bytes, what: str) -> dict[str, Any]:
    try:
        value = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=_unique_pairs)
    except (UnicodeError, ValueError) as error:
        raise SecurityError("json-read", f"{what} is not valid JSON") from error
    _require(isinstance(value, dict), "json-read", f"{what} must be a JSON object")
    return value


# --------------------------------------------------------------------- paths

def _display_path(path) -> Path:
    value = str(path)
    if os.name == "nt" and value.startswith("\\\\?\\"):
        value = "\\\\" + value[8:] if value.startswith("\\\\?\\UNC\\") else value[4:]
    return Path(value)


def _io_path(path) -> Path:
    """Extended-length spelling is only an I/O boundary; persisted names stay canonical."""
    path = _display_path(path)
    if os.name != "nt":
        return path
    value = str(path)
    _require(path.is_absolute() and "\x00" not in value and ".." not in path.parts and not value.startswith("\\\\.\\"),
             "evidence-path", "Absolute ordinary Windows path required")
    _require(all(len(part.encode("utf-16-le")) // 2 <= 255 for part in path.parts[1:])
             and len(value.encode("utf-16-le")) // 2 < 32700, "evidence-path-length",
             "Evidence path exceeds Windows filesystem bounds")
    return Path("\\\\?\\UNC\\" + value[2:] if value.startswith("\\\\") else "\\\\?\\" + value)


def _is_link(path: Path) -> bool:
    info = os.lstat(_io_path(path))
    return stat.S_ISLNK(info.st_mode) or bool(getattr(info, "st_file_attributes", 0) & 0x400)


def _within(parent: Path, child: Path) -> bool:
    try:
        Path(os.path.realpath(child)).relative_to(Path(os.path.realpath(parent)))
        return True
    except ValueError:
        return False


def _safe_path(path) -> Path:
    path = _display_path(path)
    _require(path.is_absolute(), "evidence-path", "Evidence paths must be absolute")
    _require(not _within(REPO, path), "evidence-path", "Security evidence must be outside source")
    for item in (path, *path.parents):
        if os.path.lexists(_io_path(item)):
            _require(not _is_link(item), "evidence-link", "Evidence cannot traverse a link or reparse point")
    return path


def sha256_file(path) -> tuple[str, int]:
    digest, size = hashlib.sha256(), 0
    with _io_path(path).open("rb") as stream:
        while chunk := stream.read(HTTP_CHUNK_BYTES):
            digest.update(chunk)
            size += len(chunk)
    return digest.hexdigest(), size


def _write_new(path: Path, data: bytes) -> None:
    with _io_path(path).open("xb") as stream:
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())


def _new_output(path) -> Path:
    path = _safe_path(Path(path).absolute())
    _require(not os.path.lexists(_io_path(path)), "output-exists", "Output must be a new immutable file")
    _require(_io_path(path.parent).is_dir(), "output-parent", "Output parent directory is missing")
    return path


# -------------------------------------------------------------------- policy

def load_policy(path: Path = POLICY_PATH) -> tuple[dict[str, Any], str]:
    raw = path.read_bytes()
    policy = load_json_bytes(raw, "policy")
    _require(policy.get("kind") == "wallpaper-hud-virustotal-policy" and policy.get("schema_version") == 1,
             "policy", "Unsupported VirusTotal policy")
    config = policy.get("virustotal")
    _require(isinstance(config, dict), "policy", "VirusTotal policy section is missing")
    for key in ("api_base_url", "api_key_environment_variable", "max_report_age_seconds", "allowed_clock_skew_seconds",
                "request_timeout_seconds", "poll_interval_seconds", "total_poll_deadline_seconds", "retry_limit",
                "initial_retry_backoff_seconds", "maximum_retry_delay_seconds", "minimum_conclusive_engine_count",
                "required_conclusive_engines", "maximum_engine_error_ratio", "direct_upload_limit_bytes",
                "maximum_upload_limit_bytes", "allowed_upload_host_suffixes"):
        _require(key in config, "policy", f"virustotal.{key} is missing")
    _require(str(config["api_base_url"]).startswith("https://"), "policy", "VirusTotal API must use TLS")
    _require(set(policy["release_kinds"]) == {"local-development", "official-public"}, "policy", "Unexpected release kinds")
    return policy, hashlib.sha256(canonical_json_bytes(policy)).hexdigest()


def _policy_check(policy, digest):
    _require(hashlib.sha256(canonical_json_bytes(policy)).hexdigest() == digest, "scan-policy",
             "Security policy digest differs from its content")


# ------------------------------------------------------------------ evidence

def _read_bytes(ref) -> bytes:
    _require(isinstance(ref, dict) and set(ref) == {"path", "sha256", "bytes"}, "evidence-reference", "Invalid raw evidence reference")
    _require(isinstance(ref["path"], str) and isinstance(ref["sha256"], str) and SHA256.fullmatch(ref["sha256"])
             and type(ref["bytes"]) is int and ref["bytes"] >= 0, "evidence-reference", "Invalid raw evidence identity")
    path = _safe_path(ref["path"])
    _require(_io_path(path).is_file() and _io_path(path).stat().st_size <= 32 * 1024 * 1024, "evidence-file",
             "Raw evidence is missing or oversized")
    raw = _io_path(path).read_bytes()
    _require(hashlib.sha256(raw).hexdigest() == ref["sha256"] and len(raw) == ref["bytes"], "evidence-drift",
             "Raw evidence bytes have changed")
    return raw


def _read(ref) -> dict[str, Any]:
    return load_json_bytes(_read_bytes(ref), "raw evidence")


def _file_ref(path) -> dict[str, Any]:
    path = _safe_path(Path(path).absolute())
    raw = _io_path(path).read_bytes()
    return {"path": str(path), "bytes": len(raw), "sha256": hashlib.sha256(raw).hexdigest()}


class Evidence:
    """`<cache>` holds disposable pointers; `<cache>-evidence` holds create-once raw files."""

    def __init__(self, cache_root):
        self.cache = _safe_path(Path(cache_root).absolute())
        self.root = _safe_path(self.cache.with_name(self.cache.name + "-evidence"))
        self.state = _safe_path(self.root / "state")
        for directory in (self.cache, self.root, self.state):
            _io_path(directory).mkdir(parents=True, exist_ok=True)
        self.refs: list[dict[str, Any]] = []

    def retain(self, label, value=None, *, raw=None):
        data = raw if raw is not None else pretty_json_bytes(value)
        path = self.root / (label + "-" + secrets.token_hex(16) + ".json")
        _write_new(path, data)
        ref = {"path": str(path), "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data)}
        self.refs.append(ref)
        return ref


@contextlib.contextmanager
def _cache_lock(directory: Path):
    # OS-owned locks are released on process death, so a crash never forces
    # removal of retained upload state to recover.
    path = _safe_path(directory / ".scan.lock")
    with _io_path(path).open("a+b") as stream:
        stream.seek(0, os.SEEK_END)
        if stream.tell() == 0:
            stream.write(b"0")
            stream.flush()
        stream.seek(0)
        try:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(stream.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            raise SecurityError("scan-busy", "This security cache is already in use", INCOMPLETE) from error
        try:
            yield
        finally:
            stream.seek(0)
            if os.name == "nt":
                msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(stream.fileno(), fcntl.LOCK_UN)


def _write_pointer(path: Path, value) -> None:
    _safe_path(path)
    temporary = path.with_name(path.name + "." + secrets.token_hex(8))
    try:
        _write_new(temporary, pretty_json_bytes(value))
        os.replace(_io_path(temporary), _io_path(path))
    finally:
        if _io_path(temporary).exists():
            _io_path(temporary).unlink()


def _identity(record):
    return {"kind": "file", "sha256": record["sha256"], "bytes": record["bytes"]}


def _fresh(timestamp, maximum, skew, current, code):
    observed = parse_utc(timestamp, code)
    _require(observed <= current + dt.timedelta(seconds=skew), code + "-future", "Evidence timestamp is in the future", INCOMPLETE)
    _require((current - observed).total_seconds() <= maximum, code + "-stale", "Evidence freshness has expired", INCOMPLETE)
    return observed


# ----------------------------------------------------------------- transport

@dataclasses.dataclass(frozen=True)
class HttpResponse:
    status: int
    headers: Mapping[str, str]
    body: bytes


class UrllibTransport:
    def __init__(self, *, maximum_response_bytes: int = 10 * 1024 * 1024):
        self.maximum_response_bytes = maximum_response_bytes

    def _read(self, response) -> bytes:
        data = response.read(self.maximum_response_bytes + 1)
        _require(len(data) <= self.maximum_response_bytes, "vt-response-size", "VirusTotal response exceeds the local limit", INCOMPLETE)
        return data

    def request(self, method, url, headers, *, data=None, content_length=None, timeout):
        request_headers = dict(headers)
        if content_length is not None:
            request_headers["Content-Length"] = str(content_length)
        request = urllib.request.Request(url, data=data, headers=request_headers, method=method)
        try:
            with urllib.request.urlopen(request, timeout=timeout) as response:
                return HttpResponse(int(response.status), {str(k).casefold(): str(v) for k, v in response.headers.items()},
                                    self._read(response))
        except urllib.error.HTTPError as error:
            return HttpResponse(int(error.code), {str(k).casefold(): str(v) for k, v in error.headers.items()},
                                self._read(error))
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            raise SecurityError("vt-network", "VirusTotal request did not complete", INCOMPLETE) from error


class MultipartFileBody:
    def __init__(self, stream, filename: str, file_size: int, boundary: str):
        self.stream, self.file_size = stream, file_size
        ascii_name = "".join(c if 32 <= ord(c) < 127 and c not in {'"', "\\"} else "_" for c in filename)
        self.prefix = (f"--{boundary}\r\n"
                       f'Content-Disposition: form-data; name="file"; filename="{ascii_name}"; '
                       f"filename*=UTF-8''{urllib.parse.quote(filename, safe='')}\r\n"
                       "Content-Type: application/octet-stream\r\n\r\n").encode("ascii")
        self.suffix = f"\r\n--{boundary}--\r\n".encode("ascii")
        self.content_length = len(self.prefix) + file_size + len(self.suffix)

    def __iter__(self) -> Iterator[bytes]:
        yield self.prefix
        self.stream.seek(0)
        remaining = self.file_size
        while remaining:
            chunk = self.stream.read(min(HTTP_CHUNK_BYTES, remaining))
            _require(bool(chunk), "vt-upload-stream", "frozen upload stream ended unexpectedly", INCOMPLETE)
            remaining -= len(chunk)
            yield chunk
        _require(not self.stream.read(1), "vt-upload-stream", "frozen upload stream exceeds its approved size", INCOMPLETE)
        yield self.suffix


def copy_frozen_upload_bytes(path, record, destination) -> None:
    """Freeze exactly the approved bytes once; the same stream is the only thing uploaded."""
    before = _io_path(path).stat()
    _require(_io_path(path).is_file() and not _is_link(Path(path)), "non-regular-file", "Upload input must be a regular file")
    _require(before.st_size == record["bytes"], "artifact-drift", "Installer size no longer matches the frozen manifest")
    digest, size = hashlib.sha256(), 0
    with _io_path(path).open("rb") as source:
        while chunk := source.read(HTTP_CHUNK_BYTES):
            destination.write(chunk)
            digest.update(chunk)
            size += len(chunk)
            _require(size <= record["bytes"], "artifact-drift", "Installer grew beyond the frozen manifest")
    destination.flush()
    os.fsync(destination.fileno())
    after = _io_path(path).stat()
    _require(size == before.st_size == after.st_size and before.st_mtime_ns == after.st_mtime_ns, "artifact-mutated",
             "Installer changed while its upload bytes were frozen")
    _require(digest.hexdigest() == record["sha256"], "artifact-drift", "Upload bytes do not match the frozen manifest")
    destination.seek(0)


def retry_after_seconds(value: Optional[str], now: dt.datetime) -> Optional[float]:
    if not value:
        return None
    try:
        return max(0.0, float(value))
    except ValueError:
        pass
    try:
        parsed = email.utils.parsedate_to_datetime(value)
    except (TypeError, ValueError, OverflowError):
        return None
    if parsed.tzinfo is None:
        parsed = parsed.replace(tzinfo=dt.timezone.utc)
    return max(0.0, (parsed.astimezone(dt.timezone.utc) - now).total_seconds())


class DeadlineTransport:
    """Bound a whole request in a disposable child that alone owns the connection.

    Killing the child closes the socket even during a trickling response or a
    blocked upload write. The API key travels over stdin, never argv/env/files.
    """

    def __init__(self, maximum_response_bytes=10 * 1024 * 1024):
        self.maximum_response_bytes = maximum_response_bytes

    def _spawn(self):
        environment = {k: os.environ[k] for k in ("SystemRoot", "WINDIR", "TEMP", "TMP") if k in os.environ}
        return subprocess.Popen([sys.executable, "-B", "-s", "-X", "utf8", str(Path(__file__).resolve()), "--http-worker"],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=environment,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

    def request(self, method, url, headers, *, data=None, content_length=None, timeout):
        _require(timeout > 0, "vt-request-deadline", "The HTTP request deadline has expired", INCOMPLETE)
        deadline = time.monotonic() + timeout
        metadata = canonical_json_bytes({"method": method, "url": url, "headers": dict(headers),
                                         "content_length": content_length, "timeout": timeout,
                                         "maximum_response_bytes": self.maximum_response_bytes,
                                         "proxies": urllib.request.getproxies()})
        _require(len(metadata) <= HTTP_FRAME_LIMIT, "vt-request-frame", "HTTP request metadata exceeds its limit", INCOMPLETE)
        try:
            process = self._spawn()
        except OSError as error:
            raise SecurityError("vt-worker-start", "Unable to start the isolated HTTP transport", INCOMPLETE) from error
        received, writer_errors = [], []

        def write_request():
            try:
                process.stdin.write(metadata)
                sent = 0
                for chunk in (() if data is None else data):
                    _require(isinstance(chunk, bytes), "vt-upload-stream", "Upload stream yielded invalid bytes", INCOMPLETE)
                    sent += len(chunk)
                    _require(type(content_length) is int and sent <= content_length, "vt-upload-stream",
                             "Upload stream exceeds its expected length", INCOMPLETE)
                    for offset in range(0, len(chunk), HTTP_CHUNK_BYTES):
                        process.stdin.write(chunk[offset:offset + HTTP_CHUNK_BYTES])
                _require(sent == (content_length or 0), "vt-upload-stream", "Upload stream ended before its expected length", INCOMPLETE)
                process.stdin.close()
            except Exception as error:  # a server may reject the body before reading it; the response decides
                writer_errors.append(error)

        def read_response():
            try:
                line = process.stdout.readline(HTTP_FRAME_LIMIT + 1)
                _require(line.endswith(b"\n") and len(line) <= HTTP_FRAME_LIMIT, "vt-worker-frame",
                         "HTTP worker response metadata is incomplete", INCOMPLETE)
                frame = json.loads(line)
                if isinstance(frame, dict) and "error" in frame:
                    raise SecurityError(frame["error"]["code"], frame["error"]["detail"], INCOMPLETE)
                _require(isinstance(frame, dict) and type(frame.get("status")) is int and isinstance(frame.get("headers"), dict)
                         and type(frame.get("bytes")) is int and 0 <= frame["bytes"] <= self.maximum_response_bytes,
                         "vt-worker-frame", "HTTP worker response identity is invalid", INCOMPLETE)
                body = process.stdout.read(frame["bytes"])
                _require(len(body) == frame["bytes"] and process.stdout.read(1) == b"", "vt-worker-frame",
                         "HTTP worker response body is incomplete or oversized", INCOMPLETE)
                received.append(HttpResponse(frame["status"], frame["headers"], body))
            except Exception as error:
                received.append(error)

        writer = threading.Thread(target=write_request, daemon=True)
        reader = threading.Thread(target=read_response, daemon=True)
        writer.start()
        reader.start()
        timed_out = False
        try:
            try:
                process.wait(timeout=max(0, deadline - time.monotonic()))
                timed_out = time.monotonic() > deadline
            except subprocess.TimeoutExpired:
                timed_out = True
            if timed_out:
                process.kill()
                process.wait()
            writer.join(timeout=1)
            reader.join(timeout=1)
            _require(not timed_out, "vt-request-deadline", "The HTTP request exceeded its absolute deadline", INCOMPLETE)
            _require(not writer.is_alive() and not reader.is_alive(), "vt-worker-stream", "The HTTP worker stream did not finish", INCOMPLETE)
            _require(process.returncode == 0 and received, "vt-worker-exit", "The HTTP worker exited without a complete response", INCOMPLETE)
            outcome = received[0]
            if isinstance(outcome, SecurityError):
                raise outcome
            _require(isinstance(outcome, HttpResponse), "vt-worker-frame", "The HTTP worker returned an invalid response", INCOMPLETE)
            if writer_errors and not isinstance(writer_errors[0], BrokenPipeError):
                raise SecurityError("vt-upload-stream", "The upload stream did not finish", INCOMPLETE)
            return outcome
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if not writer.is_alive():
                with contextlib.suppress(OSError, ValueError):
                    process.stdin.close()
            if not reader.is_alive():
                with contextlib.suppress(OSError, ValueError):
                    process.stdout.close()


def _http_worker(source, destination, transport_factory=UrllibTransport) -> int:
    try:
        line = source.readline(HTTP_FRAME_LIMIT + 1)
        _require(line.endswith(b"\n") and len(line) <= HTTP_FRAME_LIMIT, "vt-worker-input", "HTTP worker input metadata is invalid", INCOMPLETE)
        request = json.loads(line)
        length = request["content_length"]
        _require(length is None or type(length) is int and length >= 0, "vt-worker-input", "HTTP worker body length is invalid", INCOMPLETE)

        def body():
            remaining = length
            while remaining:
                chunk = source.read(min(HTTP_CHUNK_BYTES, remaining))
                _require(bool(chunk), "vt-upload-stream", "HTTP worker upload stream ended early", INCOMPLETE)
                remaining -= len(chunk)
                yield chunk

        transport = transport_factory(maximum_response_bytes=request["maximum_response_bytes"])
        if transport_factory is UrllibTransport:
            # Keep the parent's proxy routing without inheriting proxy credentials from the environment.
            urllib.request.install_opener(urllib.request.build_opener(urllib.request.ProxyHandler(request.get("proxies", {}))))
        response = transport.request(request["method"], request["url"], request["headers"],
                                     data=body() if length is not None else None, content_length=length,
                                     timeout=request["timeout"])
        frame = canonical_json_bytes({"status": response.status, "headers": dict(response.headers), "bytes": len(response.body)})
        _require(len(frame) <= HTTP_FRAME_LIMIT, "vt-worker-frame", "HTTP response headers exceed the local limit", INCOMPLETE)
        destination.write(frame)
        destination.write(response.body)
    except SecurityError as error:
        destination.write(canonical_json_bytes({"error": _issue(error)}))
    except Exception:
        destination.write(canonical_json_bytes({"error": {"code": "vt-worker-error", "status": INCOMPLETE,
                                                          "detail": "The isolated HTTP request did not complete"}}))
    destination.flush()
    return 0


# -------------------------------------------------------------------- client

class Client:
    def __init__(self, policy, api_key: str, *, transport=None):
        _require(bool(api_key), "vt-api-key", "VirusTotal API key is missing", INCOMPLETE)
        self.config = policy["virustotal"]
        self.api_key = api_key
        self.transport = transport or UrllibTransport()

    def headers(self) -> dict[str, str]:
        return {"Accept": "application/json", "x-apikey": self.api_key, "User-Agent": "wallpaper-hud-release-security/1"}

    def api_url(self, suffix: str) -> str:
        return str(self.config["api_base_url"]).rstrip("/") + "/" + suffix.lstrip("/")

    @staticmethod
    def json_body(response: HttpResponse) -> dict[str, Any]:
        try:
            value = json.loads(response.body.decode("utf-8"))
        except (UnicodeError, json.JSONDecodeError) as error:
            raise SecurityError("vt-malformed-json", "VirusTotal returned malformed JSON", INCOMPLETE) from error
        _require(isinstance(value, dict), "vt-malformed-json", "VirusTotal response root is not an object", INCOMPLETE)
        return value

    def validate_upload_url(self, url: str) -> None:
        parsed = urllib.parse.urlparse(url)
        _require(parsed.scheme == "https" and parsed.hostname and not parsed.username and not parsed.password,
                 "vt-upload-url", "VirusTotal upload URL failed the TLS host contract")
        host = parsed.hostname.casefold()
        _require(any(host == s.casefold() or host.endswith("." + s.casefold()) for s in self.config["allowed_upload_host_suffixes"]),
                 "vt-upload-url", "VirusTotal upload URL host is not approved")


class Budget:
    def __init__(self, seconds, now, sleeper):
        _require(isinstance(seconds, (int, float)) and not isinstance(seconds, bool) and 0 <= seconds <= MAX_WAIT_SECONDS,
                 "vt-budget", "External wait budget must be between zero and 60 seconds")
        self.seconds, self.now, self.sleeper = seconds, now, sleeper
        self.wall, self.started = time.monotonic(), now()

    def remaining(self) -> float:
        return max(0.0, self.seconds - max(time.monotonic() - self.wall, (self.now() - self.started).total_seconds()))

    def check(self) -> float:
        remaining = self.remaining()
        _require(remaining > 0, "vt-pending", "External wait budget reached; resume this candidate later", INCOMPLETE)
        return remaining

    def sleep(self, delay: float) -> None:
        _require(delay < self.check(), "vt-pending", "Next retry or poll exceeds the remaining wait budget", INCOMPLETE)
        self.sleeper(delay)


class Session:
    """One shared deadline; POST is single-attempt (including 429), GET retries are bounded."""

    def __init__(self, client, evidence, now, wait_seconds, sleeper=time.sleep):
        self.client, self.evidence, self.now = client, evidence, now
        self.transport = (DeadlineTransport(client.transport.maximum_response_bytes)
                          if type(client.transport) is UrllibTransport else client.transport)
        self.budget = Budget(wait_seconds, now, sleeper)
        self.calls = 0

    def request(self, method, suffix, *, url=None, data=None, content_length=None, content_type=None, accepted=(200,)):
        route = "upload" if method == "POST" else suffix
        config, attempts = self.client.config, 0
        while True:
            timeout = min(float(config["request_timeout_seconds"]), self.budget.check())
            headers = self.client.headers()
            if content_type:
                headers["Content-Type"] = content_type
            response = None
            try:
                self.calls += 1
                response = self.transport.request(method, url or self.client.api_url(suffix), headers, data=data,
                                                  content_length=content_length, timeout=timeout)
                body_ref = self.evidence.retain("vt-body", raw=response.body)
                ref = self.evidence.retain("vt-http", {"kind": "vt-http", "method": method, "route": route,
                                                       "status": response.status, "observed_at_utc": format_utc(self.now()),
                                                       "body_ref": body_ref})
            except SecurityError as error:
                self.evidence.retain("vt-transport-error", {"kind": "vt-error", "method": method, "route": route,
                                                            "observed_at_utc": format_utc(self.now()), "issue": _issue(error)})
                if method != "GET" or attempts >= int(config["retry_limit"]):
                    raise
            else:
                if response.status in accepted:
                    return self.client.json_body(response), ref
                _require(response.status not in {401, 403}, "vt-credential", "VirusTotal rejected credentials or permissions")
                if method != "GET" or (response.status != 429 and not 500 <= response.status <= 599):
                    raise SecurityError("vt-http", f"VirusTotal returned blocking HTTP status {response.status}", INCOMPLETE)
                _require(attempts < int(config["retry_limit"]), "vt-retry-limit", "VirusTotal read retry limit reached", INCOMPLETE)
            delay = retry_after_seconds(response.headers.get("retry-after") if response else None, self.now())
            if delay is None:
                delay = float(config["initial_retry_backoff_seconds"]) * 2 ** attempts
            _require(delay <= float(config["maximum_retry_delay_seconds"]), "vt-retry-delay", "Provider retry delay exceeds policy", INCOMPLETE)
            self.budget.sleep(delay)
            attempts += 1


# ------------------------------------------------- report normalisation/verdict

def evaluate_vt_stats(analysis_time, stats, config, now) -> dict[str, Any]:
    if analysis_time is None:
        return {"status": INCOMPLETE, "issues": [{"code": "vt-analysis-time", "detail": "VirusTotal analysis timestamp is missing"}]}
    issues: list[dict[str, str]] = []
    if analysis_time > now + dt.timedelta(seconds=int(config["allowed_clock_skew_seconds"])):
        issues.append({"code": "vt-future-time", "detail": "VirusTotal analysis timestamp is too far in the future"})
    if now - analysis_time > dt.timedelta(seconds=int(config["max_report_age_seconds"])):
        issues.append({"code": "vt-stale", "detail": "VirusTotal analysis is older than policy allows"})
    if int(stats.get("malicious", 0)) > 0:
        issues.append({"code": "vt-malicious", "detail": "one or more engines returned malicious"})
    if int(stats.get("suspicious", 0)) > 0:
        issues.append({"code": "vt-suspicious", "detail": "one or more engines returned suspicious"})
    conclusive = sum(int(stats.get(c, 0)) for c in CONCLUSIVE)
    errors = sum(int(stats.get(c, 0)) for c in ("timeout", "confirmed-timeout", "failure", "type-unsupported"))
    if conclusive == 0:
        issues.append({"code": "vt-no-conclusive-results", "detail": "VirusTotal has no conclusive engine result"})
    elif conclusive < int(config["minimum_conclusive_engine_count"]):
        issues.append({"code": "vt-engine-participation", "detail": "VirusTotal engine participation is below policy"})
    if conclusive + errors and errors / (conclusive + errors) > float(config["maximum_engine_error_ratio"]):
        issues.append({"code": "vt-engine-errors", "detail": "VirusTotal engine error ratio exceeds policy"})
    if any(i["code"] in {"vt-malicious", "vt-suspicious"} for i in issues):
        status = FAIL
    else:
        status = INCOMPLETE if issues else PASS
    return {"status": status, "issues": issues}


def engine_coverage_issues(results, stats, config) -> list[dict[str, str]]:
    if not isinstance(results, list):
        return [{"code": "vt-engine-coverage", "detail": "engine verdicts are missing"}]
    by_name: dict[str, str] = {}
    counted = {c: 0 for c in VT_CATEGORIES}
    for item in results:
        name, category = (item.get("engine_name"), item.get("category")) if isinstance(item, dict) else (None, None)
        if (not isinstance(name, str) or not name.strip() or name != name.strip()
                or name.casefold() in by_name or category not in VT_CATEGORIES):
            return [{"code": "vt-engine-identity", "detail": "engine identities are missing, invalid or duplicated"}]
        by_name[name.casefold()] = category
        counted[category] += 1
    if counted != dict(stats):
        return [{"code": "vt-stats-results-mismatch", "detail": "stats differ from the distinct engine verdicts"}]
    return [{"code": "vt-required-engine", "detail": f"{name} has no conclusive verdict"}
            for name in config["required_conclusive_engines"] if by_name.get(name.casefold()) not in CONCLUSIVE]


def normalize_vt_file_report(response, record, source, analysis_id, config, now) -> dict[str, Any]:
    data = response.get("data")
    _require(isinstance(data, dict) and data.get("type") == "file" and data.get("id") == record["sha256"],
             "vt-file-identity", "VirusTotal file object does not match the local SHA-256", INCOMPLETE)
    attributes = data.get("attributes")
    _require(isinstance(attributes, dict), "vt-file-schema", "VirusTotal file attributes are missing", INCOMPLETE)
    _require(attributes.get("sha256") in (None, record["sha256"]), "vt-file-identity",
             "VirusTotal sha256 attribute does not match the local artifact")
    _require(attributes.get("size") in (None, record["bytes"]), "vt-file-size", "VirusTotal file size does not match the local artifact")
    timestamp, analysis_time = attributes.get("last_analysis_date"), None
    if isinstance(timestamp, int) and not isinstance(timestamp, bool):
        with contextlib.suppress(OverflowError, OSError, ValueError):
            analysis_time = dt.datetime.fromtimestamp(timestamp, tz=dt.timezone.utc)
    raw_stats, raw_results = attributes.get("last_analysis_stats"), attributes.get("last_analysis_results")
    if not isinstance(raw_stats, dict) or not isinstance(raw_results, dict):
        raw_stats, raw_results = {}, {}
    stats: dict[str, int] = {}
    for category in VT_CATEGORIES:
        value = raw_stats.get(category, 0)
        _require(isinstance(value, int) and not isinstance(value, bool) and value >= 0, "vt-stats",
                 "VirusTotal analysis stats are malformed", INCOMPLETE)
        stats[category] = value
    engines: list[dict[str, Any]] = []
    for key, raw in raw_results.items():
        _require(isinstance(key, str) and isinstance(raw, dict), "vt-engine-results", "VirusTotal engine results are malformed", INCOMPLETE)
        _require(raw.get("category") in VT_CATEGORIES, "vt-engine-category", "VirusTotal returned an unknown engine category", INCOMPLETE)
        text = lambda name: raw.get(name) if isinstance(raw.get(name), str) else None
        engines.append({"engine_name": text("engine_name") or key, "category": raw["category"], "result": text("result"),
                        "method": text("method"), "engine_version": text("engine_version"), "engine_update": text("engine_update")})
    engines.sort(key=lambda item: str(item["engine_name"]).casefold())
    counted = {c: 0 for c in VT_CATEGORIES}
    for item in engines:
        counted[item["category"]] += 1
    _require(counted == stats, "vt-stats-results-mismatch", "VirusTotal stats do not match its engine result set", INCOMPLETE)
    evaluation = evaluate_vt_stats(analysis_time, stats, config, now)
    evaluation["issues"].extend(engine_coverage_issues(engines, stats, config))
    if evaluation["issues"] and evaluation["status"] == PASS:
        evaluation["status"] = INCOMPLETE
    return {"artifact_name": record["logical_name"], "artifact_sha256": record["sha256"], "source": source,
            "status": evaluation["status"], "analysis_id": analysis_id,
            "analysis_utc": format_utc(analysis_time) if analysis_time else None,
            "analysis_age_seconds": max(0, int((now - analysis_time).total_seconds())) if analysis_time else None,
            "stats": stats, "engine_results": engines,
            "detections": [e for e in engines if e["category"] in {"malicious", "suspicious"}],
            "provider_web_url": f"https://www.virustotal.com/gui/file/{record['sha256']}/detection",
            "issues": evaluation["issues"]}


# ------------------------------------------------------- upload approval/state

def _approval_artifacts(records) -> list[dict[str, Any]]:
    _require(isinstance(records, (list, tuple)) and records, "artifact-records", "artifact record set must be a nonempty array")
    normalized = []
    for item in records:
        _require(isinstance(item, Mapping) and isinstance(item.get("logical_name"), str) and item["logical_name"]
                 and type(item.get("bytes")) is int and item["bytes"] > 0 and isinstance(item.get("sha256"), str)
                 and SHA256.fullmatch(item["sha256"]), "artifact-records", "artifact record is malformed")
        normalized.append({"logical_name": item["logical_name"], "bytes": item["bytes"], "sha256": item["sha256"]})
    return sorted(normalized, key=lambda item: item["logical_name"].casefold())


def validate_upload_approval(path, manifest, *, now=utc_now) -> dict[str, Any]:
    raw = _io_path(path).read_bytes()
    approval = load_json_bytes(raw, "upload approval")
    required = {"schema_version", "kind", "action", "approval_id", "approved_by", "approved_at_utc", "expires_at_utc",
                "candidate_id", "source_commit", "public_disclosure_acknowledged", "artifacts", "protected_record_reference"}
    _require(set(approval) == required, "upload-approval-schema", "Upload approval fields do not match the supported schema")
    _require(approval["schema_version"] == 1 and approval["kind"] == APPROVAL_KIND and approval["action"] == "virustotal-public-upload",
             "upload-approval-schema", "Unsupported upload approval")
    _require(approval["public_disclosure_acknowledged"] is True, "upload-approval-disclosure", "Public disclosure was not acknowledged")
    for field in ("approval_id", "approved_by", "protected_record_reference"):
        _require(isinstance(approval[field], str) and approval[field], "upload-approval-schema", f"Approval {field} is required")
    approved, expires, current = (parse_utc(approval["approved_at_utc"], "approved_at_utc"),
                                  parse_utc(approval["expires_at_utc"], "expires_at_utc"), now())
    _require(approved <= current + dt.timedelta(minutes=5) and expires > current and expires > approved,
             "upload-approval-time", "Upload approval is not currently valid")
    _require(approval["candidate_id"] == manifest["candidate_id"], "upload-approval-candidate", "Approval candidate ID does not match")
    _require(approval["source_commit"] == manifest["source"]["commit"], "upload-approval-source", "Approval source commit does not match")
    _require(isinstance(approval["artifacts"], list) and all(isinstance(a, dict) and set(a) == {"logical_name", "bytes", "sha256"}
                                                              for a in approval["artifacts"])
             and _approval_artifacts(approval["artifacts"]) == _approval_artifacts(manifest["virustotal_targets"]),
             "upload-approval-artifacts", "Approval artifact set does not match the frozen installer")
    return {"approval_id": approval["approval_id"], "approval_record_sha256": hashlib.sha256(raw).hexdigest(),
            "expires_at_utc": format_utc(expires)}


def standing_upload_approval(policy, manifest, evidence, now) -> Optional[dict[str, Any]]:
    """Materialize a recorded owner standing decision into an exact-bytes approval.

    Disabled until the owner records a decision reference in the policy; the
    resulting file still binds this candidate, source commit and installer hash.
    """
    standing = policy["upload_authorization"]["standing_installer_only"]
    if not standing["enabled"] or not standing["decision_reference"] or len(manifest["virustotal_targets"]) != 1:
        return None
    instant = now()
    return evidence.retain("standing-upload-authorization", {
        "schema_version": 1, "kind": APPROVAL_KIND, "action": "virustotal-public-upload",
        "approval_id": str(uuid.uuid4()), "approved_by": "owner-standing",
        "approved_at_utc": format_utc(instant), "expires_at_utc": format_utc(instant + dt.timedelta(days=7)),
        "candidate_id": manifest["candidate_id"], "source_commit": manifest["source"]["commit"],
        "public_disclosure_acknowledged": True, "artifacts": _approval_artifacts(manifest["virustotal_targets"]),
        "protected_record_reference": standing["decision_reference"]})


LEDGER_ENV = "HUD_RELEASE_SECURITY_LEDGER"


def ledger_root() -> Path:
    """Cache-independent record of every exact submission; one claim per SHA-256 and size."""
    configured = os.environ.get(LEDGER_ENV)
    base = Path(configured) if configured else Path(os.environ.get("LOCALAPPDATA", "")) / "WallpaperHUD" / "release-security" / "upload-ledger"
    _require(base.is_absolute(), "vt-ledger", f"Set {LEDGER_ENV} to an absolute directory outside the source checkout")
    base = _safe_path(base)
    _io_path(base).mkdir(parents=True, exist_ok=True)
    return base


def _claim_ledger(record, manifest, approval_id, cache: Path, now) -> None:
    entry = ledger_root() / (record["sha256"] + "-" + str(record["bytes"]) + ".json")
    try:
        _write_new(entry, pretty_json_bytes({
            "kind": "vt-upload-ledger", "identity": _identity(record), "candidate_id": manifest["candidate_id"],
            "approval_id": approval_id, "cache_root": str(cache), "claimed_at_utc": format_utc(now())}))
    except FileExistsError as error:
        try:
            where = load_json_bytes(_io_path(entry).read_bytes(), "ledger").get("cache_root", "an earlier cache")
        except (SecurityError, OSError):
            where = "an earlier cache"
        raise SecurityError("vt-upload-ledger", "These exact bytes were already submitted; resume with the original "
                            f"--cache-root ({where}) instead of uploading again", INCOMPLETE) from error


def _http(ref, method, route):
    value = _read(ref)
    _require(value.get("kind") == "vt-http" and value.get("method") == method and value.get("route") == route,
             "vt-http-binding", "VT response request identity differs")
    return value, _read(value["body_ref"])


def _upload_intent(ref, record):
    intent = _read(ref)
    _require(intent.get("kind") == "vt-upload-intent" and intent.get("identity") == _identity(record), "vt-upload-proof",
             "Upload intent does not bind this file")
    _read_bytes(intent["approval"])
    started = parse_utc(intent["started_at_utc"], "upload start")
    validate_upload_approval(intent["approval"]["path"], intent["manifest"], now=lambda: started)
    _require(any(_identity(t) == _identity(record) for t in intent["manifest"]["virustotal_targets"]), "vt-upload-proof",
             "Upload approval does not cover this target")
    return started


def _local_upload_file(path, record):
    path = _safe_path(Path(path).absolute())
    _require(_io_path(path).is_file() and _io_path(path).stat().st_size == record["bytes"], "vt-upload-file",
             "Selected upload bytes are missing or differ in size")
    sha, md5, size = hashlib.sha256(), hashlib.md5(usedforsecurity=False), 0
    with _io_path(path).open("rb") as stream:
        while chunk := stream.read(HTTP_CHUNK_BYTES):
            sha.update(chunk)
            md5.update(chunk)
            size += len(chunk)
    _require(sha.hexdigest() == record["sha256"] and size == record["bytes"], "vt-upload-file",
             "Selected upload bytes differ from the approved target")
    return {"path": str(path), "sha256": sha.hexdigest(), "bytes": size}, md5.hexdigest()


def _upload_file_identity(ref, record):
    raw = _read(ref)
    _require(set(raw) == {"kind", "identity", "file", "md5"} and raw.get("kind") == "vt-upload-file-identity"
             and raw.get("identity") == _identity(record), "vt-upload-file", "Upload file identity differs")
    file, md5 = _local_upload_file(raw["file"]["path"], record)
    _require(raw["file"] == file and raw["md5"] == md5, "vt-upload-file", "Retained local upload file identity differs")
    return md5


def _analysis_identity(ack_id, body, record, file_identity=None):
    data = body.get("data", {})
    local_md5 = _upload_file_identity(file_identity, record) if file_identity is not None else None
    if data.get("id") == ack_id:
        return
    try:
        decoded = base64.b64decode(ack_id, validate=True).decode("ascii")
    except (ValueError, UnicodeError, binascii.Error) as error:
        raise SecurityError("vt-analysis-id", "VT analysis identity differs") from error
    match = re.fullmatch(r"([0-9a-f]{32}):([1-9][0-9]*)", decoded)
    _require(match is not None and file_identity is not None, "vt-analysis-id", "Unbound VT analysis ID representation differs")
    md5, timestamp = match.groups()
    attributes, meta = data.get("attributes", {}), body.get("meta", {}).get("file_info", {})
    _require(data.get("type") == "analysis" and data.get("id") == "f-" + record["sha256"] + "-" + timestamp
             and type(attributes.get("date")) is int and str(attributes["date"]) == timestamp
             and meta.get("sha256") == record["sha256"] and type(meta.get("size")) is int and meta["size"] == record["bytes"]
             and meta.get("md5") == md5 == local_md5, "vt-analysis-id",
             "VT canonical analysis ID is not bound to the selected file/date")


def _upload_provenance(upload, record):
    _require(isinstance(upload, dict), "vt-upload-proof", "Upload provenance is missing")
    started = _upload_intent(upload["intent"], record)
    ack, ack_body = _http(upload["ack"], "POST", "upload")
    analysis_id = ack_body.get("data", {}).get("id")
    _require(ack["status"] in {200, 201} and isinstance(analysis_id, str) and analysis_id, "vt-upload-proof",
             "Upload acknowledgement is invalid")
    analysis, body = _http(upload["analysis"], "GET", "analyses/" + urllib.parse.quote(analysis_id, safe=""))
    _require(analysis["status"] == 200 and body.get("data", {}).get("attributes", {}).get("status") == "completed",
             "vt-analysis-proof", "VT analysis is not confirmed completed")
    _analysis_identity(analysis_id, body, record, upload.get("file_identity"))
    _require(started <= parse_utc(ack.get("observed_at_utc"), "ack") <= parse_utc(analysis.get("observed_at_utc"), "analysis"),
             "vt-upload-order", "Upload evidence timestamps are out of order")
    return analysis_id, started


def _upload_proof(state):
    return {key: state[key] for key in ("intent", "ack", "analysis", "file_identity") if key in state}


def _upload_state(ref, record):
    state = _read(ref)
    _require(state.get("kind") == "vt-upload-state" and state.get("identity") == _identity(record)
             and state.get("phase") in {"intent", "acknowledged", "complete"}, "vt-upload-state",
             "Persisted upload state differs from this file")
    _upload_intent(state["intent"], record)
    if state["phase"] != "intent":
        ack, body = _http(state["ack"], "POST", "upload")
        _require(ack.get("status") in {200, 201} and isinstance(body.get("data", {}).get("id"), str) and body["data"]["id"],
                 "vt-upload-state", "Persisted upload has no valid acknowledgement")
    if state["phase"] == "complete":
        _upload_provenance(state, record)
        raw = _read(state["result"])
        _require(raw.get("kind") == "vt-observation" and raw.get("source") == "upload" and raw.get("identity") == _identity(record)
                 and raw.get("upload") == _upload_proof(state), "vt-upload-state", "Completed upload result differs from its provenance")
        _http(raw["http"], "GET", "files/" + record["sha256"])
    return state


def _observation(evidence, record, digest, now, http_ref, upload=None):
    return evidence.retain("vt-observation", {"kind": "vt-observation", "contract": VT_CONTRACT, "policy_sha256": digest,
                                              "identity": _identity(record), "observed_at_utc": format_utc(now()),
                                              "source": "upload" if upload else "hash-lookup", "http": http_ref,
                                              **({"upload": upload} if upload else {})})


def _vt(ref, record, policy, digest, current):
    raw = _read(ref)
    _require(raw.get("kind") == "vt-observation" and raw.get("contract") == VT_CONTRACT, "scan-contract", "Scanner evidence contract differs")
    _require(raw.get("policy_sha256") == digest and raw.get("identity") == _identity(record), "scan-binding",
             "Raw scan does not bind these exact bytes and policy")
    config = policy["virustotal"]
    _fresh(raw.get("observed_at_utc"), policy["evidence"]["report_max_age_seconds"], config["allowed_clock_skew_seconds"], current, "scan-report")
    _require(raw.get("source") in {"upload", "hash-lookup"}, "vt-source", "VT evidence source is invalid")
    response, body = _http(raw["http"], "GET", "files/" + record["sha256"])
    fetched = _fresh(response.get("observed_at_utc"), policy["evidence"]["report_max_age_seconds"],
                     config["allowed_clock_skew_seconds"], current, "vt-fetch")
    _require(fetched <= parse_utc(raw["observed_at_utc"], "VT observation"), "vt-observation-order",
             "VT observation predates its provider response")
    if response["status"] == 404:
        raise SecurityError("unknown-hash", "VirusTotal has no report for this SHA-256", INCOMPLETE)
    _require(response["status"] == 200, "vt-http-status", "VT file report was not successful", INCOMPLETE)
    analysis_id, started = _upload_provenance(raw.get("upload"), record) if raw["source"] == "upload" else (None, None)
    normalized = normalize_vt_file_report(body, record, raw["source"], analysis_id, config, current)
    if started is not None:
        _require(parse_utc(normalized["analysis_utc"], "VT analysis time") >= started - dt.timedelta(seconds=config["allowed_clock_skew_seconds"]),
                 "vt-upload-stale", "VT file report predates its upload", INCOMPLETE)
    return normalized


def _failure(record, error):
    return {"status": error.status, "issues": [_issue(error)], "artifact_name": record["logical_name"],
            "artifact_sha256": record["sha256"], "source": "hash-lookup", "analysis_id": None, "analysis_utc": None,
            "analysis_age_seconds": None, "stats": {c: 0 for c in VT_CATEGORIES}, "engine_results": [], "detections": [],
            "provider_web_url": "https://www.virustotal.com/gui/file/" + record["sha256"] + "/detection"}


# ----------------------------------------------------------- upload execution

def _resume_upload(session, record, state, save_state, evidence, digest, now, *, path=None):
    started = _upload_intent(state["intent"], record)
    _require(state.get("phase") in {"acknowledged", "complete"}, "vt-upload-ambiguous",
             "An upload intent exists without an acknowledgement; do not submit again", INCOMPLETE)
    ack, ack_body = _http(state["ack"], "POST", "upload")
    analysis_id = ack_body.get("data", {}).get("id")
    _require(ack["status"] in {200, 201} and isinstance(analysis_id, str) and analysis_id, "vt-analysis-id",
             "Persisted upload acknowledgement has no analysis ID", INCOMPLETE)
    if path is not None:
        file, md5 = _local_upload_file(path, record)
        state = {**state, "file_identity": evidence.retain("upload-file-identity", {
            "kind": "vt-upload-file-identity", "identity": _identity(record), "file": file, "md5": md5})}
    config = session.client.config
    while True:
        body, response_ref = session.request("GET", "analyses/" + urllib.parse.quote(analysis_id, safe=""))
        _analysis_identity(analysis_id, body, record, state.get("file_identity"))
        status = body.get("data", {}).get("attributes", {}).get("status")
        if status == "completed":
            state = {**state, "analysis": response_ref}
            save_state(state)
            break
        _require(status in {"queued", "in-progress"}, "vt-analysis-status", "VirusTotal returned an unknown analysis state", INCOMPLETE)
        session.budget.sleep(float(config["poll_interval_seconds"]))
    while True:
        body, response_ref = session.request("GET", "files/" + record["sha256"], accepted=(200, 404))
        if _read(response_ref)["status"] == 200:
            normalized = normalize_vt_file_report(body, record, "upload", analysis_id, config, now())
            stamp = normalized.get("analysis_utc")
            if stamp and parse_utc(stamp, "analysis") >= started - dt.timedelta(seconds=config["allowed_clock_skew_seconds"]):
                ref = _observation(evidence, record, digest, now, response_ref, _upload_proof(state))
                save_state({**state, "phase": "complete", "result": ref})
                return ref
        session.budget.sleep(float(config["poll_interval_seconds"]))


def _start_upload(session, policy, path, record, manifest, approval_path, confirmed, state, save_state, evidence, digest, now):
    if approval_path is None:
        ref = standing_upload_approval(policy, manifest, evidence, now)
        approval_path, confirmed = (Path(ref["path"]), True) if ref else (None, confirmed)
    _require(confirmed and approval_path is not None, "vt-upload-approval",
             "Exact upload approval and immediate public-upload confirmation are required", INCOMPLETE)
    summary = validate_upload_approval(approval_path, manifest, now=now)
    used = _safe_path(evidence.state / ("approval-" + hashlib.sha256(summary["approval_id"].encode()).hexdigest()
                                        + "-" + record["sha256"] + ".json"))
    config = session.client.config
    _require(record["bytes"] <= config["maximum_upload_limit_bytes"], "vt-upload-size", "Installer exceeds the upload limit")
    with tempfile.TemporaryFile() as frozen:
        copy_frozen_upload_bytes(path, record, frozen)
        url = session.client.api_url("files")
        if record["bytes"] > config["direct_upload_limit_bytes"]:
            body, _ = session.request("GET", "files/upload_url")
            url = body.get("data")
            _require(isinstance(url, str) and url, "vt-upload-url", "VirusTotal did not return an upload URL", INCOMPLETE)
        session.client.validate_upload_url(url)
        session.budget.check()
        _require(not _io_path(used).exists(), "vt-approval-consumed", "This approval already authorized a submission of these bytes")
        approval_ref = evidence.retain("upload-approval", raw=_io_path(approval_path).read_bytes())
        _require(validate_upload_approval(approval_ref["path"], manifest, now=now) == summary, "vt-approval-drift",
                 "Upload approval changed while being retained")
        intent_ref = evidence.retain("upload-intent", {"kind": "vt-upload-intent", "identity": _identity(record),
                                                       "started_at_utc": format_utc(now()), "approval": approval_ref,
                                                       "manifest": manifest})
        _claim_ledger(record, manifest, summary["approval_id"], evidence.cache, now)  # one claim per exact bytes, any cache
        _write_new(used, pretty_json_bytes({"intent": intent_ref}))
        state = {"phase": "intent", "intent": intent_ref}
        save_state(state)  # durable before any byte leaves this machine
        boundary = "----wallpaper-hud-" + secrets.token_hex(16)
        multipart = MultipartFileBody(frozen, Path(path).name, record["bytes"], boundary)
        body, response_ref = session.request("POST", "files", url=url, data=multipart, content_length=multipart.content_length,
                                             content_type="multipart/form-data; boundary=" + boundary, accepted=(200, 201))
        analysis_id = body.get("data", {}).get("id")
        _require(isinstance(analysis_id, str) and analysis_id, "vt-analysis-id",
                 "VT did not acknowledge an analysis ID; do not resubmit", INCOMPLETE)
        state = {**state, "phase": "acknowledged", "ack": response_ref}
        save_state(state)
    return _resume_upload(session, record, state, save_state, evidence, digest, now, path=path)


# ------------------------------------------------------------------ manifest

def _git(*args) -> str:
    return subprocess.run(["git", "-C", str(REPO), *args], check=True, capture_output=True, text=True).stdout


def prepare_manifest(installer: Path, receipt: Optional[Path], release_kind: Optional[str], policy, policy_sha256, output: Path):
    installer = _safe_path_input(installer)
    match = re.fullmatch(policy["installer"]["artifact_name_pattern"], installer.name)
    _require(match is not None, "installer-name", "Installer name is not the Wallpaper HUD setup executable")
    channel = "test" if match.group(1) else "official"
    kind = release_kind or ("official-public" if channel == "official" else "local-development")
    _require(kind in policy["release_kinds"], "release-kind", "Unknown release kind")
    sha256, size = sha256_file(installer)
    _require(0 < size <= policy["installer"]["maximum_bytes"], "installer-size", "Installer size is outside policy")
    receipt_ref = None
    if receipt is not None:
        receipt = _safe_path_input(receipt)
        data = load_json_bytes(_io_path(receipt).read_bytes(), "installer receipt")
        artifact = data.get("artifact", {})
        _require(artifact.get("name") == installer.name and artifact.get("sizeBytes") == size and artifact.get("sha256") == sha256
                 and data.get("version") == match.group(2),
                 "installer-receipt", "Receipt does not describe these exact installer bytes; regenerate it after signing")
        receipt_ref = {"sha256": hashlib.sha256(_io_path(receipt).read_bytes()).hexdigest(), "bytes": receipt.stat().st_size}
    commit = _git("rev-parse", "HEAD").strip()
    dirty = bool(_git("status", "--porcelain").strip())
    _require(not dirty or not policy["release_kinds"][kind]["requires_clean_source"], "source-dirty",
             "This release kind requires a clean, committed source tree")
    record = {"logical_name": installer.name, "bytes": size, "sha256": sha256}
    body = {"schema_version": 1, "kind": MANIFEST_KIND, "policy_sha256": policy_sha256, "release_kind": kind,
            "channel": channel, "version": match.group(2), "installer_path": str(installer),
            "source": {"commit": commit, "dirty": dirty}, "installer_receipt": receipt_ref,
            "virustotal_targets": [record]}
    manifest = {**body, "candidate_id": hashlib.sha256(canonical_json_bytes(body)).hexdigest()}
    _write_new(output, pretty_json_bytes(manifest))
    return manifest


def _safe_path_input(path) -> Path:
    path = Path(path).absolute()
    _require(".." not in path.parts and _io_path(path).is_file(), "input-path", f"Input file is missing: {path.name}")
    for item in (path, *path.parents):
        _require(not _is_link(item), "input-link", "Input cannot traverse a link or reparse point")
    return path


def load_manifest(path, policy, policy_sha256) -> dict[str, Any]:
    manifest = load_json_bytes(_io_path(Path(path).absolute()).read_bytes(), "manifest")
    body = {k: v for k, v in manifest.items() if k != "candidate_id"}
    _require(manifest.get("kind") == MANIFEST_KIND and manifest.get("schema_version") == 1
             and manifest.get("candidate_id") == hashlib.sha256(canonical_json_bytes(body)).hexdigest()
             and manifest.get("policy_sha256") == policy_sha256 and manifest.get("release_kind") in policy["release_kinds"],
             "manifest", "Manifest is invalid or was created under a different policy")
    _require(len(manifest["virustotal_targets"]) == 1, "manifest", "Exactly the final installer is the target")
    _approval_artifacts(manifest["virustotal_targets"])
    return manifest


def create_upload_request(manifest, output: Path) -> dict[str, Any]:
    request = {"schema_version": 1, "kind": REQUEST_KIND, "action": "virustotal-public-upload",
               "candidate_id": manifest["candidate_id"], "source_commit": manifest["source"]["commit"],
               "source_dirty": manifest["source"]["dirty"], "version": manifest["version"], "channel": manifest["channel"],
               "artifacts": _approval_artifacts(manifest["virustotal_targets"]), "disclosure": DISCLOSURE,
               "approval_kind": APPROVAL_KIND}
    _write_new(output, pretty_json_bytes(request))
    return request


# ---------------------------------------------------------------------- scan

def scan(manifest, installer: Path, policy, policy_sha256, cache_root, *, mode, approval_path=None, confirm_public_upload=False,
         transport=None, now=utc_now, wait_seconds=MAX_WAIT_SECONDS, sleeper=time.sleep):
    _policy_check(policy, policy_sha256)
    kind = policy["release_kinds"][manifest["release_kind"]]
    _require(mode in kind["allowed_virustotal_modes"], "vt-mode", f"{manifest['release_kind']} allows only {kind['allowed_virustotal_modes']}")
    record = dict(manifest["virustotal_targets"][0])
    _require(sha256_file(installer) == (record["sha256"], record["bytes"]), "scan-target-drift", "Installer differs from the frozen manifest")
    evidence = Evidence(cache_root)
    started, wall = now(), time.monotonic()
    metrics = {"network_calls": 0, "reused": 0, "new": 0}
    manifest_ref = evidence.retain("scan-manifest", {"kind": "scan-manifest", "contract": CONTRACT, "policy_sha256": policy_sha256,
                                                      "manifest": manifest, "mode": mode, "generated_at_utc": format_utc(started)})
    session = None

    def network():
        nonlocal session
        if session is None:
            client = Client(policy, os.environ.get(policy["virustotal"]["api_key_environment_variable"], ""), transport=transport)
            session = Session(client, evidence, now, wait_seconds, sleeper)
        return session

    item: dict[str, Any] = {"record": record, "virustotal": None}
    with _cache_lock(evidence.state):
        key = hashlib.sha256(canonical_json_bytes({"identity": _identity(record), "policy": policy_sha256,
                                                    "contract": CONTRACT, "vt": VT_CONTRACT})).hexdigest()
        pointer = _safe_path(evidence.cache / (key + ".json"))
        upload_pointer = _safe_path(evidence.state / ("upload-" + record["sha256"] + "-" + str(record["bytes"]) + ".json"))
        cache = {"kind": CONTRACT, "key": key}
        cache_error = upload_error = upload_ref = None
        if _io_path(pointer).exists():
            try:
                cache = load_json_bytes(_io_path(pointer).read_bytes(), "cache pointer")
                _require(cache.get("kind") == CONTRACT and cache.get("key") == key, "cache-contract", "Cache identity is invalid")
            except SecurityError as error:
                cache_error = error
        if _io_path(upload_pointer).exists():
            try:
                retained = load_json_bytes(_io_path(upload_pointer).read_bytes(), "upload pointer")
                _require(retained.get("kind") == "vt-upload-pointer" and retained.get("identity") == _identity(record),
                         "vt-upload-state", "Content-bound upload state is invalid")
                upload_ref = retained["state"]
                _upload_state(upload_ref, record)
                item["upload_state"] = upload_ref
            except (SecurityError, OSError, ValueError, KeyError, TypeError) as cause:
                upload_error = cause if isinstance(cause, SecurityError) else SecurityError("vt-upload-state", "Persisted upload state is malformed")
        elif cache.get("upload"):
            upload_error = SecurityError("vt-upload-state", "Content-bound upload state is missing")

        def save_upload(state):
            cache["upload"] = evidence.retain("upload-state", {"kind": "vt-upload-state", "identity": _identity(record), **state})
            _write_pointer(upload_pointer, {"kind": "vt-upload-pointer", "identity": _identity(record), "state": cache["upload"]})
            item["upload_state"] = cache["upload"]
            _write_pointer(pointer, cache)

        try:
            if cache_error:
                raise cache_error
            if upload_error:
                raise upload_error
            reused = None
            if cache.get("virustotal"):
                try:
                    verdict = _vt(cache["virustotal"], record, policy, policy_sha256, now())
                    expired = any(i["code"].endswith("-stale") for i in verdict["issues"])
                    if not expired and verdict["status"] in {PASS, FAIL} and verdict["source"] == "upload":
                        reused = cache["virustotal"]
                except SecurityError as error:
                    if not error.code.endswith("-stale") and error.code != "unknown-hash":
                        raise
            if reused:
                ref, metrics["reused"] = reused, 1
            else:
                metrics["new"] = 1
                state = _read(upload_ref) if upload_ref else None
                if state and state.get("phase") != "complete":
                    _require(state.get("phase") == "acknowledged", "vt-upload-ambiguous",
                             "An upload intent exists without an acknowledgement; do not submit again", INCOMPLETE)
                    ref = _resume_upload(network(), record, state, save_upload, evidence, policy_sha256, now, path=installer)
                else:
                    _, http_ref = network().request("GET", "files/" + record["sha256"], accepted=(200, 404))
                    proof = _upload_proof(state) if state else None
                    ref = _observation(evidence, record, policy_sha256, now, http_ref, proof)
                    if not proof and mode == "upload":
                        ref = _start_upload(network(), policy, installer, record, manifest, approval_path, confirm_public_upload,
                                            state, save_upload, evidence, policy_sha256, now)
            cache["virustotal"] = ref
            _write_pointer(pointer, cache)
            item["virustotal"] = ref
        except (SecurityError, OSError, ValueError, KeyError, TypeError) as cause:
            error = cause if isinstance(cause, SecurityError) else SecurityError("scan-evidence-invalid", "Scanner or cache evidence is malformed")
            item["virustotal_error"] = evidence.retain("scan-error", {
                "kind": "scan-error", "stage": "virustotal", "identity": _identity(record),
                "observed_at_utc": format_utc(now()), "issue": _issue(error),
                "exception": {"type": type(cause).__name__, "errno": getattr(cause, "errno", None)}})
        _require(sha256_file(installer) == (record["sha256"], record["bytes"]), "scan-target-drift", "The installer changed during inspection")
    result = {"schema_version": 1, "kind": CONTRACT, "policy_sha256": policy_sha256, "generated_at_utc": format_utc(now()),
              "manifest_evidence": manifest_ref, "target_evidence": [item], "evidence_refs": evidence.refs}
    result["evidence_refs"] = _evidence_closure(result)
    vt = _evaluate(result, [record], policy, policy_sha256, parse_utc(result["generated_at_utc"], "scan generated"))
    result["virustotal"] = vt
    metrics["network_calls"] = session.calls if session else 0
    metrics["elapsed_seconds"] = max(time.monotonic() - wall, (now() - started).total_seconds())
    result["metrics"] = metrics
    return result


def _evidence_closure(result):
    """List this run's raw files and every historical file reachable through typed references only."""
    references, seen, expanded = [], set(), set()

    def add(ref):
        key = canonical_json_bytes(ref)
        if key not in seen:
            _read_bytes(ref)
            references.append(ref)
            seen.add(key)

    def visit(ref, kind):
        add(ref)
        key = (canonical_json_bytes(ref), kind)
        if key in expanded:
            return
        expanded.add(key)
        raw = _read(ref)
        if kind == "http":
            add(raw["body_ref"])
        elif kind == "intent":
            add(raw["approval"])
        elif kind == "vt":
            visit(raw["http"], "http")
            if raw.get("source") == "upload":
                visit(raw["upload"]["intent"], "intent")
                for name in ("ack", "analysis"):
                    visit(raw["upload"][name], "http")
                if raw["upload"].get("file_identity"):
                    add(raw["upload"]["file_identity"])
        elif kind == "state":
            visit(raw["intent"], "intent")
            for name in ("ack", "analysis"):
                if raw.get(name):
                    visit(raw[name], "http")
            if raw.get("result"):
                visit(raw["result"], "vt")
            if raw.get("file_identity"):
                add(raw["file_identity"])

    for ref in result["evidence_refs"]:
        add(ref)
    add(result["manifest_evidence"])
    for item in result["target_evidence"]:
        if item.get("virustotal_error"):
            add(item["virustotal_error"])
        if item.get("virustotal"):
            visit(item["virustotal"], "vt")
        if item.get("upload_state"):
            visit(item["upload_state"], "state")
    return references


def _evaluate(result, records, policy, digest, current) -> dict[str, Any]:
    manifest = _read(result["manifest_evidence"])
    _require(manifest.get("kind") == "scan-manifest" and manifest.get("contract") == CONTRACT
             and manifest.get("policy_sha256") == digest, "scan-manifest", "Manifest evidence contract differs")
    _require(_approval_artifacts(records) == _approval_artifacts(manifest["manifest"]["virustotal_targets"]),
             "scan-targets", "Retained target set differs from the current manifest")
    items = result["target_evidence"]
    _require(isinstance(items, list) and len(items) == 1 and _approval_artifacts([i["record"] for i in items]) == _approval_artifacts(records),
             "scan-targets", "Scan evidence does not cover the installer exactly once")
    results, approvals, attempted, acknowledged = [], [], False, False
    for item in items:
        record = item["record"]
        try:
            if item.get("upload_state"):
                state = _upload_state(item["upload_state"], record)
                attempted, acknowledged = True, acknowledged or state["phase"] != "intent"
                approvals.append(_read(state["intent"])["approval"])
            if item.get("virustotal_error"):
                raw = _read(item["virustotal_error"])
                _require(raw.get("kind") == "scan-error" and raw.get("identity") == _identity(record), "scan-error-binding",
                         "Failure observation identity differs")
                issue = raw["issue"]
                raise SecurityError(issue["code"], issue["detail"], issue["status"] if issue["status"] in {FAIL, INCOMPLETE} else FAIL)
            _require(item.get("virustotal") is not None, "scan-missing", "A required scanner observation is absent", INCOMPLETE)
            verdict = _vt(item["virustotal"], record, policy, digest, current)
            if verdict["source"] != "upload":
                verdict = {**verdict, "status": INCOMPLETE if verdict["status"] == PASS else verdict["status"],
                           "issues": [*verdict["issues"], {"code": "vt-outer-upload-required",
                                                          "detail": "The final installer requires retained upload evidence"}]}
            else:
                attempted = acknowledged = True
                approvals.append(_read(_read(item["virustotal"])["upload"]["intent"])["approval"])
        except (SecurityError, OSError, ValueError, KeyError, TypeError) as cause:
            verdict = _failure(record, cause if isinstance(cause, SecurityError)
                               else SecurityError("scan-evidence-invalid", "Raw scanner evidence is malformed"))
        results.append(verdict)
    approvals = list({canonical_json_bytes(ref): ref for ref in approvals}.values())
    return {"status": _status(r["status"] for r in results), "mode": manifest["mode"],
            "approval": {"retained_records": approvals} if approvals else None,
            "upload_attempted": attempted, "upload_acknowledged": acknowledged, "results": results,
            "issues": [issue for r in results for issue in r["issues"]]}


def verify_result(result, records, policy, policy_sha256, *, now=utc_now) -> dict[str, Any]:
    """Pure read-only verification: recompute the verdict from retained raw bytes."""
    try:
        _policy_check(policy, policy_sha256)
        _require(result.get("kind") == CONTRACT and result.get("schema_version") == 1 and result.get("policy_sha256") == policy_sha256,
                 "scan-result", "Scan result contract differs")
        _require(_evidence_closure(result) == result["evidence_refs"], "evidence-closure",
                 "Raw evidence list omits referenced historical files or contains duplicates")
        _fresh(result["generated_at_utc"], policy["evidence"]["report_max_age_seconds"],
               policy["virustotal"]["allowed_clock_skew_seconds"], now(), "scan-result")
        original = _evaluate(result, records, policy, policy_sha256, parse_utc(result["generated_at_utc"], "scan generated"))
        _require(original == result.get("virustotal"), "scan-verdict-forged", "Declared verdict differs from raw retained evidence")
        vt = _evaluate(result, records, policy, policy_sha256, now())
        row = vt["results"][0]
        gate = PASS if row["status"] == PASS and row["source"] == "upload" else FAIL if row["status"] == FAIL else INCOMPLETE
        return {"status": gate, "issues": vt["issues"], "virustotal": vt}
    except (SecurityError, OSError, ValueError, KeyError, TypeError) as cause:
        error = cause if isinstance(cause, SecurityError) else SecurityError("scan-evidence-invalid", "Scan evidence is malformed")
        return {"status": error.status, "issues": [_issue(error)]}


# ----------------------------------------------------------------------- CLI

def _print(value) -> None:
    print(json.dumps(value, ensure_ascii=True, indent=2))


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    prepare = commands.add_parser("prepare", help="Freeze the exact final installer bytes into a new external manifest")
    prepare.add_argument("--installer", type=Path, required=True)
    prepare.add_argument("--receipt", type=Path, help="Optional installer-receipt.json; it must describe these exact bytes")
    prepare.add_argument("--release-kind", choices=("local-development", "official-public"))
    prepare.add_argument("--output", type=Path, required=True)
    request = commands.add_parser("upload-request", help="Write the exact public-upload request; sends nothing")
    request.add_argument("--manifest", type=Path, required=True)
    request.add_argument("--output", type=Path, required=True)
    run = commands.add_parser("scan", help="Hash lookup or approved upload, resuming any acknowledged analysis with GET only")
    run.add_argument("--manifest", type=Path, required=True)
    run.add_argument("--cache-root", type=Path, required=True)
    run.add_argument("--output", type=Path, required=True)
    run.add_argument("--installer", type=Path, help="Override the manifest path; bytes must still match")
    run.add_argument("--virustotal-mode", choices=("hash-lookup", "upload"))
    run.add_argument("--upload-approval", type=Path)
    run.add_argument("--confirm-public-upload", action="store_true")
    run.add_argument("--wait-seconds", type=float, default=MAX_WAIT_SECONDS)
    check = commands.add_parser("verify", help="Read-only recomputation of a retained scan result")
    check.add_argument("--manifest", type=Path, required=True)
    check.add_argument("--result", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        policy, digest = load_policy()
        if args.command == "prepare":
            _print(prepare_manifest(args.installer, args.receipt, args.release_kind, policy, digest, _new_output(args.output)))
        elif args.command == "upload-request":
            _print(create_upload_request(load_manifest(args.manifest, policy, digest), _new_output(args.output)))
        elif args.command == "scan":
            manifest = load_manifest(args.manifest, policy, digest)
            output = _new_output(args.output)
            mode = args.virustotal_mode or policy["release_kinds"][manifest["release_kind"]]["allowed_virustotal_modes"][0]
            result = scan(manifest, _safe_path_input(args.installer or manifest["installer_path"]), policy, digest, args.cache_root,
                          mode=mode, approval_path=args.upload_approval, confirm_public_upload=args.confirm_public_upload,
                          wait_seconds=args.wait_seconds)
            _write_new(output, pretty_json_bytes(result))
            verdict = verify_result(result, manifest["virustotal_targets"], policy, digest)
            _print({"status": verdict["status"], "result": str(output), "metrics": result["metrics"], "issues": verdict["issues"]})
            return 0 if verdict["status"] == PASS else 2
        else:
            manifest = load_manifest(args.manifest, policy, digest)
            result = load_json_bytes(_io_path(Path(args.result).absolute()).read_bytes(), "scan result")
            verdict = verify_result(result, manifest["virustotal_targets"], policy, digest)
            _print({"status": verdict["status"], "issues": verdict["issues"]})
            return 0 if verdict["status"] == PASS else 2
    except SecurityError as error:
        _print({"status": error.status, "issues": [_issue(error)]})
        return 2
    except (OSError, subprocess.SubprocessError) as error:
        _print({"status": INCOMPLETE, "issues": [{"code": "io-error", "detail": type(error).__name__}]})
        return 2
    return 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--http-worker"]:
        raise SystemExit(_http_worker(sys.stdin.buffer, sys.stdout.buffer))
    raise SystemExit(main())
