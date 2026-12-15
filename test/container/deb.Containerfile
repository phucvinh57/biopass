# Test guests for Debian and Ubuntu. Stage "runtime" holds only what the
# checks themselves need, so a dependency the package forgets to declare
# still shows up as a failure.
ARG BASE=docker.io/library/ubuntu:24.04
FROM ${BASE} AS runtime
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends pamtester sudo acl ca-certificates \
    && rm -rf /var/lib/apt/lists/*
