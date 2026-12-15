#!/bin/bash
# Host side of `make verify-pkg`: runs the guest checks in a fresh container.
#   run.sh <distro|all> [checks]     env: PKG, PKG_DIR, PREV_PKG, KEEP=1, SLOW=1
# `nix` is not a container distro: it runs test/nix/build.sh (package build
# and module evaluation; checks do not apply), and `all` includes it.
# Exit: 0 pass, 1 a check failed, 2 usage or missing tool, 77 nothing ran.

set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=../lib/common.sh
. "$here/../lib/common.sh"
# shellcheck source=../lib/runner.sh
. "$here/../lib/runner.sh"
# shellcheck source=../lib/bundle.sh
. "$here/../lib/bundle.sh"

distro=${1:-}
checks=${2:-install,pam,tpm,uninstall}
[ -n "$distro" ] || die "usage: run.sh <distro|all> [checks]"

if [ "$distro" = all ]; then
  worst=$EX_SKIP
  summary=""
  for d in $(all_distros) nix; do
    "$0" "$d" "$checks"
    rc=$?
    summary="$summary"$'\n'"  $d: exit $rc"
    # Any other code (a crashed guest, podman or ssh) counts as a failure.
    case "$rc" in
      0 | "$EX_FAIL" | "$EX_USAGE" | "$EX_SKIP") ;;
      *) rc=$EX_FAIL ;;
    esac
    # Worst wins: usage error, then failure, then pass, then skipped.
    case "$rc:$worst" in
      "$EX_USAGE":*) worst=$EX_USAGE ;;
      "$EX_FAIL:$EX_USAGE") ;;
      "$EX_FAIL":*) worst=$EX_FAIL ;;
      "0:$EX_SKIP") worst=0 ;;
    esac
  done
  log "summary:$summary"
  exit "$worst"
fi

if [ "$distro" = nix ]; then
  exec "$TEST_DIR/nix/build.sh" package
fi

"$TEST_DIR/setup.sh" --check || exit "$EX_USAGE"
engine=$(container_engine)
load_distro "$distro"

case "$PKG_FMT" in
  aur) pkg=$(find_package deb) ;;
  *) pkg=$(find_package "$PKG_FMT") ;;
esac || exit "$EX_USAGE"

image=$(build_image "$distro") || exit "$EX_USAGE"

log_dir=$(new_log_dir container "$distro")
name=biopass-verify-$distro-$$
tmp=$(mktemp -d)
# shellcheck disable=SC2317,SC2329  # called by the trap
cleanup() {
  rm -rf "$tmp"
  if [ "${KEEP:-}" = 1 ]; then
    log "[$distro] kept container $name ($engine exec -it $name bash)"
  else
    "$engine" rm -f "$name" >/dev/null 2>&1
  fi
}
trap cleanup EXIT

log "[$distro] testing $(basename "$pkg")"
"$engine" run -d --name "$name" -e BIOPASS_GUEST=container "$image" sleep infinity >/dev/null ||
  die "cannot start $name"
make_bundle "$tmp/biopass-check" "$PKG_FMT" "$pkg"
guest_cp "ctr:$name" "$tmp/biopass-check" /opt/biopass-check || die "cannot copy the checks into $name"

guest_exec "ctr:$name" env SLOW="${SLOW:-}" bash /opt/biopass-check/run.sh "$checks" 2>&1 | tee "$log_dir/summary.tap"
rc=${PIPESTATUS[0]}
log "[$distro] exit $rc, log: $log_dir/summary.tap"
exit "$rc"
