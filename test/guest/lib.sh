#!/bin/bash
# Helpers for the guest checks. Sourced by run.sh; output is TAP.
# shellcheck disable=SC2034  # variables here are read by the check scripts

# shellcheck source=guard.sh
. "$(dirname "${BASH_SOURCE[0]}")/guard.sh"
require_guest

# Throwaway account every PAM check targets. It only ever exists inside a
# test guest, so the password is not a secret.
BP_USER=bpuser
BP_PW=biopass-throwaway-1

T_NUM=0
T_FAIL=0
T_SKIP=0

ok() {
  T_NUM=$((T_NUM + 1))
  echo "ok $T_NUM - $*"
}

not_ok() {
  T_NUM=$((T_NUM + 1))
  T_FAIL=$((T_FAIL + 1))
  echo "not ok $T_NUM - $*"
}

# skip <description> <reason>
skip() {
  T_NUM=$((T_NUM + 1))
  T_SKIP=$((T_SKIP + 1))
  echo "ok $T_NUM - $1 # SKIP $2"
}

diag() {
  printf '%s\n' "$*" | sed 's/^/#   /'
}

bail() {
  echo "Bail out! $*"
  exit 1
}

# check <description> <cmd...>: passes when the command succeeds.
check() {
  local desc=$1 out
  shift
  if out=$("$@" 2>&1); then
    ok "$desc"
  else
    not_ok "$desc"
    diag "$out"
  fi
}

# check_not <description> <cmd...>: passes when the command fails.
check_not() {
  local desc=$1 out
  shift
  if out=$("$@" 2>&1); then
    not_ok "$desc"
    diag "$out"
  else
    ok "$desc"
  fi
}

finish() {
  echo "1..$T_NUM"
  echo "# passed $((T_NUM - T_FAIL - T_SKIP)), failed $T_FAIL, skipped $T_SKIP"
  if [ "$T_FAIL" -gt 0 ]; then
    exit 1
  elif [ "$T_NUM" -eq "$T_SKIP" ]; then
    exit 77
  fi
  exit 0
}

# detect_family: sets GUEST_FAMILY (deb|fedora|arch), GUEST_NAME, PAM_MODULE.
detect_family() {
  local ID="" ID_LIKE="" PRETTY_NAME=""
  # shellcheck source=/dev/null
  . /etc/os-release
  GUEST_NAME=${PRETTY_NAME:-$ID}
  case " $ID $ID_LIKE " in
    *" debian "* | *" ubuntu "*)
      GUEST_FAMILY=deb
      PAM_MODULE=/lib/security/libbiopass_pam.so
      ;;
    *" fedora "*)
      GUEST_FAMILY=fedora
      PAM_MODULE=/lib64/security/libbiopass_pam.so
      ;;
    *" arch "*)
      GUEST_FAMILY=arch
      PAM_MODULE=/usr/lib/security/libbiopass_pam.so
      ;;
    *) bail "unsupported guest distro '$ID'" ;;
  esac
}

package_file() {
  local f
  for f in "$CHECK_DIR"/pkg/*; do
    [ -f "$f" ] && printf '%s\n' "$f" && return
  done
  bail "no package in $CHECK_DIR/pkg"
}

is_elf() {
  [ "$(head -c 4 "$1" 2>/dev/null | od -An -tx1 | tr -d ' \n')" = 7f454c46 ]
}

ensure_user() {
  id "$BP_USER" >/dev/null 2>&1 || useradd -m "$BP_USER" || bail "cannot create $BP_USER"
  echo "$BP_USER:$BP_PW" | chpasswd || bail "cannot set the password of $BP_USER"
}

# pam_auth <service> <password>: succeeds only when PAM authenticates
# BP_USER. pamtester exits 0 on success and nothing else.
pam_auth() {
  # pam_faillock (Arch default) would lock the account after a few of the
  # failures these checks cause on purpose.
  if command -v faillock >/dev/null 2>&1; then
    faillock --user "$BP_USER" --reset >/dev/null 2>&1
  fi
  printf '%s\n' "$2" | pamtester "$1" "$BP_USER" authenticate
}

# The password must keep working, and only the password: the two assertions
# behind "no lockout" and "fails closed".
check_password_login() {
  check "$1: correct password is accepted (sudo)" pam_auth sudo "$BP_PW"
  check_not "$1: wrong password is rejected (sudo)" pam_auth sudo "not-$BP_PW"
}
