#!/bin/bash
# Desktop VM (PROFILE=desktop): with Biopass enabled, the display manager
# restarts, stays up and shows its login screen, and its PAM stack still
# takes the password and only the password.

# shellcheck source=guard.sh
. "$(dirname "${BASH_SOURCE[0]}")/guard.sh"
require_guest
[ -n "${CHECK_DIR:-}" ] || {
  echo "run this through run.sh" >&2
  exit 2
}

# Written by the VM provisioning (test/kvm/user-data.in).
PROFILE="" DM_SERVICE="" DM_PAM=""
if [ "${BIOPASS_GUEST:-}" = vm ] && [ -r /var/lib/biopass-provisioned ]; then
  # shellcheck source=/dev/null
  . /var/lib/biopass-provisioned
fi

# greeter_up: logind has a greeter session, i.e. the login screen is shown.
greeter_up() {
  local s
  for s in $(loginctl list-sessions --no-legend 2>/dev/null | awk '{ print $1 }'); do
    [ "$(loginctl show-session "$s" -p Class --value 2>/dev/null)" = greeter ] && return 0
  done
  return 1
}

# wait_greeter <seconds>
wait_greeter() {
  local end=$((SECONDS + $1))
  while [ "$SECONDS" -lt "$end" ]; do
    greeter_up && return 0
    sleep 1
  done
  greeter_up
}

dm_restarts() {
  systemctl show -p NRestarts --value "$DM_SERVICE"
}

dm_pam_file=/etc/pam.d/$DM_PAM
enable_biopass() {
  case "$GUEST_FAMILY" in
    deb) pam-auth-update --enable biopass ;;
    arch) arch_pam_edit ;;
    # No authselect profile: Biopass goes first in the DM's own stack, which
    # authselect does not own, as in the biopass-chain fixture. GDM may ship
    # it in /usr/lib/pam.d only; a copy in /etc/pam.d takes precedence. Put
    # back below.
    fedora)
      if [ -e "$dm_pam_file" ]; then
        cp -p "$dm_pam_file" "$dm_pam_file.verify-orig" || return 1
      elif [ -e "/usr/lib/pam.d/$DM_PAM" ]; then
        cp -p "/usr/lib/pam.d/$DM_PAM" "$dm_pam_file" || return 1
      else
        echo "no PAM service $DM_PAM"
        return 1
      fi
      sed -i '0,/^auth/s//auth      [success=done default=ignore]  libbiopass_pam.so\nauth/' "$dm_pam_file" &&
        grep -q libbiopass_pam "$dm_pam_file"
      ;;
  esac
}

if [ "$PROFILE" != desktop ] || [ -z "$DM_SERVICE" ] || [ "$DM_SERVICE" = none ]; then
  skip "display manager with Biopass enabled" "needs a VM provisioned with PROFILE=desktop"
else
  [ -e "$PAM_MODULE" ] || bail "desktop needs the package installed: run it with the install check"
  ensure_user
  check "the display manager $DM_SERVICE is active before" systemctl is-active --quiet "$DM_SERVICE"
  check "Biopass is enabled for $DM_PAM" enable_biopass

  # Control: a matching helper lets a wrong password through, so Biopass is
  # really in the display manager's stack.
  trap restore_stashed EXIT
  stub_helper 'exit 0'
  check "control: Biopass is in the $DM_PAM stack (a match skips the password)" \
    pam_auth "$DM_PAM" "not-$BP_PW"
  restore_stashed
  check "$DM_PAM: correct password is accepted" pam_auth "$DM_PAM" "$BP_PW"
  check_not "$DM_PAM: wrong password is rejected" pam_auth "$DM_PAM" "not-$BP_PW"

  since=$(date '+%Y-%m-%d %H:%M:%S')
  check "the display manager restarts" systemctl restart "$DM_SERVICE"
  restarts=$(dm_restarts)
  check "the login screen comes up (greeter session)" wait_greeter 90
  sleep 20
  check "the display manager is still active 20 s later" systemctl is-active --quiet "$DM_SERVICE"
  if [ "$(dm_restarts)" = "$restarts" ]; then
    ok "the display manager did not crash and restart"
  else
    not_ok "the display manager did not crash and restart"
    diag "NRestarts $restarts -> $(dm_restarts)"
  fi
  if out=$(journalctl --since "$since" --no-pager 2>/dev/null | grep -iE 'libbiopass_pam.*(unable|error|fail)|PAM unable to dlopen'); then
    not_ok "no PAM errors about Biopass in the journal"
    diag "$out"
  else
    ok "no PAM errors about Biopass in the journal"
  fi

  if [ "$GUEST_FAMILY" = fedora ]; then
    if [ -e "$dm_pam_file.verify-orig" ]; then
      mv -f "$dm_pam_file.verify-orig" "$dm_pam_file"
    else
      rm -f "$dm_pam_file"
    fi
  fi
fi
