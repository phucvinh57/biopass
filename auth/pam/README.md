# PAM module for FaceID login

Reference: https://www.redhat.com/en/blog/pluggable-authentication-modules-pam.

Linux Pluggable Authentication Modules (PAM) lets an administrator configure how users authenticate. Biopass uses it for face and fingerprint login in `sshd`, `sudo`, `ftpd` and other services.

## Dev guide

`make build-auth` builds the module at `auth/build/pam/libbiopass_pam.so` and its helper at `auth/build/pam/biopass-helper`. The module does nothing on its own: it runs `/usr/bin/biopass-helper`, and the packages install both, with the PAM profile.

Biopass is an alternative to the password, not a second factor. The stanza the packages ship is:

```text
auth    [success=end default=ignore]    libbiopass_pam.so authtok
```

See [docs/PAM.md](../../docs/PAM.md) for the setup on each distro.

> WARNING: A wrong PAM configuration can break `sudo` and lock you out. Never test on your own machine's `/etc/pam.d`: use `make verify-pkg` (containers) or `make vm-verify` (VMs), described in [test/README.md](../../test/README.md), and see "System Lockout Warnings" in [CONTRIBUTING.md](../../CONTRIBUTING.md).
