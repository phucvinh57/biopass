#!/bin/bash
# Builds the directory that is copied into a guest as /opt/biopass-check.
# Sourced after common.sh.

# expected_files <deb|rpm>: the installed paths the package must contain,
# read from the bundler config so the list cannot drift from the package.
expected_files() {
  python3 -I - "$REPO_ROOT/app/src-tauri/tauri.conf.json" "$1" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as f:
    conf = json.load(f)
for path in sorted(conf["bundle"]["linux"][sys.argv[2]]["files"]):
    print(path)
PY
}

# make_bundle <dir> <deb|rpm|aur> <package file>
make_bundle() {
  local dir=$1 fmt=$2 pkg=$3
  mkdir -p "$dir/pkg"
  cp -R "$TEST_DIR/guest/." "$dir/"
  cp "$pkg" "$dir/pkg/"
  # The settings a new store gets (20-pam) and the PAM guide whose Arch edit
  # 20-pam and 90-uninstall apply word for word.
  cp "$REPO_ROOT/auth/test/config/defaults.yaml" "$dir/fixtures/config.yaml"
  mkdir -p "$dir/docs"
  cp "$REPO_ROOT/docs/PAM.md" "$dir/docs/"
  case "$fmt" in
    deb | rpm) expected_files "$fmt" >"$dir/expected-files" ;;
    aur)
      # The AUR package repackages the deb and moves the PAM module.
      expected_files deb | sed 's|^/lib/security/|/usr/lib/security/|' |
        grep -v '^/usr/share/pam-configs/' >"$dir/expected-files"
      mkdir -p "$dir/aur"
      cp "$REPO_ROOT/aur/PKGBUILD" "$REPO_ROOT/aur/biopass-bin.install" "$dir/aur/"
      ;;
    *) die "unknown package format '$fmt'" ;;
  esac
}
