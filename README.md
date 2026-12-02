# Biopass - An alternative to Howdy

<p align="center">
    <img src="./app/src/assets/logo.svg" alt="Biopass Logo" width="120" />
</p>

<p align="center">
    <a href="https://github.com/phucvinh57/biopass/releases/latest">
        <img src="https://img.shields.io/github/v/release/phucvinh57/biopass?label=Last%20Release&style=flat-square" alt="Latest release" />
    </a>
    <a href="https://github.com/phucvinh57/biopass/stargazers">
        <img src="https://img.shields.io/github/stars/phucvinh57/biopass?style=flat-square" alt="GitHub stars" />
    </a>
    <a href="https://github.com/phucvinh57/biopass/issues">
        <img src="https://img.shields.io/github/issues/phucvinh57/biopass?style=flat-square" alt="Open Issues" />
    </a>
</p>

<p align="center"><b>Modern multi-modal biometric login for Linux - face and fingerprint, with GUI management.</b></p>

---

## Why Biopass?

While Windows Hello provides a multi-modal biometric experience (Face, Fingerprint, PIN) on Windows 11, Linux has historically lacked a modern, unified equivalent. The most well-known project in this space, Howdy, focuses exclusively on facial recognition and has not seen significant updates in recent years.

Biopass is developed by [@phucvinh57](https://github.com/phucvinh57) and [@thaitran24](https://github.com/thaitran24) to fill this gap, providing a fast, secure, and modern biometric suite that goes beyond just face ID.

## Installation

Run this on Debian, Ubuntu, or Fedora (64-bit Intel/AMD or ARM).

```sh
curl -fsSL https://packages.phucvinh57.dev/biopass/install.sh | bash
```

[Arch Linux (AUR)](https://aur.archlinux.org/packages/biopass-bin) · [GitHub Releases](https://github.com/phucvinh57/biopass/releases)

The Debian, Ubuntu, and Fedora packages configure the signed Biopass repository for future updates.

### Reinstalling the original 2.0.0

If you installed the original 2.0.0, download the rebuilt package for your architecture and reinstall it once. Both builds have version 2.0.0, so a regular upgrade will skip the replacement. [Download Biopass 2.0.0](https://github.com/phucvinh57/biopass/releases/tag/2.0.0)

- Debian or Ubuntu, from the download directory — run `sudo apt install --reinstall ./biopass_2.0.0_$(dpkg --print-architecture).deb` and then `sudo apt update`.
- Fedora, from the download directory — run `sudo dnf reinstall ./biopass-2.0.0-1.$(uname -m).rpm` and then `sudo dnf makecache --refresh`. DNF may prompt you to import the repository key on the first refresh.

To disable the repository on Fedora across package upgrades, run `sudo dnf config-manager setopt biopass.enabled=0`. [DNF5 repository overrides](https://dnf5.readthedocs.io/en/stable/dnf5_plugins/config-manager.8.html#setopt)

### Upgrading from 1.x.x

`v2.x.x` keeps settings, faces and models in `/var/lib/biopass` instead of your home folder. Biopass login (face and fingerprint) is off after the upgrade until you run `sudo biopass-migrate` (or set Biopass up again). See [docs/Data.md](docs/Data.md#upgrading-from-1x).

Setup guides:
- Where your data is, and the 1.x migration: [docs/Data.md](docs/Data.md)
- PAM (system sign-in, `pam-auth-update` on Debian/Ubuntu): [docs/PAM.md](docs/PAM.md)
- Polkit (interactive authentication): [docs/Polkit.md](docs/Polkit.md)
- IR camera: [docs/IR camera.md](docs/IR%20camera.md)
- Keyring/KWallet/oo7 unlock after face login (TPM-sealed password): [docs/Keyring.md](docs/Keyring.md)

To build from source or contribute, start with [CONTRIBUTING.md](CONTRIBUTING.md#1-how-to-run).

## About AI contribution

I have seen some user feedback that they do not want to install an AI slop on their machine. I have no idea how they determine a project is a slop. 

I started this project in 2024, before coding agents existed. I learned PAM, Tauri, face recognition and antispoofing, study CMake and Linux packaging by hand to build it. This is the most interesting project that I have built, at least until now.

However, I reach my limit so fast:
- **Hardware**: Cameras vary widely (some work with `v4l2` but not `libcamera`, and vice versa), and I do not own most of them. Bug reports are often hard to reproduce, so fixes used to mean guessing, shipping a release candidate, and asking users to retest. Claude and Codex know a lot about these devices that I do not.
- **Time**: Life is difficult. I am just a regular person who is trying to survive. I have other things to do.

That is why I adopt AI to help maintain this project. If you do not want to use it just because Claude or Codex is in the contributor list, I do not care. To keep quality up, I follow [Addy Osmani's article](https://x.com/addyosmani/article/2114604912520921136).

## Features

- [x] Authentication: register multiple biometrics, run methods in parallel or sequentially.
    - [x] Face:
      - [x] Recognition
      - [x] Anti-spoofing
        - [x] With AI model
        - [x] With IR camera
    - [x] Fingerprint
- [x] Local AI model management: download, update, and delete models.
- [x] GNOME Keyring/KWallet/oo7 unlock

Bugs and feature requests: open an issue. To contribute, read [CONTRIBUTING.md](CONTRIBUTING.md).

## References
Models used in this project:
- Face Recognition: **[EdgeFace](https://github.com/otroshi/edgeface)**
- Face Detection: **[YOLO-Face](https://github.com/akanametov/yolo-face)**

## Star History


<a href="https://www.star-history.com/?repos=phucvinh57%2Fbiopass&type=date&legend=top-left">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/chart?repos=phucvinh57/biopass&type=date&theme=dark&legend=top-left" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/chart?repos=phucvinh57/biopass&type=date&legend=top-left" />
   <img alt="Star History Chart" src="https://api.star-history.com/chart?repos=phucvinh57/biopass&type=date&legend=top-left" />
 </picture>
</a>
