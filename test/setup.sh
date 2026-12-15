#!/bin/bash
# First-run setup for the container and VM checks (`make verify-setup`).
# Safe to re-run: it only does what is still missing.
#   setup.sh            install missing host tools (asks first), create the
#                       state dir, build the guest images (MODE=vm: check
#                       KVM and libvirt, create the SSH key, download the
#                       cloud images of DISTRO)
#   setup.sh --check    preflight only: installs nothing, exit 2 if not
#                       ready (MODE=vm still starts the libvirt network and
#                       pool and creates the SSH key)
#   setup.sh --images   (re)build the guest images only (`make verify-images`)
# env: MODE=container (default) or vm, YES=1 answers the install prompt,
#      CONTAINER_ENGINE picks the engine, DISTRO (MODE=vm, default all).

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

MODE=${MODE:-container}
case "$MODE" in
  container | vm) ;;
  *) die "MODE must be container or vm, not '$MODE'" ;;
esac

# vm_tool_package <manager> <tool>: the package that provides <tool>.
vm_tool_package() {
  case "$1:$2" in
    apt:virsh) echo libvirt-clients libvirt-daemon-system ;;
    dnf:virsh) echo libvirt-client libvirt-daemon-kvm ;;
    pacman:virsh) echo libvirt ;;
    apt:virt-install) echo virtinst ;;
    *:virt-install) echo virt-install ;;
    apt:qemu-system-x86_64) echo qemu-system-x86 ;;
    dnf:qemu-system-x86_64) echo qemu-system-x86-core ;;
    pacman:qemu-system-x86_64) echo qemu-base ;;
    pacman:xorriso) echo libisoburn ;;
    pacman:swtpm) echo swtpm ;;
    *:swtpm) echo swtpm swtpm-tools ;;
    apt:ssh-keygen) echo openssh-client ;;
    dnf:ssh-keygen) echo openssh-clients ;;
    pacman:ssh-keygen) echo openssh ;;
    *) echo "$2" ;;
  esac
}

# Host tool -> package name, per package manager.
missing_packages() {
  local manager=$1 tool
  if [ "$MODE" = vm ]; then
    for tool in virsh virt-install qemu-system-x86_64 xorriso swtpm ssh-keygen curl; do
      command -v "$tool" >/dev/null 2>&1 || vm_tool_package "$manager" "$tool"
    done
  elif ! container_engine >/dev/null; then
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

# vm_ready: KVM, the system libvirt, its default network and pool, and the
# SSH key of the control account. Starts the network and pool if they are
# down; prints what only root can fix and fails.
vm_ready() {
  local uri=${BIOPASS_LIBVIRT_URI:-qemu:///system} groups g missing_groups="" obj
  if [ ! -r /dev/kvm ] || [ ! -w /dev/kvm ]; then
    warn "/dev/kvm is missing or not usable by $(id -un): enable virtualisation in the firmware, load kvm_intel/kvm_amd"
    return 1
  fi
  groups=" $(id -nG) "
  for g in libvirt kvm; do
    case "$groups" in *" $g "*) ;; *) missing_groups="$missing_groups,$g" ;; esac
  done
  missing_groups=${missing_groups#,}
  if [ -n "$missing_groups" ]; then
    warn "$(id -un) is not in: $missing_groups. Run: sudo usermod -aG $missing_groups $(id -un), then log in again"
  fi
  if ! virsh -q -c "$uri" uri >/dev/null 2>&1; then
    warn "cannot connect to $uri (is libvirtd running? are you in the libvirt group?)"
    return 1
  fi
  for obj in net pool; do
    if ! virsh -q -c "$uri" "$obj-info" default >/dev/null 2>&1; then
      warn "libvirt has no '$obj' named default: create it (virt-manager, or see the libvirt docs), then re-run"
      return 1
    fi
    # Without --all, *-list shows active ones only.
    if ! virsh -q -c "$uri" "$obj-list" --name | grep -qx default; then
      log "starting the libvirt $obj 'default'"
      virsh -q -c "$uri" "$obj-start" default >/dev/null || {
        warn "cannot start the libvirt $obj 'default'"
        return 1
      }
    fi
  done
  if [ ! -f "$STATE_DIR/id_ed25519" ]; then
    # The VMs only accept the key they were provisioned with: a new one
    # would lock every existing VM out.
    if virsh -q -c "$uri" list --all --name | grep -q '^biopass-verify-'; then
      warn "biopass-verify-* VMs exist, but their SSH key is not in $STATE_DIR"
      warn "set BIOPASS_VM_DIR to the test/vms folder they were provisioned from, or run: make vm-destroy DISTRO=all"
      return 1
    fi
    log "creating the SSH key of the VMs' control account: $STATE_DIR/id_ed25519"
    ssh-keygen -q -t ed25519 -N "" -C biopass-verify -f "$STATE_DIR/id_ed25519" || return 1
  fi
  chmod 600 "$STATE_DIR/id_ed25519"
}

manager=$(host_manager)
mapfile -t missing < <(missing_packages "$manager" | tr ' ' '\n' | awk '!seen[$0]++')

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
if [ ! -d "$STATE_DIR" ] && { [ "$check_only" = 0 ] || [ "$MODE" = vm ]; }; then
  log "creating $STATE_DIR"
  mkdir -p "$STATE_DIR" && chmod 700 "$STATE_DIR"
fi
case "$STATE_DIR" in
  "$REPO_ROOT"/*)
    git -C "$REPO_ROOT" check-ignore -q "$STATE_DIR/" ||
      die "$STATE_DIR is not ignored by git: restore the /test/vms/ line in .gitignore"
    ;;
esac

if [ "$MODE" = vm ]; then
  vm_ready || exit "$EX_USAGE"
  if [ "$check_only" = 0 ]; then
    "$TEST_DIR/kvm/vm.sh" fetch "${DISTRO:-all}" || exit "$EX_USAGE"
    log "ready: 'make vm-verify DISTRO=<distro>' provisions the VM on first use"
  fi
  exit 0
fi

[ "$check_only" = 1 ] && exit 0

for distro in $(all_distros); do
  build_image "$distro" >/dev/null
done
log "ready: build packages with 'make package CMAKE_ARGS=-DBIOPASS_TPM12=ON', then 'make verify-pkg DISTRO=all'"
