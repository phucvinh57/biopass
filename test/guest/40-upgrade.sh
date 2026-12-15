#!/bin/bash
# Upgrade from a previous release (PREV_PKG=, copied to pkg-prev/): with
# Biopass enabled, the upgrade keeps it enabled and the password working.

# shellcheck source=guard.sh
. "$(dirname "${BASH_SOURCE[0]}")/guard.sh"
require_guest
[ -n "${CHECK_DIR:-}" ] || {
  echo "run this through run.sh" >&2
  exit 2
}

prev=""
for f in "$CHECK_DIR"/pkg-prev/*; do
  [ -f "$f" ] && prev=$f
done
new=$(package_file)

# installed_version / file_version <pkg>: what the package manager has, and
# what a package file holds, in the same form.
installed_version() {
  case "$GUEST_FAMILY" in
    deb) dpkg-query -W -f '${Version}' biopass 2>/dev/null ;;
    fedora) rpm -q --qf '%{VERSION}-%{RELEASE}' biopass 2>/dev/null ;;
  esac
}
file_version() {
  case "$GUEST_FAMILY" in
    deb) dpkg-deb -f "$1" Version ;;
    fedora) rpm -qp --qf '%{VERSION}-%{RELEASE}' "$1" 2>/dev/null ;;
  esac
}

# install_file <pkg>: installs, upgrades or downgrades to exactly <pkg>.
install_file() {
  case "$GUEST_FAMILY" in
    deb)
      export DEBIAN_FRONTEND=noninteractive
      apt-get install -y --no-install-recommends --allow-downgrades "$1"
      ;;
    fedora)
      if ! rpm -q biopass >/dev/null 2>&1; then
        dnf -y install --setopt=install_weak_deps=False "$1"
      elif [ "$(installed_version)" = "$(file_version "$1")" ]; then
        return 0
      else
        # The wrong one of the two says "Nothing to do" and exits 0.
        dnf -y upgrade --setopt=install_weak_deps=False "$1" &&
          if [ "$(installed_version)" != "$(file_version "$1")" ]; then
            dnf -y downgrade --setopt=install_weak_deps=False "$1"
          fi
      fi
      ;;
  esac
}

# Biopass enabled as users enable it: the Debian profile, and on Fedora the
# biopass-chain fixture (see 20-pam P5).
enable_biopass() {
  case "$GUEST_FAMILY" in
    deb) pam-auth-update --enable biopass && grep -q libbiopass_pam /etc/pam.d/common-auth ;;
    fedora) cp "$CHECK_DIR"/fixtures/pam.d/biopass-chain /etc/pam.d/ ;;
  esac
}

# upgrade_password_login <label>: correct password in, wrong one out, with
# Biopass in the stack.
upgrade_password_login() {
  local svc=sudo
  [ "$GUEST_FAMILY" = fedora ] && svc=biopass-chain
  check "$1: correct password is accepted ($svc)" pam_auth "$svc" "$BP_PW"
  check_not "$1: wrong password is rejected ($svc)" pam_auth "$svc" "not-$BP_PW"
}

if [ -z "$prev" ]; then
  skip "upgrade from a previous release" "no PREV_PKG given"
elif [ "$GUEST_FAMILY" = arch ]; then
  skip "upgrade from a previous release" "an AUR upgrade is a new makepkg build, not covered"
else
  ensure_user
  echo "# upgrade: $(basename "$prev") -> $(basename "$new")"
  if out=$(install_file "$prev" 2>&1) && [ "$(installed_version)" = "$(file_version "$prev")" ]; then
    ok "previous release $(file_version "$prev") installs"
    check "Biopass is enabled in PAM" enable_biopass
    upgrade_password_login "previous release, Biopass enabled"
    if out=$(install_file "$new" 2>&1) && [ "$(installed_version)" = "$(file_version "$new")" ]; then
      ok "upgrade to $(file_version "$new") succeeds"
    else
      not_ok "upgrade to $(file_version "$new") succeeds"
      diag "$(printf '%s\n' "$out" | tail -n 30)"
    fi
    case "$GUEST_FAMILY" in
      deb) check "the upgrade keeps the profile enabled" grep -q libbiopass_pam /etc/pam.d/common-auth ;;
      fedora) check "the upgrade keeps the PAM module in place" test -e "$PAM_MODULE" ;;
    esac
    upgrade_password_login "after the upgrade"
    rm -f /etc/pam.d/biopass-chain
  else
    not_ok "previous release $(file_version "$prev") installs"
    diag "$(printf '%s\n' "$out" | tail -n 30)"
    # Leave the package under test installed for the checks after this one.
    install_file "$new" >/dev/null 2>&1
  fi
fi
