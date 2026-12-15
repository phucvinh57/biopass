#!/bin/bash
# Runs commands in a test guest, as root. A target is "ctr:<container name>"
# or "vm:<name>" for the libvirt domain biopass-verify-<name> (test/kvm/vm.sh).
# Sourced after common.sh.

LIBVIRT_URI=${BIOPASS_LIBVIRT_URI:-qemu:///system}
VM_KEY=$STATE_DIR/id_ed25519
VM_KNOWN_HOSTS=$STATE_DIR/known_hosts

virsh_() { virsh -q -c "$LIBVIRT_URI" "$@"; }

# vm_ip <domain>: the guest's IPv4 address from the libvirt DHCP lease.
vm_ip() {
  virsh_ domifaddr "$1" 2>/dev/null | awk '$3 == "ipv4" { sub("/.*", "", $4); print $4; exit }'
}

# vm_ssh <domain> <ssh args...>: ssh as the control account. The host key is
# filed under the domain name, so a new DHCP address does not matter. It is
# learnt once, when the VM is provisioned (VM_SSH_NEW_HOST=1). VM_SSH_TTY=1
# asks for a terminal.
vm_ssh() {
  local domain=$1 ip
  shift
  ip=$(vm_ip "$domain")
  [ -n "$ip" ] || {
    echo "error: $domain has no IP address (is it running?)" >&2
    return 255
  }
  local tty=()
  [ "${VM_SSH_TTY:-}" = 1 ] && tty=(-t)
  ssh "${VM_SSH_OPTS[@]}" "${tty[@]}" -o "HostKeyAlias=$domain" \
    -o "StrictHostKeyChecking=$([ "${VM_SSH_NEW_HOST:-}" = 1 ] && echo accept-new || echo yes)" \
    "tester@$ip" "$@"
}

VM_SSH_OPTS=(
  -i "$VM_KEY" -o IdentitiesOnly=yes -o BatchMode=yes
  -o "UserKnownHostsFile=$VM_KNOWN_HOSTS" -o GlobalKnownHostsFile=/dev/null
  -o ConnectTimeout=5 -o ServerAliveInterval=15 -o ServerAliveCountMax=8
  -o LogLevel=ERROR
)

# guest_exec <target> <cmd...>
guest_exec() {
  local target=$1
  shift
  case "$target" in
    ctr:*) "$(container_engine)" exec "${target#ctr:}" "$@" ;;
    # ssh joins its arguments into one shell line: quote each one.
    vm:*) vm_ssh "biopass-verify-${target#vm:}" "sudo -n $(printf '%q ' "$@")" ;;
    *) die "unknown guest target '$target'" ;;
  esac
}

# guest_cp <target> <host path> <guest path>: like `podman cp`, the guest
# path is the new name of what is copied.
guest_cp() {
  local target=$1 src=$2 dst=$3 tmp
  case "$target" in
    ctr:*) "$(container_engine)" cp "$src" "${target#ctr:}:$dst" ;;
    vm:*)
      tmp=/tmp/biopass-cp.$$
      tar -C "$(dirname "$src")" -cf - "$(basename "$src")" |
        vm_ssh "biopass-verify-${target#vm:}" \
          "sudo -n sh -c 'rm -rf $tmp && mkdir -p $tmp && tar --no-same-owner -C $tmp -xf - && rm -rf $(printf '%q' "$dst") && mv $tmp/* $(printf '%q' "$dst") && rmdir $tmp'"
      ;;
    *) die "unknown guest target '$target'" ;;
  esac
}
