#!/usr/bin/env bash
# Points nix/package.nix at one release .deb.
# Usage: update-nix.sh <version> <path to biopass_<version>_amd64.deb>
set -euo pipefail

if [[ $# -ne 2 ]]; then
  echo "Usage: $0 <version> <amd64 .deb>" >&2
  exit 2
fi
version=$1
deb=$2

if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "Invalid version: $version" >&2
  exit 1
fi

package=$(cd "$(dirname "$0")/../../nix" && pwd)/package.nix
hash="sha256-$(openssl dgst -sha256 -binary "$deb" | base64 -w0)"

sed -i \
  -e "s|^  version = \".*\";|  version = \"$version\";|" \
  -e "s|^    hash = \"sha256-.*\";|    hash = \"$hash\";|" \
  "$package"

for line in "  version = \"$version\";" "    hash = \"$hash\";"; do
  if ! grep -qxF "$line" "$package"; then
    echo "package.nix was not updated: $line" >&2
    exit 1
  fi
done
