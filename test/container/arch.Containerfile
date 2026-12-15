# Test guest for Arch. See deb.Containerfile for why "runtime" is minimal.
# "builder" runs makepkg (it refuses to run as root) and may call pacman, as
# makepkg -s needs. pamtester is only in the AUR, so it is built here from a
# pinned commit.
ARG BASE=docker.io/library/archlinux:base-devel
FROM ${BASE} AS runtime
ARG PAMTESTER_COMMIT=58e83bedd2a45892fe9103e16f271f6a04f0c6ba
RUN pacman -Syu --noconfirm --needed git sudo acl patchelf \
    && useradd -m builder \
    && echo 'builder ALL=(ALL) NOPASSWD: /usr/bin/pacman' >/etc/sudoers.d/builder \
    && pacman -Scc --noconfirm
USER builder
RUN git clone https://aur.archlinux.org/pamtester.git /tmp/pamtester \
    && cd /tmp/pamtester \
    && git checkout -q "${PAMTESTER_COMMIT}" \
    && makepkg --noconfirm
USER root
RUN pacman -U --noconfirm /tmp/pamtester/pamtester-*.pkg.tar.zst && rm -rf /tmp/pamtester

# Build and unit-test the auth code. See deb.Containerfile for the list.
# trousers (libtspi, for -DBIOPASS_TPM12=ON) is only in the AUR. Its build is
# tried here; when it fails the image is still made, the log is kept in
# /var/lib/biopass-verify/trousers.log and build.sh builds without TPM 1.2.
FROM ${BASE} AS build
RUN pacman -Syu --noconfirm --needed cmake pam cli11 libjpeg-turbo tpm2-tss libxcrypt \
       meson ninja python-jinja python-yaml python-ply \
       systemd-libs libdrm libglvnd mesa glib2 swtpm git \
    && useradd -m builder \
    && echo 'builder ALL=(ALL) NOPASSWD: /usr/bin/pacman' >/etc/sudoers.d/builder \
    && install -d -o builder /var/lib/biopass-verify \
    && pacman -Scc --noconfirm
USER builder
RUN cd /tmp \
    && { git clone -q https://aur.archlinux.org/trousers.git \
         && cd trousers && makepkg -s --noconfirm; } >/var/lib/biopass-verify/trousers.log 2>&1 \
    || echo "trousers: AUR build failed" >>/var/lib/biopass-verify/trousers.log
USER root
RUN if ls /tmp/trousers/trousers-*.pkg.tar.zst >/dev/null 2>&1; then \
        pacman -U --noconfirm /tmp/trousers/trousers-*.pkg.tar.zst; \
    fi \
    && rm -rf /tmp/trousers && pacman -Scc --noconfirm
