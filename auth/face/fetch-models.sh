#!/bin/sh
# Downloads the built-in ONNX models into auth/face/models, for the C++ face
# tests and local runs. The models are not in the repository: each is stored
# once at packages.phucvinh57.dev/biopass/models/<sha256>.onnx, where the app
# downloads them from too. A file that is already there with the right hash
# is kept.
#
# The list must match KNOWN_MODELS in app/src-tauri/src/models.rs: its
# fetch_script_lists_every_builtin test checks these lines.
set -eu

BASE_URL="https://packages.phucvinh57.dev/biopass/models"
# Cloudflare bot protection returns 403 to curl's default User-Agent from CI
# runners, so send our own.
UA="biopass-fetch-models (+https://github.com/phucvinh57/biopass)"
dir="$(cd "$(dirname "$0")" && pwd)/models"
mkdir -p "$dir"

matches() {
    [ -f "$1" ] && [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$2" ]
}

fetch() {
    name=$1
    sum=$2
    if matches "$dir/$name" "$sum"; then
        echo "ok       $name"
        return
    fi
    tmp="$dir/.$name.part"
    curl -fsSL --proto '=https' --tlsv1.2 --retry 3 -A "$UA" -o "$tmp" "$BASE_URL/$sum.onnx"
    if ! matches "$tmp" "$sum"; then
        rm -f "$tmp"
        echo "fetch-models: $name does not have sha256 $sum" >&2
        exit 1
    fi
    mv "$tmp" "$dir/$name"
    echo "fetched  $name"
}

fetch yolov8n-face.onnx 3e81709ceaae911db2dd23bed39aa1fc980b6320e8a8bbf8b587b2a8feaa5a5a
fetch edgeface_s_gamma_05.onnx cdc2ced431b4bf071c92f2fe8bb6ed4b5017be4175b4375eaa6e14b255f831ce
fetch edgeface_xs_gamma_06.onnx 619ffe6f9df592e250e900ed135c2de3d620f6bc0a913f7d0432fa0735073a53
fetch mobilenetv3_antispoof.onnx a90d32b1f217658d1eb1ea05d9248d07fbd05c8ee41b4baa4c36b5cde30d40f4
fetch minifas_v2.onnx af2381b88f38769222ed93379e12444e2a50814575de1c46170de570c55a42b6
