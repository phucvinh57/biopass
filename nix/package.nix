# Repackages the release .deb. Biopass hardcodes /usr paths (the PAM module
# runs /usr/bin/biopass-helper, the app runs /usr/libexec/biopass/
# biopass-keyring through pkexec); the NixOS module (module.nix) links them
# into /usr.
{ lib
, stdenv
, fetchurl
, dpkg
, autoPatchelfHook
, wrapGAppsHook3
, gtk3
, webkitgtk_4_1
, libsoup_3
, glib
, cairo
, gdk-pixbuf
, pango
, libjpeg_turbo
, libglvnd
, tpm2-tss
, trousers
, libxcrypt
, libxcrypt-legacy
, linux-pam
, libfprint

, libyaml
, gnutls
, libevent
, udev
, zlib
, openssl
, runCommand
}:

let
  # The deb's bundled libcamera links libyaml-0.so.2 (libyaml 0.2.5).
  # nixos-unstable has libyaml 0.2.6, whose libtool age bump changed the
  # SONAME to libyaml-0.so.1; it is backward compatible, so expose the
  # library under the soname the deb was built against.
  libyamlSo2 = runCommand "libyaml-0.so.2" { } ''
    mkdir -p $out/lib
    cp "$(find ${lib.getLib libyaml}/lib -name 'libyaml-0.so.*.*' -print -quit)" $out/lib/libyaml-0.so.2
  '';
in

stdenv.mkDerivation rec {
  pname = "biopass";
  version = "2.2.1";

  src = fetchurl {
    url = "https://github.com/phucvinh57/biopass/releases/download/${version}/biopass_${version}_amd64.deb";
    hash = "sha256-aEllBhZhgrcpOzrMd37rktRgxtLCoC/KYkvDGGAejtE=";
  };

  nativeBuildInputs = [ dpkg autoPatchelfHook wrapGAppsHook3 ];

  # The keyring tools dlopen libtspi.so.1 for the TPM 1.2 fallback, so
  # autoPatchelf can't see it: this puts trousers in their RUNPATH. TPM 1.2 also
  # needs tcsd (services.tcsd).
  runtimeDependencies = [ trousers ];

  buildInputs = [
    gtk3
    webkitgtk_4_1
    libsoup_3
    glib
    cairo
    gdk-pixbuf
    pango
    libjpeg_turbo
    libglvnd
    tpm2-tss
    trousers
    libxcrypt
    libxcrypt-legacy
    linux-pam
    libfprint
    libyamlSo2
    gnutls
    libevent
    udev
    zlib
    openssl
    stdenv.cc.cc.lib
  ];

  # The bundled libcamera and onnxruntime live next to the binaries.
  appendRunpaths = [ "${placeholder "out"}/lib/biopass" ];

  unpackPhase = ''
    runHook preUnpack
    dpkg-deb -x $src .
    runHook postUnpack
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    cp -r usr/bin usr/lib usr/libexec usr/share $out/
    cp -r lib/security $out/lib/
    rm -rf $out/share/pam-configs
    substituteInPlace $out/share/applications/biopass.desktop \
      --replace-quiet "Exec=biopass" "Exec=$out/bin/biopass"
    runHook postInstall
  '';

  # The helper and the PAM module are run as root by PAM: no GApps wrapper
  # (it would set environment variables in the login process).
  dontWrapGApps = true;
  postFixup = ''
    wrapGApp $out/bin/biopass
  '';

  meta = {
    description = "Multi-modal biometric login (face and fingerprint) for Linux";
    homepage = "https://github.com/phucvinh57/biopass";
    license = lib.licenses.mit;
    platforms = [ "x86_64-linux" ];
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
    mainProgram = "biopass";
  };
}
