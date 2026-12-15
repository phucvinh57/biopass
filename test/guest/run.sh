#!/bin/bash
# Guest entry point: run.sh <check>[,<check>...]
# Exit: 0 all passed, 1 a check failed, 2 refused or bad usage, 77 nothing ran.

# shellcheck source=guard.sh
. "$(dirname "$0")/guard.sh"
require_guest

set -u
CHECK_DIR=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=lib.sh
. "$CHECK_DIR/lib.sh"

# Fixed order, whatever order the caller lists them in.
ORDER="install pam tpm upgrade desktop uninstall"
requested=" ${1:-install,pam,tpm,uninstall} "
requested=${requested//,/ }
for name in $requested; do
  case " $ORDER " in
    *" $name "*) ;;
    *)
      echo "unknown check '$name' (have: $ORDER)" >&2
      exit 2
      ;;
  esac
done

detect_family
echo "# guest: $GUEST_NAME ($GUEST_FAMILY), package: $(basename "$(package_file)")"
for name in $ORDER; do
  case "$requested" in *" $name "*) ;; *) continue ;; esac
  echo "# --- $name"
  case "$name" in
    install) file=10-install.sh ;;
    pam) file=20-pam.sh ;;
    tpm) file=30-tpm.sh ;;
    upgrade) file=40-upgrade.sh ;;
    desktop) file=50-desktop.sh ;;
    uninstall) file=90-uninstall.sh ;;
  esac
  # shellcheck source=/dev/null
  . "$CHECK_DIR/$file"
done
finish
