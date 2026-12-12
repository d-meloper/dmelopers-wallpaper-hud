import argparse
import copy
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch


PROJECT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("hud_app_release", PROJECT / "tools/release/app_release.py")
release = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(release)


class AppReleaseToolsTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="wallpaper-hud-release-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name) / "한국어-🧪"
        self.root.mkdir()
        identity = json.loads(release.INSTALLER_IDENTITIES.read_text(encoding="utf-8"))["test"]
        self.public_policy = {
            "channel": "test",
            "repository": "app-qa/hud-fixtures",
            "repositoryId": 17,
            "bundleUpgradeCode": identity["bundle"],
            "msiUpgradeCode": identity["msi"],
        }
        self.policy_path = self.root / "test-policy.json"
        self.policy_path.write_text(json.dumps(self.public_policy), encoding="utf-8")
        self.policy = release.load_policy(self.policy_path)
        self.name = "WallpaperHUD-Test-1.0.0-win-x64-setup.exe"
        self.artifact = b"synthetic test installer bytes"
        (self.root / self.name).write_bytes(self.artifact)
        self.receipt = self.root / "installer-receipt.json"
        trust = release.policy_fingerprint(self.policy)
        self.tool_lock = {"sizeBytes": 512, "sha256": "5" * 64}
        self.tools = {
            role: {"name": name, "path": str(self.root / name), "sizeBytes": 128, "sha256": digit * 64}
            for role, name, digit in (("wix", "wix.exe", "6"), ("extractor", "7z.exe", "7"), ("dotnet", "dotnet.exe", "8"))
        }
        self.receipt.write_text(json.dumps({
            "schemaVersion": 1,
            "channel": "test",
            "version": "1.0.0",
            "architecture": "win-x64",
            "installer": "wix-burn-msi",
            "protocol": 1,
            "bundleUpgradeCode": self.policy["bundleUpgradeCode"],
            "msiUpgradeCode": self.policy["msiUpgradeCode"],
            "msiProductCode": "{30000000-0000-0000-0000-000000000000}",
            "appUpdateTrust": trust,
            "appPolicySha256": "4" * 64,
            "releaseTrust": {
                "channel": "test", "readyForPublication": False,
                "app": {"repository": self.policy["repository"], "repositoryId": str(self.policy["repositoryId"]),
                        "source": trust["source"]},
                "content": {"publicKeySha256": None},
            },
            "coreReceipt": {"sizeBytes": 90, "sha256": "b" * 64},
            "toolLock": self.tool_lock,
            "tools": self.tool_audit("build"),
            "artifact": {
                "name": self.name,
                "sizeBytes": len(self.artifact),
                "sha256": hashlib.sha256(self.artifact).hexdigest(),
            },
        }), encoding="utf-8")

    def feed(self):
        return release.from_receipt(release.decode_object(self.receipt.read_bytes()), self.policy, 1, "active")

    def tool_audit(self, scope):
        sections = {"extract": {"selection": {"dotnetRuntimeVersion": "8.0.0"},
                                "inputs": copy.deepcopy(self.tools), "trees": {}}}
        if scope == "build":
            sections["build"] = {"selection": {}, "inputs": {}, "trees": {}}
        return {**copy.deepcopy(self.tools), "toolLock": {**self.tool_lock, "scope": scope, "schemaVersion": 2,
                                                        "verifiedSections": sections}}

    def evidence(self):
        raw = self.receipt.read_bytes()
        receipt = release.decode_object(raw)
        image = {"machine": "AMD64", "sha256": receipt["artifact"]["sha256"], "imports": [], "delayImports": []}
        return {
            "schemaVersion": 1,
            "installerReceipt": {"sizeBytes": len(raw), "sha256": hashlib.sha256(raw).hexdigest()},
            "installer": receipt["artifact"],
            "coreReceipt": receipt["coreReceipt"],
            "appUpdateTrust": receipt["appUpdateTrust"],
            "releaseTrust": receipt["releaseTrust"],
            "appPolicySha256": receipt["appPolicySha256"],
            "channel": receipt["channel"],
            "version": receipt["version"],
            "extractionEvidence": {"toolLock": dict(self.tool_lock), "tools": self.tool_audit("extract"), "operations": []},
            "images": {role: dict(image) for role in
                       ("setup", "Burn engine", "WallpaperHUDBootstrapper.exe", "WallpaperHUDUninstall.exe", "WallpaperHUD.exe")},
        }

    def seal_inputs(self, feed=None):
        payload = self.root / "payload.json"
        verification = self.root / "verification.json"
        payload.write_bytes(release.encode_feed(feed or self.feed()))
        verification.write_text(json.dumps(self.evidence()), encoding="utf-8")
        return argparse.Namespace(payload=payload, verification=verification, receipt=self.receipt,
                                  previous=None, first_publication=True,
                                  readback=None, output=self.root / "publication", offline_fixture=False)

    def public_responses(self, data=None, head="a" * 40):
        repo = self.policy["repository"]
        api = release.github_api(self.policy)
        raw = api + f"/contents/updates/{release.FEED_NAME}?ref=main"
        download = f"https://github.com/{repo}/releases/download/v1.0.0/{self.name}"
        root_tree, updates_tree = "b" * 40, "c" * 40

        def tree(sha, rows):
            return {"sha": sha, "truncated": False, "tree": rows}

        entries = []
        if data is not None:
            git_blob = hashlib.sha1(f"blob {len(data)}\0".encode("ascii") + data, usedforsecurity=False).hexdigest()
            entries.append({"path": release.FEED_NAME, "type": "blob", "mode": "100644", "sha": git_blob})
        responses = {
            api: {"id": self.policy["repositoryId"], "full_name": repo, "private": False, "visibility": "public"},
            api + "/git/ref/heads/main": {"ref": "refs/heads/main", "object": {"sha": head, "type": "commit"}},
            api + "/git/ref/tags/v1.0.0": {"ref": "refs/tags/v1.0.0", "object": {"sha": "f" * 40, "type": "tag"}},
            api + "/git/commits/" + head: {"sha": head, "tree": {"sha": root_tree}},
            api + "/git/trees/" + root_tree: tree(root_tree, [
                {"path": "updates", "type": "tree", "mode": "040000", "sha": updates_tree},
            ]),
            api + "/git/trees/" + updates_tree: tree(updates_tree, entries),
            api + "/releases/tags/v1.0.0": {
                "id": 13, "tag_name": "v1.0.0", "draft": False, "prerelease": False, "immutable": True,
                "html_url": f"https://github.com/{repo}/releases/tag/v1.0.0",
                "assets": [{"id": 81, "name": self.name, "state": "uploaded", "size": len(self.artifact),
                            "browser_download_url": download, "digest": "sha256:" + self.feed()["asset"]["sha256"]}],
            },
            download: self.artifact,
        }
        if data is not None:
            responses[raw] = data
        return responses, download

    def public_opener(self, responses):
        def open_request(request, timeout):
            self.assertEqual(request.get_method(), "GET")
            self.assertEqual(timeout, 15)
            self.assertNotIn("Authorization", request.headers)
            self.assertNotIn("Cookie", request.headers)
            self.assertEqual(request.get_header("Accept-encoding"), "identity")
            url = request.full_url
            if url.startswith("https://api.github.com/"):
                self.assertEqual(request.get_header("X-github-api-version"), "2026-03-10")
                self.assertEqual(request.get_header("Accept"), "application/vnd.github.raw+json" if
                                 url.endswith("?ref=main") else "application/vnd.github+json")
            value = responses.get(url)
            if value is None:
                raise release.HTTPError(url, 404, "fixture not found", {}, io.BytesIO())
            data = json.dumps(value).encode("utf-8") if isinstance(value, dict) else value
            response = io.BytesIO(data)
            response.status = 200
            response.headers = {"Content-Length": str(len(data))}
            return response

        return argparse.Namespace(open=open_request)

    def test_exact_feed_schema_and_receipt(self):
        feed = self.feed()
        schema = json.loads((PROJECT / "contracts/app-update/v1/feed.schema.json").read_text(encoding="utf-8"))
        self.assertEqual(set(feed), set(schema["required"]))
        self.assertEqual(set(feed["asset"]), set(schema["properties"]["asset"]["required"]))
        self.assertEqual(release.parse_feed(release.encode_feed(feed), self.policy), feed)

    def test_policy_rejects_test_use_of_official_and_content_repositories(self):
        for repository in (release.APP_REPOSITORY, release.CONTENT_REPOSITORY, "app-qa/dmelopers-wallpaper-hud-assets-downloads"):
            with self.subTest(repository=repository):
                self.public_policy["repository"] = repository
                self.policy_path.write_text(json.dumps(self.public_policy), encoding="utf-8")
                with self.assertRaises(release.ReleaseError):
                    release.load_policy(self.policy_path)
        self.public_policy["repository"] = self.policy["repository"]
        official = json.loads(release.INSTALLER_IDENTITIES.read_text(encoding="utf-8"))["official"]
        self.public_policy["bundleUpgradeCode"] = official["bundle"]
        self.policy_path.write_text(json.dumps(self.public_policy), encoding="utf-8")
        with self.assertRaisesRegex(release.ReleaseError, "WiX installer family"):
            release.load_policy(self.policy_path)

    def test_rejects_extra_dates_duplicate_keys_and_mismatched_receipt_fields(self):
        feed = self.feed()
        with self.assertRaises(release.ReleaseError):
            release.parse_feed(release.encode_feed(dict(feed, expiresAt=0)), self.policy)
        with self.assertRaises(release.ReleaseError):
            release.parse_feed(release.encode_feed(feed).replace(b'"schemaVersion": 1', b'"schemaVersion": 1,"schemaVersion": 1'), self.policy)
        feed["asset"]["msiProductCode"] = self.policy["msiUpgradeCode"]
        with self.assertRaises(release.ReleaseError):
            release.parse_feed(release.encode_feed(feed), self.policy)

    def test_rejects_replay_same_version_replacement_and_product_code_reuse(self):
        feed = self.feed()
        withdrawal = dict(feed, sequence=2, state="withdrawn")
        release.validate_transition(withdrawal, release.encode_feed(withdrawal), feed, release.encode_feed(feed))
        with self.assertRaises(release.ReleaseError):
            release.validate_transition(feed, release.encode_feed(feed), withdrawal, release.encode_feed(withdrawal))
        with self.assertRaises(release.ReleaseError):
            release.validate_transition(feed, b"same record different bytes", feed, release.encode_feed(feed))
        replacement = copy.deepcopy(feed)
        replacement["sequence"] = 2
        replacement["asset"]["sha256"] = "0" * 64
        with self.assertRaises(release.ReleaseError):
            release.validate_transition(replacement, release.encode_feed(replacement), feed, release.encode_feed(feed))
        replacement["version"] = "1.1.0"
        with self.assertRaises(release.ReleaseError):
            release.validate_transition(replacement, release.encode_feed(replacement), feed, release.encode_feed(feed))

    def test_seal_preserves_exact_feed_and_refuses_mismatched_readback(self):
        args = self.seal_inputs()
        data = args.payload.read_bytes() + b"\n"
        args.payload.write_bytes(data)
        args.readback = self.root / "readback.exe"
        args.readback.write_bytes(b"." * len(self.artifact))
        args.first_publication = False
        args.offline_fixture = True
        with self.assertRaises(release.ReleaseError):
            release.seal(args, self.policy)
        self.assertFalse(args.output.exists())
        args.readback.write_bytes(self.artifact)
        cached = self.evidence()
        cached["extractionEvidence"]["tools"]["toolLock"]["schemaVersion"] = 1
        args.verification.write_text(json.dumps(cached), encoding="utf-8")
        with self.assertRaisesRegex(release.ReleaseError, "schema 2 WiX tool audit for extract"):
            release.seal(args, self.policy)
        self.assertFalse(args.output.exists())
        args.verification.write_text(json.dumps(self.evidence()), encoding="utf-8")
        release.seal(args, self.policy)
        self.assertEqual(release.local_feed(args.output), data)
        self.assertEqual([file.name for file in (args.output / "updates").iterdir()], [release.FEED_NAME])
        with self.assertRaises(release.ReleaseError):
            release.seal(args, self.policy)

    def test_live_first_seal_and_after_publication_preserve_exact_feed(self):
        args = self.seal_inputs()
        data = args.payload.read_bytes()
        responses, download = self.public_responses()
        with patch.object(release, "build_opener", return_value=self.public_opener(responses)) as opener:
            release.seal(args, self.policy)
            proxy, _redirects = opener.call_args.args
            self.assertEqual(proxy.proxies, {})
        self.assertEqual(release.local_feed(args.output), data)
        evidence = json.loads((args.output / "public-readback.json").read_bytes())
        self.assertEqual((evidence["kind"], evidence["previousFeed"], evidence["mainCommit"]),
                         ("assembled", {"state": "absent-at-main"}, "a" * 40))
        self.assertEqual(evidence["releaseAsset"], {"releaseId": 13, "assetId": 81, "tag": "v1.0.0", "name": self.name,
                         "url": download, "sizeBytes": len(self.artifact), "sha256": self.feed()["asset"]["sha256"], "httpStatus": 200,
                         "tagObject": {"sha": "f" * 40, "type": "tag"}})
        self.assertIs(evidence["anonymous"], True)

        args.expected = args.output
        args.report = self.root / "public-verification.json"
        published, _ = self.public_responses(data, head="d" * 40)
        with patch.object(release, "build_opener", return_value=self.public_opener(published)):
            release.verify_public(args, self.policy)
        verified = json.loads(args.report.read_bytes())
        self.assertEqual((verified["kind"], verified["mainCommit"], verified["feed"], verified["releaseAsset"]),
                         ("published", "d" * 40, evidence["feed"], evidence["releaseAsset"]))

    def test_live_seal_cannot_treat_404_partial_or_copied_binary_as_first_publication_success(self):
        args = self.seal_inputs()
        data = args.payload.read_bytes()
        api = release.github_api(self.policy)
        baseline, _ = self.public_responses()
        present, _ = self.public_responses(data)
        bad_cases = []
        for endpoint in (api, api + "/git/ref/heads/main", api + "/git/trees/" + "c" * 40):
            no_data = dict(baseline)
            no_data.pop(endpoint)
            bad_cases.append((no_data, "HTTP 404"))
        invalid_entry = copy.deepcopy(present)
        invalid_entry[api + "/git/trees/" + "c" * 40]["tree"][0]["mode"] = "120000"
        bad_cases.append((invalid_entry, "regular app feed"))
        no_runtime_feed = dict(present)
        no_runtime_feed.pop(api + f"/contents/updates/{release.FEED_NAME}?ref=main")
        bad_cases.append((no_runtime_feed, "HTTP 404"))
        bad_cases.append((present, "existing public app feed"))
        wrong_id = copy.deepcopy(baseline)
        wrong_id[api]["id"] = 19
        bad_cases.append((wrong_id, "identity or public visibility"))
        for responses, message in bad_cases:
            with self.subTest(message=message), \
                    patch.object(release, "build_opener", return_value=self.public_opener(responses)):
                with self.assertRaisesRegex(release.ReleaseError, message):
                    release.seal(args, self.policy)
                self.assertFalse(args.output.exists())
        args.readback = self.root / self.name
        with self.assertRaisesRegex(release.ReleaseError, "requires live anonymous readback"):
            release.seal(args, self.policy)
        args.offline_fixture, args.first_publication = True, False
        with self.assertRaisesRegex(release.ReleaseError, "restricted to the isolated test policy"):
            release.seal(args, dict(self.policy, channel="stable"))

    def test_live_seal_checks_bytes_release_metadata_and_final_main(self):
        args = self.seal_inputs()
        responses, download = self.public_responses()
        tag = release.github_api(self.policy) + "/releases/tags/v1.0.0"
        wrong_digest = dict(responses, **{download: b"." * len(self.artifact)})
        wrong_url = copy.deepcopy(responses)
        wrong_url[tag]["assets"][0]["browser_download_url"] = download + "-other"
        mutable = copy.deepcopy(responses)
        mutable[tag]["immutable"] = False
        no_asset_digest = copy.deepcopy(responses)
        del no_asset_digest[tag]["assets"][0]["digest"]
        for body, message in ((wrong_digest, "SHA-256 differs"), (wrong_url, "installer metadata differs"),
                              (mutable, "must be immutable"), (no_asset_digest, "installer metadata differs")):
            with self.subTest(message=message), \
                    patch.object(release, "build_opener", return_value=self.public_opener(body)):
                with self.assertRaisesRegex(release.ReleaseError, message):
                    release.seal(args, self.policy)
                self.assertFalse(args.output.exists())
        with patch.object(release, "public_main", side_effect=["a" * 40, "e" * 40]), \
                patch.object(release, "build_opener", return_value=self.public_opener(responses)):
            with self.assertRaisesRegex(release.ReleaseError, "main changed"):
                release.seal(args, self.policy)
        def move_tag(request, timeout):
            if request.full_url == download:
                tag_ref = tag.replace("/releases/tags/", "/git/ref/tags/")
                responses[tag_ref]["object"]["sha"] = "e" * 40
            return self.public_opener(responses).open(request, timeout)

        with patch.object(release, "build_opener", return_value=argparse.Namespace(open=move_tag)):
            with self.assertRaisesRegex(release.ReleaseError, "Release changed"):
                release.seal(args, self.policy)
        self.assertFalse(args.output.exists())

    def test_live_withdrawal_uses_exact_previous_feed_without_install_download(self):
        previous = self.feed()
        old_data = release.encode_feed(previous)
        args = self.seal_inputs(dict(previous, sequence=2, state="withdrawn"))
        args.first_publication = False
        args.previous = self.root / "previous"
        release.write_publication(args.previous, old_data)
        responses, _ = self.public_responses(old_data + b"\n")
        with patch.object(release, "build_opener", return_value=self.public_opener(responses)):
            with self.assertRaisesRegex(release.ReleaseError, "differs from public main"):
                release.seal(args, self.policy)
        responses, download = self.public_responses(old_data)
        responses.pop(download)
        with patch.object(release, "build_opener", return_value=self.public_opener(responses)):
            release.seal(args, self.policy)
        evidence = json.loads((args.output / "public-readback.json").read_bytes())
        self.assertEqual((evidence["previousFeed"]["sequence"], evidence["feed"]["sequence"], evidence["releaseAsset"]),
                         (1, 2, None))

    def test_live_readback_accepts_only_github_installer_cdn_redirects(self):
        _, installer = self.public_responses()
        cdn = "https://release-assets.githubusercontent.com/github-production-release-asset/15/f?opaque=value"
        handler = release.GitHubReadbackRedirects()
        redirect = handler.redirect_request(release.Request(installer), None, 302, "fixture", {}, cdn)
        self.assertEqual(redirect.full_url, cdn)
        for origin, destination in ((installer, cdn.replace("https", "http", 1)), (installer, "https://example.com/file"),
                                    (installer, cdn.replace("release-assets.githubusercontent.com/", "release-assets.githubusercontent.com@other.invalid/")),
                                    ("https://api.github.com/repos/r/r", cdn)):
            with self.subTest(destination=destination), self.assertRaisesRegex(release.ReleaseError, "redirected outside"):
                handler.redirect_request(release.Request(origin), None, 302, "fixture", {}, destination)

    def test_live_readback_rejects_noncanonical_origin_before_opening(self):
        for url in ("file:///local-copy.exe", "https://api.github.com@elsewhere.invalid/r", "https://api.github.com/r?other=1"):
            with self.subTest(url=url), patch.object(release, "build_opener") as opener:
                with self.assertRaisesRegex(release.ReleaseError, "requires a canonical HTTPS endpoint"):
                    release.read_public(url, 1024)
                opener.assert_not_called()

    def test_publication_rejects_unconfigured_stable_receipt(self):
        official = json.loads(release.INSTALLER_IDENTITIES.read_text(encoding="utf-8"))["official"]
        policy = dict(self.policy, channel="stable", repository=release.APP_REPOSITORY, repositoryId=release.APP_REPOSITORY_ID,
                      bundleUpgradeCode=official["bundle"], msiUpgradeCode=official["msi"])
        receipt = release.decode_object(self.receipt.read_bytes())
        receipt["channel"] = "official"
        receipt["appUpdateTrust"] = {"channel": "stable", "repository": release.APP_REPOSITORY,
                                     "repositoryId": 0, "source": ""}
        with self.assertRaisesRegex(release.ReleaseError, "local verification only"):
            release.from_receipt(receipt, policy, 1, "active")

    def test_independent_verification_binds_trust_and_setup_bytes(self):
        raw = self.receipt.read_bytes()
        receipt = release.decode_object(raw)
        release.verify_candidate_evidence(self.evidence(), receipt, raw)
        for change in ("appUpdateTrust", "releaseTrust", "appPolicySha256", "installerReceipt", "installer"):
            with self.subTest(change=change):
                evidence = self.evidence()
                evidence[change] = {}
                with self.assertRaises(release.ReleaseError):
                    release.verify_candidate_evidence(evidence, receipt, raw)

    def test_independent_verification_requires_the_same_approved_wix_lock_and_tools(self):
        cases = (
            ("build lock absent", ("receipt", "toolLock"), None, "approved WiX tool lock identity"),
            ("legacy build audit", ("receipt", "tools", "toolLock", "schemaVersion"), 1, "schema 2 WiX tool audit for build"),
            ("old report has no extraction", ("evidence", "extractionEvidence"), None, "different WiX tool lock"),
            ("independent lock differs", ("evidence", "extractionEvidence", "toolLock", "sha256"), "0" * 64, "different WiX tool lock"),
            ("extraction audit lock differs", ("evidence", "extractionEvidence", "tools", "toolLock", "sizeBytes"),
             1024, "schema 2 WiX tool audit for extract"),
            ("extraction scope differs", ("evidence", "extractionEvidence", "tools", "toolLock", "scope"),
             "build", "schema 2 WiX tool audit for extract"),
            ("extraction audit inputs differ", ("evidence", "extractionEvidence", "tools", "toolLock", "verifiedSections",
             "extract", "inputs", "dotnet", "sha256"), "0" * 64, "approved WiX extraction inputs"),
        )
        for role in ("wix", "extractor", "dotnet"):
            cases += ((role + " hash differs", ("evidence", "extractionEvidence", "tools", role, "sha256"),
                       "0" * 64, "WiX tool SHA-256 differs or is missing for " + role),)
        for label, path, value, message in cases:
            with self.subTest(label=label):
                records = {"receipt": release.decode_object(self.receipt.read_bytes()), "evidence": self.evidence()}
                target = records
                for name in path[:-1]:
                    target = target[name]
                if value is None:
                    target.pop(path[-1])
                else:
                    target[path[-1]] = value
                raw = json.dumps(records["receipt"]).encode("utf-8")
                records["evidence"]["installerReceipt"] = {"sizeBytes": len(raw), "sha256": hashlib.sha256(raw).hexdigest()}
                with self.assertRaisesRegex(release.ReleaseError, message):
                    release.verify_candidate_evidence(records["evidence"], records["receipt"], raw)

    def test_official_release_requires_separate_compiled_content_pin(self):
        official = json.loads(release.INSTALLER_IDENTITIES.read_text(encoding="utf-8"))["official"]
        policy = dict(self.policy, channel="stable", repository=release.APP_REPOSITORY, repositoryId=release.APP_REPOSITORY_ID,
                      bundleUpgradeCode=official["bundle"], msiUpgradeCode=official["msi"])
        receipt = release.decode_object(self.receipt.read_bytes())
        receipt["channel"] = "official"
        receipt["bundleUpgradeCode"] = official["bundle"]
        receipt["msiUpgradeCode"] = official["msi"]
        receipt["artifact"]["name"] = "WallpaperHUD-1.0.0-win-x64-setup.exe"
        trust = release.policy_fingerprint(policy)
        receipt["appUpdateTrust"] = trust
        receipt["releaseTrust"] = {
            "channel": "stable", "readyForPublication": True,
            "app": {"repository": policy["repository"], "repositoryId": str(policy["repositoryId"]),
                    "source": trust["source"]},
            "content": {"publicKeySha256": None},
        }
        with self.assertRaisesRegex(release.ReleaseError, "independently configured"):
            release.from_receipt(receipt, policy, 1, "active")
        receipt["releaseTrust"]["content"]["publicKeySha256"] = "3" * 64
        self.assertEqual(release.from_receipt(receipt, policy, 1, "active")["channel"], "stable")

if __name__ == "__main__":
    unittest.main()
