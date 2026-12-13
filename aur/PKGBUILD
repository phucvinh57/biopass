# Maintainer: Himalian <Himalian9227@proton.me>, phucvinh57 <npvinh0507@gmail.com>
pkgname=biopass-bin
pkgver=2.0.0
pkgrel=1
pkgdesc="An alternative to Windows Hello/Howdy"
arch=('x86_64' 'aarch64')
url="https://github.com/phucvinh57/biopass"
license=('MIT')
depends=('fprintd' 'webkit2gtk-4.1' 'gtk3' 'hicolor-icon-theme' 'gst-plugins-good' 'pam' 'libjpeg-turbo' 'libyaml' 'libglvnd' 'polkit' 'tpm2-tss' 'libxcrypt-compat')
makedepends=('patchelf')
provides=('biopass')
conflicts=('biopass')
sha256sums_x86_64=('896334427c8283fe5628cc6d652ecb899d0225b20016de9220edc86f77f39051')
sha256sums_aarch64=('61c2ac68daa80111979d59f3aa0a801de3671fee4a7093cd3c453e4847183f06')
_apt_pool="https://packages.phucvinh57.dev/biopass/apt/pool/main/b/biopass"
source_x86_64=("biopass_${pkgver}_amd64.deb::${_apt_pool}/${sha256sums_x86_64[0]}/biopass_${pkgver}_amd64.deb")
source_aarch64=("biopass_${pkgver}_arm64.deb::${_apt_pool}/${sha256sums_aarch64[0]}/biopass_${pkgver}_arm64.deb")
options=(!strip !debug)
install=biopass-bin.install

prepare() {
  local deb_file
  case "${CARCH}" in
    x86_64) deb_file="biopass_${pkgver}_amd64.deb" ;;
    aarch64) deb_file="biopass_${pkgver}_arm64.deb" ;;
    *) printf 'Unsupported architecture: %s\n' "${CARCH}" >&2; return 1 ;;
  esac

  # Extract data.tar.gz from the debian package
  ar x "${deb_file}" data.tar.gz
  tar -xzf data.tar.gz
}

package() {
  local helper_path

  # Handle /usr/local if it exists (moving to /usr)
  if [ -d usr/local ]; then
    cp -a usr/local/* usr/
    rm -rf usr/local
  fi
  
  # Install standard /usr hierarchy
  cp -a usr "${pkgdir}/"

  # Install PAM module (moved from /lib/security to /usr/lib/security)
  if [ -d lib/security ]; then
    install -d "${pkgdir}/usr/lib/security"
    install -m755 lib/security/*.so "${pkgdir}/usr/lib/security/"
  fi

  # Install configuration files in /etc
  if [ -d etc ]; then
    cp -a etc "${pkgdir}/"
    find "${pkgdir}/etc" -type f -exec chmod 644 {} +
  fi

  helper_path="${pkgdir}/usr/bin/biopass-helper"
  if [ ! -f "${helper_path}" ]; then
    printf 'Expected helper binary missing: %s\n' "${helper_path}" >&2
    return 1
  fi

  # Published bundles may embed CI build paths in RUNPATH. Replace them with the
  # packaged native lib location used by the helper, face libs, and the bundled
  # (pinned-version) libcamera.
  patchelf --set-rpath /usr/lib/biopass "${helper_path}"
  for so_file in "${pkgdir}"/usr/lib/biopass/libbiopass_*.so "${pkgdir}"/usr/lib/biopass/libcamera*.so*; do
    patchelf --set-rpath /usr/lib/biopass "${so_file}"
  done
}
