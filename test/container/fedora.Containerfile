# Test guest for Fedora. See deb.Containerfile for why "runtime" is minimal.
ARG BASE=registry.fedoraproject.org/fedora:45
FROM ${BASE} AS runtime
RUN dnf -y install pamtester sudo acl findutils && dnf clean all
