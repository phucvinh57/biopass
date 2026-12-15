#!/bin/bash
# Install smoke: the package installs on a clean system with only its declared
# dependencies, ships every file, links, and does not enable itself in PAM.

# shellcheck source=guard.sh
. "$(dirname "${BASH_SOURCE[0]}")/guard.sh"
require_guest
[ -n "${CHECK_DIR:-}" ] || {
  echo "run this through run.sh" >&2
  exit 2
}

# Hard dependencies only: something the package needs but gets only through
# a recommended package is a missing dependency, and it is far less to
# download.
install_deb() {
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -q && apt-get install -y --no-install-recommends "$(package_file)"
}

install_rpm() {
  dnf -y install --setopt=install_weak_deps=False "$(package_file)"
}

as_builder() {
  runuser -u builder -- env HOME=/home/builder "$@"
}

# Builds and installs the AUR packages among the dependencies, as an AUR
# helper would: plain pacman cannot resolve them.
install_aur_deps() {
  local dep
  # shellcheck disable=SC2016  # expanded by the inner shell
  for dep in $(as_builder bash -c '. "$1"; printf "%s\n" "${depends[@]}"' _ "$1"); do
    pacman -Si "$dep" >/dev/null 2>&1 && continue
    pacman -Q "$dep" >/dev/null 2>&1 && continue
    echo "building AUR dependency: $dep"
    as_builder git clone -q "https://aur.archlinux.org/$dep.git" "/tmp/aur-$dep" || return 1
    (cd "/tmp/aur-$dep" && as_builder makepkg -s --noconfirm) || return 1
    pacman -U --noconfirm "/tmp/aur-$dep"/*.pkg.tar.zst || return 1
  done
}

# Builds aur/PKGBUILD against the local deb instead of the published one:
# only the version, source and checksum lines are rewritten.
install_aur() {
  local deb ver sum work=/tmp/aur-biopass
  deb=$(package_file)
  ver=$(basename "$deb" | sed -E 's/^biopass_(.*)_amd64\.deb$/\1/' | tr - _)
  sum=$(sha256sum "$deb" | cut -d' ' -f1)
  rm -rf "$work"
  mkdir -p "$work"
  cp "$CHECK_DIR"/aur/* "$work/"
  cp "$deb" "$work/biopass_${ver}_amd64.deb"
  # shellcheck disable=SC2016  # ${pkgver} is for makepkg to expand
  sed -i -E \
    -e "s/^pkgver=.*/pkgver=$ver/" \
    -e "s/^sha256sums_x86_64=.*/sha256sums_x86_64=('$sum')/" \
    -e 's|^source_x86_64=.*|source_x86_64=("biopass_${pkgver}_amd64.deb")|' \
    "$work/PKGBUILD"
  chown -R builder: "$work"
  pacman -Syu --noconfirm || return 1
  install_aur_deps "$work/PKGBUILD" || return 1
  (cd "$work" && as_builder makepkg -f -d) || return 1
  pacman -U --noconfirm "$work"/biopass-bin-*.pkg.tar.zst
}

case "$GUEST_FAMILY" in
  deb) installer=install_deb registered="dpkg-query -W biopass" ;;
  fedora) installer=install_rpm registered="rpm -q biopass" ;;
  arch) installer=install_aur registered="pacman -Q biopass-bin" ;;
esac

if out=$($installer 2>&1); then
  ok "package installs with its declared dependencies"
else
  not_ok "package installs with its declared dependencies"
  diag "$(printf '%s\n' "$out" | tail -n 40)"
  bail "install failed, nothing else can be checked"
fi
# shellcheck disable=SC2086  # a command with arguments
check "package is registered" $registered

missing=""
while IFS= read -r path; do
  [ -e "$path" ] || missing="$missing $path"
done <"$CHECK_DIR/expected-files"
[ -e /usr/bin/biopass ] || missing="$missing /usr/bin/biopass"
if [ -z "$missing" ]; then
  ok "every packaged file is installed"
else
  not_ok "every packaged file is installed"
  diag "missing:$missing"
fi

# A missing library or symbol here is a dependency the package forgot.
unresolved=""
while IFS= read -r elf; do
  is_elf "$elf" || continue
  if out=$(ldd -r "$elf" 2>&1 | grep -E 'not found|undefined symbol'); then
    unresolved="$unresolved"$'\n'"$elf:"$'\n'"$out"
  fi
done < <(
  find /usr/lib/biopass /usr/libexec/biopass -type f 2>/dev/null
  printf '%s\n' /usr/bin/biopass /usr/bin/biopass-helper "$PAM_MODULE"
)
if [ -z "$unresolved" ]; then
  ok "every shipped binary resolves its libraries and symbols"
else
  not_ok "every shipped binary resolves its libraries and symbols"
  diag "$unresolved"
fi

# Runs the helper far enough to load everything; this is where a glibc newer
# than the guest's shows up. Its exit status is not a signal: it is non-zero
# for anything but an authentication request.
out=$(LD_BIND_NOW=1 /usr/bin/biopass-helper --version 2>&1)
if printf '%s' "$out" | grep -Eq "GLIBC|error while loading|symbol lookup error|not found"; then
  not_ok "biopass-helper starts on this distro"
  diag "$out"
else
  ok "biopass-helper starts on this distro"
fi

if [ "$GUEST_FAMILY" = deb ]; then
  check_not "installing does not enable Biopass in PAM" \
    grep -rq libbiopass_pam /etc/pam.d
  check "PAM profile is offered to pam-auth-update" test -f /usr/share/pam-configs/biopass
fi

if [ "$GUEST_FAMILY" = fedora ]; then
  if command -v selinuxenabled >/dev/null 2>&1 && selinuxenabled; then
    check "SELinux module is loaded" sh -c 'semodule -l | grep -qx biopass'
  else
    skip "SELinux module is loaded" "SELinux is off in this guest"
  fi
fi

# PAM must find the module by its bare name, and with nothing enrolled the
# module alone must not let anyone in.
ensure_user
cp "$CHECK_DIR"/fixtures/pam.d/biopass-only "$CHECK_DIR"/fixtures/pam.d/biopass-missing /etc/pam.d/
control=$(pam_auth biopass-missing "$BP_PW" 2>&1)
out=$(pam_auth biopass-only "$BP_PW" 2>&1)
status=$?
case "$control" in
  *"Module is unknown"*)
    case "$out" in
      *"Module is unknown"*)
        not_ok "PAM loads libbiopass_pam.so by name"
        diag "$out"
        ;;
      *) ok "PAM loads libbiopass_pam.so by name" ;;
    esac
    ;;
  *)
    not_ok "control: a module that cannot load is reported as unknown"
    diag "$control"
    ;;
esac
if [ "$status" -eq 0 ]; then
  not_ok "module alone, nothing enrolled: authentication does not succeed"
  diag "$out"
else
  ok "module alone, nothing enrolled: authentication does not succeed"
fi
rm -f /etc/pam.d/biopass-only /etc/pam.d/biopass-missing

check_password_login "after install"
