#!/bin/sh
# Moves one account's Biopass 1.x data out of its home folder into the
# root-owned store (/var/lib/biopass, docs/Data.md). Installed as
# /usr/bin/biopass-migrate and run by hand, once per account:
#
#   sudo biopass-migrate [--user NAME] [--keep]
#
# The package scripts never call it: installing or upgrading Biopass touches
# no user data, and face login stays off for an account until this is run
# (or the account is set up again in the app).
#
# Nothing here reads the home folder as root. The two tools do that, with
# the account's own permissions (auth/models/model_tool.cc,
# auth/store/legacy_import.cc); this script only runs them and reports.
# Each step is reported; a failed step does not undo an earlier one, and the
# script can be run again.

set -u

APP_ID=com.ticklab.biopass
STORE_TOOL=/usr/libexec/biopass/biopass-store
MODELS_TOOL=/usr/libexec/biopass/biopass-models
STORE_ROOT=/var/lib/biopass

# biopass-store's exit codes (auth/store/store_exit.h).
STORE_ALREADY_IMPORTED=7
STORE_NOTHING_TO_IMPORT=8

usage() {
    echo "usage: sudo biopass-migrate [--user NAME] [--keep]" >&2
    echo "  --user NAME  the account to migrate (default: the one that ran sudo)" >&2
    echo "  --keep       leave the old files in the home folder" >&2
    exit 2
}

die() {
    echo "biopass-migrate: $*" >&2
    exit 1
}

user=${SUDO_USER:-}
keep=no
while [ $# -gt 0 ]; do
    case "$1" in
        --user)
            [ $# -ge 2 ] || usage
            user=$2
            shift 2
            ;;
        --keep)
            keep=yes
            shift
            ;;
        *)
            usage
            ;;
    esac
done

[ "$(id -u)" = 0 ] || die "run it with sudo"
[ -n "$user" ] || die "name the account with --user NAME"
if [ ! -x "$STORE_TOOL" ] || [ ! -x "$MODELS_TOOL" ]; then
    die "Biopass 2.x is not installed"
fi

entry=$(getent passwd -- "$user") || die "unknown account: $user"
uid=$(printf '%s\n' "$entry" | cut -d: -f3)
home=$(printf '%s\n' "$entry" | cut -d: -f6)
[ "$uid" != 0 ] || die "root has no Biopass data to migrate"
case "$home" in
    /*) ;;
    *) die "$user has no home directory" ;;
esac

config_dir=$home/.config/$APP_ID
data_dir=$home/.local/share/$APP_ID

echo "==> Models"
# Only files whose SHA-256 is a built-in model's are installed; custom
# models are skipped and have to be added again in the app.
if ! "$MODELS_TOOL" install-builtin --from-user "$uid" "$data_dir/models"; then
    echo "The models were not installed. Use \"Install models\" in the app instead." >&2
fi

echo "==> Settings and faces"
"$STORE_TOOL" import --user "$user"
status=$?
case "$status" in
    0) ;;
    "$STORE_ALREADY_IMPORTED")
        echo "Nothing was imported, and the old files were left where they are:"
        echo "  $config_dir"
        echo "  $data_dir"
        exit 0
        ;;
    "$STORE_NOTHING_TO_IMPORT")
        echo "$user has no Biopass 1.x settings to migrate."
        exit 0
        ;;
    *)
        die "biopass-store import failed (exit code $status); nothing was removed"
        ;;
esac

if [ "$keep" = yes ]; then
    echo "==> Old files kept (--keep)"
    exit 0
fi

echo "==> Removing the old files"
# As the account, so nothing outside what it owns can be removed whatever
# these paths turn out to be. rm does not follow symlinks. The data
# directory itself stays: the app's webview keeps its own files there.
if ! command -v runuser >/dev/null 2>&1; then
    echo "runuser was not found. Remove these yourself:" >&2
    echo "  $config_dir/config.yaml $config_dir/biopass.db" >&2
    echo "  $data_dir/faces $data_dir/models $data_dir/logs $data_dir/debugs" >&2
    exit 0
fi
runuser -u "$user" -- rm -rf -- \
    "$config_dir/config.yaml" \
    "$config_dir/biopass.db" \
    "$config_dir/biopass.db-journal" \
    "$config_dir/biopass.db-wal" \
    "$config_dir/biopass.db-shm" \
    "$data_dir/logs" \
    "$data_dir/debugs" \
    || echo "Some old files could not be removed." >&2
# Faces and models: only the files that are in the new store now. A face
# that was skipped, or a custom model, stays where it is.
# shellcheck disable=SC2016
runuser -u "$user" -- sh -c '
    for f in "$1"/faces/*; do
        [ -f "$f" ] && [ ! -L "$f" ] || continue
        [ -f "$2/${f##*/}" ] && rm -f -- "$f"
    done
    for f in "$1"/models/*.onnx; do
        [ -f "$f" ] && [ ! -L "$f" ] || continue
        sum=$(sha256sum <"$f" | cut -d" " -f1)
        [ -f "$3/$sum.onnx" ] && rm -f -- "$f"
    done
    rmdir -- "$1/faces" "$1/models" 2>/dev/null
    exit 0
' sh "$data_dir" "$STORE_ROOT/users/$uid/faces" "$STORE_ROOT/models"
for left in "$data_dir/faces" "$data_dir/models"; do
    if runuser -u "$user" -- test -d "$left"; then
        echo "Not migrated, so kept: $left"
    fi
done
# Only if it is empty now.
runuser -u "$user" -- rmdir -- "$config_dir" 2>/dev/null || true

echo "Done. Open Biopass to check your settings."
