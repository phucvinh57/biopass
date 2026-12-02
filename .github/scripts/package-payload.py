"""Add and verify the signed repository configuration in the stable packages."""

import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from package_signing import command


SOURCE_ROOT = Path(__file__).resolve().parents[2]
RPM_REPO = SOURCE_ROOT / "app/src-tauri/scripts/biopass.repo"
APT_SOURCE = "/etc/apt/sources.list.d/biopass.sources"
DNF_REPO = "/etc/yum.repos.d/biopass.repo"
RPM_KEY = "/etc/pki/rpm-gpg/RPM-GPG-KEY-biopass"
RPM_ARCH = {"amd64": "x86_64", "arm64": "aarch64"}


def prepare(directory, public_key):
    # Deb822 uses a continuation line containing a dot for blank lines.
    armor = public_key.read_text(encoding="ascii")
    sources = directory / "biopass.sources"
    sources.write_text(
        "Types: deb\nURIs: https://packages.phucvinh57.dev/biopass/apt\n"
        "Suites: stable\nComponents: main\nSigned-By:\n"
        + "".join(f" {line or '.'}\n" for line in armor.splitlines()),
        encoding="ascii",
    )
    sources.chmod(0o644)
    public_key.chmod(0o644)
    config = {"bundle": {"linux": {
        "deb": {"files": {APT_SOURCE: str(sources.resolve())}},
        "rpm": {"files": {DNF_REPO: str(RPM_REPO), RPM_KEY: str(public_key.resolve())}},
    }}}
    (directory / "tauri-bundle.json").write_text(json.dumps(config), encoding="utf-8")


def finalize_deb(package, version, arch, source, scratch):
    fields = command("dpkg-deb", "--field", package, "Package", "Version", "Architecture").decode().splitlines()
    if fields != ["Package: biopass", f"Version: {version}", f"Architecture: {arch}"]:
        raise ValueError(f"Unexpected DEB identity in {package}: {fields}")
    raw = scratch / "raw"
    command("dpkg-deb", "--raw-extract", package, raw)
    conffiles = raw / "DEBIAN/conffiles"
    entries = conffiles.read_text(encoding="utf-8").splitlines() if conffiles.exists() else []
    if APT_SOURCE not in entries:
        entries.append(APT_SOURCE)
        conffiles.write_text("\n".join(entries) + "\n", encoding="utf-8")
    rebuilt = scratch / package.name
    command("dpkg-deb", "--root-owner-group", "--build", raw, rebuilt)
    rebuilt.replace(package)

    listing = command("dpkg-deb", "--contents", package).decode().splitlines()
    entries = [line.split()[:2] for line in listing if line.split()[-1] == f".{APT_SOURCE}"]
    if len(entries) != 1 or entries[0][0] != "-rw-r--r--" or entries[0][1] not in {"root/root", "0/0"}:
        raise ValueError(f"Unexpected ownership or mode for {APT_SOURCE} in {package}: {entries}")
    extracted = scratch / "extracted"
    command("dpkg-deb", "--extract", package, extracted)
    if (extracted / APT_SOURCE.lstrip("/")).read_bytes() != source.read_bytes():
        raise ValueError(f"Unexpected APT source in {package}")
    control = scratch / "control"
    command("dpkg-deb", "--control", package, control)
    if APT_SOURCE not in (control / "conffiles").read_text(encoding="utf-8").splitlines():
        raise ValueError(f"Missing APT conffile in {package}")


def verify_rpm(package, version, arch, public_key, scratch):
    fields = command("rpm", "-qp", "--qf", "%{NAME} %{VERSION} %{RELEASE} %{ARCH}", package)
    if fields.decode() != f"biopass {version} 1 {arch}":
        raise ValueError(f"Unexpected RPM identity in {package}: {fields!r}")
    listing = command(
        "rpm", "-qp", "--qf", "[%{FILENAMES}\t%{FILEMODES:perms}\t%{FILEUSERNAME}\t%{FILEGROUPNAME}\n]",
        package,
    ).decode().splitlines()
    for path in (DNF_REPO, RPM_KEY):
        entries = [line for line in listing if line.startswith(f"{path}\t")]
        if entries != [f"{path}\t-rw-r--r--\troot\troot"]:
            raise ValueError(f"Unexpected ownership or mode for {path} in {package}: {entries}")
    # rpm2cpio extracts payload files without running RPM scriptlets.
    with subprocess.Popen(("rpm2cpio", package), stdout=subprocess.PIPE, cwd=scratch) as archive:
        try:
            command("cpio", "--extract", "--make-directories", f".{DNF_REPO}", f".{RPM_KEY}",
                    cwd=scratch, stdin=archive.stdout)
        finally:
            archive.stdout.close()
        if archive.wait() != 0:
            raise ValueError(f"Could not extract {package}")
    for path, expected in ((DNF_REPO, RPM_REPO), (RPM_KEY, public_key)):
        if (scratch / path.lstrip("/")).read_bytes() != expected.read_bytes():
            raise ValueError(f"Unexpected content for {path} in {package}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("public_key", type=Path)
    parser.add_argument("--bundle", type=Path)
    parser.add_argument("--version")
    parser.add_argument("--arch", choices=RPM_ARCH)
    args = parser.parse_args()
    if args.bundle is None:
        prepare(args.directory, args.public_key)
        return
    if args.version is None or args.arch is None:
        parser.error("--bundle requires --version and --arch")
    rpm_arch = RPM_ARCH[args.arch]
    deb = args.bundle / "deb" / f"biopass_{args.version}_{args.arch}.deb"
    rpm = args.bundle / "rpm" / f"biopass-{args.version}-1.{rpm_arch}.rpm"
    for package in (deb, rpm):
        if list(package.parent.glob(f"*{package.suffix}")) != [package]:
            raise ValueError(f"Expected exactly {package}")
    with tempfile.TemporaryDirectory(prefix="biopass-payload-", dir=args.bundle.resolve()) as scratch:
        scratch = Path(scratch)
        finalize_deb(deb, args.version, args.arch, args.directory / "biopass.sources", scratch)
        verify_rpm(rpm.resolve(), args.version, rpm_arch, args.public_key, scratch)


if __name__ == "__main__":
    main()
