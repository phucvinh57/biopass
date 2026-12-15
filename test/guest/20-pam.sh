#!/bin/bash
# PAM behaviour: the module never lets anyone in when something is wrong
# (fails closed), and with Biopass in the real stack the password still works,
# and only the password.

# shellcheck source=guard.sh
. "$(dirname "${BASH_SOURCE[0]}")/guard.sh"
require_guest
[ -n "${CHECK_DIR:-}" ] || {
  echo "run this through run.sh" >&2
  exit 2
}
[ -e "$PAM_MODULE" ] || bail "pam needs the package installed: run it with the install check"

ensure_user
BP_UID=$(id -u "$BP_USER")
CONFIG=/var/lib/biopass/users/$BP_UID/config.yaml
trap restore_stashed EXIT
cp "$CHECK_DIR"/fixtures/pam.d/biopass-only "$CHECK_DIR"/fixtures/pam.d/biopass-chain /etc/pam.d/

# A store with the default settings (face on), made the way the app saves
# one. The guest has no camera, no models and no fprintd, so no method can
# match.
make_store() {
  local f=$CHECK_DIR/fixtures/config.yaml
  {
    printf 'BIOPASS-STORE 1\nexpect-generation 0\nconfig %s\n' "$(wc -c <"$f")"
    cat "$f"
    printf 'end\n'
  } | "$STORE" apply --user "$BP_USER"
}

drop_store() {
  "$STORE" reset --user "$BP_USER" >/dev/null 2>&1
  [ ! -e "$CONFIG" ]
}

# --- P1-P4: the module alone (biopass-only), so its own result decides.
drop_store
check_not "P1 module alone, no store: not success" pam_auth biopass-only "$BP_PW"

stash "$HELPER"
check_not "P2 helper missing: not success" pam_auth biopass-only "$BP_PW"
restore_stashed

# Positive control: without it, every "not success" below could also mean
# the harness never sees a success at all. The helper's exit code is the
# only thing the module reads (0 = match, auth/core/helper_exit.h).
stub_helper 'exit 0'
check "P3 control: a helper that exits 0 is a success" pam_auth biopass-only "$BP_PW"
for stub in 'exit 1' 'exit 2' 'exit 77' 'kill -9 $$'; do
  stub_helper "$stub"
  check_not "P3 helper stub '$stub': not success" pam_auth biopass-only "$BP_PW"
done
if [ "${SLOW:-}" = 1 ]; then
  # The module kills the helper after kHelperTimeout (60 s, core/auth_deadline.h).
  stub_helper 'exec sleep 600'
  start=$SECONDS
  check_not "P3 hanging helper: not success" pam_auth biopass-only "$BP_PW"
  took=$((SECONDS - start))
  if [ "$took" -ge 55 ] && [ "$took" -le 90 ]; then
    ok "P3 hanging helper is killed at the 60 s timeout (took ${took}s)"
  else
    not_ok "P3 hanging helper is killed at the 60 s timeout (took ${took}s)"
  fi
else
  skip "P3 hanging helper: not success" "SLOW=1 only, waits for the 60 s helper timeout"
fi
restore_stashed

if out=$(make_store 2>&1) && [ -e "$CONFIG" ]; then
  ok "P4 biopass-store apply creates a store for $BP_USER"
  check_not "P4 store, no camera/models/fprintd: not success" pam_auth biopass-only "$BP_PW"
  chmod g+w "$CONFIG"
  check_not "P4 group-writable config: not success" pam_auth biopass-only "$BP_PW"
  chmod g-w "$CONFIG"
else
  not_ok "P4 biopass-store apply creates a store for $BP_USER"
  diag "$out"
fi
drop_store

# --- P5: Biopass in each distro's real stack, wired as users are told to.
p5_ready=1
case "$GUEST_FAMILY" in
  deb)
    p5_services="sudo login"
    passwd_service=passwd
    check "P5 pam-auth-update enables the profile" pam-auth-update --enable biopass
    bp_line=$(grep -n libbiopass_pam /etc/pam.d/common-auth | head -n1 | cut -d: -f1)
    unix_line=$(grep -nE '^auth.*pam_unix\.so' /etc/pam.d/common-auth | head -n1 | cut -d: -f1)
    if [ -n "$bp_line" ] && [ -n "$unix_line" ] && [ "$bp_line" -lt "$unix_line" ]; then
      ok "P5 Biopass comes before pam_unix in common-auth"
    else
      not_ok "P5 Biopass comes before pam_unix in common-auth"
      diag "$(grep -E '^[^#]' /etc/pam.d/common-auth)"
      p5_ready=0
    fi
    ;;
  arch)
    p5_services="sudo login"
    passwd_service=passwd
    if out=$(arch_pam_edit 2>&1); then
      ok "P5 docs/PAM.md edit of system-auth applies to the stock file"
    else
      not_ok "P5 docs/PAM.md edit of system-auth applies to the stock file"
      diag "$out"
      p5_ready=0
    fi
    ;;
  fedora)
    # Real sudo/login are left to authselect; biopass-chain is the fixture
    # that puts Biopass in front of system-auth.
    p5_services=biopass-chain
    passwd_service=biopass-chain
    ;;
esac

# p5_case <label>: correct password in, wrong and empty out, on every service.
p5_case() {
  local svc
  for svc in $p5_services; do
    check "P5 $1: correct password is accepted ($svc)" pam_auth "$svc" "$BP_PW"
    check_not "P5 $1: wrong password is rejected ($svc)" pam_auth "$svc" "not-$BP_PW"
    check_not "P5 $1: empty password is rejected ($svc)" pam_auth "$svc" ""
  done
}

if [ "$p5_ready" = 1 ]; then
  # Control: a matching helper lets a wrong password through, so Biopass is
  # really in these stacks and the cases below are not passing vacuously.
  stub_helper 'exit 0'
  for svc in $p5_services; do
    check "P5 control: Biopass is in the $svc stack (a match skips the password)" \
      pam_auth "$svc" "not-$BP_PW"
  done
  restore_stashed

  p5_case "nothing enrolled"
  stub_helper 'exit 1'
  p5_case "helper fails"
  stash "$HELPER"
  p5_case "helper missing"
  restore_stashed
  if make_store >/dev/null 2>&1; then
    p5_case "store, no camera/models/fprintd"
  else
    not_ok "P5 store, no camera/models/fprintd: biopass-store apply"
  fi
  drop_store
else
  skip "P5 password checks with Biopass in the stack" "the stack could not be set up"
fi

# --- P6: changing the password goes through the module's password rule
# (pam_sm_chauthtok) and must never be blocked by it.
# pam_chauthtok <service> <new password>: root needs no old password.
pam_chauthtok() {
  printf '%s\n%s\n' "$2" "$2" | pamtester "$1" "$BP_USER" chauthtok
}
new_pw=Biopass-throwaway-2-Qv7
check "P6 password change succeeds ($passwd_service)" pam_chauthtok "$passwd_service" "$new_pw"
check "P6 the new password is accepted" pam_auth "$passwd_service" "$new_pw"
stash "$KEYRING"
check "P6 password change succeeds without biopass-keyring" pam_chauthtok "$passwd_service" "$new_pw-b"
restore_stashed
ensure_user

rm -f /etc/pam.d/biopass-only /etc/pam.d/biopass-chain
check_password_login "after pam"
