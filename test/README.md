# Distro checks

Checks that a built Biopass package installs, keeps password login working and
uninstalls cleanly on each supported distro. They run in throwaway podman
containers, never on your machine.

## Run

```sh
make verify-setup                           # once: host tools, guest images
make verify-images                          # only rebuild the guest images
make package CMAKE_ARGS=-DBIOPASS_TPM12=ON  # the packages to test, built as the release builds them
make verify-pkg                             # every distro
make verify-pkg DISTRO=fedora-45            # one distro
```

| Variable | Meaning |
| --- | --- |
| `DISTRO` | A name from [distros/](distros/), or `all` (default) |
| `CHECKS` | Comma list of `install`, `uninstall` (default: both) |
| `PKG` | Package file to test instead of the newest one from `make package` |
| `PKG_DIR` | Folder to take the newest package from |
| `KEEP=1` | Leave the container running afterwards, to look around |
| `CONTAINER_ENGINE` | `podman` (default when installed) or `docker` |

Output is [TAP](https://testanything.org): one `ok` / `not ok` line per
assertion, also saved to `build/verify/<time>-container-<distro>/summary.tap`.

Exit code: `0` all passed, `1` a check failed, `2` missing tool or bad usage,
`77` nothing ran. With `DISTRO=all` the worst result wins. These are the
codes of `test/container/run.sh`, printed on its last line (`exit 1, log: …`);
`make` itself exits `2` for any of them but `0`.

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
- **uninstall** ([guest/90-uninstall.sh](guest/90-uninstall.sh)): removal
  takes Biopass out of PAM and deletes its files, user data in
  `/var/lib/biopass` survives a remove and goes on a Debian purge.

At each step the test user's correct password must be accepted and a wrong one
rejected: Biopass must never lock anyone out or let anyone in.

SELinux is off in containers, so the SELinux assertions are reported as
skipped there.

## Safety

- Scripts in [guest/](guest/) install packages and edit `/etc/pam.d`. They
  refuse to run unless they are inside a test container
  ([guest/guard.sh](guest/guard.sh)). Do not work around the guard.
- The host side only builds images, starts a container, copies files into it
  and runs commands in it. It does not touch the host's PAM configuration.
- `test/vms/` holds local state and is ignored by git. The setup refuses to
  run if it is not.

## Adding a distro

Add `distros/<name>.env` with `FAMILY` (which `container/<family>.Containerfile`
to use), `BASE_IMAGE` and `PKG_FMT` (`deb`, `rpm` or `aur`).
