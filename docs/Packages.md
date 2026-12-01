# Biopass package repositories

The package host uses a single `stable` channel for APT and DNF. GitHub Releases provides direct downloads, beta and release-candidate packages, and model files. [Biopass releases](https://github.com/phucvinh57/biopass/releases)

## Maintainer setup

1. In Cloudflare, create a dedicated R2 bucket named `biopass-packages` and attach `packages.phucvinh57.dev` in the bucket’s **Custom Domains** settings. Leave the public `r2.dev` URL disabled. Create an R2 S3 API token with **Object Read & Write** scoped to this bucket, and save the access key ID, secret access key, and S3 endpoint. [R2 custom domains](https://developers.cloudflare.com/r2/buckets/public-buckets/) · [R2 API tokens](https://developers.cloudflare.com/r2/api/tokens/)
2. On the package hostname, make `/apt/pool/`, APT `by-hash` paths, and `/rpm/snapshots/` eligible for caching, with Edge TTL set to use the origin’s cache headers and bypass caching when they are absent. Bypass cache for other paths on this hostname. The publisher sets immutable objects to a one-year TTL and other objects to `no-store`. Keep old objects available to clients using earlier metadata. [Cloudflare Cache Rules](https://developers.cloudflare.com/cache/how-to/cache-rules/settings/)
3. Generate a dedicated OpenPGP RSA signing key. Keep the primary key and revocation certificate offline. Export an unencrypted signing subkey for the noninteractive job, and record the full primary fingerprint in the project before announcing the repository. Verify that `gpg --list-secret-keys` shows the signing subkey is available in a temporary keyring after import. [GnuPG key export](https://www.gnupg.org/documentation/manuals/gnupg/Operational-GPG-Commands.html)
4. In GitHub, create the `package-repositories` Actions environment. Allow deployments from `main` for manual runs and from release tags created by maintainers. Configure the following values. [GitHub deployment environments](https://docs.github.com/en/actions/how-tos/deploy/configure-and-manage-deployments/manage-environments)

| Environment values | Contents |
| --- | --- |
| Secret `PACKAGE_SIGNING_KEY` | ASCII-armored secret signing subkey export |
| Secret `R2_ACCESS_KEY_ID` | Bucket-scoped R2 S3 access key ID |
| Secret `R2_SECRET_ACCESS_KEY` | Bucket-scoped R2 S3 secret access key |
| Variable `PACKAGE_SIGNING_FINGERPRINT` | Full primary fingerprint, with spaces removed |
| Variable `R2_ENDPOINT` | S3 API endpoint given by Cloudflare, including `https://` |
| Variable `R2_BUCKET` | `biopass-packages` |

5. Run **Publish package repositories** from the default branch to seed the bucket from GitHub’s latest stable release. The job checks for both APT architectures and both RPM architectures before uploading. Future stable releases publish after both builds succeed. If publication fails, run the same workflow again. Each client index points to complete content when updated, so a retry can finish updating any index that still points to the previous release.
6. Verify `apt update`, `dnf makecache`, and installation on each intended distro and architecture before advertising it. Update the README and website with the verified support matrix and the full signing fingerprint once the public smoke tests pass. The repository checks cover package distribution and installation. PAM and hardware setup are covered separately in the [PAM guide](PAM.md).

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
