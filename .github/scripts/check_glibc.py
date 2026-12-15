#!/usr/bin/env python3
"""Fail when a shipped binary needs a glibc newer than the one we promise.

The release job builds on Ubuntu 26.04, whose glibc is 2.43. Debian 13 has
2.41 and Ubuntu 24.04 has 2.39, so a binary that binds a newer symbol version
installs fine and then dies at startup with "version `GLIBC_2.43' not found".
glibc 2.43 moved the SVID errno handling of sqrtf and other float math
functions to new symbols, so the floor can move without a source change.

Usage: check_glibc.py MAX [--require PATH]... [PATH ...]

PATHs may be globs; a missing one is reported and skipped. With no PATH, the
packaged build outputs are checked. A --require PATH must match something, so
a caller that builds a binary can't pass by checking nothing.
"""

import glob
import re
import shutil
import subprocess
import sys
from pathlib import Path

# The ELF files the packages ship (tauri.conf.json bundle files), plus the app
# binary. The Tauri-built gstreamer plugin is left out: cargo builds it from
# the Rust toolchain, not from this tree.
DEFAULT_PATHS = [
    "auth/build/pam/libbiopass_pam.so",
    "auth/build/pam/biopass-helper",
    "auth/build/keyring/biopass-keyring",
    "auth/build/store/biopass-store",
    "auth/build/models/biopass-models",
    "auth/build/face/*/libbiopass_*.so",
    "auth/build/onnxruntime/lib/libonnxruntime.so.1.*.*",
    "auth/build/libcamera-bundle/libcamera*.so*",
    "auth/build/libcamera-bundle/libcamera/ipa/*.so",
    "auth/build/libcamera-bundle/libcamera/softisp_ipa_proxy",
    "app/src-tauri/target/release/biopass",
]

SYMBOL_VERSION = re.compile(r"GLIBC_(\d+(?:\.\d+)+)")


def fail(message):
    sys.exit(f"check_glibc.py: {message}")


def newest_glibc(path):
    """Newest GLIBC_x.y the binary needs, as (tuple, text). None when it names none."""
    result = subprocess.run(
        ["readelf", "--dyn-syms", "--wide", str(path)],
        capture_output=True,
        text=True,
        check=True,
    )
    versions = SYMBOL_VERSION.findall(result.stdout)
    if not versions:
        return None, None
    newest = max(tuple(int(part) for part in version.split(".")) for version in versions)
    return newest, ".".join(str(part) for part in newest)


def expand(patterns):
    paths = []
    for pattern in patterns:
        matches = [match for match in glob.glob(pattern) if Path(match).is_file()]
        if not matches:
            print(f"check_glibc.py: {pattern}: not found, skipped")
        paths.extend(matches)
    return sorted(set(paths))


def parse(argv):
    """Floor version, --require paths and the paths to check."""
    if not argv:
        fail("usage: check_glibc.py MAX [--require PATH]... [PATH ...]")
    floor_text, rest = argv[0], argv[1:]
    required = []
    patterns = []
    while rest:
        argument = rest.pop(0)
        if argument == "--require":
            if not rest:
                fail("--require needs a path")
            required.append(rest.pop(0))
        elif argument.startswith("--require="):
            required.append(argument.split("=", 1)[1])
        else:
            patterns.append(argument)
    try:
        floor = tuple(int(part) for part in floor_text.split("."))
    except ValueError:
        fail(f"not a glibc version: {floor_text}")
    return floor, required, patterns or DEFAULT_PATHS


def main(argv):
    floor, required, patterns = parse(argv)
    if shutil.which("readelf") is None:
        fail("readelf not found; install binutils")

    for pattern in required:
        # Same filter as expand(): a directory match is not a binary to check.
        if not [match for match in glob.glob(pattern) if Path(match).is_file()]:
            fail(f"{pattern} not found; it must be built before this check runs")

    paths = expand(patterns + required)
    if not paths:
        fail("no binaries to check")

    too_new = []
    for path in paths:
        version, text = newest_glibc(path)
        print(f"{path}: GLIBC_{text or 'none'}")
        if version is not None and version > floor:
            too_new.append((path, text))
    if too_new:
        found = "\n".join(f"  {path}: GLIBC_{text}" for path, text in too_new)
        fail(
            f"these need a glibc newer than {argv[0]} and won't start on the "
            f"oldest supported distributions:\n{found}\n"
            "Lower the requirement (build flag or older build image); do not "
            "raise the floor."
        )


if __name__ == "__main__":
    main(sys.argv[1:])
