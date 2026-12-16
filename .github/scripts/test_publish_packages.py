"""Check that publication never points clients at a partial repository."""

from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest
from unittest.mock import patch


publisher = runpy.run_path(Path(__file__).with_name("publish-packages.py"))
publish = publisher["publish"]
APT_INDEX = publisher["APT_INDEX"].as_posix()
RPM_POINTERS = [path.as_posix() for path in publisher["RPM_POINTERS"]]
PACKAGE = "apt/pool/main/b/biopass/example/biopass.deb"
CANONICAL_INDEX = "apt/dists/stable/main/binary-amd64/Packages.gz"
HASH_INDEX = "apt/dists/stable/main/binary-amd64/by-hash/SHA256/example"
RPM_METADATA = "rpm/snapshots/2.0.0/x86_64/example/repodata/repomd.xml"
INSTALLER = publisher["SOURCE_ROOT"] / publisher["INSTALLER"]


class Bucket:
    def __init__(self):
        self.objects = {}
        self.writes = []
        self.fail_on = None

    def put(self, path, key, immutable=False):
        if key == self.fail_on:
            raise OSError("simulated interrupted upload")
        data = path.read_bytes()
        if immutable and key in self.objects and self.objects[key] != data:
            raise ValueError(f"immutable object already exists: {key}")
        self.objects[key] = data
        self.writes.append((key, immutable))


class PublishTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.bucket = Bucket()
        self.old_pointers = dict.fromkeys((APT_INDEX, *RPM_POINTERS), b"old")
        self.bucket.objects.update(self.old_pointers)
        for key in (APT_INDEX, *RPM_POINTERS, "rpm/biopass.repo", "install.sh", PACKAGE, CANONICAL_INDEX,
                    HASH_INDEX, RPM_METADATA):
            path = self.root / key
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"new")

    def test_uploads_payload_before_switching_indexes(self):
        self.assertTrue(publish(self.root, self.bucket, lambda: True))
        self.assertCountEqual(self.bucket.writes[:3], [(key, True) for key in (PACKAGE, HASH_INDEX, RPM_METADATA)])
        self.assertEqual(self.bucket.writes[-3:], [(key, False) for key in self.old_pointers])
        self.assertTrue(publish(self.root, self.bucket, lambda: True))

    def test_retry_after_interrupted_upload(self):
        self.bucket.fail_on = RPM_METADATA
        with self.assertRaises(OSError):
            publish(self.root, self.bucket, lambda: True)
        for key, value in self.old_pointers.items():
            self.assertEqual(self.bucket.objects[key], value)

        self.bucket.fail_on = None
        self.assertTrue(publish(self.root, self.bucket, lambda: True))
        for key in self.old_pointers:
            self.assertEqual(self.bucket.objects[key], b"new")

    def test_release_superseded_during_upload_leaves_indexes_intact(self):
        self.assertFalse(publish(self.root, self.bucket, lambda: False))
        self.assertTrue(all(immutable for _, immutable in self.bucket.writes))
        for key, value in self.old_pointers.items():
            self.assertEqual(self.bucket.objects[key], value)

    def test_prerelease_and_missing_packages_are_rejected(self):
        with self.assertRaisesRegex(ValueError, "Expected a stable release tag"):
            publisher["release_packages"](self.root, "2.0.0-rc1")
        with self.assertRaisesRegex(ValueError, "Missing release packages"):
            publisher["release_packages"](self.root, "2.0.0")

    def test_r2_reuses_existing_immutable_object_only_if_digest_matches(self):
        r2 = publisher["R2"]("https://r2.example.invalid", "test-bucket")
        source = self.root / PACKAGE
        precondition_failed = subprocess.CompletedProcess([], 1, b"", b"(PreconditionFailed)")
        head = subprocess.CompletedProcess([], 0, b'{"Metadata":{"sha256":"wrong"}}', b"")
        with patch("subprocess.run", side_effect=(precondition_failed, head)) as run:
            with self.assertRaisesRegex(ValueError, "exists with different contents"):
                r2.put(source, PACKAGE, immutable=True)
            args = run.call_args_list[0].args[0]
            self.assertIn("--if-none-match", args)
            self.assertEqual(args[args.index("--key") + 1], f"biopass/{PACKAGE}")
        digest = publisher["checksum"](source)
        head.stdout = head.stdout.replace(b"wrong", digest.encode())
        with patch("subprocess.run", side_effect=(precondition_failed, head)):
            r2.put(source, PACKAGE, immutable=True)


class InstallerTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.target = Path(temp.name) / "install.sh"

    def render(self, tag, source=INSTALLER):
        publisher["render_installer"](source, self.target, tag)
        return self.target.read_text(encoding="utf-8")

    def test_fills_in_the_release(self):
        text = self.render("2.1.1")
        self.assertIn("\n  tag=2.1.1\n", text)
        self.assertIn("\n  version=2.1.1\n", text)
        self.assertIsNone(publisher["INSTALLER_PLACEHOLDER"].search(text))
        subprocess.run(["bash", "-n", self.target], check=True)

    def test_v_tag_keeps_the_tag_for_the_download(self):
        text = self.render("v2.1.1")
        self.assertIn("\n  tag=v2.1.1\n", text)
        self.assertIn("\n  version=2.1.1\n", text)

    def test_rejects_a_source_it_cannot_fill_in(self):
        source = self.target.with_name("source.sh")
        for text, message in (
            ("version=2.1.1\n", "no @TAG@ placeholder"),
            ("tag=@TAG@\n", "no @VERSION@ placeholder"),
            ("tag=@TAG@\nversion=@VERSION@\narch=@ARCH@\n", "unknown placeholder: @ARCH@"),
        ):
            source.write_text(text, encoding="utf-8")
            with self.assertRaisesRegex(ValueError, message):
                self.render("2.1.1", source)
        with self.assertRaisesRegex(ValueError, "Expected a stable release tag"):
            self.render("2.1.1-rc1")
        self.assertFalse(self.target.exists())

    def test_unfilled_installer_refuses_to_run(self):
        result = subprocess.run(["bash", INSTALLER], capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn("Run the published installer", result.stderr)


if __name__ == "__main__":
    unittest.main()
