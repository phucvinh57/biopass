#!/bin/sh
# Runs the three root tools as a normal user and checks the exit code and the
# exact stderr line for wrong arguments (2) and for valid arguments without
# root (3). The app shows a message chosen by these codes, so they are fixed.
# Nothing here reaches /var/lib/biopass: every case stops before root's work.
# Usage: run.sh <biopass-store> <biopass-models> <biopass-keyring>
store="$1"
models="$2"
keyring="$3"
if [ "$(id -u)" -eq 0 ]; then
  echo "SKIP: run as a normal user"
  exit 77
fi
failures=0

store_usage="biopass-store: usage: biopass-store apply | reset | import [--user NAME]
       biopass-store gc"
models_usage="biopass-models: usage: biopass-models install | remove SHA256 | install-builtin --from-user UID DIR"
keyring_usage="biopass-keyring: usage: biopass-keyring seal [--pcr7] | forget | update USER"

# $1 = expected exit code, $2 = expected stderr, the rest = the command.
check() {
  want_rc="$1"
  want_err="$2"
  shift 2
  err=$(env -u PKEXEC_UID "$@" 2>&1 >/dev/null </dev/null)
  rc=$?
  name="$(basename "$1") $(shift; echo "$*")"
  if [ "$rc" -eq "$want_rc" ] && [ "$err" = "$want_err" ]; then
    echo "[PASS] $name"
  else
    echo "[FAIL] $name (exit $rc, stderr: $err)"
    failures=$((failures + 1))
  fi
}

check 2 "$store_usage" "$store"
check 2 "$store_usage" "$store" bogus
check 2 "$store_usage" "$store" gc extra
check 2 "$store_usage" "$store" apply --user
check 3 "biopass-store: run through pkexec or sudo" "$store" apply
check 3 "biopass-store: run through pkexec or sudo" "$store" import --user someone
check 3 "biopass-store: run through pkexec or sudo" "$store" gc

check 2 "$models_usage" "$models"
check 2 "$models_usage" "$models" remove
check 2 "$models_usage" "$models" install-builtin 1000 /tmp
check 3 "biopass-models: run through pkexec or sudo" "$models" install
check 3 "biopass-models: run through pkexec or sudo" "$models" install-builtin --from-user 1000 /tmp

check 2 "$keyring_usage" "$keyring"
check 2 "$keyring_usage" "$keyring" seal --bad
check 2 "$keyring_usage" "$keyring" update
check 3 "biopass-keyring: run through pkexec" "$keyring" seal
check 3 "biopass-keyring: run through pkexec" "$keyring" forget
check 3 "biopass-keyring: run by the PAM module only" "$keyring" update someone

[ "$failures" -eq 0 ]
