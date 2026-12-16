# Contributing guidelines

## 1. How to Run

### Get the source

```bash
git clone https://github.com/phucvinh57/biopass.git
cd biopass
auth/face/fetch-models.sh   # the ONNX models, for tests and the face CLIs
```

The built-in models are not in the repository. Each is stored once at `https://packages.phucvinh57.dev/biopass/models/<sha256>.onnx`; the script downloads them into `auth/face/models/` (git-ignored) and the app downloads them from the same URLs. To change or add a built-in model, upload the file under its SHA-256, then update `KNOWN_MODELS` in `app/src-tauri/src/models.rs`, `auth/core/builtin_models.h` and the list in `auth/face/fetch-models.sh`.

### Install Dependencies

**C++ backend** (CMake, PAM headers, CLI11, libjpeg-turbo, tpm2-tss and libxcrypt for keyring unlock, glib/gio for fprintd and logind (D-Bus), and libcamera's build tools):

```bash
sudo apt update
sudo apt install cmake make g++ pkg-config libpam0g-dev libcli11-dev libturbojpeg0-dev \
  libtss2-dev libcrypt-dev libglib2.0-dev meson ninja-build python3-jinja2 python3-yaml python3-ply \
  libudev-dev libdrm-dev libegl-dev libgles-dev
# Optional: swtpm, for the TPM seal/unseal test in `make test-auth`.
sudo apt install swtpm
# Optional: libtspi-dev (trousers), for the TPM 1.2 keyring fallback. Enable it
# with `make build-auth CMAKE_ARGS="-DBIOPASS_TPM12=ON"`. The binaries load
# libtspi.so.1 at run time and reach the TPM through the trousers daemon (tcsd).
sudo apt install libtspi-dev
```

Fedora and Arch package names (`glib2-devel` / `glib2` for glib, and so on) are in the `build` stage of [test/container/fedora.Containerfile](test/container/fedora.Containerfile) and [test/container/arch.Containerfile](test/container/arch.Containerfile).

**Tauri app** ([Bun](https://bun.sh/), Rust, and system UI libraries):

```bash
# Install Bun
curl -fsSL https://bun.sh/install | bash

# Install Rust
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh

# Install Tauri prerequisites (Ubuntu/Debian)
sudo apt install libwebkit2gtk-4.1-dev build-essential curl wget file libxdo-dev libssl-dev libayatana-appindicator3-dev librsvg2-dev
```

### Build

```bash
make build-auth   # C++ backend (auth/)
make build        # backend + Tauri app
make package      # .deb and .rpm
```

### Run the app in dev mode (HMR)

```bash
cd app
bun install
bun run tauri dev
```

**Distro checks** (optional, [test/README.md](test/README.md)): podman (or docker) for the container checks; for the VM checks also libvirt (`virsh`), `virt-install`, QEMU, `xorriso`, `swtpm`, `ssh-keygen`, `curl` and a usable `/dev/kvm`. `make verify-setup` (containers) and `make verify-setup MODE=vm` list what is missing and install it after asking.

Do not test PAM changes on your real `/etc/pam.d`: read "System Lockout Warnings" in section 4 first.

## Contribution rules

AI tools are welcome for code, issues, and PR descriptions, as long as the result follows the [issue forms](.github/ISSUE_TEMPLATE) and the [PR template](.github/PULL_REQUEST_TEMPLATE.md): short, factual, with real evidence. You are responsible for everything you submit.

Open a discussion before changes that affect project direction, for example:

- Adding or replacing dependencies.
- Changing authentication, installation, packaging, PAM, or application flows.
- Introducing a new feature or changing existing behavior.
- Large refactors that make behavior hard to review.

The discussion should cover the problem, proposed solution, expected impact, and distro-specific risks.

Issues or PRs that skip the template, claim results without output, or pad the description with generic text will be closed as not planned.

## Review flow

Review is a stack of layers. Cheap ones run first so human time goes to what only humans can judge.

| # | Layer | Where | Blocks merge? |
| --- | --- | --- | --- |
| 1 | Verification: run the checks, show the output | Your machine | Yes (no evidence, no review) |
| 2 | AI code review against [REVIEW.md](REVIEW.md) with fresh context | Your machine (`/pre-pr`) | Yes (findings must be resolved) |
| 3 | Security review for high-risk paths | Your machine (`/pre-pr` → `/security-review`) | Yes |
| 4 | Mechanical checks: Biome, tsc, clang-format, rustfmt, clippy, shellcheck, tests (C++, Rust, `bun test`), build | GitHub CI | Yes |
| 5 | Human approval, scaled by risk | GitHub, [CODEOWNERS](.github/CODEOWNERS) | Yes |
| 6 | Revert and fix forward | After merge | No |

All AI review runs locally. GitHub CI only runs the mechanical checks.

### 1. Before the pull request

- **Show, don't claim.** Run the commands for the areas you touched (table in [CLAUDE.md](CLAUDE.md#verify-before-saying-done)) and paste the output in the PR's Verification section. For camera, fingerprint, or PAM behavior, include what you tested on (distro, device, VM) and logs or screenshots.
- **Run `/pre-pr`** (Claude Code). It runs the checks, has a fresh-context subagent review the diff against REVIEW.md, and runs `/security-review` for high-risk paths. With other tools, do the same by hand: verify, then have a reviewer that did not write the code read the diff against REVIEW.md.
- **Fix or answer every Important finding.** Pre-existing findings don't block your PR, but open an issue for real ones.
- **Keep review rounds bounded.** After the first round, re-review only new changes. After 3 rounds, rethink the approach.
- **Keep changes small.** Easier to review, debug, and revert.

The [Claude Code hook](.claude/settings.json) formats the files it edits. [lefthook](lefthook.yml) formats staged C++ and stops the commit when Biome or rustfmt finds a problem. So formatting never needs review comments.

### 2. On the pull request

Fill in the [PR template](.github/PULL_REQUEST_TEMPLATE.md) (`/pre-pr` drafts it, so read it before opening the PR). Reviewers check **Verification**, **Review report**, **Risk** and **How to revert** first. They must hold real output and facts.

Pick the risk tier from what the change touches:

| Tier | Examples | Review needed |
| --- | --- | --- |
| Low | README, `docs/IR camera.md`, images, `assets/`, `app/src` CSS files and `*.test.ts` frontend tests | Green CI (auto-merges for collaborators, fork PRs need one maintainer approval) |
| Medium | App logic, Tauri commands, face/fingerprint pipeline | Green CI, `/pre-pr` report, one maintainer approval |
| High | `auth/pam`, `auth/core`, `auth/keyring`, install/remove scripts, PAM config, packaging, `.github/` | Green CI, `/pre-pr` with security review, code owner approval, tested in a VM |

The [PR risk workflow](.github/workflows/pr-risk.yml) labels every PR `risk: low`, `risk: medium` or `risk: high` from its changed paths ([rules](.github/scripts/pr-risk.sh)). The highest tier wins, unknown paths are medium, and the PAM/Polkit/Keyring guides, CONTRIBUTING and Rust/C++ tests are medium. Low-risk PRs from collaborators auto-merge (squash) once the `CI OK` check passes. Low-risk PRs from forks, and all medium and high PRs, wait for a maintainer. Every push turns auto-merge off first, then re-enables it only for low risk.

High-risk paths are listed in [CODEOWNERS](.github/CODEOWNERS) and always need a human code owner. Bot or agent approvals never count. Commits pushed after approval get re-checked. All review threads must be resolved (fixed, or closed with a short reason) before merge.

If an agent wrote your PR, you are still its author: you answer review comments and own the result.

### 3. After merge

- **You land it, you own it.** Help fix or revert regressions your change causes.
- **Revert first, debug second.** If a merged change breaks login, packaging, or install, revert it and investigate on a branch.
- **Feed misses back.** When a bug gets past review, or the same issue is flagged twice, add a line to REVIEW.md's "Recurring issues", or fix it at the source (lint rule, check, or CLAUDE.md note).

### Releases

Pushing a stable tag (`X.Y.Z`) runs `.github/workflows/release.yaml`. It builds the `.deb`/`.rpm` packages on Ubuntu 26.04 runners (`.github/workflows/build-packages.yaml`, the same build CI runs for packaging pull requests and on `main`), creates the GitHub release and publishes the apt/rpm repositories. The built binaries must keep glibc 2.39 as their floor (Ubuntu 24.04; Debian 13 has 2.41): the runners have 2.43, and a newer symbol version makes the package install but fail to start with ``version `GLIBC_2.43' not found``. `.github/scripts/check_glibc.py` fails that build and the `native` CI job when a shipped binary goes over the floor. The floor moves with the build environment, not with the source: glibc 2.43 moved `sqrtf` and other float math to new symbols, which is why `auth/` builds with `-fno-math-errno`. Lower the requirement instead of raising the floor.

`install.sh` has no version: publishing fills in the release tag (`render_installer` in `.github/scripts/publish-packages.py`), so the one-line installer follows each stable release without a commit.

Then, from a tag or `main` and only for the latest stable release:

- `update-aur` (`.github/workflows/aur.yaml`) renders `aur/` with the new version and `.deb` hashes and pushes it to `aur.archlinux.org/biopass-bin.git`. It needs the `aur` environment with the `AUR_SSH_PRIVATE_KEY` secret (a key registered on the AUR account that maintains `biopass-bin`). Restrict that environment's deployment branches to tags and `main`. The AUR host keys are pinned in `.github/aur_known_hosts`.
- `update-nix` (`.github/workflows/nix.yaml`) opens a `chore(nix): bump package to X.Y.Z` pull request for `nix/package.nix`. It is skipped for a `v`-prefixed tag, because `package.nix` uses the version as the tag. Bump it by hand then. It needs "Allow GitHub Actions to create and approve pull requests" in the repository settings. Pull requests opened with `GITHUB_TOKEN` do not start CI, so run `nix build .#biopass` and `nix flake check` before merging.

Both are reusable workflows. To retry one without a new release, run it from the Actions tab ("Update AUR" or "Update Nix") on `main`. It uses the latest stable release, or the `release_tag` you give if that is still the latest.

Edit packaging in `aur/` and `nix/`, not in the AUR repository. The next release overwrites it.

### What humans review

Automation handles routine bugs and style. Humans check:

- **Should we build this?** Direction, scope, and fit.
- **Dangerous code.** PAM, root-run scripts, packaging, CI and release workflows.
- **Architecture** that sets conventions others will follow.
- **Evidence.** Does the output, log, or screenshot actually show what the PR claims?

## 2. Tech Stack

- **`auth/`**: C++20, CMake, Linux PAM, ONNX Runtime (YOLO detection, EdgeFace recognition, MobileNetV3/MiniFASv2 anti-spoofing), libcamera. libcamera is built from source at a pinned version and bundled (`auth/BundleLibcamera.cmake`) because its C++ ABI breaks across minor versions.
- **`app/`**: Tauri v2, Rust, Vite, React, TypeScript, TailwindCSS.

## 3. Architecture and Flow

```mermaid
sequenceDiagram
    participant OS as Linux Login/Sudo (PAM)
    participant Lib as libbiopass_pam.so
    participant Helper as biopass-helper
    participant Sensors as Camera/Mic/Fingerprint
    participant TauriBackend as Tauri Rust Backend
    participant ReactUI as React Frontend

    rect rgb(30, 41, 59)
    Note over OS,Sensors: Backend Authentication Flow
    OS->>Lib: Authenticate User
    Lib->>Helper: Spawn Isolated Process
    Helper->>Sensors: Capture Biometrics
    Sensors-->>Helper: Return Data
    Helper->>Helper: Run Local Inference
    Helper-->>Lib: Return Exit Code (0 for Success)
    Lib-->>OS: PAM_SUCCESS or PAM_AUTH_ERR
    end

    rect rgb(31, 41, 55)
    Note over TauriBackend,ReactUI: Desktop Management Flow
    ReactUI->>TauriBackend: Update Config/Register Biometrics
    TauriBackend->>Sensors: Capture Biometrics
    Sensors-->>TauriBackend: Return Reference Data
    TauriBackend-->>ReactUI: Save through pkexec biopass-store (/var/lib/biopass)
    end
```

### Directory Structure

```text
biopass/
├── app/                  # The Tauri Desktop Application
│   ├── src/              # React frontend (Vite + TypeScript + Tailwind)
│   └── src-tauri/        # Rust backend, tauri.conf.json bundle config
│
├── auth/                 # The C++ Backend Authentication Module
│   ├── core/             # Shared classes (config parsing, the root-owned data store)
│   ├── face/             # Face auth (detection, recognition, anti-spoofing)
│   ├── fingerprint/      # Fingerprint auth
│   ├── keyring/          # biopass-keyring (pkexec): TPM-sealed login password
│   ├── models/           # biopass-models (pkexec): installs AI models
│   ├── store/            # biopass-store (pkexec): saves settings and faces
│   ├── pam/              # libbiopass_pam.so and biopass-helper
│   └── CMakeLists.txt
│
├── aur/                  # AUR biopass-bin template (PKGBUILD), pushed by release CI
├── nix/                  # Nix package and NixOS module (flake.nix at the root)
├── docs/                 # Data layout, PAM, Polkit, IR camera, keyring guides
├── test/                 # Distro checks in containers and VMs (test/README.md)
└── Makefile              # Root build (CMake + Tauri)
```

### Config schema and generated files

`app/src-tauri/src/config.rs` is the source of truth for `config.yaml`. `cargo test` fails when one of these committed files is out of date. Regenerate them with `BIOPASS_UPDATE_GENERATED=1 cargo test` in `app/src-tauri` and commit the result:

- `app/src/bindings.ts`: TypeScript types, typed commands and `CONFIG_LIMITS` (specta, tauri-specta). Don't edit it by hand.
- `auth/test/config/defaults.yaml` and `limits.yaml`: the `config_golden` ctest checks the helper reads the same defaults and ranges (`auth/core/auth_config.h`). The C++ structs are hand-written, so change both sides.
- `auth/test/config/builtin_models.yaml`: the built-in models and their SHA-256 pins (`KNOWN_MODELS` in `app/src-tauri/src/models.rs`). The `builtin_models` ctest checks `auth/core/builtin_models.h` against it. `auth/face/fetch-models.sh` has the same pins; the `fetch_script_lists_every_builtin` Rust test checks its list and `builtin_pins_match_repo_models` the files it downloaded.

### Where data lives

All user data is in the root-owned store `/var/lib/biopass` ([docs/Data.md](docs/Data.md)). Nothing is read from the home folder. The helper reads it as root after checking that every path component is root-owned and not group/other-writable (`auth/core/secure_dir.h`). The app reads it directly (a per-user ACL entry lets the account read its own files) and changes it only through `pkexec biopass-store` / `pkexec biopass-models`, sending the request on stdin (`auth/core/store_request.h`).

The app runs the installed tools (`/usr/libexec/biopass/`). Saving from `bun run tauri dev` needs the package installed (or the two tools copied there) and the polkit policy in place. Do this in a VM.

## 4. Development Warnings and Debugging

When changing C++ auth logic, enable **Debug Mode** in the app (the `debug` flag in `/var/lib/biopass/users/<uid>/config.yaml`). It writes detailed logs to `/var/log/biopass/<uid>/` and saves failed or spoof-flagged face captures as `.jpg` to `/var/log/biopass/<uid>/debugs/`.

### ⚠️ System Lockout Warnings

Editing your distro PAM include file (typically `/etc/pam.d/common-auth` on Debian/Ubuntu, `/etc/pam.d/system-auth` on Fedora) incorrectly can **lock you out of your system permanently**. To stay safe:

- **Use a VM** (strongly recommended, e.g. QEMU + KVM) so you can roll back snapshots if a module crashes or corrupts the PAM stack. Fingerprint readers usually can't be passed through to a VM.
- **Edit PAM files as root with `sudoedit`** (e.g. `sudoedit /etc/pam.d/common-auth`) and keep them owned by root. Never `chown` them to your user: whoever can write a PAM file can make `sudo` let them in without a password.
- **Open a root shell before you edit** (`sudo -i` in another terminal; `sudo` itself goes through PAM) and keep it open while you test, so you can revert a broken change without authenticating again.
- **Keep a rescue USB** to mount the filesystem and fix the config if you reboot into a locked system.

### Testing in containers and VMs

The repo tests packages without touching your own PAM setup. Throwaway podman containers check install, PAM fail-closed, the TPM 1.2 keyring and uninstall on every supported distro; test VMs made from the distros' cloud images add TPM 2.0, SELinux, real `sudo` and the login screen, and reset to a clean snapshot before each run.

```bash
make package CMAKE_ARGS=-DBIOPASS_TPM12=ON   # the packages under test
make verify-pkg DISTRO=all                   # containers, every distro
make verify-build DISTRO=arch                # build + unit tests on another distro
make vm-verify DISTRO=fedora-45              # in the VM (created on first use)
```

CI runs the container checks on pull requests that touch PAM, keyring or packaging, and before each release. VM checks run only locally. Distros, variables, exit codes and the manual webcam steps: [test/README.md](test/README.md). In Claude Code, `/verify-distros` picks the checks for your change, and `/pre-pr` calls it for high-risk changes.
