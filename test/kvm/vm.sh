#!/bin/bash
# Host side of the KVM checks: test VMs made from official cloud images in
# the system libvirt (qemu:///system), reset to a clean snapshot per run.
#
#   vm.sh provision <distro|all>          create the VM, snapshot "clean"
#   vm.sh verify <distro|all> [checks]    revert to "clean", run the checks
#                                         (nixos: the NixOS VM test instead)
#   vm.sh ssh <distro> [cmd...]           shell as the control account
#   vm.sh status [distro]                 domains, state, snapshots, address
#   vm.sh snapshot <distro> [name]        list snapshots, or take <name>
#   vm.sh destroy <distro|all>            delete the VM, its disk and base image
#   vm.sh fetch <distro|all>              download and checksum the image only
#
# env: PROFILE=headless|desktop, PKG, PKG_DIR, PREV_PKG, KEEP=1, SLOW=1,
#      VM_MEMORY (MiB), VM_CPUS, BIOPASS_VM_DIR, BIOPASS_LIBVIRT_URI.
# Only libvirt objects named biopass-verify-* are ever created or deleted.
# Exit: 0 pass, 1 a check failed, 2 usage or missing tool, 77 nothing ran.

set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=../lib/common.sh
. "$here/../lib/common.sh"
# shellcheck source=../lib/runner.sh
. "$here/../lib/runner.sh"
# shellcheck source=../lib/bundle.sh
. "$here/../lib/bundle.sh"

PROFILE=${PROFILE:-headless}
POOL=default
IMAGES_DIR=$STATE_DIR/images
DEFAULT_CHECKS=install,pam,tpm,upgrade,desktop,uninstall

case "$PROFILE" in
  headless | desktop) ;;
  *) die "PROFILE must be headless or desktop, not '$PROFILE'" ;;
esac

# domain_of <distro>: the libvirt domain of <distro> in this PROFILE.
domain_of() {
  case "$PROFILE" in
    desktop) echo "biopass-verify-$1-desktop" ;;
    *) echo "biopass-verify-$1" ;;
  esac
}

# ours <name>: the only libvirt names this script may touch.
ours() {
  [[ "$1" =~ ^biopass-verify-[a-z0-9.-]+(\.qcow2)?$ ]]
}

# load_vm_distro <distro>: load_distro, and refuse distros without a cloud image.
load_vm_distro() {
  CLOUD_URL="" CLOUD_SHA256="" OSINFO=""
  load_distro "$1"
  if [ -z "$CLOUD_URL" ] || [ -z "$CLOUD_SHA256" ] || [ -z "$OSINFO" ]; then
    die "$1 has no VM image pinned (CLOUD_URL, CLOUD_SHA256, OSINFO in test/distros/$1.env); VM distros: $(vm_distros | tr '\n' ' ')"
  fi
}

domain_exists() { virsh_ dominfo "$1" >/dev/null 2>&1; }
domain_state() { virsh_ domstate "$1" 2>/dev/null; }
has_snapshot() { virsh_ snapshot-info "$1" --snapshotname "$2" >/dev/null 2>&1; }
vol_exists() { virsh_ vol-info --pool "$POOL" "$1" >/dev/null 2>&1; }
vol_path() { virsh_ vol-path --pool "$POOL" "$1"; }

# preflight: host tools, KVM, libvirt network and pool, state dir, SSH key.
preflight() {
  MODE=vm "$TEST_DIR/setup.sh" --check || exit "$EX_USAGE"
}

# fetch_image <distro>: the checksum-verified cloud image in test/vms/images;
# prints its path. A pin change downloads the new image.
fetch_image() {
  local file sum
  load_vm_distro "$1"
  mkdir -p "$IMAGES_DIR"
  file=$IMAGES_DIR/$(basename "$CLOUD_URL")
  if [ -f "$file" ] && [ ! -f "$file.sha256-ok" ]; then
    rm -f "$file" # interrupted download
  fi
  if [ ! -f "$file" ]; then
    log "[$1] downloading $CLOUD_URL"
    curl -fL --retry 3 --progress-bar -o "$file.part" "$CLOUD_URL" >&2 ||
      die "cannot download $CLOUD_URL"
    mv "$file.part" "$file"
  fi
  sum=$(sha256sum "$file" | cut -d' ' -f1)
  if [ "$sum" != "$CLOUD_SHA256" ]; then
    rm -f "$file" "$file.sha256-ok"
    die "$(basename "$file"): sha256 $sum, pinned $CLOUD_SHA256 (deleted it; see test/README.md, \"Updating the image pins\")"
  fi
  touch "$file.sha256-ok"
  printf '%s\n' "$file"
}

# base_volume <distro> <image>: the image uploaded into the libvirt pool (the
# system libvirt cannot read a home folder); prints the volume name. Named
# after the checksum, so a new pin gets a new base.
base_volume() {
  local vol=biopass-verify-base-$1-${CLOUD_SHA256:0:12}.qcow2
  if ! vol_exists "$vol"; then
    log "[$1] uploading the image to the libvirt pool '$POOL' as $vol"
    if ! virsh_ vol-create-as "$POOL" "$vol" "$(stat -c %s "$2")" --format qcow2 >/dev/null ||
      ! virsh_ vol-upload --pool "$POOL" "$vol" "$2" ||
      ! virsh_ pool-refresh "$POOL" >/dev/null; then
      virsh_ vol-delete --pool "$POOL" "$vol" >/dev/null 2>&1
      die "cannot upload $2 into the pool '$POOL'"
    fi
  fi
  printf '%s\n' "$vol"
}

# render_user_data <distro> <domain> <out>: test/kvm/user-data.in filled in.
render_user_data() {
  local pkgs pamtester_commit key
  if [ "$PROFILE" = desktop ]; then
    pkgs="$HEADLESS_PKGS $DESKTOP_PKGS"
  else
    pkgs=$HEADLESS_PKGS
  fi
  pamtester_commit=$(sed -n 's/^ARG PAMTESTER_COMMIT=//p' "$TEST_DIR/container/arch.Containerfile")
  key=$(cat "$VM_KEY.pub")
  sed -e "s|@HOSTNAME@|${2#biopass-verify-}|g" -e "s|@SSH_KEY@|$key|g" -e "s|@FAMILY@|$FAMILY|g" \
    -e "s|@PROFILE@|$PROFILE|g" -e "s|@PKGS@|$pkgs|g" \
    -e "s|@DM_SERVICE@|${DM_SERVICE:-none}|g" -e "s|@DM_PAM@|${DM_PAM:-none}|g" \
    -e "s|@PAMTESTER_COMMIT@|$pamtester_commit|g" \
    "$here/user-data.in" >"$3"
  if grep -q '@[A-Z_]*@' "$3"; then
    die "unfilled field in $3: $(grep -o '@[A-Z_]*@' "$3" | sort -u | tr '\n' ' ')"
  fi
}

# wait_ssh <domain> <seconds>: until the control account answers.
wait_ssh() {
  local domain=$1 end=$((SECONDS + $2))
  while [ "$SECONDS" -lt "$end" ]; do
    if [ "$(domain_state "$domain")" != running ]; then
      warn "$domain is $(domain_state "$domain")"
      return 1
    fi
    vm_ssh "$domain" true >/dev/null 2>&1 && return 0
    sleep 5
  done
  return 1
}

# power_off <domain>: clean shutdown, forced after two minutes.
power_off() {
  local domain=$1 end=$((SECONDS + 120))
  [ "$(domain_state "$domain")" = "shut off" ] && return 0
  virsh_ shutdown "$domain" >/dev/null 2>&1
  while [ "$SECONDS" -lt "$end" ]; do
    [ "$(domain_state "$domain")" = "shut off" ] && return 0
    sleep 2
  done
  warn "$domain did not shut down in time: forcing it off"
  virsh_ destroy "$domain" >/dev/null 2>&1
  [ "$(domain_state "$domain")" = "shut off" ]
}

# lock_domain <domain>: one vm.sh run per domain; a second one would revert or
# power off the VM under the first. Held until this process exits.
lock_domain() {
  [ "${BIOPASS_VM_LOCKED:-}" = "$1" ] && return 0
  exec 9>"$STATE_DIR/$1.lock" || die "cannot create $STATE_DIR/$1.lock"
  flock -n 9 || die "$1 is in use by another vm.sh run"
  export BIOPASS_VM_LOCKED=$1
}

# take_snapshot <domain> <name>: internal snapshot of the shut-off domain.
take_snapshot() {
  local xml
  xml=$(mktemp) || return 1
  printf '<domainsnapshot><name>%s</name><description>%s</description><memory snapshot="no"/><disks><disk name="vda" snapshot="internal"/></disks></domainsnapshot>\n' \
    "$2" "test/kvm/vm.sh, $(date -u +%Y-%m-%dT%H:%MZ)" >"$xml"
  virsh_ snapshot-create "$1" --xmlfile "$xml" >/dev/null
  local rc=$?
  rm -f "$xml"
  return "$rc"
}

provision() {
  local distro=$1 domain image base disk seed memory cpus graphics end status log_dir
  load_vm_distro "$distro"
  domain=$(domain_of "$distro")
  ours "$domain" || die "refusing to touch '$domain'"
  lock_domain "$domain"
  if domain_exists "$domain"; then
    if has_snapshot "$domain" clean; then
      log "[$distro] $domain is already provisioned (vm.sh destroy $distro to start over)"
      return 0
    fi
    log "[$distro] $domain exists without a clean snapshot (an interrupted provision): recreating it"
    destroy_domain "$domain"
  fi
  image=$(fetch_image "$distro") || exit "$EX_USAGE"
  base=$(base_volume "$distro" "$image") || exit "$EX_USAGE"

  disk=$domain.qcow2
  if vol_exists "$disk"; then
    virsh_ vol-delete --pool "$POOL" "$disk" >/dev/null || die "cannot delete the old $disk"
  fi
  virsh_ vol-create-as "$POOL" "$disk" "$([ "$PROFILE" = desktop ] && echo 40G || echo 20G)" \
    --format qcow2 --backing-vol "$(vol_path "$base")" --backing-vol-format qcow2 >/dev/null ||
    die "cannot create the disk $disk"

  seed=$STATE_DIR/$domain.user-data
  render_user_data "$distro" "$domain" "$seed"
  if [ "$PROFILE" = desktop ]; then
    memory=${VM_MEMORY:-8192} cpus=${VM_CPUS:-8}
    graphics=(--graphics spice --video virtio)
  else
    memory=${VM_MEMORY:-4096} cpus=${VM_CPUS:-4}
    graphics=(--graphics none)
  fi
  log_dir=$(new_log_dir vm-provision "$distro")
  # virt-install writes the seed ISO with xorriso and, as the system libvirt
  # cannot read our files, uploads it to its boot-scratch pool itself. The
  # ISO is attached for the first boot only. BIOS (SeaBIOS, virt-install's
  # default without --boot uefi) on purpose: internal snapshots of a UEFI
  # domain (pflash) are unreliable.
  log "[$distro] creating $domain ($PROFILE, ${memory} MiB, $cpus CPUs)"
  virt-install --connect "$LIBVIRT_URI" --name "$domain" \
    --memory "$memory" --vcpus "$cpus" --osinfo "$OSINFO" --import \
    --disk "vol=$POOL/$disk,bus=virtio" \
    --network network=default,model=virtio \
    --tpm emulator,model=tpm-crb,version=2.0 \
    --cloud-init "user-data=$seed" \
    "${graphics[@]}" --console pty,target_type=serial \
    --noautoconsole >"$log_dir/virt-install.log" 2>&1 || {
    cat "$log_dir/virt-install.log" >&2
    die "virt-install failed for $domain"
  }

  # A new VM has new host keys: forget the old ones, learn these once.
  ssh-keygen -R "$domain" -f "$VM_KNOWN_HOSTS" >/dev/null 2>&1
  rm -f "$VM_KNOWN_HOSTS.old"
  log "[$distro] waiting for SSH"
  VM_SSH_NEW_HOST=1 wait_ssh "$domain" 900 || die "$domain: no SSH after 15 minutes"
  log "[$distro] waiting for cloud-init to install the $PROFILE packages (log: $log_dir)"
  end=$((SECONDS + 5400))
  while :; do
    # ssh can drop while packages install; cloud-init keeps going.
    status=$(vm_ssh "$domain" 'sudo -n cloud-init status --wait >/dev/null 2>&1; echo "rc=$?"; test -e /var/lib/biopass-provisioned && echo provisioned' 2>/dev/null)
    case "$status" in *rc=*) break ;; esac
    [ "$SECONDS" -lt "$end" ] || die "$domain: cloud-init did not finish in 90 minutes"
    sleep 10
  done
  vm_ssh "$domain" 'sudo -n cat /var/log/cloud-init-output.log' >"$log_dir/cloud-init-output.log" 2>&1
  case "$status" in
    *provisioned*) ;;
    *)
      tail -n 30 "$log_dir/cloud-init-output.log" >&2
      die "$domain: provisioning failed (cloud-init ${status%%$'\n'*}), log: $log_dir/cloud-init-output.log"
      ;;
  esac
  # cloud-init status 2 is "done with warnings" (e.g. a deprecated key).
  case "$status" in *rc=0*) ;; *) warn "$domain: cloud-init finished with warnings (${status%%$'\n'*})" ;; esac

  log "[$distro] shutting down"
  power_off "$domain" || die "cannot shut down $domain"
  take_snapshot "$domain" clean || die "cannot take the clean snapshot of $domain"
  log "[$distro] $domain is ready, snapshot 'clean' (log: $log_dir)"
}

verify() {
  local distro=$1 checks=$2 domain pkg tmp log_dir rc fmt
  if [ "$distro" = nixos ]; then
    exec "$TEST_DIR/nix/build.sh" pam-test
  fi
  load_vm_distro "$distro"
  domain=$(domain_of "$distro")
  ours "$domain" || die "refusing to touch '$domain'"
  lock_domain "$domain"
  fmt=$PKG_FMT
  case "$fmt" in
    aur) pkg=$(find_package deb) ;;
    *) pkg=$(find_package "$fmt") ;;
  esac || exit "$EX_USAGE"
  if [ -n "${PREV_PKG:-}" ]; then
    [ -f "$PREV_PKG" ] || die "PREV_PKG=$PREV_PKG does not exist"
  fi

  if ! domain_exists "$domain" || ! has_snapshot "$domain" clean; then
    log "[$distro] $domain is not provisioned yet: provisioning it first"
    (provision "$distro") || exit "$EX_USAGE"
  fi

  if [ "$(domain_state "$domain")" != "shut off" ]; then
    virsh_ destroy "$domain" >/dev/null 2>&1
  fi
  log "[$distro] reverting $domain to 'clean'"
  virsh_ snapshot-revert "$domain" clean >/dev/null || die "cannot revert $domain"
  virsh_ start "$domain" >/dev/null || die "cannot start $domain"
  # Globals: the trap runs after verify's locals are gone.
  STOP_DISTRO=$distro STOP_DOMAIN=$domain
  # shellcheck disable=SC2317,SC2329  # called by the trap
  stop_vm() {
    if [ "${KEEP:-}" = 1 ]; then
      log "[$STOP_DISTRO] kept $STOP_DOMAIN running (make vm-ssh DISTRO=$STOP_DISTRO)"
    else
      log "[$STOP_DISTRO] shutting down $STOP_DOMAIN"
      power_off "$STOP_DOMAIN" >/dev/null
    fi
  }
  trap stop_vm EXIT
  wait_ssh "$domain" 300 || die "$domain: no SSH after 5 minutes"

  log_dir=$(new_log_dir vm "$distro")
  tmp=$(mktemp -d)
  make_bundle "$tmp/biopass-check" "$fmt" "$pkg"
  guest_cp "vm:${domain#biopass-verify-}" "$tmp/biopass-check" /opt/biopass-check ||
    die "cannot copy the checks into $domain"
  rm -rf "$tmp"

  log "[$distro] testing $(basename "$pkg") in $domain"
  guest_exec "vm:${domain#biopass-verify-}" env BIOPASS_GUEST=vm SLOW="${SLOW:-}" \
    bash /opt/biopass-check/run.sh "$checks" 2>&1 | tee "$log_dir/summary.tap"
  rc=${PIPESTATUS[0]}
  if [ "$rc" = 255 ]; then
    warn "lost the SSH connection to $domain"
    rc=$EX_FAIL
  fi

  log "[$distro] collecting logs"
  guest_exec "vm:${domain#biopass-verify-}" journalctl -b --no-pager >"$log_dir/journal.txt" 2>&1
  guest_exec "vm:${domain#biopass-verify-}" sh -c 'cd / && tar -czf - etc/pam.d' >"$log_dir/pam.d.tar.gz" 2>/dev/null
  guest_exec "vm:${domain#biopass-verify-}" sh -c 'cd / && if [ -d var/log/biopass ]; then tar -czf - var/log/biopass; fi' \
    >"$log_dir/biopass-log.tar.gz" 2>/dev/null
  [ -s "$log_dir/biopass-log.tar.gz" ] || rm -f "$log_dir/biopass-log.tar.gz"
  log "[$distro] exit $rc, log: $log_dir"
  return "$rc"
}

# destroy_domain <domain>: the domain, its snapshots, TPM state and disk.
destroy_domain() {
  local domain=$1 snap
  ours "$domain" || die "refusing to touch '$domain': not a biopass-verify-* domain"
  if domain_exists "$domain"; then
    log "deleting $domain"
    [ "$(domain_state "$domain")" = "shut off" ] || virsh_ destroy "$domain" >/dev/null
    for snap in $(virsh_ snapshot-list "$domain" --name 2>/dev/null); do
      virsh_ snapshot-delete "$domain" "$snap" >/dev/null || die "cannot delete snapshot $snap of $domain"
    done
    virsh_ undefine "$domain" --tpm >/dev/null || die "cannot undefine $domain"
  fi
  if vol_exists "$domain.qcow2"; then
    virsh_ vol-delete --pool "$POOL" "$domain.qcow2" >/dev/null || die "cannot delete $domain.qcow2"
  fi
}

# our_domains / our_volumes: every biopass-verify-* domain / volume.
our_domains() {
  virsh_ list --all --name | grep -E '^biopass-verify-' | while read -r d; do ours "$d" && echo "$d"; done
}
our_volumes() {
  virsh_ vol-list --pool "$POOL" | awk '{ print $1 }' | grep -E '^biopass-verify-' |
    while read -r v; do ours "$v" && echo "$v"; done
}

destroy() {
  local distro=$1 d v
  if [ "$distro" = all ]; then
    for d in $(our_domains); do destroy_domain "$d"; done
    for v in $(our_volumes); do
      log "deleting volume $v"
      virsh_ vol-delete --pool "$POOL" "$v" >/dev/null || die "cannot delete $v"
    done
    return 0
  fi
  load_vm_distro "$distro"
  destroy_domain "$(domain_of "$distro")"
  # The base image is shared by the headless and desktop VMs of a distro.
  if ! domain_exists "biopass-verify-$distro" && ! domain_exists "biopass-verify-$distro-desktop"; then
    for v in $(our_volumes); do
      case "$v" in
        "biopass-verify-base-$distro-"*)
          log "deleting volume $v"
          virsh_ vol-delete --pool "$POOL" "$v" >/dev/null || die "cannot delete $v"
          ;;
      esac
    done
  fi
}

status() {
  local d ip snaps
  printf '%-36s %-10s %-16s %s\n' DOMAIN STATE ADDRESS SNAPSHOTS
  for d in $(our_domains); do
    case "${1:-}" in "" | all) ;; *) case "$d" in "biopass-verify-$1" | "biopass-verify-$1-desktop") ;; *) continue ;; esac ;; esac
    ip=$(vm_ip "$d")
    snaps=$(virsh_ snapshot-list "$d" --name 2>/dev/null | tr '\n' ' ')
    printf '%-36s %-10s %-16s %s\n' "$d" "$(domain_state "$d" | tr ' ' -)" "${ip:--}" "${snaps:--}"
  done
  echo "volumes in pool '$POOL':"
  our_volumes | sed 's/^/  /'
}

snapshot() {
  local distro=$1 name=${2:-} domain
  load_vm_distro "$distro"
  domain=$(domain_of "$distro")
  domain_exists "$domain" || die "$domain does not exist (make vm-provision DISTRO=$distro)"
  if [ -z "$name" ]; then
    virsh_ snapshot-list "$domain"
    return
  fi
  power_off "$domain" || die "cannot shut down $domain"
  take_snapshot "$domain" "$name" || die "cannot take snapshot $name"
  log "took snapshot $name of $domain"
}

# for_each <fn> <distro|all> [args...]: all = every distro with a VM image;
# the worst exit code wins (usage error, failure, pass, skipped).
for_each() {
  local fn=$1 target=$2 d rc worst=$EX_SKIP summary=""
  shift 2
  [ "$target" = all ] || {
    "$fn" "$target" "$@"
    return
  }
  for d in $(vm_distros); do
    ("$fn" "$d" "$@")
    rc=$?
    summary="$summary"$'\n'"  $d: exit $rc"
    # Any other code (a crashed guest, podman or ssh) counts as a failure.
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
  done
  log "summary:$summary"
  return "$worst"
}

cmd=${1:-}
shift
case "$cmd" in
  provision)
    [ $# -eq 1 ] || die "usage: vm.sh provision <distro|all>"
    preflight
    for_each provision "$1"
    ;;
  verify)
    case $# in 1 | 2) ;; *) die "usage: vm.sh verify <distro|all|nixos> [checks]" ;; esac
    [ "$1" = nixos ] || preflight
    for_each verify "$1" "${2:-$DEFAULT_CHECKS}"
    ;;
  ssh)
    [ $# -ge 1 ] || die "usage: vm.sh ssh <distro> [cmd...]"
    load_vm_distro "$1"
    domain=$(domain_of "$1")
    shift
    [ "$(domain_state "$domain")" = running ] ||
      die "$domain is not running (virsh -c $LIBVIRT_URI start $domain, or make vm-verify KEEP=1)"
    if [ $# -eq 0 ]; then
      VM_SSH_TTY=1 vm_ssh "$domain"
    else
      vm_ssh "$domain" "$@"
    fi
    ;;
  status) status "${1:-}" ;;
  snapshot)
    case $# in 1 | 2) ;; *) die "usage: vm.sh snapshot <distro> [name]" ;; esac
    snapshot "$@"
    ;;
  destroy)
    [ $# -eq 1 ] || die "usage: vm.sh destroy <distro|all>"
    destroy "$1"
    ;;
  fetch)
    [ $# -eq 1 ] || die "usage: vm.sh fetch <distro|all>"
    for_each fetch_image "$1" >/dev/null
    ;;
  *) die "usage: vm.sh provision|verify|ssh|status|snapshot|destroy|fetch <distro> (see the top of $0)" ;;
esac
