#!/usr/bin/env bash
set -euo pipefail

tag=2.0.0
packages=(
  "biopass_${tag}_amd64.deb"
  "biopass_${tag}_arm64.deb"
  "biopass-${tag}-1.x86_64.rpm"
  "biopass-${tag}-1.aarch64.rpm"
)

check_release() {
  if [[ "$GITHUB_REPOSITORY" != phucvinh57/biopass || "$RELEASE_TAG" != "$tag" ]]; then
    echo "Package replacement is only available for the official $tag release." >&2
    return 1
  fi
  if ! gh api "repos/$GITHUB_REPOSITORY/releases/latest" |
    jq -e --arg tag "$tag" '.tag_name == $tag and .draft == false and .prerelease == false and .immutable == false' >/dev/null; then
    echo "Package replacement requires $tag to be the latest stable release and mutable." >&2
    return 1
  fi
}

verify_downloads() {
  local dir=$1 sums=$2 package
  mkdir -p "$dir"
  for package in "${packages[@]}"; do
    curl --fail --silent --show-error --location --retry 3 \
      "https://github.com/$GITHUB_REPOSITORY/releases/download/$tag/$package" \
      --output "$dir/$package" || return
  done
  (cd "$dir" && sha256sum --check --strict "$sums")
}

stage() {
  local builds=$1 backup=$2 arch package
  mkdir -p "$backup"
  for arch in amd64 arm64; do
    (cd "$builds/release-assets-$arch" && sha256sum --check --strict SHA256SUMS)
  done
  # Read only the four expected names. The model assets are outside this operation.
  local patterns=()
  for package in "${packages[@]}"; do
    patterns+=(--pattern "$package")
  done
  gh release download "$tag" --repo "$GITHUB_REPOSITORY" "${patterns[@]}" --dir "$backup"
  (cd "$backup" && sha256sum "${packages[@]}" > SHA256SUMS)
}

replace() {
  local builds=$1 backup=$2 tmp=$3 package
  cp "$builds"/release-assets-*/*.deb "$builds"/release-assets-*/*.rpm "$tmp/"
  cat "$builds"/release-assets-*/SHA256SUMS > "$tmp/SHA256SUMS"
  (cd "$tmp" && sha256sum --check --strict SHA256SUMS)
  (cd "$backup" && sha256sum --check --strict SHA256SUMS)

  local changed=() success=true
  for package in "${packages[@]}"; do
    if cmp -s "$tmp/$package" "$backup/$package"; then
      continue
    fi
    changed+=("$package")
    if ! gh release upload "$tag" --repo "$GITHUB_REPOSITORY" --clobber "$tmp/$package"; then
      success=false
      break
    fi
  done
  if "$success" && verify_downloads "$tmp/downloaded" "$tmp/SHA256SUMS"; then
    return
  fi

  echo "Replacement failed. Restoring the assets attempted in this run from the backup." >&2
  if check_release; then
    for package in "${changed[@]}"; do
      gh release upload "$tag" --repo "$GITHUB_REPOSITORY" --clobber "$backup/$package" ||
        echo "Restore failed for $package. The original is in the workflow backup artifact." >&2
    done
    verify_downloads "$tmp/restored" "$backup/SHA256SUMS" ||
      echo "Could not verify the restored downloads. Use the workflow backup artifact to recover." >&2
  fi
  return 1
}

check_release
case "$1" in
  check) ;;
  backup) stage "$2" "$3" ;;
  replace)
    scratch=$(mktemp -d)
    trap 'rm -rf -- "$scratch"' EXIT
    replace "$2" "$3" "$scratch"
    ;;
  *) exit 2 ;;
esac
