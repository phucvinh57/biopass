#!/bin/bash
# biopass-keyring: exit codes (auth/keyring/keyring_exit.h) and sealing the
# login password with a TPM 2.0 (VM only) or TPM 1.2 (swtpm + tcsd here).
# The sh -c scripts below take their values as arguments.
# shellcheck disable=SC2016

# shellcheck source=guard.sh
. "$(dirname "${BASH_SOURCE[0]}")/guard.sh"
require_guest
[ -n "${CHECK_DIR:-}" ] || {
  echo "run this through run.sh" >&2
  exit 2
}
[ -x "$KEYRING" ] || bail "tpm needs the package installed: run it with the install check"

ensure_user
BP_UID=$(id -u "$BP_USER")
SEALED=/var/lib/biopass/keyring/$BP_UID.sealed
MODE_FILE=/var/lib/biopass/keyring/$BP_UID.mode

# kr <stdin> <args...>: biopass-keyring as pkexec runs it for BP_USER.
kr() {
  local input=$1
  shift
  printf '%s' "$input" | PKEXEC_UID=$BP_UID "$KEYRING" "$@"
}

# owned_0600 <file>: the sealed password is readable by root only.
owned_0600() {
  [ "$(stat -c '%u %a' "$1")" = "0 600" ]
}

forgotten() {
  [ ! -e "$SEALED" ] && [ ! -e "$MODE_FILE" ]
}

# --- T1: what any guest can check, with no TPM at all.
tpm_present() {
  [ -e /dev/tpmrm0 ] || [ -e /dev/tpm0 ]
}
check_exit 2 "T1 no command: usage (2)" "$KEYRING"
check_exit 2 "T1 unknown command: usage (2)" "$KEYRING" bogus
check_exit 2 "T1 extra argument: usage (2)" kr "" seal extra
check_exit 3 "T1 not root: not authorized (3)" sudo -u "$BP_USER" "$KEYRING" seal
check_exit 3 "T1 root without pkexec: not authorized (3)" env -u PKEXEC_UID "$KEYRING" seal
check_exit 3 "T1 PKEXEC_UID=0: not authorized (3)" env PKEXEC_UID=0 "$KEYRING" forget
check_exit 3 "T1 PKEXEC_UID not a number: not authorized (3)" env PKEXEC_UID=1x "$KEYRING" forget
check_exit 3 "T1 update through pkexec: not authorized (3)" \
  env PKEXEC_UID="$BP_UID" "$KEYRING" update "$BP_USER"
check_exit 4 "T1 wrong password: wrong password (4)" kr "not-$BP_PW" seal
check_exit 6 "T1 empty stdin: bad input (6)" kr "" seal
check_exit 0 "T1 update with nothing saved: ok (0)" sh -c 'printf %s "$1" | "$2" update "$3"' \
  _ "$BP_PW" "$KEYRING" "$BP_USER"
if tpm_present; then
  skip "T1 no TPM: no TPM (7)" "this guest has a TPM"
else
  check_exit 7 "T1 no TPM: no TPM (7)" kr "$BP_PW" seal
  check "T1 no TPM: no .sealed file is created" forgotten
fi

# --- T2: TPM 2.0. Needs /dev/tpmrm0, which only the VMs have (libvirt swtpm).
if [ "${BIOPASS_GUEST:-}" = vm ] && [ -e /dev/tpmrm0 ]; then
  check_exit 0 "T2 seal: ok (0)" kr "$BP_PW" seal
  check "T2 sealed file is root's, mode 0600" owned_0600 "$SEALED"
  check "T2 mode file says none" grep -qx none "$MODE_FILE"
  check_exit 0 "T2 seal --pcr7: ok (0)" kr "$BP_PW" seal --pcr7
  check "T2 mode file says pcr7" grep -qx pcr7 "$MODE_FILE"
  # What pam_sm_chauthtok runs after a password change.
  before=$(sha256sum "$SEALED")
  new_pw=Biopass-throwaway-2-Qv7
  echo "$BP_USER:$new_pw" | chpasswd
  check_exit 4 "T2 update with the old password: wrong password (4)" \
    sh -c 'printf %s "$1" | "$2" update "$3"' _ "$BP_PW" "$KEYRING" "$BP_USER"
  check_exit 0 "T2 update after a password change: ok (0)" \
    sh -c 'printf %s "$1" | "$2" update "$3"' _ "$new_pw" "$KEYRING" "$BP_USER"
  if [ "$(sha256sum "$SEALED")" != "$before" ]; then
    ok "T2 update re-sealed the password"
  else
    not_ok "T2 update re-sealed the password"
  fi
  check "T2 update keeps the PCR 7 binding" grep -qx pcr7 "$MODE_FILE"
  check "T2 re-sealed file is root's, mode 0600" owned_0600 "$SEALED"
  ensure_user
  check_exit 0 "T2 forget: ok (0)" kr "" forget
  check "T2 forget removes the sealed and mode files" forgotten
else
  skip "T2 TPM 2.0 seal, update and forget" "needs a VM with /dev/tpmrm0"
fi

# --- T3: TPM 1.2 through trousers' tcsd, the fallback when there is no TPM
# 2.0. swtpm emulates the TPM over TCP; tcsd -e talks to it there.
install_tpm12_tools() {
  case "$GUEST_FAMILY" in
    deb)
      apt-get update -q &&
        apt-get install -y --no-install-recommends swtpm swtpm-tools trousers tpm-tools
      ;;
    fedora) dnf -y install --setopt=install_weak_deps=False swtpm swtpm-tools trousers tpm-tools ;;
    arch) pacman -S --noconfirm --needed swtpm ;;
  esac
}

tcsd_pids() {
  local p
  for p in /proc/[0-9]*; do
    [ "$(readlink "$p/exe" 2>/dev/null)" = /usr/sbin/tcsd ] && echo "${p#/proc/}"
  done
}

stop_tpm12() {
  swtpm_ioctl --tcp 127.0.0.1:2322 -s >/dev/null 2>&1
  # shellcheck disable=SC2046  # one pid per word
  kill $(tcsd_pids) >/dev/null 2>&1
}

# A fresh TPM 1.2 owned with the well-known owner and SRK secrets, the state
# `tpm_takeownership -y -z` leaves and Tpm12Seal expects. Ownership is taken
# through tcsd so that tcsd registers the SRK. The state lives in a world-
# writable /tmp dir: swtpm drops to the tss user, and on an AppArmor host the
# host's swtpm profile also confines the container's swtpm to /tmp.
start_tpm12() {
  local state
  state=$(mktemp -d) && chmod 0777 "$state" || return 1
  swtpm_setup --tpmstate "$state" --createek >/dev/null || return 1
  swtpm socket --tpmstate dir="$state" -d \
    --server type=tcp,port=2321,bindaddr=127.0.0.1 \
    --ctrl type=tcp,port=2322,bindaddr=127.0.0.1 \
    --flags not-need-init,startup-clear || return 1
  TCSD_TCP_DEVICE_HOSTNAME=127.0.0.1 TCSD_TCP_DEVICE_PORT=2321 /usr/sbin/tcsd -e || return 1
  sleep 1
  tpm_takeownership -y -z
}

# A TPM 1.2 build names libtspi.so.1 in the binary, whether it links the
# library or loads it with dlopen; a build without the flag does not.
if ! grep -qa 'libtspi\.so\.1' "$KEYRING" 2>/dev/null; then
  skip "T3 TPM 1.2 seal and forget" "package built without -DBIOPASS_TPM12=ON"
elif tpm_present; then
  skip "T3 TPM 1.2 seal and forget" "this guest has a real TPM, which the keyring would use first"
elif ! out=$(install_tpm12_tools 2>&1); then
  not_ok "T3 swtpm, trousers and tpm-tools install"
  diag "$(printf '%s\n' "$out" | tail -n 20)"
elif ! command -v tpm_takeownership >/dev/null 2>&1; then
  skip "T3 TPM 1.2 seal and forget" "tpm-tools is not packaged for $GUEST_NAME"
elif ! out=$(start_tpm12 2>&1); then
  not_ok "T3 TPM 1.2 emulator (swtpm + tcsd) starts and is owned"
  diag "$out"
  stop_tpm12
else
  ok "T3 TPM 1.2 emulator (swtpm + tcsd) starts and is owned"
  check_exit 0 "T3 seal: ok (0)" kr "$BP_PW" seal
  check "T3 sealed file is root's, mode 0600" owned_0600 "$SEALED"
  check "T3 mode file says none" grep -qx none "$MODE_FILE"
  check_exit 4 "T3 wrong password: wrong password (4)" kr "not-$BP_PW" seal
  # tpm_sealdata -p 7 round-trips on the same emulator, so this is the
  # keyring's TPM 1.2 PCR binding, not the emulator.
  todo "T3 seal --pcr7: ok (0)" "TPM 1.2 --pcr7 fails its unseal-after-seal check (exit 10)" \
    kr "$BP_PW" seal --pcr7
  check_exit 0 "T3 forget: ok (0)" kr "" forget
  check "T3 forget removes the sealed and mode files" forgotten
  stop_tpm12
fi
