#!/usr/bin/env bash
(
  set -e
  # shellcheck source=/dev/null
  . /etc/os-release
  # The release fills these in when it publishes this file
  # (.github/scripts/publish-packages.py). Don't put a version here.
  tag=@TAG@
  version=@VERSION@
  if [[ "$version" == @* ]]; then
    echo "This copy has no version. Run the published installer:" >&2
    echo "  curl -fsSL https://packages.phucvinh57.dev/biopass/install.sh | bash" >&2
    exit 1
  fi

  case "$ID" in
    debian|ubuntu)
      manager=apt
      package="biopass_${version}_$(dpkg --print-architecture).deb"
      ;;
    fedora)
      manager=dnf
      package="biopass-${version}-1.$(uname -m).rpm"
      ;;
    *)
      echo "This installer supports Debian, Ubuntu, and Fedora." >&2
      exit 1
      ;;
  esac

  temp_dir=$(mktemp -d)
  trap 'rm -rf -- "$temp_dir"' EXIT
  chmod 755 "$temp_dir"
  curl -fsSL "https://github.com/phucvinh57/biopass/releases/download/$tag/$package" -o "$temp_dir/$package"

  if [[ ! -t 0 && -t 2 ]]; then
    exec </dev/tty
  fi
  sudo "$manager" install "$temp_dir/$package"
)
