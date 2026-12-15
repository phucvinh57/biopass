# Distro checks

Checks that a built Biopass package installs, never lets anyone in when
something is wrong, keeps password login working, seals the keyring password
with a TPM 1.2 and uninstalls cleanly on each supported distro. They run in throwaway podman
containers, never on your machine.

## Run

```sh
make verify-setup                           # once: host tools, guest images
make verify-images                          # only rebuild the guest images
make package CMAKE_ARGS=-DBIOPASS_TPM12=ON  # the packages to test, built as the release builds them
make verify-pkg                             # every distro
make verify-pkg DISTRO=fedora-45            # one distro
make verify-pkg DISTRO=fedora-45 SLOW=1     # also wait out the helper timeout
```

| Variable | Meaning |
| --- | --- |
| `DISTRO` | A name from [distros/](distros/), `nix`, or `all` (default, includes `nix`) |
| `CHECKS` | Comma list of `install`, `pam`, `tpm`, `uninstall` (default: all four, always run in that order) |
| `SLOW=1` | Also check that a hanging helper is killed at its 60 s timeout |
| `PKG` | Package file to test instead of the newest one from `make package` |
| `PKG_DIR` | Folder to take the newest package from |
| `KEEP=1` | Leave the container running afterwards, to look around |
| `CONTAINER_ENGINE` | `podman` (default when installed) or `docker` |

Output is [TAP](https://testanything.org): one `ok` / `not ok` line per
assertion (`# SKIP` with a reason when it can't run here, `# TODO` for a known
product bug that does not fail the run), also saved to `build/verify/<time>-container-<distro>/summary.tap`.

Exit code: `0` all passed, `1` a check failed, `2` missing tool or bad usage,
`77` nothing ran. With `DISTRO=all` the worst result wins. These are the
codes of `test/container/run.sh`, printed on its last line (`exit 1, log: …`);
`make` itself exits `2` for any of them but `0`.

## Build and unit tests per distro

```sh
make verify-build DISTRO=arch   # one distro
make verify-build               # debian-13, fedora-45 and arch
```

Builds the `build` stage of `container/<family>.Containerfile`, then runs
`make test-auth BUILD_TYPE=Release CMAKE_ARGS=-DBIOPASS_TPM12=ON` in it as an
unprivileged user (as CI does) and `fs_user_test` as root.

- The source is mounted read-only at `/src`; `test/vms/` is hidden behind an
  empty tmpfs, so the SSH key never reaches the container.
- The build dir is the podman volume `biopass-verify-build-<distro>`. It keeps
  libcamera, ONNX Runtime and the FetchContent sources: the first run takes
  15–25 minutes, later ones a few. `podman volume rm biopass-verify-build-<distro>`
  starts cold again.
- `JOBS=<n>` caps the compile jobs (default 8).
- On Arch `trousers` (TPM 1.2) is only in the AUR. The image tries to build it;
  if that fails, the run builds without `-DBIOPASS_TPM12=ON`, prints
  `TPM 1.2: OFF` and the end of the trousers build log.

Log: `build/verify/<time>-build-<distro>/build.log` (and `image.log`). Exit
code: `0` passed, `1` build or test failed, `2` missing tool or bad usage.

## Distros

| Name | Package tested | Why |
| --- | --- | --- |
| `ubuntu-24.04` | deb | Oldest supported glibc (2.39) |
| `ubuntu-26.04` | deb | What the release is built on |
| `debian-13` | deb | Debian's own PAM and package set |
| `fedora-45` | rpm | |
| `arch` | [aur/PKGBUILD](../aur/PKGBUILD), built from the local deb | Rolling, so breaks show up here first |

The Arch check builds `aur/PKGBUILD` with only its version, source and checksum
lines changed to point at the local deb. Dependencies that exist only in the
AUR (`trousers`) are built from the AUR first, as an AUR helper would.

## What is checked

- **install** ([guest/10-install.sh](guest/10-install.sh)): the package
  installs with only its declared hard dependencies, every file from
  `tauri.conf.json` is there, every binary resolves its libraries and symbols,
  `biopass-helper` starts, installing does not enable Biopass in PAM, PAM can
  load the module, and the module alone never authenticates anyone.
- **pam** ([guest/20-pam.sh](guest/20-pam.sh)), against the module alone
  ([fixtures/pam.d/biopass-only](guest/fixtures/pam.d/biopass-only)):
  - P1 no store, P2 helper missing, P3 helper replaced by stubs that exit 1,
    2 or 77, are killed, or hang (`SLOW=1`): never a success. A stub that
    exits 0 must be a success, which proves the harness can see one.
  - P4 a store made with `biopass-store apply`, with no camera, models or
    fprintd, and the same with a group-writable config: never a success.
  - P5 Biopass in the real stack, wired as users are told to: Debian/Ubuntu
    `pam-auth-update --enable biopass` (and it must come before `pam_unix`),
    Arch the exact `system-auth` edit from [docs/PAM.md](../docs/PAM.md)
    (fails if Arch's stock file no longer matches the docs), Fedora the
    [biopass-chain](guest/fixtures/pam.d/biopass-chain) service in front of
    `system-auth`. With nothing enrolled, a failing helper, no helper and a
    P4 store: the correct password is accepted and a wrong or empty one
    rejected, for `sudo` and `login` (Fedora: `biopass-chain`). A matching
    stub must skip the password, which proves Biopass is really in those
    stacks.
  - P6 changing the password still works, also without `biopass-keyring`.
- **tpm** ([guest/30-tpm.sh](guest/30-tpm.sh)):
  - T1 `biopass-keyring` exit codes from `auth/keyring/keyring_exit.h`:
    usage 2, not root or not through pkexec 3, wrong password 4, empty input
    6, no TPM 7 with no `.sealed` file left behind.
  - T2 TPM 2.0 seal, `--pcr7`, re-seal after a password change and forget.
    Needs `/dev/tpmrm0`, so it only runs in a VM and is skipped here.
  - T3 TPM 1.2: installs swtpm, trousers and tpm-tools in the guest (not in
    the image, so `install` still sees only the declared dependencies),
    starts swtpm in TPM 1.2 mode with `tcsd -e` talking to it over TCP, takes
    ownership with the well-known secrets, then seals and forgets. Skipped
    when the package was built without `-DBIOPASS_TPM12=ON`, or where
    tpm-tools is not packaged (Arch).
- **uninstall** ([guest/90-uninstall.sh](guest/90-uninstall.sh)): removal
  takes Biopass out of PAM and deletes its files, user data in
  `/var/lib/biopass` survives a remove and goes on a Debian purge. On Arch
  the docs/PAM.md edit stays in `system-auth` while the package goes, as it
  would for a user.

At each step the test user's correct password must be accepted and a wrong one
rejected: Biopass must never lock anyone out or let anyone in.

SELinux is off in containers, so the SELinux assertions are reported as
skipped there.

## Nix and NixOS

NixOS has no package manager install and wires PAM at system build time, so
it gets two Nix-native checks instead of the install/uninstall ones. Both run
Nix in a `docker.io/nixos/nix` container ([nix/build.sh](nix/build.sh)); Nix
is not needed on the host. `/nix` is kept in the podman volume
`biopass-verify-nix`, so only the first run downloads the closure (a few GB).

```sh
make verify-pkg DISTRO=nix     # package build + module evaluation
make vm-verify DISTRO=nixos    # NixOS VM test, needs /dev/kvm (local only)
```

- **`verify-pkg DISTRO=nix`** ([nix/checks.nix](nix/checks.nix)): builds
  [nix/package.nix](../nix/package.nix) from the local deb (`autoPatchelfHook`
  fails on any missing library), resolves every symbol of every shipped ELF
  with `ldd -r`, evaluates a NixOS system with `programs.biopass.enable`, and
  checks that the generated `sudo` and `login` stacks have Biopass as a
  `sufficient` rule before `pam_unix` and that every path the module links
  into `/usr` exists in the package.
- **`vm-verify DISTRO=nixos`** ([nix/pam-test.nix](nix/pam-test.nix)): a NixOS
  test that boots one VM with a TPM 2.0 (swtpm) and one without, then runs the
  PAM checks (module alone, helper missing, helper stubs with a positive
  control, a store without camera or models, real `sudo -S`) and the keyring
  exit codes and TPM seal/update/forget. Not covered: the hanging-helper
  timeout, `chauthtok` (the module adds no `password` rule on NixOS) and
  TPM 1.2.

Logs go to `build/verify/<time>-nix-<package|pam-test>/build.log`. Same `PKG`
/ `PKG_DIR` and exit codes as above; without `/dev/kvm` the NixOS test exits
`77`. `NIX_IMAGE`, `NIX_VOLUME`, `NIX_MAX_JOBS` and `NIX_CORES` override the
image, the volume and the build parallelism.

## Safety

- Scripts in [guest/](guest/) install packages, edit `/etc/pam.d` and replace
  `biopass-helper` with stubs (put back by a trap). They
  refuse to run unless they are inside a test container
  ([guest/guard.sh](guest/guard.sh)). Do not work around the guard.
- The host side only builds images, starts a container, copies files into it
  and runs commands in it. It does not touch the host's PAM configuration.
- `test/vms/` holds local state and is ignored by git. The setup refuses to
  run if it is not.

## Adding a distro

Add `distros/<name>.env` with `FAMILY` (which `container/<family>.Containerfile`
to use), `BASE_IMAGE` and `PKG_FMT` (`deb`, `rpm` or `aur`).
