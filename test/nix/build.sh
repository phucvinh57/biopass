#!/bin/bash
# Host side of the Nix checks. Runs Nix in a docker.io/nixos/nix container,
# so the host needs only podman or docker.
#   build.sh [package]   build nix/package.nix from the local deb and evaluate
#                        nix/module.nix          (make verify-pkg DISTRO=nix)
#   build.sh pam-test    NixOS VM test, needs KVM (make vm-verify DISTRO=nixos)
# env: PKG, PKG_DIR (as verify-pkg), CONTAINER_ENGINE, NIX_IMAGE, NIX_VOLUME,
#      NIX_MAX_JOBS, NIX_CORES
# The named volume NIX_VOLUME (default biopass-verify-nix) holds /nix, so only
# the first run downloads the closure.
# Exit: 0 pass, 1 failed, 2 usage or missing tool, 77 nothing ran.

set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=../lib/common.sh
. "$here/../lib/common.sh"

mode=${1:-package}
case "$mode" in package | pam-test) ;; *) die "usage: build.sh [package|pam-test]" ;; esac

engine=$(container_engine) || die "podman or docker is needed (run 'make verify-setup')"
pkg=$(find_package deb) || exit "$EX_USAGE"
image=${NIX_IMAGE:-docker.io/nixos/nix:latest}
volume=${NIX_VOLUME:-biopass-verify-nix}

run_args=()
if [ "$mode" = pam-test ]; then
  if [ ! -e /dev/kvm ]; then
    warn "no /dev/kvm on this machine: the NixOS test needs KVM, skipped"
    exit "$EX_SKIP"
  fi
  if [ ! -r /dev/kvm ] || [ ! -w /dev/kvm ]; then
    die "/dev/kvm is not usable by $(id -un): add yourself to the kvm group and log in again"
  fi
  run_args+=(--device /dev/kvm)
fi

# Builds run as the container's root (no build users): in a rootless
# container only that user is the host user that may open /dev/kvm.
nix_config="experimental-features = nix-command flakes
build-users-group =
sandbox = false
system-features = nixos-test benchmark big-parallel kvm
max-jobs = ${NIX_MAX_JOBS:-4}
cores = ${NIX_CORES:-8}"

log_dir=$(new_log_dir nix "$mode")
name=biopass-verify-nix-$$
# shellcheck disable=SC2317,SC2329  # called by the trap
cleanup() { "$engine" rm -f "$name" >/dev/null 2>&1; }
trap cleanup EXIT

log "[nix] $mode: testing $(basename "$pkg") in $image (volume $volume)"
"$engine" run --rm --name "$name" \
  --security-opt label=disable \
  -e NIX_CONFIG="$nix_config" \
  -v "$volume:/nix" \
  -v "$REPO_ROOT/flake.nix:/src/flake.nix:ro" \
  -v "$REPO_ROOT/flake.lock:/src/flake.lock:ro" \
  -v "$REPO_ROOT/nix:/src/nix:ro" \
  -v "$here:/harness:ro" \
  -v "$pkg:/pkg/$(basename "$pkg"):ro" \
  "${run_args[@]}" \
  "$image" bash /harness/inner.sh "$mode" "/pkg/$(basename "$pkg")" 2>&1 |
  tee "$log_dir/build.log"
rc=${PIPESTATUS[0]}
case "$rc" in
  0 | "$EX_FAIL" | "$EX_USAGE") ;;
  125 | 126 | 127) rc=$EX_USAGE ;; # the engine could not start the container
  *) rc=$EX_FAIL ;;
esac
log "[nix] $mode: exit $rc, log: $log_dir/build.log"
exit "$rc"
