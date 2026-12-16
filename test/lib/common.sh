#!/bin/bash
# Shared host-side helpers for the container and VM checks. Sourced, not run.
# shellcheck disable=SC2034  # variables here are read by the scripts sourcing this

REPO_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
TEST_DIR=$REPO_ROOT/test
# Local state (SSH key, cloud images). Git-ignored; never commit it.
STATE_DIR=${BIOPASS_VM_DIR:-$TEST_DIR/vms}
BUNDLE_OUT=$REPO_ROOT/app/src-tauri/target/release/bundle

# Exit codes shared by every entry point.
EX_FAIL=1  # a check failed
EX_USAGE=2 # missing tool, bad arguments, or refused to run
EX_SKIP=77 # nothing ran

log() { printf '==> %s\n' "$*" >&2; }
warn() { printf 'warning: %s\n' "$*" >&2; }
die() {
  printf 'error: %s\n' "$*" >&2
  exit "$EX_USAGE"
}

# worse_rc <worst so far> <rc>: prints the worse of the two exit codes. A
# usage error beats a failure, a failure beats a pass, a pass beats skipped.
# Any other code (a crashed guest, podman or ssh) counts as a failure.
worse_rc() {
  local worst=$1 rc=$2
  case "$rc" in
    0 | "$EX_FAIL" | "$EX_USAGE" | "$EX_SKIP") ;;
    *) rc=$EX_FAIL ;;
  esac
  case "$rc:$worst" in
    "$EX_USAGE":*) worst=$EX_USAGE ;;
    "$EX_FAIL:$EX_USAGE") ;;
    "$EX_FAIL":*) worst=$EX_FAIL ;;
    "0:$EX_SKIP") worst=0 ;;
  esac
  printf '%s\n' "$worst"
}

# container_engine: prints podman or docker, honouring CONTAINER_ENGINE.
container_engine() {
  if [ -n "${CONTAINER_ENGINE:-}" ]; then
    printf '%s\n' "$CONTAINER_ENGINE"
  elif command -v podman >/dev/null 2>&1; then
    echo podman
  elif command -v docker >/dev/null 2>&1; then
    echo docker
  else
    return 1
  fi
}

all_distros() {
  local f
  for f in "$TEST_DIR"/distros/*.env; do
    basename "$f" .env
  done
}

# vm_distros: the distros with a pinned cloud image (test/kvm/vm.sh).
vm_distros() {
  local f
  for f in "$TEST_DIR"/distros/*.env; do
    grep -q '^CLOUD_URL=' "$f" && basename "$f" .env
  done
}

# load_distro <id>: sets FAMILY, BASE_IMAGE, PKG_FMT, and for VM distros
# CLOUD_URL, CLOUD_SHA256, OSINFO, HEADLESS_PKGS, DESKTOP_PKGS, DM_SERVICE, DM_PAM.
load_distro() {
  local file=$TEST_DIR/distros/$1.env
  [ -f "$file" ] || die "unknown distro '$1' (have: $(all_distros | tr '\n' ' '))"
  # shellcheck source=/dev/null
  . "$file"
}

# build_image <distro>: loads the distro and builds its guest image
# biopass-verify-runtime:<distro>; prints the tag.
build_image() {
  local engine image
  engine=$(container_engine) || die "no container engine (run 'make verify-setup')"
  load_distro "$1"
  image=biopass-verify-runtime:$1
  log "[$1] building guest image $image"
  "$engine" build -q --target runtime --build-arg "BASE=$BASE_IMAGE" \
    -f "$TEST_DIR/container/$FAMILY.Containerfile" -t "$image" "$TEST_DIR/container" >/dev/null ||
    die "cannot build $image"
  printf '%s\n' "$image"
}

# new_log_dir <backend> <distro>: creates and prints the log dir of this run.
new_log_dir() {
  local dir
  dir=$REPO_ROOT/build/verify/$(date -u +%Y%m%dT%H%M%SZ)-$1-$2
  mkdir -p "$dir"
  printf '%s\n' "$dir"
}

# find_package <deb|rpm>: prints the package to test. PKG wins, then the
# newest file in PKG_DIR, then the newest one `make package` produced.
find_package() {
  local fmt=$1 dir pkg="" f
  if [ -n "${PKG:-}" ]; then
    [ -f "$PKG" ] || die "PKG=$PKG does not exist"
    case "$PKG" in
      *."$fmt") realpath "$PKG" ;;
      *) die "PKG=$PKG is not a .$fmt package" ;;
    esac
    return
  fi
  dir=${PKG_DIR:-$BUNDLE_OUT/$fmt}
  for f in "$dir"/*amd64."$fmt" "$dir"/*x86_64."$fmt"; do
    [ -f "$f" ] || continue
    if [ -z "$pkg" ] || [ "$f" -nt "$pkg" ]; then
      pkg=$f
    fi
  done
  [ -n "$pkg" ] || die "no x86_64 .$fmt package in ${PKG_DIR:-$dir}: run 'make package CMAKE_ARGS=-DBIOPASS_TPM12=ON' or set PKG=/PKG_DIR="
  realpath "$pkg"
}

# find_package_for <PKG_FMT of a distro>: the AUR package is built from the deb.
find_package_for() {
  case "$1" in
    aur) find_package deb ;;
    *) find_package "$1" ;;
  esac
}
