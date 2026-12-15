# Biopass

Multi-modal biometric login (face + fingerprint) for Linux. Full guide: [CONTRIBUTING.md](CONTRIBUTING.md).

## Layout

- `auth/` — C++20 / CMake. PAM module (`auth/pam`: `libbiopass_pam.so` + `biopass-helper`), face (ONNX Runtime), fingerprint, shared `core`, and the pkexec root tools `auth/keyring`, `auth/store`, `auth/models`. libcamera is built from source and bundled (`auth/BundleLibcamera.cmake`).
- `app/` — Tauri v2 desktop app. React + Vite + TypeScript + Tailwind in `app/src`, Rust in `app/src-tauri` (links `auth/build/fingerprint/libbiopass_fingerprint.a`).
- `app/src-tauri/scripts/` — deb/rpm post-install scripts, PAM config, ld config. Shipped to users as root.
- `test/` — distro checks in podman containers and KVM test VMs ([test/README.md](test/README.md)). C++ unit tests are in `auth/test`.
- `docs/` — Data layout and 1.x migration, PAM, Polkit, IR camera docs.
- User data is only in root-owned `/var/lib/biopass` ([docs/Data.md](docs/Data.md)): never read config, faces or models from the home folder in root-run code.

## Verify before saying "done"

Show the output; don't just claim it passes. Run what the change touches:

| Area | Command |
| --- | --- |
| Frontend | `cd app && bun run lint && bunx tsc --noEmit && bun test` |
| Rust | `cd app/src-tauri && cargo fmt --all --check && cargo clippy --all-targets -- -D warnings && cargo test` (needs `make build-auth` and `app/dist` from `bun run build`) |
| C++ | `make test-auth` (build and unit tests) and `clang-format --dry-run --Werror` on changed `auth/**/*.{cc,h}` |
| Packaging | `make package` |
| Install, PAM, keyring on other distros (containers) | `make verify-pkg DISTRO=all` on release-built packages ([test/README.md](test/README.md)) |
| Build and unit tests on other distros | `make verify-build DISTRO=arch` (or `all`) |
| PAM, keyring in a VM (TPM 2.0, SELinux, real `sudo`) | `make vm-verify DISTRO=<d>` per provisioned VM (`make vm-status`) |

Before opening or updating a PR, run `/pre-pr`. It does the checks above (the distro checks through `/verify-distros`), a fresh-context review against REVIEW.md, and `/security-review` for high-risk paths. All AI review runs locally; GitHub CI only runs the mechanical checks.

## Rules

- Never test PAM changes on the host's real `/etc/pam.d`: use `make verify-pkg` (containers) and `make vm-verify` (VMs), or a VM of your own (see CONTRIBUTING "System Lockout Warnings"). Never run `test/guest/*` on the host.
- PAM code must fail closed: any error → `PAM_AUTH_ERR`/`PAM_IGNORE`, never `PAM_SUCCESS`.
- Shipped binaries must need glibc 2.39 or older (Debian 13 has 2.41, Ubuntu 24.04 has 2.39). CI runs `.github/scripts/check_glibc.py`; fix a failure with a build flag or an older build image, never by raising the floor.
- Don't add dependencies or change auth/install/packaging/PAM flows without a linked discussion.
- PR descriptions and issues may be AI-drafted. Follow `.github/PULL_REQUEST_TEMPLATE.md` / `.github/ISSUE_TEMPLATE/`, keep every heading, facts and real output only.
- Conventional commits: `fix(scope): …`, `feat(scope): …`, `chore: …`.
- Review checklist and known recurring issues: [REVIEW.md](REVIEW.md).
