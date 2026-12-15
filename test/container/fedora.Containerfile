# Test guest for Fedora. See deb.Containerfile for why "runtime" is minimal.
ARG BASE=registry.fedoraproject.org/fedora:45
FROM ${BASE} AS runtime
RUN dnf -y install pamtester sudo acl findutils && dnf clean all

# Build and unit-test the auth code. See deb.Containerfile for the list.
FROM ${BASE} AS build
RUN dnf -y install cmake make gcc-c++ pkgconf-pkg-config \
       pam-devel cli11-devel turbojpeg-devel tpm2-tss-devel trousers-devel libxcrypt-devel \
       meson ninja-build python3-jinja2 python3-pyyaml python3-ply \
       systemd-devel libdrm-devel libglvnd-devel glib2-devel \
       swtpm git-core util-linux findutils \
    && dnf clean all \
    && useradd -m builder
