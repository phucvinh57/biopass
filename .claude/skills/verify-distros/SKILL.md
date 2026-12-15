---
name: verify-distros
description: Pick and run Biopass's distro checks for the current change — per-distro builds and package install/PAM/TPM/uninstall checks in podman containers, and the same checks in the provisioned KVM test VMs. Use when the user runs /verify-distros, when /pre-pr calls it, or when asked to test a PAM, keyring, packaging or build change on other distros.
---

# Verify on other distros

How the checks work, their variables and exit codes: [test/README.md](../../../test/README.md). This skill only picks and runs them.

## Rules

- Never run `test/guest/*` on the host. Those scripts edit `/etc/pam.d`; they run only inside a test container or VM, through the Make targets.
- Never provision or destroy a VM unless the user asks. `make vm-verify` provisions a missing VM by itself, so run it only with an explicit `DISTRO=` whose domain already has a `clean` snapshot. Never run it with the default `DISTRO=all`.
- Only `biopass-verify-*` domains are test VMs. Leave every other libvirt domain alone.
- If `make vm-status` shows a domain `running`, another run may be using it. Wait until it shows `shut-off`; don't start `vm-verify` on it.
- `make` exits `2` for any failing recipe. The real code is on the script's last line (`[<distro>] exit N, log: …`): `0` passed, `1` a check failed, `2` missing tool or bad usage, `77` everything skipped (also what the NixOS test returns without `/dev/kvm`).
- Report what ran, what was skipped (`# SKIP` lines, with their reason) and what was not run (with why). Never count a skipped or not-run check as passed.

## 1. Preflight

1. Scope: `git diff main...HEAD --name-only` plus uncommitted changes (or the base the user gave).
2. VMs: `make vm-status`. A distro has a usable VM when `biopass-verify-<distro>` (or `-desktop`) is listed with the `clean` snapshot. The VMs accept only the SSH key they were provisioned with: `test/vms/id_ed25519` of the checkout that ran `vm-provision`. From another checkout or git worktree, pass `BIOPASS_VM_DIR=<that checkout>/test/vms` to every `vm-*` target; without it the run has no key the VMs accept.
3. Packages, needed for `verify-pkg` and `vm-verify`. By default the newest `.deb`/`.rpm` under `app/src-tauri/target/release/bundle/`; `PKG=` or `PKG_DIR=` overrides. Check that they:
   - exist (`ls -l app/src-tauri/target/release/bundle/{deb,rpm}/`);
   - are newer than the change: the package mtime is later than the newest commit or edit of the changed files (`git log -1 --format=%ci -- <paths>`, and any uncommitted edit). If not, build them (next point) or download the CI `packages-amd64` artifact (last point);
   - were built as the release builds them: `CFLAGS='-march=x86-64 -mtune=generic' CXXFLAGS='-march=x86-64 -mtune=generic' make package BUILD_TYPE=Release CMAKE_ARGS=-DBIOPASS_TPM12=ON`. Without `-DBIOPASS_TPM12=ON` the TPM 1.2 check is skipped.
   - need glibc 2.39 or older. `python3 .github/scripts/check_glibc.py 2.39` with no paths checks the build outputs under `auth/build` and `app/src-tauri/target`, not the packages in `PKG_DIR`. For a package, unpack it and pass its ELF files (not `biopass-migrate`, a shell script):
     ```sh
     d=$(mktemp -d) && dpkg-deb -x <file>.deb "$d" && python3 .github/scripts/check_glibc.py 2.39 \
       "$d/lib/security/*.so" "$d/usr/bin/biopass" "$d/usr/bin/biopass-helper" "$d/usr/libexec/biopass/*" \
       "$d/usr/lib/biopass/*.so*" "$d/usr/lib/biopass/libcamera/ipa/*.so" "$d/usr/lib/biopass/libcamera/softisp_ipa_proxy"
     ```
     On a host with glibc newer than 2.39 (`ldd --version`) a local build can bind newer symbols, and the install check then fails on Ubuntu 24.04 and Debian 13 for a reason that is not in the change. Use packages built by CI instead: the `packages-amd64` artifact of the PR's CI run (`gh run download <run-id> -n packages-amd64 -D <dir>`, then `PKG_DIR=<dir>`), and check that the run's commit is the one under test. CI builds that artifact only when the PR touches packaging paths.

If there are no packages built from this change and you can neither build them nor download them, run only `verify-build` and list `verify-pkg` and `vm-verify` under **Not run** with "no packages built from this change".

## 2. Pick the checks

From the changed paths (several can apply):

| Changed | Run |
| --- | --- |
| `auth/` | `make verify-build DISTRO=arch` (`DISTRO=all`, which runs debian-13, fedora-45 and arch, when CMake, dependencies or build flags change) |
| `auth/pam`, `auth/core`, `auth/keyring`, `auth/store`, `auth/models`, `app/src-tauri/scripts/`, `tauri.conf.json`, `aur/`, `nix/`, `test/`, `Makefile` | `make verify-pkg DISTRO=all` (includes `nix`) |
| `auth/pam`, `auth/keyring` | also `make vm-verify DISTRO=<d>` for each distro with a provisioned VM (step 1) |
| `nix/` | also `make vm-verify DISTRO=nixos` when `/dev/kvm` is usable (a NixOS test in a container; it creates no libvirt domain) |

A `biopass-verify-<d>-desktop` domain is run with `PROFILE=desktop`; run it only when the change can affect the login screen. Add `SLOW=1` to `verify-pkg` when the change touches the helper timeout or how the module waits for the helper. Pass the same `PKG=`/`PKG_DIR=` to every target. VM runs take several minutes each: run them one distro at a time.

## 3. Report

For each target run, show:

- the command;
- the TAP totals line (`# passed N, failed N, skipped N`) and every `not ok` line;
- the `[<distro>] exit N, log: …` line, and with `DISTRO=all` the `summary:` block;
- the log dir (`build/verify/<time>-<container|vm|build|nix>-<distro>/`). It is inside the checkout that ran the target: copy it out before removing a temporary worktree. Strip absolute local paths (home folder, worktree path) before pasting output into a PR.

Then list:

- **Skipped**: each `# SKIP` with its reason (e.g. T2 in containers, SELinux outside the Fedora VM).
- **Known bugs**: each `not ok … # TODO` line. They don't fail the run; list them, don't count them as passed.
- **Not run**: each check from step 2 that didn't run, and each VM distro (`ubuntu-24.04`, `fedora-45`, `arch`, `nixos`) that didn't run, with why (not picked for this change, no VM provisioned for `<distro>`, VM busy, no packages built from this change, no `/dev/kvm`, user asked to skip).

On a failure, read the `not ok` line and the log dir before guessing. A failure on any distro, Arch included, blocks the PR.
