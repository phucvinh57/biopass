# Biopass package repositories

The package host uses a single `stable` channel for APT and DNF. GitHub Releases provides direct downloads, beta and release-candidate packages, and model files. [Biopass releases](https://github.com/phucvinh57/biopass/releases)

## Install from the repository

Biopass 2.0.0 installed from a local signed repository on Ubuntu 24.04 and Debian 13 (`amd64`) and Fedora 45 (`x86_64` and `aarch64`).

Use the full signing fingerprint published by the project in place of `FINGERPRINT` below. Download the key and display the fingerprint with GnuPG. Continue once the fingerprint matches.

```sh
fingerprint=FINGERPRINT
curl -fSLo biopass.asc "https://packages.phucvinh57.dev/keys/$fingerprint.asc"
gpg --show-keys --fingerprint biopass.asc
```

### APT

```sh
sudo install -d -m 0755 /etc/apt/keyrings
sudo install -m 0644 biopass.asc /etc/apt/keyrings/biopass.asc
sudo tee /etc/apt/sources.list.d/biopass.sources >/dev/null <<'EOF'
Types: deb
URIs: https://packages.phucvinh57.dev/apt
Suites: stable
Components: main
Signed-By: /etc/apt/keyrings/biopass.asc
EOF
sudo apt update
sudo apt install biopass
```

### DNF

```sh
sudo install -m 0644 biopass.asc /etc/pki/rpm-gpg/RPM-GPG-KEY-biopass
sudo tee /etc/yum.repos.d/biopass.repo >/dev/null <<'EOF'
[biopass]
name=Biopass
mirrorlist=https://packages.phucvinh57.dev/rpm/stable/$basearch/mirrorlist
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-biopass
EOF
sudo dnf --refresh install biopass
```
