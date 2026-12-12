"""Prepare and verify the unsigned Wallpaper HUD app feed."""

import argparse
from contextlib import contextmanager
from datetime import datetime, timezone
import hashlib
from http.client import HTTPException
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time
from urllib.error import HTTPError
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener


APP_REPOSITORY = "d-meloper/dmelopers-wallpaper-hud"
APP_REPOSITORY_ID = 1488742530
APP_UPDATE_SOURCE = "github-immutable-release"
CONTENT_REPOSITORY = "d-meloper/dmelopers-wallpaper-hud-assets"
CONTENT_REPOSITORIES = {CONTENT_REPOSITORY.split("/", 1)[1], "dmelopers-wallpaper-hud-assets-downloads"}
INSTALLER_IDENTITIES = Path(__file__).resolve().parents[2] / "installer/wix/identities.json"
FEED_DIRECTORY = "updates"
FEED_NAME = "app-v1.json"
MAX_FEED_BYTES = 64 * 1024
MAX_GITHUB_JSON_BYTES = 1024 * 1024
MAX_INSTALLER_BYTES = 512 * 1024 * 1024
MAX_SAFE_INTEGER = (1 << 53) - 1
REPOSITORY = re.compile(r"[a-z0-9][a-z0-9-]{0,38}/[a-z0-9][a-z0-9_.-]{0,99}")
VERSION = re.compile(r"(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,4})")
GUID = re.compile(r"\{[0-9A-F]{8}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{12}\}")
SHA256 = re.compile(r"[0-9a-f]{64}")
GIT_OID = re.compile(r"[0-9a-f]{40}")
ASSET_HOSTS = {"release-assets.githubusercontent.com", "objects.githubusercontent.com"}


class ReleaseError(ValueError):
    """A candidate or feed failed the app publication contract."""


def require(condition, message):
    if not condition:
        raise ReleaseError(message)


def matches(pattern, value):
    return isinstance(value, str) and pattern.fullmatch(value) is not None


def positive_integer(value, maximum=MAX_SAFE_INTEGER):
    return type(value) is int and 1 <= value <= maximum


def installer_guid(value):
    return matches(GUID, value) and value != "{00000000-0000-0000-0000-000000000000}"


def version_tuple(value):
    require(matches(VERSION, value), "Expected a canonical MSI version")
    parts = tuple(map(int, value.split(".")))
    require(parts != (0, 0, 0) and all(part <= limit for part, limit in zip(parts, (255, 255, 65535))),
            "Version is outside the MSI version range")
    return parts


def basename(version, channel):
    prefix = "WallpaperHUD-Test-" if channel == "test" else "WallpaperHUD-"
    return f"{prefix}{version}-win-x64-setup.exe"


def unique_keys(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "JSON object contains a duplicate key")
        result[key] = value
    return result


def decode_object(data, limit=MAX_FEED_BYTES):
    require(0 < len(data) <= limit, "JSON exceeds its input limit or is empty")
    try:
        result = json.loads(data.decode("utf-8"), object_pairs_hook=unique_keys)
    except (UnicodeDecodeError, json.JSONDecodeError, RecursionError) as error:
        raise ReleaseError("Invalid UTF-8 JSON") from error
    require(isinstance(result, dict), "Expected a JSON object")
    return result


def read_bounded(path, limit):
    with path.open("rb") as stream:
        data = stream.read(limit + 1)
    require(0 < len(data) <= limit, f"{path.name} is empty or exceeds its input limit")
    return data


def load_policy(path):
    fields = {"channel", "repository", "repositoryId", "bundleUpgradeCode", "msiUpgradeCode"}
    policy = decode_object(read_bounded(path, MAX_FEED_BYTES))
    require(set(policy) == fields, "App release policy must contain exactly its expected keys")
    channel = policy["channel"]
    repository = policy["repository"]
    require(channel in ("stable", "test") and matches(REPOSITORY, repository) and not repository.endswith("."),
            "Invalid app release policy")
    require(repository == APP_REPOSITORY if channel == "stable" else
            repository != APP_REPOSITORY and repository.split("/", 1)[1] not in CONTENT_REPOSITORIES,
            "Repository is outside the selected app channel")
    require(positive_integer(policy["repositoryId"]) and
            (policy["repositoryId"] == APP_REPOSITORY_ID) == (channel == "stable"),
            "GitHub repository ID does not belong to the selected app channel")
    bundle = policy["bundleUpgradeCode"]
    msi = policy["msiUpgradeCode"]
    require(installer_guid(bundle) and installer_guid(msi) and bundle != msi, "Invalid installer family identity")
    identities = decode_object(read_bounded(INSTALLER_IDENTITIES, MAX_FEED_BYTES))
    family = identities["official" if channel == "stable" else "test"]
    require(bundle == family["bundle"] and msi == family["msi"], "Policy does not match the chosen WiX installer family")
    return policy


def parse_feed(data, policy):
    feed = decode_object(data)
    require(set(feed) == {"schemaVersion", "product", "repository", "repositoryId", "channel", "sequence",
                         "state", "version", "tag", "asset"}, "Unexpected app feed fields")
    require(type(feed["schemaVersion"]) is int and feed["schemaVersion"] == 1 and feed["product"] == "wallpaper-hud",
            "Unsupported app feed identity")
    require(positive_integer(feed["repositoryId"]) and all(feed[key] == policy[key] for key in
            ("channel", "repository", "repositoryId")), "Feed belongs to a different repository or channel")
    require(positive_integer(feed["sequence"]) and feed["state"] in ("active", "withdrawn"),
            "Invalid feed sequence or state")
    version = feed["version"]
    version_tuple(version)
    require(feed["tag"] == "v" + version, "The tag must match the exact app version")
    asset = feed["asset"]
    require(isinstance(asset, dict) and set(asset) == {"name", "sizeBytes", "sha256", "architecture", "installer",
            "protocol", "bundleUpgradeCode", "msiUpgradeCode", "msiProductCode"}, "Unexpected installer asset fields")
    require(asset["name"] == basename(version, policy["channel"]) and positive_integer(asset["sizeBytes"], MAX_INSTALLER_BYTES)
            and matches(SHA256, asset["sha256"]), "Invalid installer asset identity")
    require(asset["architecture"] == "win-x64" and asset["installer"] == "wix-burn-msi"
            and type(asset["protocol"]) is int and asset["protocol"] == 1, "Unsupported installer product")
    product = asset["msiProductCode"]
    require(all(asset[key] == policy[key] for key in ("bundleUpgradeCode", "msiUpgradeCode"))
            and installer_guid(product) and product not in (policy["bundleUpgradeCode"], policy["msiUpgradeCode"]),
            "Installer belongs to a different product family")
    return feed


def encode_feed(feed):
    return (json.dumps(feed, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


def policy_fingerprint(policy):
    return {
        **{key: policy[key] for key in ("channel", "repository", "repositoryId")},
        "source": APP_UPDATE_SOURCE,
    }


def from_receipt(receipt, policy, sequence, state):
    channel = "official" if policy["channel"] == "stable" else "test"
    require(type(receipt.get("schemaVersion")) is int and receipt["schemaVersion"] == 1 and
            receipt.get("channel") == channel, "Installer receipt is for a different profile or schema")
    trust = receipt.get("appUpdateTrust")
    require(isinstance(trust, dict) and type(trust.get("repositoryId")) is int and trust == policy_fingerprint(policy),
            "Installer does not contain the reviewed app update trust; unconfigured kits are for local verification only")
    require(matches(SHA256, receipt.get("appPolicySha256")), "The installer report lacks native app policy evidence")
    release_trust = receipt.get("releaseTrust")
    require(isinstance(release_trust, dict) and release_trust.get("channel") == policy["channel"] and
            release_trust.get("app") == {"repository": policy["repository"], "repositoryId": str(policy["repositoryId"]),
                                         "source": APP_UPDATE_SOURCE},
            "The installer report does not carry the same compiled app trust")
    content = release_trust.get("content")
    require(isinstance(content, dict), "The installer report does not identify compiled content trust")
    content_fingerprint = content.get("publicKeySha256")
    if channel == "official":
        require(release_trust.get("readyForPublication") is True and matches(SHA256, content_fingerprint),
                "The official installer requires its independently configured content and app trust")
    else:
        require(release_trust.get("readyForPublication") is False and content_fingerprint is None,
                "The test installer must stay isolated from official publication and content trust")
    require(isinstance(receipt.get("artifact"), dict), "Installer receipt lacks the final artifact")
    version = receipt.get("version")
    version_tuple(version)
    fields = ("architecture", "installer", "protocol", "bundleUpgradeCode", "msiUpgradeCode", "msiProductCode")
    asset = {key: receipt["artifact"].get(key) for key in ("name", "sizeBytes", "sha256")}
    asset.update({key: receipt.get(key) for key in fields})
    feed = {
        "schemaVersion": 1,
        "product": "wallpaper-hud",
        **{key: policy[key] for key in ("repository", "repositoryId", "channel")},
        "sequence": sequence,
        "state": state,
        "version": version,
        "tag": "v" + version,
        "asset": asset,
    }
    parse_feed(encode_feed(feed), policy)
    return feed


def tool_audit(tools, scope, lock):
    audit = tools.get("toolLock") if isinstance(tools, dict) else None
    require(isinstance(audit, dict) and type(audit.get("schemaVersion")) is int and audit["schemaVersion"] == 2
            and audit.get("scope") == scope and positive_integer(audit.get("sizeBytes"))
            and audit["sizeBytes"] == lock["sizeBytes"] and audit.get("sha256") == lock["sha256"],
            f"Missing matching schema 2 WiX tool audit for {scope}")
    sections = audit.get("verifiedSections")
    expected_sections = {"extract", "build"} if scope == "build" else {"extract"}
    require(isinstance(sections, dict) and set(sections) == expected_sections
            and all(isinstance(section, dict) for section in sections.values())
            and isinstance(sections["extract"].get("inputs"), dict),
            f"Incomplete schema 2 WiX tool audit for {scope}")
    return sections["extract"]


def verify_candidate_toolchain(evidence, receipt):
    lock = receipt.get("toolLock")
    require(isinstance(lock, dict) and set(lock) == {"sizeBytes", "sha256"}
            and positive_integer(lock["sizeBytes"]) and matches(SHA256, lock["sha256"]),
            "Installer receipt is missing the approved WiX tool lock identity")
    extraction = evidence.get("extractionEvidence")
    extraction_lock = extraction.get("toolLock") if isinstance(extraction, dict) else None
    require(isinstance(extraction_lock, dict) and positive_integer(extraction_lock.get("sizeBytes"))
            and extraction_lock == lock, "Independent extraction used a different WiX tool lock")
    build_tools, extract_tools = receipt.get("tools"), extraction.get("tools")
    build_section = tool_audit(build_tools, "build", lock)
    extract_section = tool_audit(extract_tools, "extract", lock)
    require(build_section == extract_section, "Independent extraction does not match the approved WiX extraction inputs")
    for role in ("wix", "extractor", "dotnet"):
        approved = build_section["inputs"].get(role)
        producer = build_tools.get(role)
        observed = extract_tools.get(role)
        require(all(isinstance(record, dict) and matches(SHA256, record.get("sha256"))
                    for record in (approved, producer, observed))
                and approved["sha256"] == producer["sha256"] == observed["sha256"],
                f"WiX tool SHA-256 differs or is missing for {role}")


def verify_candidate_evidence(evidence, receipt, receipt_bytes):
    expected_record = {"sizeBytes": len(receipt_bytes), "sha256": hashlib.sha256(receipt_bytes).hexdigest()}
    require(type(evidence.get("schemaVersion")) is int and evidence["schemaVersion"] == 1
            and evidence.get("installerReceipt") == expected_record
            and evidence.get("installer") == receipt["artifact"] and evidence.get("coreReceipt") == receipt.get("coreReceipt")
            and all(evidence.get(key) == receipt[key] for key in ("appUpdateTrust", "releaseTrust", "appPolicySha256"))
            and all(evidence.get(key) == receipt[key] for key in ("version", "channel")),
            "Independent verification is not bound to this setup, USER core and app update trust")
    require(isinstance(evidence.get("coreReceipt"), dict) and matches(SHA256, evidence["coreReceipt"].get("sha256")),
            "Independent verification is missing its core identity")
    verify_candidate_toolchain(evidence, receipt)
    images = evidence.get("images")
    require(isinstance(images, dict), "Independent verification did not inspect installer images")
    for role in ("setup", "Burn engine", "WallpaperHUDBootstrapper.exe", "WallpaperHUDUninstall.exe", "WallpaperHUD.exe"):
        image = images.get(role)
        require(isinstance(image, dict) and image.get("machine") == "AMD64" and matches(SHA256, image.get("sha256"))
                and isinstance(image.get("imports"), list) and isinstance(image.get("delayImports"), list),
                f"Independent verification is missing its {role} PE evidence")
    require(images["setup"]["sha256"] == receipt["artifact"]["sha256"], "Setup PE evidence has different bytes")


def artifact_matches(path, asset):
    with path.open("rb") as stream:
        remaining = asset["sizeBytes"]
        require(os.fstat(stream.fileno()).st_size == remaining, "Installer byte size differs")
        digest = hashlib.sha256()
        while remaining:
            data = stream.read(min(remaining, 1024 * 1024))
            require(bool(data), "Installer was truncated")
            digest.update(data)
            remaining -= len(data)
        require(not stream.read(1) and digest.hexdigest() == asset["sha256"], "Installer SHA-256 differs")


def validate_transition(current, current_bytes, previous, previous_bytes):
    if previous is None:
        require(current["sequence"] == 1 and current["state"] == "active", "A first publication starts at sequence 1")
        return
    previous_version = version_tuple(previous["version"])
    version = version_tuple(current["version"])
    require(current["sequence"] >= previous["sequence"] and version >= previous_version,
            "App feed sequence or version regressed")
    if current["sequence"] == previous["sequence"]:
        require(current_bytes == previous_bytes, "Same sequence must retain the exact published feed bytes")
    if version == previous_version:
        require(current["asset"] == previous["asset"], "A published version cannot name different installer bytes")
    else:
        require(current["asset"]["msiProductCode"] != previous["asset"]["msiProductCode"],
                "An upgrade must have a new MSI ProductCode")
    if current["state"] == "withdrawn":
        require(version == previous_version, "Withdraw the currently published version")


class GitHubReadbackRedirects(HTTPRedirectHandler):
    max_redirections = 5

    def redirect_request(self, request, file, code, message, headers, target):
        url = urlsplit(target)
        require(request.host in ASSET_HOSTS | {"github.com"} and url.scheme == "https" and url.netloc in ASSET_HOSTS
                and url.path.startswith(("/github-production-release-asset/", "/github-production-release-asset-2e65be/"))
                and not url.fragment, "Anonymous GitHub readback redirected outside its approved endpoint")
        return super().redirect_request(request, file, code, message, headers, target)


@contextmanager
def open_public(url):
    # Never use an inherited proxy, auth handler, account or token. Only the
    # installer endpoint may redirect, to the same CDN family as the native updater.
    origin = urlsplit(url)
    feed_api = (origin.netloc == "api.github.com" and
                re.fullmatch(r"/repositories/[1-9][0-9]*/contents/updates/app-v1\.json", origin.path) is not None and
                origin.query == "ref=main")
    require(origin.scheme == "https" and origin.netloc in {"api.github.com", "github.com"}
            and origin.path.startswith("/") and not origin.fragment and (not origin.query or feed_api),
            "Anonymous GitHub readback requires a canonical HTTPS endpoint")
    opener = build_opener(ProxyHandler({}), GitHubReadbackRedirects())
    headers = {"Accept-Encoding": "identity", "User-Agent": "Wallpaper-HUD-App-Release", "Cache-Control": "no-cache"}
    if url.startswith("https://api.github.com/"):
        headers["Accept"] = "application/vnd.github.raw+json" if feed_api else "application/vnd.github+json"
        headers["X-GitHub-Api-Version"] = "2026-03-10"
    try:
        with opener.open(Request(url, headers=headers), timeout=15) as response:
            require(response.status == 200 and response.headers.get("Content-Encoding", "identity") == "identity"
                    and response.headers.get("Content-Range") is None,
                    "Anonymous GitHub readback did not return unencoded complete bytes")
            yield response
    except HTTPError as error:
        error.close()
        raise ReleaseError(f"Anonymous GitHub readback returned HTTP {error.code} for {url}") from None
    except (OSError, HTTPException) as error:
        raise ReleaseError(f"Anonymous GitHub readback failed for {url}") from error


def read_public(url, limit, expected_asset=None):
    deadline = time.monotonic() + (180 if expected_asset else 30)
    data = bytearray()
    digest = hashlib.sha256()
    size = 0
    with open_public(url) as response:
        length = response.headers.get("Content-Length")
        if length is not None:
            require(re.fullmatch(r"[0-9]{1,10}", length) and 0 < int(length) <= limit
                    and (not expected_asset or int(length) == expected_asset["sizeBytes"]),
                    "Anonymous GitHub readback reported an invalid length")
        while block := response.read1(256 * 1024):
            size += len(block)
            require(size <= limit and time.monotonic() <= deadline,
                    "Anonymous GitHub readback exceeded its byte or time limit")
            if expected_asset:
                digest.update(block)
            else:
                data.extend(block)
    require(time.monotonic() <= deadline and size > 0 and (length is None or size == int(length)),
            "Anonymous GitHub readback was empty, truncated or timed out")
    if expected_asset:
        require(size == expected_asset["sizeBytes"] and digest.hexdigest() == expected_asset["sha256"],
                "Anonymous Release installer size or SHA-256 differs from the feed")
        return None
    return bytes(data)


def github_api(policy):
    return f"https://api.github.com/repositories/{policy['repositoryId']}"


def github_json(policy, path=""):
    url = github_api(policy) + path
    return decode_object(read_public(url, MAX_GITHUB_JSON_BYTES), MAX_GITHUB_JSON_BYTES)


def verify_public_repository(policy):
    repository = github_json(policy)
    require(positive_integer(repository.get("id")) and repository["id"] == policy["repositoryId"]
            and repository.get("full_name") == policy["repository"] and repository.get("private") is False
            and repository.get("visibility") == "public", "GitHub repository identity or public visibility differs")


def public_ref(policy, name, allowed_types):
    ref = github_json(policy, "/git/ref/" + name)
    object_record = ref.get("object")
    require(ref.get("ref") == "refs/" + name and isinstance(object_record, dict) and object_record.get("type") in allowed_types
            and matches(GIT_OID, object_record.get("sha")), f"Public Git ref does not identify an exact object for {name}")
    return {"type": object_record["type"], "sha": object_record["sha"]}


def public_main(policy):
    return public_ref(policy, "heads/main", ("commit",))["sha"]


def tree_entries(policy, oid):
    require(matches(GIT_OID, oid), "Invalid public Git tree identity")
    document = github_json(policy, "/git/trees/" + oid)
    entries = document.get("tree")
    require(document.get("sha") == oid and document.get("truncated") is False and isinstance(entries, list)
            and all(isinstance(entry, dict) and isinstance(entry.get("path"), str) for entry in entries),
            "Public Git tree is incomplete or differs from main")
    by_name = {entry["path"]: entry for entry in entries}
    require(len(by_name) == len(entries), "Public Git tree has ambiguous paths")
    return by_name


def read_public_feed(policy, head):
    commit = github_json(policy, "/git/commits/" + head)
    tree = commit.get("tree")
    require(commit.get("sha") == head and isinstance(tree, dict), "Public Git commit differs from main")
    updates = tree_entries(policy, tree.get("sha")).get(FEED_DIRECTORY)
    if updates is None:
        return None
    require(updates.get("type") == "tree" and updates.get("mode") == "040000", "Public updates path is not a directory")
    entry = tree_entries(policy, updates.get("sha")).get(FEED_NAME)
    if entry is None:
        return None
    require(entry.get("type") == "blob" and entry.get("mode") in ("100644", "100755") and
            matches(GIT_OID, entry.get("sha")), "Public main does not contain a regular app feed file")
    data = read_public(github_api(policy) + f"/contents/{FEED_DIRECTORY}/{FEED_NAME}?ref=main", MAX_FEED_BYTES)
    git_blob = hashlib.sha1(f"blob {len(data)}\0".encode("ascii") + data, usedforsecurity=False).hexdigest()
    require(git_blob == entry["sha"], "Public runtime feed bytes do not match the captured main commit")
    return data


def public_release_asset(feed, policy):
    tag, asset = feed["tag"], feed["asset"]
    repository = policy["repository"]
    download = f"https://github.com/{repository}/releases/download/{tag}/{asset['name']}"
    tag_object = public_ref(policy, "tags/" + tag, ("commit", "tag"))
    release = github_json(policy, "/releases/tags/" + tag)
    require(positive_integer(release.get("id")) and release.get("tag_name") == tag and release.get("draft") is False
            and release.get("prerelease") is False and release.get("immutable") is True
            and release.get("html_url") == f"https://github.com/{repository}/releases/tag/{tag}"
            and isinstance(release.get("assets"), list) and all(isinstance(item, dict) for item in release["assets"]),
            "Public GitHub Release must be immutable and match the selected channel and tag")
    matching = [item for item in release["assets"] if item.get("name") == asset["name"]]
    require(len(matching) == 1, "Public GitHub Release does not have one exact installer asset")
    observed = matching[0]
    require(positive_integer(observed.get("id")) and observed.get("state") == "uploaded"
            and positive_integer(observed.get("size"), MAX_INSTALLER_BYTES) and observed["size"] == asset["sizeBytes"]
            and observed.get("browser_download_url") == download
            and observed.get("digest") == "sha256:" + asset["sha256"],
            "Public GitHub Release installer metadata differs from the feed")
    return {"releaseId": release["id"], "tag": tag, "tagObject": tag_object, "assetId": observed["id"], "name": asset["name"],
            "url": download, "sizeBytes": observed["size"], "sha256": asset["sha256"]}


def verify_public_asset(feed, policy):
    metadata = public_release_asset(feed, policy)
    read_public(metadata["url"], metadata["sizeBytes"], expected_asset=feed["asset"])
    require(public_release_asset(feed, policy) == metadata, "Public GitHub Release changed during readback")
    return {**metadata, "httpStatus": 200}


def local_feed(root):
    return read_bounded(root / FEED_DIRECTORY / FEED_NAME, MAX_FEED_BYTES)


def feed_evidence(feed, data):
    return {"sequence": feed["sequence"], "version": feed["version"], "state": feed["state"],
            "payloadSha256": hashlib.sha256(data).hexdigest()}


def public_evidence(policy, head, feed, data, asset):
    return {"schemaVersion": 1, "anonymous": True, "observedAt": datetime.now(timezone.utc).isoformat(),
            **{key: policy[key] for key in ("repository", "repositoryId", "channel")}, "mainCommit": head,
            "feed": feed_evidence(feed, data), "releaseAsset": asset}


def write_publication(output, data, evidence=None):
    parent = output.parent.resolve(strict=True)
    output = parent / output.name
    require(bool(output.name) and not os.path.lexists(output), "Publication directory already exists")
    with tempfile.TemporaryDirectory(prefix=".hud-app-feed-", dir=parent) as directory:
        publication = Path(directory) / "publication"
        updates = publication / FEED_DIRECTORY
        updates.mkdir(parents=True)
        (updates / FEED_NAME).write_bytes(data)
        if evidence is not None:
            (publication / "public-readback.json").write_bytes(encode_feed(evidence))
        require(not os.path.lexists(output), "Publication directory appeared during assembly")
        publication.rename(output)


def draft(args, policy):
    receipt = decode_object(read_bounded(args.receipt, MAX_FEED_BYTES))
    feed = from_receipt(receipt, policy, args.sequence, args.state)
    if feed["state"] == "active":
        artifact_matches(args.receipt.parent / feed["asset"]["name"], feed["asset"])
    with args.output.open("xb") as stream:
        stream.write(encode_feed(feed))


def seal(args, policy):
    offline = args.offline_fixture
    if offline:
        require(policy["channel"] == "test" and not args.first_publication,
                "Offline fixture sealing is restricted to the isolated test policy")
    else:
        require(args.readback is None, "Operational sealing requires live anonymous readback instead of a local copy")
        require(bool(args.previous) != args.first_publication,
                "Specify the prior verified publication or explicitly select first publication")
    data = read_bounded(args.payload, MAX_FEED_BYTES)
    feed = parse_feed(data, policy)
    previous_data = local_feed(args.previous) if args.previous else None
    previous = parse_feed(previous_data, policy) if previous_data is not None else None
    validate_transition(feed, data, previous, previous_data)
    if feed["state"] == "active":
        require(args.receipt is not None and args.verification is not None,
                "Active feed requires the final installer receipt and independent verification")
        receipt_bytes = read_bounded(args.receipt, MAX_FEED_BYTES)
        receipt = decode_object(receipt_bytes)
        require(feed == from_receipt(receipt, policy, feed["sequence"], feed["state"]),
                "Feed differs from the local installer receipt")
        verify_candidate_evidence(decode_object(read_bounded(args.verification, MAX_FEED_BYTES)), receipt, receipt_bytes)
        artifact_matches(args.receipt.parent / feed["asset"]["name"], feed["asset"])
        if offline:
            require(args.readback is not None, "Active offline fixture requires a local installer readback file")
            artifact_matches(args.readback, feed["asset"])
    if offline:
        write_publication(args.output, data)
        return

    verify_public_repository(policy)
    head = public_main(policy)
    found = read_public_feed(policy, head)
    if args.first_publication:
        require(found is None, "First publication found an existing public app feed")
    else:
        require(found == previous_data, "Previously verified feed differs from public main")
    asset = verify_public_asset(feed, policy) if feed["state"] == "active" else None
    require(public_main(policy) == head, "Public main changed during sealing; recheck the actual remote state")
    evidence = public_evidence(policy, head, feed, data, asset)
    evidence["kind"] = "assembled"
    evidence["previousFeed"] = feed_evidence(previous, previous_data) if previous_data is not None else {"state": "absent-at-main"}
    write_publication(args.output, data, evidence=evidence)


def verify_public(args, policy):
    expected = local_feed(args.expected)
    verify_public_repository(policy)
    head = public_main(policy)
    observed = read_public_feed(policy, head)
    require(observed is not None and observed == expected, "Public feed does not match the exact expected publication")
    feed = parse_feed(observed, policy)
    asset = verify_public_asset(feed, policy) if feed["state"] == "active" else None
    require(public_main(policy) == head, "Public main changed during verification; recheck the actual remote state")
    evidence = public_evidence(policy, head, feed, observed, asset)
    evidence["kind"] = "published"
    if args.report:
        with args.report.open("xb") as stream:
            stream.write(encode_feed(evidence))
    else:
        sys.stdout.write(encode_feed(evidence).decode("utf-8"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--policy", required=True, type=Path, help="reviewed public product/channel policy")
    commands = parser.add_subparsers(dest="command", required=True)
    draft_parser = commands.add_parser("draft", help="write the exact app update feed bytes")
    draft_parser.add_argument("--receipt", required=True, type=Path)
    draft_parser.add_argument("--sequence", required=True, type=int)
    draft_parser.add_argument("--state", choices=("active", "withdrawn"), default="active")
    draft_parser.add_argument("--output", required=True, type=Path)
    seal_parser = commands.add_parser("seal", help="verify the app feed and assemble the publication directory")
    seal_parser.add_argument("--payload", required=True, type=Path)
    baseline = seal_parser.add_mutually_exclusive_group()
    baseline.add_argument("--previous", type=Path, help="previous verified publication root containing updates/")
    baseline.add_argument("--first-publication", action="store_true", help="require the feed to be absent from a public main commit")
    seal_parser.add_argument("--receipt", type=Path)
    seal_parser.add_argument("--verification", type=Path, help="exact independent verify_wix_candidate.py report")
    seal_parser.add_argument("--offline-fixture", action="store_true", help="local-only isolated test policy fixture")
    seal_parser.add_argument("--readback", type=Path, help="local installer readback for --offline-fixture only")
    seal_parser.add_argument("--output", required=True, type=Path, help="new publication root for main/updates/")
    public_parser = commands.add_parser("verify-public", help="compare the live public feed and installer with exact expected bytes")
    public_parser.add_argument("--expected", required=True, type=Path, help="previously assembled publication root containing updates/")
    public_parser.add_argument("--report", type=Path, help="new verification JSON; defaults to standard output")
    args = parser.parse_args()
    try:
        policy = load_policy(args.policy)
        operation = {"draft": draft, "seal": seal, "verify-public": verify_public}[args.command]
        operation(args, policy)
    except (ReleaseError, OSError) as error:
        print(f"App release preparation failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
