"""Assemble and publish the signed Biopass APT and RPM repositories."""

import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from urllib.request import Request, urlopen


# The bucket serves several projects; everything Biopass publishes lives under this prefix.
KEY_PREFIX = "biopass"
PUBLIC_URL = f"https://packages.phucvinh57.dev/{KEY_PREFIX}"
INSTALLER = Path("install.sh")
APT_ARCHES = ("amd64", "arm64")
RPM_ARCHES = ("x86_64", "aarch64")
STABLE_TAG = re.compile(r"v?[0-9]+\.[0-9]+\.[0-9]+")
ASSET_NAME = re.compile(r"[A-Za-z0-9._+-]+")
APT_RELEASE = Path("apt/dists/stable")
APT_INDEX = APT_RELEASE / "InRelease"
RPM_POINTERS = tuple(Path("rpm/stable", arch, "mirrorlist") for arch in RPM_ARCHES)
# Cloudflare bot protection returns 403 to the default Python-urllib user agent.
USER_AGENT = "biopass-package-publisher (+https://github.com/phucvinh57/biopass)"


def command(*args, **kwargs):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, **kwargs).stdout


def checksum(path, algorithm="sha256"):
    with path.open("rb") as source:
        return hashlib.file_digest(source, algorithm).hexdigest()


def release_packages(assets, tag):
    if not STABLE_TAG.fullmatch(tag):
        raise ValueError(f"Expected a stable release tag, got {tag!r}")
    version = tag.removeprefix("v")
    packages = {}
    expected = {(".deb", arch) for arch in APT_ARCHES} | {(".rpm", arch) for arch in RPM_ARCHES}
    for asset in sorted(assets.iterdir()):
        if asset.suffix not in {".deb", ".rpm"}:
            continue
        if not asset.is_file() or not ASSET_NAME.fullmatch(asset.name):
            raise ValueError(f"Invalid package asset: {asset.name!r}")
        if asset.suffix == ".deb":
            fields = command("dpkg-deb", "-f", asset, "Package", "Version", "Architecture")
            control = dict(line.split(": ", 1) for line in fields.decode().splitlines())
            name, actual_version, arch = (control[key] for key in ("Package", "Version", "Architecture"))
        else:
            fields = command("rpm", "-qp", "--qf", "%{NAME}\n%{VERSION}\n%{ARCH}\n%{RELEASE}\n", asset)
            name, actual_version, arch, revision = fields.decode().splitlines()
            if not re.fullmatch(r"[1-9][0-9]*", revision):
                raise ValueError(f"Expected a stable RPM revision, got {revision!r} in {asset.name}")
        identity = (asset.suffix, arch)
        if name != "biopass" or actual_version != version or identity not in expected:
            raise ValueError(f"Unexpected package: {asset.name} ({name}, {actual_version}, {arch})")
        if identity in packages:
            raise ValueError(f"Duplicate {identity[0]} package for {arch}")
        packages[identity] = asset
    missing = expected - packages.keys()
    if missing:
        raise ValueError(f"Missing release packages: {sorted(missing)}")
    return packages


def sign_file(source, target, fingerprint, mode):
    command(
        "gpg", "--batch", "--no-tty", "--local-user", fingerprint, "--digest-algo", "SHA256",
        "--armor", "--output", target, mode, source,
    )


def build_apt(root, packages, fingerprint):
    apt_root = root / "apt"
    release_dir = root / APT_RELEASE
    for arch in APT_ARCHES:
        asset = packages[".deb", arch]
        pool = Path("pool/main/b/biopass", checksum(asset))
        (apt_root / pool).mkdir(parents=True)
        shutil.copyfile(asset, apt_root / pool / asset.name)

        index_dir = release_dir / "main" / f"binary-{arch}"
        index_dir.mkdir(parents=True)
        index = command("apt-ftparchive", "packages", pool, cwd=apt_root)
        (index_dir / "Packages").write_bytes(index)
        (index_dir / "Packages.gz").write_bytes(gzip.compress(index, mtime=0))

    fields = {
        "Origin": "Biopass", "Label": "Biopass", "Suite": "stable", "Codename": "stable",
        "Architectures": " ".join(APT_ARCHES), "Components": "main", "Acquire-By-Hash": "yes",
    }
    options = [f"-o=APT::FTPArchive::Release::{name}={value}" for name, value in fields.items()]
    release = release_dir / "Release"
    release.write_bytes(command("apt-ftparchive", *options, "release", release_dir))
    sign_file(release, root / APT_INDEX, fingerprint, "--clearsign")
    release.unlink()

    for index in release_dir.glob("main/binary-*/Packages*"):
        for algorithm in ("sha256", "sha512"):
            by_hash = index.parent / "by-hash" / algorithm.upper() / checksum(index, algorithm)
            by_hash.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(index, by_hash)


def build_rpm(root, packages, fingerprint, public_key, tag):
    gpg = shutil.which("gpg")
    if gpg is None:
        raise ValueError("GnuPG is required to sign RPMs")
    with tempfile.TemporaryDirectory(dir=root.parent, prefix="rpm-") as scratch:
        scratch = Path(scratch)
        rpm_db = scratch / "rpmdb"
        command("rpmkeys", "--dbpath", rpm_db, "--import", public_key)
        for arch, pointer in zip(RPM_ARCHES, RPM_POINTERS, strict=True):
            asset = packages[".rpm", arch]
            repo = scratch / arch
            repo.mkdir()
            signed_package = repo / asset.name
            shutil.copyfile(asset, signed_package)
            command(
                "rpmsign", "--resign", "--define", f"__gpg {gpg}",
                "--define", f"_gpg_name {fingerprint}", signed_package,
            )
            verification = command(
                "rpmkeys", "--dbpath", rpm_db, "--checksig", signed_package,
                env={**os.environ, "LC_ALL": "C"},
            )
            if b" signatures OK" not in verification:
                raise ValueError(f"Expected a signed RPM: {asset.name}")
            command("createrepo_c", "--unique-md-filenames", "--compress-type", "gz", repo)
            metadata = repo / "repodata" / "repomd.xml"
            signature = metadata.with_suffix(".xml.asc")
            sign_file(metadata, signature, fingerprint, "--detach-sign")
            snapshot = Path("rpm/snapshots", tag, arch, checksum(signature))
            (root / snapshot).parent.mkdir(parents=True, exist_ok=True)
            shutil.move(repo, root / snapshot)
            (root / pointer).parent.mkdir(parents=True)
            (root / pointer).write_text(f"{PUBLIC_URL}/{snapshot.as_posix()}/\n", encoding="utf-8")

    (root / "rpm" / "biopass.repo").write_text(
        "[biopass]\nname=Biopass\n"
        f"mirrorlist={PUBLIC_URL}/rpm/stable/$basearch/mirrorlist\n"
        "enabled=1\ngpgcheck=1\nrepo_gpgcheck=1\n"
        "gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-biopass\n",
        encoding="utf-8",
    )


class R2:
    def __init__(self, endpoint, bucket):
        self.cli = ("aws", "--endpoint-url", endpoint, "--region", "auto", "s3api")
        self.bucket = bucket

    def put(self, path, key, immutable=False):
        digest = checksum(path)
        object_args = ("--bucket", self.bucket, "--key", f"{KEY_PREFIX}/{key}")
        cache = "public, max-age=31536000, immutable" if immutable else "no-store"
        content_type = "application/octet-stream"
        if key.endswith(("/mirrorlist", ".repo", ".sh")):
            content_type = "text/plain; charset=utf-8"
        args = [
            *self.cli, "put-object", *object_args, "--body", path, "--cache-control", cache,
            "--content-type", content_type, "--metadata", f"sha256={digest}",
        ]
        if immutable:
            args.extend(("--if-none-match", "*"))
        result = subprocess.run(args, capture_output=True)
        if result.returncode == 0:
            return
        if immutable and b"(PreconditionFailed)" in result.stderr:
            existing = json.loads(command(*self.cli, "head-object", *object_args))
            if existing.get("Metadata", {}).get("sha256") == digest:
                return
            raise ValueError(f"R2 object already exists with different contents: {key}")
        raise ValueError(f"R2 upload failed for {key}: {result.stderr.decode().strip()}")


def is_latest_release(repository, tag):
    release = json.loads(command("gh", "api", f"repos/{repository}/releases/latest"))
    return not release["draft"] and not release["prerelease"] and release["tag_name"] == tag


def publish(root, r2, still_latest):
    canonical_indexes = sorted(
        index.relative_to(root) for index in (root / APT_RELEASE).glob("main/binary-*/Packages*")
    )
    pointers = (APT_INDEX, *RPM_POINTERS)
    public_keys = sorted(path.relative_to(root) for path in (root / "keys").glob("*.asc"))
    before_pointers = (*public_keys, *canonical_indexes, Path("rpm/biopass.repo"), INSTALLER)
    mutable = {*before_pointers, *pointers}
    for path in sorted(root.rglob("*")):
        relative = path.relative_to(root)
        if path.is_file() and relative not in mutable:
            r2.put(path, relative.as_posix(), immutable=True)

    if not still_latest():
        print("Skipping index updates because a newer stable release is available.")
        return False

    for relative in (*before_pointers, *pointers):
        r2.put(root / relative, relative.as_posix())
    return True


def verify_public(root, public_key):
    keys = [public_key.relative_to(root), APT_INDEX, Path("rpm/biopass.repo"), INSTALLER, *RPM_POINTERS]
    for pointer in RPM_POINTERS:
        snapshot = (root / pointer).read_text(encoding="utf-8").strip().removeprefix(f"{PUBLIC_URL}/")
        keys.extend(Path(snapshot, "repodata", name) for name in ("repomd.xml", "repomd.xml.asc"))
    for key in keys:
        expected = (root / key).read_bytes()
        try:
            request = Request(f"{PUBLIC_URL}/{key.as_posix()}", headers={"User-Agent": USER_AGENT})
            with urlopen(request, timeout=20) as response:
                actual = response.read(len(expected) + 1)
        except OSError as error:
            raise ValueError(f"Could not fetch public object {key}: {error}") from error
        if actual != expected:
            raise ValueError(f"Public package host is not serving the published {key}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("assets", type=Path)
    args = parser.parse_args()

    names = (
        "GITHUB_REPOSITORY", "PACKAGE_SIGNING_KEY", "PACKAGE_SIGNING_FINGERPRINT", "R2_ENDPOINT",
        "R2_BUCKET", "AWS_ACCESS_KEY_ID", "AWS_SECRET_ACCESS_KEY",
    )
    missing = [name for name in names if not os.environ.get(name)]
    if missing:
        raise ValueError(f"Missing publishing configuration: {', '.join(missing)}")
    private_key = os.environ.pop("PACKAGE_SIGNING_KEY").encode()
    fingerprint = os.environ["PACKAGE_SIGNING_FINGERPRINT"].upper()
    if not re.fullmatch(r"[A-F0-9]{40}", fingerprint):
        raise ValueError("PACKAGE_SIGNING_FINGERPRINT must be a full OpenPGP fingerprint")

    packages = release_packages(args.assets, args.tag)
    repository = os.environ["GITHUB_REPOSITORY"]
    with tempfile.TemporaryDirectory(prefix="biopass-", dir=os.environ.get("RUNNER_TEMP")) as scratch:
        scratch = Path(scratch)
        root = scratch / "public"
        gnupg = scratch / "gnupg"
        gnupg.mkdir(mode=0o700)
        os.environ["GNUPGHOME"] = str(gnupg)
        try:
            command("gpg", "--batch", "--import", input=private_key)
            keys = command("gpg", "--batch", "--with-colons", "--list-secret-keys", fingerprint)
            fingerprints = (line.split(":")[9] for line in keys.decode().splitlines() if line.startswith("fpr:"))
            primary = next(fingerprints, None)
            if primary != fingerprint:
                raise ValueError("PACKAGE_SIGNING_FINGERPRINT must match the imported primary key")
            public_key = root / "keys" / f"{fingerprint}.asc"
            public_key.parent.mkdir(parents=True)
            public_key.write_bytes(command("gpg", "--batch", "--armor", "--export", fingerprint))
            if not public_key.stat().st_size:
                raise ValueError("The signing key does not match PACKAGE_SIGNING_FINGERPRINT")
            build_apt(root, packages, fingerprint)
            shutil.copyfile(Path(__file__).resolve().parents[2] / INSTALLER, root / INSTALLER)
            build_rpm(root, packages, fingerprint, public_key, args.tag)
            r2 = R2(os.environ["R2_ENDPOINT"], os.environ["R2_BUCKET"])
            if publish(root, r2, lambda: is_latest_release(repository, args.tag)):
                verify_public(root, public_key)
                print(f"Published Biopass {args.tag} at {PUBLIC_URL}")
        finally:
            subprocess.run(("gpgconf", "--kill", "gpg-agent"), check=False)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
