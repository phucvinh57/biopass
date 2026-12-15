#!/bin/bash
# Uninstall: the package goes away cleanly, user data is only deleted on a
# Debian purge, and password login works at every step.

# shellcheck source=guard.sh
. "$(dirname "${BASH_SOURCE[0]}")/guard.sh"
require_guest
[ -n "${CHECK_DIR:-}" ] || {
  echo "run this through run.sh" >&2
  exit 2
}

ensure_user
# Stand-ins for a user's enrolled data and logs.
mkdir -p /var/lib/biopass /var/log/biopass
touch /var/lib/biopass/.verify-marker /var/log/biopass/.verify-marker

check_files_removed() {
  local left="" path
  while IFS= read -r path; do
    [ -e "$path" ] && left="$left $path"
  done <"$CHECK_DIR/expected-files"
  [ -e /usr/bin/biopass ] && left="$left /usr/bin/biopass"
  if [ -z "$left" ]; then
    ok "every packaged file is removed"
  else
    not_ok "every packaged file is removed"
    diag "left behind:$left"
  fi
}

case "$GUEST_FAMILY" in
  deb)
    export DEBIAN_FRONTEND=noninteractive
    check "pam-auth-update enables the profile" pam-auth-update --enable biopass
    check "enabled profile is in common-auth" grep -q libbiopass_pam /etc/pam.d/common-auth
    check_password_login "profile enabled"

    check "apt-get remove succeeds" apt-get remove -y biopass
    check_not "remove takes Biopass out of PAM" grep -rq libbiopass_pam /etc/pam.d
    check_files_removed
    check "remove keeps user data" test -e /var/lib/biopass/.verify-marker
    check_password_login "after remove"

    check "apt-get purge succeeds" apt-get purge -y biopass
    check_not "purge deletes /var/lib/biopass" test -e /var/lib/biopass
    check_not "purge deletes /var/log/biopass" test -e /var/log/biopass
    ;;
  fedora)
    check "dnf remove succeeds" dnf -y remove biopass
    check_files_removed
    check "remove keeps user data" test -e /var/lib/biopass/.verify-marker
    if command -v selinuxenabled >/dev/null 2>&1 && selinuxenabled; then
      check_not "SELinux module is unloaded" sh -c 'semodule -l | grep -qx biopass'
    else
      skip "SELinux module is unloaded" "SELinux is off in this guest"
    fi
    ;;
  arch)
    # Users who followed docs/PAM.md still have the system-auth edit when
    # they uninstall: the password must keep working with the module gone.
    check "docs/PAM.md system-auth edit is in place" arch_pam_edit
    check_password_login "system-auth edited"
    check "pacman -Rns succeeds" pacman -Rns --noconfirm biopass-bin
    check "system-auth edit is still in place" grep -q libbiopass_pam /etc/pam.d/system-auth
    check "password login works with the module gone (login)" pam_auth login "$BP_PW"
    check_files_removed
    check "remove keeps user data" test -e /var/lib/biopass/.verify-marker
    ;;
esac

check_password_login "after uninstall"
