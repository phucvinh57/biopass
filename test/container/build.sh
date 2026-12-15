#!/bin/bash
# Host side of `make verify-build`: builds the auth code and runs its unit
# tests (ctest, then fs_user_test as root) in a container of each distro.
#   build.sh <distro|all>     env: JOBS (default 8), CONTAINER_ENGINE
# all = the distros in BUILD_DISTROS. Exit: 0 pass, 1 failed, 2 usage or
# missing tool.
#
# The source is mounted read-only at /src, with an empty tmpfs over
# /src/test/vms so local VM state (SSH key) is never visible in the container.
# The build dir is a named volume per distro, so libcamera, onnxruntime and
# the FetchContent sources are kept between runs. Drop it to start cold:
#   podman volume rm biopass-verify-build-<distro>

set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=../lib/common.sh
. "$here/../lib/common.sh"

BUILD_DISTROS="debian-13 fedora-45 arch"

distro=${1:-}
[ -n "$distro" ] || die "usage: build.sh <distro|all>"

if [ "$distro" = all ]; then
  worst=0
  summary=""
  for d in $BUILD_DISTROS; do
    "$0" "$d"
    rc=$?
    summary="$summary"$'\n'"  $d: exit $rc"
    # Worst wins: usage error, then failure, then pass.
    if [ "$rc" = "$EX_USAGE" ] || [ "$worst" = "$EX_USAGE" ]; then
      worst=$EX_USAGE
    elif [ "$rc" != 0 ]; then
      worst=$EX_FAIL
    fi
  done
  log "summary:$summary"
  exit "$worst"
fi

"$TEST_DIR/setup.sh" --check || exit "$EX_USAGE"
engine=$(container_engine)
TPM12=required
load_distro "$distro"
jobs=${JOBS:-8}
case "$jobs" in '' | *[!0-9]*) die "JOBS=$jobs is not a number" ;; esac

start=$SECONDS
log_dir=$(new_log_dir build "$distro")
image=biopass-verify-build:$distro
log "[$distro] building image $image"
if ! "$engine" build --target build --build-arg "BASE=$BASE_IMAGE" \
  -f "$here/$FAMILY.Containerfile" -t "$image" "$here" >"$log_dir/image.log" 2>&1; then
  tail -n 30 "$log_dir/image.log" >&2
  log "[$distro] exit $EX_FAIL: cannot build $image, log: $log_dir/image.log"
  exit "$EX_FAIL"
fi

volume=biopass-verify-build-$distro
if ! "$engine" volume inspect "$volume" >/dev/null 2>&1; then
  log "[$distro] creating build volume $volume (cold build: 15-25 min)"
  "$engine" volume create "$volume" >/dev/null || die "cannot create volume $volume"
fi

# The tmpfs needs a mount point, and the read-only source can't get one later.
# podman copies what is under a tmpfs into it unless told not to.
hide_vms=type=tmpfs,destination=/src/test/vms
[ "$engine" = podman ] && hide_vms=$hide_vms,notmpcopyup
[ -d "$TEST_DIR/vms" ] || mkdir -m 700 "$TEST_DIR/vms" || die "cannot create $TEST_DIR/vms"
version=$(git -C "$REPO_ROOT" describe --tags --always 2>/dev/null || echo 0.1.0)

# Runs in the container as root. ctest runs as "builder", as in CI, since some
# tests behave differently as root; fs_user_test is the root-only one.
# shellcheck disable=SC2016  # expanded in the container
inner='
set -u
if [ -n "$(ls -A /src/test/vms)" ]; then
  echo "error: local VM state is visible in /src/test/vms; refusing to build"
  exit 2
fi
cmake_args=-DBIOPASS_TPM12=ON
if [ -e /usr/include/tss/tspi.h ]; then
  echo "TPM 1.2: on (-DBIOPASS_TPM12=ON)"
elif [ "$TPM12" = optional ]; then
  echo "TPM 1.2: OFF, no libtspi headers in this image; building WITHOUT -DBIOPASS_TPM12=ON"
  if [ -f /var/lib/biopass-verify/trousers.log ]; then
    echo "--- trousers AUR build errors (full log: /var/lib/biopass-verify/trousers.log in the image):"
    grep -E -A3 " error: |^==> ERROR" /var/lib/biopass-verify/trousers.log | tail -n 12
    echo "---"
  fi
  cmake_args=-DBIOPASS_TPM12=OFF
else
  echo "error: /usr/include/tss/tspi.h missing: the build image lacks the trousers headers"
  exit 2
fi
chown builder: /build || exit 2
# build-auth runs `cmake --build --parallel` with no count, which with the
# Makefile generator is an unbounded `make -j` (CMAKE_BUILD_PARALLEL_LEVEL is
# then ignored). Ninja is not an option: auth sets CMAKE_NO_BUILTIN_CHRPATH,
# which Ninja rejects. So cmake gets a make that turns a bare -j into -jJOBS.
cat >/usr/local/bin/make-jobs <<EOF
#!/bin/sh
for a; do shift; [ "\$a" = -j ] && a=-j$JOBS; set -- "\$@" "\$a"; done
exec make "\$@"
EOF
chmod 755 /usr/local/bin/make-jobs || exit 2
runuser -u builder -- make -C /src test-auth AUTH_BUILD=/build BUILD_TYPE=Release \
  CMAKE_ARGS="$cmake_args -DCMAKE_MAKE_PROGRAM=/usr/local/bin/make-jobs" \
  VERSION="$VERSION" || exit 1
if [ -x /build/test/fs_user/fs_user_test ]; then
  echo "==> fs_user_test as root"
  /build/test/fs_user/fs_user_test || exit 1
else
  echo "fs_user_test: not built, skipped"
fi
'

name=biopass-verify-build-$distro-$$
# shellcheck disable=SC2317,SC2329  # called by the trap
cleanup() { "$engine" rm -f "$name" >/dev/null 2>&1; }
trap cleanup EXIT
trap 'exit 130' INT TERM

log "[$distro] make test-auth (JOBS=$jobs), log: $log_dir/build.log"
# CFLAGS as in the CI native job: baseline x86-64, which the golden hashes assume.
"$engine" run --rm --name "$name" --cpus "$jobs" \
  -v "$REPO_ROOT:/src:ro" \
  --mount "$hide_vms" \
  -v "$volume:/build" \
  -e BIOPASS_GUEST=container -e TPM12="$TPM12" -e JOBS="$jobs" -e VERSION="$version" \
  -e CFLAGS="-march=x86-64 -mtune=generic" -e CXXFLAGS="-march=x86-64 -mtune=generic" \
  "$image" bash -c "$inner" 2>&1 | tee "$log_dir/build.log"
rc=${PIPESTATUS[0]}
case "$rc" in
  0 | "$EX_FAIL" | "$EX_USAGE") ;;
  *) rc=$EX_FAIL ;;
esac

elapsed=$((SECONDS - start))
tpm=$(grep -m1 '^TPM 1.2:' "$log_dir/build.log" || echo "TPM 1.2: unknown")
tests=$(grep -E '[0-9]+% tests passed' "$log_dir/build.log" | tail -n 1)
log "[$distro] ${tpm%%;*} | ${tests:-no ctest summary} | $((elapsed / 60))m$((elapsed % 60))s"
log "[$distro] exit $rc, log: $log_dir/build.log"
exit "$rc"
