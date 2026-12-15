# Distro checks

Checks that a built Biopass package installs, never lets anyone in when
something is wrong, keeps password login working, seals the keyring password
with a TPM (1.2 in containers, 2.0 in VMs) and uninstalls cleanly on each
supported distro, and that the auth code builds and passes its unit tests
there. They run in throwaway podman containers and KVM VMs, never on your
machine.

## Run

```sh
make verify-setup                           # once: host tools, guest images
make verify-images                          # only rebuild the guest images
make package CMAKE_ARGS=-DBIOPASS_TPM12=ON  # the packages to test (see below)
make verify-pkg                             # every distro
make verify-pkg DISTRO=fedora-45            # one distro
make verify-pkg DISTRO=fedora-45 SLOW=1     # also wait out the helper timeout
```

| Variable | Meaning |
| --- | --- |
| `DISTRO` | A name from [distros/](distros/), `nix`, or `all` (default, includes `nix`) |
| `CHECKS` | Comma list of `install`, `pam`, `tpm`, `upgrade`, `desktop`, `uninstall` (default: `install,pam,tpm,uninstall`; always run in that order) |
| `SLOW=1` | Also check that a hanging helper is killed at its 60 s timeout |
| `PKG` | Package file to test instead of the newest one from `make package` |
| `PKG_DIR` | Folder to take the newest package from |
| `PREV_PKG` | A previous release's package, for the `upgrade` check |
| `KEEP=1` | Leave the container running afterwards, to look around |
| `CONTAINER_ENGINE` | `podman` (default when installed) or `docker` |

Test packages built the way the release builds them: with
`-DBIOPASS_TPM12=ON` (else the TPM 1.2 check is skipped),
`CFLAGS`/`CXXFLAGS=-march=x86-64 -mtune=generic`, and binaries that need
glibc 2.39 at most (`python3 .github/scripts/check_glibc.py 2.39`). A host
with a newer glibc than 2.39 can build binaries that fail the install check on
Ubuntu 24.04 and Debian 13 for reasons that are not in the change. Then test
the `packages-amd64` artifact CI builds for a pull request instead
(`gh run download <run-id> -n packages-amd64 -D pkgs`, then `PKG_DIR=pkgs`), or a
release's assets.

Output is [TAP](https://testanything.org): one `ok` / `not ok` line per
assertion (`# SKIP` with a reason when it can't run here, `# TODO` for a known
product bug that does not fail the run), also saved to `build/verify/<time>-container-<distro>/summary.tap`.

Exit code: `0` all passed, `1` a check failed, `2` missing tool or bad usage,
`77` every check was skipped. With `DISTRO=all` the worst result wins. These are the
codes of `test/container/run.sh`, printed on its last line (`exit 1, log: …`);
`make` itself exits `2` for any of them but `0`.

## Distros

| Name | Package tested | `verify-build` | VM | Why |
| --- | --- | --- | --- | --- |
| `ubuntu-24.04` | deb | | yes | Oldest supported glibc (2.39) |
| `ubuntu-26.04` | deb | | | What the release is built on (CI `native` builds there) |
| `debian-13` | deb | yes | | Debian's own PAM and package set |
| `fedora-45` | rpm | yes | yes | SELinux in the VM |
| `arch` | [aur/PKGBUILD](../aur/PKGBUILD), built from the local deb | yes | yes | Rolling, so breaks show up here first |
| `nix` / `nixos` | [nix/package.nix](../nix/package.nix), built from the local deb | | NixOS test | [Nix and NixOS](#nix-and-nixos) |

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
    Needs `/dev/tpmrm0`, so it only runs in a VM (libvirt swtpm) and is
    skipped in containers.
  - T3 TPM 1.2: installs swtpm, trousers and tpm-tools in the guest (not in
    the image, so `install` still sees only the declared dependencies),
    starts swtpm in TPM 1.2 mode with `tcsd -e` talking to it over TCP, takes
    ownership with the well-known secrets, then seals and forgets. Skipped
    when the package was built without `-DBIOPASS_TPM12=ON`, or where
    tpm-tools is not packaged (Arch).
- **upgrade** ([guest/40-upgrade.sh](guest/40-upgrade.sh), only with
  `PREV_PKG=`): installs the previous release, enables Biopass (Debian
  profile; Fedora the `biopass-chain` fixture), upgrades to the package under
  test: the profile stays enabled and the password still works, and only the
  password. Not on Arch (an AUR upgrade is a new `makepkg` build).
- **desktop** ([guest/50-desktop.sh](guest/50-desktop.sh), VMs made with
  `PROFILE=desktop` only): with Biopass enabled for the display manager's PAM
  service, the password still works there, and the display manager restarts,
  shows its login screen and stays up.
- **uninstall** ([guest/90-uninstall.sh](guest/90-uninstall.sh)): removal
  takes Biopass out of PAM and deletes its files, user data in
  `/var/lib/biopass` survives a remove and goes on a Debian purge. On Arch
  the docs/PAM.md edit stays in `system-auth` while the package goes, as it
  would for a user.

At each step the test user's correct password must be accepted and a wrong one
rejected: Biopass must never lock anyone out or let anyone in.

SELinux is off in containers, so the SELinux assertions are reported as
skipped there; the Fedora VM runs them (`semodule -l` lists `biopass` after
install and not after removal).

## Build and unit tests per distro

```sh
make verify-build DISTRO=arch   # one distro
make verify-build               # debian-13, fedora-45 and arch
```

Builds the `build` stage of `container/<family>.Containerfile`, then runs
`make test-auth BUILD_TYPE=Release CMAKE_ARGS=-DBIOPASS_TPM12=ON` in it as an
unprivileged user (as CI does) and `fs_user_test` as root. Run
`auth/face/fetch-models.sh` first: the `onnx_scan` test reads the models from
the source tree and skips its pin checks without them.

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

## KVM VMs

What needs a real boot runs in VMs: TPM 2.0 (T2), SELinux on Fedora, the
display manager, a webcam. [kvm/vm.sh](kvm/vm.sh) makes them from the
distros' official cloud images in the system libvirt (`qemu:///system`) and
resets each one to a `clean` snapshot before every run.

```sh
make verify-setup MODE=vm                   # once: KVM, libvirt, SSH key, cloud images
make vm-verify DISTRO=fedora-45             # provisions on first use, then runs the checks
make vm-verify DISTRO=fedora-45 CHECKS=install,tpm,uninstall
make vm-verify DISTRO=ubuntu-24.04 PREV_PKG=~/biopass_2.0.0_amd64.deb
make vm-provision DISTRO=arch               # only create the VM
make vm-status                              # domains, state, address, snapshots
make vm-verify DISTRO=fedora-45 KEEP=1      # leave it running afterwards, then:
make vm-ssh DISTRO=fedora-45                # shell as the control account
make vm-destroy DISTRO=fedora-45            # delete the VM, its disk and base image
make vm-verify DISTRO=nixos                 # the NixOS VM test (below), no libvirt
```

VM distros: `ubuntu-24.04`, `fedora-45`, `arch` (those with a `CLOUD_URL`
in [distros/](distros/)). `vm-provision`, `vm-verify` and `vm-destroy` need
`DISTRO=` on the `make` command line (else they stop with exit code 2), so a
bare `make vm-verify` never provisions every VM; `DISTRO=all` runs each, the
worst exit code wins.
`vm-verify` takes the same `PKG`, `PKG_DIR`, `PREV_PKG`, `SLOW` and `KEEP` as
`verify-pkg`; its default `CHECKS` also has `upgrade` and `desktop`, which
report themselves skipped when they do not apply.

Host needs: `virsh`, `virt-install`, `qemu-system-x86_64`, `xorriso`,
`swtpm`, `ssh-keygen`, `curl`, a usable `/dev/kvm`, membership of the
`libvirt` and `kvm` groups (`make verify-setup MODE=vm` prints the
`usermod` command; log in again after it), and the libvirt `default` network
and storage pool (started if they are down).

**Provisioning** (`vm-provision`, or the first `vm-verify`):

1. Download the pinned cloud image to `test/vms/images/` and check its
   sha256.
2. Upload it into the libvirt `default` pool as
   `biopass-verify-base-<distro>-<sha>.qcow2`: the system libvirt runs as
   another user and cannot read files in a home folder.
3. Create the domain `biopass-verify-<distro>` (`-desktop` with
   `PROFILE=desktop`) with `virt-install --import` on a 20 GB (desktop 40 GB)
   overlay of that base, a TPM 2.0 (`tpm-crb`, swtpm) and BIOS boot (UEFI
   pflash and internal snapshots do not mix well; `seal --pcr7` then works
   but proves nothing about Secure Boot).
4. cloud-init, from [kvm/user-data.in](kvm/user-data.in): the control
   account `tester` (SSH key `test/vms/id_ed25519` only, passwordless sudo,
   no password, so a broken PAM stack cannot lock the harness out), the
   profile's packages (`HEADLESS_PKGS`, plus `DESKTOP_PKGS` and the display
   manager `DM_SERVICE` for `PROFILE=desktop`), and last
   `/var/lib/biopass-provisioned`, without which the checks refuse to run.
   virt-install writes the seed ISO with `xorriso` and uploads it to
   libvirt's `boot-scratch` pool itself; it is attached for the first boot
   only.
5. Wait for SSH and `cloud-init status --wait`, shut down, take the internal
   snapshot `clean`.

A run (`vm-verify`) reverts to `clean`, boots, copies the checks and the
package to `/opt/biopass-check`, runs them as root with `BIOPASS_GUEST=vm`
(the PAM checks target the throwaway `bpuser`), saves `summary.tap`, the
boot's journal (`journal.txt`), `/etc/pam.d` (`pam.d.tar.gz`) and
`/var/log/biopass` (`biopass-log.tar.gz`) to `build/verify/<time>-vm-<distro>/`, and shuts the VM
down unless `KEEP=1`. The SSH host key is learnt when the VM is provisioned
and checked on every run (`test/vms/known_hosts`).

`vm.sh` only creates, changes or deletes libvirt domains and volumes named
`biopass-verify-*`; other VMs are never touched. `PROFILE`, `VM_MEMORY`
(MiB), `VM_CPUS`, `BIOPASS_VM_DIR` (instead of `test/vms/`) and
`BIOPASS_LIBVIRT_URI` change the defaults. `vm.sh snapshot <distro> [name]`
lists or takes snapshots.

On Arch, `pamtester` is only in the AUR: provisioning builds it from the
commit [container/arch.Containerfile](container/arch.Containerfile) pins.

### Desktop, GUI and webcam (manual)

```sh
make vm-provision DISTRO=fedora-45 PROFILE=desktop    # GNOME; ubuntu: GNOME, arch: Plasma
make vm-verify DISTRO=fedora-45 PROFILE=desktop KEEP=1
virt-manager --connect qemu:///system                 # open biopass-verify-fedora-45-desktop
```

The checks leave the package installed only with `CHECKS` without
`uninstall`. For a face or fingerprint login by hand:

1. `make vm-verify DISTRO=<d> PROFILE=desktop CHECKS=install KEEP=1`.
2. Webcam: copy [kvm/webcam.xml.example](kvm/webcam.xml.example) to
   `test/vms/webcam.xml`, put in the IDs `lsusb` shows for your camera, then
   `virsh -c qemu:///system attach-device biopass-verify-<d>-desktop test/vms/webcam.xml --live`.
   One VM at a time; the host loses the camera while it is attached.
3. Log in on the VM's screen as `bpuser` (password `biopass-throwaway-1`,
   from [guest/lib.sh](guest/lib.sh)), open Biopass, enrol, enable it, lock
   the screen and unlock with the face. Keep `make vm-ssh` open as a way in.
4. `detach-device` the webcam the same way. The next `vm-verify` starts
   from `clean` again.

### Updating the image pins

Each VM distro's [distros/](distros/) file pins `CLOUD_URL` and
`CLOUD_SHA256`. To move to a newer image, take both from the distro's own
checksum file, never from the downloaded image:

- Ubuntu: `https://cloud-images.ubuntu.com/releases/noble/release-<date>/`,
  `SHA256SUMS`, line `ubuntu-24.04-server-cloudimg-amd64.img`.
- Fedora: `https://dl.fedoraproject.org/pub/fedora/linux/releases/<n>/Cloud/x86_64/images/`,
  `Fedora-Cloud-<n>-<build>-x86_64-CHECKSUM`, the `Generic` qcow2.
- Arch: a dated build from `https://geo.mirror.pkgbuild.com/images/`
  (`v<date>.<build>/`, not `latest`), its `.qcow2.SHA256`.

Then `make vm-destroy DISTRO=<d> && make vm-provision DISTRO=<d>`. A wrong
checksum stops the download and deletes the file. `OSINFO` is the
`virt-install --osinfo` name (`virt-install --osinfo list`); use the newest
the host knows if the release is not listed yet.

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
  refuse to run unless they are inside a test container or a provisioned
  test VM ([guest/guard.sh](guest/guard.sh)). Do not work around the guard.
- The host side only builds images, starts a container or VM, copies files
  into it and runs commands in it. It does not touch the host's PAM
  configuration.
- `test/vms/` holds local state (the VMs' SSH key, `known_hosts`, cloud
  images, rendered cloud-init seeds) and is ignored by git. The setup
  refuses to run if it is not; the key is mode 0600.

## Adding a distro

Add `distros/<name>.env` with `FAMILY` (which `container/<family>.Containerfile`
to use), `BASE_IMAGE` and `PKG_FMT` (`deb`, `rpm` or `aur`). For a VM also
`CLOUD_URL`, `CLOUD_SHA256`, `OSINFO`, `HEADLESS_PKGS`, `DESKTOP_PKGS`,
`DM_SERVICE` (the display manager's unit) and `DM_PAM` (its PAM service).
`TPM12=optional` lets `verify-build` build without `-DBIOPASS_TPM12=ON` when
the image has no libtspi (Arch); it is required everywhere else.
For `make verify-build DISTRO=all`, add it to `BUILD_DISTROS` in
[container/build.sh](container/build.sh).

## CI

[verify-install.yaml](../.github/workflows/verify-install.yaml) runs
`make verify-pkg` per distro on pull requests that touch PAM, keyring,
packaging, `aur/`, `nix/`, `test/` or the `Makefile` (against the deb/rpm the
`packages` job builds with
[build-packages.yaml](../.github/workflows/build-packages.yaml), the build
the release uses), and in the release workflow before anything is
published. [verify-build.yaml](../.github/workflows/verify-build.yaml) runs
`make verify-build` on pull requests that touch `auth/` or the build
containers. On push to `main` the checks do not run: only the caches are
filled (the packages are built for both arches, and `verify-build` runs when
a file of its cache key changes). Nothing runs on a schedule, and the VM
checks are local only. Both workflows can be run by hand for one distro; a
`verify-install` job's summary shows the command that reproduces it locally
(`gh run download <run-id> -n packages-amd64 -D pkgs && make verify-pkg DISTRO=<d> PKG_DIR=pkgs`).
