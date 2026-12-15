#!/bin/bash
# First-run setup for the container checks (`make verify-setup`). Safe to
# re-run: it only does what is still missing.
#   setup.sh            install missing host tools (asks first), create the
#                       state dir, build the guest images
#   setup.sh --check    preflight only: change nothing, exit 2 if not ready
#   setup.sh --images   (re)build the guest images only (`make verify-images`)
# env: YES=1 answers the install prompt, CONTAINER_ENGINE picks the engine.

set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=lib/common.sh
. "$here/lib/common.sh"

check_only=0
images_only=0
case "${1:-}" in
  --check) check_only=1 ;;
  --images) images_only=1 ;;
  "") ;;
  *) die "usage: setup.sh [--check | --images]" ;;
esac

# Host tool -> package name, per package manager.
missing_packages() {
  local manager=$1
  if ! container_engine >/dev/null; then
    echo podman
  fi
  if ! command -v python3 >/dev/null 2>&1; then
    case "$manager" in pacman) echo python ;; *) echo python3 ;; esac
  fi
  command -v git >/dev/null 2>&1 || echo git
}

host_manager() {
  local ID="" ID_LIKE=""
  # shellcheck source=/dev/null
  [ -r /etc/os-release ] && . /etc/os-release
  case " $ID $ID_LIKE " in
    *" debian "* | *" ubuntu "*) echo apt ;;
    *" fedora "* | *" rhel "*) echo dnf ;;
    *" arch "*) echo pacman ;;
    *) echo unknown ;;
  esac
}

install_command() {
  case "$1" in
    apt) echo "sudo apt-get install -y" ;;
    dnf) echo "sudo dnf install -y" ;;
    pacman) echo "sudo pacman -S --needed --noconfirm" ;;
  esac
}

manager=$(host_manager)
mapfile -t missing < <(missing_packages "$manager")

if [ "$images_only" = 1 ]; then
  [ "${#missing[@]}" -eq 0 ] || die "missing host tools: ${missing[*]} (run 'make verify-setup')"
  for distro in $(all_distros); do
    build_image "$distro" >/dev/null
  done
  exit 0
fi

if [ "${#missing[@]}" -gt 0 ]; then
  if [ "$check_only" = 1 ]; then
    die "missing host tools: ${missing[*]} (run 'make verify-setup')"
  fi
  [ "$manager" != unknown ] || die "install these first, then re-run: ${missing[*]}"
  cmd="$(install_command "$manager") ${missing[*]}"
  log "missing host tools: ${missing[*]}"
  if [ "${YES:-}" != 1 ]; then
    printf 'Run "%s"? [y/N] ' "$cmd" >&2
    read -r answer
    case "$answer" in y | Y | yes) ;; *) die "not installed; run it yourself, then re-run" ;; esac
  fi
  $cmd || die "install failed"
fi

# The state dir holds a private key later on: it must never be committable.
if [ ! -d "$STATE_DIR" ] && [ "$check_only" = 0 ]; then
  log "creating $STATE_DIR"
  mkdir -p "$STATE_DIR" && chmod 700 "$STATE_DIR"
fi
case "$STATE_DIR" in
  "$REPO_ROOT"/*)
    git -C "$REPO_ROOT" check-ignore -q "$STATE_DIR/" ||
      die "$STATE_DIR is not ignored by git: restore the /test/vms/ line in .gitignore"
    ;;
esac

[ "$check_only" = 1 ] && exit 0

for distro in $(all_distros); do
  build_image "$distro" >/dev/null
done
log "ready: build packages with 'make package CMAKE_ARGS=-DBIOPASS_TPM12=ON', then 'make verify-pkg DISTRO=all'"
