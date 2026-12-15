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
  # Quiet: Fedora's pam_pwquality warns about the missing cracklib dictionary.
  echo "$BP_USER:$BP_PW" | chpasswd >/dev/null 2>&1 || bail "cannot set the password of $BP_USER"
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

# check_password_login <label> [service]: the password must keep working, and
# only the password: the two assertions behind "no lockout" and "fails closed".
check_password_login() {
  local svc=${2:-sudo}
  check "$1: correct password is accepted ($svc)" pam_auth "$svc" "$BP_PW"
  check_not "$1: wrong password is rejected ($svc)" pam_auth "$svc" "not-$BP_PW"
}

selinux_on() {
  command -v selinuxenabled >/dev/null 2>&1 && selinuxenabled
}

# packaged_paths: every path the package must put on the system.
packaged_paths() {
  cat "$CHECK_DIR/expected-files"
  echo /usr/bin/biopass
}

# check_exit <want> <description> <cmd...>: passes when the command exits
# with exactly <want>.
check_exit() {
  local want=$1 desc=$2 out rc
  shift 2
  out=$("$@" 2>&1)
  rc=$?
  if [ "$rc" -eq "$want" ]; then
    ok "$desc"
  else
    not_ok "$desc"
    diag "exit $rc, expected $want"
    diag "$out"
  fi
}

# todo <description> <reason> <cmd...>: a known product bug. Reported with
# the TAP TODO directive, so it is visible but does not fail the run.
todo() {
  local desc=$1 reason=$2 out
  shift 2
  T_NUM=$((T_NUM + 1))
  if out=$("$@" 2>&1); then
    echo "ok $T_NUM - $desc # TODO $reason (now passes: drop the TODO)"
  else
    echo "not ok $T_NUM - $desc # TODO $reason"
    diag "$out"
  fi
}

# Shipped files the checks replace or remove. restore_stashed puts them back;
# 20-pam also runs it from an EXIT trap, so a failing check can't leave a
# stub behind for the next one.
HELPER=/usr/bin/biopass-helper
KEYRING=/usr/libexec/biopass/biopass-keyring
STORE=/usr/libexec/biopass/biopass-store
STASHED=""

stash() {
  if [ ! -e "$1.verify-orig" ]; then
    mv "$1" "$1.verify-orig" || bail "cannot move $1 aside"
    STASHED="$STASHED $1"
  fi
  rm -f "$1"
}

restore_stashed() {
  local path
  for path in $STASHED; do
    mv -f "$path.verify-orig" "$path" || echo "Bail out! cannot restore $path"
  done
  STASHED=""
}

# stub_helper <sh code>: replaces biopass-helper with a script running it.
stub_helper() {
  stash "$HELPER"
  if ! printf '#!/bin/sh\n%s\n' "$1" >"$HELPER" || ! chmod 0755 "$HELPER"; then
    bail "cannot write the helper stub"
  fi
}

# Arch has no pam-auth-update: docs/PAM.md tells users to edit system-auth by
# hand. arch_pam_edit makes exactly that edit, and refuses (prints why,
# returns 1) when the stock auth block is no longer the one the docs start
# from, since the docs would then be wrong for users. Idempotent.
arch_pam_edit() {
  local file=/etc/pam.d/system-auth want stock have tmp
  grep -q libbiopass_pam "$file" && return 0
  want=$(awk '/stock `auth` block becomes/ { found = 1; next }
    found && /^ *```pam/ { inside = 1; next }
    inside && /^ *```/ { exit }
    inside' "$CHECK_DIR/docs/PAM.md" | sed 's/^ *//')
  if [ -z "$want" ]; then
    echo "docs/PAM.md has no Arch auth block"
    return 1
  fi
  stock=$(printf '%s\n' "$want" | grep -v libbiopass_pam |
    sed '/pam_systemd_home/s/success=3/success=2/' | tr -s ' \t' ' ' | sed 's/ $//')
  have=$(grep -E '^-?auth[[:space:]]' "$file" | tr -s ' \t' ' ' | sed 's/ $//')
  if [ "$stock" != "$have" ]; then
    echo "the stock auth block of $file is not the one docs/PAM.md edits"
    echo "docs expect:"
    printf '%s\n' "$stock"
    echo "found:"
    printf '%s\n' "$have"
    return 1
  fi
  tmp=$(mktemp)
  # The auth block is replaced by the docs' one; the password rule the docs
  # add goes right after pam_unix.so's.
  BLOCK=$want awk '
    /^-?auth[ \t]/ { if (!done) print ENVIRON["BLOCK"]; done = 1; next }
    { print }
    /^password[ \t].*pam_unix\.so/ { print "password   optional                    libbiopass_pam.so" }
  ' "$file" >"$tmp" && cat "$tmp" >"$file"
  rm -f "$tmp"
  grep -q libbiopass_pam "$file"
}
