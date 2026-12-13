#!/usr/bin/env bash
# Renders aur/ into a clone of the AUR biopass-bin repo for one release.
# Usage: update-aur.sh <version> <amd64 .deb sha256> <arm64 .deb sha256> <aur clone dir>
set -euo pipefail

if [[ $# -ne 4 ]]; then
  echo "Usage: $0 <version> <sha256 amd64> <sha256 arm64> <aur dir>" >&2
  exit 2
fi
version=$1
sha_amd64=$2
sha_arm64=$3
aur_dir=$4

if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "Invalid version: $version" >&2
  exit 1
fi
for sha in "$sha_amd64" "$sha_arm64"; do
  if [[ ! "$sha" =~ ^[0-9a-f]{64}$ ]]; then
    echo "Invalid sha256: $sha" >&2
    exit 1
  fi
done

template=$(cd "$(dirname "$0")/../../aur" && pwd)
pool="https://packages.phucvinh57.dev/biopass/apt/pool/main/b/biopass"

# The PKGBUILD points at the immutable apt pool: fail before pushing if the
# packages are not published there. Cloudflare bot protection returns 403 to
# curl's default User-Agent from CI runners, so send our own.
ua="biopass-package-publisher (+https://github.com/phucvinh57/biopass)"
curl -fsSIL -A "$ua" -o /dev/null "$pool/$sha_amd64/biopass_${version}_amd64.deb"
curl -fsSIL -A "$ua" -o /dev/null "$pool/$sha_arm64/biopass_${version}_arm64.deb"

# A rebuild of the published version (new packages or dependencies) gets the
# next pkgrel, so installed copies update. A new version starts at 1.
old_ver=$(sed -n 's/^pkgver=//p' "$aur_dir/PKGBUILD" 2>/dev/null || true)
old_rel=$(sed -n 's/^pkgrel=//p' "$aur_dir/PKGBUILD" 2>/dev/null || true)
pkgrel=1
if [[ "$old_ver" == "$version" && "$old_rel" =~ ^[0-9]+$ ]]; then
  pkgrel=$old_rel
fi
old=$(mktemp -d)
trap 'rm -rf "$old" "$aur_dir/.SRCINFO.new"' EXIT
cp "$aur_dir/PKGBUILD" "$aur_dir/biopass-bin.install" "$old/" 2>/dev/null || true

render() {
  cp "$template/PKGBUILD" "$template/biopass-bin.install" "$aur_dir/"
  sed -i \
    -e "s/^pkgver=.*/pkgver=$version/" \
    -e "s/^pkgrel=.*/pkgrel=$1/" \
    -e "s/^sha256sums_x86_64=.*/sha256sums_x86_64=('$sha_amd64')/" \
    -e "s/^sha256sums_aarch64=.*/sha256sums_aarch64=('$sha_arm64')/" \
    "$aur_dir/PKGBUILD"
}
render "$pkgrel"
if [[ "$old_ver" == "$version" ]] &&
  ! { cmp -s "$old/PKGBUILD" "$aur_dir/PKGBUILD" && cmp -s "$old/biopass-bin.install" "$aur_dir/biopass-bin.install"; }; then
  pkgrel=$((pkgrel + 1))
  render "$pkgrel"
fi

for line in "pkgver=$version" "pkgrel=$pkgrel" "sha256sums_x86_64=('$sha_amd64')" "sha256sums_aarch64=('$sha_arm64')"; do
  if ! grep -qxF "$line" "$aur_dir/PKGBUILD"; then
    echo "PKGBUILD was not updated: $line" >&2
    exit 1
  fi
done

# makepkg refuses to run as root, so the container runs it as nobody.
if command -v makepkg >/dev/null 2>&1; then
  (cd "$aur_dir" && makepkg --printsrcinfo) >"$aur_dir/.SRCINFO.new"
else
  "${CONTAINER_ENGINE:-docker}" run --rm --user nobody -e BUILDDIR=/tmp -e PKGDEST=/tmp -e SRCDEST=/tmp -e SRCPKGDEST=/tmp -e LOGDEST=/tmp -v "$(cd "$aur_dir" && pwd):/pkg:ro" -w /pkg \
    docker.io/library/archlinux:base-devel makepkg --printsrcinfo >"$aur_dir/.SRCINFO.new"
fi
mv "$aur_dir/.SRCINFO.new" "$aur_dir/.SRCINFO"
