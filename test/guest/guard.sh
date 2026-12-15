#!/bin/sh
# Keeps the guest checks off real machines: they install and remove packages
# and edit /etc/pam.d, which is only safe inside a throwaway test guest.
# POSIX sh on purpose, so the guard works whatever shell runs the caller.

require_guest() {
  case "${BIOPASS_GUEST:-}" in
    container)
      if [ -e /run/.containerenv ] || [ -e /.dockerenv ]; then
        return 0
      fi
      ;;
    vm)
      if [ -e /var/lib/biopass-provisioned ] &&
        systemd-detect-virt --quiet --vm 2>/dev/null; then
        return 0
      fi
      ;;
  esac
  echo "refusing: not a Biopass test guest (run these through 'make verify-pkg', see test/README.md)" >&2
  exit 2
}
