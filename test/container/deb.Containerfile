# Test guests for Debian and Ubuntu. Stage "runtime" holds only what the
# checks themselves need, so a dependency the package forgets to declare
# still shows up as a failure.
ARG BASE=docker.io/library/ubuntu:24.04
FROM ${BASE} AS runtime
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends pamtester sudo acl ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Build and unit-test the auth code (`make verify-build`). Packages: the C++
# list in CONTRIBUTING.md plus the CI `native` job's extras: libtspi-dev for
# -DBIOPASS_TPM12=ON, swtpm for the TPM seal test, git for FetchContent, and
# libglib2.0-dev (auth/fingerprint, auth/keyring), which CI gets through
# libwebkit2gtk-4.1-dev.
# "builder" runs the build and ctest unprivileged, as CI does.
FROM ${BASE} AS build
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends cmake make g++ pkg-config \
       libpam0g-dev libcli11-dev libturbojpeg0-dev libtss2-dev libtspi-dev libcrypt-dev \
       meson ninja-build python3-jinja2 python3-yaml python3-ply \
       libudev-dev libdrm-dev libegl-dev libgles-dev libglib2.0-dev \
       swtpm git ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd -m builder
